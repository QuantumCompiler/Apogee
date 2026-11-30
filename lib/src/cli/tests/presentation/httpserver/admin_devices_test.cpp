#include "httpserver/admin_devices.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <random>
#include <string>

#include "contracts/sha256.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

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

apogee::httpserver::HttpRequest revoke(const nlohmann::json& body) {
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
    CHECK(apogee::httpserver::admin_revoke_device(fixture.registry, revoke({{"name", "nope"}}))
              .status == 404);
    CHECK(apogee::httpserver::admin_revoke_device(fixture.registry, revoke({})).status == 400);
    const auto revoked =
        apogee::httpserver::admin_revoke_device(fixture.registry, revoke({{"name", "PHONE"}}));
    CHECK(revoked.status == 200);
    CHECK(fixture.registry.list().empty());
    CHECK_FALSE(fixture.registry.authenticate(kToken).has_value());
}
