#include "releases/stage.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/cancellation.h"
#include "support/archive_builder.h"
#include "support/env_guard.h"

/// An update's staging (64a): the archive downloaded through the store's
/// ladder and checked against the sha256 the release publishes before
/// anything else -- a mismatch, or no digest at all, refused and the
/// download gone -- then unpacked; and the folder removed whole however the
/// run ends.
namespace {

using apogee::releases::Release;
using apogee::releases::ReleaseAsset;
using apogee::releases::StageOutcome;
using apogee::releases::StageStep;

/// A host that serves one archive's bytes, and can be told to stop the run.
class PlantedHost final : public apogee::releases::ReleaseHost {
public:
    explicit PlantedHost(std::string bytes) : bytes_(std::move(bytes)) {}

    apogee::releases::Lookup lookup(std::string_view /*tag*/,
                                    const apogee::harness::CancellationToken& /*cancel*/) override {
        return {};
    }

    apogee::models::ByteSource download(
        const Release& /*release*/, const ReleaseAsset& /*asset*/,
        const apogee::harness::CancellationToken& cancellation) override {
        ++downloads;
        return [this, cancellation](const std::function<bool(std::string_view)>& write,
                                    std::string& error) {
            const std::size_t half = bytes_.size() / 2;
            if (!write(std::string_view{bytes_}.substr(0, half))) {
                return false;
            }
            if (stop_midway) {
                stop_midway();
            }
            if (cancellation.stop_requested()) {
                error = "cancelled";
                return false;
            }
            return write(std::string_view{bytes_}.substr(half));
        };
    }

    int downloads = 0;
    std::function<void()> stop_midway;

private:
    std::string bytes_;
};

[[nodiscard]] std::string tarball() {
    return apogee::testing::gzip_bytes(apogee::testing::tar_bytes({
        {.name = "./apogee", .content = "#!/bin/sh\necho new\n"},
        {.name = "./completions/apogee.bash", .content = "# bash\n", .mode = 0644},
    }));
}

struct Fixture {
    apogee::testing::TempDir dir{"stage-" + std::to_string(std::random_device{}())};
    std::string bytes = tarball();
    Release release{.tag = "v0.2.2", .version = "0.2.2", .assets = {}};
    ReleaseAsset asset{.name = "apogee-linux-x64.tar.gz",
                       .url =
                           "https://github.com/QuantumCompiler/Apogee/releases/download/"
                           "v0.2.2/apogee-linux-x64.tar.gz",
                       .size = static_cast<std::int64_t>(bytes.size()),
                       .sha256 = apogee::testing::sha256_hex(bytes)};
    apogee::harness::CancellationToken token = apogee::harness::CancellationToken::create();
};

[[nodiscard]] std::size_t entries(const std::filesystem::path& dir) {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(dir)) {
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE("a matching archive is downloaded, checked and unpacked, each step said first",
          "[releases][stage][64a]") {
    Fixture fixture;
    PlantedHost host{fixture.bytes};
    std::string error;
    const apogee::releases::StagingFolder staging{fixture.dir.path(), error};
    REQUIRE(error.empty());
    std::vector<StageStep> steps;
    const auto staged = apogee::releases::stage_release(
        host, fixture.release, fixture.asset, staging.path(), "apogee", {}, fixture.token,
        [&steps](StageStep step) { steps.push_back(step); });
    REQUIRE(staged.outcome == StageOutcome::Ready);
    CHECK(staged.sha256 == fixture.asset.sha256);
    CHECK(steps == std::vector<StageStep>{StageStep::Download, StageStep::Unpack});
    CHECK(std::filesystem::exists(staged.unpacked.binary));
    CHECK(staged.unpacked.completions.contains("apogee.bash"));
}

TEST_CASE("a digest that differs, or none published, is refused naming the archive and both values",
          "[releases][stage][64a]") {
    Fixture fixture;
    PlantedHost host{fixture.bytes};
    std::string error;
    const apogee::releases::StagingFolder staging{fixture.dir.path(), error};
    REQUIRE(error.empty());

    SECTION("a mismatch") {
        ReleaseAsset lying = fixture.asset;
        lying.sha256 = std::string(64, '0');
        const auto staged = apogee::releases::stage_release(
            host, fixture.release, lying, staging.path(), "apogee", {}, fixture.token);
        CHECK(staged.outcome == StageOutcome::Refused);
        CHECK(staged.error == "apogee-linux-x64.tar.gz's sha256 is " + fixture.asset.sha256 +
                                  ", but the release publishes " + std::string(64, '0'));
        CHECK(host.downloads == 1);
    }
    SECTION("none published") {
        ReleaseAsset bare = fixture.asset;
        bare.sha256.clear();
        const auto staged = apogee::releases::stage_release(
            host, fixture.release, bare, staging.path(), "apogee", {}, fixture.token);
        CHECK(staged.outcome == StageOutcome::Refused);
        CHECK(staged.error ==
              "v0.2.2 publishes no sha256 for apogee-linux-x64.tar.gz, and an update is never "
              "installed unchecked");
        CHECK(host.downloads == 0);  // refused before a byte moved
    }
    // Either way the download is gone: nothing staged survives a refusal.
    CHECK(entries(staging.path()) == 0);
}

TEST_CASE("a stop before, or during, the download ends it with nothing staged",
          "[releases][stage][64a]") {
    Fixture fixture;
    PlantedHost host{fixture.bytes};
    std::string error;
    const apogee::releases::StagingFolder staging{fixture.dir.path(), error};
    REQUIRE(error.empty());

    SECTION("before the download") {
        const auto staged = apogee::releases::stage_release(
            host, fixture.release, fixture.asset, staging.path(), "apogee", {}, fixture.token,
            [&fixture](StageStep step) {
                if (step == StageStep::Download) {
                    fixture.token.cancel();
                }
            });
        CHECK(staged.outcome == StageOutcome::Cancelled);
        CHECK(host.downloads == 0);
    }
    SECTION("midway through it") {
        host.stop_midway = [&fixture]() { fixture.token.cancel(); };
        const auto staged = apogee::releases::stage_release(
            host, fixture.release, fixture.asset, staging.path(), "apogee", {}, fixture.token);
        CHECK(staged.outcome == StageOutcome::Cancelled);
    }
    SECTION("before the unpacking") {
        const auto staged = apogee::releases::stage_release(
            host, fixture.release, fixture.asset, staging.path(), "apogee", {}, fixture.token,
            [&fixture](StageStep step) {
                if (step == StageStep::Unpack) {
                    fixture.token.cancel();
                }
            });
        CHECK(staged.outcome == StageOutcome::Cancelled);
    }
    CHECK(entries(staging.path()) == 0);
}

TEST_CASE("the staging folder is the root's cache when there is one, and goes whole",
          "[releases][stage][64a]") {
    const apogee::testing::TempDir dir{"stage-parent-" + std::to_string(std::random_device{}())};
    const std::filesystem::path cache = dir.path() / "cache";
    // No cache/: the system's temporary folder, and no folder of the install made.
    CHECK(apogee::releases::staging_parent(cache) == std::filesystem::temp_directory_path());
    CHECK_FALSE(std::filesystem::exists(cache));
    std::filesystem::create_directories(cache);
    CHECK(apogee::releases::staging_parent(cache) == cache);

    std::filesystem::path made;
    {
        std::string error;
        const apogee::releases::StagingFolder staging{cache, error};
        REQUIRE(error.empty());
        made = staging.path();
        CHECK(made.parent_path() == cache);
        CHECK(made.filename().string().starts_with("update-"));
        std::filesystem::create_directories(made / "unpacked" / "completions");
        std::ofstream{made / "unpacked" / "apogee"} << "x";
    }
    CHECK_FALSE(std::filesystem::exists(made));
    CHECK(entries(cache) == 0);
}
