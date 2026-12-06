#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "backends/factory.h"
#include "cli/suite_residency.h"
#include "cli/task_cmd.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "harness/harness.h"
#include "httpserver/scope_file.h"
#include "httpserver/served_tasks.h"
#include "support/cli_home.h"
#include "tasks/event_log.h"
#include "tasks/ledger.h"
#include "tasks/runner.h"
#include "tasks/task.h"

/// The served task (59e) end to end in process: `serve`'s host running
/// `task run` and `task resume` through the verb's own open function on the
/// server's config, Harness and providers -- the run going on after its start
/// answered, in the folder it was given, its tools acting there; a grant past
/// the server's ceiling refused naming the rule; a halt and a cancel left by
/// another process (the command door's `task halt`, `task cancel`) taken;
/// `serve` stopping cancelling it, resumable; and a device's attach from a
/// cursor equal to the log, ending at `task_finished`.
namespace {

namespace fs = std::filesystem;
namespace t = apogee::tasks;
namespace cmd = apogee::commands;
using apogee::httpserver::ServedTaskHooks;
using apogee::httpserver::ServedTaskRequest;
using apogee::httpserver::ServedTasks;
using apogee::httpserver::ServedTasksOptions;
using apogee::httpserver::ServedTaskStart;
using namespace std::chrono_literals;

/// A server: a home whose one mock backend answers from `turns`, with the
/// config, Harness and providers `serve` would hold, and its task host.
struct Server {
    explicit Server(const std::string& turns, const std::string& extra = {})
        : home{"backends:\n  m:\n    type: mock\nmodels:\n  default: m\n"} {
        const fs::path script = home.home() / "script.json";
        std::ofstream{script} << R"({"turns": [)" << turns << "]}";
        fs::create_directories(folder());
        std::ofstream{home.config_path()}
            << "backends:\n  m:\n    type: mock\n    model_path: " << script.string()
            << "\nmodels:\n  default: m\nmemory:\n  recall: false\n"
            << extra;
        config = apogee::harness::load_config(home.config_path());
        harness.emplace(config);
        apogee::backends::BuildOptions options;
        options.config_path = home.config_path();
        built.emplace(apogee::backends::build_providers(*harness, options));
        server = cmd::ServedTaskServer{.config = &config,
                                       .config_path = home.config_path(),
                                       .harness = &*harness,
                                       .built = &*built};
        context.config_path = home.config_path().string();
        tasks.emplace(ServedTasksOptions{
            .run =
                [this](const ServedTaskRequest& asked, const ServedTaskHooks& hooks) {
                    return cmd::run_served_task(context, cmd::machine_budget, server, asked, hooks);
                },
            .on_log = {}});
    }

    ~Server() {
        tasks.reset();  // every run stopped and joined before the server goes
    }

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    /// A workspace folder, as `serve --workspace` names one.
    [[nodiscard]] fs::path folder() const {
        return home.home() / "space";
    }

    [[nodiscard]] fs::path root() const {
        return home.home() / "tasks";
    }

    ServedTaskStart start(std::vector<std::string> argv, fs::path cwd = {}) {
        return tasks->start(
            ServedTaskRequest{.argv = std::move(argv), .cwd = std::move(cwd), .device = "phone"});
    }

    [[nodiscard]] t::Task task(const std::string& id) const {
        std::string error;
        std::optional<t::Task> loaded = t::load_task(root(), id, error);
        REQUIRE(loaded.has_value());
        return *loaded;
    }

    /// Waits until no run is going, 20 s at most.
    void wait_idle() {
        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while (tasks->running() > 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(10ms);
        }
        REQUIRE(tasks->running() == 0);
    }

    /// Waits until the task's ledger says `status`, 20 s at most.
    void wait_status(const std::string& id, std::string_view status) {
        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while (std::chrono::steady_clock::now() < deadline) {
            std::string error;
            const std::optional<t::Task> loaded = t::load_task(root(), id, error);
            if (loaded.has_value() && loaded->status == status) {
                return;
            }
            std::this_thread::sleep_for(10ms);
        }
        FAIL("task " << id << " never reached " << status);
    }

    apogee::testing::CliHome home;
    apogee::harness::Config config;
    std::optional<apogee::harness::Harness> harness;
    std::optional<apogee::backends::BuildResult> built;
    cmd::ServedTaskServer server;
    cmd::RootContext context;
    std::optional<ServedTasks> tasks;
};

/// The lines `attach_task_stream` sends, parsed.
std::vector<nlohmann::json> attached(const std::string& id, std::int64_t after,
                                     std::string* refused = nullptr) {
    std::vector<nlohmann::json> lines;
    const std::string said = cmd::attach_task_stream(id, after, [&lines](std::string_view line) {
        lines.push_back(nlohmann::json::parse(line));
        return true;
    });
    if (refused != nullptr) {
        *refused = said;
    }
    return lines;
}

/// A slow plan, a slow round, done.
constexpr const char* kSlow = R"({"text": "1. Think.", "delay_ms": 300},
    {"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 300})";

}  // namespace

TEST_CASE("a served task runs on after its start answered, finishes, and attaches from a cursor",
          "[commands][task][served][59e]") {
    Server server{kSlow};
    const ServedTaskStart started =
        server.start({"task", "run", "Find the answer", "--require", "42"}, server.folder());
    REQUIRE_FALSE(started.task_id.empty());
    // The start answered while the plan still runs: whoever asked may go.
    CHECK(server.task(started.task_id).status == t::kPlanning);
    CHECK(server.tasks->running() == 1);
    // A device attaching mid-run gets what it missed, then the live lines,
    // ending at task_finished.
    const std::vector<nlohmann::json> live = attached(started.task_id, 0);
    REQUIRE_FALSE(live.empty());
    CHECK(live.front()["type"] == "task_attached");
    CHECK(live.back()["type"] == "task_finished");
    server.wait_idle();
    const t::Task done = server.task(started.task_id);
    CHECK(done.status == t::kDone);
    CHECK(fs::equivalent(done.working_directory, server.folder()));

    // From a cursor: exactly the log's lines after it, each with its seq.
    const t::LogRead log = t::read_after(server.root(), started.task_id, 0);
    REQUIRE(log.last_seq > 3);
    const std::vector<nlohmann::json> rest = attached(started.task_id, 3);
    REQUIRE(rest.size() == log.lines.size() - 3 + 1);
    CHECK(rest.front()["after"] == 3);
    CHECK(rest.front()["live"] == false);
    for (std::size_t i = 1; i < rest.size(); ++i) {
        nlohmann::json line = rest[i];
        CHECK(line["seq"] == static_cast<std::int64_t>(i) + 3);
        line.erase("seq");
        CHECK(line == nlohmann::json::parse(log.lines[i + 2].line));
    }
    // The reconstruction's end is the task's final view.
    std::string status;
    std::string err;
    REQUIRE(server.home.run({"task", "status", started.task_id, "--output-format", "json"}, &status,
                            &err) == 0);
    CHECK(rest.back()["task"] == nlohmann::json::parse(status));
}

TEST_CASE("a served task's tools act in its own folder", "[commands][task][served][59e]") {
    Server server{R"({"text": "1. Write it."},
        {"text": "", "tool_calls": [{"name": "write_file",
          "arguments": {"path": "out.txt", "content": "the report"}}]},
        {"text": "Written.\nTASK STATUS: DONE"})"};
    const ServedTaskStart started =
        server.start({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--require-file", "out.txt"},
                     server.folder());
    REQUIRE_FALSE(started.task_id.empty());
    server.wait_idle();
    CHECK(server.task(started.task_id).status == t::kDone);
    std::ifstream written{server.folder() / "out.txt"};
    std::string text;
    std::getline(written, text);
    CHECK(text == "the report");
}

TEST_CASE("a served task's grant past the server's ceiling is refused naming the rule",
          "[commands][task][served][59e]") {
    Server server{kSlow, "permissions:\n  delete_file: deny\n"};
    const ServedTaskStart refused = server.start(
        {"task", "run", "Tidy up", "--tools", "--allow", "delete_file"}, server.folder());
    CHECK(refused.task_id.empty());
    CHECK(refused.exit == 1);
    CHECK(refused.stderr_tail.find("--allow delete_file: the config says permissions.delete_file: "
                                   "deny -- a task's grant is never wider than the config") !=
          std::string::npos);
    CHECK(t::list_tasks(server.root()).empty());
    // Words the verb refuses are refused the same way.
    const ServedTaskStart bad = server.start({"task", "run", "x", "--rounds", "0"});
    CHECK(bad.task_id.empty());
    CHECK(bad.exit == 1);
    CHECK(bad.stderr_tail.find("--rounds") != std::string::npos);
}

TEST_CASE("a served task takes a halt and a cancel from another process, and resumes",
          "[commands][task][served][59e]") {
    // Every turn slow and every answer done, however many a stop spends.
    std::string turns;
    for (int i = 0; i < 8; ++i) {
        turns += std::string{i == 0 ? "" : ","} +
                 R"({"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 400})";
    }
    Server server{turns};
    const ServedTaskStart started =
        server.start({"task", "run", "Find the answer", "--require", "42"}, server.folder());
    REQUIRE_FALSE(started.task_id.empty());
    // What `task cancel` run through the command door does.
    CHECK(cmd::request_task_stop(started.task_id, t::Request::Cancel).find("asked task") == 0);
    server.wait_idle();
    CHECK(server.task(started.task_id).status == t::kCancelled);

    // Resumed from a device: where it was started, to done.
    const ServedTaskStart resumed = server.start({"task", "resume", started.task_id});
    CHECK(resumed.task_id == started.task_id);
    CHECK(cmd::request_task_stop(started.task_id, t::Request::Halt).find("asked task") == 0);
    server.wait_idle();
    CHECK(server.task(started.task_id).status == t::kHalted);
    REQUIRE(server.start({"task", "resume", started.task_id}).task_id == started.task_id);
    server.wait_idle();
    CHECK(server.task(started.task_id).status == t::kDone);
    // One log across every run of it, its last line the end.
    const t::LogRead log = t::read_after(server.root(), started.task_id, 0);
    REQUIRE_FALSE(log.lines.empty());
    CHECK(t::is_task_finished(log.lines.back().line));
}

TEST_CASE("serve stopping cancels its running task, which a device resumes later",
          "[commands][task][served][59e]") {
    Server server{R"({"text": "1. Think.", "delay_ms": 2000},
        {"text": "It is 42.\nTASK STATUS: DONE"})"};
    const ServedTaskStart started =
        server.start({"task", "run", "Find the answer", "--require", "42"}, server.folder());
    REQUIRE_FALSE(started.task_id.empty());
    server.tasks->stop_all();
    const t::Task stopped = server.task(started.task_id);
    CHECK(stopped.status == t::kCancelled);
    CHECK(t::resume_refusal(stopped).empty());
}

// ---------------------------------------------------------------------------
// An app's served task (59f): held to its kinds, backends and classes,
// recorded as its own, and reached by that app alone.
// ---------------------------------------------------------------------------

namespace {

std::optional<apogee::httpserver::ScopeGrant> app_grant(std::string name,
                                                        std::vector<std::string> tasks,
                                                        std::vector<std::string> tools = {}) {
    return apogee::httpserver::ScopeGrant{
        .app = std::move(name),
        .device = "this machine",
        .scope = apogee::secrets::AppScope{
            .backends = {"m"}, .tools = std::move(tools), .tasks = std::move(tasks)}};
}

}  // namespace

TEST_CASE("an app's task outside its kinds is refused, and one inside is its own",
          "[commands][task][served][59f]") {
    Server server{kSlow};
    // No task kind granted: refused before anything begins.
    const ServedTaskStart refused =
        server.tasks->start(ServedTaskRequest{.argv = {"task", "run", "Find the answer"},
                                              .cwd = server.folder(),
                                              .device = "portfolio",
                                              .grant = app_grant("portfolio", {})});
    CHECK(refused.task_id.empty());
    CHECK(refused.stderr_tail.find("task:goal") != std::string::npos);
    // A backend outside its scope too.
    const ServedTaskStart elsewhere = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Find the answer", "--model", "other"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = app_grant("portfolio", {"goal"})});
    CHECK(elsewhere.task_id.empty());
    CHECK(elsewhere.stderr_tail.find("backend:other") != std::string::npos);
    // A grant of a class it does not hold names nothing the task has.
    const ServedTaskStart writes = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Write it", "--tools", "--allow", "write_file"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = app_grant("portfolio", {"goal"}, {"read"})});
    CHECK(writes.task_id.empty());

    const ServedTaskStart started = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Find the answer", "--require", "42"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = app_grant("portfolio", {"goal"})});
    REQUIRE_FALSE(started.task_id.empty());
    server.wait_idle();
    const t::Task done = server.task(started.task_id);
    CHECK(done.status == t::kDone);
    CHECK(done.policy.started_via == "app:portfolio");

    // Another app cannot resume it: as a task that is not there.
    const ServedTaskStart other =
        server.tasks->start(ServedTaskRequest{.argv = {"task", "resume", started.task_id},
                                              .device = "notes",
                                              .grant = app_grant("notes", {"goal"})});
    CHECK(other.task_id.empty());
    CHECK(other.stderr_tail.find("no task '" + started.task_id + "'") != std::string::npos);
}

TEST_CASE("under an app's grant the task verbs reach only its own tasks",
          "[commands][task][served][59f]") {
    Server server{kSlow};
    const ServedTaskStart mine = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Find the answer", "--require", "42"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = app_grant("portfolio", {"goal"})});
    REQUIRE_FALSE(mine.task_id.empty());
    server.wait_idle();
    const ServedTaskStart persons =
        server.start({"task", "run", "Find the answer", "--require", "42"}, server.folder());
    REQUIRE_FALSE(persons.task_id.empty());
    server.wait_idle();

    // A door child started for the app reads its grant, as `--scope-file`.
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(*app_grant("portfolio", {"goal"}), server.home.home(),
                                             error);
    REQUIRE(file != nullptr);
    std::string out;
    std::string err;
    REQUIRE(server.home.run(
                {"--scope-file", file->path().string(), "task", "list", "--output-format", "json"},
                &out, &err) == 0);
    CHECK(out.find(mine.task_id) != std::string::npos);
    CHECK(out.find(persons.task_id) == std::string::npos);
    out.clear();
    err.clear();
    CHECK(
        server.home.run({"--scope-file", file->path().string(), "task", "status", persons.task_id},
                        &out, &err) != 0);
    CHECK(err.find("no task '" + persons.task_id + "'") != std::string::npos);
    // Without the grant, the person sees both.
    out.clear();
    REQUIRE(server.home.run({"task", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(out.find(persons.task_id) != std::string::npos);
    CHECK(out.find(mine.task_id) != std::string::npos);
}

TEST_CASE("a task is its app's by id, and a renamed app still reaches what it started by name",
          "[commands][task][served][62h]") {
    Server server{kSlow};
    // An app with an id writes its id; one from before ids (no id) its name.
    std::optional<apogee::httpserver::ScopeGrant> with_id = app_grant("portfolio", {"goal"});
    with_id->id = "a1b2c3d4";
    const ServedTaskStart by_id = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Find the answer", "--require", "42"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = with_id});
    REQUIRE_FALSE(by_id.task_id.empty());
    server.wait_idle();
    CHECK(server.task(by_id.task_id).policy.started_via == "app:a1b2c3d4");
    const ServedTaskStart by_name = server.tasks->start(
        ServedTaskRequest{.argv = {"task", "run", "Find the answer", "--require", "42"},
                          .cwd = server.folder(),
                          .device = "portfolio",
                          .grant = app_grant("portfolio", {"goal"})});
    REQUIRE_FALSE(by_name.task_id.empty());
    server.wait_idle();
    CHECK(server.task(by_name.task_id).policy.started_via == "app:portfolio");

    // Renamed: the same id, the old name kept as a former one. Both tasks are
    // still its own, through its scope file as through the server.
    apogee::httpserver::ScopeGrant renamed = *with_id;
    renamed.app = "job-hunter";
    renamed.aliases = {"portfolio"};
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(renamed, server.home.home(), error);
    REQUIRE(file != nullptr);
    const std::optional<apogee::httpserver::ScopeGrant> read =
        apogee::httpserver::read_scope_file(file->path(), error);
    REQUIRE(read.has_value());
    CHECK(read->id == "a1b2c3d4");
    CHECK(read->aliases == std::vector<std::string>{"portfolio"});
    std::string out;
    std::string err;
    REQUIRE(server.home.run(
                {"--scope-file", file->path().string(), "task", "list", "--output-format", "json"},
                &out, &err) == 0);
    CHECK(out.find(by_id.task_id) != std::string::npos);
    CHECK(out.find(by_name.task_id) != std::string::npos);
    const ServedTaskStart resumed = server.tasks->start(ServedTaskRequest{
        .argv = {"task", "resume", by_name.task_id}, .device = "job-hunter", .grant = renamed});
    CHECK(resumed.stderr_tail.find("no task") == std::string::npos);
    server.wait_idle();
    // Another app, never named so, reaches neither.
    out.clear();
    const std::unique_ptr<apogee::httpserver::ScopeFile> stranger =
        apogee::httpserver::ScopeFile::write(*app_grant("notes", {"goal"}), server.home.home(),
                                             error);
    REQUIRE(stranger != nullptr);
    REQUIRE(server.home.run({"--scope-file", stranger->path().string(), "task", "list",
                             "--output-format", "json"},
                            &out, &err) == 0);
    CHECK(out.find(by_id.task_id) == std::string::npos);
    CHECK(out.find(by_name.task_id) == std::string::npos);
}

// ---------------------------------------------------------------------------
// A task's controls are its person's (63d): halt and cancel by them or the
// owner, resume by them alone, anyone else refused as for an id that is not
// there; who stopped it kept in its ledger and said in its reason.
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kAlice = "p_a11ce63d";

/// Alice's task, its run gone: a ledger in her folder, still `running`.
t::Task alices_task(const std::string& id) {
    REQUIRE(apogee::harness::seed_person(kAlice).ok());
    t::Task task;
    task.id = id;
    task.goal = "ALICE-GOAL-63D";
    task.status = std::string{t::kRunning};
    task.policy.started_by = std::string{kAlice};
    task.created_at = task.updated_at = "2026-12-06T10:00:00Z";
    REQUIRE(t::save_task(apogee::harness::tasks_dir_of(kAlice), task).empty());
    return task;
}

t::Task load_from(const fs::path& root, const std::string& id) {
    std::string error;
    std::optional<t::Task> loaded = t::load_task(root, id, error);
    REQUIRE(loaded.has_value());
    return *loaded;
}

std::string refusal(const std::string& id, t::Request request, const cmd::TaskController& by) {
    try {
        (void)cmd::request_task_stop(id, request, by);
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return {};
}

const cmd::TaskController kAliceOnPhone{
    .person = std::string{kAlice}, .name = "Alice", .device = "Alice's iPhone"};
const cmd::TaskController kBobOnPhone{.person = "p_b0b63d", .name = "Bob", .device = "Bob's phone"};
const cmd::TaskController kOwnerOnPhone{.person = {}, .name = "Owner", .device = "Owner's phone"};

}  // namespace

TEST_CASE("a member's task is halted or cancelled by them or the owner, and by no one else",
          "[commands][task][served][63d]") {
    const Server server{kSlow};
    const t::Task hers = alices_task("task-20261206-100000");
    const fs::path root = apogee::harness::tasks_dir_of(kAlice);

    // Another member: the same words for her real task and a made-up id.
    CHECK(refusal(hers.id, t::Request::Halt, kBobOnPhone) == "no task '" + hers.id + "' of yours");
    CHECK(refusal("task-20261206-100001", t::Request::Halt, kBobOnPhone) ==
          "no task 'task-20261206-100001' of yours");
    CHECK(refusal(hers.id, t::Request::Cancel, kBobOnPhone) ==
          "no task '" + hers.id + "' of yours");
    CHECK(load_from(root, hers.id).status == t::kRunning);

    // The owner halts it, from their phone: named in the ledger and reason.
    CHECK(cmd::request_task_stop(hers.id, t::Request::Halt, kOwnerOnPhone) ==
          "task " + hers.id + " halted");
    const t::Task halted = load_from(root, hers.id);
    CHECK(halted.status == t::kHalted);
    REQUIRE(halted.stopped_by.has_value());
    CHECK(halted.stopped_by->person.empty());
    CHECK(halted.stopped_by->device == "Owner's phone");
    CHECK(halted.reason == "halted by Owner on Owner's phone while no process ran it");

    // She cancels it herself.
    CHECK(cmd::request_task_stop(hers.id, t::Request::Cancel, kAliceOnPhone) ==
          "task " + hers.id + " cancelled");
    const t::Task cancelled = load_from(root, hers.id);
    CHECK(cancelled.status == t::kCancelled);
    REQUIRE(cancelled.stopped_by.has_value());
    CHECK(cancelled.stopped_by->person == kAlice);
    CHECK(cancelled.reason == "cancelled by Alice on Alice's iPhone while no process ran it");
}

TEST_CASE("a halt at the server Mac is the owner's, said as before",
          "[commands][task][served][63d]") {
    Server server{kSlow};
    t::Task mine;
    mine.id = "task-20261206-110000";
    mine.goal = "mine";
    mine.status = std::string{t::kRunning};
    mine.created_at = mine.updated_at = "2026-12-06T11:00:00Z";
    REQUIRE(t::save_task(server.root(), mine).empty());
    const cmd::TaskController here = cmd::process_task_controller();
    CHECK(here.person.empty());
    CHECK(here.device == "this Mac");
    CHECK(cmd::request_task_stop(mine.id, t::Request::Halt) == "task " + mine.id + " halted");
    const t::Task halted = server.task(mine.id);
    CHECK(halted.reason == "halted by 'apogee task halt' while no process ran it");
    REQUIRE(halted.stopped_by.has_value());
    CHECK(halted.stopped_by->device == "this Mac");
}

TEST_CASE("a running task halted from a device names who halted it",
          "[commands][task][served][63d]") {
    std::string turns;
    for (int i = 0; i < 4; ++i) {
        turns += std::string{i == 0 ? "" : ","} +
                 R"({"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 400})";
    }
    Server server{turns};
    const ServedTaskStart started =
        server.start({"task", "run", "Find the answer", "--require", "42"}, server.folder());
    REQUIRE_FALSE(started.task_id.empty());
    CHECK(cmd::request_task_stop(started.task_id, t::Request::Halt, kOwnerOnPhone)
              .starts_with("asked task"));
    server.wait_idle();
    const t::Task halted = server.task(started.task_id);
    CHECK(halted.status == t::kHalted);
    CHECK(halted.reason.starts_with("halted by Owner on Owner's phone "));
    REQUIRE(halted.stopped_by.has_value());
    CHECK(halted.stopped_by->name == "Owner");
}

TEST_CASE("only a task's person resumes it; another member is refused as for no task",
          "[commands][task][served][63d]") {
    Server server{kSlow};
    const t::Task hers = alices_task("task-20261206-120000");
    apogee::httpserver::ScopeGrant bob{.device = "Bob's phone",
                                       .kind = "device",
                                       .person = "p_b0b63d",
                                       .held = true,
                                       .person_name = "Bob"};
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(bob, server.home.home(), error);
    REQUIRE(file != nullptr);
    for (const std::string& id : {hers.id, std::string{"task-20261206-120001"}}) {
        std::string out;
        std::string err;
        CHECK(server.home.run({"--scope-file", file->path().string(), "task", "resume", id}, &out,
                              &err) != 0);
        CHECK(err.find("no task '" + id + "' of yours") != std::string::npos);
    }
    // The owner may halt it, but never resume it: that runs on her grants.
    const ServedTaskStart owner = server.start({"task", "resume", hers.id});
    CHECK(owner.task_id.empty());
    CHECK(owner.stderr_tail.find("no task '" + hers.id + "'") != std::string::npos);
}
