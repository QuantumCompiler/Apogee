#include "tls/identity.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <string>

#include "contracts/layout.h"
#include "support/env_guard.h"

/// The server's TLS identity (59a): made once and reused, a supplied pair
/// loaded, a key readable beyond its owner refused, and a pin that is the
/// same across loads.
namespace {

namespace fs = std::filesystem;
using apogee::tls::Identity;
using apogee::tls::TlsError;

struct Fixture {
    apogee::testing::TempDir home{"tls-identity-" + std::to_string(std::random_device{}())};
    fs::path config = home.path() / "config" / "config.json";
};

std::string bytes(const fs::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out{path, std::ios::binary};
    out << text;
}

}  // namespace

TEST_CASE("nothing exists until an identity is asked for", "[tls][identity]") {
    const Fixture fixture;
    CHECK_FALSE(apogee::tls::load_self_signed(fixture.config).has_value());
    CHECK_FALSE(fs::exists(apogee::tls::tls_dir(fixture.config)));
}

TEST_CASE("the self-signed identity is made once, private, and reused with the same pin",
          "[tls][identity]") {
    const Fixture fixture;
    const Identity made = apogee::tls::load_or_create_self_signed(fixture.config, "host.local");
    CHECK(made.generated);
    CHECK_FALSE(made.supplied);
    CHECK(made.pin.starts_with(apogee::tls::kPinPrefix));
    CHECK(made.pin.size() == apogee::tls::kPinPrefix.size() + 44);  // base64 of 32 bytes
    CHECK(made.certificate_pem.starts_with("-----BEGIN CERTIFICATE-----"));
    CHECK(made.private_key_pem.find("PRIVATE KEY-----") != std::string::npos);
    const fs::path key = apogee::tls::identity_key_path(fixture.config);
    REQUIRE(fs::exists(key));
    REQUIRE(fs::exists(apogee::tls::identity_cert_path(fixture.config)));
    if (apogee::harness::supports_private_modes()) {
        const fs::perms mode = fs::status(key).permissions() & fs::perms::mask;
        CHECK(mode == (fs::perms::owner_read | fs::perms::owner_write));
    }

    const Identity again = apogee::tls::load_or_create_self_signed(fixture.config, "other");
    CHECK_FALSE(again.generated);
    CHECK(again.pin == made.pin);
    CHECK(again.certificate_pem == made.certificate_pem);
    CHECK(apogee::tls::pin_of(made.certificate_pem) == made.pin);

    // Deleting it makes a new one, with a new pin: every device pairs again.
    fs::remove_all(apogee::tls::tls_dir(fixture.config));
    const Identity fresh = apogee::tls::load_or_create_self_signed(fixture.config, "host.local");
    CHECK(fresh.generated);
    CHECK(fresh.pin != made.pin);
}

TEST_CASE("a supplied pair is loaded, and its pin is its own", "[tls][identity]") {
    const Fixture fixture;
    const Identity made = apogee::tls::load_or_create_self_signed(fixture.config, "x");
    const fs::path certificate = fixture.home.path() / "mine" / "cert.pem";
    const fs::path key = fixture.home.path() / "mine" / "key.pem";
    write(certificate, made.certificate_pem);
    write(key, made.private_key_pem);
    fs::permissions(key, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
    const Identity supplied = apogee::tls::load_supplied(certificate, key);
    CHECK(supplied.supplied);
    CHECK(supplied.pin == made.pin);
}

TEST_CASE("a key readable beyond its owner is refused, naming chmod 600", "[tls][identity]") {
    if (!apogee::harness::supports_private_modes()) {
        SKIP("no POSIX file modes on this platform");
    }
    const Fixture fixture;
    const Identity made = apogee::tls::load_or_create_self_signed(fixture.config, "x");
    const fs::path key = apogee::tls::identity_key_path(fixture.config);
    fs::permissions(key, fs::perms::group_read, fs::perm_options::add);
    CHECK(apogee::tls::key_mode_refusal(key).find("chmod 600") != std::string::npos);
    CHECK_THROWS_AS(apogee::tls::load_self_signed(fixture.config), TlsError);
    CHECK_THROWS_AS(
        apogee::tls::load_supplied(apogee::tls::identity_cert_path(fixture.config), key), TlsError);
    (void)made;
}

TEST_CASE("a pair that does not match, or is not PEM, or is half there, is refused",
          "[tls][identity]") {
    const Fixture fixture;
    const Identity first = apogee::tls::load_or_create_self_signed(fixture.config, "x");
    const Fixture other;
    const Identity second = apogee::tls::load_or_create_self_signed(other.config, "y");
    CHECK_THROWS_AS(apogee::tls::load_supplied(apogee::tls::identity_cert_path(fixture.config),
                                               apogee::tls::identity_key_path(other.config)),
                    TlsError);
    CHECK_THROWS_AS(apogee::tls::pin_of("not a certificate"), TlsError);
    fs::remove(apogee::tls::identity_cert_path(fixture.config));
    CHECK_THROWS_AS(apogee::tls::load_or_create_self_signed(fixture.config, "x"), TlsError);
    // Never overwritten: the key that was there is still there.
    CHECK(bytes(apogee::tls::identity_key_path(fixture.config)) == first.private_key_pem);
    (void)second;
}

TEST_CASE("random bytes and HMAC-SHA256 are what they say", "[tls][crypto]") {
    std::set<std::string> draws;
    for (int i = 0; i < 16; ++i) {
        const std::string draw = apogee::tls::random_bytes(32);
        CHECK(draw.size() == 32);
        draws.insert(draw);
    }
    CHECK(draws.size() == 16);
    CHECK(apogee::tls::random_bytes(5000).size() == 5000);
    // RFC 4231, test case 2.
    CHECK(apogee::tls::hmac_sha256_hex("Jefe", "what do ya want for nothing?") ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}
