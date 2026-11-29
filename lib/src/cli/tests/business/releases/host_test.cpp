#include "releases/host.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "contracts/cancellation.h"
#include "support/env_guard.h"
#include "support/fake_transport.h"

/// Where releases come from (64a): GitHub's anonymous API read through an
/// injected transport -- the answers a real lookup gets, a rate limit among
/// them, scripted -- and the folder host the install-parity gate stands up.
/// Never the network.
namespace {

using apogee::releases::Lookup;
using apogee::releases::LookupOutcome;
using apogee::testing::FakeTransport;

[[nodiscard]] std::string fixture() {
    std::ifstream in{std::filesystem::path{APOGEE_TEST_FIXTURES} / "releases" / "v0.2.1.json",
                     std::ios::binary};
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::string drain(const apogee::models::ByteSource& source, bool& ok,
                                std::string& error) {
    std::string bytes;
    ok = source(
        [&bytes](std::string_view chunk) {
            bytes += chunk;
            return true;
        },
        error);
    return bytes;
}

/// The host, with a view of what it was asked.
struct Scripted {
    FakeTransport* transport = nullptr;
    std::unique_ptr<apogee::releases::ReleaseHost> host;
};

[[nodiscard]] Scripted scripted(std::vector<FakeTransport::Reply> replies) {
    auto transport = std::make_unique<FakeTransport>(std::move(replies));
    Scripted out;
    out.transport = transport.get();
    out.host = apogee::releases::github_host(std::move(transport), {.attempts = 1});
    return out;
}

}  // namespace

TEST_CASE("the lookup asks GitHub's anonymous API for the latest or a tag, and reads the release",
          "[releases][host][64a]") {
    CHECK(apogee::releases::lookup_url("") ==
          "https://api.github.com/repos/QuantumCompiler/Apogee/releases/latest");
    CHECK(apogee::releases::lookup_url("v0.2.1") ==
          "https://api.github.com/repos/QuantumCompiler/Apogee/releases/tags/v0.2.1");

    Scripted github = scripted({{.status = 200, .body = fixture()}});
    const Lookup lookup =
        github.host->lookup("v0.2.1", apogee::harness::CancellationToken::create());
    REQUIRE(lookup.outcome == LookupOutcome::Found);
    REQUIRE(lookup.release.has_value());
    CHECK(lookup.release->tag == "v0.2.1");

    REQUIRE(github.transport->requests().size() == 1);
    const apogee::backends::HttpRequest& request = github.transport->requests().front();
    CHECK(request.method == "GET");
    CHECK(request.url == apogee::releases::lookup_url("v0.2.1"));
    // No secret: nothing but the API's own headers -- never an Authorization.
    for (const apogee::backends::HttpHeader& header : request.headers) {
        INFO(header.name);
        CHECK(header.name != "Authorization");
        CHECK(header.value.find("token") == std::string::npos);
    }
}

TEST_CASE("a missing release, a rate limit, an outage and any other answer read as such",
          "[releases][host][64a]") {
    using apogee::backends::HttpResponse;
    using apogee::releases::read_lookup;
    const auto now = std::chrono::system_clock::time_point{std::chrono::seconds{1764000000}};

    HttpResponse missing;
    missing.status = 404;
    const Lookup tag = read_lookup(missing, "v9.9.9", now);
    CHECK(tag.outcome == LookupOutcome::NoSuchRelease);
    CHECK(tag.error == "no release v9.9.9 is published");
    CHECK(read_lookup(missing, "", now).error == "no release is published yet");

    // GitHub's anonymous limit: a 403 saying none remain, and when it resets.
    HttpResponse limited;
    limited.status = 403;
    limited.rate_limit_remaining = "0";
    limited.rate_limit_reset = "1764003600";
    const Lookup rate = read_lookup(limited, "", now);
    CHECK(rate.outcome == LookupOutcome::RateLimited);
    REQUIRE(rate.retry_at.has_value());
    CHECK(*rate.retry_at ==
          std::chrono::system_clock::time_point{std::chrono::seconds{1764003600}});

    // A 429 is a limit too, lifting after its retry-after.
    HttpResponse secondary;
    secondary.status = 429;
    secondary.retry_after = std::chrono::milliseconds{60000};
    const Lookup later = read_lookup(secondary, "", now);
    CHECK(later.outcome == LookupOutcome::RateLimited);
    REQUIRE(later.retry_at.has_value());
    CHECK(*later.retry_at == now + std::chrono::seconds{60});

    // A 403 that is not the limit is a refusal like any other answer.
    HttpResponse forbidden;
    forbidden.status = 403;
    CHECK(read_lookup(forbidden, "", now).outcome == LookupOutcome::Failed);
    HttpResponse broken;
    broken.status = 502;
    const Lookup failed = read_lookup(broken, "", now);
    CHECK(failed.outcome == LookupOutcome::Failed);
    CHECK(failed.error == "GitHub answered 502");
    HttpResponse garbled;
    garbled.status = 200;
    garbled.body = "<html>";
    CHECK(read_lookup(garbled, "", now).outcome == LookupOutcome::Failed);

    // No network: the transport failing is said as unreachable.
    Scripted offline =
        scripted({{.transport_error = true, .error_message = "Could not resolve host"}});
    const Lookup unreachable =
        offline.host->lookup("", apogee::harness::CancellationToken::create());
    CHECK(unreachable.outcome == LookupOutcome::Unreachable);
    CHECK(unreachable.error.find("Could not resolve host") != std::string::npos);
}

TEST_CASE("an asset downloads only from the repository's release URLs, over HTTPS",
          "[releases][host][64a]") {
    Scripted github = scripted({{.status = 200, .body = "archive bytes", .chunk_size = 3}});
    apogee::releases::Release release{.tag = "v0.2.2", .version = "0.2.2", .assets = {}};
    const apogee::releases::ReleaseAsset good{
        .name = "apogee-linux-x64.tar.gz",
        .url =
            "https://github.com/QuantumCompiler/Apogee/releases/download/v0.2.2/"
            "apogee-linux-x64.tar.gz",
        .size = 13,
        .sha256 = std::string(64, 'a')};
    bool ok = false;
    std::string error;
    const auto token = apogee::harness::CancellationToken::create();
    CHECK(drain(github.host->download(release, good, token), ok, error) == "archive bytes");
    CHECK(ok);
    REQUIRE(github.transport->requests().size() == 1);
    CHECK(github.transport->requests().front().url == good.url);
    CHECK(github.transport->requests().front().follow_redirects);

    for (const std::string url :
         {"http://github.com/QuantumCompiler/Apogee/releases/download/v0.2.2/a.tar.gz",
          "https://evil.example/QuantumCompiler/Apogee/releases/download/v0.2.2/a.tar.gz",
          "https://github.com/someone/else/releases/download/v0.2.2/a.tar.gz",
          "file:///etc/passwd"}) {
        INFO(url);
        apogee::releases::ReleaseAsset bad = good;
        bad.url = url;
        const std::size_t before = github.transport->requests().size();
        ok = true;
        error.clear();
        (void)drain(github.host->download(release, bad, token), ok, error);
        CHECK_FALSE(ok);
        CHECK(error.find("refused") != std::string::npos);
        CHECK(github.transport->requests().size() == before);  // nothing sent
    }

    Scripted gone = scripted({{.status = 404, .body = "Not Found"}});
    ok = true;
    (void)drain(gone.host->download(release, good, token), ok, error);
    CHECK_FALSE(ok);
    CHECK(error.find("404") != std::string::npos);
}

TEST_CASE("the folder host answers from the API's paths, and nothing else",
          "[releases][host][64a]") {
    const apogee::testing::TempDir dir{"release-folder-" + std::to_string(std::random_device{}())};
    std::filesystem::create_directories(dir.path() / "releases" / "tags");
    std::filesystem::create_directories(dir.path() / "download" / "v0.2.1");
    std::ofstream{dir.path() / "releases" / "latest", std::ios::binary} << fixture();
    std::ofstream{dir.path() / "releases" / "tags" / "v0.2.1", std::ios::binary} << fixture();
    std::ofstream{dir.path() / "download" / "v0.2.1" / "apogee-macos-arm64.tar.gz",
                  std::ios::binary}
        << "the planted archive";

    const auto host = apogee::releases::folder_host(dir.path());
    const auto token = apogee::harness::CancellationToken::create();
    const Lookup latest = host->lookup("", token);
    REQUIRE(latest.outcome == LookupOutcome::Found);
    CHECK(latest.release->tag == "v0.2.1");
    CHECK(host->lookup("v0.2.1", token).outcome == LookupOutcome::Found);
    const Lookup absent = host->lookup("v0.1.0", token);
    CHECK(absent.outcome == LookupOutcome::NoSuchRelease);
    CHECK(absent.error == "no release v0.1.0 is published");

    const auto* asset = apogee::releases::find_asset(*latest.release, "apogee-macos-arm64.tar.gz");
    REQUIRE(asset != nullptr);
    bool ok = false;
    std::string error;
    CHECK(drain(host->download(*latest.release, *asset, token), ok, error) ==
          "the planted archive");
    CHECK(ok);
    const auto* missing = apogee::releases::find_asset(*latest.release, "apogee-linux-x64.tar.gz");
    REQUIRE(missing != nullptr);
    (void)drain(host->download(*latest.release, *missing, token), ok, error);
    CHECK_FALSE(ok);
    // A tag that would climb out of the folder is none of its releases.
    CHECK(host->lookup("../../etc", token).outcome == LookupOutcome::NoSuchRelease);
}
