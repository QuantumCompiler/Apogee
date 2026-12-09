#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

/// What a scoped child is held to -- and, since 62f, who it runs for: the
/// caller's kind and the door it came through, so the child's own acts are
/// audited as that caller's. A device's child gets a file too, with no
/// scope (`kind` `device`, `app` empty): it is held to nothing, and named.
struct ScopeGrant {
    std::string app{};
    std::string device{};
    secrets::AppScope scope{};
    /// `app` or `device` (62f).
    std::string kind = "app";
    /// The door the child serves: `command` (59d) or `harness` (59b).
    std::string door = "command";
    /// The app's stable id and former names (62h), so a task it starts is
    /// recorded as `app:<id>`, and one recorded by an older name is still its.
    std::string id{};
    std::vector<std::string> aliases{};
    /// The caller's person (63a): a member's id, or empty for the owner's.
    std::string person{};
    /// A member's device is held to `scope` -- their access -- as an app is
    /// to its own; an owner's device is held to nothing.
    bool held = false;
    /// False for a Limited guest: the child keeps nothing of theirs.
    bool keeps = true;
    /// A member's name and allowance (63c): the child's own model calls --
    /// `embed ingest`, `graph build` -- are metered against it, as `serve`'s
    /// are. Null for the owner's caller and an app nobody holds.
    std::string person_name{};
    std::optional<secrets::Allowance> allowance{};

    [[nodiscard]] bool is_app() const noexcept {
        return kind == "app";
    }

    /// Whether the child is held to `scope`: an app's, or a member's device's.
    [[nodiscard]] bool is_held() const noexcept {
        return is_app() || held;
    }
};

/// The grant's app as a registry row would name it (62h): its name, id and
/// former names -- what `secrets::record_owner` and `owns_record` read.
[[nodiscard]] secrets::DeviceView grant_row(const ScopeGrant& grant);

/// The grant of a paired app's view, or a device's caller file (62f): an
/// app's name, device and scope, or a device's name with no scope.
[[nodiscard]] ScopeGrant grant_of(const secrets::DeviceView& caller,
                                  std::string_view door = "command");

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
