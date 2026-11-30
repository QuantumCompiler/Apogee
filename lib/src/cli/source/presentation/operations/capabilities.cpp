#include "operations/capabilities.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string_view>
#include <utility>

#include "backends/provider_table.h"
#include "contracts/assets.h"
#include "contracts/layout.h"
#include "embedstore/store.h"
#include "harness/roles.h"
#include "machine/protocol.h"
#include "operations/backend_fields.h"
#include "operations/collections.h"
#include "scope/scope.h"
#include "tasks/recipe.h"

namespace apogee::operations {

namespace {

[[nodiscard]] bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

[[nodiscard]] bool names(const std::vector<std::string>& list, std::string_view name) {
    return std::any_of(list.begin(), list.end(),
                       [&](const std::string& one) { return same_name(one, name); });
}

/// `local` (llamacpp, mlx, mock -- what no provider row reaches), `api`
/// (a provider reached by its key) or `subscription` (a vendor's CLI), read
/// from the providers' table, never a switch over types.
[[nodiscard]] std::string backend_kind(harness::BackendType type) {
    const backends::ProviderFacts* facts = backends::provider_for_type(type);
    if (facts == nullptr) {
        return "local";
    }
    return facts->binary.empty() ? "api" : "subscription";
}

[[nodiscard]] nlohmann::json problem(std::string_view kind, std::string_view name,
                                     std::string_view message) {
    nlohmann::json out{{"kind", std::string{kind}}, {"message", std::string{message}}};
    if (!name.empty()) {
        out["name"] = std::string{name};
    }
    return out;
}

/// Where a request naming no backend lands, among `listed`: the door's
/// default (or the config's) when listed, else -- for a scoped caller, as
/// the OpenAI door resolves it (59f) -- the first of its scope's backends
/// the door serves, else the narrowed config's default.
[[nodiscard]] std::string default_of(const CapabilityInputs& inputs, const harness::Config& config,
                                     const std::vector<std::string>& listed) {
    // The config's own default through the one role chain (a suite's pin
    // included), unless the door names where it lands.
    const std::string configured = harness::resolve_chat_backend(config, {});
    const std::string wanted = inputs.default_backend.empty() ? configured : inputs.default_backend;
    if (names(listed, wanted)) {
        return wanted;
    }
    if (inputs.scope.has_value()) {
        for (const std::string& backend : inputs.scope->backends) {
            if (names(listed, backend) && names(inputs.served, backend)) {
                return backend;
            }
        }
    }
    return configured;
}

[[nodiscard]] nlohmann::json backends_list(const CapabilityInputs& inputs,
                                           const harness::Config& config,
                                           nlohmann::json& problems) {
    nlohmann::json out = nlohmann::json::array();
    if (inputs.harness == nullptr) {
        return out;
    }
    const std::vector<std::string> built = inputs.harness->provider_names();
    std::vector<std::string> listed;
    for (const auto& [name, entry] : config.backends) {
        if (names(built, name)) {
            listed.push_back(name);
        } else {
            // Why may carry a path; `check` says it to the person.
            problems.push_back(problem("backend", name, "configured, but could not be started"));
        }
    }
    const std::string fallback = default_of(inputs, config, listed);
    for (const std::string& name : listed) {
        const harness::BackendConfig& entry = *config.find_backend(name);
        nlohmann::json one{{"name", name},
                           {"type", std::string{harness::to_string(entry.type)}},
                           {"kind", backend_kind(entry.type)}};
        // A model picked by name; a local entry's is the weights at its path.
        if (harness::names_its_model(entry.type) && !entry.model.empty()) {
            one["model"] = entry.model;
        }
        one["default"] = same_name(name, fallback);
        // An entry whose kind takes no chat role (an embedding set) generates
        // nothing: the predicate the role doors ask.
        one["generates"] = commands::role_refusal(name, entry, "default").empty();
        one["embeds"] = inputs.harness->can_embed(name);
        one["sees"] = inputs.harness->accepts_images(name);
        one["openai"] = names(inputs.served, name);
        out.push_back(std::move(one));
    }
    return out;
}

[[nodiscard]] nlohmann::json collections_list(const CapabilityInputs& inputs,
                                              const harness::Config& config,
                                              nlohmann::json& problems) {
    nlohmann::json out = nlohmann::json::array();
    for (const std::string& name : commands::collection_names()) {
        if (inputs.scope.has_value() && !scope::has_collection(*inputs.scope, name)) {
            continue;
        }
        try {
            const embedstore::Store store{commands::collection_path(name)};
            const harness::EmbeddingConfig* entry = config.find_embedding(name);
            out.push_back(
                nlohmann::json{{"name", name},
                               {"chunks", store.chunk_count()},
                               {"sources", static_cast<std::int64_t>(store.sources().size())},
                               {"graph", entry != nullptr && entry->graph.enabled}});
        } catch (const std::exception&) {
            problems.push_back(problem("collection", name, "could not be read"));
        }
    }
    return out;
}

[[nodiscard]] nlohmann::json graphs_list(const harness::Config& config) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [name, graph] : config.graphs) {
        out.push_back(nlohmann::json{{"name", name}, {"collections", graph.collections}});
    }
    return out;
}

[[nodiscard]] nlohmann::json tools_list(const CapabilityInputs& inputs) {
    nlohmann::json out = nlohmann::json::array();
    for (const CapabilityTool& tool : inputs.tools) {
        out.push_back(nlohmann::json{{"name", tool.name},
                                     {"description", tool.description},
                                     {"input_schema", tool.input_schema},
                                     {"read_only", tool.read_only}});
    }
    return out;
}

[[nodiscard]] nlohmann::json mcp_list(const CapabilityInputs& inputs,
                                      const harness::Config& config) {
    nlohmann::json out = nlohmann::json::array();
    // An app reaches an MCP tool only as a tool its classes grant, listed
    // under `tools` where the server offers it; the person's servers are
    // their configuration, never an app's to read.
    if (inputs.scope.has_value()) {
        return out;
    }
    for (const auto& [name, server] : config.mcp_servers) {
        if (server.enabled) {
            out.push_back(nlohmann::json{{"name", name}});
        }
    }
    return out;
}

[[nodiscard]] nlohmann::json recipes_list(const CapabilityInputs& inputs,
                                          nlohmann::json& problems) {
    nlohmann::json out = nlohmann::json::array();
    const tasks::RecipeBook book = tasks::recipe_book(
        inputs.recipes_dir.empty() ? harness::recipes_dir() : inputs.recipes_dir);
    for (const tasks::RecipeEntry& entry : book.recipes) {
        const tasks::Recipe& recipe = entry.recipe;
        if (inputs.scope.has_value() && !names(inputs.scope->tasks, "recipe:" + recipe.name)) {
            continue;
        }
        // Projected by hand: the recipe's own JSON carries its path.
        out.push_back(nlohmann::json{{"name", recipe.name},
                                     {"description", recipe.description},
                                     {"input", recipe.input},
                                     {"tools", recipe.tools}});
    }
    // An unreadable file's line names its path: counted, never quoted, and
    // never said to an app, whose scope names recipes alone.
    if (!book.problems.empty() && !inputs.scope.has_value()) {
        problems.push_back(problem("recipe", {},
                                   std::to_string(book.problems.size()) +
                                       " recipe file(s) could not be read -- task recipes "
                                       "says which"));
    }
    return out;
}

[[nodiscard]] nlohmann::json agents_list(const CapabilityInputs& inputs,
                                         const harness::Config& config) {
    nlohmann::json out = nlohmann::json::array();
    for (const harness::NamedAgent& agent : harness::all_agents(config)) {
        // The bundled agents are not config entries, so the narrowing
        // cannot drop them: an app's task kinds name the agents it may run.
        if (inputs.scope.has_value() && !names(inputs.scope->tasks, "agent:" + agent.name)) {
            continue;
        }
        out.push_back(nlohmann::json{{"name", agent.name},
                                     {"description", agent.config.description},
                                     {"output_schema", !agent.config.schemas.empty()}});
    }
    return out;
}

[[nodiscard]] nlohmann::json commands_list(const CapabilityInputs& inputs) {
    // Families in name order, each with its leaves in the order given.
    std::map<std::string, nlohmann::json> families;
    for (const std::string& leaf : inputs.commands) {
        const std::string family = leaf.substr(0, leaf.find(' '));
        if (family.empty()) {
            continue;
        }
        nlohmann::json& leaves = families[family];
        if (leaves.is_null()) {
            leaves = nlohmann::json::array();
        }
        leaves.push_back(leaf);
    }
    nlohmann::json out = nlohmann::json::array();
    for (auto& [family, leaves] : families) {
        out.push_back(nlohmann::json{{"family", family}, {"leaves", std::move(leaves)}});
    }
    return out;
}

}  // namespace

nlohmann::json capability_document(const CapabilityInputs& inputs) {
    // The scope narrows the config before any entry is built: what it does
    // not name never reaches a list, a count or a problem.
    const harness::Config config = inputs.scope.has_value()
                                       ? scope::narrow_config(*inputs.config, *inputs.scope)
                                       : *inputs.config;
    nlohmann::json problems = nlohmann::json::array();
    nlohmann::json caller{{"kind", inputs.caller.kind}};
    if (!inputs.caller.name.empty()) {
        caller["name"] = inputs.caller.name;
    }
    nlohmann::json doc{{"object", "capabilities"},
                       {"protocol_version", commands::kMachineProtocolVersion},
                       {"schema", std::string{commands::kMachineSchemaVersion}},
                       {"version", inputs.version},
                       {"caller", std::move(caller)}};
    doc["backends"] = backends_list(inputs, config, problems);
    doc["collections"] = collections_list(inputs, config, problems);
    doc["graphs"] = graphs_list(config);
    doc["tools"] = tools_list(inputs);
    doc["mcp_servers"] = mcp_list(inputs, config);
    doc["recipes"] = recipes_list(inputs, problems);
    doc["agents"] = agents_list(inputs, config);
    doc["commands"] = commands_list(inputs);
    doc["problems"] = std::move(problems);
    return doc;
}

}  // namespace apogee::operations
