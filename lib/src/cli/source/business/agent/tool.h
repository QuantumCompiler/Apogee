#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool_definition.h"
#include "contracts/types.h"

/// Tools the model can call, and the registry that dispatches them.
///
/// Separate from `agentloop/` on purpose: the loop needs a registry, but a
/// registry needs no loop. Native filesystem toolsets and the MCP client land
/// later and register into this same place without the loop changing at all.
namespace apogee::agent {

/// What a tool did.
struct ToolOutcome {
    /// Text handed back to the model as the tool result.
    std::string content;
    /// Whether this represents a failure. An error is still a RESULT, not an
    /// exception -- the model is told what went wrong and gets to react, which
    /// is the whole point of a tool loop. Aborting the turn instead would throw
    /// away the conversation over a bad argument.
    bool is_error = false;
    /// The tool cannot work for the rest of this turn: the service behind it
    /// is down or misconfigured, and no argument will change that. The loop
    /// stops offering it, because a small model told so in words still
    /// rephrases and retries until the turn's step limit (a SearXNG with JSON
    /// off, Qwen3-VL-8B, 2026-09-28). An error; the next turn offers it again.
    bool unavailable = false;
};

/// The permission decision for a gated operation.
enum class Permission : std::uint8_t { Allow, Deny, Ask };

/// One question put to the gate: may this tool act on this target?
struct GateRequest {
    std::string_view tool;
    /// What the decision is keyed on: a path, a command -- or, for an
    /// outbound tool, a host.
    std::string_view target;
    /// Shown beside the target, never decided on: `fetch_url`'s whole URL,
    /// so the person asked can see what would leave the machine in it;
    /// `write_file`'s and `edit_file`'s change as a unified diff (52a),
    /// `run_command`'s whole command and its `cwd:`, an MCP tool's whole
    /// arguments (57p) -- worked out only for a person about to be asked, so
    /// a checker never sees one.
    std::string_view detail{};
    /// The target is a website: the tool sends data off the machine
    /// (`Tool::outbound`), or reaches a host while it runs (`Tool::
    /// reaches_hosts`, 57x). Its answers are per host rather than per tool:
    /// allowing one website is not allowing the next.
    bool outbound = false;
    /// The tool edits a file or a note (`Tool::edits`): what a session's
    /// accept-edits mode lets run without asking (39b).
    bool edits = false;
    /// The model's id for the call being decided (56a), as `dispatch` reports
    /// it: what a host that draws each call ties its prompt to. Empty when the
    /// gate is asked outside a call.
    std::string_view call_id{};
};

/// Where one call is in `dispatch` (56a), reported as it moves: `Pending`
/// before its gate, `Running` once it runs, then `Done`, or `Failed` -- an
/// error outcome, a refusal, no such tool, or a gate that threw (the turn
/// cancelled while its question was open), reported before the throw goes on.
/// Every call reported `Pending` ends `Done` or `Failed`.
enum class ToolCallState : std::uint8_t { Pending, Running, Done, Failed };

/// `pending`, `running`, `done`, `failed`: machine mode's words.
[[nodiscard]] std::string_view to_string(ToolCallState state) noexcept;

/// One call's progress, keyed on the model's call id (56a): the structured
/// twin of `on_status`'s line, for a surface that draws each call -- an ACP
/// host's tool cards.
struct ToolCallReport {
    std::string_view id;
    std::string_view name;
    ToolCallState state = ToolCallState::Pending;
    /// What the call acts on, as the tool names it for the gate -- a path, a
    /// command, a host -- or empty for a tool that names none.
    std::string_view target{};
    /// The device the call ran on (60b): a connected device's tool's
    /// `origin.server`, or empty for a tool that runs here.
    std::string_view device{};
    /// Which rung of the gate decided the call (61a), set on every report
    /// after `Pending`: one of the `kPermission*` words. Empty while pending.
    std::string_view permission{};
};

/// The gate's words for who decided a call (61a), what a session's record
/// keeps of it. `ungated`: a tool that never asks here. `allowed`: by the
/// config, the mode, `--allow` or a session's earlier answer. `yes`,
/// `session`, `always`: the person was asked and said so. `no`: the person
/// was asked and refused. `denied`: by the config, the mode or `--deny`.
/// `unasked`: nobody could be asked -- a pipe, a surface with no confirm.
inline constexpr std::string_view kPermissionUngated = "ungated";
inline constexpr std::string_view kPermissionAllowed = "allowed";
inline constexpr std::string_view kPermissionYes = "yes";
inline constexpr std::string_view kPermissionSession = "session";
inline constexpr std::string_view kPermissionAlways = "always";
inline constexpr std::string_view kPermissionNo = "no";
inline constexpr std::string_view kPermissionDenied = "denied";
inline constexpr std::string_view kPermissionUnasked = "unasked";

/// Says which allowing answer the person just gave (61a): `kPermissionYes`,
/// `kPermissionSession` or `kPermissionAlways`, from the one answer path
/// every confirm function runs (`cli/permissions`' `answer_permission`), on
/// the thread that asked. The gate reads it back once the confirm function
/// returns, so a confirm that says nothing is read as a plain yes or no; the
/// text the model reads is never changed by it.
void say_confirm_answer(std::string_view word) noexcept;

/// The words a model reads when the person -- or a gate that answers for
/// them -- refused its call to `tool` (61b names it so the bundled
/// `apogee-protocol` suite is held to it): one sentence for every refusing
/// rung, ending in `kRefusalTail`.
[[nodiscard]] std::string denial_text(std::string_view tool);

/// How every refusal a model reads ends: "Do not retry it; ...".
inline constexpr std::string_view kRefusalTail =
    "Do not retry it; continue without it or ask what to do instead.";

/// Consulted before a gated tool runs -- one that `writes`, or is `outbound`.
///
/// Returns the decision for one operation on one target. Injected rather than
/// read from config here: `agent/` knows nothing about config files, and each
/// surface makes its checker from the `permissions:` and `tools:` sections
/// (`cli/permissions.h`).
using PermissionChecker = std::function<Permission(const GateRequest& request)>;

/// Asks someone to confirm a gated operation. Non-null only on a surface with
/// someone to ask.
using ConfirmFn = std::function<bool(const GateRequest& request)>;

/// Why a gated call was refused, when the surface knows a reason the person
/// set -- a session's plan or dont-ask mode (39b) -- in a sentence the model
/// reads; empty for the plain refusal.
using RefusalNote = std::function<std::string(const GateRequest& request)>;

/// Puts one more target through the gate while a tool runs: `fetch_url`'s
/// redirect to a new host, or the host a git review fetch would reach (57x).
/// The same checker and the same prompt the call's own target went through;
/// true means go ahead.
using TargetGate = std::function<bool(std::string_view target, std::string_view detail)>;

/// One callable tool: its definition (60a) -- the name, description and
/// argument schema a model is shown, the kind it is drawn as, where it runs
/// -- and the facts the gate decides on, with the closures that run it. The
/// definition's permission class and, for every tool but an imported MCP
/// one, its hints are derived from these flags by `definition_of`, so no
/// tool is classified twice.
struct Tool : ToolDefinition {
    /// Whether this tool mutates the filesystem or anything else destructive.
    /// A `writes` tool goes through the permission gate; a read-only one does
    /// not, because prompting for every read trains the user to say yes.
    bool writes = false;

    /// Whether this tool sends data off the machine -- `fetch_url`. Outbound
    /// is its own risk, separate from `writes`: a read-only tool that can put
    /// a file's contents into a URL is an exfiltration path, so it is gated
    /// too, per target host, while a `read-only` agent policy (which drops
    /// `writes` tools) still keeps it (2026-09-25).
    bool outbound = false;

    /// Whether this tool reaches a host only while it runs (57x): the git
    /// tools' review fetch. Its own calls are not gated -- most of them reach
    /// nowhere, and a read never asks -- but every target it puts through its
    /// `TargetGate` is a **website**, decided by host exactly as an
    /// `outbound` tool's is: `tools.allowed_hosts`, the session's answers, a
    /// prompt naming the host, and a deny where nobody can answer. A
    /// read-only agent policy keeps it, as it keeps `fetch_url`. Such a tool
    /// sets `run_gated`.
    bool reaches_hosts = false;

    /// Whether this tool edits a file or a note -- `write_file`, `edit_file`,
    /// `delete_file`, `write_note`, `delete_note` (39b). Implies `writes`. A
    /// session in accept-edits mode runs these without asking; a command, an
    /// MCP tool and a website still ask. The tool says so itself, so the gate
    /// never keeps a list of names.
    bool edits = false;

    /// The implementation. Receives the raw JSON argument string.
    ///
    /// **Must not throw for a bad argument** -- return an error outcome so the
    /// model can correct itself.
    std::function<ToolOutcome(std::string_view arguments)> run;

    /// The implementation for a tool that reaches further targets while it
    /// runs, which it puts through `gate` one at a time -- a redirect's next
    /// host, a review fetch's host. Set instead of `run`; dispatch hands it
    /// the gate.
    std::function<ToolOutcome(std::string_view arguments, const TargetGate& gate)> run_gated;

    /// Extracts the operation's target (a path, a command, a host) for the
    /// permission gate. Optional for a `writes` tool; without it the prompt
    /// names only the tool. **An outbound tool must have one**, and a call
    /// it names no target for is refused unrun: an address the gate cannot
    /// read is not one it can allow.
    std::function<std::string(std::string_view arguments)> describe_target;

    /// More for the prompt to show than the target it is decided on -- the
    /// URL beside the host, a file writer's diff (52a), `run_command`'s whole
    /// command and the directory it runs in, an MCP tool's whole arguments
    /// (57p). Optional. Run only when someone is about to be asked, from the
    /// arguments the call runs with. The text as the call has it: the
    /// surface that draws it makes it safe to draw.
    std::function<std::string(std::string_view arguments)> describe_detail;

    /// Why a call cannot act on what it names at all, or empty (57o): a file
    /// writer's path that does not resolve inside the sandbox root. Such a
    /// call is refused unrun, with this as its error, before the gate asks --
    /// the file tools' twin of "an outbound tool must name its target", so
    /// nobody is asked about a write that was never going to land. Optional;
    /// dispatch and `permitted` both read it.
    std::function<std::string(std::string_view arguments)> target_refusal;

    /// A structural check of a call's arguments the tool can answer without
    /// running or asking anyone -- a path that must exist, and does not:
    /// why the call cannot do what it says, or empty. Optional. Only a
    /// suite's tool-argument validation (27g) runs it, before any verifier
    /// is woken; dispatch never does, so without validation a call runs
    /// exactly as before.
    std::function<std::string(std::string_view arguments)> precheck;

    /// Whether this tool is decided on the device that runs it, never here
    /// (60b): a connected device's own file, shell or git tool. Its gate is
    /// the device's -- its `permissions:`, its session mode and its person --
    /// so `gated()` answers false and dispatch asks this side's checker and
    /// prompt nothing, whatever this side's mode. It keeps `writes`, `edits`
    /// and `outbound` as the device declared them, so a narrowing that drops
    /// writers here (a read-only policy, a pinned toolset) still drops it:
    /// this side may refuse to offer a device's tool, never allow one.
    bool device_gated = false;
};

/// The permission class the gate reads off `tool`'s flags (60a): `outbound`
/// for a tool that sends data off the machine, `edit` for a writer that edits
/// a file or a note, `write` for any other writer, else `read`.
[[nodiscard]] ToolPermission permission_class(const Tool& tool) noexcept;

/// Whether `tool` goes through the permission gate here: its class is not
/// `read` -- it writes, or it reaches off the machine -- and its gate is not
/// a connected device's (`Tool::device_gated`, 60b).
[[nodiscard]] bool gated(const Tool& tool) noexcept;

/// `tool`'s definition (60a), its class derived from its flags and -- unless
/// it is an imported MCP tool, whose hints are its server's word, or a
/// device's (60b), whose hints are the device's -- its hints too: `read_only = !writes`,
/// `destructive = writes`, `open_world = outbound || reaches_hosts`.
[[nodiscard]] ToolDefinition definition_of(const Tool& tool);

/// The SHA-256 of a definition's name, description and argument schema:
/// what a model is shown of a tool, so a change to any of them is a new
/// definition (26g).
[[nodiscard]] std::string definition_hash(const harness::Tool& definition);

/// The set of tools available to a run.
class ToolRegistry {
public:
    /// Registers `tool`. Throws std::invalid_argument on a duplicate name --
    /// a silently shadowed tool is a bug found much later, if ever.
    void add(Tool tool);

    /// Takes the tool named `name` out, when there is one; whether one was
    /// (60b: a device's tools leave when it disconnects).
    bool remove(std::string_view name);

    [[nodiscard]] const Tool* find(std::string_view name) const noexcept;
    [[nodiscard]] std::vector<std::string> names() const;

    [[nodiscard]] std::size_t size() const noexcept {
        return tools_.size();
    }

    [[nodiscard]] bool empty() const noexcept {
        return tools_.empty();
    }

    /// The registry rendered as IR tool definitions, for the outgoing request.
    [[nodiscard]] std::vector<harness::Tool> definitions() const;

    /// Every tool's whole definition (60a), in `names()` order: what MCP
    /// serve, ACP and the machine schema read.
    [[nodiscard]] std::vector<ToolDefinition> tool_definitions() const;

    /// The names in the order they were added: the order each surface that
    /// lists tools by their making reads (`tools::destructive_tool_names`).
    [[nodiscard]] const std::vector<std::string>& names_as_added() const noexcept {
        return added_;
    }

    /// Each tool's `definition_hash`, by name: what a vector made from its
    /// definition is cached under, so a changed definition is embedded
    /// again (26g).
    [[nodiscard]] std::map<std::string, std::string, std::less<>> definition_hashes() const;

    /// What renders the note, from the registry it is asked of.
    using EnvironmentRender = std::function<std::string(const ToolRegistry&)>;

    /// The note the loop hands a model beside these tools, each turn: where
    /// they act and what day it is (25d), and since 26p when to reach for
    /// them. Rendered when asked, so a conversation that crosses midnight is
    /// told the new date, and from the registry asking, so one built from
    /// this one -- a read-only agent's -- says only what it holds. Set where
    /// the tools are registered, so no surface can build a registry without
    /// it.
    void set_environment(EnvironmentRender render);

    /// The note, or empty when none was set.
    [[nodiscard]] std::string environment() const;

    /// What renders it -- for a registry built from this one, which must
    /// carry it.
    [[nodiscard]] const EnvironmentRender& environment_source() const noexcept {
        return environment_;
    }

private:
    std::map<std::string, Tool, std::less<>> tools_;
    std::vector<std::string> added_;
    EnvironmentRender environment_;
};

/// Everything dispatch needs beyond the registry itself.
struct DispatchContext {
    PermissionChecker permission;
    ConfirmFn confirm;
    /// Why a refusal happened, said to the model with it. Optional.
    RefusalNote refusal{};
    /// Reports progress. Optional.
    std::function<void(std::string_view)> on_status{};
    /// Reports each call's state as it moves (56a), beside `on_status`.
    /// Optional.
    std::function<void(const ToolCallReport&)> on_call{};
};

/// Runs one tool call.
///
/// Never throws for a tool-level problem: an unknown tool, a bad argument, or a
/// tool that failed all come back as error outcomes the model can read and act
/// on. That is what lets a model recover from its own hallucinated tool name
/// instead of the turn dying.
///
/// The outcome's content is UTF-8 (`contracts/utf8.h`): a tool returns what
/// its source held -- a Latin-1 file, a command's raw bytes -- and every
/// surface's next step with it is a strict JSON dump, so it is made text
/// here, the one place every tool call runs through.
[[nodiscard]] ToolOutcome dispatch(const ToolRegistry& registry, const harness::ToolCall& call,
                                   const DispatchContext& context);

/// Resolves the permission gate for one call.
///
/// `Ask` with no confirm function resolves to **deny**. A non-interactive
/// surface -- a pipe, a cron job, `serve` -- has nobody to ask, and silently
/// allowing a destructive operation because no one was around to object is the
/// wrong direction to fail. An outbound call with no target is denied too.
///
/// `call_id`, when given, rides the request to the prompt (56a).
[[nodiscard]] bool permitted(const Tool& tool, std::string_view arguments,
                             const DispatchContext& context, std::string_view call_id = {});

/// The same resolution for one named target -- what a `TargetGate` asks. For
/// a tool that `reaches_hosts` the target is a website, as an outbound
/// tool's is (57x).
[[nodiscard]] bool permitted_target(const Tool& tool, std::string_view target,
                                    std::string_view detail, const DispatchContext& context,
                                    std::string_view call_id = {});

}  // namespace apogee::agent
