#include "contracts/config_diff.h"

#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "contracts/types.h"

namespace apogee::harness {
namespace {

template <typename T>
nlohmann::json optional_json(const std::optional<T>& value) {
    return value.has_value() ? nlohmann::json(*value) : nlohmann::json();
}

nlohmann::json text_json(const std::string& value) {
    return value.empty() ? nlohmann::json() : nlohmann::json(value);
}

nlohmann::json list_json(const std::vector<std::string>& values) {
    return values.empty() ? nlohmann::json() : nlohmann::json(values);
}

/// Every field of an entry a provider is built from but its key, by the
/// name the file spells it, null where unset. The key is compared apart, and
/// never written into anything this returns.
nlohmann::json backend_fields(const BackendConfig& backend) {
    nlohmann::json adapters;
    for (const AdapterConfig& adapter : backend.adapters) {
        adapters.push_back({{"path", adapter.path},
                            {"scale", adapter.scale},
                            {"base_sha256", adapter.base_sha256}});
    }
    return nlohmann::json{
        {"type", std::string{to_string(backend.type)}},
        {"model", text_json(backend.model)},
        {"model_path", text_json(backend.model_path)},
        {"embedding_model", text_json(backend.embedding_model)},
        {"mmproj_path", text_json(backend.mmproj_path)},
        {"system_prompt", text_json(backend.system_prompt)},
        {"context_size", optional_json(backend.context_size)},
        {"cache_type", backend.cache_type.has_value()
                           ? nlohmann::json(std::string{to_string(*backend.cache_type)})
                           : nlohmann::json()},
        {"max_tokens", optional_json(backend.max_tokens)},
        {"temperature", optional_json(backend.temperature)},
        {"top_p", optional_json(backend.top_p)},
        {"top_k", optional_json(backend.top_k)},
        {"min_p", optional_json(backend.min_p)},
        {"repeat_penalty", optional_json(backend.repeat_penalty)},
        {"presence_penalty", optional_json(backend.presence_penalty)},
        {"seed", optional_json(backend.seed)},
        {"thinking", backend.thinking.has_value()
                         ? nlohmann::json(std::string{to_string(*backend.thinking)})
                         : nlohmann::json()},
        {"thinking_budget", optional_json(backend.thinking_budget)},
        {"binary", text_json(backend.binary)},
        {"host", text_json(backend.host)},
        {"mode", text_json(backend.mode)},
        {"idle_unload_seconds", optional_json(backend.idle_unload_seconds)},
        {"server_tools", list_json(backend.server_tools)},
        {"mcp_serve", list_json(backend.mcp_serve)},
        {"adapters", std::move(adapters)},
        {"draft", text_json(backend.draft)},
        {"draft_block_size", optional_json(backend.draft_block_size)},
        {"price", backend.price.has_value()
                      ? nlohmann::json{{"input_per_million", backend.price->input_per_million},
                                       {"output_per_million", backend.price->output_per_million}}
                      : nlohmann::json()}};
}

/// An entry as a change names it whole: its type and what it runs.
nlohmann::json backend_brief(const BackendConfig& backend) {
    nlohmann::json out{{"type", std::string{to_string(backend.type)}}};
    if (!backend.model.empty()) {
        out["model"] = backend.model;
    }
    if (!backend.model_path.empty()) {
        out["model_path"] = backend.model_path;
    }
    return out;
}

/// An MCP server entry without its environment's values: how many there are.
nlohmann::json mcp_brief(const McpServerConfig& server) {
    return nlohmann::json{{"command", server.command},
                          {"args", server.args},
                          {"enabled", server.enabled},
                          {"env_set", server.env.size()}};
}

nlohmann::json suite_brief(const SuiteConfig& suite) {
    nlohmann::json members = nlohmann::json::object();
    for (const auto& [role, member] : suite.members) {
        members[role] = member.backend;
    }
    return nlohmann::json{{"members", std::move(members)}};
}

nlohmann::json search_json(const SearchConfig& search) {
    if (!search.configured()) {
        return nlohmann::json();
    }
    return nlohmann::json{
        {"provider", search.provider}, {"url", search.url}, {"results", search.results}};
}

/// Each name either map holds, once, in the first map's order then the
/// second's new ones.
template <typename Map>
std::vector<std::string> union_keys(const Map& lhs, const Map& rhs) {
    std::vector<std::string> keys;
    for (const auto& [name, unused] : lhs) {
        keys.push_back(name);
    }
    for (const auto& [name, unused] : rhs) {
        if (!lhs.contains(name)) {
            keys.push_back(name);
        }
    }
    return keys;
}

void add(std::vector<FieldChange>& out, std::string field, nlohmann::json from, nlohmann::json to) {
    if (from != to) {
        out.push_back(
            FieldChange{.field = std::move(field), .from = std::move(from), .to = std::move(to)});
    }
}

void diff_backends(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    for (const std::string& name : union_keys(served.backends, file.backends)) {
        const BackendConfig* before = served.find_backend(name);
        const BackendConfig* after = file.find_backend(name);
        if (before == nullptr || after == nullptr) {
            out.push_back(
                FieldChange{.field = "backends." + name,
                            .from = before != nullptr ? backend_brief(*before) : nlohmann::json(),
                            .to = after != nullptr ? backend_brief(*after) : nlohmann::json()});
            continue;
        }
        const nlohmann::json from = backend_fields(*before);
        const nlohmann::json to = backend_fields(*after);
        for (const auto& [key, value] : from.items()) {
            add(out, "backends." + name + "." + key, value, to.at(key));
        }
        if (before->api_key != after->api_key) {
            out.push_back(FieldChange{.field = "backends." + name + ".api_key", .redacted = true});
        }
    }
}

void diff_models(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    const std::pair<const char*, std::string ModelsConfig::*> pointers[] = {
        {"default", &ModelsConfig::default_backend},
        {"default_embedding", &ModelsConfig::default_embedding},
        {"default_extraction", &ModelsConfig::default_extraction},
        {"default_vision", &ModelsConfig::default_vision},
        {"default_transcription", &ModelsConfig::default_transcription},
        {"default_utility", &ModelsConfig::default_utility},
        {"default_suite", &ModelsConfig::default_suite},
        {"default_video", &ModelsConfig::default_video}};
    for (const auto& [key, member] : pointers) {
        add(out, std::string{"models."} + key, text_json(served.models.*member),
            text_json(file.models.*member));
    }
}

void diff_suites(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    for (const std::string& name : union_keys(served.suites, file.suites)) {
        const auto before = served.suites.find(name);
        const auto after = file.suites.find(name);
        const bool had = before != served.suites.end();
        const bool has = after != file.suites.end();
        if (had && has && before->second == after->second) {
            continue;
        }
        out.push_back(FieldChange{.field = "suites." + name,
                                  .from = had ? suite_brief(before->second) : nlohmann::json(),
                                  .to = has ? suite_brief(after->second) : nlohmann::json()});
    }
}

void diff_permissions(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    std::set<std::string, std::less<>> tools;
    for (const auto& [tool, unused] : served.permissions.levels) {
        tools.insert(tool);
    }
    for (const auto& [tool, unused] : file.permissions.levels) {
        tools.insert(tool);
    }
    const auto level = [](const PermissionsConfig& permissions, const std::string& tool) {
        return permissions.levels.contains(tool)
                   ? nlohmann::json(std::string{to_string(permissions.level(tool))})
                   : nlohmann::json();
    };
    for (const std::string& tool : tools) {
        add(out, "permissions." + tool, level(served.permissions, tool),
            level(file.permissions, tool));
    }
}

void diff_tools(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    add(out, "tools.allowed_hosts", list_json(served.tools.allowed_hosts),
        list_json(file.tools.allowed_hosts));
    add(out, "tools.fs_root", text_json(served.tools.fs_root), text_json(file.tools.fs_root));
    add(out, "tools.disabled", list_json(served.tools.disabled), list_json(file.tools.disabled));
    add(out, "tools.search", search_json(served.tools.search), search_json(file.tools.search));
}

void diff_mcp(const Config& served, const Config& file, std::vector<FieldChange>& out) {
    for (const std::string& name : union_keys(served.mcp_servers, file.mcp_servers)) {
        const auto before = served.mcp_servers.find(name);
        const auto after = file.mcp_servers.find(name);
        const bool had = before != served.mcp_servers.end();
        const bool has = after != file.mcp_servers.end();
        if (had && has && same_mcp_server(before->second, after->second)) {
            continue;
        }
        out.push_back(
            FieldChange{.field = "mcp_servers." + name,
                        .from = had ? mcp_brief(before->second) : nlohmann::json(),
                        .to = has ? mcp_brief(after->second) : nlohmann::json(),
                        .redacted = had && has && before->second.env != after->second.env});
    }
}

/// `serve:` (62c), each key as it takes effect -- unset read as its
/// default -- so writing a default where nothing was written changes
/// nothing. The certificate paths compare as written (59a).
void diff_serve(const ServeConfig& served, const ServeConfig& file, std::vector<FieldChange>& out) {
    using D = ServeDefaults;
    add(out, "serve.bind", nlohmann::json(served.bind.value_or(std::string{D::bind})),
        nlohmann::json(file.bind.value_or(std::string{D::bind})));
    add(out, "serve.port", nlohmann::json(served.port.value_or(D::port)),
        nlohmann::json(file.port.value_or(D::port)));
    add(out, "serve.allow_remote", nlohmann::json(served.allow_remote.value_or(D::allow_remote)),
        nlohmann::json(file.allow_remote.value_or(D::allow_remote)));
    add(out, "serve.tls", nlohmann::json(served.tls.value_or(std::string{D::tls})),
        nlohmann::json(file.tls.value_or(std::string{D::tls})));
    add(out, "serve.tls_cert", text_json(served.tls_cert), text_json(file.tls_cert));
    add(out, "serve.tls_key", text_json(served.tls_key), text_json(file.tls_key));
    add(out, "serve.devices_only", nlohmann::json(served.devices_only.value_or(D::devices_only)),
        nlohmann::json(file.devices_only.value_or(D::devices_only)));
    add(out, "serve.openai_door", nlohmann::json(served.openai_door.value_or(D::openai_door)),
        nlohmann::json(file.openai_door.value_or(D::openai_door)));
    add(out, "serve.tools", nlohmann::json(served.tools.value_or(D::tools)),
        nlohmann::json(file.tools.value_or(D::tools)));
    add(out, "serve.session_ttl", nlohmann::json(served.session_ttl.value_or(D::session_ttl)),
        nlohmann::json(file.session_ttl.value_or(D::session_ttl)));
}

}  // namespace

bool same_backend(const BackendConfig& lhs, const BackendConfig& rhs) {
    return lhs.api_key == rhs.api_key && backend_fields(lhs) == backend_fields(rhs);
}

bool same_mcp_server(const McpServerConfig& lhs, const McpServerConfig& rhs) {
    return lhs.command == rhs.command && lhs.args == rhs.args && lhs.env == rhs.env &&
           lhs.enabled == rhs.enabled;
}

std::vector<FieldChange> diff_configs(const Config& served, const Config& file) {
    std::vector<FieldChange> out;
    diff_backends(served, file, out);
    diff_models(served, file, out);
    diff_suites(served, file, out);
    diff_permissions(served, file, out);
    diff_tools(served, file, out);
    diff_mcp(served, file, out);
    add(out, "auto_rag", text_json(served.auto_rag), text_json(file.auto_rag));
    diff_serve(served.serve, file.serve, out);
    return out;
}

nlohmann::json to_json(const FieldChange& change) {
    nlohmann::json out{{"field", change.field}, {"from", change.from}, {"to", change.to}};
    if (change.redacted) {
        out["redacted"] = true;
    }
    return out;
}

}  // namespace apogee::harness
