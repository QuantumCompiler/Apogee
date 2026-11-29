#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

#include "contracts/cancellation.h"

/// The one binary, and its completion stubs, out of a release archive (64a)
/// -- in the binary, with no new dependency: the `.tar.gz` through the zlib
/// the build already links for libcurl, and a `.zip`'s stored or deflated
/// entry the same way.
///
/// **Nothing an archive names is a path written.** Only the files asked for
/// are taken -- the binary at the archive's top (`apogee`, `apogee.exe`) and
/// each stub under `completions/` -- each written under a name this code
/// makes, `<into>/<binary>` and `<into>/completions/<stub>`, so an entry
/// named `../x` or `/etc/x` is simply not one of them. A gzip stream's CRC
/// and length, and a zip entry's CRC and sizes, are checked; a broken
/// archive is refused, never half-read.
namespace apogee::releases {

enum class ArchiveKind : std::uint8_t { TarGz, Zip };

/// By name: `.zip` is a zip, anything else the tarball.
[[nodiscard]] ArchiveKind archive_kind(std::string_view archive_name);

struct Unpacked {
    /// `<into>/<binary>`; empty on failure.
    std::filesystem::path binary{};
    /// Each completion stub the archive carries, by its file name
    /// (`apogee.bash`, `_apogee`, `apogee.fish`, `apogee.ps1`), written under
    /// `<into>/completions/`.
    std::map<std::string, std::filesystem::path> completions{};
    /// Why not; set exactly when `binary` is empty.
    std::string error{};

    [[nodiscard]] bool ok() const noexcept {
        return error.empty();
    }
};

/// Takes `binary` and the `completions/` stubs out of `archive` into `into`,
/// which must exist. Entry names are read as the pipeline writes them -- a
/// leading `./` and `\` separators allowed. A stop between entries, or
/// within one, ends it with `error` "cancelled".
[[nodiscard]] Unpacked unpack(const std::filesystem::path& archive, ArchiveKind kind,
                              std::string_view binary, const std::filesystem::path& into,
                              const harness::CancellationToken& cancellation);

}  // namespace apogee::releases
