#include "releases/unpack.h"

// zlib's `next_in` const, as it is read and never written.
#define ZLIB_CONST
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "platform/platform.h"

namespace apogee::releases {
namespace {

constexpr std::size_t kBlock = 512;
constexpr std::size_t kChunk = std::size_t{1} << 16U;
/// A pax header or a GNU long name is a name, never a file's worth of text.
constexpr std::size_t kNameRecordLimit = std::size_t{1} << 20U;

/// An entry's name as the pipeline writes it, `/`-separated, with no
/// leading `./`.
[[nodiscard]] std::string normalized(std::string name) {
    std::ranges::replace(name, '\\', '/');
    while (name.starts_with("./")) {
        name.erase(0, 2);
    }
    while (name.starts_with('/')) {
        name.erase(0, 1);
    }
    return name;
}

/// A stub's file name: plain characters only, never `.` or `..`.
[[nodiscard]] bool plain_file_name(std::string_view name) {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '-' || c == '_';
    });
}

/// The files being written, each to a `.part` beside its place and renamed
/// there once whole; whatever this run wrote goes if the run fails.
class Outputs {
public:
    Outputs(std::string_view binary, std::filesystem::path into)
        : binary_(binary), into_(std::move(into)) {}

    Outputs(const Outputs&) = delete;
    Outputs& operator=(const Outputs&) = delete;
    Outputs(Outputs&&) = delete;
    Outputs& operator=(Outputs&&) = delete;

    ~Outputs() {
        if (!kept_) {
            std::error_code code;
            if (open_) {
                stream_.close();
                std::filesystem::remove(part_, code);
            }
            for (const std::filesystem::path& path : written_) {
                std::filesystem::remove(path, code);
            }
        }
    }

    /// Starts the entry `name` when it is one asked for; false (and nothing
    /// opened) when it is not.
    bool begin(const std::string& raw, std::string& error) {
        const std::string name = normalized(raw);
        std::filesystem::path target;
        std::string stub;
        if (name == binary_) {
            target = into_ / platform::path_from_utf8(binary_);
        } else if (name.starts_with("completions/") &&
                   plain_file_name(std::string_view{name}.substr(12))) {
            stub = name.substr(12);
            std::error_code code;
            std::filesystem::create_directories(into_ / "completions", code);
            target = into_ / "completions" / platform::path_from_utf8(stub);
        } else {
            return false;
        }
        part_ = target;
        part_ += ".part";
        stream_.open(part_, std::ios::binary | std::ios::trunc);
        if (!stream_) {
            error = "could not write " + part_.string();
            return false;
        }
        open_ = true;
        target_ = std::move(target);
        stub_ = std::move(stub);
        return true;
    }

    [[nodiscard]] bool writing() const noexcept {
        return open_;
    }

    bool write(std::string_view bytes) {
        stream_.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return stream_.good();
    }

    /// Ends the entry, renaming it into its place.
    bool finish(std::string& error) {
        stream_.close();
        open_ = false;
        if (stream_.fail()) {
            error = "could not write " + part_.string();
            return false;
        }
        std::error_code code;
        std::filesystem::rename(part_, target_, code);
        if (code) {
            error = "could not write " + target_.string() + ": " + code.message();
            return false;
        }
        written_.push_back(target_);
        if (stub_.empty()) {
            result_.binary = target_;
        } else {
            result_.completions[stub_] = target_;
        }
        return true;
    }

    /// The result, kept: the files stay.
    [[nodiscard]] Unpacked keep() {
        if (result_.binary.empty()) {
            result_.completions.clear();
            result_.error = "the archive holds no '" + binary_ + "' binary";
            return std::move(result_);
        }
        kept_ = true;
        return std::move(result_);
    }

private:
    std::string binary_;
    std::filesystem::path into_;
    std::filesystem::path part_;
    std::filesystem::path target_;
    std::string stub_;
    std::ofstream stream_;
    bool open_ = false;
    bool kept_ = false;
    std::vector<std::filesystem::path> written_;
    Unpacked result_;
};

[[nodiscard]] Unpacked failed(std::string error) {
    Unpacked out;
    out.error = std::move(error);
    return out;
}

// --- the tarball --------------------------------------------------------------

/// A ustar number: octal digits, spaces and NULs around them. Base-256 (a
/// size past 8 GiB) is no release archive's.
[[nodiscard]] std::optional<std::uint64_t> tar_number(std::string_view field) {
    std::uint64_t value = 0;
    bool any = false;
    for (const char c : field) {
        if (c == ' ' || c == '\0') {
            if (any) {
                break;
            }
            continue;
        }
        if (c < '0' || c > '7') {
            return std::nullopt;
        }
        value = (value << 3U) | static_cast<std::uint64_t>(c - '0');
        any = true;
    }
    return value;
}

[[nodiscard]] std::string tar_text(std::string_view field) {
    return std::string{field.substr(0, field.find('\0'))};
}

/// The `path` record of a pax header, or empty.
[[nodiscard]] std::string pax_path(std::string_view records) {
    while (!records.empty()) {
        const std::size_t space = records.find(' ');
        if (space == std::string_view::npos) {
            break;
        }
        std::size_t length = 0;
        for (const char c : records.substr(0, space)) {
            if (c < '0' || c > '9') {
                return {};
            }
            length = length * 10 + static_cast<std::size_t>(c - '0');
        }
        if (length <= space + 1 || length > records.size()) {
            return {};
        }
        std::string_view record = records.substr(space + 1, length - space - 1);
        if (record.ends_with('\n')) {
            record.remove_suffix(1);
        }
        if (record.starts_with("path=")) {
            return std::string{record.substr(5)};
        }
        records.remove_prefix(length);
    }
    return {};
}

/// The tar stream, fed as the gzip stream inflates.
class TarReader {
public:
    explicit TarReader(Outputs& outputs) : outputs_(outputs) {}

    /// False on a broken archive or a failed write, `error` saying which.
    bool feed(std::string_view bytes, std::string& error) {
        while (!bytes.empty() && !ended_) {
            if (remaining_ == 0 && padding_ == 0) {
                const std::size_t take = std::min(kBlock - header_.size(), bytes.size());
                header_.append(bytes.substr(0, take));
                bytes.remove_prefix(take);
                if (header_.size() == kBlock) {
                    if (!read_header(error)) {
                        return false;
                    }
                    header_.clear();
                }
                continue;
            }
            if (remaining_ > 0) {
                const auto take =
                    static_cast<std::size_t>(std::min<std::uint64_t>(remaining_, bytes.size()));
                const std::string_view part = bytes.substr(0, take);
                if (collecting_) {
                    if (record_.size() + part.size() > kNameRecordLimit) {
                        error = "a name record runs past " + std::to_string(kNameRecordLimit) +
                                " bytes";
                        return false;
                    }
                    record_.append(part);
                } else if (outputs_.writing() && !outputs_.write(part)) {
                    error = "could not write an unpacked file";
                    return false;
                }
                remaining_ -= take;
                bytes.remove_prefix(take);
                if (remaining_ == 0 && !end_entry(error)) {
                    return false;
                }
                continue;
            }
            const std::size_t skip = std::min(padding_, bytes.size());
            padding_ -= skip;
            bytes.remove_prefix(skip);
        }
        return true;
    }

    /// Whether the stream ended where an archive may: at an end marker, or
    /// between entries.
    [[nodiscard]] bool complete() const noexcept {
        return ended_ || (header_.empty() && remaining_ == 0 && padding_ == 0);
    }

private:
    bool read_header(std::string& error) {
        if (std::ranges::all_of(header_, [](char c) { return c == '\0'; })) {
            ended_ = true;  // the end marker: nothing after it is an entry
            return true;
        }
        const std::optional<std::uint64_t> sum =
            tar_number(std::string_view{header_}.substr(148, 8));
        // Taken over the bytes as unsigned, as POSIX says, or as signed, as
        // some old tars wrote it -- the checksum field itself as spaces.
        std::uint64_t unsigned_sum = 0;
        std::int64_t signed_sum = 0;
        for (std::size_t i = 0; i < kBlock; ++i) {
            const char c = (i >= 148 && i < 156) ? ' ' : header_[i];
            unsigned_sum += static_cast<unsigned char>(c);
            signed_sum += static_cast<signed char>(c);
        }
        if (!sum.has_value() ||
            (*sum != unsigned_sum && static_cast<std::int64_t>(*sum) != signed_sum)) {
            error = "a header's checksum does not match";
            return false;
        }
        const std::optional<std::uint64_t> size =
            tar_number(std::string_view{header_}.substr(124, 12));
        if (!size.has_value()) {
            error = "a header's size does not read";
            return false;
        }
        const char type = header_[156];
        std::string name = tar_text(std::string_view{header_}.substr(0, 100));
        // POSIX ustar's prefix field; GNU tar's own format ("ustar  ") keeps
        // other fields there and writes a long name as an 'L' record instead.
        if (std::string_view{header_}.substr(257, 6) == std::string_view{"ustar\0", 6}) {
            if (const std::string prefix = tar_text(std::string_view{header_}.substr(345, 155));
                !prefix.empty()) {
                name = prefix + "/" + name;
            }
        }
        remaining_ = *size;
        padding_ = static_cast<std::size_t>((kBlock - (*size % kBlock)) % kBlock);
        collecting_ = type == 'x' || type == 'L';
        kind_ = type;
        record_.clear();
        if (type == '0' || type == '\0' || type == '7') {
            if (!long_name_.empty()) {
                name = std::move(long_name_);
                long_name_.clear();
            }
            if (!outputs_.begin(name, error) && !error.empty()) {
                return false;
            }
        } else if (!collecting_) {
            long_name_.clear();  // a folder, a link: the long name was its own
        }
        if (remaining_ == 0) {
            return end_entry(error);
        }
        return true;
    }

    bool end_entry(std::string& error) {
        if (collecting_) {
            long_name_ = kind_ == 'L' ? tar_text(record_) : pax_path(record_);
            collecting_ = false;
            record_.clear();
            return true;
        }
        if (outputs_.writing()) {
            return outputs_.finish(error);
        }
        return true;
    }

    Outputs& outputs_;
    std::string header_;
    std::uint64_t remaining_ = 0;
    std::size_t padding_ = 0;
    bool collecting_ = false;
    char kind_ = '\0';
    std::string record_;
    std::string long_name_;
    bool ended_ = false;
};

[[nodiscard]] Unpacked unpack_tarball(const std::filesystem::path& archive, Outputs& outputs,
                                      const harness::CancellationToken& cancellation) {
    const auto broken = [](const std::string& detail) {
        return failed("the archive is not a readable .tar.gz -- " + detail);
    };
    std::ifstream in{archive, std::ios::binary};
    if (!in) {
        return failed("could not read " + archive.string());
    }
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 16) != Z_OK) {
        return failed("could not start zlib's inflater");
    }
    const std::unique_ptr<z_stream, int (*)(z_streamp)> guard{&stream, inflateEnd};
    TarReader tar{outputs};
    std::vector<char> input(kChunk);
    std::vector<char> output(kChunk);
    int status = Z_OK;
    std::string error;
    while (status != Z_STREAM_END) {
        if (cancellation.stop_requested()) {
            return failed("cancelled");
        }
        in.read(input.data(), static_cast<std::streamsize>(input.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            return broken("the gzip stream ends early");
        }
        stream.next_in = reinterpret_cast<const Bytef*>(input.data());  // NOLINT
        stream.avail_in = static_cast<uInt>(got);
        while (stream.avail_in > 0 && status != Z_STREAM_END) {
            stream.next_out = reinterpret_cast<Bytef*>(output.data());  // NOLINT
            stream.avail_out = static_cast<uInt>(output.size());
            status = inflate(&stream, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) {
                return broken(stream.msg != nullptr ? std::string{stream.msg}
                                                    : "zlib error " + std::to_string(status));
            }
            const std::size_t produced = output.size() - stream.avail_out;
            if (produced > 0 && !tar.feed(std::string_view{output.data(), produced}, error)) {
                return error == "cancelled" ? failed(error) : broken(error);
            }
            if (cancellation.stop_requested()) {
                return failed("cancelled");
            }
        }
    }
    if (!tar.complete()) {
        return broken("the tar stream ends inside an entry");
    }
    return outputs.keep();
}

// --- the zip ------------------------------------------------------------------

[[nodiscard]] std::uint32_t le16(std::string_view bytes, std::size_t at) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + 1])) << 8U);
}

[[nodiscard]] std::uint32_t le32(std::string_view bytes, std::size_t at) {
    return le16(bytes, at) | (le16(bytes, at + 2) << 16U);
}

struct ZipEntry {
    std::string name;
    std::uint32_t method = 0;
    std::uint32_t flags = 0;
    std::uint32_t crc = 0;
    std::uint64_t compressed = 0;
    std::uint64_t size = 0;
    std::uint64_t local_offset = 0;
};

/// Reads `count` bytes at `offset`, or nothing.
[[nodiscard]] std::optional<std::string> read_at(std::ifstream& in, std::uint64_t offset,
                                                 std::size_t count) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    std::string bytes(count, '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(count));
    if (static_cast<std::size_t>(in.gcount()) != count) {
        return std::nullopt;
    }
    return bytes;
}

/// The entry's bytes, stored or deflated, each chunk to `outputs` as it
/// comes, checked against the CRC and size the directory gives.
[[nodiscard]] std::string copy_zip_entry(std::ifstream& in, const ZipEntry& entry,
                                         std::uint64_t data_offset, Outputs& outputs,
                                         const harness::CancellationToken& cancellation) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(data_offset));
    uLong crc = crc32(0L, nullptr, 0);
    std::uint64_t produced_total = 0;
    std::uint64_t left = entry.compressed;
    std::vector<char> input(kChunk);
    std::vector<char> output(kChunk);
    z_stream stream{};
    std::unique_ptr<z_stream, int (*)(z_streamp)> guard{nullptr, inflateEnd};
    if (entry.method == 8) {
        if (inflateInit2(&stream, -15) != Z_OK) {
            return "could not start zlib's inflater";
        }
        guard.reset(&stream);
    }
    const auto emit = [&](std::string_view bytes) {
        crc = crc32(crc, reinterpret_cast<const Bytef*>(bytes.data()),  // NOLINT
                    static_cast<uInt>(bytes.size()));
        produced_total += bytes.size();
        return produced_total <= entry.size && outputs.write(bytes);
    };
    int status = Z_OK;
    while (left > 0) {
        if (cancellation.stop_requested()) {
            return "cancelled";
        }
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(left, input.size()));
        in.read(input.data(), static_cast<std::streamsize>(want));
        if (static_cast<std::size_t>(in.gcount()) != want) {
            return "the archive's " + entry.name + " is cut short";
        }
        left -= want;
        if (entry.method == 0) {
            if (!emit(std::string_view{input.data(), want})) {
                return "the archive's " + entry.name + " runs past its size";
            }
            continue;
        }
        stream.next_in = reinterpret_cast<const Bytef*>(input.data());  // NOLINT
        stream.avail_in = static_cast<uInt>(want);
        while (stream.avail_in > 0 && status != Z_STREAM_END) {
            stream.next_out = reinterpret_cast<Bytef*>(output.data());  // NOLINT
            stream.avail_out = static_cast<uInt>(output.size());
            status = inflate(&stream, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) {
                return "the archive's " + entry.name + " does not inflate";
            }
            const std::size_t produced = output.size() - stream.avail_out;
            if (produced > 0 && !emit(std::string_view{output.data(), produced})) {
                return "the archive's " + entry.name + " runs past its size";
            }
        }
    }
    if (entry.method == 8) {
        // Whatever deflate kept back once its input is all in.
        while (status != Z_STREAM_END) {
            stream.next_out = reinterpret_cast<Bytef*>(output.data());  // NOLINT
            stream.avail_out = static_cast<uInt>(output.size());
            status = inflate(&stream, Z_FINISH);
            const std::size_t produced = output.size() - stream.avail_out;
            if (produced > 0 && !emit(std::string_view{output.data(), produced})) {
                return "the archive's " + entry.name + " runs past its size";
            }
            if (status != Z_STREAM_END && (status != Z_OK && status != Z_BUF_ERROR)) {
                return "the archive's " + entry.name + " does not inflate";
            }
            if (status == Z_BUF_ERROR && produced == 0) {
                return "the archive's " + entry.name + " ends inside its deflate stream";
            }
        }
    }
    if (produced_total != entry.size) {
        return "the archive's " + entry.name + " is not the size its directory gives";
    }
    if (static_cast<std::uint32_t>(crc) != entry.crc) {
        return "the archive's " + entry.name + " fails its CRC check";
    }
    return {};
}

[[nodiscard]] Unpacked unpack_zip(const std::filesystem::path& archive, Outputs& outputs,
                                  const harness::CancellationToken& cancellation) {
    const auto broken = [](const std::string& detail) {
        return failed("the archive is not a readable .zip -- " + detail);
    };
    std::ifstream in{archive, std::ios::binary};
    if (!in) {
        return failed("could not read " + archive.string());
    }
    std::error_code code;
    const std::uintmax_t length = std::filesystem::file_size(archive, code);
    if (code || length < 22) {
        return broken("it is too short to hold a directory");
    }
    // The end record sits in the last 22 bytes and a comment of up to 64 KiB.
    const std::uint64_t tail_length = std::min<std::uint64_t>(length, 22 + 0xffff);
    const std::optional<std::string> tail = read_at(in, length - tail_length, tail_length);
    if (!tail.has_value()) {
        return broken("its end could not be read");
    }
    std::size_t end = std::string::npos;
    for (std::size_t i = tail->size() - 22 + 1; i-- > 0;) {
        if (le32(*tail, i) == 0x06054b50U) {
            end = i;
            break;
        }
    }
    if (end == std::string::npos) {
        return broken("no end of central directory");
    }
    const std::uint32_t count = le16(*tail, end + 10);
    const std::uint32_t directory_size = le32(*tail, end + 12);
    const std::uint32_t directory_offset = le32(*tail, end + 16);
    if (count == 0xffffU || directory_offset == 0xffffffffU) {
        return broken("a zip64 archive, which no release ships");
    }
    if (static_cast<std::uint64_t>(directory_offset) + directory_size > length) {
        return broken("its directory runs past its end");
    }
    const std::optional<std::string> directory = read_at(in, directory_offset, directory_size);
    if (!directory.has_value()) {
        return broken("its directory could not be read");
    }
    std::size_t at = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (at + 46 > directory->size() || le32(*directory, at) != 0x02014b50U) {
            return broken("a directory entry is malformed");
        }
        ZipEntry entry;
        entry.flags = le16(*directory, at + 8);
        entry.method = le16(*directory, at + 10);
        entry.crc = le32(*directory, at + 16);
        entry.compressed = le32(*directory, at + 20);
        entry.size = le32(*directory, at + 24);
        const std::uint32_t name_length = le16(*directory, at + 28);
        const std::uint32_t extra_length = le16(*directory, at + 30);
        const std::uint32_t comment_length = le16(*directory, at + 32);
        entry.local_offset = le32(*directory, at + 42);
        if (at + 46 + name_length > directory->size()) {
            return broken("a directory entry's name runs past it");
        }
        entry.name = directory->substr(at + 46, name_length);
        at += 46 + name_length + extra_length + comment_length;

        if (cancellation.stop_requested()) {
            return failed("cancelled");
        }
        std::string error;
        if (!outputs.begin(entry.name, error)) {
            if (!error.empty()) {
                return failed(error);
            }
            continue;  // not one asked for
        }
        if ((entry.flags & 1U) != 0) {
            return broken(entry.name + " is encrypted");
        }
        if (entry.method != 0 && entry.method != 8) {
            return broken(entry.name + " is compressed by method " + std::to_string(entry.method) +
                          ", neither stored nor deflated");
        }
        if (entry.compressed == 0xffffffffU || entry.size == 0xffffffffU) {
            return broken("a zip64 entry, which no release ships");
        }
        const std::optional<std::string> local = read_at(in, entry.local_offset, 30);
        if (!local.has_value() || le32(*local, 0) != 0x04034b50U) {
            return broken(entry.name + "'s local header is missing");
        }
        const std::uint64_t data_offset =
            entry.local_offset + 30 + le16(*local, 26) + le16(*local, 28);
        if (data_offset + entry.compressed > length) {
            return broken(entry.name + " runs past the archive's end");
        }
        error = copy_zip_entry(in, entry, data_offset, outputs, cancellation);
        if (error == "cancelled") {
            return failed(error);
        }
        if (!error.empty()) {
            return failed(error);
        }
        if (!outputs.finish(error)) {
            return failed(error);
        }
    }
    return outputs.keep();
}

}  // namespace

ArchiveKind archive_kind(std::string_view archive_name) {
    return archive_name.ends_with(".zip") ? ArchiveKind::Zip : ArchiveKind::TarGz;
}

Unpacked unpack(const std::filesystem::path& archive, ArchiveKind kind, std::string_view binary,
                const std::filesystem::path& into, const harness::CancellationToken& cancellation) {
    if (cancellation.stop_requested()) {
        return failed("cancelled");
    }
    Outputs outputs{binary, into};
    return kind == ArchiveKind::Zip ? unpack_zip(archive, outputs, cancellation)
                                    : unpack_tarball(archive, outputs, cancellation);
}

}  // namespace apogee::releases
