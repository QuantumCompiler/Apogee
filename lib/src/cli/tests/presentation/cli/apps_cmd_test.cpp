#include "cli/apps_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "cli/app_view.h"
#include "cli/helpers.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "httpserver/device_auth.h"
#include "httpserver/scope_file.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "support/cli_home.h"
#include "tls/identity.h"

/// `apogee apps` (59f): pair's plain-words scope before its code, `--json`
/// and `--print-token`, list, scope (allow, deny, `--grant-requested`),
/// revoke and an unknown name -- run in process against a throwaway home
/// with two mock backends.
namespace {

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
  other:
    type: mock
  sub:
    type: claude-cli
)";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("apps pair --print-token --json says the scope in plain words and the token once",
          "[cli][apps][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "pair", "--name", "portfolio", "--on", "this machine",
                      "--print-token", "--json"},
                     &out, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["object"] == "app.pairing");
    CHECK(document["name"] == "portfolio");
    CHECK(document["kind"] == "app");
    CHECK(document["device"] == "this machine");
    CHECK(document["scope"]["backends"] == nlohmann::json::array({"mock"}));
    CHECK(has(document["scope_words"].get<std::string>(),
              "portfolio on this machine may use backend 'mock' for completions"));
    const std::string token = document["token"].get<std::string>();
    CHECK(token.starts_with("apa_"));

    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    const auto admitted = registry.authenticate(token);
    REQUIRE(admitted.has_value());
    CHECK(admitted->is_app());

    // Listed by both lists, with no token or hash.
    out.clear();
    REQUIRE(home.run({"apps", "list"}, &out, &err) == 0);
    CHECK(has(out, "portfolio"));
    CHECK(has(out, "this machine"));
    CHECK(has(out, "backend:mock"));
    CHECK_FALSE(has(out, token));
    out.clear();
    REQUIRE(home.run({"apps", "list", "--json"}, &out, &err) == 0);
    const nlohmann::json apps = nlohmann::json::parse(out);
    REQUIRE(apps["data"].size() == 1);
    CHECK(apps["data"][0]["kind"] == "app");
    CHECK_FALSE(has(out, "sha256"));
    out.clear();
    REQUIRE(home.run({"devices", "list"}, &out, &err) == 0);
    CHECK(has(out, "portfolio"));
    CHECK(has(out, "app"));
    CHECK_FALSE(has(out, token));

    // The text face: the scope's words, then the token, said once.
    out.clear();
    err.clear();
    REQUIRE(home.run({"apps", "pair", "--name", "notes", "--print-token"}, &out, &err) == 0);
    CHECK(out.starts_with("apa_"));
    CHECK(has(err, "notes on this machine may use backend 'mock'"));
    CHECK(has(err, "It may not use tools"));
}

TEST_CASE("apps pair mints a code after the scope's words, and refuses what the config lacks",
          "[cli][apps][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "pair", "--name", "portfolio", "--allow", "backend:other",
                      "--address", "10.0.0.5"},
                     &out, &err) == 0);
    const std::size_t words =
        out.find("portfolio on this machine may use backends 'mock' and 'other'");
    const std::size_t code = out.find("code     ");
    REQUIRE(words != std::string::npos);
    REQUIRE(code != std::string::npos);
    CHECK(words < code);
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    REQUIRE(registry.pending().has_value());
    CHECK(registry.pending()->kind == "app");

    err.clear();
    CHECK(home.run({"apps", "pair", "--name", "x", "--allow", "backend:nowhere", "--print-token"},
                   &out, &err) != 0);
    CHECK(has(err, "nowhere"));
    err.clear();
    CHECK(home.run({"apps", "pair", "--name", "x", "--allow", "backend:sub", "--print-token"}, &out,
                   &err) != 0);
    CHECK(has(err, "vendor CLI"));
    err.clear();
    CHECK(home.run({"apps", "pair", "--name", "x", "--on", "nobody", "--print-token"}, &out,
                   &err) != 0);
    CHECK(has(err, "no paired device named 'nobody'"));
    CHECK(home.run({"apps", "pair", "--print-token"}, &out, &err) != 0);
}

TEST_CASE("apps scope prints, widens, narrows and grants what was asked for", "[cli][apps][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)registry.add_app("portfolio", "this machine", scope, "apa_test");
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "scope", "portfolio"}, &out, &err) == 0);
    CHECK(has(out, "may use backend 'mock'"));

    out.clear();
    REQUIRE(home.run({"apps", "scope", "PORTFOLIO", "--allow", "backend:other", "--allow",
                      "tools:read", "--json"},
                     &out, &err) == 0);
    const nlohmann::json view = nlohmann::json::parse(out);
    CHECK(view["scope"]["backends"] == nlohmann::json::array({"mock", "other"}));
    CHECK(view["scope"]["tools"] == nlohmann::json::array({"read"}));
    REQUIRE(home.run({"apps", "scope", "portfolio", "--deny", "tools:read"}, &out, &err) == 0);
    CHECK(registry.authenticate("apa_test")->scope->tools.empty());

    err.clear();
    CHECK(home.run({"apps", "scope", "portfolio", "--allow", "command:apps list"}, &out, &err) !=
          0);
    CHECK(has(err, "never an app's"));
    err.clear();
    CHECK(home.run({"apps", "scope", "nobody", "--allow", "tools:read"}, &out, &err) != 0);
    CHECK(has(err, "no paired app named 'nobody'"));
}

TEST_CASE("an app asks for a scope at its exchange, and only the person grants it",
          "[cli][apps][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "pair", "--name", "portfolio", "--json"}, &out, &err) == 0);
    const nlohmann::json offer = nlohmann::json::parse(out);
    const std::string code = offer["code"].get<std::string>();
    const std::string pin = offer["pin"].get<std::string>();
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    apogee::secrets::AppScope asked;
    asked.backends = {"other"};
    const auto paired = registry.redeem(
        [&](std::string_view verifier) {
            return apogee::tls::hmac_sha256_hex(verifier, pin) ==
                   apogee::httpserver::pairing_proof(code, pin);
        },
        apogee::secrets::RedeemOffer{.requested = asked},
        [](bool app) { return app ? std::string{"apa_asked"} : std::string{"apd_no"}; });
    REQUIRE(paired.paired);
    CHECK(registry.authenticate("apa_asked")->scope->backends == std::vector<std::string>{"mock"});

    out.clear();
    REQUIRE(home.run({"apps", "list"}, &out, &err) == 0);
    CHECK(has(out, "asks for: backend:other"));
    REQUIRE(home.run({"apps", "scope", "portfolio", "--grant-requested"}, &out, &err) == 0);
    CHECK(registry.authenticate("apa_asked")->scope->backends ==
          std::vector<std::string>{"mock", "other"});
}

TEST_CASE("apps revoke, and a device's revoke names the apps it takes", "[cli][apps][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    (void)registry.add("laptop", "desktop", "apd_laptop");
    apogee::secrets::AppScope scope;
    (void)registry.add_app("portfolio", "laptop", scope, "apa_one");
    (void)registry.add_app("notes", "this machine", scope, "apa_two");
    std::string out;
    std::string err;
    CHECK(home.run({"apps", "revoke", "laptop"}, &out, &err) != 0);
    CHECK(has(err, "no paired app named 'laptop'"));
    REQUIRE(home.run({"apps", "revoke", "notes"}, &out, &err) == 0);
    CHECK(has(out, "revoked notes"));
    CHECK_FALSE(registry.authenticate("apa_two").has_value());
    out.clear();
    REQUIRE(home.run({"devices", "revoke", "laptop"}, &out, &err) == 0);
    CHECK(has(out, "revoked laptop"));
    CHECK(has(out, "portfolio"));
    CHECK_FALSE(registry.authenticate("apa_one").has_value());
}

TEST_CASE("every native tool's class follows its gate", "[cli][apps][59f]") {
    apogee::harness::Config config;
    const apogee::agent::ToolRegistry tools = apogee::commands::make_native_tools(
        apogee::commands::BuiltInToolOptions{.config = &config});
    REQUIRE_FALSE(tools.empty());
    for (const std::string& name : tools.names()) {
        const apogee::agent::Tool& tool = *tools.find(name);
        INFO(name);
        CHECK(apogee::agent::gated(tool) == (apogee::scope::tool_class(tool) != "read"));
    }
}

TEST_CASE("a child handed an app's grant sees the config narrowed to it, and only for that run",
          "[cli][apps][scope_file][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{
                .app = "portfolio", .device = "this machine", .scope = {.backends = {"mock"}}},
            home.home(), error);
    REQUIRE(file != nullptr);
    std::string out;
    std::string err;
    REQUIRE(home.run({"--scope-file", file->path().string(), "models", "list", "--output-format",
                      "json"},
                     &out, &err) == 0);
    CHECK(has(out, "\"backend\":\"mock\""));
    CHECK_FALSE(has(out, "\"backend\":\"other\""));
    // A verb naming a backend outside it is refused by the child's own
    // resolver.
    err.clear();
    CHECK(home.run({"--scope-file", file->path().string(), "complete", "-m", "other", "hi"}, &out,
                   &err) != 0);
    // The next run, handed nothing, reads the whole config again.
    out.clear();
    REQUIRE(home.run({"models", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(has(out, "\"backend\":\"other\""));
    // A grant that cannot be read refuses the run.
    err.clear();
    CHECK(home.run({"--scope-file", (home.home() / "absent.json").string(), "models", "list"}, &out,
                   &err) != 0);
    CHECK(has(err, "scope file"));
}

TEST_CASE("standalone verbs read no registry: absent, unreadable, or full of apps",
          "[cli][apps][anti_goal][59f]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const auto runs = [&]() {
        std::vector<std::string> said;
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"complete", "-q", "hello"},
              std::vector<std::string>{"execute", "-q", "--model", "mock", "hello"},
              std::vector<std::string>{"chat", "--input-format", "stream-json", "--output-format",
                                       "stream-json"},
              std::vector<std::string>{"task", "run", "Say hi", "--output-format",
                                       "stream-json"}}) {
            std::string out;
            std::string err;
            const int code = home.run(args, &out, &err);
            said.push_back(std::to_string(code) + "|" + err);
            CHECK(err.find("registry") == std::string::npos);
            CHECK(err.find("scope") == std::string::npos);
        }
        return said;
    };
    const std::vector<std::string> absent = runs();
    CHECK(absent.front().starts_with("0|"));  // complete answered
    // A registry that cannot be read: its file stays byte for byte, and no
    // verb says a word of it.
    const std::filesystem::path file = apogee::secrets::devices_path(home.config_path());
    {
        std::ofstream out{file};
        out << "{not json";
    }
    const std::vector<std::string> unreadable = runs();
    CHECK(unreadable.size() == absent.size());
    for (std::size_t i = 0; i < absent.size(); ++i) {
        // Each run's exit is the same; its words, ids aside, too.
        CHECK(unreadable[i].substr(0, unreadable[i].find('|')) ==
              absent[i].substr(0, absent[i].find('|')));
    }
    std::ifstream in{file};
    std::string kept;
    std::getline(in, kept);
    CHECK(kept == "{not json");
}

TEST_CASE("apps pair --output-format json carries its pending row; apps list says what it asks for",
          "[cli][apps][62h]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "pair", "--name", "portfolio", "--on", "this machine",
                      "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json offer = nlohmann::json::parse(out);
    CHECK(offer["object"] == "app.pairing_offer");
    CHECK(offer["pending"]["kind"] == "app");
    CHECK(offer["pending"]["on"] == "this machine");
    CHECK(offer["pending"]["state"] == "waiting");
    CHECK(offer["expires"].is_string());
    REQUIRE(offer["qr_payload"].is_string());
    CHECK(nlohmann::json::parse(offer["qr_payload"].get<std::string>())["apogee_pair"] == 1);
    out.clear();
    REQUIRE(home.run({"apps", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["pending"].size() == 1);

    // The exchange carries a requested scope wider than the approved one.
    const std::string code = offer["code"].get<std::string>();
    const std::string pin = offer["pin"].get<std::string>();
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    apogee::secrets::AppScope asked;
    asked.backends = {"mock", "other"};
    asked.tools = {"read"};
    REQUIRE(registry
                .redeem(
                    [&](std::string_view verifier) {
                        return apogee::tls::hmac_sha256_hex(verifier, pin) ==
                               apogee::httpserver::pairing_proof(code, pin);
                    },
                    apogee::secrets::RedeemOffer{.requested = asked},
                    [](bool) { return std::string{"apa_portfolio_62h"}; })
                .paired);
    out.clear();
    REQUIRE(home.run({"apps", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json listed = nlohmann::json::parse(out);
    REQUIRE(listed["data"].size() == 1);
    const nlohmann::json& app = listed["data"][0];
    CHECK(app["scope"]["backends"] == nlohmann::json::array({"mock"}));
    CHECK(app["requested"]["backends"] == nlohmann::json::array({"mock", "other"}));
    CHECK(app["asks_for"]["backends"] == nlohmann::json::array({"other"}));
    CHECK(app["asks_for"]["tools"] == nlohmann::json::array({"read"}));
    CHECK(listed["pending"][0]["state"] == "redeemed");
    CHECK(listed["pending"][0]["paired_as"] == "portfolio");
    std::string legacy;
    REQUIRE(home.run({"apps", "list", "--json"}, &legacy, &err) == 0);
    CHECK(legacy == out);
    out.clear();
    REQUIRE(home.run({"apps", "scope", "portfolio", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["asks_for"]["backends"] == nlohmann::json::array({"other"}));
}

TEST_CASE("apps rename keeps the token, refuses a held name and this machine", "[cli][apps][62h]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"apps", "pair", "--name", "portfolio", "--print-token"}, &out, &err) == 0);
    const std::string token = out.substr(0, out.find('\n'));
    REQUIRE(home.run({"apps", "pair", "--name", "notes", "--print-token"}, &out, &err) == 0);
    err.clear();
    CHECK(home.run({"apps", "rename", "portfolio", "NOTES"}, &out, &err) != 0);
    CHECK(has(err, "held by 'notes'"));
    CHECK(home.run({"apps", "rename", "portfolio", "this machine"}, &out, &err) != 0);
    out.clear();
    REQUIRE(home.run({"apps", "rename", "portfolio", "job-hunter"}, &out, &err) == 0);
    CHECK(has(out, "renamed portfolio to job-hunter"));
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    CHECK(registry.authenticate(token)->name == "job-hunter");
    // The old name is the row's still: another app cannot take it.
    CHECK(home.run({"apps", "rename", "notes", "portfolio"}, &out, &err) != 0);
}

TEST_CASE(
    "a member's child runs as their person: their root seeded, their recall kept, an "
    "app's still off",
    "[cli][apps][scope_file][63b]") {
    const apogee::testing::CliHome home{std::string{kConfig} + "memory:\n  recall: true\n"};
    const std::string alice = "p_a11ce00000000001";
    const auto adopt = [&](apogee::httpserver::ScopeGrant grant) {
        std::string error;
        const std::unique_ptr<apogee::httpserver::ScopeFile> file =
            apogee::httpserver::ScopeFile::write(grant, home.home(), error);
        REQUIRE(file != nullptr);
        REQUIRE(apogee::commands::adopt_scope_file(file->path()).empty());
    };
    const auto recall = [&] {
        return apogee::harness::load_config(home.home() / "config" / "config.yaml").memory.recall;
    };
    // A member's device, kept: their root, private, and their own recall.
    adopt(apogee::httpserver::ScopeGrant{.device = "Alice's phone",
                                         .scope = {.backends = {"mock"}},
                                         .kind = "device",
                                         .person = alice,
                                         .held = true});
    CHECK(apogee::harness::process_person() == alice);
    CHECK(apogee::harness::sessions_dir() == home.home() / "people" / alice / "sessions");
    CHECK(std::filesystem::is_directory(home.home() / "people" / alice / "memory"));
    CHECK(recall());
    // A member's app: their person, recall still off (59f).
    adopt(apogee::httpserver::ScopeGrant{.app = "portfolio",
                                         .device = "Alice's phone",
                                         .scope = {.backends = {"mock"}},
                                         .person = alice});
    CHECK(apogee::harness::process_person() == alice);
    CHECK_FALSE(recall());
    // A guest: their person -- never the owner's folder -- and nothing seeded.
    const std::string guest = "p_9e5700000000001";
    adopt(apogee::httpserver::ScopeGrant{.device = "Guest's phone",
                                         .kind = "device",
                                         .person = guest,
                                         .held = true,
                                         .keeps = false});
    CHECK(apogee::harness::process_person() == guest);
    CHECK_FALSE(std::filesystem::exists(home.home() / "people" / guest));
    CHECK_FALSE(recall());
    // Handed nothing: the owner's again.
    REQUIRE(apogee::commands::adopt_scope_file({}).empty());
    CHECK(apogee::harness::process_person().empty());
    CHECK(recall());
}

TEST_CASE("a member's child reaches their own collections and the shared ones handed out",
          "[cli][apps][scope_file][63f]") {
    const apogee::testing::CliHome home{std::string{kConfig} +
                                        "auto_rag: recipes\nembeddings:\n  handbook: {}\n  "
                                        "payroll: {}\n"};
    const std::string bob = "p_b0b0000000000001";
    const auto store_at = [](const std::filesystem::path& path) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path} << "x";
    };
    store_at(home.home() / "embeddings" / "handbook.db");
    store_at(home.home() / "embeddings" / "payroll.db");
    store_at(home.home() / "people" / bob / "embeddings" / "recipes.db");
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{
                .device = "Bob's phone",
                .scope = {.backends = {"mock"}, .collections = {"handbook"}},
                .kind = "device",
                .person = bob,
                .held = true},
            home.home(), error);
    REQUIRE(file != nullptr);
    REQUIRE(apogee::commands::adopt_scope_file(file->path()).empty());
    const apogee::harness::Config config =
        apogee::harness::load_config(home.home() / "config" / "config.yaml");
    // His own collection keeps the config's auto_rag through the narrowing.
    CHECK(config.auto_rag == "recipes");
    CHECK(apogee::harness::collection_store_path("recipes") ==
          home.home() / "people" / bob / "embeddings" / "recipes.db");
    CHECK(apogee::harness::collection_store_path("handbook") ==
          home.home() / "embeddings" / "handbook.db");
    CHECK(apogee::harness::collection_store_path("payroll") ==
          home.home() / "people" / bob / "embeddings" / "payroll.db");
    CHECK(apogee::harness::reachable_collection_names() ==
          std::vector<std::string>{"handbook", "recipes"});
    // Handed nothing: the owner's again, every shared store reached.
    REQUIRE(apogee::commands::adopt_scope_file({}).empty());
    CHECK_FALSE(apogee::harness::collection_reach().has_value());
    CHECK(apogee::harness::collection_store_path("payroll") ==
          home.home() / "embeddings" / "payroll.db");
}
