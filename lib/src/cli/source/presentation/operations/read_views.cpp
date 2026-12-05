#include "operations/read_views.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>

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

}  // namespace apogee::operations
