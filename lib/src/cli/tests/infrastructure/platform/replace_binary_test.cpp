#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include "platform/platform.h"
#include "support/env_guard.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

/// Replacing the running binary (64a), `apogee update`'s one step that
/// changes the install's program: never a half-written binary at its path --
/// written beside it and renamed over on POSIX; on Windows the running one
/// renamed aside first, as `uninstall` does (57k), and that aside removed by
/// a later run.
namespace {

[[nodiscard]] std::string read(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::vector<std::string> names_in(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        names.push_back(entry.path().filename().string());
    }
    std::ranges::sort(names);
    return names;
}

struct Install {
    apogee::testing::TempDir root{"replace-binary-" + std::to_string(std::random_device{}())};
    std::filesystem::path bin = root.path() / "bin";
    std::filesystem::path staged = root.path() / "staged-apogee";

    Install() {
        std::filesystem::create_directories(bin);
        std::ofstream{staged, std::ios::binary} << "the new binary\n";
    }
};

}  // namespace

TEST_CASE("the aside name is uninstall's naming, the verb's word in it",
          "[platform][replace][64a]") {
    const std::filesystem::path binary = std::filesystem::path{"bin"} / "apogee.exe";
    const std::string pid = std::to_string(apogee::platform::current_process_id());
    CHECK(apogee::platform::aside_name(binary, "updated").filename().string() ==
          "apogee.exe.updated-" + pid);
    CHECK(apogee::platform::aside_name(binary, "uninstalled").filename().string() ==
          "apogee.exe.uninstalled-" + pid);
    CHECK(apogee::platform::aside_name(binary, "updated").parent_path() == binary.parent_path());
}

TEST_CASE("a binary no process runs is replaced whole, executable, nothing left beside it",
          "[platform][replace][64a]") {
    Install install;
    const std::filesystem::path installed = install.bin / "apogee";
    std::ofstream{installed, std::ios::binary} << "the old binary\n";

    const apogee::platform::BinaryReplacement replaced =
        apogee::platform::replace_binary(installed, install.staged);
    INFO(replaced.error);
    REQUIRE(replaced.ok);
    CHECK(read(installed) == "the new binary\n");
    CHECK(read(install.staged) == "the new binary\n");  // copied, never moved
#if !defined(_WIN32)
    CHECK(replaced.aside.empty());
    CHECK(names_in(install.bin) == std::vector<std::string>{"apogee"});
    const auto perms = std::filesystem::status(installed).permissions();
    CHECK((perms & std::filesystem::perms::owner_exec) != std::filesystem::perms::none);
    CHECK((perms & std::filesystem::perms::others_exec) != std::filesystem::perms::none);
#endif
}

#if !defined(_WIN32)
TEST_CASE("the running binary keeps running from the file it was: rename over, never write into",
          "[platform][replace][64a]") {
    // A reader holding the old file open -- as the running process holds its
    // own image -- still reads the old bytes whole after the replacement: the
    // new binary is a new file renamed over the name, never written into the
    // old one.
    Install install;
    const std::filesystem::path installed = install.bin / "apogee";
    std::ofstream{installed, std::ios::binary} << "the old binary\n";
    std::ifstream running{installed, std::ios::binary};
    REQUIRE(running.good());

    REQUIRE(apogee::platform::replace_binary(installed, install.staged).ok);
    const std::string kept{std::istreambuf_iterator<char>{running},
                           std::istreambuf_iterator<char>{}};
    CHECK(kept == "the old binary\n");
    CHECK(read(installed) == "the new binary\n");
}

TEST_CASE("a folder that cannot be written refuses, the binary untouched",
          "[platform][replace][64a]") {
    if (::geteuid() == 0) {
        SKIP("root writes any folder: the mode cannot refuse it");
    }
    Install install;
    const std::filesystem::path installed = install.bin / "apogee";
    std::ofstream{installed, std::ios::binary} << "the old binary\n";
    std::filesystem::permissions(
        install.bin, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    std::string error;
    CHECK_FALSE(apogee::platform::directory_writable(install.bin, error));
    CHECK_FALSE(error.empty());
    const apogee::platform::BinaryReplacement replaced =
        apogee::platform::replace_binary(installed, install.staged);
    std::filesystem::permissions(install.bin, std::filesystem::perms::owner_all);
    CHECK_FALSE(replaced.ok);
    CHECK_FALSE(replaced.error.empty());
    CHECK(read(installed) == "the old binary\n");
    CHECK(names_in(install.bin) == std::vector<std::string>{"apogee"});
    CHECK(apogee::platform::directory_writable(install.bin, error));
    CHECK(names_in(install.bin) == std::vector<std::string>{"apogee"});  // the probe is gone
}
#endif

TEST_CASE("a leftover aside is removed by a later run, this run's own never",
          "[platform][replace][64a]") {
    Install install;
    const std::filesystem::path installed = install.bin / "apogee.exe";
    std::ofstream{installed, std::ios::binary} << "the binary\n";
    const std::filesystem::path earlier = install.bin / "apogee.exe.updated-1";
    const std::filesystem::path own = apogee::platform::aside_name(installed, "updated");
    const std::filesystem::path unrelated = install.bin / "apogee.exe.uninstalled-1";
    const std::filesystem::path other = install.bin / "apogee.exe.updated-notapid";
    for (const std::filesystem::path& path : {earlier, own, unrelated, other}) {
        std::ofstream{path, std::ios::binary} << "aside\n";
    }
    const std::vector<std::filesystem::path> removed =
        apogee::platform::remove_replaced_binaries(installed);
    REQUIRE(removed.size() == 1);
    CHECK(removed.front().filename() == earlier.filename());
    CHECK_FALSE(std::filesystem::exists(earlier));
    for (const std::filesystem::path& kept : {installed, own, unrelated, other}) {
        INFO(kept.string());
        CHECK(std::filesystem::exists(kept));
    }
    // Nothing to remove, and a binary with no folder, are no error.
    CHECK(apogee::platform::remove_replaced_binaries(installed).empty());
    CHECK(apogee::platform::remove_replaced_binaries({}).empty());
}

#if defined(_WIN32)
TEST_CASE("a running program is renamed aside and the new one put in its place",
          "[platform][replace][64a]") {
    // A file mapped as an image refuses deletion and replacement as a running
    // program does (57k's stand-in): a copy of cmd.exe, mapped the way the
    // loader maps one.
    Install install;
    std::wstring system(MAX_PATH, L'\0');
    system.resize(GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size())));
    const std::filesystem::path installed = install.bin / "apogee.exe";
    std::error_code code;
    std::filesystem::copy_file(std::filesystem::path{system} / "cmd.exe", installed, code);
    INFO(code.message());
    REQUIRE_FALSE(code);
    const HANDLE file =
        CreateFileW(installed.c_str(), GENERIC_READ | GENERIC_EXECUTE,
                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    const HANDLE mapping =
        CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE, 0, 0, nullptr);
    const LPVOID view =
        mapping != nullptr ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : nullptr;

    const apogee::platform::BinaryReplacement replaced =
        apogee::platform::replace_binary(installed, install.staged);
    INFO(replaced.error);
    const std::string now_there = read(installed);

    if (view != nullptr) {
        (void)UnmapViewOfFile(view);
    }
    if (mapping != nullptr) {
        (void)CloseHandle(mapping);
    }
    (void)CloseHandle(file);
    REQUIRE(view != nullptr);
    REQUIRE(replaced.ok);
    CHECK(now_there == "the new binary\n");
    REQUIRE_FALSE(replaced.aside.empty());
    CHECK(replaced.aside == apogee::platform::aside_name(installed, "updated"));
    CHECK(std::filesystem::exists(replaced.aside));

    // This run's own aside stays; a later run -- another process id -- takes
    // it, once nothing runs it. Renamed to an earlier run's name to stand in.
    const std::filesystem::path earlier = install.bin / "apogee.exe.updated-1";
    std::filesystem::rename(replaced.aside, earlier, code);
    REQUIRE_FALSE(code);
    const std::vector<std::filesystem::path> removed =
        apogee::platform::remove_replaced_binaries(installed);
    REQUIRE(removed.size() == 1);
    CHECK_FALSE(std::filesystem::exists(earlier));
    CHECK(read(installed) == "the new binary\n");
}
#endif
