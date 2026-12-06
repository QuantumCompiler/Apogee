#include "operations/read_views.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/host.h"
#include "scope/scope.h"

namespace apogee::operations {

nlohmann::json agent_view(const harness::NamedAgent& agent) {
    return nlohmann::json{{"name", agent.name},
                          {"description", agent.config.description},
                          {"model", agent.config.model},
                          {"prompts", agent.config.prompts},
                          {"schemas", agent.config.schemas},
                          {"output_format", std::string{to_string(agent.config.output_format)}},
                          {"tools", std::string{to_string(agent.config.tools)}},
                          {"mcp", agent.config.mcp},
                          {"questions", agent.config.questions},
                          {"collection", agent.config.collection},
                          {"save_dir", agent.config.save_dir},
                          {"save_filename", agent.config.save_filename},
                          {"save_subdir", agent.config.save_subdir},
                          {"bundled", agent.bundled},
                          {"overrides_bundled", agent.overrides_bundled}};
}

nlohmann::json agents_document(const harness::Config& config) {
    nlohmann::json data = nlohmann::json::array();
    for (const harness::NamedAgent& agent : harness::all_agents(config)) {
        data.push_back(agent_view(agent));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

nlohmann::json mcp_server_view(std::string_view name, const harness::McpServerConfig& server) {
    return nlohmann::json{{"name", std::string{name}},
                          {"command", server.command},
                          {"args", server.args},
                          {"enabled", server.enabled},
                          {"env_set", !server.env.empty()}};
}

nlohmann::json mcp_servers_document(const harness::Config& config) {
    nlohmann::json data = nlohmann::json::array();
    for (const auto& [name, server] : config.mcp_servers) {
        data.push_back(mcp_server_view(name, server));
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}};
}

std::string_view resolved_from_word(harness::ResolvedFrom from) noexcept {
    switch (from) {
        case harness::ResolvedFrom::Nothing:
            return "nothing";
        case harness::ResolvedFrom::Override:
            return "override";
        case harness::ResolvedFrom::EntryBackend:
            return "entry";
        case harness::ResolvedFrom::Suite:
            return "suite";
        case harness::ResolvedFrom::RolePointer:
            return "role_pointer";
        case harness::ResolvedFrom::Conversation:
            return "conversation";
        case harness::ResolvedFrom::Default:
            break;
    }
    return "default";
}

nlohmann::json role_view(const harness::Resolution& resolution) {
    return nlohmann::json{{"backend", resolution.key},
                          {"from", std::string{resolved_from_word(resolution.from)}}};
}

nlohmann::json role_view(const harness::Config& config, harness::ModelRole role) {
    return role_view(harness::resolve_backend(config, harness::RoleRequest{.role = role}));
}

nlohmann::json role_entry(const harness::Config& config, harness::ModelRole role,
                          const harness::Resolution& resolution) {
    const nlohmann::json view = role_view(resolution);
    nlohmann::json entry{
        {"role", std::string{harness::suite_role(role)}},
        {"backend", resolution.key.empty() ? nlohmann::json(nullptr) : view.at("backend")},
        {"from", view.at("from")},
        {"configured", !resolution.key.empty() && config.backends.contains(resolution.key)}};
    if (harness::is_helper(role)) {
        entry["helper"] = true;
    }
    return entry;
}

nlohmann::json device_json(const secrets::DeviceView& device) {
    nlohmann::json out{{"object", "device"},
                       {"name", device.name},
                       {"kind", device.kind},
                       {"paired_at", device.paired_at},
                       {"last_seen", device.last_seen}};
    if (!device.is_app()) {
        // The owner's mark (62g), additive: whether this device may
        // administer the server through the command door, and since when.
        out["admin"] = device.admin;
        if (device.admin) {
            out["admin_since"] = device.admin_since;
        }
    }
    if (device.is_app()) {
        // Additive, on an app's row alone: a device's view is unchanged.
        out["device"] = device.device;
        out["scope"] = secrets::app_scope_to_json(device.scope.value_or(secrets::AppScope{}));
        if (device.requested.has_value()) {
            out["requested_scope"] = secrets::app_scope_to_json(*device.requested);
        }
    }
    return out;
}

nlohmann::json app_json(const secrets::DeviceView& app) {
    nlohmann::json out = device_json(app);
    out["object"] = "app";
    // What it asked for beside what was approved (62h), computed once.
    out["requested"] = app.requested.has_value() ? secrets::app_scope_to_json(*app.requested)
                                                 : nlohmann::json(nullptr);
    out["asks_for"] = secrets::app_scope_to_json(
        app.requested.has_value()
            ? scope::asks_for(*app.requested, app.scope.value_or(secrets::AppScope{}))
            : secrets::AppScope{});
    return out;
}

nlohmann::json pending_json(const secrets::PendingView& pending) {
    const auto text_or_null = [](const std::string& text) {
        return text.empty() ? nlohmann::json(nullptr) : nlohmann::json(text);
    };
    const bool app = pending.kind == secrets::kAppKind;
    return nlohmann::json{
        {"object", "pairing"},
        {"id", pending.id},
        {"kind", pending.kind},
        {"name", text_or_null(pending.name)},
        {"on", app ? text_or_null(pending.device) : nlohmann::json(nullptr)},
        {"scope", app && pending.scope.has_value() ? secrets::app_scope_to_json(*pending.scope)
                                                   : nlohmann::json(nullptr)},
        {"created", pending.created_at},
        {"expires", pending.expires_at},
        {"attempts_left", pending.attempts_left},
        {"state", pending.state},
        {"paired_as", text_or_null(pending.paired_as)}};
}

namespace {

nlohmann::json list_of(nlohmann::json data, nlohmann::json pending,
                       const secrets::DeviceRegistry& registry) {
    nlohmann::json out{{"object", "list"}, {"data", std::move(data)}};
    if (!pending.is_null()) {
        out["pending"] = std::move(pending);
    }
    if (const std::string warning = registry.warning(); !warning.empty()) {
        out["warning"] = warning;
    }
    return out;
}

}  // namespace

nlohmann::json devices_document(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& device : registry.list()) {
        data.push_back(device_json(device));
    }
    nlohmann::json pending = nlohmann::json::array();
    for (const secrets::PendingView& row : registry.pairings()) {
        pending.push_back(pending_json(row));
    }
    return list_of(std::move(data), std::move(pending), registry);
}

nlohmann::json apps_document(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::DeviceView& view : registry.list()) {
        if (view.is_app()) {
            data.push_back(app_json(view));
        }
    }
    nlohmann::json pending = nlohmann::json::array();
    for (const secrets::PendingView& row : registry.pairings()) {
        if (row.kind == secrets::kAppKind) {
            pending.push_back(pending_json(row));
        }
    }
    return list_of(std::move(data), std::move(pending), registry);
}

nlohmann::json pairings_document(const secrets::DeviceRegistry& registry) {
    nlohmann::json data = nlohmann::json::array();
    for (const secrets::PendingView& row : registry.pairings()) {
        data.push_back(pending_json(row));
    }
    return list_of(std::move(data), nullptr, registry);
}

nlohmann::json permissions_document(const harness::Config& config,
                                    std::span<const std::string_view> destructive,
                                    const nlohmann::json& drift) {
    nlohmann::json data = nlohmann::json::array();
    std::vector<std::string> listed;
    for (const std::string_view tool : destructive) {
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
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}, {"drift", drift}};
}

nlohmann::json allowed_hosts_document(const harness::Config& config, const nlohmann::json& drift) {
    nlohmann::json data = nlohmann::json::array();
    for (const std::string& host : config.tools.allowed_hosts) {
        data.push_back({{"host", host}, {"valid", harness::canonical_host(host).has_value()}});
    }
    return nlohmann::json{{"object", "list"}, {"data", std::move(data)}, {"drift", drift}};
}

}  // namespace apogee::operations
