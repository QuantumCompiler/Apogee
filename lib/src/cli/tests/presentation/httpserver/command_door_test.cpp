#include "httpserver/command_door.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "audit/audit.h"
#include "cli/remote_parity.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/mux.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The command door's short commands (59d), over a scripted runner: argv
/// passed through verbatim, a refused word answered from the classification
/// with the runner never called, the run's fields mapped, the slots, and
/// `401` from an unpaired request on every door path. No child, no port.
namespace {

using apogee::httpserver::CommandDoor;
using apogee::httpserver::CommandDoorOptions;
using apogee::httpserver::DoorRequest;
using apogee::httpserver::DoorResult;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;

struct Recorder {
    std::mutex mutex;
    std::vector<DoorRequest> calls;
    DoorResult answer;

    DoorResult operator()(const DoorRequest& request) {
        const std::lock_guard lock{mutex};
        calls.push_back(request);
        return answer;
    }
};

struct Fixture {
    apogee::testing::TempDir home{"command-door-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    apogee::harness::Harness harness{apogee::harness::Config{}};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    std::shared_ptr<Recorder> recorder = std::make_shared<Recorder>();
    std::vector<std::string> logged;
    std::unique_ptr<CommandDoor> door;
    Mux mux{handler};
    std::string token = apogee::httpserver::mint_device_token();
    std::filesystem::path workspace = home.path() / "space";

    explicit Fixture(CommandDoorOptions options = {}) {
        std::filesystem::create_directories(workspace / "project");
        options.run = [recorder = recorder](const DoorRequest& r) { return (*recorder)(r); };
        options.classify = [](const std::vector<std::string>& argv) {
            return apogee::commands::remote_door(argv);
        };
        options.commands = apogee::commands::remote_commands_json();
        options.workspaces = {workspace};
        options.restart_required = [] { return true; };
        options.on_log = [this](std::string_view line) { logged.emplace_back(line); };
        recorder->answer.exit = 0;
        recorder->answer.stdout_text = "{\"object\":\"list\"}\n";
        door = std::make_unique<CommandDoor>(std::move(options));
        mux.mount_harness(gate);
        mux.mount_door(*door);
        (void)registry.add("phone", "phone", token);
    }

    HttpResponse send(std::string method, std::string path, std::string body = {},
                      bool paired = true) {
        HttpRequest out;
        out.method = std::move(method);
        out.path = std::move(path);
        out.remote_address = "192.168.1.20";
        out.headers["host"] = "127.0.0.1:8080";
        if (paired) {
            out.headers["authorization"] = "Bearer " + token;
        }
        out.body = std::move(body);
        return mux.dispatch(out);
    }

    HttpResponse run(const nlohmann::json& body) {
        return send("POST", "/v1/harness/run", body.dump());
    }
};

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

}  // namespace

TEST_CASE("a command's argv reaches the runner verbatim, and its run comes back whole",
          "[httpserver][door]") {
    Fixture fixture;
    const std::vector<std::string> argv{"models", "list", "--output-format", "json",
                                        "--a word; $(rm -rf /)"};
    fixture.recorder->answer.stdout_text = "{\"data\":[]}\n";
    fixture.recorder->answer.stderr_tail = "apogee models: a note\n";
    const HttpResponse response = fixture.run({{"argv", argv}});
    REQUIRE(response.status == 200);
    REQUIRE(fixture.recorder->calls.size() == 1);
    CHECK(fixture.recorder->calls.front().argv == argv);
    CHECK_FALSE(fixture.recorder->calls.front().stdin_bytes.has_value());
    CHECK(fixture.recorder->calls.front().timeout == std::chrono::seconds{120});
    CHECK(fixture.recorder->calls.front().cwd.empty());
    const nlohmann::json body = parsed(response);
    CHECK(body["exit"] == 0);
    CHECK(body["stdout"] == "{\"data\":[]}\n");
    CHECK(body["stdout_truncated"] == false);
    CHECK(body["stderr_tail"] == "apogee models: a note\n");
    CHECK(body["timed_out"] == false);
    CHECK(body["restart_required"] == true);
    CHECK_FALSE(body.contains("signal"));
    // The log names the device and the row, never an operand.
    REQUIRE(fixture.logged.size() == 1);
    CHECK(fixture.logged.front() == "device phone ran models list -> exit 0");
}

TEST_CASE("exit, signal, truncation and timeout are mapped as the run left them",
          "[httpserver][door]") {
    Fixture fixture;
    fixture.recorder->answer = DoorResult{.exit = 143,
                                          .signal = "SIGTERM",
                                          .stdout_text = "partial",
                                          .stdout_truncated = true,
                                          .stderr_tail = "tail",
                                          .timed_out = true,
                                          .error = {}};
    const nlohmann::json body =
        parsed(fixture.run({{"argv", {"chats", "list"}}, {"timeout_s", 5}, {"stdin", "y\n"}}));
    CHECK(body["exit"] == 143);
    CHECK(body["signal"] == "SIGTERM");
    CHECK(body["stdout"] == "partial");
    CHECK(body["stdout_truncated"] == true);
    CHECK(body["timed_out"] == true);
    CHECK(fixture.recorder->calls.back().timeout == std::chrono::seconds{5});
    CHECK(fixture.recorder->calls.back().stdin_bytes == std::optional<std::string>{"y\n"});

    // A request may lower the limit, never raise it.
    (void)fixture.run({{"argv", {"chats", "list"}}, {"timeout_s", 9999}});
    CHECK(fixture.recorder->calls.back().timeout == std::chrono::seconds{120});

    // A child that could not start is the server's failure, said.
    fixture.recorder->answer = DoorResult{};
    fixture.recorder->answer.error = "could not start the command: no such file";
    const HttpResponse failed = fixture.run({{"argv", {"chats", "list"}}});
    CHECK(failed.status == 500);
    CHECK(parsed(failed)["error"]["message"] == "could not start the command: no such file");
}

TEST_CASE("a refused word is answered 403 refused_remotely in the table's words, never run",
          "[httpserver][door]") {
    Fixture fixture;
    for (const std::vector<std::string>& argv :
         std::vector<std::vector<std::string>>{{"reset", "--yes"},
                                               {"uninstall"},
                                               {"serve"},
                                               {"mcp", "serve"},
                                               {"chats", "recall", "x"},
                                               {"auth", "add", "anthropic", "--stdin"},
                                               {"chat", "-m", "mock"},
                                               {"task", "run", "go"},
                                               {"--config", "/tmp/other.json", "models", "list"}}) {
        INFO(argv.front());
        const HttpResponse response = fixture.run({{"argv", argv}});
        CHECK(response.status == 403);
        const nlohmann::json body = parsed(response);
        CHECK(body["error"]["type"] == "refused_remotely");
        const apogee::httpserver::DoorVerdict verdict = apogee::commands::remote_door(argv);
        CHECK(body["error"]["message"].get<std::string>().find(verdict.reason) !=
              std::string::npos);
        CHECK(body["error"]["door"] == std::string{apogee::httpserver::to_string(verdict.kind)});
    }
    CHECK(fixture.recorder->calls.empty());
    const nlohmann::json chat = parsed(fixture.run({{"argv", {"chat"}}}));
    CHECK(chat["error"]["message"].get<std::string>().find("/v1/harness/machine") !=
          std::string::npos);

    // A job's verb is pointed at the jobs route; a malformed body is a 400.
    const HttpResponse job = fixture.run({{"argv", {"models", "pull", "org/m"}}});
    CHECK(job.status == 409);
    CHECK(parsed(job)["error"]["type"] == "runs_as_job");
    CHECK(fixture.run({{"argv", nlohmann::json::array()}}).status == 400);
    CHECK(fixture.run({{"argv", {1, 2}}}).status == 400);
    CHECK(fixture.send("POST", "/v1/harness/run", "not json").status == 400);
    CHECK(fixture.recorder->calls.empty());
}

TEST_CASE("cwd sits under a workspace, stdin is bounded, and nothing else reaches the runner",
          "[httpserver][door]") {
    CommandDoorOptions options;
    options.limits.max_stdin = 4;
    Fixture fixture{std::move(options)};
    CHECK(fixture.run({{"argv", {"chats", "list"}}, {"cwd", "/"}}).status == 403);
    CHECK(fixture.run({{"argv", {"chats", "list"}}, {"cwd", "../.."}}).status == 403);
    CHECK(fixture.run({{"argv", {"chats", "list"}}, {"stdin", "12345"}}).status == 413);
    CHECK(fixture.recorder->calls.empty());
    REQUIRE(fixture.run({{"argv", {"chats", "list"}}, {"cwd", "project"}}).status == 200);
    CHECK(fixture.recorder->calls.back().cwd ==
          std::filesystem::canonical(fixture.workspace / "project"));
    // Fields the door does not know -- an environment, a root -- go nowhere.
    REQUIRE(fixture
                .run({{"argv", {"chats", "list"}},
                      {"env", {{"APOGEE_HOME", "/elsewhere"}}},
                      {"config", "/etc/x.json"}})
                .status == 200);
    CHECK(fixture.recorder->calls.back().argv == std::vector<std::string>{"chats", "list"});
}

TEST_CASE("a fifth command waits for a slot within its own time, then is turned away busy",
          "[httpserver][door]") {
    CommandDoorOptions options;
    options.limits.max_commands = 1;
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    std::atomic<int> started{0};
    Fixture fixture{std::move(options)};
    // The fixture's runner is replaced by one that holds its slot.
    CommandDoorOptions held;
    held.run = [released, &started](const DoorRequest&) {
        ++started;
        released.wait();
        return DoorResult{.exit = 0};
    };
    held.classify = [](const std::vector<std::string>& argv) {
        return apogee::commands::remote_door(argv);
    };
    held.limits.max_commands = 1;
    CommandDoor door{std::move(held)};
    fixture.mux.mount_door(door);
    auto first = std::async(std::launch::async, [&fixture] {
        return fixture.run({{"argv", {"chats", "list"}}}).status;
    });
    while (started.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    const HttpResponse busy = fixture.run({{"argv", {"chats", "list"}}, {"timeout_s", 0.2}});
    CHECK(busy.status == 503);
    CHECK(parsed(busy)["error"]["type"] == "server_busy");
    auto second = std::async(std::launch::async, [&fixture] {
        return fixture.run({{"argv", {"chats", "list"}}, {"timeout_s", 30}}).status;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
    release.set_value();
    CHECK(first.get() == 200);
    CHECK(second.get() == 200);
    CHECK(started.load() == 2);
}

TEST_CASE("every door path is 401 for an unpaired request, and the classification is served",
          "[httpserver][door]") {
    Fixture fixture;
    for (const auto& [method, path] :
         {std::pair{"POST", "/v1/harness/run"}, std::pair{"POST", "/v1/harness/jobs"},
          std::pair{"GET", "/v1/harness/jobs"}, std::pair{"GET", "/v1/harness/jobs/job_1"},
          std::pair{"GET", "/v1/harness/jobs/job_1/events"},
          std::pair{"DELETE", "/v1/harness/jobs/job_1"},
          std::pair{"GET", "/v1/harness/commands"}}) {
        CAPTURE(method, path);
        const HttpResponse response =
            fixture.send(method, path, R"({"argv":["reset"]})", /*paired=*/false);
        CHECK(response.status == 401);
        CHECK(response.body.find("reset") == std::string::npos);
    }
    CHECK(fixture.recorder->calls.empty());
    const HttpResponse listed = fixture.send("GET", "/v1/harness/commands");
    REQUIRE(listed.status == 200);
    // The table's rows, each with whether it runs for this (unmarked) device;
    // an administering row says the refusal it would meet (62g).
    nlohmann::json served = parsed(listed)["data"];
    for (nlohmann::json& row : served) {
        CHECK(row.contains("runs"));
        if (row["door"] == "administer") {
            CHECK(row["runs"] == false);
            CHECK(row["reason"].get<std::string>().find("devices admin phone on") !=
                  std::string::npos);
            row.erase("reason");
        }
        row.erase("runs");
    }
    nlohmann::json table = apogee::commands::remote_commands_json();
    for (nlohmann::json& row : table) {
        if (row["door"] == "administer") {
            row.erase("reason");
        }
    }
    CHECK(served == table);
    CHECK(fixture.send("GET", "/v1/harness/jobs/job_none").status == 404);

    // No door mounted: the plane says so.
    apogee::harness::Harness harness{apogee::harness::Config{}};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    Mux bare{handler};
    bare.mount_harness(fixture.gate);
    HttpRequest request;
    request.method = "POST";
    request.path = "/v1/harness/run";
    request.headers["authorization"] = "Bearer " + fixture.token;
    request.body = R"({"argv":["chats","list"]})";
    const HttpResponse unmounted = bare.dispatch(request);
    CHECK(unmounted.status == 404);
    CHECK(parsed(unmounted)["error"]["message"] == "the command door is not served here");
}

TEST_CASE("a task's words start the served task: its id once begun, a refusal as run answers",
          "[httpserver][door][59e]") {
    auto asked = std::make_shared<std::vector<apogee::httpserver::ServedTaskRequest>>();
    CommandDoorOptions options;
    options.task = [asked](const apogee::httpserver::ServedTaskRequest& request) {
        asked->push_back(request);
        if (std::ranges::find(request.argv, "refuse-me") != request.argv.end()) {
            return apogee::httpserver::ServedTaskStart{
                .task_id = {},
                .exit = 1,
                .stderr_tail = "apogee task: --allow write_file: the config denies it\n"};
        }
        return apogee::httpserver::ServedTaskStart{
            .task_id = "task-20261130-120000", .exit = 0, .stderr_tail = {}};
    };
    Fixture fixture{std::move(options)};

    const HttpResponse started =
        fixture.run({{"argv", {"task", "run", "Write the report", "--tools"}}});
    REQUIRE(started.status == 202);
    const nlohmann::json body = parsed(started);
    CHECK(body["object"] == "harness.task");
    CHECK(body["task_id"] == "task-20261130-120000");
    CHECK(body["attach"] == nlohmann::json{{"type", "net_attach"},
                                           {"task_id", "task-20261130-120000"},
                                           {"after", 0}});
    REQUIRE(asked->size() == 1);
    CHECK(asked->at(0).argv ==
          std::vector<std::string>{"task", "run", "Write the report", "--tools"});
    CHECK(asked->at(0).device == "phone");
    // A new task with no folder named works in the first workspace.
    CHECK(asked->at(0).cwd == fixture.workspace);
    // The jobs route starts one the same way; a resume names no folder.
    const HttpResponse resumed =
        fixture.send("POST", "/v1/harness/jobs",
                     nlohmann::json{{"argv", {"task", "resume", "task-20261130-120000"}}}.dump());
    REQUIRE(resumed.status == 202);
    REQUIRE(asked->size() == 2);
    CHECK(asked->at(1).cwd.empty());
    // A folder named sits under a workspace, or the start is refused.
    const HttpResponse outside = fixture.run(
        {{"argv", {"task", "run", "goal"}}, {"cwd", (fixture.home.path() / "elsewhere").string()}});
    CHECK(outside.status == 403);
    CHECK(asked->size() == 2);

    // Refused before it began: the command's exit and words, as a run's.
    const HttpResponse refused =
        fixture.run({{"argv", {"task", "run", "refuse-me", "--tools", "--allow", "write_file"}}});
    REQUIRE(refused.status == 200);
    const nlohmann::json run = parsed(refused);
    CHECK(run["object"] == "harness.run");
    CHECK(run["exit"] == 1);
    CHECK(run["stderr_tail"] == "apogee task: --allow write_file: the config denies it\n");
    // No child ran for any of it.
    CHECK(fixture.recorder->calls.empty());

    // A task's events are followed over the machine route, never the door.
    const HttpResponse attach = fixture.run({{"argv", {"task", "attach", "task-1"}}});
    CHECK(attach.status == 403);
    CHECK(parsed(attach)["error"]["message"].get<std::string>().find("/v1/harness/machine") !=
          std::string::npos);
}

TEST_CASE("a server that serves no task refuses a task's words", "[httpserver][door][59e]") {
    Fixture fixture;
    const HttpResponse refused = fixture.run({{"argv", {"task", "run", "goal"}}});
    CHECK(refused.status == 403);
    CHECK(fixture.recorder->calls.empty());
}

// ---------------------------------------------------------------------------
// An app at the door (59f): held to its command families before the runner,
// its child handed the grant, and the listing answered as its own.
// ---------------------------------------------------------------------------

namespace {

HttpResponse as_app(Fixture& fixture, const std::string& token, std::string method,
                    std::string path, std::string body = {}) {
    HttpRequest out;
    out.method = std::move(method);
    out.path = std::move(path);
    out.remote_address = "192.168.1.20";
    out.headers["host"] = "127.0.0.1:8080";
    out.headers["authorization"] = "Bearer " + token;
    out.body = std::move(body);
    return fixture.mux.dispatch(out);
}

}  // namespace

TEST_CASE("an app's command outside its families is refused, the runner never called",
          "[httpserver][door][59f]") {
    Fixture fixture;
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    scope.commands = {"models list", "apps"};
    const std::string token = apogee::httpserver::mint_app_token();
    (void)fixture.registry.add_app("portfolio", "this machine", scope, token);

    const HttpResponse refused = as_app(fixture, token, "POST", "/v1/harness/run",
                                        nlohmann::json{{"argv", {"chats", "list"}}}.dump());
    CHECK(refused.status == 403);
    CHECK(parsed(refused)["error"]["type"] == "scope_refused");
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find(
              "apps scope portfolio --allow") != std::string::npos);
    const HttpResponse never = as_app(fixture, token, "POST", "/v1/harness/run",
                                      nlohmann::json{{"argv", {"apps", "list"}}}.dump());
    // An administering family is never an app's, whatever its scope says
    // (62g): refused as administering, never asked of its scope.
    CHECK(never.status == 403);
    CHECK(parsed(never)["error"]["type"] == "refused_remotely");
    CHECK(parsed(never)["error"]["door"] == "administer");
    // A job outside them too.
    CHECK(as_app(fixture, token, "POST", "/v1/harness/jobs",
                 nlohmann::json{{"argv", {"models", "pull", "x"}}}.dump())
              .status == 403);
    CHECK(fixture.recorder->calls.empty());

    // Inside them, the runner runs it with the app's grant for its child.
    const HttpResponse ran = as_app(fixture, token, "POST", "/v1/harness/run",
                                    nlohmann::json{{"argv", {"models", "list"}}}.dump());
    CHECK(ran.status == 200);
    REQUIRE(fixture.recorder->calls.size() == 1);
    REQUIRE(fixture.recorder->calls.front().grant.has_value());
    CHECK(fixture.recorder->calls.front().grant->app == "portfolio");
    CHECK(fixture.recorder->calls.front().grant->scope == scope);
    // A device's child is handed its caller alone (62f): who it is, for the
    // audit, with no scope to narrow it by.
    REQUIRE(fixture.run(nlohmann::json{{"argv", {"chats", "list"}}}).status == 200);
    REQUIRE(fixture.recorder->calls.back().grant.has_value());
    CHECK(fixture.recorder->calls.back().grant->kind == "device");
    CHECK(fixture.recorder->calls.back().grant->door == "command");
    CHECK(fixture.recorder->calls.back().grant->app.empty());
    CHECK_FALSE(fixture.recorder->calls.back().grant->is_app());
}

TEST_CASE("an app's command listing is its own classification", "[httpserver][door][59f]") {
    Fixture fixture;
    apogee::secrets::AppScope scope;
    scope.commands = {"models list"};
    const std::string token = apogee::httpserver::mint_app_token();
    (void)fixture.registry.add_app("portfolio", "this machine", scope, token);
    const auto door_of = [](const nlohmann::json& listing, std::string_view words) {
        for (const nlohmann::json& row : listing["data"]) {
            if (row["words"] == words) {
                return row["door"].get<std::string>();
            }
        }
        return std::string{"absent"};
    };
    const nlohmann::json app = parsed(as_app(fixture, token, "GET", "/v1/harness/commands"));
    CHECK(door_of(app, "models list") == "command");
    CHECK(door_of(app, "chats list") == "refused");
    CHECK(door_of(app, "devices list") == "administer");
    const nlohmann::json device = parsed(fixture.send("GET", "/v1/harness/commands"));
    CHECK(door_of(device, "chats list") == "command");
}

TEST_CASE(
    "a command through the door is recorded by its verb words and the device, never its "
    "arguments (62f)",
    "[httpserver][door][audit][62f]") {
    Fixture fixture;
    const std::filesystem::path dir = fixture.home.path() / "audit";
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    REQUIRE(fixture.run(nlohmann::json{{"argv", {"chats", "show", "argument-lynx-4471"}}}).status ==
            200);
    // A refused verb is recorded refused, by its words.
    CHECK(fixture.run(nlohmann::json{{"argv", {"reset", "--yes", "argument-lynx-4471"}}}).status >=
          400);
    apogee::audit::close();
    std::vector<nlohmann::json> entries;
    for (const auto& item : std::filesystem::directory_iterator(dir)) {
        std::ifstream in{item.path(), std::ios::binary};
        for (std::string line; std::getline(in, line);) {
            CHECK(line.find("lynx") == std::string::npos);
            CHECK(line.find(fixture.token) == std::string::npos);
            entries.push_back(nlohmann::json::parse(line));
        }
    }
    REQUIRE(entries.size() == 2);
    CHECK(entries.at(0).at("door") == "command");
    CHECK(entries.at(0).at("action") == "POST /v1/harness/run");
    CHECK(entries.at(0).at("actor").at("kind") == "device");
    CHECK(entries.at(0).at("actor").at("name") == "phone");
    CHECK(entries.at(0).at("actor").at("peer") == "192.168.1.20");
    CHECK(entries.at(0).at("target") == nlohmann::json::array({"chats show"}));
    CHECK(entries.at(0).at("outcome") == "ok");
    CHECK(entries.at(1).at("outcome") == "refused");
    CHECK(entries.at(1).at("target") == nlohmann::json::array({"reset"}));
}

namespace {

/// The door's matrix (62g): who runs which class, the runner the witness.
struct Caller {
    std::string label;
    std::string token;
    bool app = false;
};

}  // namespace

TEST_CASE("administering runs only for a marked device: the caller-by-class matrix",
          "[httpserver][door][62g]") {
    Fixture fixture;
    (void)fixture.registry.add("dev", "desktop", "apd_62g-marked-device-token");
    REQUIRE(fixture.registry.set_admin("dev", true).changed);
    apogee::secrets::AppScope widest;
    widest.backends = {"mock"};
    widest.commands = {"models", "chats", "mcp", "providers", "check", "knowledge"};
    const std::string app_token = apogee::httpserver::mint_app_token();
    (void)fixture.registry.add_app("portfolio", "this machine", widest, app_token);
    const std::vector<Caller> callers{{"unmarked", fixture.token, false},
                                      {"marked", "apd_62g-marked-device-token", false},
                                      {"app", app_token, true}};
    const std::vector<std::vector<std::string>> administering{
        {"config", "set-permission", "run_command", "allow"},
        {"auth", "clear", "openai"},
        {"mcp", "create", "x"},
        {"check", "--fix"},
        {"providers", "scan", "--register"},
        {"devices", "revoke", "phone"},
        {"serve", "status"},
        {"audit", "list"}};
    const std::vector<std::vector<std::string>> local_only{{"devices", "admin", "dev", "on"},
                                                           {"devices", "pair"},
                                                           {"apps", "pair"},
                                                           {"serve"},
                                                           {"serve", "service", "restart"}};
    for (const Caller& caller : callers) {
        const auto send = [&](const std::vector<std::string>& argv) {
            HttpRequest out;
            out.method = "POST";
            out.path = "/v1/harness/run";
            // Loopback too: the door judges the credential, never the peer.
            out.remote_address = "127.0.0.1";
            out.headers["host"] = "127.0.0.1:8080";
            out.headers["authorization"] = "Bearer " + caller.token;
            out.body = nlohmann::json{{"argv", argv}}.dump();
            return fixture.mux.dispatch(out);
        };
        INFO(caller.label);
        // A Command row runs for every caller (an app within its scope).
        fixture.recorder->calls.clear();
        CHECK(send({"models", "list"}).status == 200);
        CHECK(fixture.recorder->calls.size() == 1);
        for (const std::vector<std::string>& argv : administering) {
            fixture.recorder->calls.clear();
            const HttpResponse response = send(argv);
            INFO(argv.at(0) << " " << argv.at(1));
            if (caller.label == "marked") {
                CHECK(response.status == 200);
                CHECK(fixture.recorder->calls.size() == 1);
                continue;
            }
            CHECK(response.status == 403);
            CHECK(parsed(response)["error"]["type"] == "refused_remotely");
            CHECK(parsed(response)["error"]["door"] == "administer");
            const std::string message = parsed(response)["error"]["message"];
            CHECK(message.find(caller.app ? "an app never administers it"
                                          : "devices admin phone on") != std::string::npos);
            CHECK(message.find(caller.token) == std::string::npos);
            CHECK(fixture.recorder->calls.empty());
        }
        for (const std::vector<std::string>& argv : local_only) {
            fixture.recorder->calls.clear();
            INFO(argv.front());
            CHECK(send(argv).status == 403);
            CHECK(fixture.recorder->calls.empty());
        }
    }
}

TEST_CASE("a mark turned off between two requests refuses the second, and a job is held alike",
          "[httpserver][door][62g]") {
    Fixture fixture;
    REQUIRE(fixture.registry.set_admin("phone", true).changed);
    const nlohmann::json asked{{"argv", {"config", "set-default", "mock"}}};
    CHECK(fixture.run(asked).status == 200);
    REQUIRE(fixture.registry.set_admin("phone", false).changed);
    fixture.recorder->calls.clear();
    const HttpResponse refused = fixture.run(asked);
    CHECK(refused.status == 403);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find(
              "'config set-default' administers this server") != std::string::npos);
    CHECK(fixture.send("POST", "/v1/harness/jobs", asked.dump()).status == 403);
    CHECK(fixture.recorder->calls.empty());
}

TEST_CASE("the command listing says, for the asking caller, whether each row would run",
          "[httpserver][door][62g]") {
    Fixture fixture;
    const auto row_of = [](const nlohmann::json& listing, std::string_view words) {
        for (const nlohmann::json& row : listing["data"]) {
            if (row["words"] == words) {
                return row;
            }
        }
        return nlohmann::json{};
    };
    const nlohmann::json unmarked = parsed(fixture.send("GET", "/v1/harness/commands"));
    CHECK(row_of(unmarked, "config set-permission")["door"] == "administer");
    CHECK(row_of(unmarked, "config set-permission")["runs"] == false);
    CHECK(row_of(unmarked, "config set-permission")["reason"].get<std::string>().find(
              "devices admin phone on") != std::string::npos);
    CHECK(row_of(unmarked, "check --fix")["door"] == "administer");
    CHECK(row_of(unmarked, "models list")["runs"] == true);
    CHECK(row_of(unmarked, "devices pair")["runs"] == false);
    REQUIRE(fixture.registry.set_admin("phone", true).changed);
    const nlohmann::json marked = parsed(fixture.send("GET", "/v1/harness/commands"));
    CHECK(row_of(marked, "config set-permission")["runs"] == true);
    CHECK(row_of(marked, "serve status")["runs"] == true);
    CHECK(row_of(marked, "serve service restart")["runs"] == false);
}

TEST_CASE("an administering request and its refusal are audited by device name",
          "[httpserver][door][audit][62g]") {
    Fixture fixture;
    const std::filesystem::path dir = fixture.home.path() / "audit";
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    CHECK(
        fixture.run(nlohmann::json{{"argv", {"config", "set-permission", "run_command", "allow"}}})
            .status == 403);
    (void)fixture.registry.set_admin("phone", true);
    CHECK(
        fixture.run(nlohmann::json{{"argv", {"config", "set-permission", "run_command", "allow"}}})
            .status == 200);
    apogee::audit::close();
    std::vector<nlohmann::json> entries;
    for (const auto& item : std::filesystem::directory_iterator(dir)) {
        std::ifstream in{item.path(), std::ios::binary};
        for (std::string line; std::getline(in, line);) {
            CHECK(line.find(fixture.token) == std::string::npos);
            CHECK(line.find("run_command") == std::string::npos);
            entries.push_back(nlohmann::json::parse(line));
        }
    }
    REQUIRE(entries.size() == 2);
    CHECK(entries.at(0).at("actor").at("name") == "phone");
    CHECK(entries.at(0).at("outcome") == "refused");
    CHECK(entries.at(0).at("reason") == "refused_remotely");
    CHECK(entries.at(0).at("target") == nlohmann::json::array({"config set-permission"}));
    CHECK(entries.at(1).at("actor").at("name") == "phone");
    CHECK(entries.at(1).at("outcome") == "ok");
    CHECK(entries.at(1).at("target") == nlohmann::json::array({"config set-permission"}));
}
