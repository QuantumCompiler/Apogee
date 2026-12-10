#include "cli/task_cmd.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

#include "agentloop/member_call.h"
#include "agentloop/tool_selection.h"
#include "ansi/ansi.h"
#include "ansi/inert.h"
#include "backends/factory.h"
#include "cli/app_view.h"
#include "cli/chat_history.h"
#include "cli/chat_recall.h"
#include "cli/chat_turn.h"
#include "cli/event_log_tee.h"
#include "cli/helpers.h"
#include "cli/interrupt.h"
#include "cli/people_cmd.h"
#include "cli/permissions.h"
#include "cli/suite_residency.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "devicetools/remote.h"
#include "harness/harness.h"
#include "harness/lanes.h"
#include "harness/roles.h"
#include "httpserver/handler.h"
#include "httpserver/machine_sessions.h"
#include "logger/operational.h"
#include "logger/session.h"
#include "machine/json_reporter.h"
#include "mcp/types.h"
#include "modelstore/footprint.h"
#include "operations/suites.h"
#include "platform/platform.h"
#include "scope/scope.h"
#include "secrets/people.h"
#include "tasks/event_log.h"
#include "tasks/ledger.h"
#include "tasks/policy.h"
#include "tasks/recipe.h"
#include "tasks/runner.h"
#include "tasks/task.h"
#include "tasks/unattended.h"
#include "tasks/view.h"
#include "tools/consult.h"
#include "tools/toolsets.h"
#include "views/ask_prompt.h"
#include "views/cli_reporter.h"
#include "views/terminal.h"

namespace apogee::commands {
namespace {

namespace fs = std::filesystem;

/// `task <verb> <id>`, by the one renderer (CLI-M61).
[[nodiscard]] std::string task_door(std::string_view verb, const std::string& id) {
    return harness::render({.verbs = {"task", std::string{verb}}, .parts = {harness::operand(id)}});
}

/// Where this thread's run says its diagnostics: stderr, or the stream a
/// served task (59e) hands in -- `serve`'s stderr is its daemon log, and a
/// device is told a refusal in the words the command would say.
thread_local std::ostream* t_diagnostics = nullptr;

[[nodiscard]] std::ostream& diag() {
    return t_diagnostics != nullptr ? *t_diagnostics : std::cerr;
}

/// Points this thread's diagnostics at `stream` while it lives.
class DiagnosticsScope {
public:
    explicit DiagnosticsScope(std::ostream* stream) : previous_{t_diagnostics} {
        if (stream != nullptr) {
            t_diagnostics = stream;
        }
    }

    ~DiagnosticsScope() {
        t_diagnostics = previous_;
    }

    DiagnosticsScope(const DiagnosticsScope&) = delete;
    DiagnosticsScope& operator=(const DiagnosticsScope&) = delete;
    DiagnosticsScope(DiagnosticsScope&&) = delete;
    DiagnosticsScope& operator=(DiagnosticsScope&&) = delete;

private:
    std::ostream* previous_;
};

[[noreturn]] void fail_user(const std::string& message) {
    diag() << "apogee task: " << message << "\n";
    throw CLI::RuntimeError(kUserError);
}

/// One turn's events to two reporters (59e): the person's rendering and the
/// event log's, in text mode, so a run at a terminal keeps the stream a
/// `task attach` follows, exactly as `--output-format stream-json` prints it.
class FanOutReporter final : public agentloop::Reporter {
public:
    FanOutReporter(agentloop::Reporter& first, agentloop::Reporter& second)
        : first_{first}, second_{second} {}

    void on_thinking() override {
        first_.on_thinking();
        second_.on_thinking();
    }

    void on_thinking_budget_reached() override {
        first_.on_thinking_budget_reached();
        second_.on_thinking_budget_reached();
    }

    void on_thinking_token(std::string_view text) override {
        first_.on_thinking_token(text);
        second_.on_thinking_token(text);
    }

    void on_thinking_summary(std::string_view line) override {
        first_.on_thinking_summary(line);
        second_.on_thinking_summary(line);
    }

    void on_thinking_raw(std::string_view why) override {
        first_.on_thinking_raw(why);
        second_.on_thinking_raw(why);
    }

    void on_tool_status(std::string_view text) override {
        first_.on_tool_status(text);
        second_.on_tool_status(text);
    }

    void on_tool_call(const agent::ToolCallReport& report) override {
        first_.on_tool_call(report);
        second_.on_tool_call(report);
    }

    void on_notice(std::string_view text) override {
        first_.on_notice(text);
        second_.on_notice(text);
    }

    void on_queued(const harness::StatusEvent& event) override {
        first_.on_queued(event);
        second_.on_queued(event);
    }

    void on_progress(std::string_view text) override {
        first_.on_progress(text);
        second_.on_progress(text);
    }

    void on_side_call(const agentloop::SideCall& call) override {
        first_.on_side_call(call);
        second_.on_side_call(call);
    }

    void on_recall(const std::vector<agentloop::RecalledChat>& chats, int decisions) override {
        first_.on_recall(chats, decisions);
        second_.on_recall(chats, decisions);
    }

    void on_sources(const std::vector<harness::ExcerptSource>& sources) override {
        first_.on_sources(sources);
        second_.on_sources(sources);
    }

    void on_todo(const harness::TodoList& todo) override {
        first_.on_todo(todo);
        second_.on_todo(todo);
    }

    void on_clear_status() override {
        first_.on_clear_status();
        second_.on_clear_status();
    }

    void on_answer_start() override {
        first_.on_answer_start();
        second_.on_answer_start();
    }

    void on_answer_token(std::string_view text) override {
        first_.on_answer_token(text);
        second_.on_answer_token(text);
    }

    void on_answer_end() override {
        first_.on_answer_end();
        second_.on_answer_end();
    }

private:
    agentloop::Reporter& first_;
    agentloop::Reporter& second_;
};

struct TaskFlags {
    std::string goal;
    std::vector<std::string> require;
    std::vector<std::string> require_files;
    int rounds = tasks::kDefaultRounds;
    std::string model;
    std::string suite;
    bool tools = false;
    bool no_recall = false;
    bool force = false;
    bool verbose = false;
    bool no_color = false;
    bool raw = false;
    /// `--allow`, each a tool granted for the task's life (27i).
    std::vector<std::string> allow;
    /// `--on-question`: `fail`, or `answer:<text>`; empty for the default.
    std::string on_question;
    /// `--agent`: the agent whose policy the task runs under.
    std::string agent;
    /// The task `status`, `resume`, `halt` and `cancel` name; empty for the
    /// running or the newest one.
    std::string id;
    bool all = false;
    /// `run` and `resume`: the terminal's rendering, or machine mode's event
    /// stream with the task's lifecycle in it (27j).
    OutputFormat output_format = OutputFormat::Text;
    /// `status` and `list`: the human view, or one JSON document (27j).
    ReadFormat read_format = ReadFormat::Text;
    /// `run --recipe` (40c): the recipe the goal and checks expand from --
    /// the ledger's provenance once expanded. `recipes show`'s name too.
    std::string recipe;
    /// `attach --after` (59e): the last seq the reader holds.
    std::int64_t after = 0;
    /// `--input`: the recipe's `{{input}}`; unset when not given.
    std::optional<std::string> input;
    /// `--rounds`, so a recipe's own budget yields only to a typed one.
    CLI::Option* rounds_option = nullptr;
};

/// The folder as a comparison sees it: its real path when it has one.
[[nodiscard]] fs::path real_folder(const fs::path& folder) {
    std::error_code code;
    const fs::path real = fs::weakly_canonical(folder, code);
    return code ? folder.lexically_normal() : real;
}

[[nodiscard]] fs::path working_folder() {
    std::error_code code;
    const fs::path here = fs::current_path(code);
    if (code) {
        fail_user("the working folder cannot be read: " + code.message());
    }
    return real_folder(here);
}

/// The exit code a task's end means: done is success; a cancel is a
/// cancel; a provider that failed is the backend's error; anything else
/// short of done is a failure a scheduler must see -- never a silent zero.
[[nodiscard]] int exit_code_for(const tasks::Task& task, bool provider_failed) {
    if (task.status == tasks::kDone) {
        return kSuccess;
    }
    if (task.status == tasks::kCancelled) {
        return kCancelled;
    }
    if (task.status == tasks::kFailed && provider_failed) {
        return kBackendError;
    }
    return kUserError;
}

[[nodiscard]] std::string clip(std::string_view text, std::size_t limit) {
    if (text.size() <= limit) {
        return std::string{text};
    }
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    return std::string{text.substr(0, end)} + "…";
}

/// The goal on one line, for a listing.
[[nodiscard]] std::string one_line(std::string_view text, std::size_t limit) {
    std::string flat;
    for (const char c : text) {
        flat += c == '\n' || c == '\r' || c == '\t' ? ' ' : c;
    }
    return clip(flat, limit);
}

/// The status as a person reads it: a task whose process died mid-turn says
/// so, and one running now says where.
/// A waiting task's place, as a person reads it (63e): a count, never whose.
[[nodiscard]] std::string queued_words(const std::optional<int>& ahead) {
    if (!ahead.has_value()) {
        return "queued -- no member's task runs now (tasks.member_slots is 0)";
    }
    const std::string place =
        *ahead == 0 ? std::string{"next"}
                    : std::to_string(*ahead) + " task" + (*ahead == 1 ? "" : "s") + " ahead of it";
    return "queued -- " + place + "; it starts when a slot frees (the server runs it)";
}

[[nodiscard]] std::string status_words(const tasks::TaskView& view) {
    if (view.queued) {
        return queued_words(view.ahead);
    }
    if (view.process.has_value()) {
        return view.status + " (now, process " + std::to_string(*view.process) + ")";
    }
    if (view.interrupted) {
        return view.status + " (interrupted -- its process is gone; '" +
               task_door("resume", view.id) + "' continues it)";
    }
    return view.status;
}

[[nodiscard]] std::string round_row(const tasks::TaskView& view, const tasks::TurnView& turn) {
    std::ostringstream out;
    out << "  "
        << (turn.kind == tasks::kPlanRound ? std::string{"plan"} : std::to_string(turn.round))
        << "  " << turn.kind << "  "
        << (turn.outcome == "in_flight" ? std::string{"in flight"} : turn.outcome);
    if (turn.outcome == tasks::kCompleted && turn.kind != tasks::kPlanRound) {
        out << "  " << turn.checks_passed << "/" << view.checks.size() << " checks, "
            << tasks::report_words(tasks::self_report_from_string(turn.self_report));
    }
    if (turn.adopted) {
        out << "  (taken from the conversation after a restart)";
    }
    out << "  tools: " << turn.tools << " ran";
    if (!turn.denied.empty()) {
        out << ", " << turn.denied.size() << " denied";
    }
    out << "  tokens: " << turn.tokens << (turn.tokens_estimated ? " (estimated)" : "");
    return out.str();
}

/// A turn as the status's sections name it.
[[nodiscard]] std::string round_name(const tasks::TurnView& turn) {
    return turn.kind == tasks::kPlanRound ? std::string{"plan"}
                                          : "round " + std::to_string(turn.round);
}

/// On whose authority a gated call ran.
[[nodiscard]] std::string authority_words(std::string_view by) {
    if (by == tasks::kByGrant) {
        return "this task's grant";
    }
    if (by == tasks::kByPerson) {
        return "the person at the terminal";
    }
    if (by == tasks::kByConfig) {
        return "the config";
    }
    return std::string{by};
}

/// Why a gated call was refused; empty for a ledger that did not say.
[[nodiscard]] std::string refusal_words(std::string_view by) {
    if (by == tasks::kByConfig) {
        return "the config denies it";
    }
    if (by == tasks::kByNobody) {
        return "nobody present to allow it";
    }
    if (by == tasks::kByPerson) {
        return "refused at the prompt";
    }
    return {};
}

/// The task's autonomy policy, as `status` shows it (27i): what it was
/// handed -- the view's, and the declared answer, which the view never
/// carries, from the ledger: a person at this machine reads it here, and no
/// served view or event does.
void print_policy(std::ostream& out, const tasks::TaskView& view, const tasks::Task& task) {
    if (!view.policy.has_value()) {
        return;
    }
    const tasks::PolicyView& policy = *view.policy;
    if (!policy.agent.empty()) {
        out << "agent:         " << policy.agent << " -- the task runs under its policy\n";
    }
    std::string grants;
    for (const std::string& tool : policy.grants) {
        grants += (grants.empty() ? "" : ", ") + tool;
    }
    out << "grants:        "
        << (grants.empty() ? std::string{"none -- with nobody present, a tool that asks is "
                                         "denied"}
                           : grants)
        << "\n";
    out << "on question:   "
        << (policy.on_question == tasks::to_string(tasks::OnQuestion::Answer)
                ? "answer \"" + task.policy.answer +
                      "\" -- every question gets this declared answer"
                : std::string{"fail -- a question nobody answers ends the task"})
        << "\n";
}

/// One section of `task status`: `heading`, then a row per record across
/// the turns -- nothing at all when there is none.
template <typename Record, typename Row>
void print_section(std::ostream& out, const tasks::TaskView& view, std::string_view heading,
                   std::vector<Record> tasks::TurnView::* records, const Row& row) {
    bool any = false;
    for (const tasks::TurnView& turn : view.turns) {
        for (const Record& record : turn.*records) {
            if (!any) {
                out << heading << ":\n";
                any = true;
            }
            // A line (57p): a target, a question and an answer are the
            // model's or a declaration's, drawn and never obeyed; the ledger
            // keeps them as they were.
            out << "  " << round_name(turn) << ": " << ansi::inert_line(row(record)) << "\n";
        }
    }
}

[[nodiscard]] std::string on_target(const std::string& tool, const std::string& target) {
    return target.empty() ? tool : tool + " on " + target;
}

/// Every gated call let through, every refusal, every question answered.
void print_uses(std::ostream& out, const tasks::TaskView& view, const tasks::Task& task) {
    print_section(out, view, "allowed", &tasks::TurnView::allowed, [](const tasks::UseView& use) {
        return on_target(use.tool, use.target) + " -- " + authority_words(use.by);
    });
    print_section(out, view, "denied", &tasks::TurnView::denied, [](const tasks::UseView& use) {
        const std::string why = refusal_words(use.by);
        return on_target(use.tool, use.target) + (why.empty() ? std::string{} : " -- " + why);
    });
    // The view says who answered each question and never what; the answers
    // are the ledger's, in the view's own order -- every round's, in turn.
    std::vector<std::string> answers;
    for (const tasks::Round& round : task.rounds) {
        for (const tasks::Answered& question : round.answered) {
            answers.push_back(question.answer);
        }
    }
    std::size_t next = 0;
    print_section(out, view, "answered", &tasks::TurnView::answered,
                  [&answers, &next](const tasks::QuestionView& question) {
                      const std::string answer = next < answers.size() ? answers[next] : "";
                      ++next;
                      return question.question + " -- \"" + answer + "\", " +
                             (question.by == tasks::kByDeclared ? "the declared answer"
                                                                : "the person at the terminal");
                  });
}

/// `task status`, for a person: the task's view -- what every surface shows
/// -- and the declared answer beside it, which only this one does.
/// The task limits as the config holds them now (63e); the defaults where
/// it cannot be read -- a read never fails on them.
[[nodiscard]] tasks::SlotLimits queue_limits(const std::string& config_flag = {}) {
    try {
        return tasks::slot_limits(
            harness::load_config(harness::resolve_config_path(config_flag)).tasks);
    } catch (const std::exception&) {
        return tasks::SlotLimits{};
    }
}

/// The view of `task` now (63e): whether a process runs it, from every
/// running task, and a waiting one's place in line.
[[nodiscard]] tasks::TaskView task_view_now(const fs::path& root, const tasks::Task& task) {
    tasks::TaskView view = tasks::make_task_view(task, tasks::running_tasks(root));
    if (view.queued) {
        view.ahead = tasks::place_in_line(tasks::person_of_root(root), task.id,
                                          tasks::gather_queue(root), queue_limits());
    }
    return view;
}

/// The listing now, each waiting task with its place.
[[nodiscard]] tasks::TaskListView task_list_now(const fs::path& root,
                                                const std::vector<tasks::Task>& all, bool every) {
    tasks::TaskListView listed = tasks::make_task_list(all, every, tasks::running_tasks(root));
    if (std::ranges::any_of(listed.shown,
                            [](const tasks::TaskSummary& row) { return row.queued; })) {
        const tasks::QueueState state = tasks::gather_queue(root);
        const tasks::SlotLimits limits = queue_limits();
        for (tasks::TaskSummary& row : listed.shown) {
            if (row.queued) {
                row.ahead =
                    tasks::place_in_line(tasks::person_of_root(root), row.id, state, limits);
            }
        }
    }
    return listed;
}

/// A member's name for `task status` (63e), from the people registry; the
/// id where it cannot be read, and nothing for the owner.
[[nodiscard]] std::string person_name_of(const RootContext& context, const std::string& person) {
    if (person.empty()) {
        return {};
    }
    if (const httpserver::ScopeGrant* caller = scope_caller();
        caller != nullptr && caller->person == person && !caller->person_name.empty()) {
        return caller->person_name;
    }
    try {
        const secrets::PeopleRegistry people{
            secrets::people_path(harness::resolve_config_path(context.config_path))};
        if (const std::optional<secrets::Person> found = people.by_id(person)) {
            return found->name;
        }
    } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): the id is said instead
    }
    return {};
}

void print_status(std::ostream& out, const tasks::Task& task, const tasks::TaskView& view,
                  const std::string& person_name = {}) {
    out << "task " << view.id << "  " << status_words(view) << "\n";
    if (!view.person.empty()) {
        // A member's task names its person (63e); the owner's reads as ever.
        out << "person:        " << (person_name.empty() ? view.person : person_name) << "\n";
    }
    out << "goal:          " << view.goal << "\n"
        << "conversation:  " << view.conversation << "\n"
        << "folder:        " << view.folder << "\n"
        << "tools:         " << (view.tools ? "on" : "off") << "\n";
    print_policy(out, view, task);
    out << "rounds:        " << view.rounds_used << " of " << view.rounds_budget << " used\n"
        << "started:       " << view.created_at << "\n"
        << "updated:       " << view.updated_at << "\n";
    if (!view.reason.empty()) {
        out << "reason:        " << ansi::inert_line(view.reason) << "\n";
    }
    // Each check's state as the newest completed round left it.
    out << "checks:\n";
    for (const tasks::CheckView& check : view.checks) {
        out << "  [" << (check.passed ? "x" : " ") << "] " << check.description
            << (check.ran ? " -- " + check.detail : std::string{" -- not run yet"}) << "\n";
    }
    out << "  [" << (view.self_report == tasks::to_string(tasks::SelfReport::Done) ? "x" : " ")
        << "] the model reports the task done\n";
    out << "plan:" << (view.plan.empty() ? " (not recorded yet)\n" : "\n");
    if (!view.plan.empty()) {
        std::istringstream lines{view.plan};
        std::string line;
        while (std::getline(lines, line)) {
            out << "  " << ansi::inert_line(line) << "\n";  // the model's plan, a line each (57p)
        }
    }
    if (!view.turns.empty()) {
        out << "turns:\n";
        for (const tasks::TurnView& turn : view.turns) {
            out << round_row(view, turn) << "\n";
        }
    }
    print_uses(out, view, task);
}

/// The task a command names, or the running one, or the newest one; the
/// reason there is none thrown in the command's words (37e).
/// Whether `task` is one `grant` may reach (59f): every task for the person
/// (none), else those its app started -- by its id, or (62h) by its name or a
/// former one, as a task recorded before ids or before a rename was.
///
/// Since 63b a person's tasks are the ledgers in their own folder, so a
/// member's device reaches every one of theirs by construction; an app is
/// still held to those it carried (`started_via`).
[[nodiscard]] bool reachable(const tasks::Task& task, const httpserver::ScopeGrant* grant) {
    return grant == nullptr || !grant->is_app() ||
           secrets::owns_record(task.policy.started_via, httpserver::grant_row(*grant));
}

/// A member's process (63d): any id it cannot reach, real or made up, is
/// "no task '<id>' of yours" -- another's task is never told apart from
/// one that does not exist. Every other process keeps `error` as it was.
[[nodiscard]] std::string not_yours(const std::string& id, const std::string& error) {
    const httpserver::ScopeGrant* caller = scope_caller();
    const bool absent = error.starts_with("no task '") || error.starts_with("not a task id");
    if (caller != nullptr && !caller->person.empty() && absent) {
        return "no task '" + id + "' of yours";
    }
    return error;
}

/// The task `id` names -- or, unnamed, the running one or the newest -- among
/// those `grant` may reach (59f; by default, this process's own: the app its
/// `--scope-file` names, else the person). Another's is said as a task that
/// is not there.
/// The ids of the tasks in `root` that run now, that `who` may reach, newest
/// first (63e: several may).
[[nodiscard]] std::vector<std::string> running_here(const fs::path& root,
                                                    const httpserver::ScopeGrant* who) {
    std::vector<std::string> out;
    for (const tasks::Task& task : tasks::list_tasks(root)) {
        if (reachable(task, who) && tasks::task_running(root, task.id)) {
            out.push_back(task.id);
        }
    }
    return out;
}

[[nodiscard]] tasks::Task find_task(const fs::path& root, const std::string& id,
                                    bool prefer_running,
                                    const httpserver::ScopeGrant* who = app_grant(),
                                    bool refuse_several = false) {
    std::string chosen = id;
    if (chosen.empty() && prefer_running) {
        const std::vector<std::string> running = running_here(root, who);
        if (running.size() > 1 && refuse_several) {
            // Several run (63e): name them rather than guess.
            std::string names;
            for (const std::string& one : running) {
                names += (names.empty() ? "" : ", ") + one;
            }
            throw std::runtime_error{std::to_string(running.size()) +
                                     " tasks are running -- name the one you mean: " + names};
        }
        if (!running.empty()) {
            chosen = running.front();
        }
    }
    if (chosen.empty()) {
        std::vector<tasks::Task> all = tasks::list_tasks(root);
        std::erase_if(all, [&](const tasks::Task& task) { return !reachable(task, who); });
        if (all.empty()) {
            throw std::runtime_error{"no tasks yet -- '" + harness::printed_program() +
                                     " task run \"<goal>\"' starts one"};
        }
        return all.front();
    }
    std::string error;
    std::optional<tasks::Task> task = tasks::load_task(root, chosen, error);
    if (!task.has_value()) {
        throw std::runtime_error{not_yours(chosen, error)};
    }
    if (!reachable(*task, who)) {
        throw std::runtime_error{not_yours(chosen, "no task '" + chosen + "'")};
    }
    return std::move(*task);
}

/// The same, a refusal the command's user error.
[[nodiscard]] tasks::Task resolve_task(const fs::path& root, const std::string& id,
                                       bool prefer_running) {
    try {
        return find_task(root, id, prefer_running);
    } catch (const std::runtime_error& e) {
        fail_user(e.what());
    }
}

/// A new task's autonomy policy from its flags (27i), each refused before
/// anything is made: a grant, a declared answer or an agent needs tools to
/// mean anything, and a typo must never quietly grant nothing.
[[nodiscard]] tasks::AutonomyPolicy policy_from_flags(const TaskFlags& flags) {
    tasks::AutonomyPolicy policy;
    if (!flags.on_question.empty()) {
        if (const std::string refused = tasks::parse_on_question(flags.on_question, policy);
            !refused.empty()) {
            fail_user(refused);
        }
    }
    policy.grants = tasks::normalized_grants(flags.allow);
    policy.agent = flags.agent;
    if (!flags.tools) {
        if (!policy.grants.empty()) {
            fail_user("--allow needs --tools: without tools, nothing is asked");
        }
        if (policy.on_question == tasks::OnQuestion::Answer) {
            fail_user(
                "--on-question answer: needs --tools: without tools the model cannot ask a "
                "question");
        }
        if (!policy.agent.empty()) {
            fail_user(
                "--agent needs --tools: an agent's policy is over the tools a task's turns "
                "may call");
        }
    }
    return policy;
}

/// The agent `policy` names, as the config holds it now; nullopt for none.
/// An agent that asks no questions has no use for a declared answer, and
/// one that is gone cannot be run under. `resuming` names the task a resume
/// refuses.
[[nodiscard]] std::optional<harness::AgentConfig> resolve_task_agent(
    const harness::Config& config, const tasks::AutonomyPolicy& policy,
    const std::string& resuming) {
    if (policy.agent.empty()) {
        return std::nullopt;
    }
    std::optional<harness::AgentConfig> agent = harness::resolve_agent(config, policy.agent);
    if (!agent.has_value()) {
        std::string names;
        for (const harness::NamedAgent& known : harness::all_agents(config)) {
            names += (names.empty() ? "" : ", ") + known.name;
        }
        const std::string available = names.empty() ? std::string{} : " (available: " + names + ")";
        fail_user(resuming.empty()
                      ? "--agent: no agent named '" + policy.agent + "'" + available
                      : "task " + resuming + " cannot resume: it runs under the agent '" +
                            policy.agent + "', which the config no longer has" + available);
    }
    if (policy.on_question == tasks::OnQuestion::Answer && !agent->questions) {
        fail_user((resuming.empty() ? std::string{} : "task " + resuming + " cannot resume: ") +
                  "--on-question answer: the agent '" + policy.agent +
                  "' asks no questions (its questions: false), so a declared answer would "
                  "never be used");
    }
    return agent;
}

/// `flags` with the recipe they name expanded into them (40c): the goal
/// rendered from its template, its checks before the typed ones, `--tools`,
/// its budget unless `--rounds` was typed, its agent unless `--agent` was,
/// and its suggested grants -- each consented through `consent`, never
/// assumed. What `drive` then runs is the hand-typed twin, the recipe's name
/// riding along as provenance.
[[nodiscard]] TaskFlags expand_recipe(const TaskFlags& flags, const RecipeConsent& consent) {
    if (!flags.goal.empty()) {
        fail_user("--recipe '" + flags.recipe +
                  "' gives the goal -- drop the typed goal, or the recipe (its input is --input)");
    }
    const tasks::RecipeBook book = tasks::recipe_book(harness::recipes_dir());
    for (const std::string& problem : book.problems) {
        std::cerr << "[recipe] skipped: " << problem << "\n";
    }
    const tasks::RecipeEntry* entry = book.find(flags.recipe);
    if (entry == nullptr) {
        fail_user("no recipe named '" + flags.recipe + "'" +
                  (book.recipes.empty() ? std::string{} : " (there are: " + book.names() + ")") +
                  " -- '" + harness::printed_program() + " task recipes' lists them");
    }
    const tasks::Recipe& recipe = entry->recipe;
    std::string error;
    TaskFlags out = flags;
    out.goal = tasks::expand_goal(recipe, flags.input, error);
    if (!error.empty()) {
        fail_user(error);
    }
    out.require = recipe.require;
    out.require.insert(out.require.end(), flags.require.begin(), flags.require.end());
    out.require_files = recipe.require_files;
    out.require_files.insert(out.require_files.end(), flags.require_files.begin(),
                             flags.require_files.end());
    out.tools = flags.tools || recipe.tools;
    if (recipe.rounds.has_value() &&
        (flags.rounds_option == nullptr || flags.rounds_option->count() == 0)) {
        out.rounds = *recipe.rounds;
    }
    if (out.agent.empty()) {
        out.agent = recipe.agent;
    }
    for (std::string& granted : consent_to_recipe_grants(recipe, flags.allow, consent)) {
        out.allow.push_back(std::move(granted));
    }
    return out;
}

/// What a run or a resume needs to know, beyond the flags.
struct Drive {
    std::optional<tasks::Task> existing;
    /// The folder the task works in; empty, the working folder (59e).
    fs::path folder{};
    /// A served task's server (59e), or null.
    const ServedTaskServer* server = nullptr;
    /// The run's cancellation in place of Ctrl-C's (59e).
    std::optional<harness::CancellationToken> stop{};
    /// Told the task's id once the run begins (59e).
    std::function<void(const std::string&)> on_started{};
    /// A paired app's grant for a served task (59f).
    std::optional<httpserver::ScopeGrant> grant{};
    /// `serve`'s dispatcher starting a waiting task (63e): it runs only if
    /// its ledger still says `queued`, and finding no free slot after all
    /// leaves it waiting, untouched.
    bool from_queue = false;
};

/// From the lock to the run (57u): a refusal in between -- a grant, a
/// backend, a suite -- leaves no request it never read, and a new task no
/// directory, which `task list` would otherwise find with no ledger in it.
/// Dropped before the lock is let go, and kept from the run on, which reads
/// and clears the request itself.
class StartingRun {
public:
    StartingRun(fs::path root, std::string id) : root_{std::move(root)}, id_{std::move(id)} {}

    ~StartingRun() {
        if (!started_) {
            tasks::discard_unread_request(root_, id_);
        }
    }

    StartingRun(const StartingRun&) = delete;
    StartingRun& operator=(const StartingRun&) = delete;
    StartingRun(StartingRun&&) = delete;
    StartingRun& operator=(StartingRun&&) = delete;

    /// The run begins: what the request asks is its to honour.
    void started() noexcept {
        started_ = true;
    }

private:
    fs::path root_;
    std::string id_;
    bool started_ = false;
};

/// Appends `task_queued` to the task's event log (63e): its place now. The
/// caller holds the task's writer lock, the log's one writer. False when the
/// log cannot be opened, which is said and never fatal.
bool log_task_queued(const fs::path& root, const tasks::Task& task,
                     const std::optional<int>& ahead) {
    std::string error;
    std::optional<tasks::EventLogWriter> log = tasks::EventLogWriter::open(root, task.id, error);
    if (!log.has_value()) {
        diag() << "apogee task: the event log is not kept: " << error << "\n";
        return false;
    }
    std::ostringstream line;
    JsonReporter reporter{line};
    reporter.emit_task_queued(task.id, ahead, task.queued_at);
    std::string text = line.str();
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    return log->append(text) != 0;
}

/// A task with no free slot on `serve` waits (63e): its ledger written
/// `queued` -- a new one created first, its conversation with it -- and its
/// place said in its event log, so a device attached to it sees it wait.
void enqueue_task(const fs::path& root, tasks::Task& task, logger::Session& session, bool fresh,
                  std::chrono::system_clock::time_point minted, const std::string& person,
                  const tasks::SlotLimits& limits, const std::string& why) {
    if (fresh) {
        logger::save(session);
        task.created_at = tasks::timestamp(minted);
        tasks::record_transition(task, tasks::kCreatedEvent, task.created_at, 0, task.goal);
    }
    if (task.status != tasks::kQueued) {
        // A resume joins the end of its person's line.
        task.status = std::string{tasks::kQueued};
        task.reason.clear();
        task.stopped_by.reset();
        task.queued_at = tasks::now_timestamp();
        tasks::record_transition(task, tasks::kQueuedEvent, task.queued_at, 0, why);
    }
    if (const std::string failure = tasks::save_task(root, task); !failure.empty()) {
        fail_user("the task's ledger could not be written: " + failure);
    }
    const std::optional<int> ahead =
        tasks::place_in_line(person, task.id, tasks::gather_queue(root), limits);
    (void)log_task_queued(root, task, ahead);
    diag() << "task " << task.id << " " << queued_words(ahead) << "\n";
}

/// `task run` and `task resume`: the session assembled as `chat` assembles
/// one, with nobody to ask, and the runner driven over its turns.
/// In machine mode the events go to `events` -- stdout for the command, a
/// stream of the shell's own for a run it started (37e).
void drive(const RootContext& context, const MachineBudgetSource& machine, const TaskFlags& flags,
           const Drive& what, std::ostream& events = std::cout) {
    // Machine mode (27j): stdout carries the event stream and nothing else --
    // the turns' events and the task's lifecycle around them -- and nobody is
    // asked anything: the run reads no input, so there is no one to answer.
    const bool machine_mode = flags.output_format == OutputFormat::StreamJson;
    const bool decorate = !machine_mode && platform::is_terminal(platform::StandardStream::Out);
    // Whose task it is (63b): a served task's caller's person -- it runs in
    // the server's own process -- else this process's. Its ledger and its
    // conversation live in that person's folder.
    const std::string task_person =
        what.grant.has_value() ? what.grant->person : harness::process_person();
    const fs::path root =
        what.grant.has_value() ? harness::tasks_dir_of(task_person) : harness::tasks_dir();
    if (what.grant.has_value() && !task_person.empty()) {
        // A member's served task: nothing of a guest's is kept (63a), and a
        // member's folder is made private before its first ledger.
        if (!what.grant->keeps) {
            fail_user(
                "nothing is kept for this person on this server, so a task cannot run "
                "for them");
        }
        if (const harness::SeedResult seeded = harness::seed_person(task_person); !seeded.ok()) {
            fail_user(seeded.error);
        }
    }

    harness::Config config;
    fs::path config_path;
    if (what.server != nullptr) {
        // A served task (59e) runs on the config the server runs on, as
        // every other caller of its Harness does -- an app's narrowed to
        // its scope (59f), recall off with it.
        config = what.grant.has_value()
                     ? scope::narrow_config(*what.server->config, what.grant->scope)
                     : *what.server->config;
        config_path = what.server->config_path;
    } else {
        try {
            config_path = harness::resolve_config_path(context.config_path);
            config = harness::load_config(config_path);
        } catch (const harness::ConfigError& e) {
            fail_user(e.what());
        }
    }

    // --- the task: a new one, or the one named -----------------------------
    const fs::path here = what.folder.empty() ? working_folder() : real_folder(what.folder);
    std::string task_id;
    // One reading of the clock names a new task and dates it: `list_tasks`
    // orders a second's tasks by their ids.
    const std::chrono::system_clock::time_point minted = std::chrono::system_clock::now();
    tasks::AutonomyPolicy policy;
    if (what.existing.has_value()) {
        task_id = what.existing->id;
        policy = what.existing->policy;
    } else {
        if (flags.goal.empty()) {
            fail_user("a task needs a goal: " + harness::printed_program() +
                      " task run \"<goal>\", or a recipe's: --recipe <name>");
        }
        for (const std::string& text : flags.require) {
            if (text.empty()) {
                fail_user("--require needs the text the answer must contain");
            }
        }
        for (const std::string& path : flags.require_files) {
            if (path.empty()) {
                fail_user("--require-file needs a path");
            }
        }
        if (!flags.suite.empty()) {
            harness::Config probe = config;
            if (const std::string refused = select_suite(probe, flags.suite); !refused.empty()) {
                fail_user("--suite: " + refused);
            }
        }
        policy = policy_from_flags(flags);
        // Whose it is (63b: the person) and the credential that carried the
        // start (59f's: an app's own, which it alone reaches).
        policy.started_by = task_person;
        policy.started_via = what.grant.has_value()
                                 ? secrets::record_owner(httpserver::grant_row(*what.grant))
                                 : task_starter();
        task_id = tasks::new_task_id(root, minted);
    }
    // The agent whose policy the task runs under, read as the config has it
    // now -- on a resume too: a task never runs under a policy the config no
    // longer holds.
    const std::optional<harness::AgentConfig> agent_entry =
        resolve_task_agent(config, policy, what.existing.has_value() ? task_id : std::string{});

    // A task slot first (63e): at a terminal the owner's own slot, refused
    // in today's words when busy; on `serve` a busy pool means the task
    // waits its turn -- and a fresh start never jumps a line already there.
    const tasks::SlotLimits limits = tasks::slot_limits(config.tasks);
    const bool served = what.server != nullptr;
    bool waits = false;
    std::string wait_reason;
    std::optional<tasks::SlotLock> lock;
    {
        bool behind = false;
        if (served && !what.from_queue) {
            tasks::QueueState state = tasks::gather_queue(root);
            const bool others_wait =
                std::ranges::any_of(state.waiting, [&](const tasks::Waiting& one) {
                    return one.person.empty() == task_person.empty() && one.id != task_id;
                });
            if (others_wait) {
                std::erase_if(state.waiting, [&](const tasks::Waiting& one) {
                    return one.person == task_person && one.id == task_id;
                });
                state.waiting.push_back(tasks::Waiting{
                    .person = task_person, .id = task_id, .queued_at = tasks::now_timestamp()});
                const std::optional<tasks::Waiting> next = tasks::next_to_start(state, limits);
                behind = !next.has_value() || next->id != task_id || next->person != task_person;
            }
        }
        tasks::SlotOutcome slot =
            behind ? tasks::SlotOutcome{.verdict = tasks::SlotVerdict::Wait,
                                        .lock = std::nullopt,
                                        .reason = "other tasks wait for a slot before it"}
                   : tasks::acquire_slot(root, task_id, task_person, limits, served);
        if (slot.verdict == tasks::SlotVerdict::Refuse) {
            fail_user(slot.reason);
        }
        if (slot.verdict == tasks::SlotVerdict::Wait) {
            if (what.from_queue) {
                // Taken between the dispatcher's look and this one: it stays
                // in line, untouched, and no start is said.
                diag() << "apogee task: task " << task_id << " still waits for a slot\n";
                return;
            }
            waits = true;
            wait_reason = slot.reason;
            const tasks::QueueState state = tasks::gather_queue(root);
            const auto mine = std::ranges::count_if(state.waiting, [&](const tasks::Waiting& one) {
                return one.person == task_person && one.id != task_id;
            });
            if (mine >= limits.queue_per_member) {
                fail_user("no free task slot, and " + std::to_string(mine) + " task" +
                          (mine == 1 ? "" : "s") +
                          " of yours already wait -- the most tasks.queue_per_member (" +
                          std::to_string(limits.queue_per_member) +
                          ") allows; start this once one has run");
            }
        } else {
            lock = std::move(slot.lock);
        }
    }
    // A stop may be sent from here on, before the ledger is read or written:
    // the slot names this task. Declared after the slot, so it is let go
    // first (57u).
    StartingRun starting{root, task_id};
    // The task's one writer (63e): nothing else writes the ledger this run is
    // about to read, and a second resume of a running task is refused here,
    // whatever slot it found. Declared after `starting`, so it is let go
    // before the folder a refused new task leaves is cleared.
    std::optional<tasks::WriterLock> writer;
    {
        std::string writer_error;
        writer = tasks::WriterLock::acquire(root, task_id, writer_error);
        if (!writer.has_value()) {
            fail_user(writer_error);
        }
    }

    tasks::Task task;
    logger::Session session;
    logger::KnownDependencies known;
    known.backends = config.backend_names();
    known.suites = config.suite_names();
    known.check_suites = true;
    if (what.existing.has_value()) {
        std::string error;
        std::optional<tasks::Task> loaded = tasks::load_task(root, task_id, error);
        if (!loaded.has_value()) {
            fail_user(error);
        }
        task = std::move(*loaded);
        if (what.from_queue && task.status != tasks::kQueued) {
            // Halted or cancelled while it waited: it never runs (63e).
            diag() << "apogee task: task " << task.id << " is no longer queued (" << task.status
                   << ")\n";
            return;
        }
        if (const std::string refused = task_resume_refusal(task, here); !refused.empty()) {
            fail_user(refused);
        }
        try {
            logger::LoadedSession loaded_session =
                logger::load_of(task.session_id, known, task_person);
            session = std::move(loaded_session.session);
            for (const logger::ResumeWarning& warning : loaded_session.warnings) {
                diag() << "[resume] " << warning.message << "\n";
                if (warning.kind == logger::WarningKind::BackendMissing) {
                    session.backend.clear();
                }
            }
        } catch (const std::exception& e) {
            fail_user("task " + task.id + "'s conversation " + task.session_id +
                      " cannot be read (" + e.what() + ") -- the task cannot resume");
        }
    } else {
        task.id = task_id;
        task.recipe = flags.recipe;
        // The goal and the text a round must contain are kept as text: the
        // ledger is a strict JSON dump, and a round's answer is UTF-8 (the
        // Harness's), so a check against the bytes as typed could never pass.
        // A --require-file path stays as given -- it names a file on disk.
        task.goal = harness::valid_utf8(flags.goal);
        for (const std::string& text : flags.require) {
            task.checks.push_back(tasks::Check{.kind = tasks::CheckKind::Require,
                                               .value = harness::valid_utf8(text)});
        }
        for (const std::string& path : flags.require_files) {
            // Absolute where the task starts, so a check reads exactly the
            // file the status names.
            task.checks.push_back(
                tasks::Check{.kind = tasks::CheckKind::RequireFile,
                             .value = (here / fs::path{path}).lexically_normal().string()});
        }
        task.rounds_budget = flags.rounds;
        task.working_directory = here.string();
        task.tools = flags.tools;
        task.policy = policy;
        session.chat_id = logger::new_chat_id();
        task.session_id = session.chat_id;
        session.task = task.id;
        session.person = task_person;
        session.title = sanitize_title("task: " + task.goal);
    }

    // --- the session's providers, as `chat` builds them ------------------------
    // A served task (59e) runs on the server's own Harness and providers:
    // its model calls are one more caller on the server's lanes, and a local
    // model the server holds is never loaded a second time.
    backends::BuildOptions build_options;
    build_options.config_path = config_path;
    std::optional<harness::Harness> own_harness;
    std::optional<backends::BuildResult> own_built;
    if (what.server == nullptr) {
        own_harness.emplace(config);
        own_built.emplace(backends::build_providers(*own_harness, build_options));
    }
    harness::Harness& harness = what.server != nullptr ? *what.server->harness : *own_harness;
    const backends::BuildResult& built = what.server != nullptr ? *what.server->built : *own_built;
    // The backend a task names answers it under its own name or not at all
    // (M29), as chat's opening holds it: `-m` on a new task, and on a resume
    // the backend its conversation was left on. One that did not start, or a
    // name the config defines nowhere, is refused before anything is made or
    // run -- the router would answer every round from the default. One a
    // resume no longer finds configured was let go above, said, as a chat's.
    const std::string named = what.existing.has_value() ? session.backend : flags.model;
    if (const std::string refused = named_backend_refusal(config, built, named); !refused.empty()) {
        fail_user(what.existing.has_value() ? "task " + task.id + " cannot resume: " + refused
                                            : refused);
    }
    if (built.constructed_count() == 0) {
        std::string message = "no usable backend is configured";
        if (!built.skipped_summary().empty()) {
            message += " -- " + built.skipped_summary();
        }
        fail_user(message);
    }

    TerminalWriter status_writer{diag()};
    CliReporter::Options reporter_options;
    reporter_options.answer_stream = &std::cout;
    reporter_options.decorate = decorate;
    reporter_options.verbosity = flags.verbose ? ansi::Verbosity::Verbose : ansi::Verbosity::Line;
    reporter_options.style =
        ansi::Style::detect(flags.no_color ? ansi::ColorMode::Never : ansi::ColorMode::Auto);
    reporter_options.width = static_cast<std::size_t>(platform::terminal_width().value_or(80));
    reporter_options.markdown = !flags.raw && config.ui.markdown;
    reporter_options.hyperlinks = ansi::hyperlinks_supported();
    reporter_options.answer_is_terminal = platform::is_terminal(platform::StandardStream::Out);
    CliReporter reporter{status_writer, reporter_options};
    const ansi::Style& style = reporter_options.style;
    // A model loading says so on the spinner -- never into machine mode's
    // stream, as `chat`'s.
    if (!machine_mode) {
        harness.listen_for_loads(
            [&reporter](std::string_view backend, const harness::StatusEvent& event) {
                reporter.on_model_load(backend, event);
            });
    }

    // The suite: the flag on a new task, the session's on a resumed one, else
    // the config's default -- as `chat` chooses it.
    std::optional<std::string> chosen_suite;
    if (!what.existing.has_value() && !flags.suite.empty()) {
        harness::Config probe = config;
        (void)select_suite(probe, flags.suite);  // validated above
        chosen_suite = probe.models.default_suite;
    } else if (session.suite.has_value() && session.suite->empty()) {
        chosen_suite = std::string{};
    } else if (session.suite.has_value()) {
        if (harness::Config probe = config; select_suite(probe, *session.suite).empty()) {
            chosen_suite = probe.models.default_suite;
        }
    }
    // Every member of the suite the task runs under answers under its own
    // name or the task is refused before anything is made -- one that did not
    // start as well as one naming nothing (57d), as chat's opening holds it:
    // asked before the suite is switched to, so nothing is rebuilt for it.
    {
        harness::Config probe = config;
        if (chosen_suite.has_value()) {
            probe.models.default_suite = *chosen_suite;
        }
        if (const std::string refused = validate_active_suite(probe, built); !refused.empty()) {
            fail_user(what.existing.has_value() ? "task " + task.id + " cannot resume: " + refused
                                                : refused);
        }
    }
    if (chosen_suite.has_value() && *chosen_suite != config.models.default_suite) {
        if (what.server != nullptr) {
            // Switching suites rebuilds providers: on the server's Harness
            // that would move every other caller's models under them.
            fail_user("a task on the server runs under the server's suite (" +
                      (config.models.default_suite.empty() ? std::string{"none"}
                                                           : config.models.default_suite) +
                      ") -- '" + *chosen_suite + "' is not the one it serves");
        }
        for (const std::string& line :
             activate_suite(harness, config, *chosen_suite, build_options)) {
            reporter.status().print_line(style.tag(ansi::Role::Warning) + " " + line);
        }
    }
    std::optional<models::SuiteFootprint> footprint;
    if (!config.models.default_suite.empty()) {
        footprint = price_suite(config, config.models.default_suite, machine);
        if (const std::string refused = admission_refusal(*footprint, "--force");
            !refused.empty() && !flags.force) {
            fail_user(refused);
        }
    }
    const bool forced =
        footprint.has_value() && footprint->admission() == models::Admission::OverBudget;
    const harness::SessionHold hold{harness};
    if (!config.models.default_suite.empty()) {
        session.suite = config.models.default_suite;
    } else if (chosen_suite.has_value()) {
        session.suite = std::string{};
    }
    // A new task runs on `task run`'s one choice of backend, which its
    // completion reads too (CLI-M36); a resume on the one its conversation
    // was left on.
    session.backend = what.existing.has_value()
                          ? harness::resolve_backend_key(
                                config, harness::RoleRequest{.role = harness::ModelRole::Chat,
                                                             .entry_backend = session.backend})
                          : task_chat_backend(config, flags.model, flags.suite);
    if (what.server != nullptr) {
        // As `serve` serves no vendor-CLI backend over HTTP: one runs on the
        // person's own subscription, at the terminal.
        if (const harness::BackendConfig* entry = config.find_backend(session.backend);
            entry != nullptr && httpserver::is_vendor_cli(entry->type)) {
            fail_user("a task on the server never runs on " + session.backend +
                      ": a vendor-CLI backend runs on a personal subscription and is not served");
        }
    }
    if (waits) {
        // No free slot on `serve` (63e): the task's ledger is written now,
        // `queued`, so every surface shows it and a restarted server keeps
        // it; the dispatcher starts it through this same path when its turn
        // comes.
        enqueue_task(root, task, session, !what.existing.has_value(), minted, task_person, limits,
                     wait_reason);
        starting.started();
        if (what.on_started) {
            what.on_started(task.id);
        }
        return;
    }
    harness.resume_conversation(session.backend, session.chat_id);
    int saved_compactions = session.compactions;

    // --- the tools, and what the task may do with them (27i) --------------------
    // Composed before anything is written: a grant wider than the config or
    // the agent allows is refused with no task made, and a resume is held to
    // the config and the agent as they are now. And before any MCP server
    // starts (CLI-M38): every grant that names no MCP tool is held to the
    // ceiling over the registry built without dialling, so a refusal the
    // flags alone decide starts no program of the person's; only an `mcp__`
    // grant waits for the servers, the one place that can judge it.
    const auto refuse_grants = [&what, &task](const std::string& refusal) {
        fail_user(what.existing.has_value()
                      ? "task " + task.id + " cannot resume: " + refusal +
                            " (its grants are held to the config and its agent as they are now)"
                      : refusal);
    };
    // An attended answer names its person where this process knows its
    // caller (63d): a served child. At the terminal it names no one, and
    // reads as the owner's, as every ledger before it.
    const tasks::TurnRecorder recorder{scope_caller() != nullptr
                                           ? std::optional<tasks::Actor>{process_task_controller()}
                                           : std::nullopt};
    agent::ToolRegistry available;
    const auto mcp_registry = std::make_shared<mcp::Registry>();
    const auto member_calls = std::make_shared<agentloop::MemberCalls>(harness);
    if (task.tools) {
        // Under an agent, the servers it names and none else, and none at all
        // when it calls no tools (Milestone X). Its policy narrows the
        // registry in `compose_task_gate`, where the ceiling can name it.
        std::optional<std::vector<std::string>> servers;
        if (agent_entry.has_value()) {
            servers = agent_entry->tools == harness::AgentToolPolicy::None
                          ? std::vector<std::string>{}
                          : agent_entry->mcp;
        }
        const BuiltInToolOptions tool_options{
            .config = &config,
            .harness = &harness,
            .mcp_servers = servers,
            .mcp = mcp_registry,
            .mcp_status = mcp_status_line(reporter.status()),
            .mcp_server_log = flags.verbose ? mcp::StderrTail::Sink{[](std::string_view bytes) {
                std::cerr << bytes << std::flush;
            }}
                                            : mcp::StderrTail::Sink{},
            // A served task's tools act in its folder (59e), as a network
            // session's child does in its own.
            .working_directory = what.server != nullptr ? here : fs::path{}};
        agent::ToolRegistry assembled = make_native_tools(tool_options);
        if (what.grant.has_value()) {
            // An app's served task (59f): its classes alone.
            assembled = scope::narrow_tools(assembled, what.grant->scope);
        }
        // A fixed pin that leaves out `mcp` dials nothing: its tools would
        // be pinned away unoffered.
        const bool dials = pin_keeps_mcp(config, session.backend);
        {
            const agent::ToolRegistry native = pin_toolset(assembled, config, session.backend);
            const agent::ToolRegistry offered =
                agent_entry.has_value() ? apply_tool_policy(native, agent_entry->tools) : native;
            std::vector<std::string> grants;
            std::ranges::copy_if(
                task.policy.grants, std::back_inserter(grants),
                [](const std::string& grant) { return !mcp::is_namespaced(grant); });
            // The servers' tools are named in a listing of what asks only
            // where a server's writer could be offered at all.
            const bool servers_ask = dials && (!agent_entry.has_value() ||
                                               agent_entry->tools == harness::AgentToolPolicy::All);
            if (const std::string refused = task_grant_refusal(
                    config, grants, native, offered, task.policy.agent,
                    agent_entry.has_value() ? &*agent_entry : nullptr,
                    platform::supports_child_processes(),
                    servers_ask ? mcp_servers_dialled(tool_options) : std::vector<std::string>{});
                !refused.empty()) {
                refuse_grants(refused);
            }
        }
        if (dials) {
            connect_mcp_tools(assembled, tool_options);
            if (what.grant.has_value()) {
                assembled = scope::narrow_tools(assembled, what.grant->scope);
            }
        }
        available = pin_toolset(assembled, config, session.backend);
    }
    // The person at the terminal, when there is one: policy adds to the human
    // path, never replaces it -- anything not granted is asked about, as a
    // chat asks. With nobody there the prompt is null and `ask` denies.
    // In machine mode nobody is: stdin is not the person's, and a prompt on
    // the terminal would be an input channel the protocol does not have.
    const PersonPrompt person =
        machine_mode ? PersonPrompt{}
                     : PersonPrompt{[&reporter, &style,
                                     &config_path](std::shared_ptr<SessionApprovals> approvals) {
                           return terminal_confirm_fn(reporter.status(), style, config_path,
                                                      std::move(approvals));
                       }};
    TaskGate composed = compose_task_gate(
        config, available, task.policy, agent_entry.has_value() ? &*agent_entry : nullptr, person);
    if (!composed.refusal.empty()) {
        refuse_grants(composed.refusal);
    }
    if (what.grant.has_value()) {
        // A granted class is a standing grant; the config's deny still wins.
        composed.gate.permission =
            scope::scoped_permission(std::move(composed.gate.permission), what.grant->scope);
        composed.standing =
            scope::scoped_permission(std::move(composed.standing), what.grant->scope);
    }
    agent::ToolRegistry registry = std::move(composed.tools);
    agent::ToolRegistry observed;
    std::unique_ptr<agentloop::ToolSelection> selection;
    if (task.tools) {
        // The consult tool when the suite designates members (27f).
        for (const std::string& note :
             tools::register_consult_tool(registry, harness, member_calls).notes) {
            reporter.status().print_line(style.tag(ansi::Role::Warning) + " " + note);
        }
        observed = recorder.observe(registry);
        std::string ranked_by;
        selection = make_tool_selection(harness, config, observed, config_path, ranked_by);
        if (is_base_model(harness, session.backend)) {
            reporter.status().print_line(style.tag(ansi::Role::Warning) + " " +
                                         base_model_tools_note(session.backend));
        }
    }
    // An app's own tools (60c): a served task an app started, whose scope
    // grants `tools:client`, offers the tools that app's connection declares
    // -- run in the app's code, never here -- while that connection lives;
    // dropped, the app's call in flight fails with its outcome unknown and
    // its tools are out by the next round, the task going on with the
    // server's.
    std::shared_ptr<devicetools::RemoteDevices> app_tools;
    if (task.tools && what.server != nullptr && what.server->app_tools != nullptr &&
        what.grant.has_value() && scope::has_tool_class(what.grant->scope, "client")) {
        app_tools = what.server->app_tools->follow(
            what.grant->app, devicetools::RemoteOptions{.on_log = [](std::string_view line) {
                logger::log(logger::Level::Info, "task", std::string{line});
            }});
    }
    // Watched, never widened by the watching: every call the gate lets through
    // recorded with its authority, every refusal with its reason.
    const tasks::WatchedGate watched = recorder.watch(composed.gate.permission, composed.standing,
                                                      task.policy.grants, composed.gate.confirm);
    const ToolGate gate{.permission = watched.permission, .confirm = watched.confirm};
    // `ask_user` is offered where a chat offers it -- with tools -- unless the
    // agent asks no questions. The declared answer serves every question;
    // with none declared, the person at the terminal answers, and with nobody
    // there a question ends the task, naming it.
    agentloop::AskFn ask;
    if (task.tools && (!agent_entry.has_value() || agent_entry->questions)) {
        if (task.policy.on_question == tasks::OnQuestion::Answer) {
            ask = recorder.declared_answer(task.policy.answer);
        } else if (agentloop::AskFn there = machine_mode
                                                ? agentloop::AskFn{}
                                                : terminal_ask_fn(reporter.status(), style);
                   there) {
            ask = recorder.person(std::move(there));
        } else {
            ask = tasks::fail_on_question();
        }
    }

    if (!what.existing.has_value()) {
        // The session exists from the start, naming its task: a resume that
        // later finds it gone knows it was deleted, not never made.
        logger::save(session);
        task.created_at = tasks::timestamp(minted);
        tasks::record_transition(task, tasks::kCreatedEvent, task.created_at, 0, task.goal);
        if (const std::string failure = tasks::save_task(root, task); !failure.empty()) {
            fail_user("the task's ledger could not be written: " + failure);
        }
    }
    logger::log(
        logger::Level::Info, "task",
        "task " + task.id + " on backend " + session.backend + ", session " + session.chat_id);

    ChatRecall recall{harness, config, session, config.memory.recall && !flags.no_recall};
    for (const std::string& line : recall.catch_up({})) {
        reporter.status().print_line(style.dim("[memory] " + line));
    }

    reporter.status().print_line(
        "[task] " + task.id + (what.existing.has_value() ? " resumed" : "") + "  ·  " +
        session.backend + banner_suite(config.models.default_suite, forced) + "  ·  chat " +
        session.chat_id);
    if (footprint.has_value()) {
        reporter.status().print_line(style.tag(ansi::Role::Apogee) + " " +
                                     admission_line(*footprint, forced));
    }

    const RagSettings rag{
        .flag_given = false, .flag_value = {}, .limit = 4, .config_path = config_path};
    // The task's event log (59e): the machine-mode stream, kept beside the
    // ledger by the lock's holder alone, line for line -- in machine mode
    // what stdout carries, unchanged; in text mode the same stream, kept for
    // a `task attach` beside the person's rendering. A log that cannot be
    // opened is said and the run goes on without it.
    std::optional<tasks::EventLogWriter> event_log;
    {
        std::string log_error;
        event_log = tasks::EventLogWriter::open(root, task.id, log_error);
        if (!event_log.has_value()) {
            diag() << "apogee task: the event log is not kept: " << log_error << "\n";
        }
    }
    std::unique_ptr<LogTeeBuf> log_buf;
    std::unique_ptr<std::ostream> log_stream;
    if (event_log.has_value()) {
        log_buf = std::make_unique<LogTeeBuf>(&*event_log, machine_mode ? &events : nullptr);
        log_stream = std::make_unique<std::ostream>(log_buf.get());
    }
    std::ostream* const stream_out =
        log_stream != nullptr ? log_stream.get() : (machine_mode ? &events : nullptr);
    // The task's events and the turns' events on stdout, in machine mode; a
    // person's rendering otherwise, the stream then going to the log alone.
    const std::unique_ptr<JsonReporter> machine_reporter =
        stream_out != nullptr ? std::make_unique<JsonReporter>(*stream_out) : nullptr;
    std::unique_ptr<FanOutReporter> fan_out;
    if (!machine_mode && machine_reporter != nullptr) {
        fan_out = std::make_unique<FanOutReporter>(reporter, *machine_reporter);
    }
    agentloop::Reporter& turn_reporter = machine_mode
                                             ? static_cast<agentloop::Reporter&>(*machine_reporter)
                                         : fan_out ? static_cast<agentloop::Reporter&>(*fan_out)
                                                   : static_cast<agentloop::Reporter&>(reporter);
    const auto notice = [&reporter, &style, machine_mode](const std::string& message) {
        if (machine_mode) {
            // stdout carries only protocol events, so a diagnostic goes to
            // stderr -- machine mode's rule, as `chat`'s.
            diag() << "apogee: " << message << "\n";
            return;
        }
        reporter.keep_line(style.tag(ansi::Role::Warning) + " " + message);
    };

    bool provider_failed = false;
    const tasks::TurnFn turn = [&](const tasks::TurnRequest& request) -> tasks::TurnResult {
        reporter.set_resting_label(request.round == 0
                                       ? std::string{"Planning…"}
                                       : "Round " + std::to_string(request.round) + " of " +
                                             std::to_string(request.budget) + "…");
        if (decorate) {
            reporter.status().print_line("");
        }
        // What the session was before the turn: a turn cut short leaves it
        // just so -- as a kill would -- so the round, run again on resume, is
        // said once in the conversation.
        const logger::Session before = session;
        if (app_tools != nullptr) {
            // The app's tools as its connection declared them since the last
            // round (60c): in, or out for a connection gone.
            app_tools->set_turn(request.cancellation);
            const devicetools::RemoteDevices::Applied applied = app_tools->apply(registry);
            for (const std::string& note : applied.notes) {
                if (machine_reporter != nullptr) {
                    machine_reporter->on_notice(note);
                } else {
                    notice(note);
                }
            }
            if (applied.changed) {
                observed = recorder.observe(registry);
            }
        }
        tasks::TurnResult result;
        harness::FinishReason chat_finish = harness::FinishReason::Stop;
        harness::Usage chat_usage;
        try {
            const ChatTurnResult chat =
                run_chat_turn(harness, session, request.message, task.tools ? &observed : nullptr,
                              selection.get(), member_calls.get(), ask, gate, turn_reporter, notice,
                              rag, {}, nullptr, &recall, request.cancellation);
            result.completed = chat.completed;
            result.cancelled = chat.cancelled;
            result.error = chat.error;
            result.allowance = chat.allowance;
            provider_failed = provider_failed || !chat.error.empty();
            result.answer = chat.run.answer;
            result.tokens = chat.run.tokens.tokens;
            result.tokens_estimated = chat.run.tokens.estimated;
            chat_finish = chat.run.finish_reason;
            chat_usage = chat.run.usage;
        } catch (const tasks::UnansweredQuestion& question) {
            result.question = question.question();
        }
        result.tools = recorder.take_tools();
        result.denied = recorder.take_denials();
        result.allowed = recorder.take_allowed();
        result.answered = recorder.take_answered();
        if (machine_reporter != nullptr) {
            // The turn ends as a machine-mode turn ends: its `result`, or the
            // machine-readable half of why it did not finish.
            if (result.completed) {
                harness::ChatResponse response;
                response.message = session.messages.empty() ? harness::ChatMessage::assistant("")
                                                            : session.messages.back();
                response.model = session.backend;
                // The final call's reason and the turn's usage, as chat's
                // result carries them (APG-25).
                response.finish_reason = chat_finish;
                response.usage = chat_usage;
                machine_reporter->emit_result(response);
            } else if (!result.question.empty()) {
                machine_reporter->emit_error(
                    "the model asked a question and no one is present to answer it: " +
                    result.question);
            } else if (!result.error.empty()) {
                machine_reporter->emit_error(result.error);
            } else {
                machine_reporter->emit_error("cancelled");
            }
        }
        if (!result.completed) {
            session = before;
            logger::save(session);
        }
        if (session.compactions != saved_compactions) {
            saved_compactions = session.compactions;
            harness.save_conversation(session.backend, session.chat_id,
                                      progress_sink(turn_reporter));
        }
        if (decorate) {
            reporter.status().print_line("");
        }
        return result;
    };

    if (machine_reporter != nullptr) {
        // Once, first -- the protocol's rule -- then the task's lifecycle.
        // A task reads nothing from its driver, so it accepts no line and
        // nobody is asked over the protocol (28d). It names the chat it
        // drives (M28), written from the task's start.
        machine_reporter->begin_session(
            session.backend, MachineCapabilities{.accepts = {}, .tools = task.tools, .ask = false},
            std::nullopt, false, session.chat_id);
    }

    // One task event per transition the ledger holds, and one per grant used:
    // machine mode's view of the run.
    std::function<void(const tasks::Task&, std::size_t)> on_transition;
    std::function<void(const tasks::Task&, int, const tasks::Permit&)> on_grant;
    if (machine_reporter != nullptr) {
        on_transition = [&machine_reporter, &root](const tasks::Task& written, std::size_t index) {
            machine_reporter->emit_task_transition(written, index, tasks::running_tasks(root));
        };
        on_grant = [&machine_reporter](const tasks::Task& running, int round,
                                       const tasks::Permit& permit) {
            machine_reporter->emit_task_grant(running, round, permit);
        };
    }

    // Ctrl-C, at a terminal; a served task's own stop (59e), which must
    // never take the server's signals.
    std::optional<InterruptScope> interrupt;
    if (!what.stop.has_value()) {
        interrupt.emplace();
    }
    starting.started();
    if (what.on_started) {
        what.on_started(task.id);
    }
    const tasks::RunOutcome outcome = tasks::run_task(tasks::RunRequest{
        .root = root,
        .task = task,
        // A task that waited and never ran starts (63e).
        .resume = what.existing.has_value() &&
                  std::ranges::any_of(task.transitions,
                                      [](const tasks::Transition& one) {
                                          return one.event == tasks::kStartedEvent ||
                                                 one.event == tasks::kResumedEvent;
                                      }),
        .turn = turn,
        .say =
            [&reporter, &style](std::string_view line) {
                // The narration repeats a model's target and
                // question: a line, before it is styled (57p).
                reporter.status().print_line(style.dim(ansi::inert_line(line)));
            },
        .interrupt = what.stop.has_value() ? *what.stop : InterruptScope::token(),
        .poll = std::chrono::milliseconds{200},
        .on_transition = on_transition,
        .on_grant = on_grant});

    // A clean end of the session, as `chat`'s clean exit: its summary for
    // recall and the model's saved state -- not after a cancel, which asked
    // for no more model calls.
    if (outcome.task.status != tasks::kCancelled) {
        if (const std::string said = recall.finish({}); !said.empty()) {
            reporter.status().print_line(style.dim("[memory] " + said));
        }
        harness.save_conversation(session.backend, session.chat_id, progress_sink(turn_reporter));
    }
    writer->release();
    lock->release();

    if (!outcome.error.empty()) {
        if (machine_reporter != nullptr) {
            machine_reporter->emit_error(outcome.error);
        }
        fail_user(outcome.error);
    }
    const tasks::Task& ended = outcome.task;
    // The outcome, for a person; in machine mode `task_finished` says it on
    // stdout, and this goes to stderr with the other diagnostics.
    std::ostream& told = machine_mode ? diag() : std::cout;
    told << "task " << ended.id << " " << ended.status << " -- " << ended.reason << "\n"
         << "  conversation: " << ended.session_id << "\n";
    if (ended.status != tasks::kDone) {
        told << "  '" << task_door("status", ended.id) << "' shows each round";
        if (tasks::resume_refusal(ended).empty()) {
            told << "; '" << task_door("resume", ended.id) << "' continues it";
        }
        told << "\n";
    }
    if (const int code = exit_code_for(ended, provider_failed); code != kSuccess) {
        throw CLI::RuntimeError(code);
    }
}

/// Why `task <verb>` refuses `task`, which `task_stoppable` turned down.
std::string stop_refusal(const tasks::Task& task, const std::string& verb) {
    if (tasks::finished(task)) {
        return "task " + task.id + " is " + task.status + " -- there is nothing to " + verb;
    }
    return "task " + task.id + " is " + task.status + " and not running -- there is nothing to " +
           verb;
}

/// `task recipes` (40c): every recipe, a row each -- or the book as one
/// JSON document.
void list_recipes(const TaskFlags& flags) {
    const tasks::RecipeBook book = tasks::recipe_book(harness::recipes_dir());
    if (flags.read_format == ReadFormat::Json) {
        write_document(std::cout, tasks::to_json(book));
        return;
    }
    for (const std::string& problem : book.problems) {
        std::cerr << "[recipe] skipped: " << problem << "\n";
    }
    if (book.recipes.empty()) {
        std::cout << "no recipes -- '" + harness::printed_program() +
                         " check --fix' seeds the shipped ones\n";
        return;
    }
    std::size_t width = 4;
    for (const tasks::RecipeEntry& entry : book.recipes) {
        width = std::max(width, entry.recipe.name.size());
    }
    const auto row = [&](std::string_view name, std::string_view source, std::string_view input,
                         std::string_view description) {
        std::cout << name << std::string(width + 2 - name.size(), ' ') << source
                  << std::string(9 - source.size(), ' ') << input
                  << std::string(7 - input.size(), ' ') << description << "\n";
    };
    row("NAME", "SOURCE", "INPUT", "DESCRIPTION");
    for (const tasks::RecipeEntry& entry : book.recipes) {
        row(entry.recipe.name, tasks::to_string(entry.source),
            entry.recipe.takes_input() ? "yes" : "no", entry.recipe.description);
    }
}

/// `task recipes show <name>` (40c): one recipe whole, or its JSON document.
void show_recipe(const TaskFlags& flags) {
    const tasks::RecipeBook book = tasks::recipe_book(harness::recipes_dir());
    const tasks::RecipeEntry* entry = book.find(flags.recipe);
    if (entry == nullptr) {
        fail_user("no recipe named '" + flags.recipe + "'" +
                  (book.recipes.empty() ? std::string{} : " (there are: " + book.names() + ")"));
    }
    if (flags.read_format == ReadFormat::Json) {
        write_document(std::cout, tasks::to_json(*entry));
        return;
    }
    const tasks::Recipe& recipe = entry->recipe;
    const auto join = [](const std::vector<std::string>& items, std::string_view prefix) {
        std::string out;
        for (const std::string& item : items) {
            out += (out.empty() ? "" : ", ") + std::string{prefix} + item;
        }
        return out.empty() ? std::string{"(none)"} : out;
    };
    std::cout << recipe.name << "  " << tasks::to_string(entry->source)
              << (entry->path.empty() ? std::string{} : "  " + entry->path.string()) << "\n";
    if (!recipe.description.empty()) {
        std::cout << recipe.description << "\n";
    }
    std::cout << "\ninput:     " << (recipe.input.empty() ? "(none)" : recipe.input) << "\n"
              << "tools:     " << (recipe.tools ? "yes" : "no") << "\n"
              << "rounds:    " << recipe.rounds.value_or(tasks::kDefaultRounds) << "\n"
              << "require:   " << join(recipe.require, "") << "\n"
              << "files:     " << join(recipe.require_files, "") << "\n"
              << "suggests:  " << join(recipe.allow, "--allow ")
              << (recipe.allow.empty() ? "" : " -- asked at launch, never assumed") << "\n"
              << "agent:     " << (recipe.agent.empty() ? "(none)" : recipe.agent) << "\n"
              << "\ngoal:\n";
    std::istringstream lines{recipe.goal};
    for (std::string line; std::getline(lines, line);) {
        std::cout << "  " << line << "\n";
    }
}

/// `task halt` and `task cancel`: asked of the running process, or -- for a
/// task no process runs -- written to its ledger under the lock.
void stop_task(const TaskFlags& flags, tasks::Request request) {
    try {
        std::cout << request_task_stop(flags.id, request) << "\n";
    } catch (const std::runtime_error& e) {
        fail_user(e.what());
    }
}

/// `--output-format` on `run` and `resume`: the terminal's rendering, or
/// machine mode's event stream (27j).
void add_run_format(CLI::App* command, const std::shared_ptr<TaskFlags>& flags) {
    command
        ->add_option_function<std::string>(
            "--output-format",
            [flags](const std::string& value) {
                const std::optional<OutputFormat> parsed = output_format_from_string(value);
                if (!parsed.has_value()) {
                    throw CLI::ValidationError("--output-format",
                                               "expected 'text' or 'stream-json'");
                }
                flags->output_format = *parsed;
            },
            "Output format: text (default) or stream-json -- the turns' events and the task's "
            "lifecycle, one JSON object per line, for a machine driver")
        ->type_name(words_value(format_names()));
}

/// `--output-format` on `status` and `list`: the human view, or one JSON
/// document of the same facts (27j, the read convention).
void add_read_format(CLI::App* command, const std::shared_ptr<TaskFlags>& flags) {
    command
        ->add_option_function<std::string>(
            "--output-format",
            [flags](const std::string& value) {
                const std::optional<ReadFormat> parsed = read_format_from_string(value);
                if (!parsed.has_value()) {
                    throw CLI::ValidationError("--output-format", "expected 'text' or 'json'");
                }
                flags->read_format = *parsed;
            },
            "Output format: text (default) or json -- one JSON document of the same facts")
        ->type_name(words_value(read_format_names()));
}

/// `task run`'s flags, bound to `flags`: the verb's table, which a served
/// task's words (59e) are read by too.
void add_run_options(CLI::App* command, const std::shared_ptr<TaskFlags>& flags) {
    command->add_option("goal", flags->goal, "What the task is to achieve (or --recipe)");
    command
        ->add_option("--recipe", flags->recipe,
                     "Run a recipe: its goal, checks and tools, and its suggested grants asked "
                     "for at the terminal, never assumed ('task recipes' lists them)")
        ->type_name(kRecipeValue);
    command
        ->add_option_function<std::string>(
            "--input", [flags](const std::string& value) { flags->input = value; },
            "The recipe's input, read into its goal where it says {{input}}")
        ->type_name("TEXT");
    command
        ->add_option("--require", flags->require,
                     "Text the answer must contain for the task to be done (repeatable)")
        ->expected(1)
        ->allow_extra_args(false)
        ->multi_option_policy(CLI::MultiOptionPolicy::TakeAll);
    command
        ->add_option("--require-file", flags->require_files,
                     "A file that must exist, not empty, for the task to be done (repeatable)")
        ->type_name(kPathValue)
        ->expected(1)
        ->allow_extra_args(false)
        ->multi_option_policy(CLI::MultiOptionPolicy::TakeAll);
    flags->rounds_option =
        command
            ->add_option("--rounds", flags->rounds,
                         "The round budget: at most this many rounds after the plan (default " +
                             std::to_string(tasks::kDefaultRounds) + ", at most " +
                             std::to_string(tasks::kMaxRounds) + ")")
            ->check(CLI::Range(1, tasks::kMaxRounds));
    command->add_option("-m,--model", flags->model, "Backend or model to use")
        ->type_name(kBackendValue);
    command
        ->add_option("--suite", flags->suite,
                     "Run under this suite -- its members answer for the roles it names -- or off "
                     "for none")
        ->type_name(kModelSuiteOrOffValue);
    command->add_flag("--tools", flags->tools, "Let the model call tools");
    command
        ->add_option("--allow", flags->allow,
                     "Grant a tool that writes for this task's life, so it runs without asking -- "
                     "each tool named, every use recorded, never wider than the config or the "
                     "agent allows (repeatable, with --tools)")
        ->type_name(kTaskGrantToolValue)
        ->expected(1)
        ->allow_extra_args(false)
        ->multi_option_policy(CLI::MultiOptionPolicy::TakeAll);
    command
        ->add_option("--on-question", flags->on_question,
                     "What a question gets with nobody at the terminal: fail (the default) ends "
                     "the task, answer:\"<text>\" gives every question that one answer -- "
                     "kept in the task's ledger and shown by 'task status', so never a "
                     "credential (with --tools)")
        ->type_name(words_value(tasks::on_question_forms()));
    command
        ->add_option("--agent", flags->agent,
                     "Run under this agent's policy: only the tools it allows, and its MCP "
                     "servers (with --tools)")
        ->type_name(kAgentValue);
    command->add_flag("--no-recall", flags->no_recall, "Recall no earlier chats in this task");
    command->add_flag("--force", flags->force,
                      "Run the suite even when what it takes is over this machine's memory");
    command->add_flag("-v,--verbose", flags->verbose, "Print progress notes");
    command->add_flag("--no-color", flags->no_color, "Disable ANSI colour output");
    command->add_flag("--raw", flags->raw,
                      "Show answers' Markdown as written instead of rendering it on the terminal");
    add_run_format(command, flags);
}

/// `task resume`'s flags, bound to `flags`.
void add_resume_options(CLI::App* command, const std::shared_ptr<TaskFlags>& flags) {
    command->add_option("task", flags->id, "The task (default: the newest)")
        ->type_name(kResumableTaskValue);
    command->add_flag("--no-recall", flags->no_recall, "Recall no earlier chats in this task");
    command->add_flag("--force", flags->force,
                      "Run the suite even when what it takes is over this machine's memory");
    command->add_flag("-v,--verbose", flags->verbose, "Print progress notes");
    command->add_flag("--no-color", flags->no_color, "Disable ANSI colour output");
    command->add_flag("--raw", flags->raw,
                      "Show answers' Markdown as written instead of rendering it on the terminal");
    add_run_format(command, flags);
}

}  // namespace

std::vector<std::string> consent_to_recipe_grants(const tasks::Recipe& recipe,
                                                  const std::vector<std::string>& typed,
                                                  const RecipeConsent& consent) {
    std::vector<std::string> granted;
    const std::vector<std::string> given = tasks::normalized_grants(typed);
    for (const std::string& tool : recipe.allow) {
        if (std::ranges::find(given, tool) != given.end()) {
            continue;  // the line gave it already
        }
        std::ostream& out = consent.out != nullptr ? *consent.out : std::cerr;
        if (!consent.can_ask || consent.in == nullptr) {
            out << "[recipe] " << recipe.name << " suggests --allow " << tool
                << " -- not granted: nobody is at the terminal to say yes, so only a grant "
                   "typed on the line is given (add --allow "
                << tool << " to grant it)\n";
            continue;
        }
        out << "[recipe] " << recipe.name << " suggests granting " << tool
            << " for this task's life, as --allow " << tool
            << " would: it runs without asking, every use recorded. Grant it? [y/N] " << std::flush;
        std::string answer;
        std::getline(*consent.in, answer);
        if (answer == "y" || answer == "Y" || answer == "yes") {
            granted.push_back(tool);
        } else {
            out << "[recipe] " << tool << " not granted -- a call to it asks, as without a grant\n";
        }
    }
    return granted;
}

TaskCommand::TaskCommand(MachineBudgetSource machine) : machine_{std::move(machine)} {}

std::string_view TaskCommand::name() const noexcept {
    return "task";
}

std::string_view TaskCommand::summary() const noexcept {
    return "Hand the application a goal: it plans, drives turns, checks and corrects";
}

void TaskCommand::bind(CLI::App& root, const RootContext& context) {
    CLI::App* cmd = root.add_subcommand(std::string{name()}, std::string{summary()});
    cmd->require_subcommand(1);

    // ---- run -------------------------------------------------------------------
    auto run_flags = std::make_shared<TaskFlags>();
    CLI::App* run = cmd->add_subcommand(
        "run",
        "Start a task: the application plans, then drives rounds -- each checked against the "
        "acceptance you state, each after the first correcting what failed -- until done or "
        "the budget is spent. With nobody at the terminal a tool that would ask is denied "
        "unless granted (--allow), and a question ends the task unless an answer is declared "
        "(--on-question); at a terminal, the person there is asked");
    add_run_options(run, run_flags);
    run->callback([&context, run_flags, machine = machine_]() {
        if (run_flags->recipe.empty()) {
            if (run_flags->input.has_value()) {
                fail_user("--input is a recipe's input -- give --recipe <name> with it");
            }
            drive(context, machine, *run_flags, Drive{});
            return;
        }
        // Someone can say yes only at a terminal, and never in machine mode,
        // whose run reads no input.
        const RecipeConsent consent{
            .can_ask = run_flags->output_format != OutputFormat::StreamJson &&
                       platform::is_terminal(platform::StandardStream::In) && !stdin_is_piped(),
            .in = &std::cin,
            .out = &std::cerr};
        drive(context, machine, expand_recipe(*run_flags, consent), Drive{});
    });

    // ---- resume ------------------------------------------------------------------
    auto resume_flags = std::make_shared<TaskFlags>();
    CLI::App* resume = cmd->add_subcommand(
        "resume",
        "Continue a stopped task from its ledger -- halted, cancelled, stalled, failed, or "
        "killed mid-round -- in the folder it was started in");
    add_resume_options(resume, resume_flags);
    resume->callback([&context, resume_flags, machine = machine_]() {
        const fs::path tasks_root = harness::tasks_dir();
        const tasks::Task task =
            resolve_task(tasks_root, resume_flags->id, /*prefer_running=*/false);
        drive(context, machine, *resume_flags, Drive{.existing = task});
    });

    // ---- status ------------------------------------------------------------------
    auto status_flags = std::make_shared<TaskFlags>();
    CLI::App* status = cmd->add_subcommand(
        "status",
        "A task's plan, rounds, checks and conversation (default: the running one, "
        "else the newest)");
    status->add_option("task", status_flags->id, "The task")->type_name(kTaskValue);
    add_read_format(status, status_flags);
    status->callback([&context, status_flags]() {
        const fs::path tasks_root = harness::tasks_dir();
        const tasks::Task task =
            resolve_task(tasks_root, status_flags->id, /*prefer_running=*/true);
        // One view, rendered for a person or as the document a host reads --
        // the body `GET /v1/admin/tasks/{id}` serves.
        const tasks::TaskView view = task_view_now(tasks_root, task);
        if (status_flags->read_format == ReadFormat::Json) {
            write_document(std::cout, tasks::to_json(view));
            return;
        }
        print_status(std::cout, task, view, person_name_of(context, view.person));
    });

    // ---- list --------------------------------------------------------------------
    auto list_flags = std::make_shared<TaskFlags>();
    CLI::App* list = cmd->add_subcommand("list", "Tasks and their outcomes, newest first");
    list->add_flag("--all", list_flags->all,
                   "Every task, not only the newest " + std::to_string(tasks::kListLimit));
    add_read_format(list, list_flags);
    auto person = std::make_shared<std::string>();
    list->add_option("--person", *person,
                     "The owner's view of a person's tasks, or all: metadata alone -- id, "
                     "status, rounds, backend and times, never a goal or a plan")
        ->type_name(kPersonOrAllValue);
    list->callback([&context, list_flags, person]() {
        if (!person->empty()) {
            // The owner's metadata read (63b): never contents.
            const nlohmann::json document =
                operations::tasks_person_list(people_for_metadata(context, *person));
            if (list_flags->read_format == ReadFormat::Json) {
                write_document(std::cout, document);
                return;
            }
            if (document["data"].empty()) {
                std::cout << "no tasks\n";
                return;
            }
            for (const nlohmann::json& row : document["data"]) {
                std::cout << row["id"].get<std::string>() << "  "
                          << row["person_name"].get<std::string>() << "  "
                          << row["status"].get<std::string>() << "  "
                          << row["rounds_used"].get<int>() << "/" << row["rounds_budget"].get<int>()
                          << " rounds  updated " << row["updated_at"].get<std::string>() << "\n";
            }
            return;
        }
        const fs::path tasks_root = harness::tasks_dir();
        std::vector<std::string> problems;
        std::vector<tasks::Task> all = tasks::list_tasks(tasks_root, &problems);
        for (const std::string& problem : problems) {
            std::cerr << "[task] skipped: " << problem << "\n";
        }
        // Under an app's grant (59f), the tasks it started alone.
        std::erase_if(all, [](const tasks::Task& task) { return !reachable(task, app_grant()); });
        // One listing, for a person or as the document a host reads -- the
        // body `GET /v1/admin/tasks` serves.
        const tasks::TaskListView listed = task_list_now(tasks_root, all, list_flags->all);
        if (list_flags->read_format == ReadFormat::Json) {
            write_document(std::cout, tasks::to_json(listed));
            return;
        }
        if (listed.total == 0) {
            std::cout << "no tasks yet -- '" + harness::printed_program() +
                             " task run \"<goal>\"' starts one\n";
            return;
        }
        for (const tasks::TaskSummary& row : listed.shown) {
            std::cout << row.id << "  " << row.status << "  " << row.rounds_used << "/"
                      << row.rounds_budget << " rounds  " << one_line(row.goal, 60);
            if (row.queued) {
                // Its place (63e), and that only a server starts it.
                std::cout << "  ("
                          << (row.ahead.has_value()
                                  ? (*row.ahead == 0 ? std::string{"next"}
                                                     : std::to_string(*row.ahead) + " ahead")
                                  : std::string{"no member slot"})
                          << "; waits for the server)";
            }
            std::cout << "\n";
        }
        if (listed.shown.size() < listed.total) {
            std::cout << "... " << listed.total - listed.shown.size()
                      << " more -- --all lists them\n";
        }
    });

    // ---- recipes (40c) -------------------------------------------------------------
    auto recipes_flags = std::make_shared<TaskFlags>();
    CLI::App* recipes = cmd->add_subcommand(
        "recipes",
        "The task recipes -- named goals with their checks baked in, shipped and your own; "
        "'task run --recipe <name>' runs one");
    add_read_format(recipes, recipes_flags);
    auto show_flags = std::make_shared<TaskFlags>();
    CLI::App* show = recipes->add_subcommand(
        "show", "One recipe whole: its goal, its input, its checks and the grants it suggests");
    show->add_option("name", show_flags->recipe, "The recipe")->type_name(kRecipeValue)->required();
    add_read_format(show, show_flags);
    show->callback([show_flags]() { show_recipe(*show_flags); });
    recipes->callback([recipes_flags, show]() {
        if (show->parsed()) {
            return;  // `recipes show` answered
        }
        list_recipes(*recipes_flags);
    });

    // ---- halt / cancel -------------------------------------------------------------
    auto halt_flags = std::make_shared<TaskFlags>();
    CLI::App* halt = cmd->add_subcommand(
        "halt",
        "Stop a task when its round ends; 'task resume' continues it (default: the "
        "running one)");
    halt->add_option("task", halt_flags->id, "The task")->type_name(kHaltableTaskValue);
    halt->callback([halt_flags]() { stop_task(*halt_flags, tasks::Request::Halt); });

    auto cancel_flags = std::make_shared<TaskFlags>();
    CLI::App* cancel = cmd->add_subcommand(
        "cancel",
        "Stop a task now, ending its turn through the loop's cancellation; 'task "
        "resume' may still continue it (default: the running one)");
    cancel->add_option("task", cancel_flags->id, "The task")->type_name(kCancellableTaskValue);
    cancel->callback([cancel_flags]() { stop_task(*cancel_flags, tasks::Request::Cancel); });

    // ---- attach (59e) -----------------------------------------------------------------
    auto attach_flags = std::make_shared<TaskFlags>();
    CLI::App* attach = cmd->add_subcommand(
        "attach",
        "Follow a task's events from its log: what came after --after, then the live ones "
        "while it runs, ending when it finishes (default: the running one, else the newest)");
    attach->add_option("task", attach_flags->id, "The task")->type_name(kTaskValue);
    attach
        ->add_option("--after", attach_flags->after,
                     "The last seq you hold: the lines after it are sent (default 0, all)")
        ->type_name("UINT")
        ->check(CLI::NonNegativeNumber);
    attach
        ->add_option_function<std::string>(
            "--output-format",
            [](const std::string& value) {
                if (value != "stream-json") {
                    throw CLI::ValidationError(
                        "--output-format",
                        "expected 'stream-json' -- attach prints the task's event stream");
                }
            },
            "Output format: stream-json (the default and the only one) -- task_attached, then "
            "the task's events, each with its seq")
        ->type_name(words_value(std::vector<std::string>{"stream-json"}));
    attach->callback([attach_flags]() {
        const InterruptScope interrupt;
        const std::string refused = attach_task_stream(
            attach_flags->id, attach_flags->after,
            [](std::string_view line) {
                std::cout << line << "\n";
                std::cout.flush();
                return static_cast<bool>(std::cout);
            },
            []() { return InterruptScope::token().stop_requested(); });
        if (!refused.empty()) {
            fail_user(refused);
        }
        if (InterruptScope::token().stop_requested()) {
            throw CLI::RuntimeError(InterruptScope::exit_code(kCancelled));
        }
    });
}

namespace {

/// A request's flags, as `task run` or `task resume` would have parsed them.
[[nodiscard]] TaskFlags flags_of(const TaskRunRequest& request) {
    TaskFlags flags;
    flags.output_format = OutputFormat::StreamJson;
    flags.goal = request.goal;
    flags.require = request.require;
    flags.require_files = request.require_files;
    flags.rounds = request.rounds;
    flags.model = request.model;
    flags.suite = request.suite;
    flags.tools = request.tools;
    flags.allow = request.allow;
    flags.on_question = request.on_question;
    flags.agent = request.agent;
    flags.recipe = request.recipe;
    flags.input = request.input;
    flags.no_recall = request.no_recall;
    flags.force = request.force;
    return flags;
}

}  // namespace

int run_task_events(const RootContext& context, const MachineBudgetSource& machine,
                    const TaskRunRequest& request, std::ostream& events) {
    // `task run "<goal>" --tools --output-format stream-json`, or `task resume
    // <id> --output-format stream-json`: machine mode's run, nobody asked.
    const DiagnosticsScope said{request.diagnostics};
    TaskFlags flags = flags_of(request);
    Drive what;
    what.folder = request.folder;
    what.server = request.server;
    what.stop = request.stop;
    what.on_started = request.on_started;
    what.grant = request.grant;
    what.from_queue = request.from_queue;
    try {
        if (request.resuming || !request.resume.empty()) {
            // An app resumes the tasks it started alone (59f).
            try {
                what.existing = find_task(
                    request.grant.has_value() ? harness::tasks_dir_of(request.grant->person)
                                              : harness::tasks_dir(),
                    request.resume, false,
                    request.grant.has_value() ? &*request.grant : app_grant());
            } catch (const std::runtime_error& e) {
                // A member's served resume (63d): one form for another's
                // task and for none.
                const std::string error = e.what();
                if (request.grant.has_value() && !request.grant->person.empty() &&
                    !request.resume.empty() &&
                    (error.starts_with("no task '") || error.starts_with("not a task id"))) {
                    throw std::runtime_error("no task '" + request.resume + "' of yours");
                }
                throw;
            }
            if (what.folder.empty() && request.server != nullptr) {
                // A served resume works where the task was started.
                what.folder = what.existing->working_directory;
            }
        } else if (!flags.recipe.empty()) {
            // Nobody is there to say yes to a suggested grant (40c).
            flags = expand_recipe(flags,
                                  RecipeConsent{.can_ask = false, .in = nullptr, .out = &diag()});
            if (request.rounds_given) {
                flags.rounds = request.rounds;  // a typed budget wins, as at the terminal
            }
        } else if (flags.input.has_value()) {
            fail_user("--input is a recipe's input -- give --recipe <name> with it");
        }
        drive(context, machine, flags, what, events);
    } catch (const CLI::RuntimeError& e) {
        // Said on stderr already, as the command says it.
        return e.get_exit_code();
    } catch (const std::exception& e) {
        diag() << "apogee task: " << e.what() << "\n";
        return kUserError;
    }
    return kSuccess;
}

int run_served_task(const RootContext& context, const MachineBudgetSource& machine,
                    const ServedTaskServer& server, const httpserver::ServedTaskRequest& asked,
                    const httpserver::ServedTaskHooks& hooks) {
    TaskRunRequest request;
    if (const std::string refused = parse_task_request(asked.argv, request); !refused.empty()) {
        if (hooks.diagnostics != nullptr) {
            *hooks.diagnostics << "apogee task: " << refused << "\n";
        }
        return kUserError;
    }
    // A paired app's task (59f): held to its kinds, its agent, its recipe
    // and its backend before anything runs; its grants then by the narrowed
    // registry's own ceiling.
    if (asked.grant.has_value() && !request.resuming && request.resume.empty()) {
        if (const std::string refused =
                scope::task_refusal(scope::TaskAsk{.model = request.model,
                                                   .agent = request.agent,
                                                   .recipe = request.recipe,
                                                   .grants = request.allow},
                                    asked.grant->scope, nullptr, asked.grant->app);
            !refused.empty()) {
            if (hooks.diagnostics != nullptr) {
                *hooks.diagnostics << "apogee task: " << refused << "\n";
            }
            return kUserError;
        }
    }
    request.grant = asked.grant;
    request.from_queue = asked.from_queue;
    request.folder = asked.cwd;
    request.server = &server;
    request.stop = hooks.stop;
    request.on_started = hooks.started;
    request.diagnostics = hooks.diagnostics;
    const harness::CallerScope caller{"task"};
    std::ostream none{nullptr};  // the stream is the task's log alone
    return run_task_events(context, machine, request, none);
}

std::string parse_task_request(const std::vector<std::string>& argv, TaskRunRequest& request) {
    if (argv.size() < 2 || argv.front() != "task" || (argv[1] != "run" && argv[1] != "resume")) {
        return "a served task is 'task run' or 'task resume'";
    }
    CLI::App app{"task"};
    auto flags = std::make_shared<TaskFlags>();
    CLI::App* command = app.add_subcommand(argv[1]);
    if (argv[1] == "run") {
        add_run_options(command, flags);
    } else {
        add_resume_options(command, flags);
    }
    std::vector<std::string> words(argv.begin() + 1, argv.end());
    std::ranges::reverse(words);
    try {
        app.parse(words);
    } catch (const CLI::ParseError& e) {
        return e.what();
    }
    request = TaskRunRequest{};
    request.resuming = argv[1] == "resume";
    request.resume = flags->id;
    request.goal = flags->goal;
    request.require = flags->require;
    request.require_files = flags->require_files;
    request.rounds = flags->rounds;
    request.rounds_given = flags->rounds_option != nullptr && flags->rounds_option->count() > 0;
    request.model = flags->model;
    request.suite = flags->suite;
    request.tools = flags->tools;
    request.allow = flags->allow;
    request.on_question = flags->on_question;
    request.agent = flags->agent;
    request.recipe = flags->recipe;
    request.input = flags->input;
    request.no_recall = flags->no_recall;
    request.force = flags->force;
    return {};
}

std::string attach_task_stream(const std::string& id, std::int64_t after,
                               const std::function<bool(std::string_view)>& emit,
                               const std::function<bool()>& stop, const fs::path& ledgers) {
    const fs::path root = ledgers.empty() ? harness::tasks_dir() : ledgers;
    tasks::Task task;
    try {
        task = find_task(root, id, /*prefer_running=*/true);
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    if (after < 0) {
        return "--after is a seq, 0 or more";
    }
    // Asked before the log is read: a run that ends after this answer left
    // its lines for the follow below.
    // A waiting task is followed too (63e): its place is re-told in its log,
    // and its run's lines follow there once a slot frees.
    const std::vector<tasks::LockHolder> holder = tasks::running_tasks(root);
    const bool live = tasks::task_running(root, task.id) || task.status == tasks::kQueued;
    const tasks::LogRead log = tasks::read_after(root, task.id, after);
    if (after > log.last_seq) {
        return "--after " + std::to_string(after) + " is past the end of task " + task.id +
               "'s event log: its last seq is " + std::to_string(log.last_seq);
    }
    std::ostringstream first;
    {
        JsonReporter writer{first};
        writer.emit_task_attached(task, after, log.exists, log.last_seq, holder);
    }
    std::string opening = first.str();
    if (!opening.empty() && opening.back() == '\n') {
        opening.pop_back();
    }
    if (!emit(opening) || !log.exists) {
        return {};
    }
    // The lines after the cursor, each with its seq, then the live ones.
    (void)tasks::follow_log(tasks::FollowRequest{
        .root = root,
        .id = task.id,
        .after = after,
        .emit =
            [&emit](const tasks::LoggedLine& line) {
                return emit(httpserver::with_seq(line.line, line.seq));
            },
        .running = live ? std::function<bool()>{} : std::function<bool()>{[] { return false; }},
        .stop = stop,
        .poll = std::chrono::milliseconds{100}});
    return {};
}

std::string task_status_text(const std::string& id) {
    const fs::path root = harness::tasks_dir();
    const tasks::Task task = find_task(root, id, /*prefer_running=*/true);
    std::ostringstream out;
    print_status(out, task, task_view_now(root, task));
    return out.str();
}

TaskController process_task_controller() {
    const httpserver::ScopeGrant* caller = scope_caller();
    if (caller == nullptr) {
        return TaskController{.person = {}, .name = {}, .device = std::string{tasks::kThisMac}};
    }
    return TaskController{
        .person = caller->person,
        .name = !caller->person_name.empty()
                    ? caller->person_name
                    : (caller->person.empty() ? std::string{secrets::kOwnerShown} : std::string{}),
        .device = caller->device};
}

std::string request_task_stop(const std::string& id, tasks::Request request) {
    return request_task_stop(id, request, process_task_controller());
}

namespace {

/// Where the task `id` that `by` may stop lives (63d): a member's own
/// folder alone; the owner's own, then -- for a named id it does not hold --
/// each member's, so the owner may halt or cancel a member's task. Throws
/// in the command's words when there is nowhere it could be.
[[nodiscard]] fs::path stop_root(const std::string& id, const tasks::Actor& by) {
    if (!by.person.empty()) {
        try {
            return harness::tasks_dir_of(by.person);
        } catch (const std::invalid_argument&) {
            throw std::runtime_error("no task '" + id + "' of yours");
        }
    }
    const fs::path own = harness::tasks_dir();
    if (id.empty() || tasks::ledger_written(own, id)) {
        return own;
    }
    std::error_code code;
    const fs::path people = harness::apogee_home() / harness::kPeopleDir;
    for (fs::directory_iterator it{people, code}, end; !code && it != end; it.increment(code)) {
        try {
            const fs::path theirs = harness::tasks_dir_of(it->path().filename().string());
            if (tasks::ledger_written(theirs, id)) {
                return theirs;
            }
        } catch (const std::invalid_argument&) {  // NOLINT(bugprone-empty-catch): not a person
        }
    }
    return own;
}

}  // namespace

std::string request_task_stop(const std::string& id, tasks::Request request,
                              const tasks::Actor& by) {
    const fs::path root = stop_root(id, by);
    const std::string verb{tasks::to_string(request)};
    // A member is refused in one form, whether the id is another's or
    // nobody's (63d).
    const auto refuse_absent = [&id, &by](const std::string& error) {
        const bool absent = error.starts_with("no task '") || error.starts_with("not a task id");
        return !by.person.empty() && absent && !id.empty() ? "no task '" + id + "' of yours"
                                                           : error;
    };
    // A new run still starting (57u): the lock names its task before its
    // ledger is written. The request is left for it, and the run reads it
    // before any model call.
    // Only where the lock is this folder's own (63b): a member's folder
    // shares the install's lock, which may name another person's run.
    // Since 63e any slot may hold it: a run of this folder's person, named by
    // a live slot, whose ledger is not written yet.
    std::optional<std::string> running;
    for (const tasks::LockHolder& holder : tasks::running_tasks(root)) {
        if (holder.person == tasks::person_of_root(root) && (id.empty() || id == holder.task_id) &&
            !tasks::ledger_written(root, holder.task_id)) {
            running = holder.task_id;
            break;
        }
    }
    if (running.has_value()) {
        if (const std::string failure = tasks::write_request(root, *running, request, by);
            !failure.empty()) {
            throw std::runtime_error("could not ask task " + *running + " to " + verb + ": " +
                                     failure);
        }
        // The run let the lock go without a ledger: it was refused before it
        // started, so the request is for no one and goes with its directory.
        if (!tasks::task_running(root, *running) && !tasks::ledger_written(root, *running)) {
            tasks::discard_unread_request(root, *running);
            throw std::runtime_error("task " + *running +
                                     " ended before it started -- there is nothing to " + verb);
        }
        return "asked task " + *running + " to " + verb + ": it stops before it starts";
    }
    tasks::Task task = [&] {
        try {
            // Several running and none named (63e): listed, never guessed.
            return find_task(root, id, /*prefer_running=*/true, app_grant(),
                             /*refuse_several=*/true);
        } catch (const std::runtime_error& e) {
            throw std::runtime_error(refuse_absent(e.what()));
        }
    }();
    // A resume still starting runs the task, though its ledger still says
    // how it last stopped -- failed, cancelled -- until the run begins.
    const bool runs = tasks::task_running(root, task.id);
    if (!task_stoppable(task, request, runs)) {
        throw std::runtime_error(stop_refusal(task, verb));
    }
    if (runs) {
        if (const std::string failure = tasks::write_request(root, task.id, request, by);
            !failure.empty()) {
            throw std::runtime_error("could not ask task " + task.id + " to " + verb + ": " +
                                     failure);
        }
        return request == tasks::Request::Halt
                   ? "asked task " + task.id + " to halt: it stops when its round ends"
                   : "asked task " + task.id +
                         " to cancel: its turn ends now, through the loop's own cancellation";
    }
    // Nothing runs it. Under its writer lock (63e), so a resume -- or the
    // server starting it from the line -- cannot begin between the read and
    // the write. Held already, a run is starting: the request is left for it.
    std::string lock_error;
    const std::optional<tasks::WriterLock> lock =
        tasks::WriterLock::acquire(root, task.id, lock_error);
    if (!lock.has_value()) {
        if (const std::string failure = tasks::write_request(root, task.id, request, by);
            !failure.empty()) {
            throw std::runtime_error("could not ask task " + task.id + " to " + verb + ": " +
                                     failure);
        }
        return "asked task " + task.id + " to " + verb + ": it stops before it starts";
    }
    {
        std::string error;
        std::optional<tasks::Task> fresh = tasks::load_task(root, task.id, error);
        if (!fresh.has_value()) {
            throw std::runtime_error(error);
        }
        task = std::move(*fresh);
    }
    const bool was_queued = task.status == tasks::kQueued;
    // Read again under the lock: what it holds now is what is stopped.
    if (!task_stoppable(task, request, /*running=*/false)) {
        throw std::runtime_error(stop_refusal(task, verb));
    }
    if (request == tasks::Request::Halt) {
        if (task.status == tasks::kHalted) {
            return "task " + task.id + " is already halted";
        }
        task.status = std::string{tasks::kHalted};
        task.reason = (tasks::at_the_server(by) ? std::string{"halted by 'apogee task halt'"}
                                                : "halted by " + tasks::said(by)) +
                      (was_queued ? " while it waited for a slot" : " while no process ran it");
    } else {
        if (task.status == tasks::kCancelled) {
            return "task " + task.id + " is already cancelled";
        }
        task.status = std::string{tasks::kCancelled};
        task.reason = (tasks::at_the_server(by) ? std::string{"cancelled by 'apogee task cancel'"}
                                                : "cancelled by " + tasks::said(by)) +
                      (was_queued ? " while it waited for a slot" : " while no process ran it");
    }
    task.stopped_by = by;
    tasks::record_transition(task, was_queued ? tasks::kDequeuedEvent : tasks::kFinishedEvent,
                             tasks::now_timestamp(), 0, task.reason);
    if (const std::string failure = tasks::save_task(root, task); !failure.empty()) {
        throw std::runtime_error("the task's ledger could not be written: " + failure);
    }
    return "task " + task.id + " " + task.status;
}

std::vector<QueuedStart> queue_pass(const tasks::SlotLimits& limits,
                                    std::map<std::string, std::optional<int>>& told) {
    const fs::path owner_root = harness::tasks_dir_of("");
    const tasks::QueueState state = tasks::gather_queue(owner_root);
    std::map<std::string, std::optional<int>> places;
    for (const tasks::Waiting& one : state.waiting) {
        const std::string key = one.person + "/" + one.id;
        const std::optional<int> ahead = tasks::place_in_line(one.person, one.id, state, limits);
        places[key] = ahead;
        const auto before = told.find(key);
        if (before == told.end() || before->second == ahead) {
            continue;  // told when it joined, or unchanged
        }
        const fs::path root = tasks::ledgers_of(owner_root, one.person);
        std::string error;
        const std::optional<tasks::WriterLock> writer =
            tasks::WriterLock::acquire(root, one.id, error);
        if (!writer.has_value()) {
            places.erase(key);  // being started or stopped: looked at again next time
            continue;
        }
        const std::optional<tasks::Task> task = tasks::load_task(root, one.id, error);
        if (task.has_value() && task->status == tasks::kQueued) {
            (void)log_task_queued(root, *task, ahead);
        }
    }
    told = std::move(places);
    std::vector<QueuedStart> out;
    for (const tasks::Waiting& one : tasks::startable_now(state, limits)) {
        std::string error;
        const std::optional<tasks::Task> task =
            tasks::load_task(tasks::ledgers_of(owner_root, one.person), one.id, error);
        if (!task.has_value() || task->status != tasks::kQueued) {
            continue;
        }
        out.push_back(QueuedStart{
            .person = one.person, .id = one.id, .started_via = task->policy.started_via});
    }
    return out;
}

bool fail_queued_task(const std::string& person, const std::string& id, const std::string& why) {
    const fs::path root = tasks::ledgers_of(harness::tasks_dir_of(""), person);
    std::string error;
    const std::optional<tasks::WriterLock> writer = tasks::WriterLock::acquire(root, id, error);
    if (!writer.has_value()) {
        return false;
    }
    std::optional<tasks::Task> task = tasks::load_task(root, id, error);
    if (!task.has_value() || task->status != tasks::kQueued) {
        return false;
    }
    task->status = std::string{tasks::kFailed};
    task->reason = why;
    tasks::record_transition(*task, tasks::kDequeuedEvent, tasks::now_timestamp(), 0, why);
    return tasks::save_task(root, *task).empty();
}

TaskGate compose_task_gate(const harness::Config& config, const agent::ToolRegistry& available,
                           const tasks::AutonomyPolicy& policy, const harness::AgentConfig* agent,
                           const PersonPrompt& person) {
    TaskGate out;
    // The agent's policy is the one filter over the registry (Milestone X):
    // what it leaves out is not offered, so it cannot be granted either.
    out.tools = agent != nullptr ? apply_tool_policy(available, agent->tools) : available;
    out.refusal =
        task_grant_refusal(config, policy.grants, available, out.tools, policy.agent, agent);
    if (!out.refusal.empty()) {
        return out;
    }
    // The grants are the `session` answer, given at launch: chat's `--allow`
    // through chat's own seeding and chat's own checker (26o), so the order
    // stays the gate's -- the config's no, then its yes, then the grant.
    const auto approvals = std::make_shared<SessionApprovals>();
    if (SeededPresets seeded = seed_approvals(*approvals, PermissionPresets{.allow = policy.grants},
                                              gated_tools(out.tools), listed_hosts(config));
        !seeded.refused.empty()) {
        out.refusal = std::move(seeded.refused);
        return out;
    }
    out.gate.permission = make_permission_checker(config, approvals);
    out.standing = make_permission_checker(config, nullptr);
    out.gate.confirm = person ? person(approvals) : agent::ConfirmFn{};
    return out;
}

std::string task_grant_refusal(const harness::Config& config,
                               const std::vector<std::string>& grants,
                               const agent::ToolRegistry& available,
                               const agent::ToolRegistry& offered, std::string_view agent_name,
                               const harness::AgentConfig* agent, bool child_processes,
                               const std::vector<std::string>& unstarted) {
    // A grant of a native tool this build never offers is refused saying why
    // (57k: a shell or git tool where no program can be started), before the
    // ceiling would call it no tool of the task's.
    for (const std::string& grant : grants) {
        if (const std::string why = tools::why_not_offered(grant, child_processes); !why.empty()) {
            return "--allow " + grant + ": " + why;
        }
    }
    return tasks::grant_refusal(
        grants, tasks::GrantScope{.available = &available,
                                  .offered = &offered,
                                  .permissions = &config.permissions,
                                  .agent = std::string{agent_name},
                                  .agent_tools = agent != nullptr
                                                     ? std::string{harness::to_string(agent->tools)}
                                                     : std::string{},
                                  .unstarted = unstarted_servers_clause(unstarted)});
}

std::string task_chat_backend(const harness::Config& config, std::string_view model,
                              std::string_view suite) {
    harness::Config probe = config;
    if (!suite.empty()) {
        (void)select_suite(probe, suite);  // one it does not name leaves the config's own
    }
    return harness::resolve_backend_key(
        probe, harness::RoleRequest{.role = harness::ModelRole::Chat, .override = model});
}

bool task_stoppable(const tasks::Task& task, tasks::Request request, bool running) noexcept {
    if (running) {
        return !tasks::finished(task);
    }
    return request == tasks::Request::Halt ? tasks::live(task) : !tasks::finished(task);
}

std::string task_resume_refusal(const tasks::Task& task, const fs::path& here) {
    if (std::string refused = tasks::resume_refusal(task); !refused.empty()) {
        return refused;
    }
    // A task's tools work where it was started; resumed anywhere else, its
    // files would be written in one place and checked in another.
    if (real_folder(task.working_directory) != real_folder(here)) {
        return "task " + task.id + " was started in " + task.working_directory +
               " and resumes only there -- cd there first";
    }
    return {};
}

std::string task_holds_chat(const logger::Session& session) {
    if (session.task.empty()) {
        return {};
    }
    std::string error;
    const std::optional<tasks::Task> task =
        tasks::load_task(harness::tasks_dir(), session.task, error);
    if (!task.has_value() || !tasks::live(*task)) {
        return {};
    }
    return "chat " + session.chat_id + " is the conversation of task " + task->id + ", which is " +
           task->status + " -- '" + task_door("cancel", task->id) + "' stops it first";
}

}  // namespace apogee::commands
