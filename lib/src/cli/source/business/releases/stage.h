#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include "contracts/cancellation.h"
#include "models/acquire.h"
#include "releases/host.h"
#include "releases/release.h"
#include "releases/unpack.h"

/// An update's staging (64a): the archive downloaded into a folder of its
/// own, checked against the sha256 the release publishes, and the binary and
/// its stubs unpacked beside it -- all before a byte of the installed binary
/// changes. Verified before replaced: an archive whose digest differs, or a
/// release that publishes none, is refused, and there is no unchecked
/// fallback. The folder goes whole however the run ends.
namespace apogee::releases {

/// One update's staging folder, removed with everything in it when the
/// object goes.
class StagingFolder {
public:
    /// A fresh folder under `parent`, owner-only, `update-<pid>-<n>`;
    /// `error` says why not, and `path()` is then empty.
    StagingFolder(const std::filesystem::path& parent, std::string& error);
    ~StagingFolder();

    StagingFolder(const StagingFolder&) = delete;
    StagingFolder& operator=(const StagingFolder&) = delete;
    StagingFolder(StagingFolder&&) = delete;
    StagingFolder& operator=(StagingFolder&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

/// Where an update stages: the root's `cache/` when it is there -- the
/// install's own folder for downloads and scratch state -- else the system's
/// temporary folder, as the installers' `mktemp -d`. Never a folder of the
/// install made for it: that is the new binary's `check --fix`'s to make.
[[nodiscard]] std::filesystem::path staging_parent(const std::filesystem::path& cache_dir);

/// The steps, in order, each announced before it runs.
enum class StageStep : std::uint8_t { Download, Unpack };

enum class StageOutcome : std::uint8_t { Ready, Refused, Cancelled };

struct Staged {
    StageOutcome outcome = StageOutcome::Refused;
    Unpacked unpacked{};
    /// The archive's sha256 as checked; set once it matched.
    std::string sha256{};
    /// Why not, for `Refused`.
    std::string error{};
};

/// Downloads `asset` of `release` into `staging` through the store's ladder
/// (`models::acquire_file`: streamed to a `.partial`, size and sha256
/// checked, renamed), then unpacks `binary` and the stubs beside it. A
/// release publishing no sha256 for the asset is refused before the
/// download. `step` hears each step before it runs; a stop requested by
/// then, or during one, ends it `Cancelled`.
[[nodiscard]] Staged stage_release(ReleaseHost& host, const Release& release,
                                   const ReleaseAsset& asset, const std::filesystem::path& staging,
                                   std::string_view binary, const models::ProgressFn& progress,
                                   const harness::CancellationToken& cancellation,
                                   const std::function<void(StageStep)>& step = {});

}  // namespace apogee::releases
