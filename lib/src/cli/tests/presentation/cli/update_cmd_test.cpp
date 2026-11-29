#include "cli/update_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/cancellation.h"
#include "support/archive_builder.h"
#include "support/cli_home.h"
#include "support/env_guard.h"

#if !defined(_WIN32)
#include <unistd.h>
#endif

/// `apogee update` (64a), run over its seams: a fake release host serving
/// planted archives built here from stub bytes, a scratch prefix holding the
/// "installed" binary, a scratch home for the completion stubs, and a runner
/// standing in for the new binary's `check --fix` and `bootstrap`. Never the
/// network, never a real install: the replacement is the platform seam's
/// real one, aimed at the scratch prefix alone.
namespace {

using apogee::commands::run_update;
using apogee::commands::UpdateRequest;
using apogee::commands::UpdateSeams;
using apogee::commands::UpdateStep;
using apogee::releases::Lookup;
using apogee::releases::LookupOutcome;
using apogee::releases::Release;
using apogee::releases::ReleaseAsset;

constexpr std::string_view kArchive = "apogee-linux-x64.tar.gz";

[[nodiscard]] std::string read(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] bool has(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

/// A release's archive, as the pipeline packs one: the binary, the stubs.
[[nodiscard]] std::string archive_of(const std::string& binary) {
    return apogee::testing::gzip_bytes(apogee::testing::tar_bytes({
        {.name = "./", .content = "", .type = '5'},
        {.name = "./apogee", .content = binary},
        {.name = "./completions/apogee.bash", .content = "# bash, new\n", .mode = 0644},
        {.name = "./completions/_apogee", .content = "#compdef apogee, new\n", .mode = 0644},
        {.name = "./completions/apogee.fish", .content = "# fish, new\n", .mode = 0644},
        {.name = "./completions/apogee.ps1", .content = "# ps1, new\n", .mode = 0644},
        {.name = "./machine-schema.json", .content = "{}", .mode = 0644},
    }));
}

/// GitHub's part: releases by tag, the latest, each archive's bytes; and
/// what it was asked.
class FakeHost final : public apogee::releases::ReleaseHost {
public:
    void publish(const std::string& version, const std::string& binary, bool digest = true) {
        const std::string bytes = archive_of(binary);
        Release release{.tag = "v" + version, .version = version, .assets = {}};
        release.assets.push_back(
            {.name = std::string{kArchive},
             .url = "https://github.com/QuantumCompiler/Apogee/releases/download/v" + version +
                    "/" + std::string{kArchive},
             .size = static_cast<std::int64_t>(bytes.size()),
             .sha256 = digest ? apogee::testing::sha256_hex(bytes) : std::string{}});
        releases_[release.tag] = release;
        bytes_[release.tag] = bytes;
        latest_ = release.tag;
    }

    Lookup lookup(std::string_view tag, const apogee::harness::CancellationToken&) override {
        asked.emplace_back(tag);
        if (answer.has_value()) {
            return *answer;
        }
        const std::string key = tag.empty() ? latest_ : std::string{tag};
        const auto found = releases_.find(key);
        if (found == releases_.end()) {
            return {.outcome = LookupOutcome::NoSuchRelease,
                    .release = std::nullopt,
                    .error = "no release " + key + " is published",
                    .retry_at = std::nullopt};
        }
        return {.outcome = LookupOutcome::Found,
                .release = found->second,
                .error = {},
                .retry_at = std::nullopt};
    }

    apogee::models::ByteSource download(const Release& release, const ReleaseAsset& /*asset*/,
                                        const apogee::harness::CancellationToken&) override {
        ++downloads;
        std::string bytes = bytes_[release.tag];
        if (tamper) {
            bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x5a);
        }
        return [bytes](const std::function<bool(std::string_view)>& write, std::string&) {
            return write(bytes);
        };
    }

    Release& release(const std::string& tag) {
        return releases_.at(tag);
    }

    std::vector<std::string> asked;
    int downloads = 0;
    bool tamper = false;
    std::optional<Lookup> answer;

private:
    std::map<std::string, Release> releases_;
    std::map<std::string, std::string> bytes_;
    std::string latest_;
};

/// One scratch install and every seam pointed at it.
struct Fixture {
    apogee::testing::TempDir root{"update-" + std::to_string(std::random_device{}())};
    std::filesystem::path bin = root.path() / "prefix" / "bin";
    std::filesystem::path installed = bin / "apogee";
    std::filesystem::path cache = root.path() / "home" / ".apogee" / "cache";
    std::filesystem::path user = root.path() / "user";
    std::filesystem::path bash_stub =
        user / ".local" / "share" / "bash-completion" / "completions" / "apogee";
    FakeHost host;
    std::istringstream in;
    std::vector<std::vector<std::string>> runs;
    std::vector<std::filesystem::path> ran_from;
    std::map<std::string, int> run_codes;
    std::vector<UpdateStep> steps;
    UpdateSeams seams;
    std::ostringstream out;
    std::ostringstream err;
    std::ostringstream notes;
    std::streambuf* old_cerr = nullptr;

    Fixture() {
        std::filesystem::create_directories(bin);
        std::filesystem::create_directories(cache);
        std::filesystem::create_directories(bash_stub.parent_path());
        std::ofstream{installed, std::ios::binary} << "the 0.2.1 binary\n";
        std::ofstream{bash_stub, std::ios::binary} << "# bash, old\n";
        host.publish("0.2.1", "the 0.2.1 binary\n");
        host.publish("0.2.2", "the 0.2.2 binary\n");
        seams.channel = apogee::harness::Channel::Release;
        seams.installed = "0.2.1";
        seams.binary = installed;
        seams.archive = std::string{kArchive};
        seams.binary_name = "apogee";
        seams.host = &host;
        seams.staging_parent = cache;
        seams.completion_roots = {.home = user, .documents = user / "Documents"};
        seams.interactive = false;
        seams.in = &in;
        seams.starts_programs = true;
        seams.run = [this](const std::filesystem::path& binary,
                           const std::vector<std::string>& words,
                           const std::function<void(std::string)>& line) {
            runs.push_back(words);
            ran_from.push_back(binary);
            line("[" + words.front() + " ran]");
            const auto code = run_codes.find(words.front());
            return code == run_codes.end() ? 0 : code->second;
        };
        seams.replace = apogee::platform::replace_binary;
        seams.cancellation = apogee::harness::CancellationToken::create();
        seams.step = [this](UpdateStep step) { steps.push_back(step); };
        seams.now = []() {
            return std::chrono::system_clock::time_point{std::chrono::seconds{1764000000}};
        };
        old_cerr = std::cerr.rdbuf(notes.rdbuf());
    }

    ~Fixture() {
        std::cerr.rdbuf(old_cerr);
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;

    int run(const UpdateRequest& request) {
        return run_update(request, seams, out, err);
    }

    [[nodiscard]] std::size_t staged() const {
        std::size_t count = 0;
        for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(cache)) {
            ++count;
        }
        return count;
    }
};

}  // namespace

TEST_CASE("an older release installed is updated: planned, checked, replaced, repaired",
          "[commands][update][64a]") {
    Fixture f;
    const int code = f.run({});
    INFO(f.out.str());
    INFO(f.err.str());
    REQUIRE(code == 0);
    const std::string said = f.out.str();
    // The plan, before anything changes: both versions, the binary, the
    // archive and its check, and what runs after.
    CHECK(has(said, "Updating Apogee 0.2.1 to 0.2.2, the latest release:"));
    CHECK(has(said, "  binary    " + f.installed.string()));
    CHECK(has(said, "  archive   apogee-linux-x64.tar.gz"));
    CHECK(has(said, "checked against the sha256 the release publishes"));
    CHECK(has(said, "  then      apogee check --fix, then apogee bootstrap"));
    CHECK(said.find("Updating Apogee") < said.find("downloading apogee-linux-x64.tar.gz"));
    // Each step said as it runs, in order.
    CHECK(said.find("downloading") < said.find("checked its sha256: "));
    CHECK(said.find("checked its sha256") < said.find("installed " + f.installed.string()));
    CHECK(has(said, "Apogee 0.2.2 is installed."));
    CHECK(f.steps == std::vector<UpdateStep>{UpdateStep::Lookup, UpdateStep::Download,
                                             UpdateStep::Unpack, UpdateStep::Replace,
                                             UpdateStep::Completions, UpdateStep::Repair});

    // The binary at its own path is the new release's, whole.
    CHECK(read(f.installed) == "the 0.2.2 binary\n");
    // The stub an installer put down is refreshed; none is made for a shell
    // that has none.
    CHECK(read(f.bash_stub) == "# bash, new\n");
    CHECK(has(said, "refreshed " + f.bash_stub.string()));
    CHECK_FALSE(
        std::filesystem::exists(f.user / ".config" / "fish" / "completions" / "apogee.fish"));
    CHECK_FALSE(std::filesystem::exists(f.user / ".zfunc"));
    // The NEW binary repairs the install: check --fix, then bootstrap, as
    // both installers end -- each line it says passed on.
    CHECK(f.runs == std::vector<std::vector<std::string>>{{"check", "--fix"}, {"bootstrap"}});
    CHECK(f.ran_from == std::vector<std::filesystem::path>{f.installed, f.installed});
    CHECK(has(said, "[check ran]"));
    CHECK(said.find("[check ran]") < said.find("[bootstrap ran]"));
    // The staging is gone, and nothing was refused.
    CHECK(f.staged() == 0);
    CHECK(f.err.str().empty());
    CHECK(f.host.asked == std::vector<std::string>{""});
}

TEST_CASE("the latest already installed says so and changes nothing", "[commands][update][64a]") {
    Fixture f;
    f.seams.installed = "0.2.2";
    REQUIRE(f.run({}) == 0);
    CHECK(f.out.str() == "Apogee 0.2.2 is installed, the latest release -- nothing to update.\n");
    CHECK(f.host.downloads == 0);
    CHECK(f.runs.empty());
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
    // A build ahead of every release (a dev build's number) says that.
    f.out.str("");
    f.seams.installed = "0.2.3";
    REQUIRE(f.run({}) == 0);
    CHECK(f.out.str() ==
          "Apogee 0.2.3 is installed, newer than the latest release (0.2.2) -- nothing to "
          "update.\n");
}

TEST_CASE("update --check says the installed and the latest, as text and as one document",
          "[commands][update][64a]") {
    Fixture f;
    REQUIRE(f.run({.check = true}) == 0);
    CHECK(f.out.str() ==
          "installed  0.2.1\n"
          "latest     0.2.2 (v0.2.2)\n"
          "an update is out -- run: apogee update\n");
    f.out.str("");
    REQUIRE(f.run({.check = true, .json = true}) == 0);
    const nlohmann::json document = nlohmann::json::parse(f.out.str());
    CHECK(document == nlohmann::json{{"object", "apogee.update"},
                                     {"channel", "release"},
                                     {"installed", "0.2.1"},
                                     {"latest", "0.2.2"},
                                     {"tag", "v0.2.2"},
                                     {"update_available", true}});
    CHECK(f.out.str().ends_with("}\n"));
    // Up to date.
    f.out.str("");
    f.seams.installed = "0.2.2";
    REQUIRE(f.run({.check = true}) == 0);
    CHECK(has(f.out.str(), "up to date"));
    f.out.str("");
    REQUIRE(f.run({.check = true, .json = true}) == 0);
    CHECK_FALSE(nlohmann::json::parse(f.out.str()).at("update_available").get<bool>());
    // Nothing changed, nothing downloaded, nothing run.
    CHECK(f.host.downloads == 0);
    CHECK(f.runs.empty());
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
    CHECK(f.steps == std::vector<UpdateStep>(4, UpdateStep::Lookup));
}

TEST_CASE("update --version names a release with or without its v; an older one asks first",
          "[commands][update][64a]") {
    SECTION("a newer one by its number") {
        Fixture f;
        f.host.publish("0.2.3", "the 0.2.3 binary\n");
        REQUIRE(f.run({.version = "0.2.2"}) == 0);
        CHECK(f.host.asked == std::vector<std::string>{"v0.2.2"});
        CHECK(has(f.out.str(), "Updating Apogee 0.2.1 to 0.2.2:"));
        CHECK(read(f.installed) == "the 0.2.2 binary\n");
    }
    SECTION("an older one, nobody to ask: refused, nothing changed") {
        Fixture f;
        f.host.publish("0.2.0", "the 0.2.0 binary\n");
        f.seams.installed = "0.2.2";
        const int code = f.run({.version = "v0.2.0"});
        CHECK(code == 1);
        CHECK(has(f.out.str(), "Installing Apogee 0.2.0, older than the installed 0.2.2:"));
        CHECK(has(f.err.str(), "apogee update: not a terminal -- rerun with --yes"));
        CHECK(f.host.downloads == 0);
        CHECK(read(f.installed) == "the 0.2.1 binary\n");
    }
    SECTION("an older one at a terminal: asked, and anything but yes changes nothing") {
        Fixture f;
        f.host.publish("0.2.0", "the 0.2.0 binary\n");
        f.seams.installed = "0.2.2";
        f.seams.interactive = true;
        f.in.str("no\n");
        CHECK(f.run({.version = "0.2.0"}) == 0);
        CHECK(has(f.out.str(), "Type 'yes' to proceed: "));
        CHECK(has(f.out.str(), "cancelled"));
        CHECK(f.host.downloads == 0);
        CHECK(read(f.installed) == "the 0.2.1 binary\n");
    }
    SECTION("an older one confirmed, at a terminal or by --yes") {
        Fixture f;
        f.host.publish("0.2.0", "the 0.2.0 binary\n");
        f.seams.installed = "0.2.2";
        const bool by_yes = GENERATE(true, false);
        f.seams.interactive = !by_yes;
        f.in.str("yes\n");
        REQUIRE(f.run({.version = "0.2.0", .yes = by_yes}) == 0);
        CHECK(read(f.installed) == "the 0.2.0 binary\n");
    }
    SECTION("one that does not exist is refused naming it") {
        Fixture f;
        CHECK(f.run({.version = "9.9.9"}) == 1);
        CHECK(f.err.str() ==
              "apogee update: no release v9.9.9 is published -- nothing was changed\n");
    }
}

TEST_CASE("a digest that differs, or none published, is refused: nothing replaced, staging gone",
          "[commands][update][64a]") {
    Fixture f;
    SECTION("a mismatch names the archive and both values") {
        f.host.tamper = true;
        CHECK(f.run({}) == 1);
        const std::string& expected = f.host.release("v0.2.2").assets.front().sha256;
        CHECK(has(f.err.str(), "apogee update: refused: apogee-linux-x64.tar.gz's sha256 is "));
        CHECK(has(f.err.str(), ", but the release publishes " + expected));
        CHECK(has(f.err.str(), " -- nothing was replaced\n"));
    }
    SECTION("none published") {
        f.host.publish("0.2.2", "the 0.2.2 binary\n", /*digest=*/false);
        CHECK(f.run({}) == 1);
        CHECK(has(f.err.str(), "v0.2.2 publishes no sha256 for apogee-linux-x64.tar.gz"));
        CHECK(f.host.downloads == 0);
    }
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
    CHECK(read(f.bash_stub) == "# bash, old\n");
    CHECK(f.runs.empty());
    CHECK(f.staged() == 0);
}

TEST_CASE("no network, no archive for this target, or a rate limit refuses in plain words",
          "[commands][update][64a]") {
    Fixture f;
    SECTION("no network") {
        f.host.answer = Lookup{.outcome = LookupOutcome::Unreachable,
                               .release = std::nullopt,
                               .error = "could not reach GitHub: Could not resolve host",
                               .retry_at = std::nullopt};
        CHECK(f.run({}) == 1);
        CHECK(f.err.str() ==
              "apogee update: could not reach GitHub: Could not resolve host -- nothing was "
              "changed\n");
    }
    SECTION("a rate limit, with when to try again") {
        f.host.answer = Lookup{.outcome = LookupOutcome::RateLimited,
                               .release = std::nullopt,
                               .error = "GitHub's rate limit for unauthenticated requests is spent",
                               .retry_at = f.seams.now() + std::chrono::minutes{23}};
        CHECK(f.run({.check = true}) == 1);
        CHECK(f.err.str() ==
              "apogee update: GitHub's rate limit for unauthenticated requests is spent -- try "
              "again in 23 minutes (at 2025-11-24T16:23:00Z); nothing was changed\n");
    }
    SECTION("no archive for this target") {
        f.seams.archive = "apogee-linux-arm64.tar.gz";
        CHECK(f.run({}) == 1);
        CHECK(f.err.str() ==
              "apogee update: v0.2.2 has no apogee-linux-arm64.tar.gz for this machine -- nothing "
              "was changed\n");
    }
    SECTION("a machine no release ships for") {
        f.seams.archive.clear();
        CHECK(f.run({}) == 1);
        CHECK(has(f.err.str(), "no release ships an archive for this machine"));
    }
    CHECK(f.host.downloads == 0);
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
    CHECK(f.staged() == 0);
}

TEST_CASE("a stop at any step before the replacement leaves the binary and no staging",
          "[commands][update][64a]") {
    const UpdateStep stop_at =
        GENERATE(UpdateStep::Lookup, UpdateStep::Download, UpdateStep::Unpack, UpdateStep::Replace);
    Fixture f;
    f.seams.step = [&f, stop_at](UpdateStep step) {
        if (step == stop_at) {
            f.seams.cancellation.cancel();
        }
    };
    CHECK(f.run({}) == 130);
    CHECK(has(f.err.str(), "apogee update: stopped -- nothing was replaced\n"));
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
    CHECK(read(f.bash_stub) == "# bash, old\n");
    CHECK(f.runs.empty());
    CHECK(f.staged() == 0);
}

TEST_CASE("where the build starts no program, the update names check --fix and bootstrap",
          "[commands][update][64a]") {
    Fixture f;
    f.seams.starts_programs = false;
    REQUIRE(f.run({}) == 0);
    CHECK(f.runs.empty());
    CHECK(has(f.out.str(), "  then      apogee check --fix and apogee bootstrap, which you run"));
    CHECK(has(f.out.str(),
              "To finish, as the installers do -- run: apogee check --fix, then: apogee "
              "bootstrap\n"));
    CHECK(read(f.installed) == "the 0.2.2 binary\n");
}

TEST_CASE(
    "update --minimal skips the bootstrap as the installers' switch does; a failed repair is "
    "fatal, a failed bootstrap a note",
    "[commands][update][64a]") {
    SECTION("--minimal") {
        Fixture f;
        REQUIRE(f.run({.minimal = true}) == 0);
        CHECK(f.runs == std::vector<std::vector<std::string>>{{"check", "--fix"},
                                                              {"bootstrap", "--minimal"}});
    }
    SECTION("check --fix fails") {
        Fixture f;
        f.run_codes["check"] = 1;
        CHECK(f.run({}) == 1);
        CHECK(f.runs == std::vector<std::vector<std::string>>{{"check", "--fix"}});
        CHECK(has(f.err.str(),
                  "apogee update: 0.2.2 is installed, but its check --fix failed -- run: apogee "
                  "check --fix\n"));
    }
    SECTION("the bootstrap fails") {
        Fixture f;
        f.run_codes["bootstrap"] = 1;
        CHECK(f.run({}) == 0);
        const std::string bootstrap =
            "apogee update: the bootstrap did not finish -- run: apogee bootstrap\n";
#if defined(_WIN32)
        // Windows renames the running binary aside before it puts the new
        // one in place, and says so first.
        CHECK(f.notes.str().starts_with("apogee update: renamed the running "));
        CHECK(f.notes.str().ends_with(bootstrap));
        CHECK(std::ranges::count(f.notes.str(), '\n') == 2);
#else
        CHECK(f.notes.str() == bootstrap);
#endif
    }
}

TEST_CASE("a dev or test build is refused, naming its own way to update",
          "[commands][update][64a]") {
    Fixture f;
    const auto channel = GENERATE(apogee::harness::Channel::Dev, apogee::harness::Channel::Test);
    f.seams.channel = channel;
    CHECK(f.run({}) == 1);
    const std::string name{apogee::harness::channel_name(channel)};
    CHECK(f.err.str() == "apogee update: a " + name +
                             " channel build is updated from its source, never from a release "
                             "-- run, in the repository it was built from: make -C lib/src/cli "
                             "install MODE=" +
                             name + "\n");
    CHECK(f.host.asked.empty());
    // --check still says, changing nothing -- from that channel's own binary.
    f.err.str("");
    f.seams.binary = f.bin / std::string{apogee::harness::channel_program(channel)};
    CHECK(f.run({.check = true}) == 0);
    CHECK(f.err.str().empty());
}

TEST_CASE("a program that is not the channel's installed binary is never replaced",
          "[commands][update][64a]") {
    Fixture f;
    const std::filesystem::path test_binary = f.bin / "apogee_tests";
    std::ofstream{test_binary, std::ios::binary} << "a test binary\n";
    f.seams.binary = test_binary;
    CHECK(f.run({}) == 1);
    CHECK(f.err.str() == "apogee update: " + test_binary.string() +
                             " is not an installed apogee, and only the binary an installer put "
                             "down is replaced -- nothing was changed\n");
    CHECK(f.host.asked.empty());
    CHECK(read(test_binary) == "a test binary\n");
    f.seams.binary.clear();
    f.err.str("");
    CHECK(f.run({}) == 1);
    CHECK(has(f.err.str(), "could not tell where the running binary is"));
}

#if !defined(_WIN32)
TEST_CASE("a binary in a folder this user cannot write is refused naming it and the installer",
          "[commands][update][64a]") {
    if (::geteuid() == 0) {
        SKIP("root writes any folder: the mode cannot refuse it");
    }
    Fixture f;
    std::filesystem::permissions(
        f.bin, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    const int code = f.run({});
    std::filesystem::permissions(f.bin, std::filesystem::perms::owner_all);
    CHECK(code == 1);
    CHECK(has(f.err.str(), "apogee update: " + f.bin.string() +
                               " is not a folder this user can write, so " + f.installed.string() +
                               " cannot be replaced -- reinstall with the installer: curl -fsSL "
                               "https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/"
                               "lib/scripts/install.sh | bash"));
    CHECK(f.host.asked.empty());
    CHECK(read(f.installed) == "the 0.2.1 binary\n");
}
#endif

TEST_CASE("each installed stub is refreshed from the archive's by its file name",
          "[commands][update][64a]") {
    using apogee::commands::completion_stub_for;
    CHECK(completion_stub_for("/h/.local/share/bash-completion/completions/apogee") ==
          "apogee.bash");
    CHECK(completion_stub_for("/h/.zfunc/_apogee") == "_apogee");
    CHECK(completion_stub_for("/h/.config/fish/completions/apogee.fish") == "apogee.fish");
    CHECK(completion_stub_for("/h/Documents/PowerShell/Completions/apogee.ps1") == "apogee.ps1");

    Fixture f;
    const std::filesystem::path zsh = f.user / ".zfunc" / "_apogee";
    const std::filesystem::path ps1 =
        f.user / "Documents" / "PowerShell" / "Completions" / "apogee.ps1";
    for (const std::filesystem::path& stub : {zsh, ps1}) {
        std::filesystem::create_directories(stub.parent_path());
        std::ofstream{stub} << "old\n";
    }
    REQUIRE(f.run({}) == 0);
    CHECK(read(zsh) == "#compdef apogee, new\n");
    CHECK(read(ps1) == "# ps1, new\n");
    CHECK(read(f.bash_stub) == "# bash, new\n");
}

TEST_CASE("through the command tree: the test binary is refused, and --check reads a folder host",
          "[commands][update][64a]") {
    // The real binding, its host a folder -- so even a gate that failed would
    // reach nothing off this machine -- and this process the test binary,
    // which no update ever replaces.
    const apogee::testing::CliHome home{"backends:\n  x:\n    type: mock\n"};
    const apogee::testing::TempDir folder{"update-folder-" +
                                          std::to_string(std::random_device{}())};
    std::filesystem::create_directories(folder.path() / "releases");
    std::ofstream{folder.path() / "releases" / "latest"} << R"({"tag_name":"v9.9.9","assets":[]})";
    std::string out;
    std::string err;
    CHECK(home.run({"update", "--release-folder", folder.path().string()}, &out, &err) == 1);
    CHECK(has(err, "is not an installed apogee"));
    out.clear();
    err.clear();
    REQUIRE(home.run({"update", "--check", "--release-folder", folder.path().string(),
                      "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document.at("latest") == "9.9.9");
    CHECK(document.at("update_available") == true);
    // --check and --version are two questions.
    err.clear();
    CHECK(home.run({"update", "--check", "--version", "0.2.1", "--release-folder",
                    folder.path().string()},
                   &out, &err) == 1);
    CHECK(has(err, "ask one question at a time"));
    // An update has no document: JSON is --check's.
    err.clear();
    CHECK(
        home.run({"update", "--output-format", "json", "--release-folder", folder.path().string()},
                 &out, &err) == 1);
    CHECK(has(err, "--output-format json is --check's"));
}
