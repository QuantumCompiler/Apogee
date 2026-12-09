#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "httpserver/command_door.h"
#include "httpserver/http_types.h"
#include "operations/capabilities.h"
#include "secrets/devices.h"

/// `GET /v1/harness/capabilities` (59g): the capability document for the
/// paired caller on the harness plane, behind 59a's device gate.
///
/// Served from `serve`'s own Harness, config and served set, and computed per
/// request: the gate reads the registry fresh, so a scope narrowed or widened
/// since (59f) shows at the next request, and a revoked app is `401` before
/// the route runs. A device keeps the whole harness; an app's document is
/// narrowed to its scope by the one core (`operations/capabilities`). The
/// tools are the ones serve's loop offers (none without `--tools`), an app's
/// narrowed by its classes; the families are the command door's rows as the
/// caller sees them (`CommandDoor::commands_for`), none where no door is
/// served.
namespace apogee::httpserver {

class SnapshotHolder;

/// A folder a tool's description may name, and the placeholder said in its
/// place: the document carries no path into the machine.
struct NamedFolder {
    std::filesystem::path path{};
    std::string placeholder{};
};

struct CapabilityRouteOptions {
    const harness::Config* config = nullptr;
    const harness::Harness* harness = nullptr;
    /// The OpenAI door's served backends, and where a request naming none lands.
    std::vector<std::string> served{};
    std::string default_backend{};
    /// The registry serve's loop offers; null offers none.
    const agent::ToolRegistry* tools = nullptr;
    /// The command door, or null where none is served.
    const CommandDoor* door = nullptr;
    /// This binary's version.
    std::string version{};
    /// The folders a tool's description may name (`tool_folders`).
    std::vector<NamedFolder> folders{};
    /// Set, the document reads the running server's current snapshot (62b)
    /// -- its config, Harness, served set, default and tools -- in place of
    /// the five above, and the folders from its config under `working`, so
    /// a reload changes what the next caller is told. Non-owning.
    const SnapshotHolder* snapshots = nullptr;
    std::filesystem::path working{};
};

class CapabilityRoute {
public:
    explicit CapabilityRoute(CapabilityRouteOptions options);

    /// The document for `caller`, as the gate admitted it.
    [[nodiscard]] HttpResponse read(const secrets::DeviceView& caller) const;

private:
    CapabilityRouteOptions options_;
};

/// The folders the native tools name in their descriptions: the data
/// directory (`<data directory>`), and the folder the tools act in
/// (`<working folder>`) -- `tools.fs_root` when set, else `working`.
[[nodiscard]] std::vector<NamedFolder> tool_folders(const harness::Config& config,
                                                    const std::filesystem::path& working);

/// The tools in `registry`, as the capability document lists them: name,
/// description, the arguments' schema, and whether no gate is asked. Each of
/// `folders` a description names is said as its placeholder.
[[nodiscard]] std::vector<operations::CapabilityTool> capability_tools(
    const agent::ToolRegistry& registry, const std::vector<NamedFolder>& folders = {});

/// The leaves a caller may run among the command door's `rows` (`{words,
/// door}`): every row not refused, hidden plumbing (`__…`) aside.
[[nodiscard]] std::vector<std::string> capability_leaves(const nlohmann::json& rows);

}  // namespace apogee::httpserver
