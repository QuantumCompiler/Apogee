#pragma once

#include <nlohmann/json_fwd.hpp>

#include <optional>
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

/// A member's limit on metered calls (63c): one, across every metered
/// backend they are granted, in tokens (prompt plus completion) or estimated
/// cost, per day, week (from Monday) or month on the server's calendar.
struct AllowanceLimit {
    /// `tokens` or `cost`.
    std::string unit{};
    /// Tokens, or an amount in `usage.currency`; more than 0.
    double amount = 0.0;
    /// `day`, `week` or `month`.
    std::string period{};

    friend bool operator==(const AllowanceLimit&, const AllowanceLimit&) = default;
};

/// What a member may spend and where their tools work (63c), beside the
/// access: never a key, only backend names.
struct Allowance {
    /// The metered backends granted, by name -- the household cloud key is
    /// whichever key the resolver finds for each entry.
    std::vector<std::string> cloud{};
    /// Required with any `cloud` grant.
    std::optional<AllowanceLimit> limit{};
    /// Where the person's served file tools, git walk and shell work; empty
    /// is their default, `people/<id>/files/`.
    std::string files_root{};

    friend bool operator==(const Allowance&, const Allowance&) = default;
};

/// `{"backends": [...], "collections": [...], "tools": [...], "commands":
/// [...], "tasks": [...]}`, every part present.
[[nodiscard]] nlohmann::json app_scope_to_json(const AppScope& scope);

/// Read leniently: a part that is missing or not an array of strings is
/// empty, and an entry that is not a string is skipped. Never throws.
[[nodiscard]] AppScope app_scope_from_json(const nlohmann::json& json);

}  // namespace apogee::secrets
