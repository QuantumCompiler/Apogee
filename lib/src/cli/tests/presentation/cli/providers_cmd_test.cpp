#include "cli/providers_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "backends/model_roster.h"
#include "backends/provider_cache.h"
#include "cli/command.h"
#include "cli/complete_protocol.h"
#include "cli/complete_sources.h"
#include "cli/provider_offer.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "support/cli_home.h"
#include "support/env_guard.h"

/// `providers register <id>` (M33): one scanned provider registered by the
/// core the Providers view's `r` runs (`register_provider`), over the last
/// scan in the provider cache -- no provider is probed by the register cases,
/// and none of them fetches a roster: the Claude CLI lists none, and each
/// runs on a PATH of its own with no `gemini` on it (`NoVendorCli`), so the
/// Gemini CLI's listing (M63) has nothing to run. The M63 cases put a fake
/// `gemini` of their own there, never the machine's.
namespace {

using apogee::backends::CredentialState;
using apogee::backends::ProviderStatus;
using apogee::harness::BackendType;

constexpr const char* kConfig = R"(backends:
  local:
    type: mock
)";

[[nodiscard]] ProviderStatus status(std::string id, BackendType type, bool installed) {
    ProviderStatus out;
    out.id = std::move(id);
    out.type = type;
    out.installed = installed;
    out.binary = installed ? "/opt/tools/" + out.id : std::string{};
    out.installed_evidence =
        installed ? out.binary + ", 9.9.9" : "'" + out.id + "' was not found on PATH";
    if (installed && type == BackendType::ClaudeCli) {
        out.credentials = CredentialState::Found;
        out.credential_evidence = "~/.claude.json exists";
    }
    return out;
}

/// The last scan as an explicit one would have left it in this home's cache:
/// the Claude and Gemini CLIs installed, Codex not.
void store_scan() {
    apogee::backends::ProviderCache cache;
    cache.scanned_at = "2026-10-26T12:00:00Z";
    for (const ProviderStatus& row : {status("claude", BackendType::ClaudeCli, true),
                                      status("gemini", BackendType::GeminiCli, true),
                                      status("codex", BackendType::CodexCli, false)}) {
        cache.providers.emplace(row.id, row);
    }
    REQUIRE(apogee::backends::store_provider_cache(apogee::harness::provider_cache_path(), cache));
}

[[nodiscard]] std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in{text};
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

/// A PATH and a HOME of the test's own, holding no vendor CLI: a registered
/// Gemini CLI finds no `gemini` to ask for its models, and nothing the
/// machine has installed is ever run.
struct NoVendorCli {
    apogee::testing::TempDir dir{"no-vendor-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard path{"PATH", (dir.path() / "bin").string()};
    apogee::testing::EnvGuard home{"HOME", (dir.path() / "home").string()};
};

/// A fake `gemini` on a PATH of the test's own (M63), in a HOME of its own:
/// it says `version` for `--version` and prints `listing` for `models`,
/// logging every run's argv, a line each, for the test to read. The PATH
/// holds it alone, so it names what it runs by path.
struct FakeGemini {
    apogee::testing::TempDir dir{"fake-gemini-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard path{"PATH", (dir.path() / "bin").string()};
    apogee::testing::EnvGuard home{"HOME", (dir.path() / "home").string()};
    std::filesystem::path log = dir.path() / "argv.log";

    FakeGemini(const std::string& version, const std::string& listing, int listing_status = 0) {
        std::filesystem::create_directories(dir.path() / "bin");
        std::filesystem::create_directories(dir.path() / "home");
        std::ofstream{dir.path() / "listing.json", std::ios::binary} << listing;
        std::ofstream{dir.path() / "version.txt", std::ios::binary} << version << "\n";
        const std::filesystem::path script = dir.path() / "bin" / "gemini";
        std::ofstream{script, std::ios::binary}
            << "#!/bin/sh\n"
            << "printf '%s\\n' \"$*\" >> '" << log.string() << "'\n"
            << "case \"$1\" in\n"
            << "--version) /bin/cat '" << (dir.path() / "version.txt").string() << "' ;;\n"
            << "models) /bin/cat '" << (dir.path() / "listing.json").string() << "'; exit "
            << listing_status << " ;;\n"
            << "*) exit 9 ;;\n"
            << "esac\n";
        std::filesystem::permissions(script, std::filesystem::perms::owner_all);
    }

    /// Every run's argv, in order.
    [[nodiscard]] std::vector<std::string> runs() const {
        std::ifstream in{log};
        return lines_of(
            std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}});
    }
};

/// What a Gemini CLI at 0.70.0 or later prints for `models list -o json`,
/// written from the item's evidence: `auto` and two ids.
constexpr const char* kGeminiListing = R"([
  {"modelId": "auto", "id": "auto", "name": "auto", "displayName": "Auto"},
  {"modelId": "gemini-2.5-pro", "id": "gemini-2.5-pro", "name": "gemini-2.5-pro",
   "displayName": "Gemini 2.5 Pro", "contextLimits": {"outputTokens": 65536}},
  {"modelId": "gemini-2.5-flash", "id": "gemini-2.5-flash", "name": "gemini-2.5-flash",
   "displayName": "Gemini 2.5 Flash", "contextLimits": {}}
])";

constexpr const char* kGeminiConfig = R"(backends:
  local:
    type: mock
  gem:
    type: gemini-cli
)";

[[nodiscard]] bool posix_children() {
    return apogee::platform::supports_child_processes() &&
           !apogee::platform::host_target().starts_with("windows");
}

/// Today as a fetch dates its roster.
[[nodiscard]] std::string today() {
    return apogee::platform::utc_time(std::chrono::system_clock::now(), "%Y-%m-%d");
}

[[nodiscard]] std::vector<std::string> roster_ids(const apogee::backends::ProviderRoster& roster) {
    std::vector<std::string> ids;
    for (const auto& model : roster.models) {
        ids.push_back(model.id);
    }
    return ids;
}

}  // namespace

TEST_CASE("providers register sets the default when none is set, as scan --register does",
          "[providers][register]") {
    const NoVendorCli no_vendor_cli;
    const apogee::testing::CliHome home{kConfig};
    store_scan();
    // What the batch's core would write for the same provider, in a twin.
    const apogee::testing::CliHome twin{kConfig};
    store_scan();
    const apogee::commands::RegistrationPlan plan =
        apogee::commands::plan_registration({status("claude", BackendType::ClaudeCli, true)},
                                            apogee::harness::load_config(twin.config_path()));
    apogee::commands::apply_registration(twin.config_path(), plan);

    std::string out;
    REQUIRE(home.run({"providers", "register", "claude"}, &out) == 0);
    CHECK(out == apogee::commands::render_registration(plan, /*applied=*/true));
    CHECK(out == "registered claude (claude-cli)\nmodels.default set to 'claude' (none was set)\n");
    CHECK(home.config_text() == twin.config_text());
    CHECK(apogee::harness::load_config(home.config_path()).models.default_backend == "claude");
}

TEST_CASE("providers register --output-format json carries scan --register's lines",
          "[providers][register][json]") {
    const NoVendorCli no_vendor_cli;
    const apogee::testing::CliHome home{kConfig};
    store_scan();
    std::string out;
    std::string err;
    REQUIRE(home.run({"providers", "register", "gemini", "--output-format", "json"}, &out, &err) ==
            0);
    CHECK(err.empty());
    const nlohmann::json document = nlohmann::json::parse(out);
    CHECK(document["object"] == "provider.registration");
    CHECK(document["provider"] == "gemini");
    // `providers scan --register --output-format json`'s keys, a line each.
    CHECK(document["registration"] ==
          nlohmann::json(lines_of("registered gemini (gemini-cli)\nmodels.default set to "
                                  "'gemini' (none was set)\n")));
    CHECK(document["rosters"] == nlohmann::json::array());
    CHECK(apogee::harness::load_config(home.config_path()).find_backend("gemini") != nullptr);
}

TEST_CASE("providers register refuses what it cannot ask the last scan about, writing nothing",
          "[providers][register]") {
    const NoVendorCli no_vendor_cli;
    const apogee::testing::CliHome home{kConfig};
    const std::string before = home.config_text();
    std::string out;
    std::string err;

    // Never scanned: the scan is named, never run here.
    CHECK(home.run({"providers", "register", "claude"}, &out, &err) == 1);
    CHECK(err.find("this machine has not been scanned for providers yet -- 'apogee providers "
                   "scan' looks") != std::string::npos);
    CHECK(home.config_text() == before);

    store_scan();
    // A provider Apogee does not know, the ones it does named.
    CHECK(home.run({"providers", "register", "nope"}, &out, &err) == 1);
    CHECK(err.find("no provider named 'nope'") != std::string::npos);
    CHECK(err.find("claude") != std::string::npos);
    CHECK(home.config_text() == before);

    // One the last scan did not find: the core's own words, nothing written.
    REQUIRE(home.run({"providers", "register", "codex"}, &out, &err) == 0);
    CHECK(out == "nothing to register -- no provider was detected\n");
    CHECK(home.config_text() == before);

    // No config file: refused as scan --register refuses, and none created.
    std::filesystem::remove(home.config_path());
    CHECK(home.run_default({"providers", "register", "claude"}, &out, &err) == 1);
    CHECK(err.find("run 'apogee config init' first") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(home.home() / "config" / "config.json"));
    CHECK_FALSE(std::filesystem::exists(home.home() / "config" / "config.yaml"));
}

TEST_CASE("providers register completes what the last scan found to register, and takes each",
          "[providers][register][completion]") {
    const NoVendorCli no_vendor_cli;
    const apogee::testing::CliHome home{kConfig};
    const apogee::harness::Config config = apogee::harness::load_config(home.config_path());
    apogee::commands::CompletionContext context;
    context.config = &config;
    const apogee::commands::NameList cold =
        apogee::commands::list_names(apogee::commands::kProviderValue, context);
    CHECK(cold.names.empty());
    CHECK(cold.none.find("apogee providers scan") != std::string::npos);

    store_scan();
    const apogee::commands::NameList offered =
        apogee::commands::list_names(apogee::commands::kProviderValue, context);
    CHECK(offered.names == std::vector<std::string>{"claude", "gemini"});
    // The offer is a contract (ADR 0007): each name offered is taken.
    for (const std::string& name : offered.names) {
        INFO(name);
        std::string out;
        CHECK(home.run({"providers", "register", name}, &out) == 0);
        CHECK(out.starts_with("registered " + name + " ("));
    }
}

// --- M63: the Gemini CLI lists its own models, on the user's word -------------

TEST_CASE(
    "providers scan --refresh fetches a Gemini CLI's own list, auto left out, its aliases "
    "kept",
    "[providers][refresh][gemini][M63]") {
    if (!posix_children()) {
        SKIP("the fake gemini is a POSIX script, and this platform runs none");
    }
    const apogee::testing::CliHome home{kGeminiConfig};
    const FakeGemini gemini{"0.71.1", kGeminiListing};
    const std::string before = today();
    std::string out;
    std::string err;
    REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
    INFO(out);
    INFO(err);
    CHECK(out.find("\nfetched gemini-cli's models: 2 on the roster\n") != std::string::npos);
    // The listing asked its version, then listed; the scan's own probe asked
    // the version once before it.
    CHECK(gemini.runs() ==
          std::vector<std::string>{"--version", "--version", "models list --output-format json"});
    const apogee::backends::RosterCache cache = apogee::backends::load_roster_cache();
    const apogee::backends::ProviderRoster* roster = cache.roster_for("gemini-cli");
    REQUIRE(roster != nullptr);
    CHECK(roster_ids(*roster) == std::vector<std::string>{"gemini-2.5-pro", "gemini-2.5-flash"});
    CHECK((roster->fetched_at == before || roster->fetched_at == today()));
    // What every reader reads: the fetched ids, then the aliases.
    const apogee::backends::RosterCache known = apogee::backends::known_rosters();
    CHECK(roster_ids(*known.roster_for("gemini-cli")) ==
          std::vector<std::string>{"gemini-2.5-pro", "gemini-2.5-flash", "pro", "flash",
                                   "flash-lite"});

    // The same fetch through the JSON face, a line in `rosters`.
    std::string json;
    REQUIRE(home.run({"providers", "scan", "--refresh", "--output-format", "json"}, &json, &err) ==
            0);
    CHECK(nlohmann::json::parse(json)["rosters"] ==
          nlohmann::json::array({"fetched gemini-cli's models: 2 on the roster"}));
}

TEST_CASE(
    "providers scan --refresh asks an older Gemini CLI its version only, and its aliases "
    "stand",
    "[providers][refresh][gemini][M63]") {
    if (!posix_children()) {
        SKIP("the fake gemini is a POSIX script, and this platform runs none");
    }
    for (const char* version : {"0.46.0", "0.69.0", "gemini 0.x"}) {
        INFO(version);
        const apogee::testing::CliHome home{kGeminiConfig};
        const FakeGemini gemini{version, kGeminiListing};
        std::string out;
        std::string err;
        REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
        INFO(out);
        const std::string line = "could not fetch gemini-cli's models: gem: this Gemini CLI ";
        CHECK(out.find(line) != std::string::npos);
        CHECK(out.find("lists no models before 0.70.0 -- its aliases stand\n") !=
              std::string::npos);
        // Never `models`: the version decided first.
        for (const std::string& run : gemini.runs()) {
            CHECK(run == "--version");
        }
        CHECK(apogee::backends::load_roster_cache().roster_for("gemini-cli") == nullptr);
        const apogee::backends::RosterCache known = apogee::backends::known_rosters();
        CHECK(roster_ids(*known.roster_for("gemini-cli")) ==
              std::vector<std::string>{"pro", "flash", "flash-lite"});
    }
    const apogee::testing::CliHome home{kGeminiConfig};
    const FakeGemini old{"0.46.0", kGeminiListing};
    std::string out;
    std::string err;
    REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
    CHECK(out.find("\ncould not fetch gemini-cli's models: gem: this Gemini CLI is 0.46.0, which "
                   "lists no models before 0.70.0 -- its aliases stand\n") != std::string::npos);
}

TEST_CASE("a Gemini listing that fails caches nothing, and a roster fetched earlier stands",
          "[providers][refresh][gemini][M63]") {
    if (!posix_children()) {
        SKIP("the fake gemini is a POSIX script, and this platform runs none");
    }
    const apogee::testing::CliHome home{kGeminiConfig};
    apogee::backends::RosterCache earlier;
    earlier.rosters["gemini-cli"] =
        apogee::backends::ProviderRoster{{{"gemini-2.0-flash", "Gemini 2.0 Flash"}}, "2026-11-01"};
    REQUIRE(apogee::backends::save_roster_cache(earlier).empty());
    const auto kept = [] {
        const apogee::backends::RosterCache cache = apogee::backends::load_roster_cache();
        const apogee::backends::ProviderRoster* roster = cache.roster_for("gemini-cli");
        return roster != nullptr && roster->fetched_at == "2026-11-01" &&
               roster_ids(*roster) == std::vector<std::string>{"gemini-2.0-flash"};
    };
    SECTION("a shape it cannot read") {
        const FakeGemini gemini{"0.70.0", R"([{"modelId": "gemini-2.5-pro"}, {"id": "x"}])"};
        std::string out;
        std::string err;
        REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
        CHECK(out.find("could not fetch gemini-cli's models: gem: 'gemini models list' printed no "
                       "list Apogee can read -- the CLI's output may have changed shape -- the "
                       "roster from 2026-11-01 stands\n") != std::string::npos);
        CHECK(kept());
    }
    SECTION("a non-zero exit") {
        const FakeGemini gemini{"0.71.1", kGeminiListing, 41};
        std::string out;
        std::string err;
        REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
        CHECK(out.find("could not fetch gemini-cli's models: gem: 'gemini models list' exited "
                       "with status 41") != std::string::npos);
        CHECK(out.find("-- the roster from 2026-11-01 stands\n") != std::string::npos);
        CHECK(kept());
    }
    SECTION("an older CLI") {
        const FakeGemini gemini{"0.46.0", kGeminiListing};
        std::string out;
        std::string err;
        REQUIRE(home.run({"providers", "scan", "--refresh"}, &out, &err) == 0);
        CHECK(out.find("-- its aliases stand -- the roster from 2026-11-01 stands\n") !=
              std::string::npos);
        CHECK(kept());
    }
}

TEST_CASE("providers register brings a Gemini CLI's own list, as a scan's registration does",
          "[providers][register][gemini][M63]") {
    if (!posix_children()) {
        SKIP("the fake gemini is a POSIX script, and this platform runs none");
    }
    const apogee::testing::CliHome home{kConfig};
    store_scan();
    const FakeGemini gemini{"0.71.1", kGeminiListing};
    std::string out;
    std::string err;
    REQUIRE(home.run({"providers", "register", "gemini", "--output-format", "json"}, &out, &err) ==
            0);
    CHECK(nlohmann::json::parse(out)["rosters"] ==
          nlohmann::json::array({"fetched gemini-cli's models: 2 on the roster"}));
    // Registered over the last scan: the listing's two runs, no probe.
    CHECK(gemini.runs() ==
          std::vector<std::string>{"--version", "models list --output-format json"});
    REQUIRE(apogee::backends::load_roster_cache().roster_for("gemini-cli") != nullptr);
}
