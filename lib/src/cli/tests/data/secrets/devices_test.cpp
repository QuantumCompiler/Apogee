#include "secrets/devices.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "support/env_guard.h"
#include "support/temp_mode_watch.h"

/// The device registry (59a): hashes only, `0600` after every write, one
/// pairing waiting at a time, and a corrupt file that admits nobody and is
/// never overwritten.
namespace {

using apogee::secrets::DeviceRegistry;
using apogee::secrets::devices_path;
using apogee::secrets::DeviceView;
using apogee::secrets::pairing_verifier;
using std::chrono::system_clock;

constexpr std::string_view kToken =
    "apd_0f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0";
constexpr std::string_view kCode = "ABCDE-FGHJK";
constexpr std::string_view kSecret = "QRSECRETQRSECRETQRSECRETQR";

struct Fixture {
    apogee::testing::TempDir home{"secrets-devices-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    system_clock::time_point at = system_clock::now();
    DeviceRegistry registry{devices_path(config), [this] { return at; }};
};

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// A proof check that accepts exactly the verifier of `code`.
apogee::secrets::ProofCheck proves(std::string_view code) {
    const std::string wanted = pairing_verifier(code);
    return [wanted](std::string_view verifier) { return verifier == wanted; };
}

bool private_file(const std::filesystem::path& path) {
    const std::filesystem::perms mode =
        std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
    return mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
}

}  // namespace

TEST_CASE("the registry lives beside the config and does not exist until a pairing",
          "[secrets][devices]") {
    Fixture fixture;
    CHECK(fixture.registry.path() == fixture.home.path() / "config" / "devices.json");
    CHECK(fixture.registry.list().empty());
    CHECK_FALSE(fixture.registry.pending().has_value());
    CHECK_FALSE(fixture.registry.authenticate(kToken).has_value());
    // A probe of the exchange with nothing waiting writes nothing.
    const auto refused = fixture.registry.redeem(proves(kCode), "phone", "phone", kToken);
    CHECK_FALSE(refused.paired);
    CHECK(refused.refusal.find("no pairing is waiting") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.registry.path()));
}

TEST_CASE("a pairing round-trips: the code once, the token's hash kept, 0600 after every write",
          "[secrets][devices]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "phone");
    REQUIRE(std::filesystem::exists(fixture.registry.path()));
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }
    const auto pending = fixture.registry.pending();
    REQUIRE(pending.has_value());
    CHECK(pending->name == "phone");
    CHECK(pending->attempts_left == apogee::secrets::kPairingAttempts);

    const auto result = fixture.registry.redeem(proves(kCode), "ignored", "phone", kToken);
    REQUIRE(result.paired);
    CHECK(result.device.name == "phone");
    CHECK(result.device.kind == "phone");
    CHECK_FALSE(fixture.registry.pending().has_value());
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }

    // Hashes only: neither the token, the code nor the secret is on disk,
    // and the token's hash is.
    const std::string file = bytes(fixture.registry.path());
    CHECK(file.find(kToken) == std::string::npos);
    CHECK(file.find("ABCDE") == std::string::npos);
    CHECK(file.find(kSecret) == std::string::npos);
    CHECK(file.find(apogee::models::sha256_hex(kToken)) != std::string::npos);

    const auto admitted = fixture.registry.authenticate(kToken);
    REQUIRE(admitted.has_value());
    CHECK(admitted->name == "phone");

    // The same proof a second time is refused: the code was used.
    const auto again = fixture.registry.redeem(proves(kCode), "x", "", "apd_other");
    CHECK_FALSE(again.paired);
}

TEST_CASE("the QR secret completes the same pairing the typed code would", "[secrets][devices]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    const auto result = fixture.registry.redeem(proves(kSecret), "Taylor's iPad", "tablet", kToken);
    REQUIRE(result.paired);
    CHECK(result.device.name == "Taylor's iPad");
}

TEST_CASE("a typed code is read the way Crockford base32 reads it", "[secrets][devices]") {
    CHECK(apogee::secrets::normalize_pairing_code("abcde-fghjk") == "ABCDEFGHJK");
    CHECK(apogee::secrets::normalize_pairing_code("O0 Il1-") == "00111");
    CHECK(pairing_verifier("abcde fghjk") == pairing_verifier("ABCDE-FGHJK"));
}

TEST_CASE("an expired code is refused and burned", "[secrets][devices]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    fixture.at += apogee::secrets::kPairingLifetime + std::chrono::seconds{1};
    CHECK_FALSE(fixture.registry.pending().has_value());
    const auto result = fixture.registry.redeem(proves(kCode), "phone", "", kToken);
    CHECK_FALSE(result.paired);
    CHECK(result.refusal.find("expired") != std::string::npos);
    CHECK(fixture.registry.list().empty());
}

TEST_CASE("each wrong proof burns an attempt, and the last burns the code", "[secrets][devices]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    for (int i = 1; i < apogee::secrets::kPairingAttempts; ++i) {
        const auto wrong = fixture.registry.redeem(proves("ZZZZZ-ZZZZZ"), "", "", kToken);
        CHECK_FALSE(wrong.paired);
        REQUIRE(fixture.registry.pending().has_value());
        CHECK(fixture.registry.pending()->attempts_left == apogee::secrets::kPairingAttempts - i);
    }
    const auto last = fixture.registry.redeem(proves("ZZZZZ-ZZZZZ"), "", "", kToken);
    CHECK(last.refusal.find("burned") != std::string::npos);
    CHECK_FALSE(fixture.registry.pending().has_value());
    // The right code now finds nothing to complete.
    CHECK_FALSE(fixture.registry.redeem(proves(kCode), "", "", kToken).paired);
}

TEST_CASE("a new pairing replaces the one waiting", "[secrets][devices]") {
    Fixture fixture;
    fixture.registry.begin_pairing(kCode, kSecret, "");
    fixture.registry.begin_pairing("22222-22222", "SECOND", "");
    CHECK_FALSE(fixture.registry.redeem(proves(kCode), "", "", kToken).paired);
    // The failed try burned one of the new code's attempts; it still works.
    CHECK(fixture.registry.redeem(proves("22222-22222"), "", "", kToken).paired);
}

TEST_CASE("names are mended, bounded and unique ignoring case", "[secrets][devices]") {
    Fixture fixture;
    CHECK(fixture.registry.add("Phone", "", "apd_1").name == "Phone");
    CHECK(fixture.registry.add("phone", "", "apd_2").name == "phone (2)");
    CHECK(fixture.registry.add("PHONE", "", "apd_3").name == "PHONE (3)");
    CHECK(fixture.registry.add("", "", "apd_4").name == "device");
    // Bytes that are not text, and control characters, never reach the file.
    const DeviceView mended = fixture.registry.add("bad\xff\x01name\n", "", "apd_5");
    CHECK(mended.name == "bad\xEF\xBF\xBD name");
    const DeviceView cut = fixture.registry.add(std::string(80, 'a'), "", "apd_6");
    CHECK(cut.name.size() == apogee::secrets::kDeviceNameLimit);
    // A kind that is not a word is a device.
    CHECK(fixture.registry.add("k", "Phone!", "apd_7").kind == "device");
    // An operator's name already paired refuses the pairing at once.
    CHECK_THROWS_AS(fixture.registry.begin_pairing(kCode, kSecret, "PHONE"), std::runtime_error);
}

TEST_CASE("a revoke is seen by a second reader at its next request", "[secrets][devices]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "", kToken);
    DeviceRegistry server{devices_path(fixture.config)};
    REQUIRE(server.authenticate(kToken).has_value());
    CHECK(fixture.registry.revoke("PHONE"));
    CHECK_FALSE(server.authenticate(kToken).has_value());
    CHECK_FALSE(fixture.registry.revoke("phone"));
}

TEST_CASE("last seen is kept in memory and written at most once a minute", "[secrets][devices]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "", kToken);
    const std::string paired = fixture.registry.list().front().last_seen;
    fixture.at += std::chrono::seconds{5};
    REQUIRE(fixture.registry.authenticate(kToken).has_value());
    const std::string first = bytes(fixture.registry.path());
    fixture.at += std::chrono::seconds{10};
    REQUIRE(fixture.registry.authenticate(kToken).has_value());
    CHECK(bytes(fixture.registry.path()) == first);              // within the minute: no write
    CHECK(fixture.registry.list().front().last_seen != paired);  // but the view is fresh
    fixture.at += std::chrono::seconds{60};
    REQUIRE(fixture.registry.authenticate(kToken).has_value());
    CHECK(bytes(fixture.registry.path()) != first);
}

TEST_CASE("a corrupt registry admits nobody, warns, and is never overwritten",
          "[secrets][devices]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    {
        std::ofstream out{fixture.registry.path()};
        out << "{not json";
    }
    CHECK(fixture.registry.list().empty());
    CHECK(fixture.registry.warning().find("not the expected JSON") != std::string::npos);
    CHECK_FALSE(fixture.registry.authenticate(kToken).has_value());
    CHECK_THROWS_AS(fixture.registry.begin_pairing(kCode, kSecret, ""), std::runtime_error);
    CHECK_THROWS_AS(fixture.registry.revoke("phone"), std::runtime_error);
    CHECK(bytes(fixture.registry.path()) == "{not json");
}

TEST_CASE("no write of the registry is ever readable beyond its owner", "[secrets][devices][57e]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no POSIX file modes on this platform");
    }
    Fixture fixture;
    const apogee::testing::UmaskGuard umask;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    apogee::testing::TempModeWatch watch{fixture.registry.path().parent_path()};
    for (int i = 0; i < 400 && watch.seen() < 3; ++i) {
        (void)fixture.registry.add("d" + std::to_string(i), "", "apd_" + std::to_string(i));
    }
    watch.stop();
    REQUIRE(watch.seen() > 0);
    CHECK(watch.wider() == 0);
}

// ---------------------------------------------------------------------------
// Paired apps (59f): a kind of row in the same registry, each with the device
// it runs on and the scope the person approved.
// ---------------------------------------------------------------------------

namespace {

constexpr std::string_view kAppToken =
    "apa_1f1e2d3c4b5a69788796a5b4c3d2e1f00f1e2d3c4b5a69788796a5b4c3d2e1f0";

apogee::secrets::AppScope mock_only() {
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    return scope;
}

}  // namespace

TEST_CASE("an app row round-trips with its device and scope, its token's hash alone kept",
          "[secrets][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("Taylor's Mac", "desktop", kToken);
    const DeviceView app =
        fixture.registry.add_app("portfolio", "Taylor's Mac", mock_only(), kAppToken);
    CHECK(app.kind == "app");
    CHECK(app.is_app());
    CHECK(app.device == "Taylor's Mac");
    REQUIRE(app.scope.has_value());
    CHECK(app.scope->backends == std::vector<std::string>{"mock"});

    const auto listed = fixture.registry.list();
    REQUIRE(listed.size() == 2);
    CHECK_FALSE(listed[0].is_app());
    CHECK_FALSE(listed[0].scope.has_value());
    CHECK(listed[1].name == "portfolio");
    CHECK(listed[1].scope == app.scope);

    const std::string file = bytes(fixture.registry.path());
    CHECK(file.find(kAppToken) == std::string::npos);
    CHECK(file.find(apogee::models::sha256_hex(kAppToken)) != std::string::npos);
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }

    // A second reader -- serve -- sees the same row, scope and all.
    DeviceRegistry server{devices_path(fixture.config)};
    const auto admitted = server.authenticate(kAppToken);
    REQUIRE(admitted.has_value());
    CHECK(admitted->is_app());
    CHECK(admitted->scope == app.scope);
}

TEST_CASE("a token opens only a row of its own kind", "[secrets][devices][59f]") {
    Fixture fixture;
    // A device row stored under an app-shaped token, and the other way round:
    // neither prefix opens a row of the other kind.
    (void)fixture.registry.add("phone", "phone", "apa_device-shaped");
    (void)fixture.registry.add_app("portfolio", "this machine", mock_only(), "apd_app-shaped");
    CHECK_FALSE(fixture.registry.authenticate("apa_device-shaped").has_value());
    CHECK_FALSE(fixture.registry.authenticate("apd_app-shaped").has_value());
    CHECK_FALSE(fixture.registry.authenticate("sk-not-apogee").has_value());
    // A device cannot claim to be an app through its offered kind.
    CHECK(fixture.registry.add("tricky", "app", "apd_x").kind == "device");
}

TEST_CASE("app names are unique across the registry, ignoring case", "[secrets][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("Portfolio", "desktop", kToken);
    CHECK_THROWS_AS(fixture.registry.add_app("portfolio", "this machine", mock_only(), kAppToken),
                    std::runtime_error);
    CHECK_THROWS_AS(fixture.registry.add_app("  ", "this machine", mock_only(), kAppToken),
                    std::runtime_error);
}

TEST_CASE("an app's scope is replaced whole, and a device has none to set",
          "[secrets][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    (void)fixture.registry.add_app("portfolio", "this machine", mock_only(), kAppToken);
    apogee::secrets::AppScope wider = mock_only();
    wider.backends.emplace_back("other");
    wider.tools = {"read"};
    CHECK(fixture.registry.set_scope("PORTFOLIO", wider));
    CHECK(fixture.registry.authenticate(kAppToken)->scope == wider);
    CHECK_FALSE(fixture.registry.set_scope("phone", wider));
    CHECK_FALSE(fixture.registry.set_scope("nobody", wider));
}

TEST_CASE("revoking a device takes the apps recorded on it, and names them",
          "[secrets][devices][59f]") {
    Fixture fixture;
    (void)fixture.registry.add("Taylor's Mac", "desktop", kToken);
    (void)fixture.registry.add("phone", "phone", "apd_phone");
    (void)fixture.registry.add_app("portfolio", "taylor's mac", mock_only(), kAppToken);
    (void)fixture.registry.add_app("notes", "phone", mock_only(), "apa_notes");
    const apogee::secrets::RevokeResult result = fixture.registry.revoke_named("Taylor's Mac");
    CHECK(result.removed);
    CHECK(result.apps == std::vector<std::string>{"portfolio"});
    CHECK_FALSE(fixture.registry.authenticate(kAppToken).has_value());
    CHECK(fixture.registry.authenticate("apa_notes").has_value());
    // Revoking an app takes only the app.
    const apogee::secrets::RevokeResult app = fixture.registry.revoke_named("notes");
    CHECK(app.removed);
    CHECK(app.apps.empty());
    CHECK(fixture.registry.authenticate("apd_phone").has_value());
}

TEST_CASE("a 59a registry with no kinds reads as devices", "[secrets][devices][59f]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    {
        std::ofstream out{fixture.registry.path()};
        out << R"({"version":1,"devices":[{"name":"phone","paired_at":"2026-11-29T00:00:00Z",)"
            << R"("last_seen":"2026-11-29T00:00:00Z","token_sha256":")"
            << apogee::models::sha256_hex(kToken) << R"("}]})";
    }
    const auto admitted = fixture.registry.authenticate(kToken);
    REQUIRE(admitted.has_value());
    CHECK(admitted->kind == "device");
    CHECK_FALSE(admitted->is_app());
    CHECK_FALSE(admitted->scope.has_value());
}

TEST_CASE("an app scope written before 63c that names write keeps the shell",
          "[secrets][devices][63c]") {
    Fixture fixture;
    (void)fixture.registry.add("Taylor's Mac", "desktop", kToken);
    apogee::secrets::AppScope writer = mock_only();
    writer.tools = {"read", "write"};
    (void)fixture.registry.add_app("portfolio", "Taylor's Mac", writer, kAppToken);
    // The same file as an earlier build wrote it: version 1.
    const auto as_version = [&](int version) {
        nlohmann::json root = nlohmann::json::parse(bytes(fixture.registry.path()));
        root["version"] = version;
        std::ofstream out{fixture.registry.path(), std::ios::trunc};
        out << root.dump();
    };
    as_version(1);
    DeviceRegistry older{devices_path(fixture.config)};
    auto admitted = older.authenticate(kAppToken);
    REQUIRE(admitted.has_value());
    REQUIRE(admitted->scope.has_value());
    CHECK(admitted->scope->tools == std::vector<std::string>{"read", "write", "shell"});

    // Written by this build: `write` alone is what it says.
    Fixture current;
    (void)current.registry.add("Taylor's Mac", "desktop", kToken);
    (void)current.registry.add_app("portfolio", "Taylor's Mac", writer, kAppToken);
    DeviceRegistry fresh{devices_path(current.config)};
    admitted = fresh.authenticate(kAppToken);
    REQUIRE(admitted.has_value());
    CHECK(admitted->scope->tools == std::vector<std::string>{"read", "write"});
}

TEST_CASE("an app pairing mints an app row, its asked-for scope recorded and never applied",
          "[secrets][devices][59f]") {
    Fixture fixture;
    fixture.registry.begin_app_pairing(kCode, kSecret, "portfolio", "this machine", mock_only());
    const auto pending = fixture.registry.pending();
    REQUIRE(pending.has_value());
    CHECK(pending->kind == "app");
    apogee::secrets::AppScope asked;
    asked.backends = {"other"};
    asked.tools = {"write"};
    bool minted_app = false;
    const auto result = fixture.registry.redeem(
        proves(kCode),
        apogee::secrets::RedeemOffer{.name = "ignored", .kind = "desktop", .requested = asked},
        [&](bool app) {
            minted_app = app;
            return std::string{kAppToken};
        });
    REQUIRE(result.paired);
    CHECK(minted_app);
    CHECK(result.token == kAppToken);
    CHECK(result.device.name == "portfolio");
    CHECK(result.device.is_app());
    CHECK(result.device.scope == mock_only());
    REQUIRE(result.device.requested.has_value());
    CHECK(*result.device.requested == asked);
    CHECK(fixture.registry.authenticate(kAppToken)->scope == mock_only());
}

TEST_CASE("a scope's JSON form round-trips and reads leniently", "[secrets][devices][59f]") {
    apogee::secrets::AppScope scope;
    scope.backends = {"mock", "other"};
    scope.collections = {"resumes"};
    scope.tools = {"read", "edit"};
    scope.commands = {"embed ingest", "models list"};
    scope.tasks = {"goal", "recipe:triage"};
    CHECK(apogee::secrets::app_scope_from_json(apogee::secrets::app_scope_to_json(scope)) == scope);
    // A missing or wrong-typed part is empty, never a throw.
    const auto lenient = apogee::secrets::app_scope_from_json(
        nlohmann::json{{"backends", "mock"}, {"tools", {"read", 3}}});
    CHECK(lenient.backends.empty());
    CHECK(lenient.tools == std::vector<std::string>{"read"});
}

TEST_CASE("the registry tells its observer each write by name and kind, never a code or token",
          "[secrets][devices][audit][62f]") {
    const apogee::testing::TempDir home{"secrets-observer-" +
                                        std::to_string(std::random_device{}())};
    apogee::secrets::DeviceRegistry registry{home.path() / "devices.json"};
    std::vector<apogee::secrets::RegistryChange> heard;
    (void)apogee::secrets::set_registry_observer(
        [&heard](const apogee::secrets::RegistryChange& change) { heard.push_back(change); });
    constexpr std::string_view kToken =
        "apd_0b5e0000111122223333444455556666777788889999aaaabbbbccccddddeeee";
    registry.begin_pairing("482913", "observer-secret-ibis", "tablet");
    (void)registry.redeem([](std::string_view) { return false; }, "tablet", "tablet", kToken);
    (void)registry.redeem([](std::string_view) { return true; }, "tablet", "tablet", kToken);
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)registry.add_app("portfolio", "this machine", scope,
                           "apa_0b5e1111222233334444555566667777888899990000aaaabbbbccccddddffff");
    scope.backends = {"mock", "other"};
    CHECK(registry.set_scope("portfolio", scope));
    (void)registry.revoke_named("tablet");
    (void)apogee::secrets::set_registry_observer({});

    REQUIRE(heard.size() == 6);
    CHECK(heard.at(0).act == "pairing minted");
    CHECK(heard.at(0).names == std::vector<std::string>{"tablet"});
    CHECK(heard.at(1).act == "pairing refused");
    CHECK_FALSE(heard.at(1).ok);
    CHECK(heard.at(1).reason == "wrong_code");
    CHECK(heard.at(2).act == "pairing exchanged");
    CHECK(heard.at(2).ok);
    CHECK(heard.at(3).act == "paired");
    CHECK(heard.at(3).kind == "app");
    CHECK(heard.at(4).act == "scope changed");
    CHECK(heard.at(5).act == "revoked");
    CHECK(heard.at(5).names == std::vector<std::string>{"tablet"});
    for (const apogee::secrets::RegistryChange& change : heard) {
        for (const std::string& name : change.names) {
            CHECK(name.find("482913") == std::string::npos);
            CHECK(name.find("ibis") == std::string::npos);
            CHECK(name.find("apd_") == std::string::npos);
        }
        CHECK(change.reason.find("482913") == std::string::npos);
    }
}

TEST_CASE("a device's admin mark round-trips, is written 0600 and is read fresh by a second reader",
          "[secrets][devices][62g]") {
    Fixture fixture;
    (void)fixture.registry.add("dev", "desktop", kToken);
    DeviceRegistry server{devices_path(fixture.config)};
    REQUIRE(server.authenticate(kToken).has_value());
    CHECK_FALSE(server.authenticate(kToken)->admin);

    const apogee::secrets::AdminMark on = fixture.registry.set_admin("DEV", true);
    CHECK(on.found);
    CHECK_FALSE(on.app);
    CHECK(on.changed);
    CHECK(on.device.name == "dev");
    CHECK(on.device.admin);
    CHECK_FALSE(on.device.admin_since.empty());
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }
    const nlohmann::json stored = nlohmann::json::parse(bytes(fixture.registry.path()));
    CHECK(stored["devices"][0]["admin"] == true);
    CHECK(stored["devices"][0]["admin_since"].is_string());
    // The second reader sees the mark at its next request, and `off` too.
    CHECK(server.authenticate(kToken)->admin);
    CHECK(fixture.registry.list().front().admin);

    // On twice says so: nothing changed.
    CHECK_FALSE(fixture.registry.set_admin("dev", true).changed);

    const apogee::secrets::AdminMark off = fixture.registry.set_admin("dev", false);
    CHECK(off.found);
    CHECK(off.changed);
    CHECK_FALSE(off.device.admin);
    CHECK(off.device.admin_since.empty());
    CHECK_FALSE(server.authenticate(kToken)->admin);
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }
}

TEST_CASE("an app is never marked, an unknown name is refused, and each says which",
          "[secrets][devices][62g]") {
    Fixture fixture;
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)fixture.registry.add_app(
        "portfolio", "this machine", scope,
        "apa_0b5e1111222233334444555566667777888899990000aaaabbbbccccddddffff");
    const std::string before = bytes(fixture.registry.path());
    const apogee::secrets::AdminMark app = fixture.registry.set_admin("Portfolio", true);
    CHECK(app.found);
    CHECK(app.app);
    CHECK_FALSE(app.changed);
    const apogee::secrets::AdminMark none = fixture.registry.set_admin("nobody", true);
    CHECK_FALSE(none.found);
    CHECK_FALSE(none.app);
    CHECK(bytes(fixture.registry.path()) == before);
}

TEST_CASE(
    "an older registry with no admin field reads unmarked, and a re-paired device starts "
    "unmarked",
    "[secrets][devices][62g]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    {
        std::ofstream out{fixture.registry.path(), std::ios::binary};
        out << R"({"version":1,"devices":[{"name":"old","kind":"phone","paired_at":"2026-11-29T00:00:00Z","last_seen":"","token_sha256":")"
            << apogee::models::sha256_hex(kToken) << R"("}]})";
    }
    REQUIRE(fixture.registry.list().size() == 1);
    CHECK_FALSE(fixture.registry.list().front().admin);
    CHECK_FALSE(fixture.registry.authenticate(kToken)->admin);

    // Revoke takes the mark with the row; pairing the name again starts off.
    CHECK(fixture.registry.set_admin("old", true).changed);
    CHECK(fixture.registry.revoke("old"));
    (void)fixture.registry.add("old", "phone", kToken);
    CHECK_FALSE(fixture.registry.list().front().admin);
}

TEST_CASE("the registry tells its observer a mark and an unmark by name",
          "[secrets][devices][audit][62g]") {
    Fixture fixture;
    (void)fixture.registry.add("dev", "desktop", kToken);
    std::vector<apogee::secrets::RegistryChange> heard;
    (void)apogee::secrets::set_registry_observer(
        [&heard](const apogee::secrets::RegistryChange& change) { heard.push_back(change); });
    (void)fixture.registry.set_admin("dev", true);
    (void)fixture.registry.set_admin("dev", true);
    (void)fixture.registry.set_admin("dev", false);
    (void)apogee::secrets::set_registry_observer({});
    REQUIRE(heard.size() == 2);
    CHECK(heard.at(0).act == "admin on");
    CHECK(heard.at(0).kind == "device");
    CHECK(heard.at(0).names == std::vector<std::string>{"dev"});
    CHECK(heard.at(1).act == "admin off");
}

// ---------------------------------------------------------------------------
// What a local admin screen reads (62h): pending rows with ids and states,
// cancel, rename, and a stable id for every row.
// ---------------------------------------------------------------------------

namespace {

bool hex8(const std::string& id) {
    return id.size() == 8 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

}  // namespace

TEST_CASE("a pending row has an id and a state, and its view carries no code, secret or hash",
          "[secrets][devices][62h]") {
    Fixture fixture;
    const apogee::secrets::PendingView minted =
        fixture.registry.begin_pairing(kCode, kSecret, "phone");
    CHECK(hex8(minted.id));
    CHECK(minted.state == "waiting");
    CHECK(minted.name == "phone");
    CHECK(minted.kind == "device");
    CHECK(minted.paired_as.empty());
    CHECK_FALSE(minted.created_at.empty());
    CHECK_FALSE(minted.expires_at.empty());
    CHECK(minted.attempts_left == apogee::secrets::kPairingAttempts);
    const std::vector<apogee::secrets::PendingView> rows = fixture.registry.pairings();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == minted.id);
    CHECK(rows[0].state == "waiting");
    // The id is not the code's: neither the code nor its hash holds it.
    CHECK(pairing_verifier(kCode).find(minted.id) == std::string::npos);
    const std::string file = bytes(fixture.registry.path());
    CHECK(file.find("ABCDE") == std::string::npos);
    CHECK(file.find(kSecret) == std::string::npos);
}

TEST_CASE("a redeemed row stays, naming what it paired as, until its expiry has passed",
          "[secrets][devices][62h]") {
    Fixture fixture;
    const auto minted = fixture.registry.begin_pairing(kCode, kSecret, "phone");
    REQUIRE(fixture.registry.redeem(proves(kCode), "", "phone", kToken).paired);
    CHECK_FALSE(fixture.registry.pending().has_value());
    auto rows = fixture.registry.pairings();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].id == minted.id);
    CHECK(rows[0].state == "redeemed");
    CHECK(rows[0].paired_as == "phone");
    // Its hashes are gone with its use.
    const std::string file = bytes(fixture.registry.path());
    CHECK(file.find(pairing_verifier(kCode)) == std::string::npos);
    CHECK(file.find(pairing_verifier(kSecret)) == std::string::npos);

    // Kept until its original expiry, then pruned at the next locked write.
    fixture.at += apogee::secrets::kPairingLifetime + std::chrono::seconds{1};
    CHECK(fixture.registry.pairings().size() == 1);
    (void)fixture.registry.add("another", "", "apd_another");
    CHECK(fixture.registry.pairings().empty());
}

TEST_CASE("a cancelled code drops both hashes and is refused as an unknown one",
          "[secrets][devices][62h]") {
    Fixture fixture;
    const auto minted = fixture.registry.begin_pairing(kCode, kSecret, "phone");
    const apogee::secrets::CancelResult cancelled = fixture.registry.cancel_pending(minted.id);
    CHECK(cancelled.outcome == apogee::secrets::CancelOutcome::Cancelled);
    CHECK(cancelled.pairing.state == "cancelled");
    const std::string file = bytes(fixture.registry.path());
    CHECK(file.find(pairing_verifier(kCode)) == std::string::npos);
    CHECK(file.find(pairing_verifier(kSecret)) == std::string::npos);
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }
    CHECK_FALSE(fixture.registry.pending().has_value());
    // The exchange refuses it exactly as it refuses a code it never minted.
    const auto refused = fixture.registry.redeem(proves(kCode), "", "", kToken);
    const auto unknown = fixture.registry.redeem(proves("ZZZZZ-ZZZZZ"), "", "", kToken);
    CHECK_FALSE(refused.paired);
    CHECK(refused.refusal == unknown.refusal);
    CHECK(fixture.registry.list().empty());
    // The row says how it ended; a second cancel says it already had.
    CHECK(fixture.registry.pairings().at(0).state == "cancelled");
    CHECK(fixture.registry.cancel_pending(minted.id).outcome ==
          apogee::secrets::CancelOutcome::Ended);
    CHECK(fixture.registry.cancel_pending("ffffffff").outcome ==
          apogee::secrets::CancelOutcome::NotFound);
}

TEST_CASE("a redeemed row is not cancelled, and all waiting codes cancel at once",
          "[secrets][devices][62h]") {
    Fixture fixture;
    const auto first = fixture.registry.begin_pairing(kCode, kSecret, "phone");
    REQUIRE(fixture.registry.redeem(proves(kCode), "", "", kToken).paired);
    const auto refused = fixture.registry.cancel_pending(first.id);
    CHECK(refused.outcome == apogee::secrets::CancelOutcome::Redeemed);
    CHECK(refused.pairing.paired_as == "phone");

    const auto second = fixture.registry.begin_pairing("22222-22222", "SECOND", "tablet");
    const std::vector<apogee::secrets::PendingView> all = fixture.registry.cancel_all_pending();
    REQUIRE(all.size() == 1);
    CHECK(all[0].id == second.id);
    CHECK_FALSE(fixture.registry.pending().has_value());
    CHECK(fixture.registry.cancel_all_pending().empty());
}

TEST_CASE("a new pairing cancels the one waiting, and a burned or expired row says so",
          "[secrets][devices][62h]") {
    Fixture fixture;
    const auto first = fixture.registry.begin_pairing(kCode, kSecret, "");
    const auto second = fixture.registry.begin_pairing("22222-22222", "SECOND", "");
    CHECK(first.id != second.id);
    auto rows = fixture.registry.pairings();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].state == "cancelled");
    CHECK(rows[1].state == "waiting");
    for (int i = 0; i < apogee::secrets::kPairingAttempts; ++i) {
        (void)fixture.registry.redeem(proves("ZZZZZ-ZZZZZ"), "", "", kToken);
    }
    CHECK(fixture.registry.pairings().at(1).state == "burned");
    CHECK(fixture.registry.pairings().at(1).attempts_left == 0);

    const auto third = fixture.registry.begin_pairing("33333-33333", "THIRD", "");
    fixture.at += apogee::secrets::kPairingLifetime + std::chrono::seconds{1};
    // Past its expiry, unwritten, the row reads expired.
    const auto late = fixture.registry.pairings();
    REQUIRE_FALSE(late.empty());
    CHECK(late.back().id == third.id);
    CHECK(late.back().state == "expired");
}

TEST_CASE("a pairing with no QR secret is completed by its code alone", "[secrets][devices][62h]") {
    Fixture fixture;
    (void)fixture.registry.begin_pairing(kCode, "", "phone");
    const nlohmann::json stored = nlohmann::json::parse(bytes(fixture.registry.path()));
    CHECK(stored["pairings"][0]["secret_sha256"] == "");
    // An empty proof completes nothing.
    CHECK_FALSE(fixture.registry.redeem(proves(""), "", "", kToken).paired);
    CHECK(fixture.registry.redeem(proves(kCode), "", "", kToken).paired);
}

TEST_CASE("a rename is unique ignoring case, refuses a name held, and keeps the token",
          "[secrets][devices][62h]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    (void)fixture.registry.add("tablet", "tablet", "apd_tablet");
    (void)fixture.registry.add_app("portfolio", "phone", mock_only(), kAppToken);
    using apogee::secrets::RenameOutcome;

    const auto taken = fixture.registry.rename("phone", "TABLET", "device");
    CHECK(taken.outcome == RenameOutcome::Taken);
    CHECK(taken.holder == "tablet");
    CHECK(fixture.registry.rename("phone", "portfolio", "device").holder == "portfolio");
    CHECK(fixture.registry.rename("phone", "This Machine", "device").outcome ==
          RenameOutcome::Invalid);
    CHECK(fixture.registry.rename("phone", " \t", "device").outcome == RenameOutcome::Invalid);
    CHECK(fixture.registry.rename("nobody", "x", "device").outcome == RenameOutcome::NotFound);
    CHECK(fixture.registry.rename("portfolio", "x", "device").outcome == RenameOutcome::WrongKind);
    CHECK(fixture.registry.rename("phone", "x", "app").outcome == RenameOutcome::WrongKind);

    const auto renamed = fixture.registry.rename("PHONE", "Taylor's iPhone", "device");
    REQUIRE(renamed.outcome == RenameOutcome::Renamed);
    CHECK(renamed.from == "phone");
    CHECK(renamed.row.name == "Taylor's iPhone");
    CHECK(renamed.apps == std::vector<std::string>{"portfolio"});
    if (apogee::harness::supports_private_modes()) {
        CHECK(private_file(fixture.registry.path()));
    }
    // The token still opens the row, under its new name; its apps name it.
    DeviceRegistry server{devices_path(fixture.config)};
    CHECK(server.authenticate(kToken)->name == "Taylor's iPhone");
    CHECK(server.authenticate(kAppToken)->device == "Taylor's iPhone");
    // A case-only rename is the row's own name, never a clash.
    CHECK(fixture.registry.rename("taylor's iphone", "Taylor's IPHONE", "device").outcome ==
          RenameOutcome::Renamed);
    // The same name again changes nothing.
    CHECK(fixture.registry.rename("Taylor's IPHONE", "Taylor's IPHONE", "device").outcome ==
          RenameOutcome::Unchanged);
    // A former name is held: no other row may take it, so its old records
    // never pass to another.
    const auto former = fixture.registry.rename("tablet", "phone", "device");
    CHECK(former.outcome == RenameOutcome::Taken);
    CHECK(former.holder == "Taylor's IPHONE");
}

TEST_CASE("a device's rename moves a waiting app pairing on it too", "[secrets][devices][62h]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    (void)fixture.registry.begin_app_pairing(kCode, kSecret, "portfolio", "phone", mock_only());
    REQUIRE(fixture.registry.rename("phone", "iPhone", "device").outcome ==
            apogee::secrets::RenameOutcome::Renamed);
    CHECK(fixture.registry.pairings().at(0).device == "iPhone");
    const auto result = fixture.registry.redeem(proves(kCode), apogee::secrets::RedeemOffer{},
                                                [](bool) { return std::string{kAppToken}; });
    REQUIRE(result.paired);
    CHECK(result.device.device == "iPhone");
}

TEST_CASE("every row gains a stable id at the first write; a record by id or former name is its",
          "[secrets][devices][62h]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    const std::string older =
        R"({"version":1,"devices":[{"name":"phone","kind":"phone","paired_at":"2026-11-29T00:00:00Z","last_seen":"2026-11-29T00:00:00Z","token_sha256":")" +
        apogee::models::sha256_hex(kToken) +
        R"("},{"name":"portfolio","kind":"app","paired_at":"2026-11-30T00:00:00Z","last_seen":"2026-11-30T00:00:00Z","token_sha256":")" +
        apogee::models::sha256_hex(kAppToken) +
        R"(","device":"phone","scope":{"backends":["mock"],"collections":[],"tools":[],"commands":[],"tasks":[]}}]})";
    {
        std::ofstream out{fixture.registry.path(), std::ios::binary};
        out << older;
    }
    // Read, the 59a/59f file is what it was: no id yet, nothing written.
    const auto before = fixture.registry.list();
    REQUIRE(before.size() == 2);
    CHECK(before[0].id.empty());
    CHECK(bytes(fixture.registry.path()) == older);
    // A record made before ids, by name, is the row's.
    CHECK(apogee::secrets::owns_record("app:portfolio", before[1]));
    CHECK_FALSE(apogee::secrets::owns_record("app:other", before[1]));
    CHECK_FALSE(apogee::secrets::owns_record("device:portfolio", before[1]));

    // The first locked write mints every row's id.
    (void)fixture.registry.add("tablet", "tablet", "apd_tablet");
    const auto after = fixture.registry.list();
    REQUIRE(after.size() == 3);
    for (const DeviceView& row : after) {
        CHECK(hex8(row.id));
    }
    CHECK(after[0].name == "phone");
    const std::string id = after[1].id;
    CHECK(apogee::secrets::record_owner(after[1]) == "app:" + id);
    CHECK(apogee::secrets::record_owner(after[0]) == "device:" + after[0].id);

    // A rename keeps the id, and a record by the former name still resolves.
    REQUIRE(fixture.registry.rename("portfolio", "job-hunter", "app").outcome ==
            apogee::secrets::RenameOutcome::Renamed);
    const DeviceView renamed = fixture.registry.list()[1];
    CHECK(renamed.id == id);
    CHECK(renamed.aliases == std::vector<std::string>{"portfolio"});
    CHECK(apogee::secrets::owns_record("app:" + id, renamed));
    CHECK(apogee::secrets::owns_record("app:portfolio", renamed));
    CHECK(apogee::secrets::owns_record("app:job-hunter", renamed));
    CHECK(fixture.registry.authenticate(kAppToken)->id == id);
}

TEST_CASE("a legacy waiting pairing is read as a waiting row", "[secrets][devices][62h]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    const auto expires = std::chrono::duration_cast<std::chrono::seconds>(
                             (fixture.at + std::chrono::minutes{5}).time_since_epoch())
                             .count();
    {
        std::ofstream out{fixture.registry.path(), std::ios::binary};
        out << R"({"version":1,"devices":[],"pending":{"code_sha256":")" << pairing_verifier(kCode)
            << R"(","secret_sha256":"","name":"phone","expires_unix":)" << expires
            << R"(,"attempts_left":5}})";
    }
    const auto rows = fixture.registry.pairings();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].state == "waiting");
    CHECK(hex8(rows[0].id));
    CHECK(fixture.registry.pairings()[0].id == rows[0].id);
    CHECK(fixture.registry.redeem(proves(kCode), "", "", kToken).paired);
}

TEST_CASE("the registry tells its observer a cancel and a rename by id and names",
          "[secrets][devices][audit][62h]") {
    Fixture fixture;
    (void)fixture.registry.add("phone", "phone", kToken);
    const auto minted = fixture.registry.begin_pairing(kCode, kSecret, "tablet");
    std::vector<apogee::secrets::RegistryChange> heard;
    (void)apogee::secrets::set_registry_observer(
        [&heard](const apogee::secrets::RegistryChange& change) { heard.push_back(change); });
    (void)fixture.registry.cancel_pending(minted.id);
    (void)fixture.registry.rename("phone", "iPhone", "device");
    (void)apogee::secrets::set_registry_observer({});
    REQUIRE(heard.size() == 2);
    CHECK(heard.at(0).act == "pairing cancelled");
    CHECK(heard.at(0).id == minted.id);
    CHECK(heard.at(1).act == "renamed");
    CHECK(heard.at(1).names == std::vector<std::string>{"phone", "iPhone"});
    CHECK(hex8(heard.at(1).id));
}

// ---------------------------------------------------------------------------
// People (63a): every row bound to a person, absent for the owner's.
// ---------------------------------------------------------------------------

TEST_CASE("a row bound to a person round-trips; an unbound row is the owner's and writes none",
          "[secrets][devices][63a]") {
    Fixture fixture;
    (void)fixture.registry.add("Owner's mac", "desktop", kToken);
    CHECK(bytes(fixture.registry.path()).find("\"person\"") == std::string::npos);
    (void)fixture.registry.add("Bob's phone", "phone", "apd_bob", "p_0123456789abcdef");
    (void)fixture.registry.add_app("helper", "Bob's phone", mock_only(), kAppToken,
                                   "p_0123456789abcdef");
    DeviceRegistry reader{fixture.registry.path()};
    CHECK(reader.authenticate(kToken)->person.empty());
    CHECK(reader.authenticate("apd_bob")->person == "p_0123456789abcdef");
    CHECK(reader.authenticate(kAppToken)->person == "p_0123456789abcdef");
}

TEST_CASE("a pairing for a person mints a row bound to them", "[secrets][devices][63a]") {
    Fixture fixture;
    (void)fixture.registry.begin_pairing(kCode, kSecret, "Bob's phone", "p_0123456789abcdef");
    CHECK(fixture.registry.pending()->person == "p_0123456789abcdef");
    const auto result = fixture.registry.redeem(proves(kCode), "", "phone", kToken);
    REQUIRE(result.paired);
    CHECK(result.device.person == "p_0123456789abcdef");

    (void)fixture.registry.begin_app_pairing(kCode, kSecret, "helper", "Bob's phone", mock_only(),
                                             "p_0123456789abcdef");
    const auto app = fixture.registry.redeem(proves(kCode), apogee::secrets::RedeemOffer{},
                                             [](bool) { return std::string{kAppToken}; });
    REQUIRE(app.paired);
    CHECK(app.device.person == "p_0123456789abcdef");
}

TEST_CASE("a person field that is not a string is kept unreadable, never the owner's",
          "[secrets][devices][63a]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.registry.path().parent_path());
    {
        std::ofstream out{fixture.registry.path()};
        out << R"({"version":1,"devices":[{"name":"phone","person":7,"token_sha256":")"
            << apogee::models::sha256_hex(kToken) << R"("}]})";
    }
    const auto admitted = fixture.registry.authenticate(kToken);
    REQUIRE(admitted.has_value());
    CHECK_FALSE(admitted->person.empty());
}

TEST_CASE("revoking a person takes their devices, their apps and their waiting pairing at once",
          "[secrets][devices][63a]") {
    Fixture fixture;
    (void)fixture.registry.add("Owner's mac", "desktop", kToken);
    (void)fixture.registry.add("Bob's phone", "phone", "apd_bob", "p_b");
    (void)fixture.registry.add_app("helper", "Bob's phone", mock_only(), kAppToken, "p_b");
    (void)fixture.registry.begin_pairing(kCode, kSecret, "Bob's laptop", "p_b");
    CHECK(fixture.registry.revoke_person("p_b") ==
          std::vector<std::string>{"Bob's phone", "helper"});
    CHECK(fixture.registry.list().size() == 1);
    CHECK_FALSE(fixture.registry.pending().has_value());
    CHECK_FALSE(fixture.registry.authenticate("apd_bob").has_value());
    CHECK(fixture.registry.revoke_person("").empty());
    CHECK(fixture.registry.list().size() == 1);
}
