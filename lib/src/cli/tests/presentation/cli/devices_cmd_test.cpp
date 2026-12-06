#include "cli/devices_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

#include "httpserver/device_auth.h"
#include "secrets/devices.h"
#include "support/cli_home.h"
#include "tls/identity.h"

/// `apogee devices` (59a): pair's text and JSON, list, revoke, and an
/// unknown name -- run in process against a throwaway home.
namespace {

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
)";

}  // namespace

TEST_CASE("devices pair --json offers a code, the addresses, the port and the pin, and waits",
          "[cli][devices]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "pair", "--name", "phone", "--address", "10.0.0.5", "--port",
                      "8443", "--json"},
                     &out, &err) == 0);
    const nlohmann::json offer = nlohmann::json::parse(out);
    const std::string code = offer["code"].get<std::string>();
    CHECK(code.size() == 11);
    CHECK(code[5] == '-');
    CHECK(offer["secret"].get<std::string>().size() == 26);
    CHECK(offer["addresses"] == nlohmann::json::array({"10.0.0.5"}));
    CHECK(offer["port"] == 8443);
    CHECK(offer["name"] == "phone");
    const std::string pin = offer["pin"].get<std::string>();
    CHECK(pin.starts_with("sha256//"));
    const nlohmann::json payload = nlohmann::json::parse(offer["qr_payload"].get<std::string>());
    CHECK(payload["apogee_pair"] == 1);
    CHECK(payload["pin"] == pin);
    CHECK(payload["secret"] == offer["secret"]);
    CHECK_FALSE(payload.contains("code"));

    // The identity was made, its pin the offer's, and the code waits in the
    // registry, hashed.
    const auto identity = apogee::tls::load_self_signed(home.config_path());
    REQUIRE(identity.has_value());
    CHECK(identity->pin == pin);
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    REQUIRE(registry.pending().has_value());
    const auto paired = registry.redeem(
        [&](std::string_view verifier) {
            return apogee::tls::hmac_sha256_hex(verifier, pin) ==
                   apogee::httpserver::pairing_proof(code, pin);
        },
        "", "phone", "apd_test");
    CHECK(paired.paired);
    CHECK(paired.device.name == "phone");
}

TEST_CASE("devices pair's text face prints the code and the address lines, no QR off a terminal",
          "[cli][devices]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "pair", "--address", "box.example"}, &out, &err) == 0);
    CHECK(out.find("code     ") != std::string::npos);
    CHECK(out.find("address  box.example") != std::string::npos);
    CHECK(out.find("port     8080") != std::string::npos);
    CHECK(out.find("pin      sha256//") != std::string::npos);
    CHECK(out.find("█") == std::string::npos);  // stdout is no terminal here
    CHECK(err.find("made this server's TLS identity") != std::string::npos);
}

TEST_CASE("the QR code is drawn in half blocks with its quiet zone", "[cli][devices]") {
    const std::string drawn = apogee::commands::render_qr("{\"apogee_pair\":1}");
    CHECK(drawn.find("█") != std::string::npos);
    CHECK(drawn.find('\n') != std::string::npos);
    const apogee::commands::PairingOffer offer{.code = "ABCDE-FGHJK",
                                               .secret = "S",
                                               .addresses = {"10.0.0.5"},
                                               .port = 8080,
                                               .pin = "sha256//x",
                                               .name = {},
                                               .expires_at = {}};
    CHECK(apogee::commands::render_pairing(offer, true).find("█") != std::string::npos);
    CHECK(apogee::commands::render_pairing(offer, false).find("█") == std::string::npos);
}

TEST_CASE("devices list and revoke, and an unknown name", "[cli][devices]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "list"}, &out, &err) == 0);
    CHECK(out.find("no paired devices") != std::string::npos);

    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    const std::string token = apogee::httpserver::mint_device_token();
    (void)registry.add("phone", "phone", token);

    out.clear();
    REQUIRE(home.run({"devices", "list"}, &out, &err) == 0);
    CHECK(out.find("NAME") != std::string::npos);
    CHECK(out.find("phone") != std::string::npos);
    CHECK(out.find(token) == std::string::npos);

    out.clear();
    REQUIRE(home.run({"devices", "list", "--json"}, &out, &err) == 0);
    const nlohmann::json listed = nlohmann::json::parse(out);
    REQUIRE(listed["data"].size() == 1);
    CHECK(listed["data"][0]["name"] == "phone");
    CHECK(out.find("sha256") == std::string::npos);

    out.clear();
    err.clear();
    CHECK(home.run({"devices", "revoke", "tablet"}, &out, &err) != 0);
    CHECK(err.find("no paired device named 'tablet'") != std::string::npos);

    out.clear();
    REQUIRE(home.run({"devices", "revoke", "phone"}, &out, &err) == 0);
    CHECK(out.find("revoked phone") != std::string::npos);
    CHECK_FALSE(registry.authenticate(token).has_value());
}

TEST_CASE("devices pair --print-token stores a device and says its token once", "[cli][devices]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    std::string out;
    std::string err;
    CHECK(home.run({"devices", "pair", "--print-token"}, &out, &err) != 0);
    out.clear();
    REQUIRE(home.run({"devices", "pair", "--print-token", "--name", "ci"}, &out, &err) == 0);
    const std::string token = out.substr(0, out.find('\n'));
    CHECK(token.starts_with("apd_"));
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    const auto admitted = registry.authenticate(token);
    REQUIRE(admitted.has_value());
    CHECK(admitted->name == "ci");
    CHECK(admitted->kind == "script");
}

TEST_CASE("a supplied pair is both files or neither", "[cli][devices]") {
    apogee::harness::Config config;
    CHECK_FALSE(apogee::commands::supplied_tls(config, "", "").has_value());
    CHECK_THROWS_AS(apogee::commands::supplied_tls(config, "cert.pem", ""), std::invalid_argument);
    config.serve.tls_cert = "/c.pem";
    config.serve.tls_key = "/k.pem";
    const auto from_config = apogee::commands::supplied_tls(config, "", "");
    REQUIRE(from_config.has_value());
    CHECK(from_config->certificate == "/c.pem");
    // The flags win over the config.
    CHECK(apogee::commands::supplied_tls(config, "/f.pem", "/g.pem")->key == "/g.pem");
}

TEST_CASE("devices admin marks and unmarks a device, says what it may do and the undoing line",
          "[cli][devices][62g]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    const std::string token = apogee::httpserver::mint_device_token();
    (void)registry.add("dev", "desktop", token);
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "admin", "DEV", "on"}, &out, &err) == 0);
    CHECK(out.find("marked dev") != std::string::npos);
    CHECK(out.find("may now administer this server") != std::string::npos);
    CHECK(out.find("devices admin dev off' undoes it") != std::string::npos);
    CHECK(registry.authenticate(token)->admin);

    // On twice says so, and succeeds.
    out.clear();
    REQUIRE(home.run({"devices", "admin", "dev", "on"}, &out, &err) == 0);
    CHECK(out.find("already marked") != std::string::npos);

    out.clear();
    REQUIRE(home.run({"devices", "list", "--json"}, &out, &err) == 0);
    const nlohmann::json listed = nlohmann::json::parse(out);
    CHECK(listed["data"][0]["admin"] == true);
    CHECK(listed["data"][0]["admin_since"].is_string());
    out.clear();
    REQUIRE(home.run({"devices", "list"}, &out, &err) == 0);
    CHECK(out.find("ADMIN") != std::string::npos);
    CHECK(out.find("yes") != std::string::npos);

    out.clear();
    REQUIRE(home.run({"devices", "admin", "dev", "off", "--json"}, &out, &err) == 0);
    const nlohmann::json off = nlohmann::json::parse(out);
    CHECK(off["object"] == "device");
    CHECK(off["name"] == "dev");
    CHECK(off["admin"] == false);
    CHECK(off["changed"] == true);
    CHECK_FALSE(off.contains("admin_since"));
    CHECK_FALSE(registry.authenticate(token)->admin);
    CHECK(out.find(token) == std::string::npos);
}

TEST_CASE("devices admin refuses an unknown name and an app's, each naming why",
          "[cli][devices][62g]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    (void)registry.add_app("portfolio", "this machine", apogee::secrets::AppScope{},
                           apogee::httpserver::mint_app_token());
    std::string out;
    std::string err;
    CHECK(home.run({"devices", "admin", "tablet", "on"}, &out, &err) != 0);
    CHECK(err.find("no paired device named 'tablet'") != std::string::npos);
    err.clear();
    CHECK(home.run({"devices", "admin", "portfolio", "on"}, &out, &err) != 0);
    CHECK(err.find("an app is never admin-capable") != std::string::npos);
    err.clear();
    CHECK(home.run({"devices", "admin", "portfolio", "maybe"}, &out, &err) != 0);
    CHECK_FALSE(registry.list().front().admin);
}
