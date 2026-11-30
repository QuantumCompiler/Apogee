#include "secrets/app_scope.h"

#include <nlohmann/json.hpp>

namespace apogee::secrets {
namespace {

std::vector<std::string> strings(const nlohmann::json& json, std::string_view key) {
    std::vector<std::string> out;
    if (!json.is_object()) {
        return out;
    }
    const auto it = json.find(key);
    if (it == json.end() || !it->is_array()) {
        return out;
    }
    for (const nlohmann::json& entry : *it) {
        if (entry.is_string()) {
            out.push_back(entry.get<std::string>());
        }
    }
    return out;
}

}  // namespace

nlohmann::json app_scope_to_json(const AppScope& scope) {
    return {{"backends", scope.backends},
            {"collections", scope.collections},
            {"tools", scope.tools},
            {"commands", scope.commands},
            {"tasks", scope.tasks}};
}

AppScope app_scope_from_json(const nlohmann::json& json) {
    return AppScope{.backends = strings(json, "backends"),
                    .collections = strings(json, "collections"),
                    .tools = strings(json, "tools"),
                    .commands = strings(json, "commands"),
                    .tasks = strings(json, "tasks")};
}

}  // namespace apogee::secrets
