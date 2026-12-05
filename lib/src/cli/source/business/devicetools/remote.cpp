#include "devicetools/remote.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

#include "contracts/utf8.h"

namespace apogee::devicetools {

namespace {

/// The most definitions one device may declare; past it the rest are set
/// aside by name. The native file, shell and git toolsets are sixteen.
constexpr std::size_t kMostTools = 64;

/// The most progress lines kept for one call between two looks: progress is
/// droppable, a result never.
constexpr std::size_t kMostProgress = 64;

[[nodiscard]] std::string string_field(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

}  // namespace

std::string device_word(std::string_view device) {
    std::string out;
    out.reserve(device.size());
    for (const char c : device) {
        const bool kept =
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        out += kept ? c : '-';
    }
    return out.empty() ? std::string{"device"} : out;
}

std::string device_tool_name(std::string_view device, std::string_view tool) {
    return std::string{kToolPrefix} + device_word(device) + "__" + std::string{tool};
}

bool is_device_tool(std::string_view name) noexcept {
    return name.starts_with(kToolPrefix);
}

std::string call_target(std::string_view arguments) {
    const nlohmann::json parsed = nlohmann::json::parse(arguments, nullptr, false);
    if (!parsed.is_object()) {
        return {};
    }
    for (const char* key : {"path", "command"}) {
        if (std::string value = string_field(parsed, key); !value.empty()) {
            return harness::valid_utf8(value);
        }
    }
    return {};
}

std::string disconnected_words(std::string_view device, std::string_view tool,
                               std::string_view target) {
    return "Error: " + std::string{device} + " disconnected before answering " + std::string{tool} +
           "; whether " + (target.empty() ? std::string{"anything there"} : std::string{target}) +
           " changed is unknown. Its tools are unavailable until it reconnects.";
}

Declaration parse_declaration(const nlohmann::json& line, std::string_view fallback_device) {
    Declaration out;
    out.device = harness::valid_utf8(string_field(line, "device"));
    if (out.device.empty()) {
        out.device = std::string{fallback_device};
    }
    out.grant = harness::valid_utf8(string_field(line, "grant"));
    if (const auto found = line.find("disconnected"); found != line.end() && found->is_boolean()) {
        out.disconnected = found->get<bool>();
    }
    const auto tools = line.find("tools");
    if (tools == line.end() || !tools->is_array() || tools->empty()) {
        out.withdrawn = true;
        return out;
    }
    std::set<std::string, std::less<>> names;
    std::size_t index = 0;
    for (const nlohmann::json& entry : *tools) {
        ++index;
        std::string error;
        std::optional<agent::ToolDefinition> definition = agent::from_json(entry, error);
        const std::string called = definition.has_value() && !definition->name.empty()
                                       ? "'" + definition->name + "'"
                                       : "definition " + std::to_string(index);
        if (definition.has_value()) {
            error = agent::validate(*definition);
        }
        if (error.empty() && names.contains(definition->name)) {
            error = "declared twice";
        }
        if (error.empty() && out.tools.size() >= kMostTools) {
            error = "past the " + std::to_string(kMostTools) + " tools one device may declare";
        }
        if (!error.empty()) {
            out.refused.push_back(out.device + ": " + called + " set aside -- " + error);
            continue;
        }
        names.insert(definition->name);
        out.tools.push_back(std::move(*definition));
    }
    return out;
}

/// One call sent to a device and not yet answered.
struct PendingCall {
    std::string device{};
    std::string tool{};
    std::string target{};
    bool done = false;
    agent::ToolOutcome outcome{};
    std::deque<std::string> progress{};
};

/// One device's declared set, as the next turn should see it.
struct Declared {
    std::string grant{};
    std::vector<agent::ToolDefinition> tools{};
    std::vector<std::string> refused{};
    /// Declared since the last `apply`.
    bool fresh = true;
};

/// What a device has in the registry now.
struct Registered {
    std::string grant{};
    std::vector<std::string> names{};
};

struct ChannelState {
    Link* link = nullptr;
    RemoteOptions options{};
    std::mutex mutex;
    std::condition_variable changed;
    std::map<std::string, Declared, std::less<>> declared;
    /// Withdrawn since the last `apply`: true when its connection dropped.
    std::map<std::string, bool, std::less<>> withdrawn;
    bool dirty = false;
    std::map<std::string, PendingCall, std::less<>> calls;
    std::uint64_t next_call = 1;
    harness::CancellationToken turn{};
    std::map<std::string, Registered, std::less<>> registered;
    agent::ToolRegistry::EnvironmentRender base_environment{};
    bool environment_wrapped = false;

    /// Under `mutex`: every call `device` has in flight failed with the
    /// unknown-outcome words.
    void fail_calls_of(std::string_view device) {
        for (auto& [id, call] : calls) {
            if (call.device == device && !call.done) {
                call.done = true;
                call.outcome =
                    agent::ToolOutcome{disconnected_words(device, call.tool, call.target), true,
                                       /*unavailable=*/true};
            }
        }
        changed.notify_all();
    }
};

namespace {

/// The flags a device's definition sets on its tool here: what a narrowing
/// reads, never what the gate does (the device's gate decides).
void set_flags(agent::Tool& tool, agent::ToolPermission permission) {
    switch (permission) {
        case agent::ToolPermission::Read:
            break;
        case agent::ToolPermission::Edit:
            tool.writes = true;
            tool.edits = true;
            break;
        case agent::ToolPermission::Write:
        case agent::ToolPermission::Listed:
            tool.writes = true;
            break;
        case agent::ToolPermission::Outbound:
            tool.outbound = true;
            break;
    }
}

[[nodiscard]] std::string cut_to(std::string content, std::size_t limit) {
    if (content.size() <= limit) {
        return content;
    }
    const std::size_t total = content.size();
    content.resize(limit);
    return harness::valid_utf8(content) + "\n[cut at " + std::to_string(limit) + " of " +
           std::to_string(total) + " bytes the device sent]";
}

[[nodiscard]] agent::ToolOutcome run_on_device(const std::shared_ptr<ChannelState>& state,
                                               const std::string& device, const std::string& tool,
                                               std::string_view arguments) {
    const std::string target = call_target(arguments);
    std::unique_lock lock{state->mutex};
    if (!state->declared.contains(device)) {
        return agent::ToolOutcome{"Error: " + device +
                                      " is not connected, so nothing was sent to it. Its tools "
                                      "are unavailable until it reconnects.",
                                  true, /*unavailable=*/true};
    }
    const std::string id = "dt-" + std::to_string(state->next_call++);
    state->calls.emplace(id, PendingCall{.device = device, .tool = tool, .target = target});
    const harness::CancellationToken turn = state->turn;
    lock.unlock();

    nlohmann::json request = nlohmann::json::object();
    request["type"] = "tool_request";
    request["call_id"] = id;
    request["device"] = device;
    request["name"] = tool;
    nlohmann::json parsed = nlohmann::json::parse(arguments, nullptr, false);
    request["arguments"] =
        parsed.is_object() ? std::move(parsed) : nlohmann::json(harness::valid_utf8(arguments));
    if (!state->link->send(request)) {
        lock.lock();
        state->calls.erase(id);
        return agent::ToolOutcome{disconnected_words(device, tool, target), true, true};
    }

    lock.lock();
    for (;;) {
        state->changed.wait_for(lock, state->options.poll, [&] {
            const auto found = state->calls.find(id);
            return found == state->calls.end() || found->second.done ||
                   !found->second.progress.empty() || turn.stop_requested();
        });
        const auto found = state->calls.find(id);
        if (found == state->calls.end()) {
            return agent::ToolOutcome{disconnected_words(device, tool, target), true, true};
        }
        PendingCall& call = found->second;
        if (!call.progress.empty()) {
            std::deque<std::string> said = std::exchange(call.progress, {});
            if (state->options.on_progress) {
                lock.unlock();
                for (const std::string& text : said) {
                    state->options.on_progress(device, text);
                }
                lock.lock();
            }
            continue;
        }
        if (call.done) {
            agent::ToolOutcome outcome = std::move(call.outcome);
            state->calls.erase(found);
            return outcome;
        }
        if (turn.stop_requested()) {
            state->calls.erase(found);
            lock.unlock();
            (void)state->link->send(
                nlohmann::json{{"type", "tool_cancel"}, {"call_id", id}, {"device", device}});
            return agent::ToolOutcome{
                "Error: the turn was cancelled before " + device + " answered " + tool +
                    "; whether " + (target.empty() ? std::string{"anything there"} : target) +
                    " changed is unknown.",
                true};
        }
    }
}

}  // namespace

std::vector<std::string> register_device_tools(agent::ToolRegistry& registry,
                                               const std::string& device, const std::string& grant,
                                               const std::vector<agent::ToolDefinition>& declared,
                                               const std::shared_ptr<ChannelState>& channel) {
    std::vector<std::string> refused;
    for (const agent::ToolDefinition& definition : declared) {
        agent::Tool tool;
        static_cast<agent::ToolDefinition&>(tool) = definition;
        tool.name = device_tool_name(device, definition.name);
        if (registry.find(tool.name) != nullptr) {
            refused.push_back(device + ": '" + definition.name + "' set aside -- " + tool.name +
                              " is taken");
            continue;
        }
        tool.description = "On the device " + device +
                           (grant.empty() ? std::string{} : ", in " + grant) + ": " +
                           definition.description;
        tool.runs = agent::ToolRuns::Device;
        tool.origin = agent::ToolOrigin{.kind = agent::ToolOriginKind::Device, .server = device};
        set_flags(tool, definition.permission);
        tool.device_gated = true;
        tool.describe_target = [](std::string_view arguments) { return call_target(arguments); };
        tool.run = [channel, device, name = definition.name](std::string_view arguments) {
            return run_on_device(channel, device, name, arguments);
        };
        registry.add(std::move(tool));
    }
    return refused;
}

RemoteDevices::RemoteDevices(Link& link, RemoteOptions options)
    : state_{std::make_shared<ChannelState>()} {
    state_->link = &link;
    state_->options = std::move(options);
}

RemoteDevices::~RemoteDevices() {
    const std::lock_guard lock{state_->mutex};
    for (auto& [id, call] : state_->calls) {
        if (!call.done) {
            call.done = true;
            call.outcome = agent::ToolOutcome{
                disconnected_words(call.device, call.tool, call.target), true, true};
        }
    }
    state_->changed.notify_all();
}

void RemoteDevices::declare(const nlohmann::json& line) {
    Declaration declaration = parse_declaration(line);
    const std::lock_guard lock{state_->mutex};
    state_->dirty = true;
    if (declaration.withdrawn) {
        state_->declared.erase(declaration.device);
        state_->withdrawn[declaration.device] = declaration.disconnected;
        state_->fail_calls_of(declaration.device);
        return;
    }
    state_->withdrawn.erase(declaration.device);
    state_->declared[declaration.device] = Declared{.grant = std::move(declaration.grant),
                                                    .tools = std::move(declaration.tools),
                                                    .refused = std::move(declaration.refused)};
}

void RemoteDevices::deliver(const nlohmann::json& line) {
    const std::string type = string_field(line, "type");
    const std::string id = string_field(line, "call_id");
    const std::string device = string_field(line, "device");
    const std::lock_guard lock{state_->mutex};
    const auto found = state_->calls.find(id);
    const bool waiting = found != state_->calls.end() && !found->second.done &&
                         (device.empty() || device == found->second.device);
    if (type == "tool_progress") {
        if (waiting && found->second.progress.size() < kMostProgress) {
            found->second.progress.push_back(harness::valid_utf8(string_field(line, "text")));
            state_->changed.notify_all();
        }
        return;
    }
    if (!waiting) {
        if (state_->options.on_log) {
            state_->options.on_log("device tools: a result for " +
                                   (id.empty() ? std::string{"no call"} : "call " + id) +
                                   (device.empty() ? std::string{} : " from " + device) +
                                   " answers no call waiting -- dropped");
        }
        return;
    }
    std::string content;
    if (const auto text = line.find("content"); text != line.end() && text->is_string()) {
        content = text->get<std::string>();
    }
    bool is_error = false;
    if (const auto flag = line.find("is_error"); flag != line.end() && flag->is_boolean()) {
        is_error = flag->get<bool>();
    }
    found->second.done = true;
    found->second.outcome =
        agent::ToolOutcome{cut_to(std::move(content), state_->options.read_limit), is_error};
    state_->changed.notify_all();
}

void RemoteDevices::set_turn(harness::CancellationToken turn) {
    const std::lock_guard lock{state_->mutex};
    state_->turn = std::move(turn);
}

RemoteDevices::Applied RemoteDevices::apply(agent::ToolRegistry& registry) {
    Applied out;
    const std::lock_guard lock{state_->mutex};
    if (!state_->dirty) {
        return out;
    }
    state_->dirty = false;
    out.changed = true;
    // Every device's tools out, then every declared set in: a set declared
    // again replaces the one before it whole.
    for (const auto& [device, registered] : state_->registered) {
        for (const std::string& name : registered.names) {
            (void)registry.remove(name);
        }
    }
    for (const auto& [device, dropped] : state_->withdrawn) {
        if (state_->registered.contains(device)) {
            out.notes.push_back(device + (dropped ? " disconnected" : " withdrew its tools") +
                                ": its tools are gone until it declares them again");
        }
    }
    state_->withdrawn.clear();
    state_->registered.clear();
    for (auto& [device, declared] : state_->declared) {
        for (const std::string& refused : declared.refused) {
            if (declared.fresh) {
                out.notes.push_back(refused);
            }
        }
        std::vector<std::string> taken =
            register_device_tools(registry, device, declared.grant, declared.tools, state_);
        Registered now{.grant = declared.grant};
        for (const agent::ToolDefinition& definition : declared.tools) {
            const std::string name = device_tool_name(device, definition.name);
            if (const agent::Tool* tool = registry.find(name);
                tool != nullptr && tool->device_gated) {
                now.names.push_back(name);
            }
        }
        if (declared.fresh) {
            for (std::string& line : taken) {
                out.notes.push_back(std::move(line));
            }
            out.notes.push_back(device + " offers " + std::to_string(now.names.size()) +
                                (now.names.size() == 1 ? " tool" : " tools") +
                                (declared.grant.empty() ? std::string{} : " in " + declared.grant) +
                                ", named " + std::string{kToolPrefix} + device_word(device) +
                                "__<tool>; its own permissions decide each call");
        }
        declared.fresh = false;
        state_->registered.emplace(device, std::move(now));
    }
    // Where each device's tools act, said beside the note the registry
    // already carries -- once, wrapping what was set where the tools were
    // registered.
    if (!state_->environment_wrapped) {
        state_->environment_wrapped = true;
        state_->base_environment = registry.environment_source();
        registry.set_environment([weak = std::weak_ptr<ChannelState>{state_},
                                  base =
                                      state_->base_environment](const agent::ToolRegistry& tools) {
            std::string note = base ? base(tools) : std::string{};
            const std::shared_ptr<ChannelState> state = weak.lock();
            if (state == nullptr) {
                return note;
            }
            const std::lock_guard held{state->mutex};
            for (const auto& [device, registered] : state->registered) {
                const bool offered = std::ranges::any_of(
                    registered.names,
                    [&tools](const std::string& name) { return tools.find(name) != nullptr; });
                if (!offered) {
                    continue;
                }
                note += note.empty() ? "" : "\n\n";
                note += "The tools named " + std::string{kToolPrefix} + device_word(device) +
                        "__<tool> act on the device " + device + "'s own files and shell" +
                        (registered.grant.empty() ? std::string{} : ", in " + registered.grant) +
                        " -- not on this machine's. Use them when the person asks about their " +
                        "files there. The device's person decides each call that changes "
                        "something.";
            }
            return note;
        });
    }
    return out;
}

}  // namespace apogee::devicetools
