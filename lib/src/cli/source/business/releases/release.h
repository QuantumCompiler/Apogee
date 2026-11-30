#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "platform/platform.h"

/// A published release, as `apogee update` reads it (64a): the document
/// GitHub's release API answers for a tag or for the latest, the archive this
/// machine's target needs among its assets, and the sha256 GitHub publishes
/// for each asset.
///
/// **The third install path** (ADR 0005): `install.sh` and `install.ps1`
/// fetch `apogee-<target>.tar.gz` (`.zip` on Windows) from a release, the
/// latest unless a version is named, `0.2.0` and `v0.2.0` naming the same
/// one. The names and the tag rule here are theirs, so the three paths reach
/// the same archive; a change to the installers' changes these in the same
/// change, and the reverse.
namespace apogee::releases {

/// The repository the pipeline publishes to.
inline constexpr std::string_view kRepository = "QuantumCompiler/Apogee";

/// Where an asset's download must point: HTTPS, on github.com, under this
/// repository's releases. A document naming anything else is refused before
/// a byte is fetched.
inline constexpr std::string_view kDownloadPrefix =
    "https://github.com/QuantumCompiler/Apogee/releases/download/";

/// One asset of a release.
struct ReleaseAsset {
    std::string name{};
    /// `browser_download_url`.
    std::string url{};
    /// Bytes, as the release declares; 0 when it declares none.
    std::int64_t size = 0;
    /// The sha256 GitHub publishes for it, lowercase hex -- empty when the
    /// release publishes none, which refuses the update.
    std::string sha256{};
};

/// A release: its tag (`v0.2.1`), the version it names (`0.2.1`), and its
/// assets in the document's order.
struct Release {
    std::string tag{};
    std::string version{};
    std::vector<ReleaseAsset> assets{};
};

/// What `parse_release` read: a release, or why the document is not one.
struct ParsedRelease {
    std::optional<Release> release{};
    std::string error{};
};

/// Reads one release document of GitHub's API (`tag_name`, `assets[]` with
/// `name`, `size`, `digest` and `browser_download_url`). A draft, or a
/// document with no tag, is no release; an asset whose `digest` is not
/// `sha256:<64 hex>` has none.
[[nodiscard]] ParsedRelease parse_release(std::string_view document);

/// `0.2.1` or `v0.2.1` as the release's tag, `v0.2.1` -- the installers'
/// rule (57l); `latest` and the empty word ask for the latest, empty. Any
/// other word is passed through as given, so a tag that does not exist is
/// refused naming it.
[[nodiscard]] std::string release_tag(std::string_view asked);

/// A version's three numbers.
struct Version {
    int major = 0;
    int minor = 0;
    int patch = 0;
};

/// `x.y.z`, a leading `v` allowed; nullopt for anything else.
[[nodiscard]] std::optional<Version> parse_version(std::string_view text);

/// Whether `a` is older (-1), the same (0) or newer (1) than `b`; nullopt
/// when either is not a version.
[[nodiscard]] std::optional<int> compare_versions(std::string_view a, std::string_view b);

/// This target's archive, as the pipeline names it (`lib/scripts/cicd.sh`'s
/// `ALL_TARGETS`): `apogee-<os>-<arch>.tar.gz`, `.zip` for Windows -- empty
/// for a machine no release ships for (an Intel Mac).
[[nodiscard]] std::string archive_name(platform::OperatingSystem os, platform::Architecture arch);
[[nodiscard]] std::string archive_name();

/// The binary an archive holds at its top: `apogee`, `apogee.exe` on Windows.
[[nodiscard]] std::string binary_name(platform::OperatingSystem os);

/// The asset named `name`, or nullptr.
[[nodiscard]] const ReleaseAsset* find_asset(const Release& release, std::string_view name);

/// A `digest` field's sha256, lowercase -- `sha256:<64 hex>` -- or empty.
[[nodiscard]] std::string published_sha256(std::string_view digest);

}  // namespace apogee::releases
