#pragma once

#include <cstdint>
#include <string>
#include <vector>

/// Release archives built by a test, from stub bytes (64a): a tarball as
/// `tar -czf` makes one, and a zip as 7-Zip does -- so `apogee update`'s
/// unpacking is held to real archives without a release ever being fetched.
/// The deflate is zlib's, the inflater's own library.
namespace apogee::testing {

/// One entry. A tar entry's `type` is its typeflag (`'0'` a file, `'5'` a
/// folder, `'x'` a pax header, `'L'` a GNU long name); a zip entry is
/// `stored` or deflated.
struct ArchiveEntry {
    std::string name{};
    std::string content{};
    char type = '0';
    bool stored = false;
    unsigned mode = 0755;
};

/// The tar stream of `entries`, two zero blocks after them -- ustar headers,
/// a name over 100 bytes split into ustar's prefix.
[[nodiscard]] std::string tar_bytes(const std::vector<ArchiveEntry>& entries);

/// `bytes` gzipped (RFC 1952), as `tar -czf` writes the tarball.
[[nodiscard]] std::string gzip_bytes(const std::string& bytes);

/// `entries` as a zip: each local header and data, the central directory,
/// and its end record.
[[nodiscard]] std::string zip_bytes(const std::vector<ArchiveEntry>& entries);

/// The sha256 of `bytes`, lowercase hex.
[[nodiscard]] std::string sha256_hex(const std::string& bytes);

}  // namespace apogee::testing
