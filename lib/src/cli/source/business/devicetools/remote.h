#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "agent/tool_definition.h"
#include "contracts/cancellation.h"

/// Device tools, the server's side (60b): the tools a connected device
/// declares, registered in the session that device drives and run on it.
///
/// **The device's gate decides.** A device's tool is registered
/// `device_gated`: this side asks no checker and no prompt for it, and no
/// mode here reaches it (`agent::gated`). It keeps the writer flags the
/// device declared, so a narrowing here -- a read-only policy, a suite's
/// pinned toolset -- still drops a device's writer: the server may refuse to
/// offer a device's tool, never allow one.
///
/// **One connection.** Every call goes out over a `Link` as a `tool_request`
/// line and comes back as the device's `tool_progress` and `tool_result`
/// lines, which the session hands to `RemoteDevices` from whatever thread
/// reads them. A device that withdraws its tools -- by its own empty `tools`
/// line, or because its connection dropped (the relay says so for it) --
/// fails its call in flight with the outcome said unknown, and its tools are
/// `unavailable` for the rest of the turn and leave the registry before the
/// next one. A reconnect declares them again.
///
/// Nothing here opens a connection or a socket: the `Link` is the session's
/// own stdout (`machine/json_reporter`), and a test scripts it.
namespace apogee::devicetools {

/// What every device tool's name starts with: `device__<device>__<tool>`.
inline constexpr std::string_view kToolPrefix = "device__";

/// A device's paired name made a tool word (`mcp`'s rule for a server's
/// name): each byte outside `[A-Za-z0-9-]` becomes `-`, so the name parts
/// split on `__` alone; an empty name is `device`.
[[nodiscard]] std::string device_word(std::string_view device);

/// `device__<device_word(device)>__<tool>`.
[[nodiscard]] std::string device_tool_name(std::string_view device, std::string_view tool);

/// Whether `name` is shaped as a device's tool.
[[nodiscard]] bool is_device_tool(std::string_view name) noexcept;

/// What a call acts on, read from its arguments for the call's events and
/// the failure's words: its `path`, else its `command`, else empty.
[[nodiscard]] std::string call_target(std::string_view arguments);

/// The words of a call that failed because its device went away (the
/// ticket's recorded default): the device named, and the outcome unknown.
[[nodiscard]] std::string disconnected_words(std::string_view device, std::string_view tool,
                                             std::string_view target);

/// One device's connection, as the server's loop sees it: a line out. The
/// session's implementation writes it on its own stdout, where the relay
/// sends it to that device alone.
class Link {
public:
    Link() = default;
    virtual ~Link() = default;
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
    Link(Link&&) = delete;
    Link& operator=(Link&&) = delete;

    /// Sends one line; false when it could not be sent.
    virtual bool send(const nlohmann::json& line) = 0;
};

/// A `tools` line, read: the device, the folder it granted, its definitions
/// that 60a's `validate` takes, and why each other one was set aside.
struct Declaration {
    std::string device{};
    std::string grant{};
    std::vector<agent::ToolDefinition> tools{};
    /// One sentence per definition set aside, naming it.
    std::vector<std::string> refused{};
    /// The line withdrew the device's tools: an empty list. `disconnected`
    /// says the relay sent it because the device's connection dropped.
    bool withdrawn = false;
    bool disconnected = false;
};

/// Reads a `tools` line. `fallback_device` names the device when the line
/// names none -- a local driver's, over stdio.
[[nodiscard]] Declaration parse_declaration(const nlohmann::json& line,
                                            std::string_view fallback_device = "local");

struct RemoteOptions {
    /// The most of a result kept on arrival, past which it is cut and says
    /// so: the device bounds it before it sends, and this side checks again.
    std::size_t read_limit = std::size_t{64} * 1024;
    /// How often a call waiting on its device looks at the turn's token.
    std::chrono::milliseconds poll{50};
    /// A device's progress line for a call, said on the turn's thread.
    std::function<void(std::string_view device, std::string_view text)> on_progress{};
    /// A line for the operational log: a late or stray result dropped. Never
    /// a result's content.
    std::function<void(std::string_view)> on_log{};
};

struct ChannelState;

/// Registers `declared` -- one device's definitions, already validated --
/// into `registry` as device-gated tools named `device__<device>__<tool>`,
/// each run sent over `channel`'s link. Returns a sentence for each one set
/// aside because its name is taken. What `RemoteDevices::apply` calls.
[[nodiscard]] std::vector<std::string> register_device_tools(
    agent::ToolRegistry& registry, const std::string& device, const std::string& grant,
    const std::vector<agent::ToolDefinition>& declared,
    const std::shared_ptr<ChannelState>& channel);

/// Every device connected to one session, and its calls in flight.
class RemoteDevices {
public:
    explicit RemoteDevices(Link& link, RemoteOptions options = {});
    ~RemoteDevices();

    RemoteDevices(const RemoteDevices&) = delete;
    RemoteDevices& operator=(const RemoteDevices&) = delete;
    RemoteDevices(RemoteDevices&&) = delete;
    RemoteDevices& operator=(RemoteDevices&&) = delete;

    /// A `tools` line, from any thread: a device's set declared for the next
    /// turn, or -- an empty list -- withdrawn now, its call in flight failed.
    void declare(const nlohmann::json& line);

    /// A `tool_progress` or `tool_result` line, from any thread. A result for
    /// no call waiting -- late, after its call failed, or another device's --
    /// is dropped and logged.
    void deliver(const nlohmann::json& line);

    /// The turn a call is part of: its token cancelled sends the device
    /// `tool_cancel` and ends the call.
    void set_turn(harness::CancellationToken turn);

    /// Before a turn, on its thread: the declarations and withdrawals since
    /// the last, applied to `registry` -- a device's tools in, a withdrawn
    /// one's out -- and the registry's environment note told where each
    /// device's tools act. `changed` says the registry moved; `notes` are the
    /// lines a driver is told (a definition set aside, a device's tools in or
    /// out).
    struct Applied {
        bool changed = false;
        std::vector<std::string> notes{};
    };

    Applied apply(agent::ToolRegistry& registry);

private:
    std::shared_ptr<ChannelState> state_;
};

}  // namespace apogee::devicetools
