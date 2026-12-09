#include "agent/tool.h"

#include <stdexcept>
#include <string>
#include <utility>

#include "contracts/sha256.h"
#include "contracts/utf8.h"

namespace apogee::agent {

void ToolRegistry::add(Tool tool) {
    if (tool.name.empty()) {
        throw std::invalid_argument("ToolRegistry::add: a tool needs a name");
    }
    if (!tool.run && !tool.run_gated) {
        throw std::invalid_argument("ToolRegistry::add: tool '" + tool.name +
                                    "' has no implementation");
    }
    if (tool.outbound && !tool.describe_target && !tool.device_gated) {
        // The gate decides an outbound call by where it goes. A tool that
        // cannot say would be refused on every call; better to fail here. A
        // device's tool is decided on the device (60b), which names it there.
        throw std::invalid_argument("ToolRegistry::add: outbound tool '" + tool.name +
                                    "' names no target");
    }
    if (tool.reaches_hosts && !tool.run_gated) {
        // Its hosts are asked about through the gate dispatch hands it (57x).
        // A tool that reaches one with no gate to ask would ask nobody.
        throw std::invalid_argument("ToolRegistry::add: tool '" + tool.name +
                                    "' reaches hosts while it runs but takes no gate");
    }
    const std::string name = tool.name;
    const auto [unused, inserted] = tools_.emplace(name, std::move(tool));
    if (!inserted) {
        throw std::invalid_argument("ToolRegistry::add: duplicate tool name '" + name + "'");
    }
    added_.push_back(name);
}

bool ToolRegistry::remove(std::string_view name) {
    const auto it = tools_.find(name);
    if (it == tools_.end()) {
        return false;
    }
    tools_.erase(it);
    std::erase(added_, std::string{name});
    return true;
}

const Tool* ToolRegistry::find(std::string_view name) const noexcept {
    const auto it = tools_.find(name);
    return it == tools_.end() ? nullptr : &it->second;
}

std::vector<std::string> ToolRegistry::names() const {
    std::vector<std::string> out;
    out.reserve(tools_.size());
    for (const auto& [name, unused] : tools_) {
        out.push_back(name);
    }
    return out;
}

void ToolRegistry::set_environment(EnvironmentRender render) {
    environment_ = std::move(render);
}

std::string ToolRegistry::environment() const {
    return environment_ ? environment_(*this) : std::string{};
}

std::vector<harness::Tool> ToolRegistry::definitions() const {
    std::vector<harness::Tool> out;
    out.reserve(tools_.size());
    for (const auto& [name, tool] : tools_) {
        out.push_back(harness::Tool{tool.name, tool.description, tool.parameters_schema});
    }
    return out;
}

std::vector<ToolDefinition> ToolRegistry::tool_definitions() const {
    std::vector<ToolDefinition> out;
    out.reserve(tools_.size());
    for (const auto& [name, tool] : tools_) {
        out.push_back(definition_of(tool));
    }
    return out;
}

std::map<std::string, std::string, std::less<>> ToolRegistry::definition_hashes() const {
    std::map<std::string, std::string, std::less<>> out;
    for (const harness::Tool& definition : definitions()) {
        out.emplace(definition.name, definition_hash(definition));
    }
    return out;
}

std::string_view to_string(ToolCallState state) noexcept {
    switch (state) {
        case ToolCallState::Running:
            return "running";
        case ToolCallState::Done:
            return "done";
        case ToolCallState::Failed:
            return "failed";
        case ToolCallState::Pending:
            break;
    }
    return "pending";
}

ToolPermission permission_class(const Tool& tool) noexcept {
    if (tool.runs == ToolRuns::Client) {
        // A client's own tool (60c): the app runs and decides it.
        return ToolPermission::Client;
    }
    if (tool.outbound) {
        return ToolPermission::Outbound;
    }
    if (tool.writes) {
        return tool.edits ? ToolPermission::Edit : ToolPermission::Write;
    }
    return ToolPermission::Read;
}

bool gated(const Tool& tool) noexcept {
    // A device's tool is asked about on the device (60b): this side has no
    // checker for it, no prompt and no mode that reaches it. A client's own
    // tool (60c) is the app's to decide, the same way.
    const ToolPermission permission = permission_class(tool);
    return !tool.device_gated && permission != ToolPermission::Read &&
           permission != ToolPermission::Client;
}

ToolDefinition definition_of(const Tool& tool) {
    ToolDefinition out = static_cast<const ToolDefinition&>(tool);
    out.permission = permission_class(tool);
    // An imported tool's hints are its server's word, and a device's tool's
    // the device's (60b).
    // A client's (60c) are the app's.
    if (out.origin.kind != ToolOriginKind::Mcp && out.origin.kind != ToolOriginKind::Device &&
        out.origin.kind != ToolOriginKind::Client) {
        out.hints = ToolHints{.read_only = !tool.writes,
                              .destructive = tool.writes,
                              .open_world = tool.outbound || tool.reaches_hosts};
    }
    return out;
}

std::string definition_hash(const harness::Tool& definition) {
    // NUL-separated: no field can carry one, so two definitions that differ
    // only in where one field ends cannot hash alike.
    std::string bytes = definition.name;
    bytes += '\0';
    bytes += definition.description;
    bytes += '\0';
    bytes += definition.parameters_schema;
    return models::sha256_hex(bytes);
}

namespace {

/// The answer a confirm function said it gave (61a), on this thread: set by
/// `say_confirm_answer` while the confirm runs, read back once it returns.
/// Only the static `kPermission*` words are ever held.
thread_local std::string_view
    said_answer;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// What the gate decided, and which rung decided it (61a).
struct Verdict {
    bool allowed = false;
    std::string_view permission = kPermissionDenied;
};

/// The gate's resolution of one target. `late_detail`, when set, is what the
/// person asked is shown beside it, worked out only once someone is about to
/// be asked (52a): a file writer's diff reads the file, and a call the
/// checker settles -- allowed by the config, accept-edits, an `always` --
/// never shows it. `website` says the target is a host: an outbound tool's,
/// or one a tool reaches while it runs (57x).
Verdict resolve(const Tool& tool, std::string_view target, std::string_view detail,
                const std::function<std::string()>& late_detail, const DispatchContext& context,
                std::string_view call_id, bool website) {
    // An address the gate cannot read is not one it can allow. The tool's own
    // parser is what named the target, so a call it could not name one for is
    // a call it would refuse anyway; denying here keeps that true even for a
    // tool that forgot to.
    if (website && target.empty()) {
        return Verdict{false, kPermissionDenied};
    }

    const GateRequest request{tool.name, target, detail, website, tool.edits, call_id};
    const Permission decision = context.permission ? context.permission(request) : Permission::Ask;

    switch (decision) {
        case Permission::Allow:
            return Verdict{true, kPermissionAllowed};
        case Permission::Deny:
            return Verdict{false, kPermissionDenied};
        case Permission::Ask:
            break;
    }

    // Ask with nobody to ask resolves to DENY. A pipe, a cron job, or `serve`
    // has no user present, and allowing a destructive operation because no one
    // was around to object is the wrong direction to fail.
    if (!context.confirm) {
        return Verdict{false, kPermissionUnasked};
    }
    said_answer = {};
    bool allowed = false;
    if (!late_detail) {
        allowed = context.confirm(request);
    } else {
        const std::string shown = late_detail();
        allowed =
            context.confirm(GateRequest{tool.name, target, shown, website, tool.edits, call_id});
    }
    const std::string_view said = std::exchange(said_answer, std::string_view{});
    if (!allowed) {
        return Verdict{false, kPermissionNo};
    }
    return Verdict{true, said.empty() ? kPermissionYes : said};
}

Verdict resolve_target(const Tool& tool, std::string_view target, std::string_view detail,
                       const DispatchContext& context, std::string_view call_id) {
    // A target named while the tool runs is a website for a tool that
    // reaches hosts, though its own calls are not gated (57x): one rule here,
    // never a case in the tool.
    return resolve(tool, target, detail, {}, context, call_id, tool.outbound || tool.reaches_hosts);
}

Verdict resolve_call(const Tool& tool, std::string_view arguments, const DispatchContext& context,
                     std::string_view call_id) {
    // A read-only tool never prompts. Asking about every read trains the user
    // to approve without reading, which is worse than not asking.
    if (!gated(tool)) {
        return Verdict{true, kPermissionUngated};
    }
    // A call that cannot act on what it names is never asked about (57o).
    if (tool.target_refusal && !tool.target_refusal(arguments).empty()) {
        return Verdict{false, kPermissionDenied};
    }
    const std::string target =
        tool.describe_target ? tool.describe_target(arguments) : std::string{};
    if (!tool.describe_detail) {
        return resolve(tool, target, {}, {}, context, call_id, tool.outbound);
    }
    return resolve(
        tool, target, {}, [&tool, arguments] { return tool.describe_detail(arguments); }, context,
        call_id, tool.outbound);
}

/// The surface's reason for a refusal, as a sentence ending in a space, or
/// empty (39b).
std::string refusal_reason(const Tool& tool, std::string_view target, std::string_view detail,
                           const DispatchContext& context) {
    if (!context.refusal) {
        return {};
    }
    std::string reason =
        context.refusal(GateRequest{tool.name, target, detail, tool.outbound, tool.edits});
    return reason.empty() ? reason : reason + " ";
}

}  // namespace

std::string denial_text(std::string_view tool) {
    return "Error: the user denied permission to run '" + std::string{tool} + "'. " +
           std::string{kRefusalTail};
}

void say_confirm_answer(std::string_view word) noexcept {
    // The constant itself, never the caller's view: it outlives the call.
    for (const std::string_view known : {kPermissionYes, kPermissionSession, kPermissionAlways}) {
        if (word == known) {
            said_answer = known;
        }
    }
}

bool permitted_target(const Tool& tool, std::string_view target, std::string_view detail,
                      const DispatchContext& context, std::string_view call_id) {
    return resolve_target(tool, target, detail, context, call_id).allowed;
}

bool permitted(const Tool& tool, std::string_view arguments, const DispatchContext& context,
               std::string_view call_id) {
    return resolve_call(tool, arguments, context, call_id).allowed;
}

ToolOutcome dispatch(const ToolRegistry& registry, const harness::ToolCall& call,
                     const DispatchContext& context) {
    // Each call's state, said as it moves (56a): pending before its gate,
    // running where `[tool] <name>` is said, then done or failed.
    const Tool* tool = registry.find(call.name);
    // Where a device's call ran (60b), on every state it reports.
    // A client app's own (60c) names its app the same way.
    const std::string_view device =
        tool != nullptr && (tool->origin.kind == ToolOriginKind::Device ||
                            tool->origin.kind == ToolOriginKind::Client)
            ? std::string_view{tool->origin.server}
            : std::string_view{};
    // Which rung decided (61a), said on every report after `Pending`.
    std::string_view decided = kPermissionUngated;
    const auto report = [&context, &call, device, &decided](ToolCallState state,
                                                            std::string_view target) {
        if (context.on_call) {
            context.on_call(
                ToolCallReport{call.id, call.name, state, target, device,
                               state == ToolCallState::Pending ? std::string_view{} : decided});
        }
    };
    if (tool == nullptr) {
        report(ToolCallState::Pending, {});
        report(ToolCallState::Failed, {});
        // A hallucinated tool name is an ERROR RESULT, not an exception. The
        // model reads it and picks a real tool; aborting the turn would throw
        // away the conversation over a name.
        std::string known;
        for (const std::string& name : registry.names()) {
            known += known.empty() ? "" : ", ";
            known += name;
        }
        return ToolOutcome{"Error: no tool named '" + call.name + "'." +
                               (known.empty() ? "" : " Available tools: " + known + "."),
                           true};
    }

    // What the call acts on, as the gate will be told it.
    const std::string named =
        tool->describe_target ? tool->describe_target(call.arguments) : std::string{};
    report(ToolCallState::Pending, named);
    // A gate that throws ends the call `failed` before the turn unwinds: the
    // turn cancelled while its question was open (`CancelledError`), or a
    // driver gone mid-question. The call never ran, and no surface is left
    // drawing it as `pending` -- a cancelled question is a no, as the
    // question's own answers have it.
    const auto asked = [&report, &named](const auto& gate) {
        try {
            return gate();
        } catch (...) {
            report(ToolCallState::Failed, named);
            throw;
        }
    };

    // Refused unrun, before the gate asks (57o): a file writer whose path
    // does not resolve inside the root. The person is never asked about a
    // write that cannot land, and the model reads the tool's own refusal.
    if (tool->target_refusal) {
        if (const std::string why = tool->target_refusal(call.arguments); !why.empty()) {
            decided = kPermissionDenied;
            report(ToolCallState::Failed, named);
            return ToolOutcome{harness::valid_utf8(why), true};
        }
    }

    if (tool->device_gated) {
        // Decided on the device (60b): nothing is asked here, whatever this
        // side's checker, prompt or mode would say.
    } else if (tool->outbound) {
        const std::string& target = named;
        if (target.empty()) {
            decided = kPermissionDenied;
            report(ToolCallState::Failed, named);
            return ToolOutcome{"Error: could not tell which website '" + call.name +
                                   "' would reach from these arguments, so nothing was sent. "
                                   "Give an absolute http or https URL.",
                               true};
        }
        const std::string detail =
            tool->describe_detail ? tool->describe_detail(call.arguments) : std::string{};
        const Verdict verdict =
            asked([&] { return resolve_target(*tool, target, detail, context, call.id); });
        decided = verdict.permission;
        if (!verdict.allowed) {
            report(ToolCallState::Failed, named);
            return ToolOutcome{"Error: permission to reach " + target +
                                   " was not given, so nothing was sent to it. " +
                                   refusal_reason(*tool, target, detail, context) +
                                   std::string{kRefusalTail},
                               true};
        }
    } else {
        const Verdict verdict =
            asked([&] { return resolve_call(*tool, call.arguments, context, call.id); });
        decided = verdict.permission;
        if (!verdict.allowed) {
            report(ToolCallState::Failed, named);
            const std::string reason = refusal_reason(*tool, named, {}, context);
            // The words the model reads are the same for every refusing rung
            // (61a): which rung it was is the record's, never the model's.
            return ToolOutcome{reason.empty() ? denial_text(call.name)
                                              : "Error: '" + call.name + "' was not run: " +
                                                    reason + std::string{kRefusalTail},
                               true};
        }
    }

    if (context.on_status) {
        context.on_status("[tool] " + call.name);
    }
    report(ToolCallState::Running, named);

    ToolOutcome outcome;
    try {
        if (tool->run_gated) {
            const TargetGate gate = [tool, &context, &call](std::string_view target,
                                                            std::string_view detail) {
                return permitted_target(*tool, target, detail, context, call.id);
            };
            outcome = tool->run_gated(call.arguments, gate);
        } else {
            outcome = tool->run(call.arguments);
        }
    } catch (const std::exception& e) {
        // A tool that throws despite the contract must not take the turn down
        // with it.
        outcome = ToolOutcome{std::string{"Error: "} + e.what(), true};
    }
    // What the tool found, made text: history, the session file, the next
    // request and an MCP client's frame are each a strict JSON dump.
    outcome.content = harness::valid_utf8(outcome.content);
    report(outcome.is_error ? ToolCallState::Failed : ToolCallState::Done, named);

    if (context.on_status) {
        context.on_status("");
    }
    return outcome;
}

}  // namespace apogee::agent
