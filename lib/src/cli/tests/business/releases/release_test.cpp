#include "releases/release.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

/// A release as `apogee update` reads it (64a): the document GitHub's API
/// answers, each target's archive among its assets, the tag rule the
/// installers share, and the versions compared.
///
/// `fixtures/releases/v0.2.1.json` is v0.2.1's document as the ticket
/// recorded it (2026-11-26): its six assets' names and sizes. The ticket
/// kept no digest values, so each `digest` there is a stand-in of the same
/// shape (`sha256:<64 hex>`); no test reads one for what it is.
namespace {

using apogee::platform::Architecture;
using apogee::platform::OperatingSystem;
using apogee::releases::compare_versions;
using apogee::releases::parse_release;
using apogee::releases::ParsedRelease;

[[nodiscard]] std::string fixture(const std::string& name) {
    const std::filesystem::path path =
        std::filesystem::path{APOGEE_TEST_FIXTURES} / "releases" / name;
    std::ifstream in{path, std::ios::binary};
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_CASE("each target's archive is the pipeline's name for it", "[releases][64a]") {
    using apogee::releases::archive_name;
    CHECK(archive_name(OperatingSystem::MacOS, Architecture::Arm64) == "apogee-macos-arm64.tar.gz");
    CHECK(archive_name(OperatingSystem::Linux, Architecture::X64) == "apogee-linux-x64.tar.gz");
    CHECK(archive_name(OperatingSystem::Linux, Architecture::Arm64) == "apogee-linux-arm64.tar.gz");
    CHECK(archive_name(OperatingSystem::Windows, Architecture::X64) == "apogee-windows-x64.zip");
    CHECK(archive_name(OperatingSystem::Windows, Architecture::Arm64) ==
          "apogee-windows-arm64.zip");
    // No Intel Mac target (2026-09-19): no archive, never a guessed name.
    CHECK(archive_name(OperatingSystem::MacOS, Architecture::X64).empty());
    CHECK(apogee::releases::binary_name(OperatingSystem::Windows) == "apogee.exe");
    CHECK(apogee::releases::binary_name(OperatingSystem::Linux) == "apogee");
    CHECK_FALSE(archive_name().empty());  // this host is a target
}

TEST_CASE("v0.2.1's document reads as its release, each asset with its digest", "[releases][64a]") {
    const ParsedRelease parsed = parse_release(fixture("v0.2.1.json"));
    REQUIRE(parsed.error.empty());
    REQUIRE(parsed.release.has_value());
    const apogee::releases::Release& release = *parsed.release;
    CHECK(release.tag == "v0.2.1");
    CHECK(release.version == "0.2.1");
    REQUIRE(release.assets.size() == 6);

    const auto* mac = apogee::releases::find_asset(release, "apogee-macos-arm64.tar.gz");
    REQUIRE(mac != nullptr);
    CHECK(mac->size == 14444313);
    CHECK(mac->url ==
          "https://github.com/QuantumCompiler/Apogee/releases/download/v0.2.1/"
          "apogee-macos-arm64.tar.gz");
    CHECK(mac->sha256.size() == 64);
    CHECK(mac->sha256.find_first_not_of("0123456789abcdef") == std::string::npos);
    for (const auto& [name, size] : {std::pair{"apogee-windows-x64.zip", 18253241},
                                     {"apogee-windows-arm64.zip", 13657021},
                                     {"apogee-linux-x64.tar.gz", 308966596},
                                     {"apogee-linux-arm64.tar.gz", 297568016},
                                     {"apogee-gui-darwin.zip", 6142430}}) {
        INFO(name);
        const auto* asset = apogee::releases::find_asset(release, name);
        REQUIRE(asset != nullptr);
        CHECK(asset->size == size);
        CHECK(asset->sha256.size() == 64);
    }
    CHECK(apogee::releases::find_asset(release, "apogee-macos-x64.tar.gz") == nullptr);
}

TEST_CASE("a digest that is not sha256 is none, and a draft or tagless document is no release",
          "[releases][64a]") {
    using apogee::releases::published_sha256;
    CHECK(published_sha256("sha256:" + std::string(64, 'A')) == std::string(64, 'a'));
    CHECK(published_sha256("sha256:abc").empty());
    CHECK(published_sha256("md5:" + std::string(32, 'a')).empty());
    CHECK(published_sha256("sha256:" + std::string(63, 'a') + "g").empty());
    CHECK(published_sha256("").empty());

    const ParsedRelease none = parse_release(
        R"({"tag_name":"v0.2.0","draft":false,"assets":[{"name":"apogee-linux-x64.tar.gz",)"
        R"("size":3,"browser_download_url":"https://github.com/QuantumCompiler/Apogee/releases/)"
        R"(download/v0.2.0/apogee-linux-x64.tar.gz"}]})");
    REQUIRE(none.release.has_value());
    CHECK(none.release->assets.front().sha256.empty());

    CHECK_FALSE(
        parse_release(R"({"tag_name":"v0.2.3","draft":true,"assets":[]})").release.has_value());
    CHECK_FALSE(parse_release(R"({"assets":[]})").release.has_value());
    const ParsedRelease broken = parse_release("{not json");
    CHECK_FALSE(broken.release.has_value());
    CHECK_FALSE(broken.error.empty());
    // A tag that is no version is kept as the tag, its version empty.
    const ParsedRelease odd = parse_release(R"({"tag_name":"nightly","assets":[]})");
    REQUIRE(odd.release.has_value());
    CHECK(odd.release->version.empty());
}

TEST_CASE("a named release is its tag with or without its v, as the installers read it",
          "[releases][64a]") {
    using apogee::releases::release_tag;
    CHECK(release_tag("0.2.1") == "v0.2.1");
    CHECK(release_tag("v0.2.1") == "v0.2.1");
    CHECK(release_tag("latest").empty());
    CHECK(release_tag("").empty());
    CHECK(release_tag("nightly") == "vnightly");  // passed on, refused naming it
}

TEST_CASE("versions compare as numbers: latest, same, older, with and without the v",
          "[releases][64a]") {
    CHECK(compare_versions("0.2.1", "0.2.2") == -1);
    CHECK(compare_versions("0.2.2", "0.2.2") == 0);
    CHECK(compare_versions("v0.2.2", "0.2.2") == 0);
    CHECK(compare_versions("0.2.10", "0.2.9") == 1);
    CHECK(compare_versions("1.0.0", "0.99.99") == 1);
    CHECK(compare_versions("0.3.0", "v0.2.9") == 1);
    CHECK_FALSE(compare_versions("0.2", "0.2.0").has_value());
    CHECK_FALSE(compare_versions("nightly", "0.2.0").has_value());
    CHECK_FALSE(compare_versions("0.2.x", "0.2.0").has_value());
    CHECK_FALSE(compare_versions("0.2.1-rc1", "0.2.1").has_value());
    const auto parsed = apogee::releases::parse_version("v1.22.333");
    REQUIRE(parsed.has_value());
    CHECK(parsed->major == 1);
    CHECK(parsed->minor == 22);
    CHECK(parsed->patch == 333);
}
