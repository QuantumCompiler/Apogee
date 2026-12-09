#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "backends/factory.h"
#include "cli/command.h"
#include "cli/permissions.h"
#include "cli/suite_residency.h"
#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "httpserver/scope_file.h"
#include "httpserver/served_tasks.h"
#include "logger/session.h"
#include "platform/child_process.h"
#include "tasks/ledger.h"
#include "tasks/policy.h"
#include "tasks/recipe.h"
#include "tasks/task.h"

namespace apogee::devicetools {
class AppToolHub;
}  // namespace apogee::devicetools

/// `apogee task` -- a goal in, the application drives it (27h).
///
/// `task run "<goal>" --require …` creates a task, and with it an ordinary
/// chat session; the runner (`tasks/runner`) plans, drives rounds, checks the
/// stated acceptance after each and composes the next from what failed,
/// until the task is done, its budget spent, the breaker trips, a turn fails
/// or someone halts or cancels it -- and the process exits. Each turn is the
/// chat's own (`cli/chat_turn.h`), so everything a chat gets a task's turns
/// get. With nobody at the terminal there is no confirm function, so an
/// `ask`-level tool denies as on any pipe, and a question fails the task --
/// unless the task was handed the authority beforehand (27i): `--allow
/// <tool>` grants, `--on-question answer:` one declared answer, `--agent`
/// an agent's policy to run under, all held no wider than the config and
/// that agent allow, and every use recorded. At a terminal the person there
/// is still asked about anything not granted: policy adds to the human path,
/// never replaces it. `status`, `list`, `resume`, `halt` and `cancel` read
/// and steer the ledger under `tasks/`; one task runs at a time, under its
/// lock.
namespace apogee::commands {

class TaskCommand final : public Command {
public:
    /// `machine` is where a suite's admission reads the machine's budget
    /// (27e), as `chat`'s.
    explicit TaskCommand(MachineBudgetSource machine = machine_budget);

    [[nodiscard]] std::string_view name() const noexcept override;
    [[nodiscard]] std::string_view summary() const noexcept override;
    void bind(CLI::App& root, const RootContext& context) override;

private:
    MachineBudgetSource machine_;
};

/// Who consents to a recipe's suggested grants (40c), and where.
struct RecipeConsent {
    /// Someone is there to answer: a terminal on stdin, outside machine mode.
    bool can_ask = false;
    /// Where an answer is read, and where each suggestion is said.
    std::istream* in = nullptr;
    std::ostream* out = nullptr;
};

/// The grants `recipe` suggests that `typed` (the line's `--allow`) does not
/// already give, each said on `consent.out` -- asked `[y/N]` of the person
/// when `consent.can_ask`, no the default, and with nobody there left
/// ungranted with the `--allow` that would give it. Returns those consented:
/// a recipe's grant is never assumed (40c), and one given is the line's own,
/// held to the same ceiling as one typed.
[[nodiscard]] std::vector<std::string> consent_to_recipe_grants(
    const tasks::Recipe& recipe, const std::vector<std::string>& typed,
    const RecipeConsent& consent);

/// What `serve` lends a task it runs (59e): its config, its Harness -- so
/// the task's model calls are one more caller on the server's lanes, and a
/// large local model is loaded once -- and the providers it built.
struct ServedTaskServer {
    const harness::Config* config = nullptr;
    std::filesystem::path config_path{};
    harness::Harness* harness = nullptr;
    const backends::BuildResult* built = nullptr;
    /// An app's own tools for the tasks it started (60c): a task of an app
    /// whose scope grants `tools:client` offers them while the app's
    /// connection lives. Null, none.
    devicetools::AppToolHub* app_tools = nullptr;
};

/// What a run asks for: a new task -- its goal and its whole policy, as
/// `task run`'s flags give them -- or the task to resume (37e, widened by
/// 59e so a served door opens exactly what `task run` would).
struct TaskRunRequest {
    std::string goal{};
    std::string resume{};
    /// Set when the request named `resume` (an empty id is the newest).
    bool resuming = false;
    std::vector<std::string> require{};
    std::vector<std::string> require_files{};
    int rounds = tasks::kDefaultRounds;
    /// `--rounds` was typed: it wins over a recipe's own budget.
    bool rounds_given = false;
    std::string model{};
    std::string suite{};
    /// The shell's run has tools (37e); a request parsed from words has
    /// them only when `--tools` is among them.
    bool tools = true;
    std::vector<std::string> allow{};
    std::string on_question{};
    std::string agent{};
    std::string recipe{};
    std::optional<std::string> input{};
    bool no_recall = false;
    bool force = false;
    /// The folder the task works in; empty, the working folder.
    std::filesystem::path folder{};

    // --- a served task (59e) ------------------------------------------------
    /// Set, the task runs on the server's config, Harness and providers,
    /// in `folder`, its tools acting there.
    const ServedTaskServer* server = nullptr;
    /// Set, the run's cancellation in place of Ctrl-C's: `serve` stopping.
    std::optional<harness::CancellationToken> stop{};
    /// Told the task's id once the run has begun -- every refusal behind
    /// it, the ledger written.
    std::function<void(const std::string& id)> on_started{};
    /// Where the run's diagnostics go -- its refusals, its `[task]` lines --
    /// in place of stderr.
    std::ostream* diagnostics = nullptr;
    /// A paired app's grant (59f): the served task runs on the server's
    /// config narrowed to its scope, its tools its classes alone, recorded
    /// as the app's.
    std::optional<httpserver::ScopeGrant> grant{};
    /// `serve`'s dispatcher starting a waiting task (63e).
    bool from_queue = false;
};

/// `task run …` or `task resume …` -- the words after `apogee`, as a paired
/// device sends them (59e) -- read by the verbs' own flag tables into
/// `request`. Returns why the words are refused, in the parser's words, or
/// empty. A recipe's suggested grants are never consented: nobody is there.
[[nodiscard]] std::string parse_task_request(const std::vector<std::string>& argv,
                                             TaskRunRequest& request);

/// A task run as machine mode runs it (37e): `apogee task run "<goal>"
/// --tools --output-format stream-json`, or `task resume <id>` -- the
/// config's permissions and nothing granted besides, nobody asked anything
/// (a tool that asks is denied, a question with no declared answer ends the
/// task, exactly as on any pipe), its events written to `events` one line
/// each, the `[task]` lines and refusals on stderr (or `diagnostics`). The
/// ledger is the command's own, and so is the event log beside it (59e).
/// Returns the command's exit code.
[[nodiscard]] int run_task_events(const RootContext& context, const MachineBudgetSource& machine,
                                  const TaskRunRequest& request, std::ostream& events);

/// A served task (59e), as `serve` runs one for a paired device: `asked`'s
/// words read by `parse_task_request`, then `run_task_events` on `server`'s
/// config, Harness and providers, in `asked.cwd`, as the lanes' caller
/// `task` -- the stream going to the task's log alone, the run stopped by
/// `hooks.stop`, its start told through `hooks.started` and its words
/// written to `hooks.diagnostics`. Returns the command's exit code.
[[nodiscard]] int run_served_task(const RootContext& context, const MachineBudgetSource& machine,
                                  const ServedTaskServer& server,
                                  const httpserver::ServedTaskRequest& asked,
                                  const httpserver::ServedTaskHooks& hooks);

/// `task attach`'s core (59e), the local verb's and a paired device's
/// (`net_attach`): task `id` (empty: the running task, else the newest) --
/// `task_attached` first, then each logged line after `after` with its
/// `seq`, then, while a process runs it, each new line as it is written,
/// ending at `task_finished`, or once the task no longer runs and its last
/// line was sent, or when `stop` says so or `emit` refuses a line. A task
/// run before the log existed gets `task_attached` alone, its ledger's
/// history in it. Returns why it is refused -- no such task, a cursor past
/// the log's end naming its last `seq` -- or empty once it ran.
///
/// `root` is the ledgers' folder (63b): a served caller's person's, or --
/// empty -- this process's own.
[[nodiscard]] std::string attach_task_stream(const std::string& id, std::int64_t after,
                                             const std::function<bool(std::string_view)>& emit,
                                             const std::function<bool()>& stop = {},
                                             const std::filesystem::path& root = {});

/// `task status <id>` as the command prints it (37e): the Task view's card.
/// Throws std::runtime_error in the command's words for a task not found.
[[nodiscard]] std::string task_status_text(const std::string& id);

/// `task halt <id>` (`request` Halt) or `task cancel <id>` (37e): the request
/// file a running task's watcher reads, or the transition written under the
/// lock for one no process runs -- what the command does, its line returned.
/// A run still starting is a running one (57u): the lock names its task from
/// the moment it is taken, and the request is written for it -- a new task's
/// before its ledger exists, `it stops before it starts` -- and honoured
/// before any model call. An empty `id` is the running task, or else the
/// newest. Throws std::runtime_error in the command's words for a task it
/// refuses.
///
/// Who asks (63d) is `by`, or this process's caller: a member reaches their
/// own tasks alone, and is told "no task '<id>' of yours" for any other id,
/// real or made up; the owner reaches their own and -- to halt or cancel
/// only -- a member's, found in `people/<id>/tasks`. The request file and
/// the ledger keep who sent it (`stopped_by`), and the reason names them,
/// except the owner at the server Mac, whose stop reads as it always did.
[[nodiscard]] std::string request_task_stop(const std::string& id, tasks::Request request);

/// A waiting task the queue says may start now (63e): its person (empty for
/// the owner's), its id, and the credential that started it (`started_via`),
/// so `serve` can start it as that credential would.
struct QueuedStart {
    std::string person{};
    std::string id{};
    std::string started_via{};
};

/// One look at the install's task queue (63e), as `serve`'s dispatcher takes
/// it: each waiting task whose place changed since the last look (`told`,
/// kept by the caller across looks) has its new place said in its event log
/// under its writer lock -- a task seen for the first time was told its
/// place when it joined -- and the waiting tasks that may start now are
/// returned, in the order they start.
[[nodiscard]] std::vector<QueuedStart> queue_pass(const tasks::SlotLimits& limits,
                                                  std::map<std::string, std::optional<int>>& told);

/// A waiting task that cannot be started (63e) -- its credential gone, or
/// its start refused -- ends `failed` with `why`, under its writer lock, so
/// it never holds the line. Resumable, as any failed task. False when it is
/// no longer waiting, or another process holds it.
bool fail_queued_task(const std::string& person, const std::string& id, const std::string& why);
[[nodiscard]] std::string request_task_stop(const std::string& id, tasks::Request request,
                                            const tasks::Actor& by);

/// Who controls a task from this process (63d): a served child's caller --
/// its person, their name and the device -- or the owner at the server Mac
/// (`tasks::kThisMac`).
using TaskController = tasks::Actor;
[[nodiscard]] TaskController process_task_controller();

/// Whether `task halt` (`request` Halt) or `task cancel` takes `task`:
/// never a finished one, and a halt only one still holding its session --
/// planning, running, or halted already -- or one a process runs now
/// (`running`: the lock's live holder names it), whose ledger a resume still
/// starting has not yet moved on from where it stopped (57u). The verbs'
/// refusal, their completion and the Task view's keys all ask this.
[[nodiscard]] bool task_stoppable(const tasks::Task& task, tasks::Request request,
                                  bool running) noexcept;

/// Why `task resume`, run in the folder `here`, refuses `task` by its record:
/// finished, or started in another folder -- each compared as its real path.
/// Empty when the record lets it resume; the run can still refuse on what
/// only it reads (the lock a running task holds, an agent the config no
/// longer has, a conversation that cannot be read). The verb's refusal and
/// its completion both ask this.
[[nodiscard]] std::string task_resume_refusal(const tasks::Task& task,
                                              const std::filesystem::path& here);

/// Why `session` may not be deleted -- a live task drives it, named with
/// the way out -- or empty when it may.
[[nodiscard]] std::string task_holds_chat(const logger::Session& session);

/// The terminal's permission prompt over the answers a gate remembers, or a
/// function returning null -- nobody is there to ask.
using PersonPrompt = std::function<agent::ConfirmFn(std::shared_ptr<SessionApprovals>)>;

/// What one task's turns may do, composed (27i).
struct TaskGate {
    /// The tools the model is offered: the task's, narrowed by its agent's
    /// policy (Milestone X's filter, `apply_tool_policy`).
    agent::ToolRegistry tools;
    /// Chat's own composition -- the config's levels, then the session's
    /// answers -- with the task's grants seeded as the `session` answer given
    /// at launch, exactly as `chat --allow` seeds one (26o); the confirm the
    /// person at the terminal, or null.
    ToolGate gate;
    /// The config's levels alone, nothing granted or answered: what an
    /// allowed call's authority is told by.
    agent::PermissionChecker standing;
    /// Why the grants would take the task past the config or its agent,
    /// naming the rule (`tasks::grant_refusal`); empty when they do not, and
    /// then nothing above is to be used.
    std::string refusal;
};

/// The ceiling, then the gate, for a task whose tools before any agent's
/// policy are `available` (`tools.disabled` and the suite's toolset
/// applied). `agent` is the entry the task runs under, or null.
[[nodiscard]] TaskGate compose_task_gate(const harness::Config& config,
                                         const agent::ToolRegistry& available,
                                         const tasks::AutonomyPolicy& policy,
                                         const harness::AgentConfig* agent,
                                         const PersonPrompt& person);

/// **A task's ceiling** (27i): why `grants` would take a task past what this
/// build offers -- a shell or git tool where no program can be started (57k,
/// `child_processes` false) -- or past the config and its agent
/// (`tasks::grant_refusal`, over `available`, the task's tools before any
/// agent's policy, and `offered`, after it), naming the rule; empty when they
/// do not. `agent` is the entry the task runs under, named `agent_name`, or
/// null. `compose_task_gate` refuses by it, and `task run --allow`'s
/// completion (`TASK_GRANT_TOOL`, CLI-M36) offers each writer it leaves
/// empty: one ceiling, so what Tab offers the verb takes. And `drive` holds
/// every grant that names no MCP tool to it before any server starts
/// (CLI-M38), over the registry built without dialling, `unstarted` the
/// servers the run would dial -- named by prefix in a refusal's listing of
/// the tools that ask, since they were never started to list them.
[[nodiscard]] std::string task_grant_refusal(
    const harness::Config& config, const std::vector<std::string>& grants,
    const agent::ToolRegistry& available, const agent::ToolRegistry& offered,
    std::string_view agent_name, const harness::AgentConfig* agent,
    bool child_processes = platform::supports_child_processes(),
    const std::vector<std::string>& unstarted = {});

/// The backend a new task's turns run on, as `task run` chooses it: `model`
/// (`-m`) when given, else the chat member of the suite the task runs under
/// -- `suite` (`--suite`, `off` for none) when it names one, else
/// `models.default_suite` -- else the chat chain past it. `drive` runs the
/// task on it and pins the suite's toolset by it, and `TASK_GRANT_TOOL`
/// reads it (CLI-M36). Pure: the config is read, nothing is built.
[[nodiscard]] std::string task_chat_backend(const harness::Config& config, std::string_view model,
                                            std::string_view suite);

}  // namespace apogee::commands
