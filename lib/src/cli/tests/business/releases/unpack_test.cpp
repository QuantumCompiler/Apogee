#include "releases/unpack.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "contracts/cancellation.h"
#include "support/archive_builder.h"
#include "support/env_guard.h"

/// The one binary and its stubs out of a release archive (64a), in the
/// binary: a tarball as `tar -czf -C stage .` writes it (each name under
/// `./`, a pax header among them) and a zip as 7-Zip does, stored or
/// deflated -- and every broken archive refused, never half-read.
namespace {

using apogee::releases::ArchiveKind;
using apogee::releases::unpack;
using apogee::releases::Unpacked;
using apogee::testing::ArchiveEntry;

[[nodiscard]] std::string read(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

void write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out{path, std::ios::binary};
    out << bytes;
}

/// A binary's stand-in: bytes no text reader would keep intact.
[[nodiscard]] std::string stub_binary() {
    std::string bytes =
        "\x7f"
        "ELF stub\r\n";
    for (int i = 0; i < 70000; ++i) {
        bytes.push_back(static_cast<char>((i * 31) % 256));
    }
    return bytes;
}

/// The pipeline's tarball: `./`, the binary, the stubs, the schema.
[[nodiscard]] std::vector<ArchiveEntry> pipeline_entries(const std::string& binary) {
    return {
        {.name = "./", .content = "", .type = '5'},
        {.name = "./PaxHeaders/apogee", .content = "30 mtime=1764000000.000000000\n", .type = 'x'},
        {.name = "./apogee", .content = binary},
        {.name = "./completions/", .content = "", .type = '5'},
        {.name = "./completions/apogee.bash", .content = "# bash stub\n", .mode = 0644},
        {.name = "./completions/_apogee", .content = "#compdef apogee\n", .mode = 0644},
        {.name = "./completions/apogee.fish", .content = "# fish stub\n", .mode = 0644},
        {.name = "./completions/apogee.ps1", .content = "# ps1 stub\n", .mode = 0644},
        {.name = "./machine-schema.json", .content = "{}", .mode = 0644},
    };
}

struct Work {
    apogee::testing::TempDir dir{"unpack-" + std::to_string(std::random_device{}())};
    std::filesystem::path into = dir.path() / "out";

    Work() {
        std::filesystem::create_directories(into);
    }
};

}  // namespace

TEST_CASE("a pipeline tarball unpacks its binary and every stub, nothing else",
          "[releases][unpack][64a]") {
    Work work;
    const std::string binary = stub_binary();
    const std::filesystem::path archive = work.dir.path() / "apogee-linux-x64.tar.gz";
    write(archive,
          apogee::testing::gzip_bytes(apogee::testing::tar_bytes(pipeline_entries(binary))));

    const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into,
                                     apogee::harness::CancellationToken::create());
    REQUIRE(unpacked.ok());
    CHECK(unpacked.binary == work.into / "apogee");
    CHECK(read(unpacked.binary) == binary);
    REQUIRE(unpacked.completions.size() == 4);
    CHECK(read(unpacked.completions.at("apogee.bash")) == "# bash stub\n");
    CHECK(read(unpacked.completions.at("_apogee")) == "#compdef apogee\n");
    CHECK(read(unpacked.completions.at("apogee.fish")) == "# fish stub\n");
    CHECK(read(unpacked.completions.at("apogee.ps1")) == "# ps1 stub\n");
    CHECK_FALSE(std::filesystem::exists(work.into / "machine-schema.json"));
}

TEST_CASE("a zip unpacks a deflated or a stored entry, a backslash read as a separator",
          "[releases][unpack][64a]") {
    Work work;
    const std::string binary = stub_binary();
    const std::filesystem::path archive = work.dir.path() / "apogee-windows-x64.zip";
    write(archive, apogee::testing::zip_bytes({
                       {.name = "apogee.exe", .content = binary},
                       {.name = "completions\\apogee.ps1", .content = "# ps1\n", .stored = true},
                       {.name = "completions/apogee.bash", .content = "# bash\n"},
                       {.name = "machine-schema.json", .content = "{}"},
                   }));
    const Unpacked unpacked = unpack(archive, ArchiveKind::Zip, "apogee.exe", work.into,
                                     apogee::harness::CancellationToken::create());
    REQUIRE(unpacked.ok());
    CHECK(read(unpacked.binary) == binary);
    REQUIRE(unpacked.completions.size() == 2);
    CHECK(read(unpacked.completions.at("apogee.ps1")) == "# ps1\n");
    CHECK(read(unpacked.completions.at("apogee.bash")) == "# bash\n");
}

TEST_CASE("an archive with no binary, a corrupt stream or a lying entry is refused",
          "[releases][unpack][64a]") {
    Work work;
    const auto token = apogee::harness::CancellationToken::create();
    const std::filesystem::path archive = work.dir.path() / "a.tar.gz";

    SECTION("no binary at the top") {
        write(archive, apogee::testing::gzip_bytes(
                           apogee::testing::tar_bytes({{.name = "./bin/apogee", .content = "x"}})));
        const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into, token);
        CHECK_FALSE(unpacked.ok());
        CHECK(unpacked.error == "the archive holds no 'apogee' binary");
        CHECK(unpacked.binary.empty());
    }
    SECTION("a gzip stream cut short") {
        std::string bytes = apogee::testing::gzip_bytes(
            apogee::testing::tar_bytes(pipeline_entries(stub_binary())));
        bytes.resize(bytes.size() / 2);
        write(archive, bytes);
        const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into, token);
        CHECK_FALSE(unpacked.ok());
        CHECK(unpacked.error.starts_with("the archive is not a readable .tar.gz"));
    }
    SECTION("a gzip stream with a flipped byte fails its CRC") {
        std::string bytes = apogee::testing::gzip_bytes(
            apogee::testing::tar_bytes(pipeline_entries(stub_binary())));
        bytes[bytes.size() - 6] = static_cast<char>(bytes[bytes.size() - 6] ^ 0x01);
        write(archive, bytes);
        const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into, token);
        CHECK_FALSE(unpacked.ok());
    }
    SECTION("not an archive at all") {
        write(archive, "<html>not found</html>");
        CHECK_FALSE(unpack(archive, ArchiveKind::TarGz, "apogee", work.into, token).ok());
        CHECK_FALSE(unpack(archive, ArchiveKind::Zip, "apogee", work.into, token).ok());
    }
    SECTION("a zip entry whose CRC does not match") {
        std::string bytes = apogee::testing::zip_bytes(
            {{.name = "apogee.exe", .content = "the binary", .stored = true}});
        bytes[30 + 10] = 'X';  // the first byte of the stored data
        write(archive, bytes);
        const Unpacked unpacked = unpack(archive, ArchiveKind::Zip, "apogee.exe", work.into, token);
        CHECK_FALSE(unpacked.ok());
        CHECK(unpacked.error.find("CRC") != std::string::npos);
    }
    // Whatever failed, nothing half-written is left as the binary.
    CHECK_FALSE(std::filesystem::exists(work.into / "apogee"));
    CHECK_FALSE(std::filesystem::exists(work.into / "apogee.exe"));
}

TEST_CASE("an entry named outside the folder is never a path written", "[releases][unpack][64a]") {
    Work work;
    const std::filesystem::path archive = work.dir.path() / "a.tar.gz";
    write(archive, apogee::testing::gzip_bytes(apogee::testing::tar_bytes({
                       {.name = "../escaped", .content = "no"},
                       {.name = "./completions/../../apogee", .content = "no"},
                       {.name = "./apogee", .content = "yes"},
                   })));
    const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into,
                                     apogee::harness::CancellationToken::create());
    REQUIRE(unpacked.ok());
    CHECK(read(unpacked.binary) == "yes");
    CHECK(unpacked.completions.empty());
    CHECK_FALSE(std::filesystem::exists(work.dir.path() / "escaped"));
}

TEST_CASE("a long name in ustar's prefix, and a GNU long name, are read whole",
          "[releases][unpack][64a]") {
    Work work;
    const std::filesystem::path archive = work.dir.path() / "a.tar.gz";
    const std::string deep = "./" + std::string(120, 'd') + "/apogee";
    const std::string gnu_name = "./completions/apogee.bash";
    write(archive,
          apogee::testing::gzip_bytes(apogee::testing::tar_bytes({
              {.name = deep, .content = "deep, never the top"},
              {.name = "././@LongLink", .content = gnu_name + std::string(1, '\0'), .type = 'L'},
              {.name = "truncated", .content = "# bash\n"},
              {.name = "./apogee", .content = "top"},
          })));
    const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into,
                                     apogee::harness::CancellationToken::create());
    REQUIRE(unpacked.ok());
    CHECK(read(unpacked.binary) == "top");
    REQUIRE(unpacked.completions.contains("apogee.bash"));
    CHECK(read(unpacked.completions.at("apogee.bash")) == "# bash\n");
}

TEST_CASE("a stop ends the unpacking, its binary never left", "[releases][unpack][64a]") {
    Work work;
    const std::filesystem::path archive = work.dir.path() / "a.tar.gz";
    write(archive,
          apogee::testing::gzip_bytes(apogee::testing::tar_bytes(pipeline_entries(stub_binary()))));
    const auto token = apogee::harness::CancellationToken::create();
    token.cancel();
    const Unpacked unpacked = unpack(archive, ArchiveKind::TarGz, "apogee", work.into, token);
    CHECK(unpacked.error == "cancelled");
    CHECK_FALSE(std::filesystem::exists(work.into / "apogee"));
}
