#include "operations/read_views.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/config.h"
#include "harness/roles.h"
#include "secrets/devices.h"
#include "support/env_guard.h"
#include "tools/toolsets.h"

/// A role's view (65b): the one builder `GET /v1/admin/backends`' `roles` and
/// `models status`'s `roles` both read, so the two doors say one word per rung.
namespace {

using apogee::harness::Config;
using apogee::harness::ModelRole;
using apogee::harness::Resolution;
using apogee::harness::ResolvedFrom;
using apogee::operations::resolved_from_word;
using apogee::operations::role_entry;
using apogee::operations::role_view;

Config clerk_default() {
    return apogee::harness::parse_config(
        "models:\n  default: clerk\n  default_utility: ghost\nbackends:\n  clerk:\n    type: "
        "mock\n",
        "<test>");
}

}  // namespace

TEST_CASE("each rung has its one machine word, as the admin plane has served it",
          "[operations][read_views][roles]") {
    // Stable words: a new rung adds one, never renames one.
    const std::vector<std::pair<ResolvedFrom, std::string_view>> words{
        {ResolvedFrom::Nothing, "nothing"},          {ResolvedFrom::Override, "override"},
        {ResolvedFrom::EntryBackend, "entry"},       {ResolvedFrom::Suite, "suite"},
        {ResolvedFrom::RolePointer, "role_pointer"}, {ResolvedFrom::Conversation, "conversation"},
        {ResolvedFrom::Default, "default"},
    };
    for (const auto& [from, word] : words) {
        CHECK(resolved_from_word(from) == word);
        const nlohmann::json view = role_view(Resolution{.key = "k", .from = from});
        CHECK(view == nlohmann::json{{"backend", "k"}, {"from", std::string{word}}});
    }
}

TEST_CASE("a role's view resolves through the one resolver, its keys as the admin plane serves",
          "[operations][read_views][roles]") {
    const Config config = clerk_default();
    CHECK(role_view(config, ModelRole::Chat) ==
          nlohmann::json{{"backend", "clerk"}, {"from", "default"}});
    CHECK(role_view(config, ModelRole::Utility) ==
          nlohmann::json{{"backend", "ghost"}, {"from", "role_pointer"}});
    // Nothing configured: an empty key, as the route has always said it.
    CHECK(role_view(Config{}, ModelRole::Embedding) ==
          nlohmann::json{{"backend", ""}, {"from", "nothing"}});
}

TEST_CASE("a role's entry is its view, named, with configured and helper as data",
          "[operations][read_views][roles]") {
    const Config config = clerk_default();
    const auto entry = [&](ModelRole role) {
        return role_entry(config, role, apogee::harness::resolve_backend(config, {.role = role}));
    };
    CHECK(entry(ModelRole::Chat) ==
          nlohmann::json{
              {"role", "chat"}, {"backend", "clerk"}, {"from", "default"}, {"configured", true}});
    CHECK(entry(ModelRole::Extraction) == nlohmann::json{{"role", "extraction"},
                                                         {"backend", "clerk"},
                                                         {"from", "default"},
                                                         {"configured", true}});
    // A pointer at a backend the config lacks: named, not configured.
    CHECK(entry(ModelRole::Utility) == nlohmann::json{{"role", "utility"},
                                                      {"backend", "ghost"},
                                                      {"from", "role_pointer"},
                                                      {"configured", false},
                                                      {"helper", true}});
    CHECK(entry(ModelRole::Vision).at("helper") == true);
    CHECK(entry(ModelRole::Transcription).at("helper") == true);
    // Nothing resolved: the backend is null, never an empty name.
    const Config empty;
    CHECK(role_entry(empty, ModelRole::Embedding,
                     apogee::harness::resolve_backend(empty, {.role = ModelRole::Embedding})) ==
          nlohmann::json{{"role", "embedding"},
                         {"backend", nullptr},
                         {"from", "nothing"},
                         {"configured", false}});
    // Every rung reaches the entry as the view says it.
    CHECK(role_entry(config, ModelRole::Vision,
                     Resolution{.key = "clerk", .from = ResolvedFrom::Conversation})
              .at("from") == "conversation");
}

// ---------------------------------------------------------------------------
// What a local admin screen reads (62h): the policy documents and the device,
// app and pending documents, one builder each for the CLI and its route.
// ---------------------------------------------------------------------------

namespace {

/// The spike's drift fixture: `permissions.write_file` absent, an invalid
/// host listed.
Config drift_fixture() {
    return apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\npermissions:\n"
        "  run_shell: deny\n  delete_note: allow\n  custom_tool: allow\ntools:\n"
        "  allowed_hosts:\n    - docs.python.org\n    - https://example.com/path\n",
        "<test>");
}

std::string all_text(const nlohmann::json& document) {
    return document.dump();
}

}  // namespace

TEST_CASE("the permissions document lists every destructive tool at its level, then the rest",
          "[operations][read_views][62h]") {
    const nlohmann::json document = apogee::operations::permissions_document(
        drift_fixture(), apogee::tools::destructive_tool_names(), nlohmann::json::array());
    CHECK(document["object"] == "list");
    CHECK(document["drift"] == nlohmann::json::array());
    const nlohmann::json& data = document["data"];
    REQUIRE(data.is_array());
    REQUIRE(data.size() >= 2);
    // write_file is unlisted in the file and still said, at its effective ask.
    CHECK(data[0] == nlohmann::json{{"level", "ask"}, {"tool", "write_file"}});
    bool custom = false;
    bool shell_denied = false;
    for (const nlohmann::json& row : data) {
        custom = custom || (row["tool"] == "custom_tool" && row["level"] == "allow");
        shell_denied = shell_denied || (row["tool"] == "run_shell" && row["level"] == "deny");
    }
    CHECK(custom);
    CHECK(shell_denied);
    // An unlisted key comes after every destructive tool, never among them.
    const std::size_t destructive = apogee::tools::destructive_tool_names().size();
    for (std::size_t i = 0; i < destructive; ++i) {
        CHECK(data[i]["tool"] != "custom_tool");
    }
}

TEST_CASE("the allowed-hosts document marks each host valid or not, in the file's order",
          "[operations][read_views][62h]") {
    const nlohmann::json document =
        apogee::operations::allowed_hosts_document(drift_fixture(), nlohmann::json::array());
    CHECK(
        document.dump() ==
        R"({"data":[{"host":"docs.python.org","valid":true},{"host":"https://example.com/path","valid":false}],"drift":[],"object":"list"})");
}

TEST_CASE("the pending and pair documents carry no secret field, and the lists keep data apart",
          "[operations][read_views][devices][62h]") {
    const apogee::testing::TempDir home{"read-views-devices-" +
                                        std::to_string(std::random_device{}())};
    apogee::secrets::DeviceRegistry registry{home.path() / "devices.json"};
    // Absent: empty lists, and no file made.
    CHECK(apogee::operations::devices_document(registry) ==
          nlohmann::json{{"object", "list"},
                         {"data", nlohmann::json::array()},
                         {"pending", nlohmann::json::array()}});
    CHECK(apogee::operations::pairings_document(registry)["data"] == nlohmann::json::array());
    CHECK_FALSE(std::filesystem::exists(registry.path()));

    (void)registry.add("phone", "phone",
                       "apd_00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff");
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    const auto minted = registry.begin_app_pairing("ABCDE-FGHJK", "SECRETSECRETSECRETSECRET77",
                                                   "portfolio", "phone", scope);
    const nlohmann::json devices = apogee::operations::devices_document(registry);
    REQUIRE(devices["data"].size() == 1);
    CHECK(devices["data"][0]["name"] == "phone");
    REQUIRE(devices["pending"].size() == 1);
    const nlohmann::json& row = devices["pending"][0];
    CHECK(row["object"] == "pairing");
    CHECK(row["id"] == minted.id);
    CHECK(row["kind"] == "app");
    CHECK(row["name"] == "portfolio");
    CHECK(row["on"] == "phone");
    CHECK(row["scope"]["backends"] == nlohmann::json::array({"mock"}));
    CHECK(row["state"] == "waiting");
    CHECK(row["paired_as"].is_null());
    CHECK(row["attempts_left"] == apogee::secrets::kPairingAttempts);
    CHECK(row["created"].is_string());
    CHECK(row["expires"].is_string());
    for (const char* key : {"code", "secret", "code_sha256", "secret_sha256", "qr_payload"}) {
        CHECK_FALSE(row.contains(key));
    }
    const std::string text = all_text(devices) +
                             all_text(apogee::operations::apps_document(registry)) +
                             all_text(apogee::operations::pairings_document(registry));
    CHECK(text.find("ABCDE") == std::string::npos);
    CHECK(text.find("SECRETSECRET") == std::string::npos);
    CHECK(text.find(apogee::secrets::pairing_verifier("ABCDE-FGHJK")) == std::string::npos);
    // A device's pairing has no `on` and no `scope`: null, never absent.
    (void)registry.begin_pairing("22222-22222", "", "");
    const nlohmann::json pairings = apogee::operations::pairings_document(registry);
    REQUIRE(pairings["data"].size() == 2);
    CHECK(pairings["data"][1]["name"].is_null());
    CHECK(pairings["data"][1]["on"].is_null());
    CHECK(pairings["data"][1]["scope"].is_null());
    // The apps document carries the app-kind rows alone.
    CHECK(apogee::operations::apps_document(registry)["pending"].size() == 1);
}

TEST_CASE("an app's view says what it asked for beside what was approved",
          "[operations][read_views][apps][62h]") {
    apogee::secrets::DeviceView app{.name = "portfolio", .kind = "app", .device = "this machine"};
    app.scope = apogee::secrets::AppScope{.backends = {"mock"}};
    nlohmann::json view = apogee::operations::app_json(app);
    CHECK(view["object"] == "app");
    CHECK(view["requested"].is_null());
    CHECK(view["asks_for"] == apogee::secrets::app_scope_to_json(apogee::secrets::AppScope{}));
    app.requested = apogee::secrets::AppScope{.backends = {"mock", "other"}, .tools = {"write"}};
    view = apogee::operations::app_json(app);
    CHECK(view["requested"]["backends"] == nlohmann::json::array({"mock", "other"}));
    CHECK(view["asks_for"]["backends"] == nlohmann::json::array({"other"}));
    CHECK(view["asks_for"]["tools"] == nlohmann::json::array({"write"}));
    // 59f's field is kept beside it.
    CHECK(view["requested_scope"] == view["requested"]);
}
