#include "cli/capabilities_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "embedstore/store.h"
#include "machine/protocol.h"
#include "operations/collections.h"
#include "secrets/devices.h"
#include "support/cli_home.h"
#include "support/schema_subset.h"

/// `apogee __capabilities` (59g): the unscoped capability document on
/// stdout and nothing else, built from the config and the stores alone --
/// never the device registry, a scope or the TLS identity.
namespace {

constexpr std::string_view kConfig = R"(models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
  mock2:
    type: mock
    system_prompt: "planted system prompt"
)";

}  // namespace

TEST_CASE("__capabilities prints one unscoped JSON document on stdout",
          "[cli][capabilities][59g]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    {
        apogee::embedstore::Store store{apogee::commands::collection_path("resumes")};
        store.replace_source((home.home() / "cv.md").string(), {"one"});
    }
    std::string out;
    std::string err;
    REQUIRE(home.run({"__capabilities"}, &out, &err) == 0);
    INFO(err);
    const nlohmann::json doc = nlohmann::json::parse(out, nullptr, false);
    REQUIRE(doc.is_object());
    CHECK(doc.at("caller") == nlohmann::json{{"kind", "local"}});
    std::vector<std::string> backends;
    for (const nlohmann::json& backend : doc.at("backends")) {
        backends.push_back(backend.at("name").get<std::string>());
        CHECK(backend.at("generates") == true);
        CHECK(backend.at("embeds").is_boolean());
        CHECK(backend.at("sees").is_boolean());
    }
    CHECK(backends == std::vector<std::string>{"mock", "mock2"});
    REQUIRE(doc.at("collections").size() == 1);
    CHECK(doc.at("collections")[0] ==
          nlohmann::json{{"name", "resumes"}, {"chunks", 1}, {"sources", 1}, {"graph", false}});
    CHECK_FALSE(doc.at("recipes").empty());
    CHECK_FALSE(doc.at("agents").empty());
    // The tools a `--tools` run offers here, never dialling a server.
    CHECK_FALSE(doc.at("tools").empty());
    // Every family a local caller can type; the hidden plumbing is no family.
    bool models = false;
    for (const nlohmann::json& family : doc.at("commands")) {
        CHECK_FALSE(family.at("family").get<std::string>().starts_with("__"));
        models = models || family.at("family") == "models";
    }
    CHECK(models);
    // No path into the home, no source name, no prompt.
    CHECK(out.find(home.home().string()) == std::string::npos);
    CHECK(out.find("cv.md") == std::string::npos);
    CHECK(out.find("planted system prompt") == std::string::npos);
    CHECK(apogee::testing::schema_violations(apogee::commands::machine_schema(),
                                             "capability_document", doc)
              .empty());
}

TEST_CASE("__capabilities reads no registry, scope or identity: absent or unreadable alike",
          "[cli][capabilities][anti_goal][59g]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const auto read = [&]() {
        std::string out;
        std::string err;
        const int code = home.run({"__capabilities"}, &out, &err);
        CHECK(err.find("registry") == std::string::npos);
        CHECK(err.find("scope") == std::string::npos);
        return std::to_string(code) + "|" + out;
    };
    const auto complete = [&]() {
        std::string out;
        std::string err;
        const int code = home.run({"complete", "-q", "hello"}, &out, &err);
        return std::to_string(code) + "|" + out;
    };
    const std::string absent = read();
    const std::string answered = complete();
    REQUIRE(absent.starts_with("0|"));
    // A registry that cannot be read and a TLS identity that is not one.
    const std::filesystem::path registry = apogee::secrets::devices_path(home.config_path());
    std::filesystem::create_directories(registry.parent_path());
    std::ofstream{registry} << "{not json";
    std::filesystem::create_directories(home.config_path().parent_path() / "tls");
    std::ofstream{home.config_path().parent_path() / "tls" / "identity-key.pem"} << "not a key";
    CHECK(read() == absent);
    CHECK(complete() == answered);
    std::ifstream in{registry};
    std::string kept;
    std::getline(in, kept);
    CHECK(kept == "{not json");
}
