#include "httpserver/admin_config.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "contracts/config_diff.h"
#include "contracts/config_edit.h"
#include "contracts/host.h"
#include "contracts/utf8.h"
#include "harness/roles.h"
#include "httpserver/served.h"
#include "operations/backend_fields.h"
#include "operations/mcp_presets.h"
#include "operations/read_views.h"
#include "operations/renames.h"
#include "operations/serve_settings.h"
#include "scaffold/mcp_server.h"
#include "tools/toolsets.h"

namespace apogee::httpserver {
namespace {

constexpr std::string_view kConfigError = "config_error";
constexpr std::string_view kConflict = "conflict";
constexpr std::string_view kForbidden = "forbidden";

/// The config as it is on disk right now, or the response that says why not.
struct Loaded {
    std::optional<harness::Config> config;
    HttpResponse failure;
};

Loaded load_now(const AdminConfigContext& context) {
    Loaded loaded;
    try {
        loaded.config = harness::load_config(context.config_path);
    } catch (const harness::ConfigError& e) {
        loaded.failure = error_response(
            500, std::string{"the config could not be read: "} + e.what(), kConfigError);
    }
    return loaded;
}

std::string join_names(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        out += out.empty() ? "" : ", ";
        out += name;
    }
    return out;
}

bool drifted(const AdminConfigContext& context, const harness::Config& now) {
    return restart_owed(context, now);
}

std::optional<std::string> optional_string(const nlohmann::json& in, const char* key,
                                           std::string& error) {
    const auto it = in.find(key);
    if (it == in.end() || it->is_null()) {
        return std::nullopt;
    }
    if (!it->is_string()) {
        error = std::string{key} + " must be a string";
        return std::nullopt;
    }
    return it->get<std::string>();
}

}  // namespace

nlohmann::json backend_view(std::string_view name, const harness::BackendConfig& backend) {
    // Deliberately NOT a to_json over BackendConfig: that would carry api_key
    // the day someone wrote one. The view names every field but the secret.
    nlohmann::json out{{"name", std::string{name}},
                       {"type", std::string{harness::to_string(backend.type)}},
                       {"api_key_set", !backend.api_key.empty()}};
    if (!backend.model.empty()) {
        out["model"] = backend.model;
    }
    if (!backend.model_path.empty()) {
        out["model_path"] = backend.model_path;
    }
    if (!backend.embedding_model.empty()) {
        out["embedding_model"] = backend.embedding_model;
    }
    if (!backend.mmproj_path.empty()) {
        out["mmproj_path"] = backend.mmproj_path;
    }
    if (!backend.system_prompt.empty()) {
        out["system_prompt"] = backend.system_prompt;
    }
    if (backend.context_size.has_value()) {
        out["context_size"] = *backend.context_size;
    }
    if (backend.cache_type.has_value()) {
        out["cache_type"] = harness::to_string(*backend.cache_type);
    }
    if (backend.max_tokens.has_value()) {
        out["max_tokens"] = *backend.max_tokens;
    }
    if (backend.temperature.has_value()) {
        out["temperature"] = *backend.temperature;
    }
    for (const auto& [key, value] :
         {std::pair{"top_p", backend.top_p}, std::pair{"min_p", backend.min_p},
          std::pair{"repeat_penalty", backend.repeat_penalty},
          std::pair{"presence_penalty", backend.presence_penalty}}) {
        if (value.has_value()) {
            out[key] = *value;
        }
    }
    if (backend.top_k.has_value()) {
        out["top_k"] = *backend.top_k;
    }
    if (backend.seed.has_value()) {
        out["seed"] = *backend.seed;
    }
    if (backend.thinking.has_value()) {
        out["thinking"] = harness::to_string(*backend.thinking);
    }
    if (backend.thinking_budget.has_value()) {
        out["thinking_budget"] = *backend.thinking_budget;
    }
    if (!backend.binary.empty()) {
        out["binary"] = backend.binary;
    }
    if (!backend.host.empty()) {
        out["host"] = backend.host;
    }
    if (!backend.mode.empty()) {
        out["mode"] = backend.mode;
    }
    if (backend.idle_unload_seconds.has_value()) {
        out["idle_unload_seconds"] = *backend.idle_unload_seconds;
    }
    if (!backend.server_tools.empty()) {
        out["server_tools"] = backend.server_tools;
    }
    // The model calls a host may run on the entry over `apogee mcp serve`
    // (54b), as the entry lists them.
    if (!backend.mcp_serve.empty()) {
        out["mcp_serve"] = backend.mcp_serve;
    }
    // The adapters as the entry holds them, each with its pin (53a).
    if (!backend.adapters.empty()) {
        nlohmann::json adapters = nlohmann::json::array();
        for (const harness::AdapterConfig& adapter : backend.adapters) {
            adapters.push_back({{"path", adapter.path},
                                {"scale", adapter.scale},
                                {"base_sha256", adapter.base_sha256}});
        }
        out["adapters"] = std::move(adapters);
    }
    // The drafter beside the model, and its block (53i).
    if (!backend.draft.empty()) {
        out["draft"] = backend.draft;
    }
    if (backend.draft_block_size.has_value()) {
        out["draft_block_size"] = *backend.draft_block_size;
    }
    return out;
}

bool config_drifted(const harness::Config& startup, const harness::Config& now) {
    if (startup.backend_names() != now.backend_names()) {
        return true;
    }
    // The suites too (27d): a member changed under the active suite moves a
    // role exactly as a changed pointer does.
    return !(startup.models == now.models) || startup.suites != now.suites;
}

bool restart_owed(const AdminConfigContext& context, const harness::Config& now) {
    if (context.served != nullptr && context.served->reloads()) {
        for (const DriftEntry& entry : context.served->drift_against(now)) {
            if (entry.state.standing == FieldStanding::Restart) {
                return true;
            }
        }
        return false;
    }
    return context.startup != nullptr && config_drifted(*context.startup, now);
}

nlohmann::json settle_write(const AdminConfigContext& context, nlohmann::json out, bool legacy) {
    if (context.served == nullptr || !context.served->reloads()) {
        out["restart_required"] = legacy;
        return out;
    }
    const ReloadReport report = context.served->reload("admin");
    nlohmann::json applied = nlohmann::json::array();
    for (const FieldState& state : report.fields) {
        if (state.standing == FieldStanding::Applied) {
            applied.push_back(harness::to_json(state.change));
        }
    }
    out["applied"] = std::move(applied);
    if (report.refused.has_value()) {
        out["refused"] = nlohmann::json{{"why", *report.refused}};
    }
    bool restart = false;
    for (const DriftEntry& entry : context.served->drift()) {
        restart = restart || entry.state.standing == FieldStanding::Restart;
    }
    out["restart_required"] = restart;
    return out;
}

nlohmann::json drift_for(const AdminConfigContext& context, const harness::Config& now,
                         std::initializer_list<std::string_view> prefixes) {
    std::vector<DriftEntry> entries;
    if (context.served != nullptr && context.served->reloads()) {
        entries = context.served->drift_against(now);
    } else if (context.startup != nullptr) {
        for (FieldState& state : classify(harness::diff_configs(*context.startup, now), {})) {
            entries.push_back(DriftEntry{.state = std::move(state)});
        }
    }
    nlohmann::json out = nlohmann::json::array();
    for (const DriftEntry& entry : entries) {
        for (const std::string_view prefix : prefixes) {
            if (entry.state.change.field.starts_with(prefix)) {
                out.push_back(to_json(entry));
                break;
            }
        }
    }
    return out;
}

bool is_literal_api_key(std::string_view api_key) noexcept {
    if (api_key.empty()) {
        return false;
    }
    return !(api_key.starts_with("${") && api_key.ends_with("}"));
}

HttpResponse admin_list_backends(const AdminConfigContext& context) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    nlohmann::json data = nlohmann::json::array();
    for (const auto& [name, backend] : loaded.config->backends) {
        data.push_back(backend_view(name, backend));
    }
    return json_response(
        200,
        nlohmann::json{
            {"object", "list"},
            {"data", std::move(data)},
            {"roles",
             {{"default", operations::role_view(*loaded.config, harness::ModelRole::Chat)},
              {"default_embedding",
               operations::role_view(*loaded.config, harness::ModelRole::Embedding)},
              {"default_extraction",
               operations::role_view(*loaded.config, harness::ModelRole::Extraction)},
              {"default_vision", operations::role_view(*loaded.config, harness::ModelRole::Vision)},
              {"default_transcription",
               operations::role_view(*loaded.config, harness::ModelRole::Transcription)},
              {"default_utility",
               operations::role_view(*loaded.config, harness::ModelRole::Utility)}}},
            {"restart_required", drifted(context, *loaded.config)},
            {"drift", drift_for(context, *loaded.config, {"backends.", "models.", "suites."})}});
}

HttpResponse admin_create_backend(const AdminConfigContext& context, const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    std::string error;
    const std::string name = optional_string(body, "name", error).value_or("");
    const std::string type_name = optional_string(body, "type", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    if (name.empty()) {
        return error_response(400, "name is required");
    }
    const std::optional<harness::BackendType> type = harness::backend_type_from_string(type_name);
    if (!type.has_value()) {
        std::string accepted;
        for (const std::string_view candidate : harness::backend_type_names()) {
            accepted += accepted.empty() ? "" : ", ";
            accepted += candidate;
        }
        return error_response(
            400, "type: unknown value '" + type_name + "' (accepted: " + accepted + ")");
    }

    harness::BackendConfig backend;
    backend.type = *type;
    backend.api_key = optional_string(body, "api_key", error).value_or("");
    backend.model = optional_string(body, "model", error).value_or("");
    backend.model_path = optional_string(body, "model_path", error).value_or("");
    backend.embedding_model = optional_string(body, "embedding_model", error).value_or("");
    backend.system_prompt = optional_string(body, "system_prompt", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    for (const auto& [key, slot] :
         {std::pair{"context_size", &backend.context_size},
          std::pair{"max_tokens", &backend.max_tokens}, std::pair{"top_k", &backend.top_k},
          std::pair{"seed", &backend.seed},
          std::pair{"thinking_budget", &backend.thinking_budget}}) {
        if (const auto it = body.find(key); it != body.end() && !it->is_null()) {
            if (!it->is_number_integer()) {
                return error_response(400, std::string{key} + " must be an integer");
            }
            *slot = it->get<std::int64_t>();
        }
    }
    if (const std::optional<std::string> cache = optional_string(body, "cache_type", error);
        cache.has_value() && !cache->empty()) {
        backend.cache_type = harness::cache_type_from_string(*cache);
        if (!backend.cache_type.has_value()) {
            return error_response(
                400, "cache_type: unknown value '" + *cache + "' (accepted: f16, q8_0, q4_0)");
        }
    }
    if (const std::optional<std::string> thinking = optional_string(body, "thinking", error);
        thinking.has_value() && !thinking->empty()) {
        backend.thinking = harness::thinking_mode_from_string(*thinking);
        if (!backend.thinking.has_value()) {
            return error_response(
                400, "thinking: unknown value '" + *thinking + "' (accepted: on, off, auto)");
        }
    }
    if (!error.empty()) {
        return error_response(400, error);
    }
    // The sampling knobs (26h) as `config add-backend` takes them; the
    // config's own rules check each value when the entry is written.
    for (const auto& [key, slot] :
         {std::pair{"temperature", &backend.temperature}, std::pair{"top_p", &backend.top_p},
          std::pair{"min_p", &backend.min_p}, std::pair{"repeat_penalty", &backend.repeat_penalty},
          std::pair{"presence_penalty", &backend.presence_penalty}}) {
        if (const auto it = body.find(key); it != body.end() && !it->is_null()) {
            if (!it->is_number()) {
                return error_response(400, std::string{key} + " must be a number");
            }
            *slot = it->get<double>();
        }
    }
    bool force = false;
    if (const auto it = body.find("force"); it != body.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return error_response(400, "force must be true or false");
        }
        force = it->get<bool>();
    }

    // A literal key is a secret arriving over the network. The socket's own
    // peer address decides, never a header a client could set.
    if (is_literal_api_key(backend.api_key) && !is_loopback_host(request.remote_address)) {
        return error_response(403,
                              "a literal api_key is accepted from loopback peers only -- pass a "
                              "${ENV_VAR} reference, or add the key on the host",
                              kForbidden);
    }

    // The kind decides the role (55d): the CLI's own refusal, by the one
    // predicate, before anything is written.
    if (const std::string refused = commands::kind_refusal(name, backend); !refused.empty()) {
        return error_response(400, refused);
    }
    // The CLI's own add (M33): the default too, when none is set and the
    // entry chats -- the same bytes, said in the same words.
    const bool chats = commands::role_refusal(name, backend, "default").empty();
    bool default_set = false;
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            commands::AddedBackend added =
                commands::add_backend_text(content, name, backend, force, chats);
            default_set = added.default_set;
            return std::move(added.text);
        });
    } catch (const harness::ConfigEditError& e) {
        const std::string what = e.what();
        const bool collision = what.find("already exists") != std::string::npos;
        return error_response(collision ? 409 : 400, what,
                              collision ? kConflict : kInvalidRequestError);
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }

    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    nlohmann::json out = backend_view(name, backend);
    out["said"] = default_set ? commands::default_set_words(name) : std::string{};
    return json_response(201,
                         settle_write(context, std::move(out), drifted(context, *loaded.config)));
}

HttpResponse admin_get_backend(const AdminConfigContext& context, std::string_view name) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    for (const auto& [key, backend] : loaded.config->backends) {
        if (loaded.config->find_backend(name) == &backend) {
            return json_response(200, backend_view(key, backend));
        }
    }
    return error_response(404, "no backend named '" + std::string{name} + "'", kNotFoundError);
}

HttpResponse admin_delete_backend(const AdminConfigContext& context, std::string_view name) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    if (loaded.config->find_backend(name) == nullptr) {
        return error_response(404, "no backend named '" + std::string{name} + "'", kNotFoundError);
    }
    // The CLI's own delete (M33): the roles that named it cleared with it,
    // its lines as `said`.
    std::vector<std::string> cleared;
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            commands::DeletedBackend deleted = commands::delete_backend_text(content, name);
            cleared = std::move(deleted.cleared);
            return std::move(deleted.text);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    return json_response(
        200,
        settle_write(context, nlohmann::json{{"deleted", std::string{name}}, {"said", cleared}},
                     drifted(context, *after.config)));
}

HttpResponse admin_rename_backend(const AdminConfigContext& context, std::string_view name,
                                  const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    std::string error;
    const std::string renamed = optional_string(body, "name", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    if (renamed.empty()) {
        return error_response(400, "name is required");
    }
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    if (loaded.config->find_backend(name) == nullptr) {
        return error_response(404, "no backend named '" + std::string{name} + "'", kNotFoundError);
    }
    const commands::RenameOutcome outcome = commands::rename_backend_everywhere(
        context.config_path, commands::store_roots_of(*loaded.config), name, renamed);
    if (!outcome.refusal.empty()) {
        return error_response(400, outcome.refusal);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    return json_response(200, settle_write(context,
                                           nlohmann::json{{"renamed", std::string{name}},
                                                          {"to", renamed},
                                                          {"said", outcome.said}},
                                           drifted(context, *after.config)));
}

HttpResponse admin_set_backend_fields(const AdminConfigContext& context, std::string_view name,
                                      const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    if (loaded.config->find_backend(name) == nullptr) {
        return error_response(404, "no backend named '" + std::string{name} + "'", kNotFoundError);
    }
    std::vector<commands::BackendFieldEdit> edits;
    for (const auto& [field, value] : body.items()) {
        if (!value.is_string() && !value.is_number()) {
            return error_response(400, field + ": a string or a number");
        }
        edits.push_back(
            {.field = field, .value = value.is_string() ? value.get<std::string>() : value.dump()});
    }
    const commands::BackendFieldsOutcome outcome =
        commands::set_backend_fields(context.config_path, name, edits, context.metered);
    if (!outcome.refusal.empty()) {
        return error_response(400, outcome.refusal);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    return json_response(
        200,
        settle_write(context, nlohmann::json{{"edited", std::string{name}}, {"said", outcome.said}},
                     drifted(context, *after.config)));
}

HttpResponse admin_format_config(const AdminConfigContext& context) {
    try {
        harness::edit_config_file(context.config_path, [](std::string_view content) {
            return harness::format_config(content);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    return json_response(200, settle_write(context, nlohmann::json{{"formatted", true}},
                                           drifted(context, *after.config)));
}

namespace {

nlohmann::json permissions_view(const harness::Config& config) {
    nlohmann::json data = nlohmann::json::array();
    std::vector<std::string> listed;
    for (const std::string_view tool : tools::destructive_tool_names()) {
        data.push_back(
            {{"tool", std::string{tool}},
             {"level", std::string{harness::to_string(config.permissions.level(tool))}}});
        listed.emplace_back(tool);
    }
    for (const auto& [tool, level] : config.permissions.levels) {
        if (std::find(listed.begin(), listed.end(), tool) == listed.end()) {
            data.push_back({{"tool", tool}, {"level", std::string{harness::to_string(level)}}});
        }
    }
    return data;
}

}  // namespace

namespace {

/// A server entry as the plane serializes it. `env` is a list of `KEY=VALUE`
/// strings a user may well have put a token in, so only its presence is
/// shown -- the same rule as `api_key_set`.
nlohmann::json mcp_server_view(std::string_view name, const harness::McpServerConfig& server) {
    return operations::mcp_server_view(name, server);
}

}  // namespace

HttpResponse admin_list_mcp_servers(const AdminConfigContext& context) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    // The entries `mcp list --output-format json` starts from too (28h),
    // and what of them the server does not serve (62b).
    nlohmann::json out = operations::mcp_servers_document(*loaded.config);
    out["drift"] = drift_for(context, *loaded.config, {"mcp_servers."});
    return json_response(200, out);
}

HttpResponse admin_create_mcp_server(const AdminConfigContext& context,
                                     const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    std::string error;
    scaffold::McpServerSpec spec;
    spec.name = optional_string(body, "name", error).value_or("");
    spec.command = optional_string(body, "command", error).value_or("");
    const std::string from = optional_string(body, "from", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    if (spec.name.empty()) {
        return error_response(400, "name is required");
    }
    if (!from.empty() && (!spec.command.empty() || body.contains("args"))) {
        return error_response(400, "from names a preset: it takes no command or args");
    }
    if (const auto args = body.find("args"); args != body.end() && !args->is_null()) {
        if (!args->is_array()) {
            return error_response(400, "args must be a list of strings");
        }
        for (const nlohmann::json& item : *args) {
            if (!item.is_string()) {
                return error_response(400, "args must be a list of strings");
            }
            spec.args.push_back(item.get<std::string>());
        }
    }
    if (const auto force = body.find("force"); force != body.end() && force->is_boolean()) {
        spec.force = force->get<bool>();
    }
    if (!from.empty()) {
        // `mcp create --from`'s twin (47c): the preset's command and
        // arguments as they resolve here, through the same create core.
        try {
            const operations::McpPresetResolution resolution =
                operations::resolve_preset_for_create(
                    from, operations::mcp_preset_host(context.config_path));
            spec.command = resolution.command;
            spec.args = resolution.args;
        } catch (const std::exception& e) {
            return error_response(400, e.what());
        }
    }
    // A config this route cannot read is answered, before a scaffold is
    // written, as every admin read and write answers it (CLI-M52). A
    // registration writes no file and keeps its own answer.
    if (spec.command.empty()) {
        if (const Loaded now = load_now(context); !now.config.has_value()) {
            return now.failure;
        }
    }
    scaffold::McpServerResult result;
    try {
        result = scaffold::create_mcp_server(context.config_path, spec);
    } catch (const std::exception& e) {
        // A collision, or an existing entry or folder, is a conflict; every
        // other refusal is the error table's 400 (CLI-M52).
        const std::string what = e.what();
        const bool collision = what.find("already exists") != std::string::npos ||
                               what.find(" collides with existing '") != std::string::npos;
        return collision ? error_response(409, what, kConflict) : error_response(400, what);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    const harness::McpServerConfig* entry = after.config->find_mcp_server(result.name);
    nlohmann::json view = entry != nullptr ? mcp_server_view(result.name, *entry)
                                           : nlohmann::json{{"name", result.name}};
    view["directory"] = result.directory.string();
    return json_response(201, settle_write(context, std::move(view), true));
}

HttpResponse admin_get_mcp_server(const AdminConfigContext& context, std::string_view name) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    const harness::McpServerConfig* entry = loaded.config->find_mcp_server(name);
    if (entry == nullptr) {
        return error_response(404, "no MCP server named '" + std::string{name} + "'",
                              kNotFoundError);
    }
    return json_response(200, mcp_server_view(name, *entry));
}

HttpResponse admin_delete_mcp_server(const AdminConfigContext& context, std::string_view name) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    if (loaded.config->find_mcp_server(name) == nullptr) {
        return error_response(404, "no MCP server named '" + std::string{name} + "'",
                              kNotFoundError);
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::delete_mcp_server(content, name);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    return json_response(
        200, settle_write(context, nlohmann::json{{"deleted", std::string{name}}}, true));
}

HttpResponse admin_set_mcp_server_enabled(const AdminConfigContext& context, std::string_view name,
                                          const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    const auto enabled = body.find("enabled");
    if (enabled == body.end() || !enabled->is_boolean()) {
        return error_response(400, "enabled is required, true or false");
    }
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    if (loaded.config->find_mcp_server(name) == nullptr) {
        return error_response(404, "no MCP server named '" + std::string{name} + "'",
                              kNotFoundError);
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::set_mcp_server_enabled(content, name, enabled->get<bool>());
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    const harness::McpServerConfig* entry = after.config->find_mcp_server(name);
    nlohmann::json view = entry != nullptr ? mcp_server_view(name, *entry) : nlohmann::json{};
    return json_response(200, settle_write(context, std::move(view), true));
}

HttpResponse admin_list_permissions(const AdminConfigContext& context) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    return json_response(
        200, nlohmann::json{{"object", "list"},
                            {"data", permissions_view(*loaded.config)},
                            {"drift", drift_for(context, *loaded.config, {"permissions."})}});
}

HttpResponse admin_put_permission(const AdminConfigContext& context, std::string_view tool,
                                  const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    std::string error;
    const std::string level = optional_string(body, "level", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    if (!harness::permission_level_from_string(level).has_value()) {
        return error_response(400, "level is required: ask, allow, or deny");
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::set_permission(content, tool, level);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    // A server that never reloads reads its levels once at startup; a
    // server's own plane reloads them here (62b).
    const bool restart = context.startup != nullptr && context.startup->permissions.level(tool) !=
                                                           after.config->permissions.level(tool);
    return json_response(
        200, settle_write(context,
                          nlohmann::json{{"tool", std::string{tool}},
                                         {"level", std::string{harness::to_string(
                                                       after.config->permissions.level(tool))}}},
                          restart));
}

HttpResponse admin_put_config_value(const AdminConfigContext& context, std::string_view key,
                                    const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object() || !body.contains("value")) {
        return error_response(400, "the request body must be a JSON object with a value");
    }
    const nlohmann::json& given = body.at("value");
    std::string value;
    if (given.is_string()) {
        value = given.get<std::string>();
    } else if (given.is_boolean()) {
        value = given.get<bool>() ? "true" : "false";
    } else if (given.is_number_integer()) {
        value = std::to_string(given.get<std::int64_t>());
    } else {
        return error_response(400, "value must be a string, a boolean or a whole number");
    }
    // Text arriving over the network is mended where it enters: a host or a
    // path is stored and printed as UTF-8.
    value = harness::valid_utf8(value);
    // A write that opens the server up (62c) is accepted from the server's
    // own machine alone, judged from the socket's address as a literal key
    // is: a device may close the server down, never open it up.
    if (key.starts_with("serve.")) {
        if (const std::string exposes =
                operations::serve_exposure(key, value, is_loopback_host(value));
            !exposes.empty() && !is_loopback_host(request.remote_address)) {
            return error_response(403,
                                  std::string{key} + " = " + value +
                                      " widens what this server exposes, and is accepted from "
                                      "the server's own machine only -- " +
                                      exposes,
                                  kForbidden);
        }
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::set_scalar(content, key, value);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    // A server that never reloads reads its config once at startup; a
    // server's own plane reloads it here (62b).
    return json_response(
        200, settle_write(context, nlohmann::json{{"key", std::string{key}}, {"value", value}},
                          context.startup != nullptr));
}

HttpResponse admin_list_allowed_hosts(const AdminConfigContext& context) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    nlohmann::json data = nlohmann::json::array();
    for (const std::string& host : loaded.config->tools.allowed_hosts) {
        data.push_back({{"host", host}, {"valid", harness::canonical_host(host).has_value()}});
    }
    return json_response(
        200,
        nlohmann::json{{"object", "list"},
                       {"data", data},
                       {"drift", drift_for(context, *loaded.config, {"tools.allowed_hosts"})}});
}

HttpResponse admin_put_allowed_host(const AdminConfigContext& context, std::string_view host) {
    const std::optional<std::string> canonical = harness::canonical_host(host);
    if (!canonical.has_value()) {
        return error_response(400, "'" + std::string{host} +
                                       "' is not a host name: the host alone, e.g. "
                                       "docs.python.org");
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::add_allowed_host(content, host);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    // A server that never reloads reads the list once at startup, as it
    // does the levels; a server's own plane reloads it here (62b).
    const bool restart = context.startup != nullptr &&
                         !harness::host_listed(context.startup->tools.allowed_hosts, *canonical);
    return json_response(
        200,
        settle_write(context, nlohmann::json{{"host", *canonical}, {"allowed", true}}, restart));
}

HttpResponse admin_delete_allowed_host(const AdminConfigContext& context, std::string_view host) {
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    // The entries the CLI's verb removes, by the transform's own predicate
    // (CLI-M40): one as written, or every spelling of a host. None is the
    // 404, decided here and never read out of the transform's refusal, so
    // its other refusals stay 400 (ADR 0002).
    const std::vector<std::string>& entries = loaded.config->tools.allowed_hosts;
    const std::vector<std::size_t> matches = harness::allowed_host_matches(entries, host);
    if (matches.empty()) {
        return error_response(404, "'" + std::string{host} + "' is not in tools.allowed_hosts",
                              kNotFoundError);
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::remove_allowed_host(content, host);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    // What was removed: the host its spellings name, or the entry as written,
    // which allowed nothing -- so only a host this server started with
    // listed asks for a restart (a served run reads the list once).
    const std::string& entry = entries[matches.front()];
    const std::optional<std::string> canonical = harness::canonical_host(entry);
    const bool restart = context.startup != nullptr && canonical.has_value() &&
                         harness::host_listed(context.startup->tools.allowed_hosts, *canonical);
    return json_response(
        200,
        settle_write(context, nlohmann::json{{"deleted", canonical.value_or(entry)}}, restart));
}

HttpResponse admin_set_role(const AdminConfigContext& context, std::string_view field,
                            const HttpRequest& request) {
    const nlohmann::json body = nlohmann::json::parse(request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return error_response(400, "the request body must be a JSON object");
    }
    std::string error;
    const std::string name = optional_string(body, "name", error).value_or("");
    if (!error.empty()) {
        return error_response(400, error);
    }
    if (name.empty()) {
        return error_response(400, "name is required");
    }
    const Loaded loaded = load_now(context);
    if (!loaded.config.has_value()) {
        return loaded.failure;
    }
    // The same refusal the CLI makes: a pointer at nothing loads fine and then
    // fails every request that follows.
    if (loaded.config->find_backend(name) == nullptr) {
        const std::vector<std::string> known = loaded.config->backend_names();
        return error_response(400,
                              "no backend named '" + name + "' in this config" +
                                  (known.empty() ? " (it has no backends yet)"
                                                 : " (known backends: " + join_names(known) + ")"));
    }
    // And one that runs what it names (55d), of the kind the role uses
    // (M33), as the CLI refuses it.
    if (const std::string refused =
            commands::role_refusal(name, *loaded.config->find_backend(name), field);
        !refused.empty()) {
        return error_response(400, "backend '" + name + "' cannot take a role: " + refused);
    }
    try {
        harness::edit_config_file(context.config_path, [&](std::string_view content) {
            return harness::set_models_role(content, field, name);
        });
    } catch (const harness::ConfigEditError& e) {
        return error_response(400, e.what());
    } catch (const harness::ConfigError& e) {
        return error_response(400, e.what(), kConfigError);
    }
    const Loaded after = load_now(context);
    if (!after.config.has_value()) {
        return after.failure;
    }
    return json_response(
        200, settle_write(context, nlohmann::json{{"field", std::string{field}}, {"name", name}},
                          drifted(context, *after.config)));
}

}  // namespace apogee::httpserver
