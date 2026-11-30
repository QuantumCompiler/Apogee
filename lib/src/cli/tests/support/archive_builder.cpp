#include "support/archive_builder.h"

// zlib's `next_in` const, as it is read and never written.
#define ZLIB_CONST
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "contracts/sha256.h"

namespace apogee::testing {
namespace {

constexpr std::size_t kBlock = 512;

/// `value` in octal, `width - 1` digits and a NUL, as ustar writes a number.
void octal(std::string& header, std::size_t offset, std::size_t width, std::uint64_t value) {
    std::string digits(width - 1, '0');
    for (std::size_t i = width - 1; i > 0; --i) {
        digits[i - 1] = static_cast<char>('0' + (value & 7U));
        value >>= 3U;
    }
    header.replace(offset, width - 1, digits);
    header[offset + width - 1] = '\0';
}

void field(std::string& header, std::size_t offset, std::size_t width, const std::string& text) {
    header.replace(offset, std::min(width, text.size()), text.substr(0, width));
}

[[nodiscard]] std::string tar_header(const ArchiveEntry& entry) {
    std::string header(kBlock, '\0');
    std::string name = entry.name;
    std::string prefix;
    if (name.size() > 100) {
        const std::size_t cut = name.rfind('/', 155);
        if (cut == std::string::npos) {
            throw std::invalid_argument("a tar name over 100 bytes needs a '/' to split at");
        }
        prefix = name.substr(0, cut);
        name = name.substr(cut + 1);
    }
    field(header, 0, 100, name);
    octal(header, 100, 8, entry.mode);
    octal(header, 108, 8, 0);
    octal(header, 116, 8, 0);
    octal(header, 124, 12, entry.content.size());
    octal(header, 136, 12, 1764000000);
    header[156] = entry.type;
    field(header, 257, 6, std::string{"ustar\0", 6});
    field(header, 263, 2, "00");
    field(header, 345, 155, prefix);
    // The checksum is taken with its own field as eight spaces.
    header.replace(148, 8, 8, ' ');
    unsigned sum = 0;
    for (const char c : header) {
        sum += static_cast<unsigned char>(c);
    }
    octal(header, 148, 7, sum);
    header[155] = ' ';
    return header;
}

[[nodiscard]] std::string deflate_raw(const std::string& bytes, int window_bits) {
    z_stream stream{};
    if (deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, window_bits, 8, Z_DEFAULT_STRATEGY) !=
        Z_OK) {
        throw std::runtime_error("deflateInit2 failed");
    }
    std::string out(deflateBound(&stream, static_cast<uLong>(bytes.size())) + 64, '\0');
    stream.next_in = reinterpret_cast<const Bytef*>(bytes.data());  // NOLINT
    stream.avail_in = static_cast<uInt>(bytes.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());  // NOLINT
    stream.avail_out = static_cast<uInt>(out.size());
    const int status = deflate(&stream, Z_FINISH);
    const std::size_t written = stream.total_out;
    deflateEnd(&stream);
    if (status != Z_STREAM_END) {
        throw std::runtime_error("deflate did not finish");
    }
    out.resize(written);
    return out;
}

void put16(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xffU));
    out.push_back(static_cast<char>((value >> 8U) & 0xffU));
}

void put32(std::string& out, std::uint32_t value) {
    put16(out, value & 0xffffU);
    put16(out, value >> 16U);
}

}  // namespace

std::string tar_bytes(const std::vector<ArchiveEntry>& entries) {
    std::string out;
    for (const ArchiveEntry& entry : entries) {
        out += tar_header(entry);
        out += entry.content;
        out.append((kBlock - entry.content.size() % kBlock) % kBlock, '\0');
    }
    out.append(2 * kBlock, '\0');
    return out;
}

std::string gzip_bytes(const std::string& bytes) {
    return deflate_raw(bytes, 15 + 16);
}

std::string zip_bytes(const std::vector<ArchiveEntry>& entries) {
    std::string out;
    std::string central;
    for (const ArchiveEntry& entry : entries) {
        const auto crc = static_cast<std::uint32_t>(
            crc32(0L, reinterpret_cast<const Bytef*>(entry.content.data()),  // NOLINT
                  static_cast<uInt>(entry.content.size())));
        const std::string data = entry.stored ? entry.content : deflate_raw(entry.content, -15);
        const std::uint32_t method = entry.stored ? 0 : 8;
        const auto offset = static_cast<std::uint32_t>(out.size());
        const auto compressed = static_cast<std::uint32_t>(data.size());
        const auto size = static_cast<std::uint32_t>(entry.content.size());
        const auto name_length = static_cast<std::uint32_t>(entry.name.size());

        put32(out, 0x04034b50U);
        put16(out, 20);
        put16(out, 0);
        put16(out, method);
        put16(out, 0);
        put16(out, 0x5b21);
        put32(out, crc);
        put32(out, compressed);
        put32(out, size);
        put16(out, name_length);
        put16(out, 0);
        out += entry.name;
        out += data;

        put32(central, 0x02014b50U);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0);
        put16(central, method);
        put16(central, 0);
        put16(central, 0x5b21);
        put32(central, crc);
        put32(central, compressed);
        put32(central, size);
        put16(central, name_length);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, offset);
        central += entry.name;
    }
    const auto central_offset = static_cast<std::uint32_t>(out.size());
    const auto central_size = static_cast<std::uint32_t>(central.size());
    out += central;
    put32(out, 0x06054b50U);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, central_size);
    put32(out, central_offset);
    put16(out, 0);
    return out;
}

std::string sha256_hex(const std::string& bytes) {
    models::Sha256 hash;
    hash.update(bytes);
    return hash.hex_digest();
}

}  // namespace apogee::testing
