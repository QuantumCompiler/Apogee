#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/config.h"

namespace apogee::operations {

/// Where one of `serve`'s settings came from (62c).
enum class SettingSource : std::uint8_t {
    /// The built-in default: the file leaves the key out.
    Default,
    /// The config's `serve.<key>`.
    Config,
    /// A flag on `serve`'s command line, for this run.
    Flag,
};

/// `default`, `config` or `flag`.
[[nodiscard]] std::string_view to_string(SettingSource source) noexcept;

/// One setting's effective value and its source.
template <typename T>
struct Setting {
    T value{};
    SettingSource source = SettingSource::Default;
};

/// The flags given on `serve`'s command line (62c): each unset when the flag
/// was not given, so an absent flag falls through to the config and a given
/// one -- `--no-tools` included -- wins.
struct ServeOverrides {
    std::optional<std::string> bind{};
    std::optional<int> port{};
    std::optional<bool> allow_remote{};
    std::optional<std::string> tls{};
    std::optional<std::string> tls_cert{};
    std::optional<std::string> tls_key{};
    std::optional<bool> devices_only{};
    std::optional<bool> openai_door{};
    std::optional<bool> tools{};
    std::optional<int> session_ttl{};
};

/// How clients connect to a `serve`, resolved field by field (62c): what
/// `serve` binds and mounts, what its runtime record carries, and what
/// `config get serve` reports, from one function.
struct ServeSettings {
    Setting<std::string> bind{};
    Setting<int> port{};
    Setting<bool> allow_remote{};
    Setting<std::string> tls{};
    /// Unset (empty) means the self-signed identity.
    Setting<std::string> tls_cert{};
    Setting<std::string> tls_key{};
    Setting<bool> devices_only{};
    Setting<bool> openai_door{};
    Setting<bool> tools{};
    Setting<int> session_ttl{};
    /// Why `serve` may not start on these settings, each naming the key and
    /// the file: a value the file holds that its key does not take, unless a
    /// flag replaces it for this run.
    std::vector<std::string> refusals{};
    /// What `serve` says and starts anyway: a key the section does not have,
    /// and a bad value a flag replaces.
    std::vector<std::string> warnings{};
};

/// Resolves `serve`'s settings: **a flag, then the config, then the
/// built-in default**, field by field -- the `choose_rag_collection` rule,
/// one function every reader calls. `config_file` names the file in a
/// refusal. A non-loopback bind without `allow_remote` is not refused here:
/// the bind policy is the listener's (`httpserver::bind_refusal`), told
/// where the bind came from.
[[nodiscard]] ServeSettings resolve_serve_settings(const harness::ServeConfig& config,
                                                   const ServeOverrides& overrides,
                                                   const std::filesystem::path& config_file);

/// `{"bind": "127.0.0.1", "port": 8080, ...}`: each key's value, JSON-typed,
/// in `harness::serve_keys()`'s order; an unset certificate path `null`.
[[nodiscard]] nlohmann::json serve_values_json(const ServeSettings& settings);

/// `{"bind": "default", "port": "config", ...}`: each key's source.
[[nodiscard]] nlohmann::json serve_sources_json(const ServeSettings& settings);

/// The values the config supplied, as `serve`'s start note names them:
/// `bind 0.0.0.0`, `allow_remote`, `session_ttl 5` (a boolean by its name
/// when true, `no tools` when false). Empty when the config supplied none.
[[nodiscard]] std::vector<std::string> from_config(const ServeSettings& settings);

/// What setting `key` to `value` opens up (62c), or empty when it opens
/// nothing: `allow_remote` true, a non-loopback `bind` (`value_is_loopback`
/// says, from the listener's own predicate), `tls` off, `devices_only`
/// false, `openai_door` true. A write that widens exposure is accepted over
/// the admin twin from the server's own machine alone, and `config set`
/// says it.
[[nodiscard]] std::string serve_exposure(std::string_view key, std::string_view value,
                                         bool value_is_loopback);

}  // namespace apogee::operations
