#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "httpserver/device_auth.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The exchange, `POST /v1/pair` (59a): a proof bound to the pin, single
/// use, attempt-limited, a token said once and only its hash kept.
namespace {

using apogee::httpserver::DeviceGate;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::pairing_proof;

constexpr std::string_view kPin = "sha256//AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
constexpr std::string_view kCode = "ABCDE-FGHJK";
constexpr std::string_view kSecret = "QRSECRETQRSECRETQRSECRETQR";

struct Fixture {
    apogee::testing::TempDir home{"pair-route-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    DeviceGate gate{registry, std::string{kPin}};
};

HttpRequest exchange(const nlohmann::json& body) {
    HttpRequest out;
    out.method = "POST";
    out.path = "/v1/pair";
    out.body = body.dump();
    return out;
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

}  // namespace

TEST_CASE("the proof of the code earns an apd_ token once, and a second use is refused",
          "[httpserver][devices][pair]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "phone");
    const HttpResponse paired =
        fixture.gate.pair(exchange({{"proof", pairing_proof(kCode, kPin)}, {"kind", "phone"}}));
    REQUIRE(paired.status == 200);
    const nlohmann::json body = parsed(paired);
    CHECK(body["object"] == "device.pairing");
    CHECK(body["name"] == "phone");
    CHECK(body["pin"] == kPin);
    const std::string token = body["token"].get<std::string>();
    CHECK(token.starts_with("apd_"));
    CHECK(token.size() == 4 + 64);
    CHECK(paired.headers.at("Cache-Control") == "no-store");
    // Only its hash is kept.
    CHECK(bytes(fixture.registry.path()).find(token) == std::string::npos);
    CHECK(fixture.registry.authenticate(token).has_value());

    const HttpResponse again = fixture.gate.pair(exchange({{"proof", pairing_proof(kCode, kPin)}}));
    CHECK(again.status == 401);
    CHECK(again.body.find("apd_") == std::string::npos);
}

TEST_CASE("a proof made against another pin -- a relay's certificate -- fails",
          "[httpserver][devices][pair]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    const HttpResponse relayed =
        fixture.gate.pair(exchange({{"proof", pairing_proof(kCode, "sha256//somebody-else")}}));
    CHECK(relayed.status == 401);
    CHECK(fixture.registry.pending()->attempts_left == apogee::secrets::kPairingAttempts - 1);
}

TEST_CASE("the QR secret pairs, and the typed code's case and dashes do not matter",
          "[httpserver][devices][pair]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    CHECK(fixture.gate.pair(exchange({{"proof", pairing_proof(kSecret, kPin)}})).status == 200);
    fixture.registry.begin_pairing(kCode, kSecret, "");
    CHECK(fixture.gate.pair(exchange({{"proof", pairing_proof("abcdefghjk", kPin)}})).status ==
          200);
}

TEST_CASE("a wrong code burns an attempt, and the limit burns the code",
          "[httpserver][devices][pair]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    for (int i = 0; i < apogee::secrets::kPairingAttempts; ++i) {
        const HttpResponse wrong =
            fixture.gate.pair(exchange({{"proof", pairing_proof("ZZZZZ-ZZZZZ", kPin)}}));
        CHECK(wrong.status == 401);
    }
    CHECK(fixture.gate.pair(exchange({{"proof", pairing_proof(kCode, kPin)}})).status == 401);
    CHECK(fixture.registry.list().empty());
}

TEST_CASE("an offered name is mended, bounded and de-duplicated", "[httpserver][devices][pair]") {
    Fixture fixture;
    (void)fixture.registry.add("Taylor's iPhone", "", "apd_existing");
    fixture.registry.begin_pairing(kCode, kSecret, "");
    const HttpResponse paired = fixture.gate.pair(exchange(
        {{"proof", pairing_proof(kCode, kPin)}, {"name", "taylor's iphone"}, {"kind", "phone"}}));
    REQUIRE(paired.status == 200);
    CHECK(parsed(paired)["name"] == "taylor's iphone (2)");

    fixture.registry.begin_pairing(kCode, kSecret, "");
    HttpRequest raw = exchange({{"proof", pairing_proof(kCode, kPin)}});
    // A name that is not text, sent raw: mended before it is stored.
    raw.body = "{\"proof\":\"" + pairing_proof(kCode, kPin) + "\",\"name\":\"" +
               std::string(100, 'n') + "\"}";
    const HttpResponse long_name = fixture.gate.pair(raw);
    REQUIRE(long_name.status == 200);
    CHECK(parsed(long_name)["name"].get<std::string>().size() == apogee::secrets::kDeviceNameLimit);
}

TEST_CASE("a malformed exchange is a 400, and a server with no pin pairs nobody",
          "[httpserver][devices][pair]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    HttpRequest garbage = exchange({});
    garbage.body = "not json";
    CHECK(fixture.gate.pair(garbage).status == 400);
    CHECK(fixture.gate.pair(exchange({{"proof", "short"}})).status == 400);
    CHECK(fixture.registry.pending()->attempts_left == apogee::secrets::kPairingAttempts);

    const DeviceGate unpinned{fixture.registry, ""};
    CHECK(unpinned.pair(exchange({{"proof", pairing_proof(kCode, "")}})).status == 409);
}
