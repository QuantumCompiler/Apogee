#include "releases/stage.h"

#include <filesystem>
#include <functional>
#include <random>
#include <string>
#include <system_error>
#include <utility>

#include "contracts/sha256.h"
#include "platform/platform.h"

namespace apogee::releases {

StagingFolder::StagingFolder(const std::filesystem::path& parent, std::string& error) {
    std::random_device random;
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::filesystem::path candidate =
            parent / ("update-" + std::to_string(platform::current_process_id()) + "-" +
                      std::to_string(random() % 1000000U));
        bool exists = false;
        if (platform::create_private_directory(candidate, exists)) {
            path_ = std::move(candidate);
            error.clear();
            return;
        }
        if (!exists) {
            error = "could not make a staging folder under " + parent.string();
            return;
        }
    }
    error = "could not make a staging folder under " + parent.string();
}

StagingFolder::~StagingFolder() {
    if (!path_.empty()) {
        std::error_code code;
        platform::remove_tree(path_, code);
    }
}

std::filesystem::path staging_parent(const std::filesystem::path& cache_dir) {
    std::error_code code;
    if (!cache_dir.empty() && std::filesystem::is_directory(cache_dir, code)) {
        return cache_dir;
    }
    return std::filesystem::temp_directory_path(code);
}

Staged stage_release(ReleaseHost& host, const Release& release, const ReleaseAsset& asset,
                     const std::filesystem::path& staging, std::string_view binary,
                     const models::ProgressFn& progress,
                     const harness::CancellationToken& cancellation,
                     const std::function<void(StageStep)>& step) {
    Staged out;
    const auto announce = [&step, &cancellation](StageStep reached) {
        if (step) {
            step(reached);
        }
        return !cancellation.stop_requested();
    };
    // Verified before replaced, with no unchecked fallback: no digest, no
    // download.
    if (asset.sha256.empty()) {
        out.error = release.tag + " publishes no sha256 for " + asset.name +
                    ", and an update is never installed unchecked";
        return out;
    }
    const std::filesystem::path archive = staging / platform::path_from_utf8(asset.name);
    const auto cleanup = [&archive]() {
        std::error_code code;
        std::filesystem::remove(archive, code);
    };

    if (!announce(StageStep::Download)) {
        out.outcome = StageOutcome::Cancelled;
        return out;
    }
    models::SourcePromise promise;
    promise.ref = asset.name;
    promise.source = "github";
    promise.source_url = asset.url;
    promise.digest = asset.sha256;
    promise.size = asset.size;
    // The bytes hashed as they pass, so a refusal names what arrived.
    models::Sha256 seen;
    const models::ByteSource source = host.download(release, asset, cancellation);
    const models::ByteSource hashed =
        [&seen, &source](const std::function<bool(std::string_view)>& write, std::string& error) {
            return source(
                [&seen, &write](std::string_view bytes) {
                    seen.update(bytes);
                    return write(bytes);
                },
                error);
        };
    const models::AcquireResult acquired = models::acquire_file(archive, promise, hashed, progress);
    if (cancellation.stop_requested()) {
        cleanup();
        out.outcome = StageOutcome::Cancelled;
        return out;
    }
    if (!acquired.ok) {
        cleanup();
        if (acquired.error.starts_with("digest mismatch")) {
            out.error = asset.name + "'s sha256 is " + seen.hex_digest() +
                        ", but the release publishes " + asset.sha256;
        } else {
            out.error = asset.name + ": " + acquired.error;
        }
        return out;
    }
    out.sha256 = seen.hex_digest();

    if (!announce(StageStep::Unpack)) {
        cleanup();
        out.outcome = StageOutcome::Cancelled;
        return out;
    }
    const std::filesystem::path unpacked_dir = staging / "unpacked";
    std::error_code code;
    std::filesystem::create_directories(unpacked_dir, code);
    out.unpacked = unpack(archive, archive_kind(asset.name), binary, unpacked_dir, cancellation);
    cleanup();
    if (out.unpacked.error == "cancelled" || cancellation.stop_requested()) {
        platform::remove_tree(unpacked_dir, code);
        out.unpacked = {};
        out.outcome = StageOutcome::Cancelled;
        return out;
    }
    if (!out.unpacked.ok()) {
        platform::remove_tree(unpacked_dir, code);
        out.error = asset.name + ": " + out.unpacked.error;
        out.unpacked = {};
        return out;
    }
    out.outcome = StageOutcome::Ready;
    return out;
}

}  // namespace apogee::releases
