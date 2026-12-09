#include "httpserver/admin_devices.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <random>
#include <string>

#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "secrets/devices.h"
#include "support/env_guard.h"
#include "tasks/ledger.h"
#include "tasks/task.h"

/// `GET /v1/admin/devices` and `POST /v1/admin/devices/revoke` (59a): views
/// with no token or hash, and a revoke by the name in the body.
namespace {

constexpr std::string_view kToken =
    "apd_aaaabbbbccccddddeeeeffff00001111aaaabbbbccccddddeeeeffff00001111";

struct Fixture {
    apogee::testing::TempDir home{"admin-devices-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
};

apogee::httpserver::HttpRequest revoke_request(const nlohmann::json& body) {
    apogee::httpserver::HttpRequest out;
    out.method = "POST";
    out.path = "/v1/admin/devices/revoke";
    out.body = body.dump();
    return out;
}

}  // namespace

TEST_CASE("the listing carries views: name, kind and times, no token or hash",
          "[httpserver][admin][devices]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    const auto response = apogee::httpserver::admin_list_devices(fixture.registry);
    REQUIRE(response.status == 200);
    const nlohmann::json body = nlohmann::json::parse(response.body);
    REQUIRE(body["data"].size() == 1);
    const nlohmann::json& device = body["data"][0];
    CHECK(device["name"] == "phone");
    CHECK(device["kind"] == "phone");
    CHECK_FALSE(device["paired_at"].get<std::string>().empty());
    CHECK_FALSE(device["last_seen"].get<std::string>().empty());
    CHECK(response.body.find(kToken) == std::string::npos);
    CHECK(response.body.find(apogee::models::sha256_hex(kToken)) == std::string::npos);
    CHECK(response.body.find("sha256") == std::string::npos);
}

TEST_CASE("revoke takes the name from the body, ignoring case", "[httpserver][admin][devices]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "", kToken);
    CHECK(apogee::httpserver::admin_revoke_device(fixture.registry,
                                                  revoke_request({{"name", "nope"}}))
              .status == 404);
    CHECK(apogee::httpserver::admin_revoke_device(fixture.registry, revoke_request({})).status ==
          400);
    const auto revoked = apogee::httpserver::admin_revoke_device(
        fixture.registry, revoke_request({{"name", "PHONE"}}));
    CHECK(revoked.status == 200);
    CHECK(fixture.registry.list().empty());
    CHECK_FALSE(fixture.registry.authenticate(kToken).has_value());
}

// ---------------------------------------------------------------------------
// The app slice (59f): views, a scope edited by the same function `apps
// scope` calls, and a revoke -- each a name in the body, never the path.
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kAppToken =
    "apa_aaaabbbbccccddddeeeeffff00001111aaaabbbbccccddddeeeeffff00001111";

apogee::httpserver::HttpRequest post(std::string path, const nlohmann::json& body) {
    apogee::httpserver::HttpRequest out;
    out.method = "POST";
    out.path = std::move(path);
    out.body = body.dump();
    return out;
}

apogee::harness::Config two_mocks() {
    apogee::harness::Config config;
    config.backends["mock"].type = apogee::harness::BackendType::Mock;
    config.backends["other"].type = apogee::harness::BackendType::Mock;
    config.models.default_backend = "mock";
    return config;
}

}  // namespace

TEST_CASE("the app listing carries apps alone, with device and scope, no token or hash",
          "[httpserver][admin][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)fixture.registry.add_app("portfolio", "phone", scope, kAppToken);
    const auto response = apogee::httpserver::admin_list_apps(fixture.registry);
    REQUIRE(response.status == 200);
    const nlohmann::json body = nlohmann::json::parse(response.body);
    REQUIRE(body["data"].size() == 1);
    const nlohmann::json& app = body["data"][0];
    CHECK(app["object"] == "app");
    CHECK(app["name"] == "portfolio");
    CHECK(app["kind"] == "app");
    CHECK(app["device"] == "phone");
    CHECK(app["scope"]["backends"] == nlohmann::json::array({"mock"}));
    CHECK(response.body.find(kAppToken) == std::string::npos);
    CHECK(response.body.find("sha256") == std::string::npos);
    // `devices list` shows the app too, with its kind.
    const nlohmann::json devices =
        nlohmann::json::parse(apogee::httpserver::admin_list_devices(fixture.registry).body);
    CHECK(devices["data"].size() == 2);
    CHECK(devices["data"][1]["kind"] == "app");
}

TEST_CASE("an app's scope is edited by allow and deny, validated against the config",
          "[httpserver][admin][devices][59f]") {
    Fixture fixture;
    const apogee::harness::Config config = two_mocks();
    const apogee::scope::ApproveContext approve{.config = &config};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)fixture.registry.add_app("portfolio", "this machine", scope, kAppToken);

    const auto widened = apogee::httpserver::admin_scope_app(
        fixture.registry, approve,
        post("/v1/admin/apps/scope",
             {{"name", "PORTFOLIO"}, {"allow", {"backend:other", "tools:read"}}}));
    REQUIRE(widened.status == 200);
    CHECK(fixture.registry.authenticate(kAppToken)->scope->backends ==
          std::vector<std::string>{"mock", "other"});
    const auto denied = apogee::httpserver::admin_scope_app(
        fixture.registry, approve,
        post("/v1/admin/apps/scope", {{"name", "portfolio"}, {"deny", {"tools:read"}}}));
    REQUIRE(denied.status == 200);
    CHECK(fixture.registry.authenticate(kAppToken)->scope->tools.empty());

    // Nothing past the config, nothing malformed, and no such app.
    CHECK(apogee::httpserver::admin_scope_app(
              fixture.registry, approve,
              post("/v1/admin/apps/scope", {{"name", "portfolio"}, {"allow", {"backend:nobody"}}}))
              .status == 400);
    CHECK(apogee::httpserver::admin_scope_app(
              fixture.registry, approve,
              post("/v1/admin/apps/scope", {{"name", "portfolio"}, {"allow", {"weather:x"}}}))
              .status == 400);
    CHECK(apogee::httpserver::admin_scope_app(
              fixture.registry, approve,
              post("/v1/admin/apps/scope", {{"name", "nobody"}, {"allow", {"tools:read"}}}))
              .status == 404);
    CHECK(fixture.registry.authenticate(kAppToken)->scope->backends ==
          std::vector<std::string>{"mock", "other"});
}

TEST_CASE("an app is revoked by its name; a device's revoke names the apps it took",
          "[httpserver][admin][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    apogee::secrets::AppScope scope;
    (void)fixture.registry.add_app("portfolio", "phone", scope, kAppToken);
    (void)fixture.registry.add_app("notes", "this machine", scope, "apa_notes");
    CHECK(apogee::httpserver::admin_revoke_app(fixture.registry,
                                               post("/v1/admin/apps/revoke", {{"name", "phone"}}))
              .status == 404);
    CHECK(apogee::httpserver::admin_revoke_app(fixture.registry,
                                               post("/v1/admin/apps/revoke", {{"name", "notes"}}))
              .status == 200);
    const auto device = apogee::httpserver::admin_revoke_device(
        fixture.registry, revoke_request({{"name", "phone"}}));
    REQUIRE(device.status == 200);
    CHECK(nlohmann::json::parse(device.body)["apps"] == nlohmann::json::array({"portfolio"}));
    CHECK(fixture.registry.list().empty());
}

TEST_CASE("a narrowed scope halts the app's running task; a widened one touches nothing",
          "[httpserver][admin][devices][59f]") {
    Fixture fixture;
    const apogee::testing::EnvGuard home{"APOGEE_HOME", fixture.home.path().string()};
    const apogee::harness::Config config = two_mocks();
    const apogee::scope::ApproveContext approve{.config = &config};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock", "other"};
    scope.tasks = {"goal"};
    (void)fixture.registry.add_app("portfolio", "this machine", scope, kAppToken);

    const std::filesystem::path root = apogee::harness::tasks_dir();
    apogee::tasks::Task task;
    task.id = "task-20261130-120000";
    task.goal = "find work";
    task.created_at = "2026-11-30T12:00:00Z";
    task.policy.started_via = "app:portfolio";
    REQUIRE(apogee::tasks::save_task(root, task).empty());
    std::string error;
    std::optional<apogee::tasks::TaskLock> lock =
        apogee::tasks::TaskLock::acquire(root, task.id, error);
    REQUIRE(lock.has_value());

    REQUIRE(apogee::httpserver::change_app_scope(fixture.registry, "portfolio",
                                                 {.allow = {"tools:read"}}, approve)
                .status == 200);
    CHECK(apogee::tasks::read_request(root, task.id) == apogee::tasks::Request::None);
    REQUIRE(apogee::httpserver::change_app_scope(fixture.registry, "portfolio",
                                                 {.deny = {"backend:other"}}, approve)
                .status == 200);
    CHECK(apogee::tasks::read_request(root, task.id) == apogee::tasks::Request::Halt);
    lock->release();
}

TEST_CASE("a narrowed scope halts the task a renamed app started under its old name",
          "[httpserver][admin][devices][62h]") {
    Fixture fixture;
    const apogee::testing::EnvGuard home{"APOGEE_HOME", fixture.home.path().string()};
    const apogee::harness::Config config = two_mocks();
    const apogee::scope::ApproveContext approve{.config = &config};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock", "other"};
    scope.tasks = {"goal"};
    (void)fixture.registry.add_app("portfolio", "this machine", scope, kAppToken);
    const std::filesystem::path root = apogee::harness::tasks_dir();
    apogee::tasks::Task task;
    task.id = "task-20261206-120000";
    task.goal = "find work";
    task.created_at = "2026-12-06T12:00:00Z";
    // Written by name, as 59f wrote it, before the rename.
    task.policy.started_via = "app:portfolio";
    REQUIRE(apogee::tasks::save_task(root, task).empty());
    std::string error;
    std::optional<apogee::tasks::TaskLock> lock =
        apogee::tasks::TaskLock::acquire(root, task.id, error);
    REQUIRE(lock.has_value());
    REQUIRE(fixture.registry.rename("portfolio", "job-hunter", "app").outcome ==
            apogee::secrets::RenameOutcome::Renamed);
    REQUIRE(apogee::httpserver::change_app_scope(fixture.registry, "job-hunter",
                                                 {.deny = {"backend:other"}}, approve)
                .status == 200);
    CHECK(apogee::tasks::read_request(root, task.id) == apogee::tasks::Request::Halt);
    lock->release();
}

// ---------------------------------------------------------------------------
// What a local admin screen reads (62h): the pairings and rename twins.
// ---------------------------------------------------------------------------

namespace {

apogee::httpserver::HttpRequest body_request(std::string method, std::string path,
                                             const nlohmann::json& body) {
    apogee::httpserver::HttpRequest out;
    out.method = std::move(method);
    out.path = std::move(path);
    out.body = body.dump();
    return out;
}

}  // namespace

TEST_CASE("the pairings route lists views, and a cancel ends a waiting code alone",
          "[httpserver][admin][devices][62h]") {
    Fixture fixture;
    const auto first = fixture.registry.begin_pairing("ABCDE-FGHJK", "QRSECRETQRSECRET", "phone");
    auto listed = apogee::httpserver::admin_list_pairings(fixture.registry);
    REQUIRE(listed.status == 200);
    nlohmann::json body = nlohmann::json::parse(listed.body);
    REQUIRE(body["data"].size() == 1);
    CHECK(body["data"][0]["id"] == first.id);
    CHECK(body["data"][0]["state"] == "waiting");
    CHECK(listed.body.find("ABCDE") == std::string::npos);
    CHECK(listed.body.find("QRSECRET") == std::string::npos);
    CHECK(listed.body.find("sha256") == std::string::npos);

    CHECK(apogee::httpserver::admin_cancel_pairing(fixture.registry, "ffffffff").status == 404);
    const auto cancelled = apogee::httpserver::admin_cancel_pairing(fixture.registry, first.id);
    REQUIRE(cancelled.status == 200);
    CHECK(nlohmann::json::parse(cancelled.body)["state"] == "cancelled");
    CHECK(apogee::httpserver::admin_cancel_pairing(fixture.registry, first.id).status == 409);

    // A redeemed row is refused, naming the revoke that undoes what it paired.
    const auto second = fixture.registry.begin_pairing("22222-22222", "", "tablet");
    REQUIRE(fixture.registry
                .redeem(
                    [](std::string_view v) {
                        return v == apogee::secrets::pairing_verifier("22222-22222");
                    },
                    "", "", kToken)
                .paired);
    const auto redeemed = apogee::httpserver::admin_cancel_pairing(fixture.registry, second.id);
    CHECK(redeemed.status == 409);
    CHECK(redeemed.body.find("devices revoke tablet") != std::string::npos);

    (void)fixture.registry.begin_pairing("33333-33333", "", "");
    const auto all = apogee::httpserver::admin_cancel_pairings(fixture.registry);
    REQUIRE(all.status == 200);
    CHECK(nlohmann::json::parse(all.body)["data"].size() == 1);
    CHECK_FALSE(fixture.registry.pending().has_value());
}

TEST_CASE("the rename twins take both names in the body and refuse a name held, naming its holder",
          "[httpserver][admin][devices][62h]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    (void)fixture.registry.add("tablet", "tablet", "apd_tablet");
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)fixture.registry.add_app("portfolio", "phone", scope, "apa_portfolio");

    const auto malformed = apogee::httpserver::admin_rename_device(
        fixture.registry, body_request("POST", "/v1/admin/devices/rename", {{"name", "phone"}}));
    CHECK(malformed.status == 400);
    const auto held = apogee::httpserver::admin_rename_device(
        fixture.registry, body_request("POST", "/v1/admin/devices/rename",
                                       {{"name", "phone"}, {"new_name", "Tablet"}}));
    CHECK(held.status == 409);
    CHECK(held.body.find("tablet") != std::string::npos);
    CHECK(apogee::httpserver::admin_rename_device(
              fixture.registry, body_request("POST", "/v1/admin/devices/rename",
                                             {{"name", "nobody"}, {"new_name", "x"}}))
              .status == 404);

    const auto renamed = apogee::httpserver::admin_rename_device(
        fixture.registry, body_request("POST", "/v1/admin/devices/rename",
                                       {{"name", "PHONE"}, {"new_name", "Taylor's iPhone"}}));
    REQUIRE(renamed.status == 200);
    const nlohmann::json device = nlohmann::json::parse(renamed.body);
    CHECK(device["object"] == "device");
    CHECK(device["name"] == "Taylor's iPhone");
    CHECK(device["renamed_from"] == "phone");
    CHECK(device["apps"] == nlohmann::json::array({"portfolio"}));
    CHECK(fixture.registry.authenticate(kToken)->name == "Taylor's iPhone");

    // An app's twin renames apps alone.
    CHECK(apogee::httpserver::admin_rename_app(
              fixture.registry, body_request("POST", "/v1/admin/apps/rename",
                                             {{"name", "tablet"}, {"new_name", "x"}}))
              .status == 400);
    const auto app = apogee::httpserver::admin_rename_app(
        fixture.registry, body_request("POST", "/v1/admin/apps/rename",
                                       {{"name", "portfolio"}, {"new_name", "job-hunter"}}));
    REQUIRE(app.status == 200);
    const nlohmann::json app_view = nlohmann::json::parse(app.body);
    CHECK(app_view["object"] == "app");
    CHECK(app_view["name"] == "job-hunter");
    CHECK(app_view["device"] == "Taylor's iPhone");
}
