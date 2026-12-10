#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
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

// ---------------------------------------------------------------------------
// Tasks per person (63e): a member's task with no free slot waits, said in
// its log, and the server's dispatcher starts it when a slot frees -- the
// owner's own slot never taken by a member, the members' order fair, a
// waiting task cancelled never run, and a raised limit or a restart
// starting what waits. Every task is found by its id, every wait has a
// deadline.
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kQAlice = "p_a11ce63e";
constexpr std::string_view kQBob = "p_b0b63e";

/// One answer, done, slow enough that a second task finds the slot busy.
std::string slow_done(int count, int delay_ms) {
    std::string turns;
    for (int i = 0; i < count; ++i) {
        turns += std::string{i == 0 ? "" : ","} +
                 R"({"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": )" +
                 std::to_string(delay_ms) + "}";
    }
    return turns;
}

apogee::httpserver::ScopeGrant member(std::string_view person, std::string_view name) {
    REQUIRE(apogee::harness::seed_person(person).ok());
    return apogee::httpserver::ScopeGrant{
        .device = std::string{name} + "'s phone",
        .scope = apogee::secrets::AppScope{.backends = {"m"}, .tasks = {"goal"}},
        .kind = "device",
        .person = std::string{person},
        .held = true,
        .keeps = true,
        .person_name = std::string{name}};
}

/// A server whose task host has the dispatcher `serve` wires: the queue
/// looked at through `queue_pass`, each start resumed under the grant of
/// the person it belongs to, at the limits `limits` says now.
struct QueueServer {
    explicit QueueServer(const std::string& turns, const std::string& extra = {})
        : base{turns, extra}, current{&base.config} {
        grants[std::string{kQAlice}] = member(kQAlice, "Alice");
        grants[std::string{kQBob}] = member(kQBob, "Bob");
        open();
    }

    ~QueueServer() {
        base.tasks.reset();  // the dispatcher and every run gone before what they use
    }

    QueueServer(const QueueServer&) = delete;
    QueueServer& operator=(const QueueServer&) = delete;
    QueueServer(QueueServer&&) = delete;
    QueueServer& operator=(QueueServer&&) = delete;

    void open() {
        base.tasks.reset();
        ServedTasksOptions options;
        options.run = [this](const ServedTaskRequest& asked, const ServedTaskHooks& hooks) {
            cmd::ServedTaskServer now = base.server;
            {
                const std::lock_guard lock{mutex};
                now.config = current;
            }
            return cmd::run_served_task(base.context, cmd::machine_budget, now, asked, hooks);
        };
        options.on_log = [this](const std::string& line) {
            const std::lock_guard lock{mutex};
            log.push_back(line);
        };
        options.waiting = [this]() {
            std::vector<ServedTaskRequest> out;
            t::SlotLimits now;
            {
                const std::lock_guard lock{mutex};
                now = t::slot_limits(current->tasks);
            }
            for (const cmd::QueuedStart& start : cmd::queue_pass(now, told)) {
                ServedTaskRequest asked{
                    .argv = {"task", "resume", start.id}, .cwd = {}, .device = "queue"};
                asked.from_queue = true;
                if (!start.person.empty()) {
                    asked.grant = grants.at(start.person);
                }
                out.push_back(std::move(asked));
            }
            return out;
        };
        options.poll = 50ms;
        base.tasks.emplace(std::move(options));
    }

    ServedTaskStart start(std::string_view person, const std::string& goal) {
        ServedTaskRequest asked{.argv = {"task", "run", goal, "--require", "42"},
                                .cwd = base.folder(),
                                .device = "phone"};
        if (!person.empty()) {
            asked.grant = grants.at(std::string{person});
        }
        return base.tasks->start(asked);
    }

    [[nodiscard]] static fs::path root_of(std::string_view person) {
        return apogee::harness::tasks_dir_of(person);
    }

    [[nodiscard]] static t::Task task(std::string_view person, const std::string& id) {
        return load_from(root_of(person), id);
    }

    /// The order the queue started waiting tasks in, by id. A device's own
    /// start is logged too, queued or not, and an id is unique only within
    /// its person's folder (two people's first tasks in one second share
    /// one), so only the queue's lines say who got a free slot first.
    [[nodiscard]] std::vector<std::string> queue_started_order() {
        const std::lock_guard lock{mutex};
        constexpr std::string_view kQueueStarted{"device queue started task "};
        std::vector<std::string> order;
        for (const std::string& line : log) {
            if (line.starts_with(kQueueStarted)) {
                order.push_back(line.substr(kQueueStarted.size()));
            }
        }
        return order;
    }

    Server base;
    std::map<std::string, apogee::httpserver::ScopeGrant> grants;
    std::map<std::string, std::optional<int>> told;
    std::mutex mutex;
    std::vector<std::string> log;
    /// The config serving now, as a reload swaps `serve`'s snapshot: each
    /// one kept, since a run holds the one it started on.
    const apogee::harness::Config* current;
    std::list<apogee::harness::Config> reloaded;

    /// A reload setting `tasks.member_slots` (62b), then the kick `serve`
    /// gives its dispatcher.
    void reload_member_slots(int slots) {
        {
            const std::lock_guard lock{mutex};
            reloaded.push_back(*current);
            reloaded.back().tasks.member_slots = slots;
            current = &reloaded.back();
        }
        base.tasks->kick();
    }

    /// Waits until `person`'s task `id` says `status`, 30 s at most; on
    /// failure says what it said and what the server logged.
    void wait_for(std::string_view person, const std::string& id, std::string_view status) {
        const auto deadline = std::chrono::steady_clock::now() + 30s;
        std::string last;
        while (std::chrono::steady_clock::now() < deadline) {
            std::string error;
            const std::optional<t::Task> loaded = t::load_task(root_of(person), id, error);
            last = loaded.has_value() ? loaded->status : error;
            if (last == status) {
                return;
            }
            std::this_thread::sleep_for(10ms);
        }
        const std::lock_guard lock{mutex};
        for (const std::string& line : log) {
            UNSCOPED_INFO(line);
        }
        FAIL("task " << id << " never reached " << status << " (last: " << last << ")");
    }
};

/// The types of `person`'s task `id`'s logged lines, in order.
std::vector<nlohmann::json> logged(std::string_view person, const std::string& id) {
    std::vector<nlohmann::json> lines;
    for (const t::LoggedLine& line : t::read_after(QueueServer::root_of(person), id, 0).lines) {
        lines.push_back(nlohmann::json::parse(line.line));
    }
    return lines;
}

std::ptrdiff_t first_of(const std::vector<nlohmann::json>& lines, std::string_view type) {
    const auto found = std::ranges::find_if(
        lines, [&](const nlohmann::json& line) { return line.value("type", "") == type; });
    return found == lines.end() ? -1 : found - lines.begin();
}

}  // namespace

TEST_CASE("a member's task waits for the member slot, said in its log, then runs",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 500)};
    const ServedTaskStart alices = server.start(kQAlice, "Alice's question");
    REQUIRE_FALSE(alices.task_id.empty());
    const ServedTaskStart bobs = server.start(kQBob, "Bob's question");
    REQUIRE_FALSE(bobs.task_id.empty());

    // Bob's waits: queued in his own folder, next in line, said in his log.
    const t::Task waiting = QueueServer::task(kQBob, bobs.task_id);
    if (waiting.status == t::kQueued) {
        CHECK_FALSE(waiting.queued_at.empty());
        const std::vector<nlohmann::json> lines = logged(kQBob, bobs.task_id);
        const std::ptrdiff_t queued = first_of(lines, "task_queued");
        REQUIRE(queued >= 0);
        CHECK(lines[static_cast<std::size_t>(queued)]["ahead"] == 0);
    } else {
        // Alice's ended before Bob's start was looked at: nothing waited.
        CHECK(QueueServer::task(kQAlice, alices.task_id).status == t::kDone);
    }

    // The owner's start never waits behind a member's.
    const ServedTaskStart owners = server.start("", "The owner's question");
    REQUIRE_FALSE(owners.task_id.empty());
    CHECK(QueueServer::task("", owners.task_id).status != t::kQueued);

    // Alice's ends; the dispatcher starts Bob's, which runs to done.
    server.wait_for(kQBob, bobs.task_id, t::kDone);
    server.wait_for(kQAlice, alices.task_id, t::kDone);
    server.wait_for("", owners.task_id, t::kDone);
    // Each ledger names its person; `task status` says it for a member's.
    CHECK(QueueServer::task(kQBob, bobs.task_id).policy.started_by == kQBob);
    CHECK(QueueServer::task("", owners.task_id).policy.started_by.empty());
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(server.grants.at(std::string{kQBob}),
                                             server.base.home.home(), error);
    REQUIRE(file != nullptr);
    std::string out;
    std::string err;
    REQUIRE(server.base.home.run(
                {"--scope-file", file->path().string(), "task", "status", bobs.task_id}, &out,
                &err) == 0);
    CHECK(out.find("person:        Bob\n") != std::string::npos);
    out.clear();
    REQUIRE(server.base.home.run({"task", "status", owners.task_id}, &out, &err) == 0);
    CHECK(out.find("person:") == std::string::npos);
    const std::vector<nlohmann::json> lines = logged(kQBob, bobs.task_id);
    const std::ptrdiff_t queued = first_of(lines, "task_queued");
    const std::ptrdiff_t started = first_of(lines, "task_started");
    REQUIRE(started >= 0);
    if (queued >= 0) {
        CHECK(queued < started);
        const t::Task done = QueueServer::task(kQBob, bobs.task_id);
        CHECK(std::ranges::any_of(done.transitions, [](const t::Transition& one) {
            return one.event == t::kQueuedEvent;
        }));
    }
}

TEST_CASE("the owner's terminal start is refused as ever while its slot is busy",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 600)};
    const ServedTaskStart owners = server.start("", "The owner's question");
    REQUIRE_FALSE(owners.task_id.empty());
    std::string out;
    std::string err;
    if (QueueServer::task("", owners.task_id).status != t::kDone) {
        CHECK(server.base.home.run({"task", "run", "another", "--require", "42"}, &out, &err) != 0);
        CHECK(err.find("is running") != std::string::npos);
        CHECK(err.find("queued") == std::string::npos);
    }
    server.wait_for("", owners.task_id, t::kDone);
}

TEST_CASE("a free member slot goes to the member who started least recently",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 400)};
    // Alice runs one, then queues two more; Bob queues one after them.
    const ServedTaskStart first = server.start(kQAlice, "Alice one");
    REQUIRE_FALSE(first.task_id.empty());
    const ServedTaskStart second = server.start(kQAlice, "Alice two");
    const ServedTaskStart third = server.start(kQAlice, "Alice three");
    const ServedTaskStart bobs = server.start(kQBob, "Bob one");
    REQUIRE_FALSE(second.task_id.empty());
    REQUIRE_FALSE(third.task_id.empty());
    REQUIRE_FALSE(bobs.task_id.empty());
    const bool all_waited = QueueServer::task(kQAlice, second.task_id).status == t::kQueued &&
                            QueueServer::task(kQBob, bobs.task_id).status == t::kQueued;
    for (const auto& [person, id] :
         {std::pair{kQAlice, first.task_id}, std::pair{kQAlice, second.task_id},
          std::pair{kQAlice, third.task_id}, std::pair{kQBob, bobs.task_id}}) {
        server.wait_for(person, id, t::kDone);
    }
    if (all_waited) {
        // Bob's, behind none of Alice's waiting ones, starts before them.
        const std::vector<std::string> order = server.queue_started_order();
        INFO(order.size() << " started by the queue");
        REQUIRE(order.size() == 3);
        const auto at = [&](const std::string& id) {
            return std::ranges::find(order, id) - order.begin();
        };
        CHECK(at(bobs.task_id) < at(second.task_id));
        CHECK(at(second.task_id) < at(third.task_id));
    }
}

TEST_CASE("a waiting task cancelled never runs, and its line moves up",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 700)};
    const ServedTaskStart alices = server.start(kQAlice, "Alice's question");
    const ServedTaskStart bobs = server.start(kQBob, "Bob's question");
    REQUIRE_FALSE(alices.task_id.empty());
    REQUIRE_FALSE(bobs.task_id.empty());
    if (QueueServer::task(kQBob, bobs.task_id).status != t::kQueued) {
        SKIP("Alice's ended before Bob's start: nothing waited");
    }
    const cmd::TaskController bob{
        .person = std::string{kQBob}, .name = "Bob", .device = "Bob's phone"};
    CHECK(cmd::request_task_stop(bobs.task_id, t::Request::Cancel, bob) ==
          "task " + bobs.task_id + " cancelled");
    const t::Task cancelled = QueueServer::task(kQBob, bobs.task_id);
    CHECK(cancelled.status == t::kCancelled);
    CHECK(cancelled.reason == "cancelled by Bob on Bob's phone while it waited for a slot");
    REQUIRE_FALSE(cancelled.transitions.empty());
    CHECK(cancelled.transitions.back().event == t::kDequeuedEvent);

    server.wait_for(kQAlice, alices.task_id, t::kDone);
    server.base.wait_idle();
    // The dispatcher looked again since Alice's ended: Bob's stayed cancelled.
    std::this_thread::sleep_for(200ms);
    CHECK(QueueServer::task(kQBob, bobs.task_id).status == t::kCancelled);
    CHECK(first_of(logged(kQBob, bobs.task_id), "task_started") < 0);
}

TEST_CASE("a raised limit starts what waits, and a restart starts what was left waiting",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 1500)};
    const ServedTaskStart alices = server.start(kQAlice, "Alice's question");
    const ServedTaskStart bobs = server.start(kQBob, "Bob's question");
    REQUIRE_FALSE(alices.task_id.empty());
    REQUIRE_FALSE(bobs.task_id.empty());
    if (QueueServer::task(kQBob, bobs.task_id).status != t::kQueued) {
        SKIP("Alice's ended before Bob's start: nothing waited");
    }
    // Raised (a reload): Bob's starts while Alice's still runs.
    server.reload_member_slots(2);
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (QueueServer::task(kQBob, bobs.task_id).status == t::kQueued &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    CHECK(QueueServer::task(kQBob, bobs.task_id).status != t::kQueued);
    // Lowered below what runs: both run on to their end.
    server.reload_member_slots(1);
    server.wait_for(kQBob, bobs.task_id, t::kDone);
    server.wait_for(kQAlice, alices.task_id, t::kDone);

    // Left waiting by a server that stopped: the next one starts it.
    const ServedTaskStart again = server.start(kQAlice, "Alice again");
    const ServedTaskStart later = server.start(kQBob, "Bob later");
    REQUIRE_FALSE(again.task_id.empty());
    REQUIRE_FALSE(later.task_id.empty());
    if (QueueServer::task(kQBob, later.task_id).status != t::kQueued) {
        SKIP("Alice's ended before Bob's start: nothing waited");
    }
    server.open();  // serve stopped (Alice's cancelled, resumable) and started again
    CHECK(QueueServer::task(kQBob, later.task_id).status != t::kRunning);
    server.wait_for(kQBob, later.task_id, t::kDone);
}

TEST_CASE("the owner's terminal task starts at once while members hold the member slot",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(2, 400)};
    const ServedTaskStart alices = server.start(kQAlice, "Alice's question");
    const ServedTaskStart bobs = server.start(kQBob, "Bob's question");
    REQUIRE_FALSE(alices.task_id.empty());
    REQUIRE_FALSE(bobs.task_id.empty());
    std::string out;
    std::string err;
    CHECK(server.base.home.run({"task", "run", "The owner's question", "--require", "42"}, &out,
                               &err) == 0);
    CHECK(err.find("queued") == std::string::npos);
    CHECK(err.find("is running") == std::string::npos);
    server.wait_for(kQAlice, alices.task_id, t::kDone);
    server.wait_for(kQBob, bobs.task_id, t::kDone);
}

TEST_CASE("two running tasks both list as running, and a halt with no id names them",
          "[commands][task][served][63e]") {
    QueueServer server{slow_done(4, 800), "tasks:\n  owner_slots: 2\n"};
    const ServedTaskStart one = server.start("", "First question");
    const ServedTaskStart two = server.start("", "Second question");
    REQUIRE_FALSE(one.task_id.empty());
    REQUIRE_FALSE(two.task_id.empty());
    std::string out;
    std::string err;
    REQUIRE(server.base.home.run({"task", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json listed = nlohmann::json::parse(out);
    const auto status_of = [&](const std::string& id) {
        for (const nlohmann::json& row : listed["data"]) {
            if (row["id"] == id) {
                return row;
            }
        }
        return nlohmann::json{};
    };
    if (QueueServer::task("", one.task_id).status != t::kDone &&
        QueueServer::task("", two.task_id).status != t::kDone) {
        for (const std::string& id : {one.task_id, two.task_id}) {
            const nlohmann::json row = status_of(id);
            REQUIRE_FALSE(row.is_null());
            CHECK_FALSE(row.value("interrupted", true));
            CHECK(row.value("status", "") != "interrupted");
        }
        std::string refused;
        try {
            (void)cmd::request_task_stop("", t::Request::Halt);
        } catch (const std::runtime_error& e) {
            refused = e.what();
        }
        if (QueueServer::task("", one.task_id).status != t::kDone &&
            QueueServer::task("", two.task_id).status != t::kDone) {
            CHECK(refused.starts_with("2 tasks are running -- name the one you mean"));
            CHECK(refused.find(one.task_id) != std::string::npos);
            CHECK(refused.find(two.task_id) != std::string::npos);
        }
    }
    server.wait_for("", one.task_id, t::kDone);
    server.wait_for("", two.task_id, t::kDone);
}
