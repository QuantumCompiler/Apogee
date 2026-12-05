#include "operations/capabilities.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "backends/factory.h"
#include "backends/llama_runtime.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "machine/protocol.h"
#include "operations/collections.h"
#include "secrets/resolve.h"
#include "support/env_guard.h"
#include "support/schema_subset.h"
#include "tasks/recipe.h"

/// The capability document's one core (59g): what a caller may use, built
/// from the config, the stores and the Harness's own probes, filtered by a
/// scope before any entry is built -- absent, never denied.
namespace {

using apogee::operations::capability_document;
using apogee::operations::CapabilityInputs;
using apogee::operations::CapabilityTool;

struct World {
    apogee::testing::TempDir home{"capabilities-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path weights = home.path() / "weights";
    apogee::harness::Config config;
    std::unique_ptr<apogee::harness::Harness> harness;
    apogee::backends::BuildResult built;
    apogee::secrets::EnvSnapshot env;

    World() {
        std::filesystem::create_directories(weights);
        std::ofstream{weights / "model.gguf"} << "not weights";
        std::ofstream{weights / "mmproj.gguf"} << "not a projector";
        const std::string text =
            "models:\n"
            "  default: mock\n"
            "backends:\n"
            "  mock:\n"
            "    type: mock\n"
            "    model: mock-1\n"
            "  mock2:\n"
            "    type: mock\n"
            "  seeing:\n"
            "    type: llamacpp\n"
            "    model_path: " +
            (weights / "model.gguf").generic_string() +
            "\n"
            "    mmproj_path: " +
            (weights / "mmproj.gguf").generic_string() +
            "\n"
            "  blind:\n"
            "    type: llamacpp\n"
            "    model_path: " +
            (weights / "model.gguf").generic_string() +
            "\n"
            "  cloud:\n"
            "    type: anthropic\n"
            "    model: claude-x\n"
            "embeddings:\n"
            "  resumes:\n"
            "    description: my resumes\n"
            "  letters: {}\n"
            "graphs:\n"
            "  work:\n"
            "    collections: [resumes, letters]\n"
            "  mine:\n"
            "    collections: [resumes]\n"
            "mcp_servers:\n"
            "  files:\n"
            "    command: /bin/true\n"
            "  off:\n"
            "    command: /bin/true\n"
            "    enabled: false\n";
        config = apogee::harness::parse_config(text, "<capabilities>");
        harness = std::make_unique<apogee::harness::Harness>(config);
        apogee::backends::BuildOptions options;
        // No key anywhere: the anthropic entry cannot be built.
        options.env = &env;
        built = apogee::backends::build_providers(*harness, options);
        for (const char* name : {"resumes", "letters", "others"}) {
            apogee::embedstore::Store store{apogee::commands::collection_path(name)};
            store.replace_source((home.path() / "docs" / "a.md").string(), {"one", "two"});
            store.replace_source((home.path() / "docs" / "b.md").string(), {"three"});
        }
    }

    [[nodiscard]] CapabilityInputs inputs() const {
        CapabilityInputs in;
        in.config = &config;
        in.harness = harness.get();
        in.version = "9.9.9";
        return in;
    }
};

std::vector<std::string> names(const nlohmann::json& list, const char* key = "name") {
    std::vector<std::string> out;
    for (const nlohmann::json& entry : list) {
        out.push_back(entry.at(key).get<std::string>());
    }
    std::sort(out.begin(), out.end());
    return out;
}

const nlohmann::json* entry(const nlohmann::json& list, std::string_view name) {
    for (const nlohmann::json& one : list) {
        if (one.at("name") == name) {
            return &one;
        }
    }
    return nullptr;
}

}  // namespace

TEST_CASE("an unscoped document lists everything the config has, by name only",
          "[operations][capabilities][59g]") {
    const World world;
    CapabilityInputs in = world.inputs();
    in.tools = {CapabilityTool{.name = "read_file",
                               .description = "Reads a file",
                               .input_schema = {{"type", "object"}},
                               .read_only = true}};
    in.commands = {"models list", "models info", "embed list", "chat"};
    const nlohmann::json doc = capability_document(in);

    CHECK(doc.at("object") == "capabilities");
    CHECK(doc.at("protocol_version") == apogee::commands::kMachineProtocolVersion);
    CHECK(doc.at("schema") == std::string{apogee::commands::kMachineSchemaVersion});
    CHECK(doc.at("version") == "9.9.9");
    CHECK(doc.at("caller") == nlohmann::json{{"kind", "local"}});

    // Every backend that built; the one that could not is named in problems.
    std::vector<std::string> expected{"mock", "mock2"};
    if (apogee::backends::llama_available()) {
        expected = {"blind", "mock", "mock2", "seeing"};
    }
    CHECK(names(doc.at("backends")) == expected);
    bool cloud_said = false;
    for (const nlohmann::json& problem : doc.at("problems")) {
        cloud_said =
            cloud_said || (problem.at("kind") == "backend" && problem.at("name") == "cloud");
    }
    CHECK(cloud_said);
    const nlohmann::json* mock = entry(doc.at("backends"), "mock");
    REQUIRE(mock != nullptr);
    CHECK(mock->at("type") == "mock");
    CHECK(mock->at("kind") == "local");
    CHECK(mock->at("model") == "mock-1");
    CHECK(mock->at("default") == true);
    CHECK(mock->at("generates") == true);
    // From the Harness's own probes, never a switch over types.
    CHECK(mock->at("embeds") == world.harness->can_embed("mock"));
    CHECK(mock->at("sees") == world.harness->accepts_images("mock"));
    // No OpenAI door serves a local caller.
    CHECK(mock->at("openai") == false);
    CHECK(entry(doc.at("backends"), "mock2")->at("default") == false);

    // The collections on disk with their counts; the graphs from the config.
    CHECK(names(doc.at("collections")) == std::vector<std::string>{"letters", "others", "resumes"});
    const nlohmann::json* resumes = entry(doc.at("collections"), "resumes");
    REQUIRE(resumes != nullptr);
    CHECK(resumes->at("chunks") == 3);
    CHECK(resumes->at("sources") == 2);
    CHECK(resumes->at("graph") == false);
    CHECK(names(doc.at("graphs")) == std::vector<std::string>{"mine", "work"});
    CHECK(entry(doc.at("graphs"), "work")->at("collections") ==
          nlohmann::json::array({"resumes", "letters"}));

    // Tools as handed in; enabled MCP servers named, never enumerated.
    CHECK(names(doc.at("tools")) == std::vector<std::string>{"read_file"});
    CHECK(doc.at("tools")[0].at("read_only") == true);
    CHECK(names(doc.at("mcp_servers")) == std::vector<std::string>{"files"});

    // The recipes and agents this install has.
    std::vector<std::string> recipes;
    for (const auto& one : apogee::tasks::recipe_book(apogee::harness::recipes_dir()).recipes) {
        recipes.push_back(one.recipe.name);
    }
    std::sort(recipes.begin(), recipes.end());
    REQUIRE_FALSE(recipes.empty());
    CHECK(names(doc.at("recipes")) == recipes);
    for (const nlohmann::json& recipe : doc.at("recipes")) {
        CHECK_FALSE(recipe.contains("path"));
        CHECK_FALSE(recipe.contains("goal"));
        CHECK(recipe.at("tools").is_boolean());
    }
    std::vector<std::string> agents;
    for (const auto& agent : apogee::harness::all_agents(world.config)) {
        agents.push_back(agent.name);
    }
    std::sort(agents.begin(), agents.end());
    CHECK(names(doc.at("agents")) == agents);
    for (const nlohmann::json& agent : doc.at("agents")) {
        CHECK_FALSE(agent.contains("prompts"));
        CHECK_FALSE(agent.contains("save_dir"));
        CHECK(agent.at("output_schema").is_boolean());
    }

    // Each family with its leaves.
    CHECK(doc.at("commands") == nlohmann::json::parse(R"([{"family":"chat","leaves":["chat"]},
                                    {"family":"embed","leaves":["embed list"]},
                                    {"family":"models","leaves":["models list","models info"]}])"));

    // No path into the home, no source file name.
    const std::string text = doc.dump();
    CHECK(text.find(world.home.path().string()) == std::string::npos);
    CHECK(text.find("a.md") == std::string::npos);
    CHECK(text.find("mmproj") == std::string::npos);

    // The document validates against its definition.
    const std::vector<std::string> violations = apogee::testing::schema_violations(
        apogee::commands::machine_schema(), "capability_document", doc);
    INFO(nlohmann::json(violations).dump());
    CHECK(violations.empty());
}

TEST_CASE("a local model reports whether it sees from its configured projector, loading nothing",
          "[operations][capabilities][59g]") {
    const World world;
    if (!apogee::backends::llama_available()) {
        // Without llama.cpp both entries cannot be built: left out, and said.
        const nlohmann::json doc = capability_document(world.inputs());
        CHECK(entry(doc.at("backends"), "seeing") == nullptr);
        std::set<std::string> said;
        for (const nlohmann::json& problem : doc.at("problems")) {
            said.insert(problem.value("name", std::string{}));
        }
        CHECK(said.contains("seeing"));
        CHECK(said.contains("blind"));
        return;
    }
    const nlohmann::json doc = capability_document(world.inputs());
    REQUIRE(entry(doc.at("backends"), "seeing") != nullptr);
    CHECK(entry(doc.at("backends"), "seeing")->at("sees") == true);
    CHECK(entry(doc.at("backends"), "blind")->at("sees") == false);
    CHECK(entry(doc.at("backends"), "seeing")->at("kind") == "local");
    CHECK(entry(doc.at("backends"), "seeing")->at("generates") == true);
    // A local entry runs the weights at its path: no model name to carry.
    CHECK_FALSE(entry(doc.at("backends"), "seeing")->contains("model"));
    // Nothing was loaded to answer.
    CHECK(world.harness->held().empty());
}

TEST_CASE("a scope leaves out what it does not name -- absent, never denied",
          "[operations][capabilities][59g]") {
    const World world;
    CapabilityInputs in = world.inputs();
    in.caller = {.kind = "app", .name = "portfolio"};
    in.served = {"mock", "mock2"};
    in.default_backend = "mock2";
    in.commands = {"models list"};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    scope.collections = {"resumes"};
    scope.tasks = {"recipe:digest-folder"};
    in.scope = scope;
    const nlohmann::json doc = capability_document(in);

    CHECK(doc.at("caller") == nlohmann::json{{"kind", "app"}, {"name", "portfolio"}});
    CHECK(names(doc.at("backends")) == std::vector<std::string>{"mock"});
    CHECK(entry(doc.at("backends"), "mock")->at("openai") == true);
    // The server's default is outside the scope: the scope's first served
    // backend is where a request naming none lands.
    CHECK(entry(doc.at("backends"), "mock")->at("default") == true);
    CHECK(names(doc.at("collections")) == std::vector<std::string>{"resumes"});
    // Only a graph whose every collection is in the scope.
    CHECK(names(doc.at("graphs")) == std::vector<std::string>{"mine"});
    CHECK(names(doc.at("recipes")) == std::vector<std::string>{"digest-folder"});
    CHECK(doc.at("agents").empty());
    CHECK(doc.at("mcp_servers").empty());
    CHECK(doc.at("tools").empty());
    CHECK(names(doc.at("commands"), "family") == std::vector<std::string>{"models"});
    // Nothing out of scope is named anywhere, problems included.
    const std::string text = doc.dump();
    for (const char* absent :
         {"mock2", "letters", "others", "work", "cloud", "seeing", "blind", "files", "denied"}) {
        INFO(absent);
        CHECK(text.find(absent) == std::string::npos);
    }
    // Every list is present, empty or not.
    for (const char* list : {"backends", "collections", "graphs", "tools", "mcp_servers", "recipes",
                             "agents", "commands", "problems"}) {
        INFO(list);
        CHECK(doc.at(list).is_array());
    }
    CHECK(apogee::testing::schema_violations(apogee::commands::machine_schema(),
                                             "capability_document", doc)
              .empty());

    // An agent kind brings its agent; an empty scope brings nothing.
    const std::vector<apogee::harness::NamedAgent> all = apogee::harness::all_agents(world.config);
    REQUIRE_FALSE(all.empty());
    scope.tasks = {"agent:" + all.front().name};
    in.scope = scope;
    CHECK(names(capability_document(in).at("agents")) ==
          std::vector<std::string>{all.front().name});
    in.scope = apogee::secrets::AppScope{};
    const nlohmann::json empty = capability_document(in);
    for (const char* list : {"backends", "collections", "graphs", "recipes", "agents"}) {
        INFO(list);
        CHECK(empty.at(list).empty());
    }
}
