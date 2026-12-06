#pragma once

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <string_view>
#include <vector>

/// An app's scope (59f): what a paired app may use on the server, as the
/// person approved it at pairing. Plain data, held with the registry row it
/// belongs to; what each part *means* -- the config narrowed to it, the
/// tools it offers, the commands and tasks it admits -- is decided once, by
/// `business/scope`, which every door calls.
///
/// A scope names things, never a key: nothing in it is a secret, so its view
/// may travel anywhere a device's view does.
namespace apogee::secrets {

/// The kind a registry row carries when it is an app.
inline constexpr std::string_view kAppKind = "app";

struct AppScope {
    /// Backend keys, written out by name (never "whatever the default is").
    std::vector<std::string> backends{};
    /// Collection names; one may not exist yet.
    std::vector<std::string> collections{};
    /// Tool permission classes: `read`, `edit`, `write`, `outbound`, `listed`,
    /// and `client` -- an app offering its own tools (60c).
    std::vector<std::string> tools{};
    /// Command families, as word prefixes: `models list`, `embed ingest`.
    std::vector<std::string> commands{};
    /// Kinds of task: `goal`, `recipe:NAME`, `agent:NAME`.
    std::vector<std::string> tasks{};

    friend bool operator==(const AppScope&, const AppScope&) = default;
};

/// `{"backends": [...], "collections": [...], "tools": [...], "commands":
/// [...], "tasks": [...]}`, every part present.
[[nodiscard]] nlohmann::json app_scope_to_json(const AppScope& scope);

/// Read leniently: a part that is missing or not an array of strings is
/// empty, and an entry that is not a string is skipped. Never throws.
[[nodiscard]] AppScope app_scope_from_json(const nlohmann::json& json);

}  // namespace apogee::secrets
