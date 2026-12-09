#include "operations/serve_settings.h"

#include <utility>

namespace apogee::operations {
namespace {

using harness::ServeDefaults;

/// The flag that replaces `key` for one run; empty for `serve` itself.
std::string_view flag_of(std::string_view key) {
    if (key == "serve.bind") {
        return "--bind";
    }
    if (key == "serve.port") {
        return "--port";
    }
    if (key == "serve.allow_remote") {
        return "--allow-remote";
    }
    if (key == "serve.tls") {
        return "--tls";
    }
    if (key == "serve.tls_cert") {
        return "--tls-cert";
    }
    if (key == "serve.tls_key") {
        return "--tls-key";
    }
    if (key == "serve.devices_only") {
        return "--devices-only";
    }
    if (key == "serve.openai_door") {
        return "--openai-door";
    }
    if (key == "serve.tools") {
        return "--tools";
    }
    if (key == "serve.session_ttl") {
        return "--session-ttl";
    }
    return {};
}

/// Whether a flag given this run replaces `key`.
bool replaced(std::string_view key, const ServeOverrides& o) {
    if (key == "serve.bind") {
        return o.bind.has_value();
    }
    if (key == "serve.port") {
        return o.port.has_value();
    }
    if (key == "serve.allow_remote") {
        return o.allow_remote.has_value();
    }
    if (key == "serve.tls") {
        return o.tls.has_value();
    }
    if (key == "serve.tls_cert") {
        return o.tls_cert.has_value();
    }
    if (key == "serve.tls_key") {
        return o.tls_key.has_value();
    }
    if (key == "serve.devices_only") {
        return o.devices_only.has_value();
    }
    if (key == "serve.openai_door") {
        return o.openai_door.has_value();
    }
    if (key == "serve.tools") {
        return o.tools.has_value();
    }
    if (key == "serve.session_ttl") {
        return o.session_ttl.has_value();
    }
    return false;
}

template <typename T, typename D>
Setting<T> pick(const std::optional<T>& flag, const std::optional<T>& config, D fallback) {
    if (flag.has_value()) {
        return {.value = *flag, .source = SettingSource::Flag};
    }
    if (config.has_value()) {
        return {.value = *config, .source = SettingSource::Config};
    }
    return {.value = T(fallback), .source = SettingSource::Default};
}

/// A certificate path: written means the config, empty the default (none).
Setting<std::string> pick_path(const std::optional<std::string>& flag, const std::string& config) {
    if (flag.has_value()) {
        return {.value = *flag, .source = SettingSource::Flag};
    }
    if (!config.empty()) {
        return {.value = config, .source = SettingSource::Config};
    }
    return {};
}

}  // namespace

std::string_view to_string(SettingSource source) noexcept {
    switch (source) {
        case SettingSource::Config:
            return "config";
        case SettingSource::Flag:
            return "flag";
        case SettingSource::Default:
            break;
    }
    return "default";
}

ServeSettings resolve_serve_settings(const harness::ServeConfig& config,
                                     const ServeOverrides& overrides,
                                     const std::filesystem::path& config_file) {
    ServeSettings out;
    out.bind = pick(overrides.bind, config.bind, ServeDefaults::bind);
    out.port = pick(overrides.port, config.port, ServeDefaults::port);
    out.allow_remote =
        pick(overrides.allow_remote, config.allow_remote, ServeDefaults::allow_remote);
    out.tls = pick(overrides.tls, config.tls, ServeDefaults::tls);
    out.tls_cert = pick_path(overrides.tls_cert, config.tls_cert);
    out.tls_key = pick_path(overrides.tls_key, config.tls_key);
    out.devices_only =
        pick(overrides.devices_only, config.devices_only, ServeDefaults::devices_only);
    out.openai_door = pick(overrides.openai_door, config.openai_door, ServeDefaults::openai_door);
    out.tools = pick(overrides.tools, config.tools, ServeDefaults::tools);
    out.session_ttl = pick(overrides.session_ttl, config.session_ttl, ServeDefaults::session_ttl);

    const std::string file = config_file.string();
    for (const harness::ServeProblem& problem : config.problems) {
        const std::string where = problem.key + " in " + file + ": " + problem.message;
        if (problem.unknown) {
            out.warnings.push_back(where + " -- ignored");
        } else if (replaced(problem.key, overrides)) {
            out.warnings.push_back(where + " -- " + std::string{flag_of(problem.key)} +
                                   " replaces it for this run");
        } else {
            const std::string_view flag = flag_of(problem.key);
            out.refusals.push_back(
                where + (flag.empty()
                             ? std::string{}
                             : " -- set it right, or pass " + std::string{flag} + " for this run"));
        }
    }
    return out;
}

nlohmann::json serve_values_json(const ServeSettings& s) {
    const auto path = [](const Setting<std::string>& setting) {
        return setting.value.empty() ? nlohmann::json() : nlohmann::json(setting.value);
    };
    nlohmann::json out = nlohmann::json::object();
    out["bind"] = s.bind.value;
    out["port"] = s.port.value;
    out["allow_remote"] = s.allow_remote.value;
    out["tls"] = s.tls.value;
    out["tls_cert"] = path(s.tls_cert);
    out["tls_key"] = path(s.tls_key);
    out["devices_only"] = s.devices_only.value;
    out["openai_door"] = s.openai_door.value;
    out["tools"] = s.tools.value;
    out["session_ttl"] = s.session_ttl.value;
    return out;
}

nlohmann::json serve_sources_json(const ServeSettings& s) {
    nlohmann::json out = nlohmann::json::object();
    out["bind"] = to_string(s.bind.source);
    out["port"] = to_string(s.port.source);
    out["allow_remote"] = to_string(s.allow_remote.source);
    out["tls"] = to_string(s.tls.source);
    out["tls_cert"] = to_string(s.tls_cert.source);
    out["tls_key"] = to_string(s.tls_key.source);
    out["devices_only"] = to_string(s.devices_only.source);
    out["openai_door"] = to_string(s.openai_door.source);
    out["tools"] = to_string(s.tools.source);
    out["session_ttl"] = to_string(s.session_ttl.source);
    return out;
}

std::vector<std::string> from_config(const ServeSettings& s) {
    std::vector<std::string> out;
    const auto text = [&](std::string_view name, const Setting<std::string>& setting) {
        if (setting.source == SettingSource::Config) {
            out.push_back(std::string{name} + " " + setting.value);
        }
    };
    const auto whole = [&](std::string_view name, const Setting<int>& setting) {
        if (setting.source == SettingSource::Config) {
            out.push_back(std::string{name} + " " + std::to_string(setting.value));
        }
    };
    const auto flag = [&](std::string_view name, const Setting<bool>& setting) {
        if (setting.source == SettingSource::Config) {
            out.push_back((setting.value ? "" : "no ") + std::string{name});
        }
    };
    text("bind", s.bind);
    whole("port", s.port);
    flag("allow_remote", s.allow_remote);
    text("tls", s.tls);
    text("tls_cert", s.tls_cert);
    text("tls_key", s.tls_key);
    flag("devices_only", s.devices_only);
    flag("openai_door", s.openai_door);
    flag("tools", s.tools);
    whole("session_ttl", s.session_ttl);
    return out;
}

std::string serve_exposure(std::string_view key, std::string_view value, bool value_is_loopback) {
    if (key == "serve.allow_remote" && value == "true") {
        return "serve may bind a non-loopback host, and answers whatever Host a reverse proxy "
               "forwards: the inference plane is unauthenticated, so put it behind your own "
               "access control (or serve.devices_only)";
    }
    if (key == "serve.bind" && !value.empty() && !value_is_loopback) {
        return "serve listens on " + std::string{value} +
               ", reachable from the network: the inference plane is unauthenticated, so it "
               "needs serve.allow_remote true and your own access control (or "
               "serve.devices_only)";
    }
    if (key == "serve.tls" && value == "off") {
        return "serve speaks plain HTTP on any bind: off loopback the harness plane is not "
               "mounted, and the inference plane's traffic crosses the network unencrypted";
    }
    if (key == "serve.devices_only" && value == "false") {
        return "serve's inference plane admits any client of the port, not paired devices alone";
    }
    if (key == "serve.openai_door" && value == "true") {
        return "serve mounts the OpenAI-compatible routes, which any client of the port may call";
    }
    return {};
}

}  // namespace apogee::operations
