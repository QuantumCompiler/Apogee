#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"

/// Device tools, the device's side (60b): the device core that offers a
/// folder the person granted -- its files, its shell, its git -- to the
/// server session it drives, every call decided by this device's own gate.
///
/// **The CLI's own tools, run by the CLI.** The host registers the native
/// file, shell and git toolsets (`tools/toolsets`) rooted at the grant, less
/// this device's `tools.disabled`, and nothing else: notes, retrieval, the
/// graph and the web stay the server's. Each request is run through
/// `agent::dispatch` with this device's checker and confirm -- its
/// `permissions:`, its mode, its person -- so `always` lands in this
/// device's config and nowhere else. The Mac app drives the host (GUI 7b)
/// rather than reimplementing a tool.
///
/// The host opens nothing: it reads requests and writes results as lines,
/// and the door that carries them is its caller's (`cli/device_tools_cmd`).
namespace apogee::devicetools {

/// Why `grant` cannot be offered, or empty, with `canonical` its canonical
/// path: a folder that does not exist, the file-system root, the home folder
/// (`home`), or a folder that holds this device's Apogee root (`apogee_root`)
/// or sits inside it -- where its `secrets/` are.
[[nodiscard]] std::string grant_refusal(const std::filesystem::path& grant,
                                        const std::filesystem::path& apogee_root,
                                        const std::filesystem::path& home,
                                        std::filesystem::path& canonical);

struct HostOptions {
    /// The granted folder, canonical (`grant_refusal` passed it).
    std::filesystem::path grant{};
    /// This device's `tools.disabled`: toolsets it never offers.
    std::vector<std::string> disabled{};
    std::chrono::milliseconds shell_timeout{30000};
    /// The most of a result sent, past which it is cut and says so.
    std::size_t read_limit = std::size_t{64} * 1024;
};

class Host {
public:
    explicit Host(HostOptions options);

    /// The tools offered: the file, shell and git toolsets under the grant,
    /// less the disabled ones.
    [[nodiscard]] const agent::ToolRegistry& registry() const noexcept {
        return registry_;
    }

    /// The `tools` line: every offered tool's definition and the grant's
    /// folder -- never a credential, a key or anything of `secrets/`.
    /// `device` names the device when set; over the network the relay names
    /// it, whatever the line says.
    [[nodiscard]] nlohmann::json declaration(std::string_view device = {}) const;

    /// One `tool_request` run through this device's own gate (`context`):
    /// the `tool_result` line, its content cut at `read_limit`.
    [[nodiscard]] nlohmann::json run(const nlohmann::json& request,
                                     const agent::DispatchContext& context) const;

private:
    HostOptions options_;
    agent::ToolRegistry registry_;
};

}  // namespace apogee::devicetools
