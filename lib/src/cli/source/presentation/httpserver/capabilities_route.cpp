#include "httpserver/capabilities_route.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <system_error>
#include <utility>

#include "contracts/paths.h"
#include "httpserver/served.h"
#include "scope/scope.h"

namespace apogee::httpserver {

CapabilityRoute::CapabilityRoute(CapabilityRouteOptions options) : options_{std::move(options)} {}

HttpResponse CapabilityRoute::read(const secrets::DeviceView& caller) const {
    operations::CapabilityInputs inputs;
    inputs.config = options_.config;
    inputs.harness = options_.harness;
    inputs.served = options_.served;
    inputs.default_backend = options_.default_backend;
    inputs.version = options_.version;
    const agent::ToolRegistry* tools = options_.tools;
    std::vector<NamedFolder> folders = options_.folders;
    // Held to the document's end: the set a reload replaces stays alive.
    const std::shared_ptr<const ServedSnapshot> snapshot =
        options_.snapshots != nullptr ? options_.snapshots->current() : nullptr;
    if (snapshot != nullptr && snapshot->engine != nullptr) {
        inputs.config = &snapshot->engine->config();
        inputs.harness = snapshot->engine.get();
        inputs.served = snapshot->options.served;
        inputs.default_backend = snapshot->options.default_backend;
        tools = snapshot->tools.get();
        folders = tool_folders(*inputs.config, options_.working);
    }
    inputs.caller = {.kind = caller.is_app() ? "app" : "device", .name = caller.name};
    if (caller.is_app()) {
        // An app with no scope on its row reaches nothing (59f).
        inputs.scope = caller.scope.value_or(secrets::AppScope{});
    } else if (caller.scope.has_value()) {
        // A member's device: their access, as the gate composed it (63a).
        inputs.scope = caller.scope;
    }
    if (tools != nullptr) {
        inputs.tools = capability_tools(
            inputs.scope.has_value() ? scope::narrow_tools(*tools, *inputs.scope) : *tools,
            folders);
    }
    if (options_.door != nullptr) {
        inputs.commands = capability_leaves(options_.door->commands_for(caller));
    }
    return json_response(200, operations::capability_document(inputs));
}

namespace {

/// `text` with every spelling of each folder said as its placeholder, the
/// longest first, so a folder inside another is said as itself.
[[nodiscard]] std::string unpathed(std::string text, const std::vector<NamedFolder>& folders) {
    std::vector<std::pair<std::string, std::string>> spellings;
    for (const NamedFolder& folder : folders) {
        if (folder.path.empty()) {
            continue;
        }
        std::error_code code;
        for (const std::filesystem::path& form :
             {folder.path, std::filesystem::weakly_canonical(folder.path, code)}) {
            for (std::string spelling : {form.string(), form.generic_string()}) {
                while (spelling.size() > 1 && (spelling.back() == '/' || spelling.back() == '\\')) {
                    spelling.pop_back();
                }
                if (spelling.size() > 1) {
                    spellings.emplace_back(std::move(spelling), folder.placeholder);
                }
            }
        }
    }
    std::sort(spellings.begin(), spellings.end(), [](const auto& left, const auto& right) {
        return left.first.size() > right.first.size();
    });
    for (const auto& [spelling, placeholder] : spellings) {
        for (std::size_t at = text.find(spelling); at != std::string::npos;
             at = text.find(spelling, at + placeholder.size())) {
            text.replace(at, spelling.size(), placeholder);
        }
    }
    return text;
}

}  // namespace

std::vector<NamedFolder> tool_folders(const harness::Config& config,
                                      const std::filesystem::path& working) {
    const std::string root = harness::expand_env(config.tools.fs_root);
    std::vector<NamedFolder> out{
        {.path = harness::apogee_home(), .placeholder = "<data directory>"},
        {.path = working, .placeholder = "<working folder>"}};
    if (!root.empty()) {
        out.push_back({.path = root, .placeholder = "<working folder>"});
    }
    return out;
}

std::vector<operations::CapabilityTool> capability_tools(const agent::ToolRegistry& registry,
                                                         const std::vector<NamedFolder>& folders) {
    std::vector<operations::CapabilityTool> out;
    for (const std::string& name : registry.names()) {
        const agent::Tool* tool = registry.find(name);
        if (tool == nullptr) {
            continue;
        }
        nlohmann::json schema = nlohmann::json::parse(tool->parameters_schema, nullptr, false);
        if (!schema.is_object()) {
            schema = nlohmann::json::object();
        }
        out.push_back(operations::CapabilityTool{
            .name = tool->name,
            .description = unpathed(tool->description, folders),
            .input_schema = std::move(schema),
            .read_only = !tool->writes && !tool->outbound && !tool->reaches_hosts});
    }
    return out;
}

std::vector<std::string> capability_leaves(const nlohmann::json& rows) {
    std::vector<std::string> out;
    if (!rows.is_array()) {
        return out;
    }
    for (const nlohmann::json& row : rows) {
        const std::string words = row.value("words", std::string{});
        // A row the caller would not run -- refused, or administering it is
        // not marked for (62g) -- and an administering flag's row are absent.
        if (words.empty() || words.starts_with("__") ||
            row.value("door", std::string{}) == "refused" || !row.value("runs", true) ||
            row.contains("flag")) {
            continue;
        }
        out.push_back(words);
    }
    return out;
}

}  // namespace apogee::httpserver
