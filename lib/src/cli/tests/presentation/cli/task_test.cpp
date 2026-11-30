#include "tasks/task.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "cli/permissions.h"
#include "cli/task_cmd.h"
#include "contracts/assets.h"
#include "contracts/layout.h"
#include "httpserver/admin_tasks.h"
#include "logger/session.h"
#include "platform/child_process.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "tasks/event_log.h"
#include "tasks/ledger.h"
#include "tasks/policy.h"
#include "tasks/recipe.h"
#include "tasks/unattended.h"
#include "tasks/view.h"
#include "tools/toolsets.h"

/// `apogee task` on the real command tree against a scripted mock: a run to
/// done with no input, its status and its place in the list; refusals before
/// anything is made; an `ask`-level tool denied and recorded, nothing
/// prompting; the lock refusing a second run by the first's name; halt and
/// cancel of a task no process runs; a resume refused outside the task's
/// folder; and `chats delete` refusing a live task's conversation. And the
/// autonomy policy (27i): a granted write run unprompted and recorded, a
/// declared answer consumed and recorded, every grant past the config or the
/// agent refused naming the rule -- and the composition the command runs,
/// exhaustively, through the real gate.
namespace {

namespace fs = std::filesystem;
namespace t = apogee::tasks;
using apogee::testing::CliHome;

/// A home whose one backend answers from `turns`, recall off so no summary
/// spends a scripted turn. `extra` is more of the config, at its top level;
/// the filesystem tools work in `work()`.
struct Home {
    explicit Home(const std::string& turns, const std::string& extra = {})
        : home{
              "backends:\n  m:\n    type: mock\nmodels:\n  default: m\nmemory:\n  recall: "
              "false\n"} {
        script = home.home() / "script.json";
        std::ofstream{script} << R"({"turns": [)" << turns << "]}";
        fs::create_directories(work());
        std::ofstream{home.config_path()}
            << "backends:\n  m:\n    type: mock\n    model_path: " << script.string()
            << "\nmodels:\n  default: m\nmemory:\n  recall: false\ntools:\n  fs_root: "
            << work().string() << "\n"
            << extra;
    }

    [[nodiscard]] fs::path work() const {
        return home.home() / "work";
    }

    int run(const std::vector<std::string>& args, std::string* out) const {
        return home.run(args, out);
    }

    /// stdout in `out`, stderr in `err`, apart.
    int run(const std::vector<std::string>& args, std::string* out, std::string* err) const {
        return home.run(args, out, err);
    }

    [[nodiscard]] fs::path tasks() const {
        return home.home() / "tasks";
    }

    /// The one task this home holds.
    [[nodiscard]] t::Task task() const {
        const std::vector<t::Task> all = t::list_tasks(tasks());
        REQUIRE(all.size() == 1);
        return all.front();
    }

    CliHome home;
    fs::path script;
};

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

/// An MCP server whose command is nowhere, and an agent that names it: a
/// dial says `[mcp] warning: gone: connect failed (skipped): ...` on every
/// platform, and starts nothing (CLI-M38's fixture).
[[nodiscard]] std::string gone_mcp_server() {
    return "mcp_servers:\n  gone:\n    command: apogee-m38-no-such-server\n"
           "agents:\n  narrowmcp:\n    tools: read-only\n    mcp:\n      - gone\n";
}

}  // namespace

TEST_CASE("task run drives a goal to done with no input, and status and list say so",
          "[commands][task]") {
    const Home home{R"({"text": "1. Answer."},
                       {"text": "Not yet.\nTASK STATUS: NOT DONE"},
                       {"text": "It is 42.\nTASK STATUS: DONE"})"};
    std::string out;
    REQUIRE(home.run({"task", "run", "Find the answer", "--require", "42"}, &out) == 0);
    CHECK(has(out, "[task] planning"));
    CHECK(has(out, "[task] round 2 of 8 -- correcting: 1 check failing, not reported done"));
    const t::Task task = home.task();
    CHECK(task.status == t::kDone);
    CHECK(has(out, "task " + task.id + " done -- every check passed"));
    CHECK(task.plan == "1. Answer.");
    CHECK(t::rounds_used(task) == 2);

    // The conversation is an ordinary chat, naming its task.
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home.home().string()};
    const apogee::logger::Session session = apogee::logger::load(task.session_id, {}).session;
    CHECK(session.task == task.id);
    CHECK(session.turns == 3);
    CHECK(session.title == "task: Find the answer");

    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "task " + task.id + "  done"));
    CHECK(has(out, "conversation:  " + task.session_id));
    CHECK(has(out, "rounds:        2 of 8 used"));
    CHECK(has(out, "[x] the answer contains \"42\" -- found in the answer"));
    CHECK(has(out, "[x] the model reports the task done"));
    CHECK(has(out, "plan:\n  1. Answer.\n"));
    CHECK(has(out, "  1  execute  completed  0/1 checks, reported not done"));

    REQUIRE(home.run({"task", "list"}, &out) == 0);
    CHECK(has(out, task.id + "  done  2/8 rounds  Find the answer"));
}

TEST_CASE("a goal and a --require typed in Latin-1 are kept as text, and the check can pass",
          "[commands][task][utf8]") {
    // The ledger is a strict JSON dump, so a goal as typed used to stop the
    // task at its first save; and a round's answer is UTF-8, so a --require
    // kept as raw bytes could never be found in it. Both are mended where the
    // task is made: the same U+FFFD the answer carries.
    const std::string replacement = "\xEF\xBF\xBD";
    const Home home{R"({"text": "1. Answer."},
                       {"text": "caf� it is.\nTASK STATUS: DONE"})"};
    std::string out;
    std::string err;
    const int code = home.run({"task", "run", "Find caf\xE9", "--require", "caf\xE9"}, &out, &err);
    INFO(err);
    REQUIRE(code == 0);
    const t::Task task = home.task();
    CHECK(task.goal == "Find caf" + replacement);
    CHECK(task.status == t::kDone);
}

TEST_CASE("task run refuses a bad goal, check or budget before anything is made",
          "[commands][task]") {
    const Home home{R"({"text": "x"})"};
    std::string out;
    CHECK(home.run({"task", "run", "", "--require", "42"}, &out) == 1);
    CHECK(has(out, "a task needs a goal"));
    CHECK(home.run({"task", "run", "goal", "--require", ""}, &out) == 1);
    CHECK(has(out, "--require needs the text"));
    CHECK(home.run({"task", "run", "goal", "--rounds", "0"}, &out) != 0);
    CHECK(home.run({"task", "run", "goal", "--rounds", "33"}, &out) != 0);
    CHECK(home.run({"task", "run", "goal", "--suite", "nope"}, &out) == 1);
    CHECK(has(out, "--suite: "));
    CHECK(t::list_tasks(home.tasks()).empty());
}

TEST_CASE("an ask-level tool in a task is denied and recorded, and nothing prompts",
          "[commands][task][gate]") {
    const Home home{R"({"text": "1. Write it."},
                       {"text": "", "tool_calls": [{"name": "write_file",
                         "arguments": {"path": "task-test-out.txt", "content": "hi"}}]},
                       {"text": "Refused: {{last_tool_result}}\nTASK STATUS: DONE"})"};
    std::string out;
    // One round: the write is denied, the file never appears, and the budget
    // ends the task naming the check -- never a claimed success.
    CHECK(home.run({"task", "run", "Write a file", "--tools", "--rounds", "1", "--require-file",
                    "task-test-out.txt"},
                   &out) == 1);
    CHECK_FALSE(fs::exists("task-test-out.txt"));
    CHECK(has(out, "[task] denied: write_file on task-test-out.txt"));
    const t::Task task = home.task();
    CHECK(task.status == t::kExhausted);
    CHECK(has(task.reason, "not passed: the file "));
    CHECK(has(task.reason, "task-test-out.txt exists and is not empty (no such file)"));
    const t::Round& round = task.rounds.back();
    REQUIRE(round.denied.size() == 1);
    CHECK(round.denied[0].tool == "write_file");
    // The denial was the tool's result, and the turn went on to answer.
    CHECK(round.outcome == t::kCompleted);
    CHECK(round.self_report == "done");
    CHECK(has(out, "Refused: Error: the user denied permission to run 'write_file'"));

    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out,
              "denied:\n  round 1: write_file on task-test-out.txt -- nobody present to "
              "allow it\n"));
    CHECK(has(out, "grants:        none -- with nobody present, a tool that asks is denied\n"));
    CHECK(has(out, "on question:   fail -- a question nobody answers ends the task\n"));
}

TEST_CASE("a second task run while one is live is refused by the lock, naming it",
          "[commands][task][lock]") {
    const Home home{R"({"text": "x"})"};
    std::string error;
    const std::optional<t::TaskLock> held =
        t::TaskLock::acquire(home.tasks(), "task-20261004-120000", error);
    REQUIRE(held.has_value());
    std::string out;
    CHECK(home.run({"task", "run", "goal"}, &out) == 1);
    CHECK(has(out, "task task-20261004-120000 is running (process "));
    CHECK(has(out, "one task runs at a time"));
    CHECK(t::list_tasks(home.tasks()).empty());
}

TEST_CASE(
    "halt and cancel of a task no process runs are written to its ledger, and chats "
    "delete refuses a live task's conversation",
    "[commands][task][chats]") {
    const Home home{R"({"text": "1. Plan."}, {"text": "not yet"})"};
    std::string out;
    REQUIRE(home.run({"task", "run", "goal", "--require", "42", "--rounds", "1"}, &out) == 1);
    t::Task task = home.task();
    REQUIRE(task.status == t::kExhausted);

    // Make it a halted task, as `task halt` leaves one, to try the verbs on.
    task.status = std::string{t::kHalted};
    REQUIRE(t::save_task(home.tasks(), task).empty());

    CHECK(home.run({"chats", "delete", task.session_id}, &out) == 1);
    CHECK(has(out, "is the conversation of task " + task.id + ", which is halted"));
    CHECK(has(out, "'apogee task cancel " + task.id + "' stops it first"));

    REQUIRE(home.run({"task", "halt", task.id}, &out) == 0);
    CHECK(has(out, "already halted"));
    REQUIRE(home.run({"task", "cancel", task.id}, &out) == 0);
    CHECK(has(out, "task " + task.id + " cancelled"));
    CHECK(home.task().status == t::kCancelled);
    CHECK(home.task().transitions.back().event == t::kFinishedEvent);
    CHECK(home.run({"task", "halt", task.id}, &out) == 1);
    CHECK(has(out, "is cancelled and not running"));

    REQUIRE(home.run({"chats", "delete", task.session_id}, &out) == 0);
    CHECK(has(out, "deleted " + task.session_id));

    // A finished task has nothing to stop.
    task.status = std::string{t::kDone};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    CHECK(home.run({"task", "cancel", task.id}, &out) == 1);
    CHECK(has(out, "is done -- there is nothing to cancel"));
}

TEST_CASE("a task resumes only in the folder it was started in, and never once finished",
          "[commands][task][resume]") {
    const Home home{R"({"text": "x"})"};
    t::Task task;
    task.id = "task-20261004-120000";
    task.goal = "goal";
    task.status = std::string{t::kHalted};
    task.working_directory = (home.home.home() / "elsewhere").string();
    task.session_id = "20261004-120000-abcd";
    REQUIRE(t::save_task(home.tasks(), task).empty());
    std::string out;
    CHECK(home.run({"task", "resume", task.id}, &out) == 1);
    CHECK(has(out, "resumes only there -- cd there first"));

    task.status = std::string{t::kExhausted};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    CHECK(home.run({"task", "resume", task.id}, &out) == 1);
    CHECK(has(out, "spent its round budget"));

    CHECK(home.run({"task", "status", "task-nope"}, &out) == 1);
    CHECK(has(out, "no task 'task-nope'"));
}

namespace {

/// The config of `home` rewritten: `backends` under `backends:`, the default
/// `default_backend`, recall off and the filesystem tools in `work()`.
void write_config(const Home& home, const std::string& backends,
                  const std::string& default_backend) {
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::trunc}
        << "backends:\n"
        << backends << "models:\n  default: " << default_backend
        << "\nmemory:\n  recall: false\ntools:\n  fs_root: " << home.work().string() << "\n";
}

/// A vendor CLI whose binary is nowhere, as YAML under `backends:`:
/// configured, never started (M26's fixture).
[[nodiscard]] std::string unstartable(const Home& home, const std::string& name) {
    return "  " + name + ":\n    type: claude-cli\n    binary: \"" +
           (home.home.home() / "nowhere" / "claude").generic_string() + "\"\n";
}

}  // namespace

TEST_CASE("task run naming a backend that cannot start is refused with its reason, nothing made",
          "[commands][task][named-backend]") {
    // M29: `task run -m <a backend that did not start>` ran the task on the
    // default, every round under the named backend's label.
    const Home home{R"({"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"})"};
    write_config(home,
                 "  m:\n    type: mock\n    model_path: " + home.script.string() + "\n" +
                     unstartable(home, "gone"),
                 "m");
    std::string out;
    std::string err;
    CHECK(home.run({"task", "run", "goal", "-m", "gone"}, &out, &err) == 1);
    CHECK(err.starts_with("apogee task: backend 'gone' is configured but could not be started: "));
    CHECK(err.ends_with(" (started backends: m)\n"));
    CHECK(t::list_tasks(home.tasks()).empty());

    // Streamed, refused at launch: nothing on stdout, no session event.
    CHECK(home.run({"task", "run", "goal", "-m", "gone", "--output-format", "stream-json"}, &out,
                   &err) == 1);
    CHECK(out.empty());
    CHECK(err.starts_with("apogee task: backend 'gone' is configured but could not be started: "));

    // A name the config defines nowhere is refused too, never run on the
    // default.
    CHECK(home.run({"task", "run", "goal", "-m", "nope"}, &out, &err) == 1);
    CHECK(err == "apogee task: no backend named 'nope' (configured: gone, m)\n");
    CHECK(t::list_tasks(home.tasks()).empty());

    // The backend named that did start runs it.
    REQUIRE(home.run({"task", "run", "goal", "-m", "m", "--require", "42"}, &out, &err) == 0);
    CHECK(home.task().status == t::kDone);
}

TEST_CASE("a task whose backend can no longer start is refused at resume, not run on the default",
          "[commands][task][resume][named-backend]") {
    const Home home{R"({"text": "1. Plan."}, {"text": "not yet"})"};
    std::string out;
    REQUIRE(home.run({"task", "run", "goal", "--require", "42", "--rounds", "1"}, &out) == 1);
    t::Task task = home.task();
    REQUIRE(task.status == t::kExhausted);
    // Halted with rounds to spare, as `task halt` leaves one mid-run.
    task.status = std::string{t::kHalted};
    task.rounds_budget = 3;
    REQUIRE(t::save_task(home.tasks(), task).empty());
    const std::size_t transitions = task.transitions.size();

    // Its backend, `m`, can no longer start; another, the default, can.
    const fs::path spare = home.home.home() / "spare.json";
    std::ofstream{spare} << R"({"turns": [{"text": "SPARE-SAYS 42"}]})";
    write_config(home,
                 unstartable(home, "m") +
                     "  spare:\n    type: mock\n    model_path: " + spare.string() + "\n",
                 "spare");
    std::string err;
    CHECK(home.run({"task", "resume", task.id}, &out, &err) == 1);
    CHECK(err.starts_with("apogee task: task " + task.id +
                          " cannot resume: backend 'm' is configured but could not be started: "));
    CHECK(err.ends_with(" (started backends: spare)\n"));
    CHECK(out.find("SPARE-SAYS") == std::string::npos);
    // Nothing ran: the ledger is as it was.
    CHECK(home.task().status == t::kHalted);
    CHECK(home.task().transitions.size() == transitions);
}

namespace {

/// Whether `home` saved no conversation at all.
[[nodiscard]] bool no_chat_saved(const Home& home) {
    std::error_code code;
    for (fs::directory_iterator it{home.home.home() / "sessions", code}, end; !code && it != end;
         it.increment(code)) {
        if (it->path().extension() == ".json") {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("task run under a suite whose member cannot start is refused, nothing made",
          "[commands][task][named-backend][suite]") {
    // The sweep's probe: `task run --suite broke`, its chat member an mlx
    // entry with no Python -- the plan and every round answered by the
    // default under the member's name, `[task] ... · mlxgone · suite broke`.
    const Home home{R"({"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"})"};
    write_config(home,
                 "  m:\n    type: mock\n    model_path: " + home.script.string() + "\n" +
                     unstartable(home, "gone"),
                 "m");
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::app}
        << "suites:\n  broke:\n    members:\n      chat: gone\n      utility: m\n";
    for (const bool machine : {false, true}) {
        INFO(machine);
        std::vector<std::string> args{"task", "run", "say hi", "--suite", "broke", "--rounds", "1"};
        if (machine) {
            args.insert(args.end(), {"--output-format", "stream-json"});
        }
        std::string out;
        std::string err;
        CHECK(home.run(args, &out, &err) == 1);
        CHECK(out.empty());
        CHECK(err.starts_with(
            "apogee task: backend 'gone' is configured but could not be started: "));
        CHECK(
            err.ends_with(" (started backends: m) -- suite broke's chat member; fix it with: "
                          "apogee config set-suite broke --chat <backend>\n"));
        CHECK_FALSE(has(err, "[task]"));
        CHECK(t::list_tasks(home.tasks()).empty());
        CHECK(no_chat_saved(home));
    }
}

TEST_CASE("a task whose suite's member can no longer start is refused at resume",
          "[commands][task][resume][named-backend][suite]") {
    const Home home{R"({"text": "1. Plan."}, {"text": "not yet"})"};
    const fs::path chores = home.home.home() / "chores.json";
    std::ofstream{chores} << R"({"turns": [{"text": "CHORE"}]})";
    const std::string suite = "suites:\n  pair:\n    members:\n      chat: m\n      utility: u\n";
    write_config(home,
                 "  m:\n    type: mock\n    model_path: " + home.script.string() +
                     "\n  u:\n    type: mock\n    model_path: " + chores.string() + "\n",
                 "m");
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::app} << suite;
    std::string out;
    REQUIRE(home.run({"task", "run", "goal", "--suite", "pair", "--require", "42", "--rounds", "1"},
                     &out) == 1);
    t::Task task = home.task();
    REQUIRE(task.status == t::kExhausted);
    task.status = std::string{t::kHalted};
    task.rounds_budget = 3;
    REQUIRE(t::save_task(home.tasks(), task).empty());
    const std::size_t transitions = task.transitions.size();

    // The suite's utility member, `u`, can no longer start; its chat member
    // -- the backend the task's conversation was left on -- still can.
    write_config(home,
                 "  m:\n    type: mock\n    model_path: " + home.script.string() + "\n" +
                     unstartable(home, "u"),
                 "m");
    std::ofstream{home.home.config_path(), std::ios::binary | std::ios::app} << suite;
    std::string err;
    CHECK(home.run({"task", "resume", task.id}, &out, &err) == 1);
    CHECK(err.starts_with("apogee task: task " + task.id +
                          " cannot resume: backend 'u' is configured but could not be started: "));
    CHECK(
        err.ends_with(" (started backends: m) -- suite pair's utility member; fix it with: "
                      "apogee config set-suite pair --utility <backend>\n"));
    CHECK(home.task().status == t::kHalted);
    CHECK(home.task().transitions.size() == transitions);
}

TEST_CASE("task verbs with no task say how to start one", "[commands][task]") {
    const Home home{R"({"text": "x"})"};
    std::string out;
    REQUIRE(home.run({"task", "list"}, &out) == 0);
    CHECK(has(out, "no tasks yet"));
    CHECK(home.run({"task", "status"}, &out) == 1);
    CHECK(has(out, "no tasks yet -- 'apogee task run \"<goal>\"' starts one"));
    CHECK(home.run({"task", "cancel"}, &out) == 1);
}

// ---------------------------------------------------------------------------
// A stop sent while a run starts (57u)
// ---------------------------------------------------------------------------

TEST_CASE("a stop sent while a new run starts is kept for it, never 'no task'",
          "[commands][task][cancel][57u]") {
    const Home home{R"({"text": "x"})"};
    // The lock names a task whose ledger is not written yet: a `task run`
    // still building its providers and connecting its MCP servers.
    const std::string id = "task-20261108-120000";
    std::string error;
    const std::optional<t::TaskLock> lock = t::TaskLock::acquire(home.tasks(), id, error);
    REQUIRE(lock.has_value());
    std::string out;
    REQUIRE(home.run({"task", "cancel", id}, &out) == 0);
    CHECK(out == "asked task " + id + " to cancel: it stops before it starts\n");
    CHECK(t::read_request(home.tasks(), id) == t::Request::Cancel);
    // The running task when none is named, as the verbs read it.
    REQUIRE(home.run({"task", "halt"}, &out) == 0);
    CHECK(out == "asked task " + id + " to halt: it stops before it starts\n");
    CHECK(t::read_request(home.tasks(), id) == t::Request::Halt);
    // The core the Task view's Ctrl-C calls, with its run's id not yet known.
    CHECK(apogee::commands::request_task_stop("", t::Request::Cancel) ==
          "asked task " + id + " to cancel: it stops before it starts");
    // No task to list yet, and no problem either.
    std::string err;
    REQUIRE(home.run({"task", "list"}, &out, &err) == 0);
    CHECK(has(out, "no tasks yet"));
    CHECK(err.empty());
    // Another id is not the running one.
    CHECK(home.run({"task", "cancel", "task-20261108-110000"}, &out) == 1);
    CHECK(has(out, "no task 'task-20261108-110000'"));
}

TEST_CASE("a stop sent while a resume starts is taken whatever its ledger last said",
          "[commands][task][halt][57u]") {
    // A task failed on a question: no process runs it, so halt refuses it.
    const Home home{R"({"text": "1. Ask."}, {"text": "x"})"};
    std::string out;
    REQUIRE(home.run({"task", "run", "goal", "--require", "42", "--rounds", "1"}, &out) == 1);
    t::Task task = home.task();
    task.status = std::string{t::kFailed};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    CHECK(home.run({"task", "halt", task.id}, &out) == 1);
    CHECK(has(out, "is failed and not running -- there is nothing to halt"));

    // A resume holds the lock and is still starting: the ledger says failed
    // until the run begins, and the stop is for that run.
    std::string error;
    const std::optional<t::TaskLock> lock = t::TaskLock::acquire(home.tasks(), task.id, error);
    REQUIRE(lock.has_value());
    REQUIRE(home.run({"task", "halt", task.id}, &out) == 0);
    CHECK(has(out, "asked task " + task.id + " to halt"));
    CHECK(t::read_request(home.tasks(), task.id) == t::Request::Halt);
    CHECK(apogee::commands::task_stoppable(task, t::Request::Halt, /*running=*/true));
    CHECK_FALSE(apogee::commands::task_stoppable(task, t::Request::Halt, /*running=*/false));
    // Completion offers it as the verb takes it.
    REQUIRE(home.run({"__complete", "task", "halt", ""}, &out) == 0);
    CHECK(has(out, task.id));

    // A finished task stays nothing to stop, running or not: its resume is
    // refused once it reads the ledger.
    task.status = std::string{t::kDone};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    CHECK(home.run({"task", "cancel", task.id}, &out) == 1);
    CHECK(has(out, "is done -- there is nothing to cancel"));
}

namespace {

/// A home whose one MCP server takes three seconds to fail its connection:
/// the window between a run taking the task lock and its first turn, where
/// the sweep's probe sent its stop (57u).
[[nodiscard]] std::string slow_mcp_server(const std::string& extra = {}) {
    return "mcp_servers:\n  slow:\n    command: /bin/sh\n    args: ['-c', 'sleep 3']\n" + extra;
}

/// Runs `args` on a thread of its own and, once the lock names its task,
/// sends `task cancel`'s core: what the core said, and whether the request
/// stood while the run was still starting.
struct StoppedWhileStarting {
    int code = -1;
    std::string out;
    std::string task_id;
    std::string said;
    bool request_stood = false;
};

[[nodiscard]] StoppedWhileStarting stop_while_starting(const Home& home,
                                                       const std::vector<std::string>& args) {
    StoppedWhileStarting result;
    std::thread run{[&home, &args, &result]() { result.code = home.run(args, &result.out); }};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
    std::optional<t::LockHolder> holder;
    while (std::chrono::steady_clock::now() < deadline) {
        holder = t::lock_holder(home.tasks());
        if (holder.has_value() && !holder->task_id.empty()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    if (holder.has_value()) {
        result.task_id = holder->task_id;
        try {
            result.said = apogee::commands::request_task_stop("", t::Request::Cancel);
        } catch (const std::exception& e) {
            result.said = std::string{"refused: "} + e.what();
        }
        result.request_stood =
            t::read_request(home.tasks(), result.task_id) == t::Request::Cancel &&
            !t::ledger_written(home.tasks(), result.task_id);
    }
    run.join();
    return result;
}

}  // namespace

TEST_CASE("task cancel during a new run's setup is honoured before any model call",
          "[commands][task][cancel][57u]") {
    if (!fs::exists("/bin/sh")) {
        SKIP("no /bin/sh to hold the run in its setup");
    }
    const Home home{R"({"text": "1. Plan."}, {"text": "42\nTASK STATUS: DONE"})",
                    slow_mcp_server()};
    const StoppedWhileStarting stopped =
        stop_while_starting(home, {"task", "run", "Find the answer", "--tools", "--require", "42"});
    REQUIRE_FALSE(stopped.task_id.empty());
    CHECK(stopped.said ==
          "asked task " + stopped.task_id + " to cancel: it stops before it starts");
    CHECK(stopped.request_stood);
    INFO(stopped.out);
    CHECK(stopped.code == 130);
    const t::Task task = home.task();
    CHECK(task.id == stopped.task_id);
    CHECK(task.status == t::kCancelled);
    CHECK(task.reason == "cancelled by 'apogee task cancel' before the plan");
    std::vector<std::string> events;
    for (const t::Transition& transition : task.transitions) {
        events.push_back(transition.event);
    }
    CHECK(events == std::vector<std::string>{std::string{t::kCreatedEvent},
                                             std::string{t::kStartedEvent},
                                             std::string{t::kFinishedEvent}});
    CHECK(task.rounds.empty());
    // No model call: the conversation holds no turn, and the request is gone.
    CHECK(
        apogee::logger::load(task.session_id, apogee::logger::KnownDependencies{}).session.turns ==
        0);
    CHECK(t::read_request(home.tasks(), task.id) == t::Request::None);
    CHECK(has(stopped.out, "task " + task.id +
                               " cancelled -- cancelled by 'apogee task cancel' "
                               "before the plan"));
}

TEST_CASE("a run refused after a stop reached its setup leaves no request or directory",
          "[commands][task][cancel][57u]") {
    if (!fs::exists("/bin/sh")) {
        SKIP("no /bin/sh to hold the run in its setup");
    }
    // An MCP tool's grant is judged once the tools are composed -- after the
    // server's connection, so after the stop has landed. (A built-in tool's
    // is refused before any server starts, CLI-M38.)
    const Home home{R"({"text": "x"})", slow_mcp_server()};
    const StoppedWhileStarting stopped = stop_while_starting(
        home, {"task", "run", "Write the report", "--tools", "--allow", "mcp__slow__x"});
    REQUIRE_FALSE(stopped.task_id.empty());
    CHECK(stopped.said ==
          "asked task " + stopped.task_id + " to cancel: it stops before it starts");
    CHECK(stopped.request_stood);
    CHECK(stopped.code == 1);
    CHECK(has(stopped.out, "--allow mcp__slow__x: no tool named 'mcp__slow__x' in this task"));
    // Nothing made, nothing left: `task list` sees no stray entry.
    CHECK_FALSE(fs::exists(t::task_dir(home.tasks(), stopped.task_id)));
    std::vector<std::string> problems;
    CHECK(t::list_tasks(home.tasks(), &problems).empty());
    CHECK(problems.empty());
}

// ---------------------------------------------------------------------------
// The autonomy policy (27i)
// ---------------------------------------------------------------------------

namespace {

/// A model that plans, writes `out.txt`, then reports what the write said.
constexpr const char* kWrites = R"({"text": "1. Write it."},
    {"text": "", "tool_calls": [{"name": "write_file",
      "arguments": {"path": "out.txt", "content": "the report"}}]},
    {"text": "Wrote it: {{last_tool_result}}\nTASK STATUS: DONE"})";

/// A model that plans, asks which colour, then answers with what it was told.
constexpr const char* kAsks = R"({"text": "1. Ask."},
    {"text": "", "tool_calls": [{"name": "ask_user", "arguments": {"questions": [
      {"header": "Colour", "question": "Which colour?",
       "options": [{"label": "Red"}, {"label": "Green"}]}]}}]},
    {"text": "Told: {{last_tool_result}}\nTASK STATUS: DONE"})";

}  // namespace

TEST_CASE("a granted tool writes unprompted, and status shows the grant and each use",
          "[commands][task][policy][grant]") {
    const Home home{kWrites};
    const fs::path written = home.work() / "out.txt";
    std::string out;
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--rounds", "1", "--require-file", written.string()},
                     &out) == 0);
    CHECK(fs::exists(written));
    CHECK(has(out, "[task] write_file on out.txt -- allowed by this task's grant"));
    CHECK_FALSE(has(out, "[y]es"));
    const t::Task task = home.task();
    CHECK(task.status == t::kDone);
    CHECK(task.policy.grants == std::vector<std::string>{"write_file"});
    const t::Round& round = task.rounds.back();
    REQUIRE(round.allowed.size() == 1);
    CHECK(round.allowed[0].tool == "write_file");
    CHECK(round.allowed[0].target == "out.txt");
    CHECK(round.allowed[0].by == t::kByGrant);
    CHECK(round.denied.empty());

    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "grants:        write_file\n"));
    CHECK(has(out, "allowed:\n  round 1: write_file on out.txt -- this task's grant\n"));
}

TEST_CASE("a declared answer lets a question-asking task finish, recorded; without it, it fails",
          "[commands][task][policy][question]") {
    const Home home{kAsks};
    std::string out;
    REQUIRE(home.run({"task", "run", "Pick a colour", "--tools", "--on-question", "answer:blue",
                      "--require", "blue"},
                     &out) == 0);
    CHECK(has(out, "[task] a question answered with the declared answer: Which colour?"));
    const t::Task task = home.task();
    CHECK(task.status == t::kDone);
    CHECK(task.policy.on_question == t::OnQuestion::Answer);
    CHECK(task.policy.answer == "blue");
    const t::Round& round = task.rounds.back();
    REQUIRE(round.answered.size() == 1);
    CHECK(round.answered[0].question == "Which colour?");
    CHECK(round.answered[0].answer == "blue");
    CHECK(round.answered[0].by == t::kByDeclared);
    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "on question:   answer \"blue\" -- every question gets this declared answer\n"));
    CHECK(has(out, "answered:\n  round 1: Which colour? -- \"blue\", the declared answer\n"));

    // The same task, nothing declared: it fails naming the question.
    const Home bare{kAsks};
    CHECK(bare.run({"task", "run", "Pick a colour", "--tools", "--require", "blue"}, &out) == 1);
    const t::Task failed = bare.task();
    CHECK(failed.status == t::kFailed);
    CHECK(failed.reason ==
          "round 1: the model asked a question and no one is present to answer it: Which "
          "colour?");
    CHECK(failed.rounds.back().answered.empty());
}

TEST_CASE("a grant wider than the config or the agent is refused at task run, naming the rule",
          "[commands][task][policy][ceiling]") {
    // With an MCP server configured whose command is nowhere: dialled, it
    // says so on an `[mcp] warning:` line, on every platform -- the fixture
    // that tells a refusal decided before the dial from one after (CLI-M38).
    const Home home{kWrites, "permissions:\n  delete_file: deny\n" + gone_mcp_server()};
    std::string out;

    struct Refusal {
        std::vector<std::string> args;
        std::string says;
    };

    const std::vector<Refusal> refusals{
        {{"--tools", "--allow", "delete_file"},
         "--allow delete_file: the config says permissions.delete_file: deny -- a task's grant "
         "is never wider than the config"},
        {{"--tools", "--agent", "security-review", "--allow", "write_file"},
         "--allow write_file: the agent 'security-review' runs with tools: read-only, which "
         "leaves out write_file -- a task's grant is never wider than its agent's policy"},
        {{"--tools", "--allow", "read_file"}, "--allow read_file: read_file never asks"},
        {{"--tools", "--allow", "fetch_url"},
         "--allow fetch_url: fetch_url is asked about per website, never per tool"},
        {{"--tools", "--allow", "wrte_file"}, "--allow wrte_file: no tool named 'wrte_file'"},
        {{"--tools", "--agent", "narrowmcp", "--allow", "write_file"},
         "--allow write_file: the agent 'narrowmcp' runs with tools: read-only, which leaves "
         "out write_file -- a task's grant is never wider than its agent's policy"},
        {{"--allow", "write_file"}, "--allow needs --tools"},
        {{"--on-question", "answer:blue"}, "--on-question answer: needs --tools"},
        {{"--agent", "security-review"}, "--agent needs --tools"},
        {{"--tools", "--on-question", "maybe"}, "--on-question: 'maybe' is neither fail nor"},
        {{"--tools", "--on-question", "answer:"}, "--on-question answer: needs the answer"},
        {{"--tools", "--agent", "nope"}, "--agent: no agent named 'nope' (available: "},
        {{"--tools", "--agent", "security-review", "--on-question", "answer:blue"},
         "the agent 'security-review' asks no questions"},
    };
    for (const Refusal& refusal : refusals) {
        std::vector<std::string> args{"task", "run", "Write the report"};
        args.insert(args.end(), refusal.args.begin(), refusal.args.end());
        INFO(refusal.says);
        CHECK(home.run(args, &out) == 1);
        CHECK(has(out, refusal.says));
        // Refused before anything is made -- and before any server starts.
        CHECK(t::list_tasks(home.tasks()).empty());
        CHECK_FALSE(has(out, "[mcp]"));
    }
    CHECK_FALSE(fs::exists(home.work() / "out.txt"));

    // A misspelled grant's listing names the built-in tools that ask, then
    // the server's, by their prefix: it was never started to list them.
    CHECK(home.run({"task", "run", "Write the report", "--tools", "--allow", "wrte_file"}, &out) ==
          1);
    CHECK(has(out, "the ones that ask before they run: delete_file, delete_note, edit_file, "));
    CHECK(has(out, "write_note; and mcp__gone__*, whose server a refused run does not start\n"));
    // Under a read-only agent nothing asks, the server's tools included.
    CHECK(home.run({"task", "run", "Write the report", "--tools", "--agent", "narrowmcp", "--allow",
                    "wrte_file"},
                   &out) == 1);
    CHECK(has(out,
              "--allow wrte_file: no tool named 'wrte_file' in this task -- none of its tools "
              "asks before it runs\n"));

    // An MCP tool's grant waits for the servers, the only place that knows
    // it: dialled, then judged in today's words.
    CHECK(home.run({"task", "run", "Write the report", "--tools", "--allow", "mcp__gone__x"},
                   &out) == 1);
    const std::size_t dialled = out.find("[mcp] warning: gone: connect failed (skipped)");
    const std::size_t refused =
        out.find("--allow mcp__gone__x: no tool named 'mcp__gone__x' in this task");
    CHECK(dialled != std::string::npos);
    CHECK(refused != std::string::npos);
    CHECK(dialled < refused);
    CHECK(t::list_tasks(home.tasks()).empty());

    // Under the agent, with nothing granted: its policy holds -- the write is
    // not among its tools, so it is never offered, let alone run.
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--agent", "security-review",
                      "--rounds", "1"},
                     &out) == 0);
    CHECK_FALSE(fs::exists(home.work() / "out.txt"));
    CHECK(has(out, "Error: no tool named 'write_file'"));
    const t::Task task = home.task();
    CHECK(task.policy.agent == "security-review");
    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "agent:         security-review -- the task runs under its policy\n"));
}

TEST_CASE("a task under a pin that leaves out mcp starts no MCP server, even one that succeeds",
          "[commands][task][policy][mcp]") {
    const Home home{R"({"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"},
                       {"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"})",
                    gone_mcp_server() +
                        "suites:\n  pinned:\n    members:\n      chat:\n        backend: m\n"
                        "        toolset: [notes]\n"
                        "  noted:\n    members:\n      chat:\n        backend: m\n"
                        "        toolset: [notes, mcp]\n"};
    std::string out;
    // A pin that keeps mcp still dials for a run that goes ahead, but the
    // grant it removes is refused before the dial: the flags' alone, the
    // server's tools named by prefix as not started.
    CHECK(home.run({"task", "run", "Find the answer", "--tools", "--suite", "noted", "--allow",
                    "write_file"},
                   &out) == 1);
    CHECK(has(out,
              "--allow write_file: no tool named 'write_file' in this task -- the ones that "
              "ask before they run: delete_note, write_note; and mcp__gone__*, whose server "
              "a refused run does not start\n"));
    CHECK_FALSE(has(out, "[mcp]"));
    CHECK(t::list_tasks(home.tasks()).empty());
    // The pin's refusal is the flags' alone: no server starts for it, and the
    // listing names no server's tools, which the pin leaves out.
    CHECK(home.run({"task", "run", "Find the answer", "--tools", "--suite", "pinned", "--allow",
                    "write_file"},
                   &out) == 1);
    CHECK(has(out, "--allow write_file: no tool named 'write_file' in this task"));
    CHECK_FALSE(has(out, "mcp__gone__"));
    CHECK_FALSE(has(out, "[mcp]"));
    CHECK(t::list_tasks(home.tasks()).empty());

    // A run that goes ahead under the pin dials nothing either.
    REQUIRE(home.run({"task", "run", "Find the answer", "--tools", "--suite", "pinned", "--require",
                      "42"},
                     &out) == 0);
    CHECK(home.task().status == t::kDone);
    CHECK_FALSE(has(out, "[mcp]"));

    // Unpinned, the same run dials the server, as ever.
    const Home bare{R"({"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"})",
                    gone_mcp_server()};
    REQUIRE(bare.run({"task", "run", "Find the answer", "--tools", "--require", "42"}, &out) == 0);
    CHECK(has(out, "[mcp] warning: gone: connect failed (skipped)"));
}

TEST_CASE("an agent that asks no questions is never offered ask_user in a task",
          "[commands][task][policy][question]") {
    // The bundled reviewer's `questions: false` is its policy too: a model
    // reaching for ask_user under it finds no such tool, rather than a
    // question that fails the task.
    const Home home{kAsks};
    std::string out;
    REQUIRE(home.run({"task", "run", "Pick a colour", "--tools", "--agent", "security-review"},
                     &out) == 0);
    CHECK(has(out, "Told: Error: no tool named 'ask_user'"));
    CHECK(home.task().status == t::kDone);
    CHECK(home.task().rounds.back().answered.empty());
}

TEST_CASE("a task resumes under its grants only while the config still allows them",
          "[commands][task][policy][resume]") {
    const Home home{R"({"text": "1. Plan."}, {"text": "not yet"})", gone_mcp_server()};
    std::string out;
    REQUIRE(home.run({"task", "run", "goal", "--tools", "--allow", "write_file", "--require", "42",
                      "--rounds", "1"},
                     &out) == 1);
    t::Task task = home.task();
    REQUIRE(task.status == t::kExhausted);
    task.status = std::string{t::kHalted};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    // The config changed under it: the grant is now wider than the config.
    std::ofstream{home.home.config_path(), std::ios::app} << "permissions:\n  write_file: deny\n";
    CHECK(home.run({"task", "resume", task.id}, &out) == 1);
    CHECK(has(out, "task " + task.id +
                       " cannot resume: --allow write_file: the config says "
                       "permissions.write_file: deny"));
    // Refused before any server starts (CLI-M38), as `task run` is.
    CHECK_FALSE(has(out, "[mcp]"));
    CHECK(home.task().status == t::kHalted);

    // Nor under an agent the config no longer has.
    task.policy.grants.clear();
    task.policy.agent = "gone";
    REQUIRE(t::save_task(home.tasks(), task).empty());
    CHECK(home.run({"task", "resume", task.id}, &out) == 1);
    CHECK(has(out, "task " + task.id +
                       " cannot resume: it runs under the agent 'gone', which the config no "
                       "longer has"));
    CHECK(home.task().status == t::kHalted);
}

TEST_CASE("repeatable task flags are taken whole", "[commands][task][policy]") {
    const Home home{R"({"text": "1. Plan."}, {"text": "a and b\nTASK STATUS: DONE"})"};
    std::string out;
    REQUIRE(home.run({"task",
                      "run",
                      "goal",
                      "--require",
                      "a",
                      "--require",
                      "b",
                      "--require-file",
                      (home.work() / "x").string(),
                      "--require-file",
                      (home.work() / "y").string(),
                      "--tools",
                      "--allow",
                      "write_file",
                      "--allow",
                      "edit_file",
                      "--allow",
                      "write_file",
                      "--rounds",
                      "1"},
                     &out) == 1);
    const t::Task task = home.task();
    CHECK(task.checks.size() == 4);
    CHECK(task.policy.grants == std::vector<std::string>{"edit_file", "write_file"});
}

namespace {

/// The tools a composition-table row starts from: one that writes, one that
/// reads, one that reaches a website -- each counting the times it ran.
struct TableTools {
    int writes = 0;
    int reads = 0;
    int fetches = 0;
    apogee::agent::ToolRegistry registry;

    TableTools() {
        apogee::agent::Tool write;
        write.name = "write_file";
        write.writes = true;
        write.describe_target = [](std::string_view) { return std::string{"out.txt"}; };
        write.run = [this](std::string_view) {
            ++writes;
            return apogee::agent::ToolOutcome{"written", false};
        };
        registry.add(write);
        apogee::agent::Tool read;
        read.name = "read_file";
        read.run = [this](std::string_view) {
            ++reads;
            return apogee::agent::ToolOutcome{"read", false};
        };
        registry.add(read);
        apogee::agent::Tool fetch;
        fetch.name = "fetch_url";
        fetch.outbound = true;
        fetch.describe_target = [](std::string_view) { return std::string{"example.org"}; };
        fetch.run = [this](std::string_view) {
            ++fetches;
            return apogee::agent::ToolOutcome{"fetched", false};
        };
        registry.add(fetch);
    }

    TableTools(const TableTools&) = delete;
    TableTools& operator=(const TableTools&) = delete;
    TableTools(TableTools&&) = delete;
    TableTools& operator=(TableTools&&) = delete;
    ~TableTools() = default;
};

enum class Present : std::uint8_t { Nobody, SaysYes, SaysNo };

}  // namespace

TEST_CASE("the composition, exhaustively: config x agent x grants x the person present",
          "[commands][task][policy][ceiling][composition]") {
    using apogee::harness::AgentToolPolicy;
    using apogee::harness::PermissionLevel;
    const std::array<std::optional<AgentToolPolicy>, 4> agents{
        std::nullopt, AgentToolPolicy::All, AgentToolPolicy::ReadOnly, AgentToolPolicy::None};
    const std::array<std::optional<PermissionLevel>, 4> levels{
        std::nullopt, PermissionLevel::Ask, PermissionLevel::Allow, PermissionLevel::Deny};
    const std::array<bool, 2> grants{false, true};
    const std::array<Present, 3> people{Present::Nobody, Present::SaysYes, Present::SaysNo};
    int rows = 0;
    int refused_rows = 0;
    int ran_unattended = 0;
    for (const auto& policy : agents) {
        for (const auto& level : levels) {
            for (const bool granted : grants) {
                for (const Present present : people) {
                    ++rows;
                    TableTools tools;
                    apogee::harness::Config config;
                    if (level.has_value()) {
                        config.permissions.levels["write_file"] = *level;
                    }
                    t::AutonomyPolicy autonomy;
                    if (granted) {
                        autonomy.grants = {"write_file"};
                    }
                    apogee::harness::AgentConfig agent;
                    if (policy.has_value()) {
                        autonomy.agent = "helper";
                        agent.tools = *policy;
                    }
                    int asked = 0;
                    const apogee::commands::PersonPrompt person =
                        [present, &asked](std::shared_ptr<apogee::commands::SessionApprovals>)
                        -> apogee::agent::ConfirmFn {
                        if (present == Present::Nobody) {
                            return nullptr;
                        }
                        return [present, &asked](const apogee::agent::GateRequest&) {
                            ++asked;
                            return present == Present::SaysYes;
                        };
                    };
                    const apogee::commands::TaskGate composed = apogee::commands::compose_task_gate(
                        config, tools.registry, autonomy, policy.has_value() ? &agent : nullptr,
                        person);
                    INFO("agent " << (policy.has_value() ? apogee::harness::to_string(*policy)
                                                         : "none")
                                  << ", level "
                                  << (level.has_value() ? apogee::harness::to_string(*level)
                                                        : "unset")
                                  << ", granted " << granted << ", present "
                                  << static_cast<int>(present) << ": " << composed.refusal);

                    const bool agent_keeps = !policy.has_value() || *policy == AgentToolPolicy::All;
                    const bool config_denies = level == PermissionLevel::Deny;
                    const bool config_allows = level == PermissionLevel::Allow;

                    // The ceiling: a grant the config or the agent would not
                    // allow is refused before anything runs.
                    const bool refuse = granted && (!agent_keeps || config_denies);
                    CHECK(composed.refusal.empty() == !refuse);
                    if (refuse) {
                        ++refused_rows;
                        continue;
                    }

                    const t::TurnRecorder recorder;
                    const t::WatchedGate watched =
                        recorder.watch(composed.gate.permission, composed.standing, autonomy.grants,
                                       composed.gate.confirm);
                    const apogee::agent::DispatchContext context{.permission = watched.permission,
                                                                 .confirm = watched.confirm};
                    const apogee::agent::ToolOutcome write = apogee::agent::dispatch(
                        composed.tools, {.id = "1", .name = "write_file", .arguments = "{}"},
                        context);
                    (void)apogee::agent::dispatch(
                        composed.tools, {.id = "2", .name = "read_file", .arguments = "{}"},
                        context);
                    (void)apogee::agent::dispatch(
                        composed.tools, {.id = "3", .name = "fetch_url", .arguments = "{}"},
                        context);

                    // What may run: what config x agent allow, and -- only
                    // when someone is there to say so -- the person's yes.
                    const bool offered = agent_keeps;
                    const bool may_run = offered && !config_denies &&
                                         (config_allows || granted || present == Present::SaysYes);
                    CHECK((tools.writes == 1) == may_run);
                    CHECK(write.is_error == !may_run);
                    if (!offered) {
                        CHECK(write.content.starts_with("Error: no tool named 'write_file'"));
                    }
                    // Never wider than config x agent with nobody present.
                    if (present == Present::Nobody && tools.writes == 1) {
                        ++ran_unattended;
                        CHECK(agent_keeps);
                        CHECK((config_allows || (granted && !config_denies)));
                    }
                    // A read never asks; a website is never granted -- with
                    // nobody present only a listed host is reached.
                    CHECK(tools.reads == (policy == AgentToolPolicy::None ? 0 : 1));
                    CHECK(tools.fetches ==
                          (policy != AgentToolPolicy::None && present == Present::SaysYes ? 1 : 0));

                    // Every decision recorded, with whose authority.
                    const std::vector<t::Permit> allowed = recorder.take_allowed();
                    const std::vector<t::Denial> denied = recorder.take_denials();
                    const auto permit_of = [&allowed](std::string_view tool) {
                        return std::ranges::find_if(allowed, [tool](const t::Permit& permit) {
                            return permit.tool == tool;
                        });
                    };
                    const auto denial_of = [&denied](std::string_view tool) {
                        return std::ranges::find_if(denied, [tool](const t::Denial& denial) {
                            return denial.tool == tool;
                        });
                    };
                    if (may_run) {
                        REQUIRE(permit_of("write_file") != allowed.end());
                        CHECK(permit_of("write_file")->by == (config_allows ? t::kByConfig
                                                              : granted     ? t::kByGrant
                                                                            : t::kByPerson));
                        CHECK(permit_of("write_file")->target == "out.txt");
                    } else if (offered) {
                        REQUIRE(denial_of("write_file") != denied.end());
                        CHECK(denial_of("write_file")->by == (config_denies ? t::kByConfig
                                                              : present == Present::Nobody
                                                                  ? t::kByNobody
                                                                  : t::kByPerson));
                    } else {
                        CHECK(permit_of("write_file") == allowed.end());
                        CHECK(denial_of("write_file") == denied.end());
                    }
                    // The prompt was put only where the gate would ask.
                    const bool gate_asks = offered && !config_denies && !config_allows && !granted;
                    const int prompts_for_write = gate_asks && present != Present::Nobody ? 1 : 0;
                    const int prompts_for_fetch =
                        policy != AgentToolPolicy::None && present != Present::Nobody ? 1 : 0;
                    CHECK(asked == prompts_for_write + prompts_for_fetch);
                }
            }
        }
    }
    CHECK(rows == 96);
    // Granted under a read-only or a no-tools agent (2 x 4 levels x 3 people),
    // and granted against a deny under no agent or an `all` one (2 x 3).
    CHECK(refused_rows == 30);
    // Allowed by the config (2 agents x 2 grant states) or granted at ask or
    // unset (2 agents x 2 levels): nothing else ran with nobody present.
    CHECK(ran_unattended == 8);
}

TEST_CASE("a grant of a shell tool this build never offers is refused saying why",
          "[commands][task][policy][ceiling][57k]") {
    // capture-decisions suggests run_command; on a build that cannot start a
    // program (Windows, today) the task has no such tool, and its refusal
    // says why rather than that the task has no tool by that name.
    const TableTools table;  // no run_command, as such a build registers
    t::AutonomyPolicy autonomy;
    autonomy.grants = {"run_command"};
    const apogee::commands::TaskGate composed =
        apogee::commands::compose_task_gate({}, table.registry, autonomy, nullptr, {});
    INFO(composed.refusal);
    if (apogee::tools::ToolsetOptions{}.child_processes) {
        // Here programs start: a registry without it lacks it for another
        // reason, and the ceiling says so.
        CHECK(composed.refusal.find("no tool named 'run_command' in this task") !=
              std::string::npos);
    } else {
        CHECK(composed.refusal.starts_with("--allow run_command: 'run_command' is a shell tool"));
        CHECK(composed.refusal.find("cannot start other programs") != std::string::npos);
    }
}

// ---------------------------------------------------------------------------
// The surfaces (27j)
// ---------------------------------------------------------------------------

namespace {

/// Every line of `stream` as JSON -- each one must be.
std::vector<nlohmann::json> json_lines(const std::string& stream) {
    std::vector<nlohmann::json> out;
    std::istringstream lines{stream};
    std::string line;
    while (std::getline(lines, line)) {
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
        INFO("a line on stdout that is not JSON: " << line);
        REQUIRE((!parsed.is_discarded() && parsed.is_object()));
        out.push_back(parsed);
    }
    return out;
}

bool is_task_event(const nlohmann::json& event) {
    const std::string type = event.value("type", std::string{});
    return type.starts_with("task_") && type != "task_grant";
}

/// What a driver rebuilds of a task from its events alone: `task_started`'s
/// view, then each transition's status and time, each turn as its event
/// carries it, the plan, the checks and the rounds used as rounds end, and
/// the reason at the end. Never the final view: that is what it is checked
/// against.
nlohmann::json reconstruct(const std::vector<nlohmann::json>& events) {
    nlohmann::json state;
    for (const nlohmann::json& event : events) {
        const std::string type = event.value("type", std::string{});
        if (type == "task_started") {
            state = event["task"];
        }
        if (!is_task_event(event) || state.is_null()) {
            continue;
        }
        const nlohmann::json& transition = event["transition"];
        state["status"] = transition["status"];
        state["updated_at"] = transition["at"];
        if (event.contains("round") && event["round"].is_object()) {
            const nlohmann::json& turn = event["round"];
            bool replaced = false;
            for (nlohmann::json& known : state["turns"]) {
                if (known["round"] == turn["round"]) {
                    known = turn;
                    replaced = true;
                }
            }
            if (!replaced) {
                state["turns"].push_back(turn);
            }
            if (transition["event"] == "round_ended" && turn["outcome"] == "completed") {
                state["self_report"] = turn["self_report"];
            }
        }
        if (event.contains("plan")) {
            state["plan"] = event["plan"];
        }
        if (event.contains("checks")) {
            state["checks"] = event["checks"];
            state["rounds_used"] = event["rounds_used"];
        }
        if (type == "task_finished") {
            state["reason"] = event["reason"];
        }
        const std::string status = state["status"].get<std::string>();
        if (status != t::kPlanning && status != t::kRunning) {
            state["process"] = nullptr;
            state["interrupted"] = false;
        }
    }
    return state;
}

/// Plans; round 1 writes (granted), tries a delete (nobody allows it), asks
/// a question (the declared answer) and is not done; round 2 is.
constexpr const char* kSurfaces = R"({"text": "1. Write it.\n2. Say 42."},
    {"text": "", "tool_calls": [{"name": "write_file",
      "arguments": {"path": "out.txt", "content": "the report"}}]},
    {"text": "", "tool_calls": [{"name": "delete_file", "arguments": {"path": "keep.txt"}}]},
    {"text": "", "tool_calls": [{"name": "ask_user", "arguments": {"questions": [
      {"header": "Colour", "question": "Which colour?",
       "options": [{"label": "Red"}, {"label": "Green"}]}]}}]},
    {"text": "Not yet.\nTASK STATUS: NOT DONE"},
    {"text": "It is 42.\nTASK STATUS: DONE"})";

constexpr std::string_view kSurfaceAnswer = "SURFACE-ANSWER-7d20";

}  // namespace

TEST_CASE("task run in machine mode streams its lifecycle, one event per ledger transition",
          "[commands][task][surfaces][machine]") {
    const Home home{kSurfaces};
    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--on-question", "answer:" + std::string{kSurfaceAnswer}, "--require", "42",
                      "--output-format", "stream-json"},
                     &out, &err) == 0);
    const std::vector<nlohmann::json> events = json_lines(out);
    REQUIRE_FALSE(events.empty());
    CHECK(events.front()["type"] == "session");
    CHECK(events.front()["protocol_version"] == 1);
    // The person's lines went to stderr; stdout carries the protocol alone.
    CHECK(has(err, "[task] planning"));
    CHECK(has(err, "task " + home.task().id + " done"));
    CHECK_FALSE(has(out, "[task]"));

    // The task's events around the turns' own: each turn ends in a result.
    std::vector<std::string> shape;
    for (const nlohmann::json& event : events) {
        const std::string type = event["type"].get<std::string>();
        if (type.starts_with("task_") || type == "result") {
            shape.push_back(type == "task_plan" || type == "task_round"
                                ? type + ":" + event["transition"]["event"].get<std::string>()
                                : type);
        }
    }
    CHECK(shape == std::vector<std::string>{"task_started", "task_plan:plan_started", "result",
                                            "task_plan:plan_recorded", "task_round:round_started",
                                            "result", "task_grant", "task_round:round_ended",
                                            "task_round:round_started", "result",
                                            "task_round:round_ended", "task_finished"});

    // One for one: the history task_started carries, then one event per
    // transition, is the ledger's transition sequence exactly.
    const t::Task task = home.task();
    nlohmann::json seen = nlohmann::json::array();
    for (const nlohmann::json& event : events) {
        if (event["type"] == "task_started") {
            CHECK(event["resumed"] == false);
            for (const nlohmann::json& earlier : event["history"]) {
                seen.push_back(earlier);
            }
        }
        if (is_task_event(event)) {
            CHECK(event["task_id"] == task.id);
            seen.push_back(event["transition"]);
        }
    }
    CHECK(seen == t::task_to_json(task)["transitions"]);

    // The grant's use, as the ledger records it.
    for (const nlohmann::json& event : events) {
        if (event["type"] == "task_grant") {
            CHECK(event == nlohmann::json{{"type", "task_grant"},
                                          {"task_id", task.id},
                                          {"round", 1},
                                          {"tool", "write_file"},
                                          {"target", "out.txt"},
                                          {"by", "grant"}});
        }
    }

    // A driver rebuilds the task's exact state from the stream alone: it is
    // the final view, which is the status document.
    std::string status;
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &status, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(status);
    CHECK(events.back()["type"] == "task_finished");
    CHECK(events.back()["task"] == document);
    CHECK(reconstruct(events) == document);

    // Nowhere in the stream is what the declared answer said.
    CHECK(task.policy.answer == kSurfaceAnswer);
    CHECK_FALSE(has(out, std::string{kSurfaceAnswer}));
}

TEST_CASE("a resumed task's stream opens with task_started, resumed, and its whole history",
          "[commands][task][surfaces][machine]") {
    const Home home{kAsks};
    std::string out;
    std::string err;
    // Nothing declared: the question ends the task -- said as an error, and
    // the task finished failed.
    REQUIRE(home.run({"task", "run", "Pick a colour", "--tools", "--require", "blue",
                      "--output-format", "stream-json"},
                     &out, &err) == 1);
    std::vector<nlohmann::json> events = json_lines(out);
    CHECK(std::ranges::any_of(events, [](const nlohmann::json& event) {
        return event["type"] == "error" &&
               has(event["message"].get<std::string>(),
                   "the model asked a question and no one is present to answer it: Which "
                   "colour?");
    }));
    REQUIRE(events.back()["type"] == "task_finished");
    CHECK(events.back()["status"] == "failed");
    const t::Task failed = home.task();

    // The model, asked again, answers.
    std::ofstream{home.script} << R"({"turns": [{"text": "blue\nTASK STATUS: DONE"}]})";
    REQUIRE(home.run({"task", "resume", failed.id, "--output-format", "stream-json"}, &out, &err) ==
            0);
    events = json_lines(out);
    const auto started = std::ranges::find_if(
        events, [](const nlohmann::json& event) { return event["type"] == "task_started"; });
    REQUIRE(started != events.end());
    // The first task event, after the session's.
    CHECK(std::ranges::none_of(events.begin(), started, is_task_event));
    CHECK((*started)["resumed"] == true);
    CHECK((*started)["transition"]["event"] == "resumed");
    CHECK((*started)["history"] == t::task_to_json(failed)["transitions"]);
    // A reconnecting front-end needs nothing else: the state it opens with.
    CHECK((*started)["task"]["rounds_used"] == 0);
    CHECK((*started)["task"]["plan"] == "1. Ask.");
    CHECK((*started)["task"]["process"].is_number_integer());

    nlohmann::json seen = (*started)["history"];
    for (const nlohmann::json& event : events) {
        if (is_task_event(event)) {
            seen.push_back(event["transition"]);
        }
    }
    CHECK(seen == t::task_to_json(home.task())["transitions"]);
    CHECK(home.task().status == t::kDone);
}

TEST_CASE("task status and list as JSON carry the human view's facts and the admin plane's bytes",
          "[commands][task][surfaces][read]") {
    const Home home{kSurfaces};
    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--on-question", "answer:" + std::string{kSurfaceAnswer}, "--require", "42"},
                     &out) == 0);
    const t::Task task = home.task();

    std::string json_text;
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &json_text, &err) ==
            0);
    CHECK(err.empty());
    // One document, the view's -- and the body the admin plane serves.
    const nlohmann::json document = nlohmann::json::parse(json_text);
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home.home().string()};
        CHECK(json_text == apogee::httpserver::admin_get_task(task.id).body + "\n");
        CHECK(document == t::to_json(t::make_task_view(task, std::nullopt)));
    }
    CHECK_FALSE(has(json_text, std::string{kSurfaceAnswer}));

    // Row parity: every fact the document carries, the person reads.
    std::string human;
    REQUIRE(home.run({"task", "status", task.id}, &human) == 0);
    const auto shown = [&human](const std::string& line) {
        INFO("task status lacks: " << line << "\n" << human);
        CHECK(has(human, line));
    };
    shown("task " + document["id"].get<std::string>() + "  " +
          document["status"].get<std::string>() + "\n");
    shown("goal:          " + document["goal"].get<std::string>() + "\n");
    shown("conversation:  " + document["conversation"].get<std::string>() + "\n");
    shown("folder:        " + document["folder"].get<std::string>() + "\n");
    shown(std::string{"tools:         "} + (document["tools"] == true ? "on" : "off") + "\n");
    shown("grants:        " + document["policy"]["grants"][0].get<std::string>() + "\n");
    shown("on question:   " + document["policy"]["on_question"].get<std::string>() + " ");
    shown("rounds:        " + std::to_string(document["rounds_used"].get<int>()) + " of " +
          std::to_string(document["rounds_budget"].get<int>()) + " used\n");
    shown("started:       " + document["created_at"].get<std::string>() + "\n");
    shown("updated:       " + document["updated_at"].get<std::string>() + "\n");
    shown("reason:        " + document["reason"].get<std::string>() + "\n");
    for (const nlohmann::json& check : document["checks"]) {
        shown(std::string{"  ["} + (check["passed"] == true ? "x" : " ") + "] " +
              check["description"].get<std::string>() + " -- " +
              check["detail"].get<std::string>() + "\n");
    }
    shown(std::string{"  ["} + (document["self_report"] == "done" ? "x" : " ") +
          "] the model reports the task done\n");
    shown("plan:\n  1. Write it.\n  2. Say 42.\n");
    // Every turn a row; every use and answered question a row of its section.
    std::size_t turns = 0;
    std::size_t uses = 0;
    for (const nlohmann::json& turn : document["turns"]) {
        ++turns;
        const std::string name = turn["kind"] == "plan"
                                     ? std::string{"plan"}
                                     : "round " + std::to_string(turn["round"].get<int>());
        for (const nlohmann::json& use : turn["allowed"]) {
            shown("  " + name + ": " + use["tool"].get<std::string>() + " on " +
                  use["target"].get<std::string>() + " -- ");
            ++uses;
        }
        for (const nlohmann::json& use : turn["denied"]) {
            shown("  " + name + ": " + use["tool"].get<std::string>() + " on " +
                  use["target"].get<std::string>() + " -- ");
            ++uses;
        }
        for (const nlohmann::json& question : turn["answered"]) {
            shown("  " + name + ": " + question["question"].get<std::string>() + " -- \"");
            ++uses;
        }
    }
    CHECK(turns == task.rounds.size());
    // allowed (the grant), denied (the delete), answered (the question).
    CHECK(uses == 3);
    const auto rows_under = [&human](const std::string& heading) -> std::size_t {
        const std::size_t at = human.find(heading + ":\n");
        if (at == std::string::npos) {
            return 0;
        }
        std::istringstream lines{human.substr(at + heading.size() + 2)};
        std::size_t count = 0;
        std::string line;
        while (std::getline(lines, line) && line.starts_with("  ")) {
            ++count;
        }
        return count;
    };
    CHECK(rows_under("turns") == turns);
    CHECK(rows_under("allowed") + rows_under("denied") + rows_under("answered") == uses);

    // The list: the same rows, in the same order, as the admin plane's.
    std::string listed;
    REQUIRE(home.run({"task", "list", "--output-format", "json"}, &listed, &err) == 0);
    const nlohmann::json list = nlohmann::json::parse(listed);
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home.home().string()};
        apogee::httpserver::HttpRequest request;
        request.method = "GET";
        request.path = "/v1/admin/tasks";
        CHECK(listed == apogee::httpserver::admin_list_tasks(request).body + "\n");
    }
    REQUIRE(home.run({"task", "list"}, &human) == 0);
    REQUIRE(list["data"].size() == 1);
    CHECK(list["total"] == 1);
    for (const nlohmann::json& row : list["data"]) {
        shown(row["id"].get<std::string>() + "  " + row["status"].get<std::string>() + "  " +
              std::to_string(row["rounds_used"].get<int>()) + "/" +
              std::to_string(row["rounds_budget"].get<int>()) + " rounds  " +
              row["goal"].get<std::string>() + "\n");
    }
}

TEST_CASE("a read takes text or json, and a run text or stream-json -- nothing else",
          "[commands][task][surfaces]") {
    const Home home{R"({"text": "x"})"};
    std::string out;
    CHECK(home.run({"task", "list", "--output-format", "stream-json"}, &out) != 0);
    CHECK(has(out, "expected 'text' or 'json'"));
    CHECK(home.run({"task", "status", "--output-format", "yaml"}, &out) != 0);
    CHECK(has(out, "expected 'text' or 'json'"));
    CHECK(home.run({"task", "run", "goal", "--output-format", "json"}, &out) != 0);
    CHECK(has(out, "expected 'text' or 'stream-json'"));
    CHECK(home.run({"task", "resume", "--output-format", "json"}, &out) != 0);
    CHECK(t::list_tasks(home.tasks()).empty());
    // An empty listing is a document too.
    std::string err;
    REQUIRE(home.run({"task", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out) ==
          nlohmann::json{{"object", "list"}, {"data", nlohmann::json::array()}, {"total", 0}});
}

TEST_CASE("task status, as a person and as a document, says which process runs a task",
          "[commands][task][surfaces][read]") {
    const Home home{R"({"text": "x"})"};
    t::Task task;
    task.id = "task-20261004-120000";
    task.goal = "Keep going";
    task.session_id = "20261004-120000-abcd";
    task.working_directory = home.work().string();
    task.status = std::string{t::kRunning};
    task.plan = "1. Go.";
    REQUIRE(t::save_task(home.tasks(), task).empty());

    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &out, &err) == 0);
    nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["process"].is_null());
    CHECK(document["interrupted"] == true);
    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "running (interrupted -- its process is gone"));

    // This process holds its lock: the view names it, on both.
    std::string error;
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(home.tasks(), task.id, error);
    REQUIRE(lock.has_value());
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &out, &err) == 0);
    document = nlohmann::json::parse(out);
    REQUIRE(document["process"].is_number_integer());
    CHECK(document["interrupted"] == false);
    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(
        has(out, "running (now, process " + std::to_string(document["process"].get<long>()) + ")"));
    lock->release();
}

TEST_CASE(
    "task list's rows say a task was interrupted, as task status does, and so does the admin "
    "plane's",
    "[commands][task][surfaces][read][list]") {
    // M32: a task killed mid-round is `running` by its ledger with no process
    // left. Its list row says so -- every row says whether, `false` when not
    // -- by the view's own rule, so a driver draws the list without reading
    // each task's status.
    const Home home{R"({"text": "x"})"};
    t::Task task;
    task.id = "task-20261004-120000";
    task.goal = "Keep going";
    task.session_id = "20261004-120000-abcd";
    task.working_directory = home.work().string();
    task.status = std::string{t::kRunning};
    task.created_at = "2026-10-04T12:00:00Z";
    REQUIRE(t::save_task(home.tasks(), task).empty());
    t::Task done = task;
    done.id = "task-20261004-110000";
    done.status = std::string{t::kDone};
    done.created_at = "2026-10-04T11:00:00Z";
    REQUIRE(t::save_task(home.tasks(), done).empty());

    // The list's rows, the admin plane's the same bytes, and each task's own
    // status document.
    const auto listed = [&home]() {
        std::string out;
        std::string err;
        REQUIRE(home.run({"task", "list", "--output-format", "json"}, &out, &err) == 0);
        {
            const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home.home().string()};
            apogee::httpserver::HttpRequest request;
            request.method = "GET";
            request.path = "/v1/admin/tasks";
            CHECK(out == apogee::httpserver::admin_list_tasks(request).body + "\n");
        }
        const nlohmann::json list = nlohmann::json::parse(out);
        REQUIRE(list["data"].size() == 2);
        return list["data"];
    };
    const auto status_of = [&home](const std::string& id) {
        std::string out;
        std::string err;
        REQUIRE(home.run({"task", "status", id, "--output-format", "json"}, &out, &err) == 0);
        return nlohmann::json::parse(out);
    };

    nlohmann::json rows = listed();
    REQUIRE(rows[0]["id"] == task.id);
    CHECK(rows[0]["status"] == "running");
    CHECK(rows[0]["interrupted"] == true);
    CHECK(rows[0]["interrupted"] == status_of(task.id)["interrupted"]);
    REQUIRE(rows[1]["id"] == done.id);
    CHECK(rows[1]["interrupted"] == false);
    CHECK(rows[1]["interrupted"] == status_of(done.id)["interrupted"]);

    // This process holds its lock: running now, interrupted on neither.
    std::string error;
    std::optional<t::TaskLock> lock = t::TaskLock::acquire(home.tasks(), task.id, error);
    REQUIRE(lock.has_value());
    rows = listed();
    CHECK(rows[0]["interrupted"] == false);
    CHECK(rows[0]["interrupted"] == status_of(task.id)["interrupted"]);
    CHECK(rows[1]["interrupted"] == false);
    lock->release();
    // Released with the ledger still running: interrupted again.
    CHECK(listed()[0]["interrupted"] == true);
}

TEST_CASE("task status pairs each answered question with its own answer",
          "[commands][task][surfaces][read]") {
    const Home home{R"({"text": "x"})"};
    t::Task task;
    task.id = "task-20261004-120000";
    task.goal = "Ask twice";
    task.session_id = "20261004-120000-abcd";
    task.working_directory = home.work().string();
    task.tools = true;
    task.status = std::string{t::kDone};
    task.rounds = {
        t::Round{
            .index = 0, .kind = std::string{t::kPlanRound}, .outcome = std::string{t::kCompleted}},
        t::Round{.index = 1,
                 .kind = std::string{t::kExecuteRound},
                 .outcome = std::string{t::kCompleted},
                 .answered = {{.question = "Which colour?", .answer = "blue", .by = "person"},
                              {.question = "Which size?", .answer = "large", .by = "person"}}},
        t::Round{.index = 2,
                 .kind = std::string{t::kCorrectRound},
                 .outcome = std::string{t::kCompleted},
                 .answered = {{.question = "Which shape?", .answer = "round", .by = "person"}}}};
    REQUIRE(t::save_task(home.tasks(), task).empty());
    std::string out;
    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out,
              "answered:\n"
              "  round 1: Which colour? -- \"blue\", the person at the terminal\n"
              "  round 1: Which size? -- \"large\", the person at the terminal\n"
              "  round 2: Which shape? -- \"round\", the person at the terminal\n"));
}

TEST_CASE("task list as JSON is the newest fifty unless --all, with the total",
          "[commands][task][surfaces][read]") {
    const Home home{R"({"text": "x"})"};
    for (int index = 0; index < 51; ++index) {
        t::Task task;
        task.id = "task-20261004-1200" + std::to_string(10 + index);
        task.goal = "goal " + std::to_string(index);
        task.status = std::string{t::kDone};
        REQUIRE(t::save_task(home.tasks(), task).empty());
    }
    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "list", "--output-format", "json"}, &out, &err) == 0);
    nlohmann::json list = nlohmann::json::parse(out);
    CHECK(list["data"].size() == 50);
    CHECK(list["total"] == 51);
    CHECK(list["data"][0]["id"] == "task-20261004-120060");
    REQUIRE(home.run({"task", "list", "--all", "--output-format", "json"}, &out, &err) == 0);
    list = nlohmann::json::parse(out);
    CHECK(list["data"].size() == 51);
    // The person's list says what --all adds.
    REQUIRE(home.run({"task", "list"}, &out) == 0);
    CHECK(has(out, "... 1 more -- --all lists them\n"));
}

// ---- Recipes (40c) ---------------------------------------------------------------

namespace {

/// A model that plans, then answers with a CHANGELOG section and done.
constexpr const char* kChangelog = R"({"text": "1. Draft it."},
    {"text": "## Unreleased\n### Added\n- Task recipes.\nTASK STATUS: DONE"})";

/// The ledger with what differs between any two runs taken out -- the ids,
/// the times, the folder -- and the recipe's provenance, kept apart.
nlohmann::json comparable(const t::Task& task) {
    nlohmann::json json = t::task_to_json(task);
    for (const char* key :
         {"id", "session_id", "created_at", "updated_at", "working_directory", "recipe"}) {
        json.erase(key);
    }
    for (nlohmann::json& transition : json.at("transitions")) {
        transition.erase("at");
    }
    for (nlohmann::json& round : json.at("rounds")) {
        round.erase("started_at");
        round.erase("ended_at");
    }
    return json;
}

}  // namespace

TEST_CASE("a recipe run is its hand-typed twin, its ledger naming the recipe and nothing more",
          "[commands][task][recipe]") {
    const std::string log = "feat: task recipes\n\nfix: a typo";
    std::string error;
    const std::string goal = t::expand_goal(
        t::parse_recipe(apogee::harness::find_bundled_recipe("changelog-draft")->text, "x",
                        "changelog-draft"),
        log, error);
    REQUIRE(error.empty());

    const Home recipe_home{kChangelog};
    std::string out;
    std::string err;
    REQUIRE(recipe_home.run({"task", "run", "--recipe", "changelog-draft", "--input", log}, &out,
                            &err) == 0);
    const Home typed_home{kChangelog};
    REQUIRE(typed_home.run({"task", "run", goal, "--require", "## Unreleased"}, &out) == 0);

    const t::Task from_recipe = recipe_home.task();
    const t::Task typed = typed_home.task();
    CHECK(from_recipe.recipe == "changelog-draft");
    CHECK(typed.recipe.empty());
    CHECK(from_recipe.goal == goal);
    CHECK(from_recipe.status == t::kDone);
    // Byte for byte the twin's, but for the provenance and what any two runs
    // differ by -- and a hand-typed ledger writes no recipe key at all.
    CHECK(comparable(from_recipe) == comparable(typed));
    CHECK(t::task_to_json(from_recipe).at("recipe") == "changelog-draft");
    CHECK_FALSE(t::task_to_json(typed).contains("recipe"));
    // The view is the twin's too: provenance is the ledger's, never a field
    // a surface grows.
    CHECK_FALSE(t::to_json(t::make_task_view(from_recipe, std::nullopt)).contains("recipe"));
    // A ledger read back keeps it.
    std::string loaded_error;
    CHECK(t::load_task(recipe_home.tasks(), from_recipe.id, loaded_error)->recipe ==
          "changelog-draft");
}

TEST_CASE("a recipe's suggested grant is said and never assumed on a pipe; one typed is given",
          "[commands][task][recipe][grant]") {
    SECTION("nobody to say yes: said, not granted, and the run goes on without it") {
        const Home home{kWrites};
        std::string out;
        std::string err;
        (void)home.run(
            {"task", "run", "--recipe", "digest-folder", "--input", "docs", "--rounds", "1"}, &out,
            &err);
        CHECK(has(err,
                  "[recipe] digest-folder suggests --allow write_file -- not granted: nobody "
                  "is at the terminal to say yes, so only a grant typed on the line is "
                  "given (add --allow write_file to grant it)"));
        const t::Task task = home.task();
        CHECK(task.recipe == "digest-folder");
        CHECK(task.tools);
        CHECK(task.policy.grants.empty());
        // The write asked, and with nobody there it was denied -- as without a
        // recipe.
        REQUIRE_FALSE(task.rounds.empty());
        CHECK(task.rounds.back().allowed.empty());
        CHECK_FALSE(task.rounds.back().denied.empty());
    }
    SECTION("typed on the line: the grant is the line's, and nothing is said of it") {
        const Home home{kWrites};
        std::string out;
        std::string err;
        (void)home.run({"task", "run", "--recipe", "digest-folder", "--input", "docs", "--rounds",
                        "1", "--allow", "write_file"},
                       &out, &err);
        CHECK_FALSE(has(err, "suggests"));
        CHECK(home.task().policy.grants == std::vector<std::string>{"write_file"});
    }
    SECTION("a grant past the config is refused naming the rule, recipe or no recipe") {
        const Home home{kWrites, "permissions:\n  write_file: deny\n"};
        std::string out;
        CHECK(home.run({"task", "run", "--recipe", "digest-folder", "--input", "docs", "--allow",
                        "write_file"},
                       &out) == 1);
        CHECK(has(out,
                  "--allow write_file: the config says permissions.write_file: deny -- a "
                  "task's grant is never wider than the config"));
        CHECK(t::list_tasks(home.tasks()).empty());
    }
}

TEST_CASE("a recipe's grants are asked one by one at a terminal, no the default",
          "[commands][task][recipe][grant]") {
    const t::Recipe recipe = t::parse_recipe(
        apogee::harness::find_bundled_recipe("capture-decisions")->text, "x", "capture-decisions");
    std::istringstream answers{"y\n\n"};
    std::ostringstream said;
    const std::vector<std::string> granted = apogee::commands::consent_to_recipe_grants(
        recipe, {}, {.can_ask = true, .in = &answers, .out = &said});
    CHECK(granted == std::vector<std::string>{"run_command"});
    CHECK(has(said.str(),
              "[recipe] capture-decisions suggests granting run_command for this "
              "task's life, as --allow run_command would: it runs without asking, "
              "every use recorded. Grant it? [y/N] "));
    CHECK(has(said.str(), "[recipe] write_file not granted -- a call to it asks"));

    // One the line already gives is never asked.
    std::istringstream none;
    std::ostringstream quiet;
    CHECK(apogee::commands::consent_to_recipe_grants(recipe, {"run_command", "write_file"},
                                                     {.can_ask = true, .in = &none, .out = &quiet})
              .empty());
    CHECK(quiet.str().empty());
}

TEST_CASE("task recipes lists them and shows one whole, each as a document too",
          "[commands][task][recipe]") {
    const Home home{kChangelog};
    std::string out;
    REQUIRE(home.run({"task", "recipes"}, &out) == 0);
    CHECK(has(out, "NAME               SOURCE   INPUT  DESCRIPTION\n"));
    CHECK(has(out,
              "changelog-draft    shipped  yes    Turn an excerpt of a git log into a "
              "CHANGELOG section.\n"));
    CHECK(has(out, "digest-folder      shipped  yes    "));
    CHECK(has(out, "capture-decisions  shipped  yes    "));

    REQUIRE(home.run({"task", "recipes", "--output-format", "json"}, &out) == 0);
    const nlohmann::json listed = nlohmann::json::parse(out);
    CHECK(listed.at("object") == "list");
    REQUIRE(listed.at("data").size() == 3);
    CHECK(listed.at("data")[0].at("name") == "capture-decisions");
    CHECK(listed.at("problems").empty());

    REQUIRE(home.run({"task", "recipes", "show", "digest-folder"}, &out) == 0);
    CHECK(has(out, "digest-folder  shipped\n"));
    CHECK(has(out, "suggests:  --allow write_file -- asked at launch, never assumed\n"));
    CHECK(has(out, "files:     DIGEST.md\n"));
    CHECK(has(out, "goal:\n  Read the folder {{input}}: "));
    REQUIRE(home.run({"task", "recipes", "show", "digest-folder", "--output-format", "json"},
                     &out) == 0);
    const nlohmann::json shown = nlohmann::json::parse(out);
    CHECK(shown.at("allow") == nlohmann::json{"write_file"});
    CHECK(shown.at("source") == "shipped");

    // A recipe file the user drops in runs by its name, and lists as theirs.
    fs::create_directories(home.home.home() / "recipes");
    std::ofstream{home.home.home() / "recipes" / "hello.yaml"} << "goal: Say hello.\n";
    REQUIRE(home.run({"task", "recipes"}, &out) == 0);
    CHECK(has(out, "hello              user     no     \n"));
    CHECK(home.run({"task", "recipes", "show", "nope"}, &out) == 1);
    CHECK(has(out,
              "no recipe named 'nope' (there are: capture-decisions, changelog-draft, "
              "digest-folder, hello)"));
}

TEST_CASE("task run --recipe refuses what it cannot expand, before anything is made",
          "[commands][task][recipe]") {
    const Home home{kChangelog};
    std::string out;
    const std::vector<std::pair<std::vector<std::string>, std::string>> refused{
        {{"task", "run", "A goal", "--recipe", "changelog-draft", "--input", "x"},
         "--recipe 'changelog-draft' gives the goal -- drop the typed goal, or the recipe"},
        {{"task", "run", "A goal", "--input", "x"},
         "--input is a recipe's input -- give --recipe <name> with it"},
        {{"task", "run", "--recipe", "changelog-draft"},
         "the recipe 'changelog-draft' takes an input -- The commits, as git log prints their "
         "subjects and bodies. -- given with --input"},
        {{"task", "run", "--recipe", "nope"},
         "no recipe named 'nope' (there are: capture-decisions, changelog-draft, digest-folder) "
         "-- 'apogee task recipes' lists them"},
        {{"task", "run"},
         "a task needs a goal: apogee task run \"<goal>\", or a recipe's: "
         "--recipe <name>"},
    };
    for (const auto& [args, says] : refused) {
        INFO(says);
        CHECK(home.run(args, &out) == 1);
        CHECK(has(out, says));
    }
    CHECK(t::list_tasks(home.tasks()).empty());
}

TEST_CASE("task narration and task status draw a target as a line; the ledger keeps it",
          "[commands][task][policy][grant][57p]") {
    // The sweep's entry 10: a granted command whose target ends in a CR and
    // an erase rubbed out the `allowed by this task's grant` line, so the
    // person never saw what the grant let through.
    if (!apogee::platform::supports_child_processes()) {
        SKIP("no child processes on this platform");
    }
    const std::string command = "echo hi\r\x1b[2K[task] round 2 of 6: checks pass";
    REQUIRE(command.size() < 77);  // the target is the whole command
    const nlohmann::json call{
        {"text", ""},
        {"tool_calls", nlohmann::json::array(
                           {{{"name", "run_command"}, {"arguments", {{"command", command}}}}})}};
    const Home home{R"({"text": "1. Run it."}, )" + call.dump() +
                    R"(, {"text": "Ran it.\nTASK STATUS: DONE"})"};
    std::string out;
    REQUIRE(home.run({"task", "run", "Run the check", "--tools", "--allow", "run_command",
                      "--rounds", "1"},
                     &out) == 0);
    const std::string drawn = "echo hi\xEF\xBF\xBD\xEF\xBF\xBD[2K[task] round 2 of 6: checks pass";
    CHECK(has(out, "[task] run_command on " + drawn + " -- allowed by this task's grant"));
    CHECK_FALSE(has(out, "\x1b"));
    CHECK_FALSE(has(out, "\r"));

    const t::Task task = home.task();
    const t::Round& round = task.rounds.back();
    REQUIRE(round.allowed.size() == 1);
    CHECK(round.allowed[0].target == command);  // the ledger keeps the true value

    REQUIRE(home.run({"task", "status", task.id}, &out) == 0);
    CHECK(has(out, "allowed:\n  round 1: run_command on " + drawn + " -- this task's grant\n"));
    CHECK_FALSE(has(out, "\x1b"));
    CHECK_FALSE(has(out, "\r"));
}

// --- the event log and task attach (59e) ------------------------------------

namespace {

/// A plan, then done.
constexpr const char* kCycle = R"({"text": "1. Think."}, {"text": "It is 42.\nTASK STATUS: DONE"})";

/// The log on disk, a line each.
std::vector<std::string> log_lines(const fs::path& root, const std::string& id) {
    std::vector<std::string> lines;
    for (const t::LoggedLine& line : t::read_after(root, id, 0).lines) {
        lines.push_back(line.line);
    }
    return lines;
}

std::vector<std::string> text_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in{text};
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

}  // namespace

TEST_CASE("a task's event log equals its stream, line for line, and stdout is unchanged",
          "[commands][task][event_log][59e]") {
    const Home home{kSurfaces};
    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--on-question", "answer:" + std::string{kSurfaceAnswer}, "--require", "42",
                      "--output-format", "stream-json"},
                     &out, &err) == 0);
    const t::Task task = home.task();
    const std::vector<std::string> logged = log_lines(home.tasks(), task.id);
    CHECK(logged == text_lines(out));
    // stdout carries no seq: the stream is byte for byte what it was.
    CHECK_FALSE(has(out, "\"seq\""));
    // The declared answer is in no event, so in no line of the log.
    std::ifstream file{t::event_log_path(home.tasks(), task.id)};
    const std::string bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    CHECK_FALSE(has(bytes, std::string{kSurfaceAnswer}));
}

TEST_CASE("a task run at a terminal keeps the same stream in its log",
          "[commands][task][event_log][59e]") {
    const Home home{kCycle};
    std::string out;
    REQUIRE(home.run({"task", "run", "Find the answer", "--require", "42"}, &out) == 0);
    const t::Task task = home.task();
    const std::vector<std::string> logged = log_lines(home.tasks(), task.id);
    REQUIRE_FALSE(logged.empty());
    CHECK(nlohmann::json::parse(logged.front())["type"] == "session");
    CHECK(t::is_task_finished(logged.back()));
    // The person's rendering is unchanged: no event reached stdout.
    CHECK_FALSE(has(out, "\"type\""));
}

TEST_CASE(
    "task attach replays after a cursor with seq, ends for a finished task, refuses past the end",
    "[commands][task][attach][59e]") {
    const Home home{kSurfaces};
    std::string out;
    std::string err;
    REQUIRE(home.run({"task", "run", "Write the report", "--tools", "--allow", "write_file",
                      "--on-question", "answer:" + std::string{kSurfaceAnswer}, "--require", "42",
                      "--output-format", "stream-json"},
                     &out, &err) == 0);
    const t::Task task = home.task();
    const std::vector<std::string> logged = log_lines(home.tasks(), task.id);

    std::string attached;
    REQUIRE(home.run({"task", "attach", task.id, "--after", "4"}, &attached, &err) == 0);
    const std::vector<nlohmann::json> lines = json_lines(attached);
    REQUIRE(lines.size() == logged.size() - 4 + 1);
    const nlohmann::json& first = lines.front();
    CHECK(first["type"] == "task_attached");
    CHECK(first["task_id"] == task.id);
    CHECK(first["after"] == 4);
    CHECK(first["status"] == "done");
    CHECK(first["live"] == false);
    CHECK(first["logged"] == true);
    CHECK(first["last_seq"] == static_cast<std::int64_t>(logged.size()));
    CHECK_FALSE(first.contains("history"));
    for (std::size_t i = 1; i < lines.size(); ++i) {
        nlohmann::json line = lines[i];
        CHECK(line["seq"] == static_cast<std::int64_t>(i + 4));
        line.erase("seq");
        CHECK(line == nlohmann::json::parse(logged[i + 3]));
    }
    // From 0 the whole stream: its reconstruction is the final view.
    REQUIRE(home.run({"task", "attach", task.id}, &attached, &err) == 0);
    std::vector<nlohmann::json> whole = json_lines(attached);
    whole.erase(whole.begin());
    for (nlohmann::json& line : whole) {
        line.erase("seq");
    }
    std::string status;
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &status, &err) == 0);
    CHECK(reconstruct(whole) == nlohmann::json::parse(status));
    CHECK_FALSE(has(attached, std::string{kSurfaceAnswer}));

    // A cursor past the end names the last seq.
    CHECK(home.run({"task", "attach", task.id, "--after", "999"}, &attached, &err) == 1);
    CHECK(has(err, "--after 999 is past the end of task " + task.id +
                       "'s event log: its last seq is " + std::to_string(logged.size())));
    // Its output is the stream: no other format.
    CHECK(home.run({"task", "attach", task.id, "--output-format", "text"}, &attached, &err) != 0);
}

TEST_CASE("a task run before the log existed attaches from its ledger and replays nothing",
          "[commands][task][attach][59e]") {
    const Home home{kCycle};
    std::string out;
    REQUIRE(home.run({"task", "run", "Find the answer", "--require", "42"}, &out) == 0);
    const t::Task task = home.task();
    fs::remove(t::event_log_path(home.tasks(), task.id));
    std::string err;
    REQUIRE(home.run({"task", "attach", task.id}, &out, &err) == 0);
    const std::vector<nlohmann::json> lines = json_lines(out);
    REQUIRE(lines.size() == 1);
    CHECK(lines.front()["type"] == "task_attached");
    CHECK(lines.front()["logged"] == false);
    CHECK(lines.front()["last_seq"] == 0);
    CHECK(lines.front()["history"] == t::task_to_json(task)["transitions"]);
}

TEST_CASE("a served task's words are read by the verb's own flag tables",
          "[commands][task][served][59e]") {
    apogee::commands::TaskRunRequest request;
    REQUIRE(apogee::commands::parse_task_request({"task",
                                                  "run",
                                                  "Write it",
                                                  "--tools",
                                                  "--allow",
                                                  "write_file",
                                                  "--require",
                                                  "42",
                                                  "--require-file",
                                                  "out.txt",
                                                  "--rounds",
                                                  "3",
                                                  "-m",
                                                  "m",
                                                  "--on-question",
                                                  "answer:blue",
                                                  "--agent",
                                                  "coder",
                                                  "--no-recall",
                                                  "--output-format",
                                                  "stream-json"},
                                                 request)
                .empty());
    CHECK(request.goal == "Write it");
    CHECK(request.tools);
    CHECK(request.allow == std::vector<std::string>{"write_file"});
    CHECK(request.require == std::vector<std::string>{"42"});
    CHECK(request.require_files == std::vector<std::string>{"out.txt"});
    CHECK(request.rounds == 3);
    CHECK(request.rounds_given);
    CHECK(request.model == "m");
    CHECK(request.on_question == "answer:blue");
    CHECK(request.agent == "coder");
    CHECK(request.no_recall);
    CHECK_FALSE(request.resuming);

    REQUIRE(apogee::commands::parse_task_request({"task", "run", "goal"}, request).empty());
    CHECK_FALSE(request.tools);  // only with --tools, as at the terminal
    REQUIRE(apogee::commands::parse_task_request({"task", "resume", "task-1"}, request).empty());
    CHECK(request.resuming);
    CHECK(request.resume == "task-1");
    CHECK_FALSE(
        apogee::commands::parse_task_request({"task", "run", "--rounds", "0"}, request).empty());
    CHECK_FALSE(apogee::commands::parse_task_request({"task", "status"}, request).empty());
}
