#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "secrets/app_scope.h"
#include "secrets/devices.h"

/// How an app's scope reaches a child of `serve` (59f): a command door
/// child, or a network session's, started on an app's behalf.
///
/// `serve` writes the grant -- the app's name, its device and its scope --
/// to a file owner-only (`0600`, in a `0700` folder of its own) before the
/// child starts, hands the child its path on the hidden root flag
/// `--scope-file`, and removes it once the child has gone, as ACP hands MCP
/// `env` to its child (56b): never on argv itself, never in the child's
/// environment. The child's root reads it once and holds every verb to it
/// (`cli/app_view`). A scope names things, never a key, so the file holds
/// nothing secret; it is private so that no other local user can learn what
/// an app may do, or change it under the child.
namespace apogee::httpserver {

/// The hidden root flag a scoped child is started with.
inline constexpr std::string_view kScopeFileFlag = "--scope-file";

/// What a scoped child is held to.
struct ScopeGrant {
    std::string app{};
    std::string device{};
    secrets::AppScope scope{};
};

/// The grant of a paired app's view.
[[nodiscard]] ScopeGrant grant_of(const secrets::DeviceView& app);

/// A written grant, removed (with its folder) when this goes.
class ScopeFile {
public:
    /// Writes `grant` under `parent` (empty: the temporary folder), or
    /// returns null with `error` saying why, nothing left behind.
    [[nodiscard]] static std::unique_ptr<ScopeFile> write(const ScopeGrant& grant,
                                                          const std::filesystem::path& parent,
                                                          std::string& error);

    /// Owns the file at `path`, removing it and its folder when it goes.
    explicit ScopeFile(std::filesystem::path path) : path_{std::move(path)} {}

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

    ScopeFile(const ScopeFile&) = delete;
    ScopeFile& operator=(const ScopeFile&) = delete;
    ScopeFile(ScopeFile&&) = delete;
    ScopeFile& operator=(ScopeFile&&) = delete;
    ~ScopeFile();

private:
    std::filesystem::path path_;
};

/// The grant at `path`, or nullopt with `error` saying why.
[[nodiscard]] std::optional<ScopeGrant> read_scope_file(const std::filesystem::path& path,
                                                        std::string& error);

}  // namespace apogee::httpserver
