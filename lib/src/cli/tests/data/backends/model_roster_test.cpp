#include "backends/model_roster.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <regex>
#include <string>
#include <vector>

#include "contracts/layout.h"
#include "support/env_guard.h"

namespace {

using apogee::backends::load_roster_cache;
using apogee::backends::ProviderRoster;
using apogee::backends::RosterCache;
using apogee::backends::RosterModel;
using apogee::backends::save_roster_cache;

/// A home of this test's own, so the cache file lands nowhere real.
struct RosterHome {
    apogee::testing::TempDir dir{"roster-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", dir.path().string()};
};

[[nodiscard]] std::vector<std::string> ids_of(const ProviderRoster& roster) {
    std::vector<std::string> ids;
    for (const RosterModel& model : roster.models) {
        ids.push_back(model.id);
    }
    return ids;
}

/// The ids of `roster`'s rows carried in the binary.
[[nodiscard]] std::vector<std::string> carried_of(const ProviderRoster& roster) {
    std::vector<std::string> ids;
    for (const RosterModel& model : roster.models) {
        if (model.built_in) {
            ids.push_back(model.id);
        }
    }
    return ids;
}

}  // namespace

TEST_CASE("the roster cache round-trips, and anything unreadable is empty", "[backends][roster]") {
    RosterHome home;

    // Absent: empty, never a throw.
    CHECK(load_roster_cache().rosters.empty());

    RosterCache cache;
    cache.rosters["anthropic"] =
        ProviderRoster{{RosterModel{"claude-opus-5-5", "Claude Opus 5.5"},
                        RosterModel{"claude-sonnet-5-5", "Claude Sonnet 5.5"}},
                       "2026-10-08"};
    REQUIRE(save_roster_cache(cache).empty());

    const RosterCache read = load_roster_cache();
    REQUIRE(read.rosters.size() == 1);
    const ProviderRoster* roster = read.roster_for("anthropic");
    REQUIRE(roster != nullptr);
    CHECK(roster->fetched_at == "2026-10-08");
    REQUIRE(roster->models.size() == 2);
    CHECK(roster->models[0].id == "claude-opus-5-5");
    CHECK(read.roster_for("openai") == nullptr);

    // Disposable: truncated, not JSON, or another schema each read as empty.
    const std::filesystem::path path = apogee::harness::roster_cache_path();
    for (const std::string& bytes :
         {std::string{"{\"schema\":1,\"rosters\""}, std::string{"not json"},
          std::string{"{\"schema\":99,\"rosters\":{}}"}}) {
        std::ofstream{path, std::ios::binary} << bytes;
        CHECK(load_roster_cache().rosters.empty());
    }
}

TEST_CASE("the CLIs that print no list are read from the binary, never saved, and a fetch wins",
          "[backends][roster][aliases]") {
    // 35: Claude Code's list is Anthropic's published ids, the Gemini CLI's
    // its own aliases -- read beside the cache, never written into it.
    const RosterHome home;
    const RosterCache known = apogee::backends::known_rosters();
    const ProviderRoster* claude = known.roster_for("claude-cli");
    REQUIRE(claude != nullptr);
    CHECK(claude->built_in);
    // The day it was last checked against Anthropic's list (ADR 0009).
    CHECK(std::regex_match(claude->fetched_at, std::regex{"20[0-9]{2}-[01][0-9]-[0-3][0-9]"}));
    std::vector<std::string> ids;
    for (const RosterModel& model : claude->models) {
        ids.push_back(model.id);
    }
    for (const char* id :
         {"claude-fable-5-2", "claude-fable-5-1", "claude-opus-5-5", "claude-sonnet-5-5",
          "claude-haiku-5-5", "claude-fable-5", "claude-opus-5"}) {
        CHECK(std::find(ids.begin(), ids.end(), id) != ids.end());
    }
    // Deprecated 2026-11-23, left with v0.2.2 by the user's call: no new
    // choice lands on a model that retires 2027-01-22.
    CHECK(std::find(ids.begin(), ids.end(), "claude-opus-4-5") == ids.end());
    CHECK(claude->models.front().name == "Claude Fable 5.2");
    const ProviderRoster* gemini = known.roster_for("gemini-cli");
    REQUIRE(gemini != nullptr);
    CHECK(gemini->models.size() == 3);
    CHECK(std::regex_match(gemini->fetched_at, std::regex{"20[0-9]{2}-[01][0-9]-[0-3][0-9]"}));
    CHECK(known.roster_for("codex-cli") == nullptr);  // Codex lists its own, live

    // A fetch saved beside them keeps them out of the file.
    RosterCache fetched = known;
    fetched.rosters["codex-cli"] =
        ProviderRoster{{RosterModel{"gpt-5.5", "GPT-5.5"}}, "2026-10-10"};
    REQUIRE(save_roster_cache(fetched).empty());
    const RosterCache on_disk = load_roster_cache();
    CHECK(on_disk.rosters.size() == 1);
    CHECK(on_disk.roster_for("codex-cli") != nullptr);
    CHECK(apogee::backends::known_rosters().rosters.size() == 3);

    // A roster fetched for a type wins over the binary's.
    RosterCache grown = on_disk;
    grown.rosters["claude-cli"] =
        ProviderRoster{{RosterModel{"claude-next", "Next"}}, "2026-12-01"};
    REQUIRE(save_roster_cache(grown).empty());
    const RosterCache after = apogee::backends::known_rosters();
    const ProviderRoster* live = after.roster_for("claude-cli");
    REQUIRE(live != nullptr);
    CHECK_FALSE(live->built_in);
    CHECK(live->models.size() == 1);
}

// --- M63: the Gemini CLI lists its own models, and keeps its aliases ----------

TEST_CASE(
    "a fetched Gemini roster keeps the CLI's aliases after its ids, each row said as what it is",
    "[backends][roster][aliases][M63]") {
    const RosterHome home;
    const std::string reviewed =
        apogee::backends::built_in_rosters().roster_for("gemini-cli")->fetched_at;

    // No fetch yet: the aliases are the whole list, as an older CLI's is.
    {
        const RosterCache known = apogee::backends::known_rosters();
        const ProviderRoster* gemini = known.roster_for("gemini-cli");
        REQUIRE(gemini != nullptr);
        CHECK(gemini->built_in);
        CHECK(ids_of(*gemini) == std::vector<std::string>{"pro", "flash", "flash-lite"});
        CHECK(carried_of(*gemini) == ids_of(*gemini));
        CHECK(gemini->date_of(gemini->models.front()) == reviewed);
    }

    // A fetch: its ids first, as the CLI listed them, then each alias it
    // does not list -- `flash`, listed here, is the fetch's row, never twice.
    RosterCache fetched;
    fetched.rosters["gemini-cli"] = ProviderRoster{
        {RosterModel{"gemini-2.5-pro", "Gemini 2.5 Pro"}, RosterModel{"flash", "Flash, as listed"},
         RosterModel{"gemini-2.5-flash", "Gemini 2.5 Flash"}},
        "2026-12-01"};
    REQUIRE(save_roster_cache(fetched).empty());
    const RosterCache known = apogee::backends::known_rosters();
    const ProviderRoster* gemini = known.roster_for("gemini-cli");
    REQUIRE(gemini != nullptr);
    CHECK_FALSE(gemini->built_in);
    CHECK(gemini->fetched_at == "2026-12-01");
    CHECK(ids_of(*gemini) == std::vector<std::string>{"gemini-2.5-pro", "flash", "gemini-2.5-flash",
                                                      "pro", "flash-lite"});
    CHECK(carried_of(*gemini) == std::vector<std::string>{"pro", "flash-lite"});
    // Each row's own date: a fetched id its fetch, a carried alias its review.
    CHECK(gemini->date_of(gemini->models[0]) == "2026-12-01");
    CHECK(gemini->models[1].name == "Flash, as listed");
    CHECK(gemini->date_of(gemini->models[1]) == "2026-12-01");
    CHECK(gemini->date_of(gemini->models[3]) == reviewed);
    CHECK(gemini->models[3].name == "Gemini CLI's pro alias");

    // Saved, the merge writes only the fetched ids: schema 1, `id` and
    // `name` per row, no flag of its own.
    REQUIRE(save_roster_cache(known).empty());
    std::ifstream in{apogee::harness::roster_cache_path(), std::ios::binary};
    const nlohmann::json file = nlohmann::json::parse(in);
    CHECK(file["schema"] == 1);
    CHECK(file["rosters"].size() == 1);
    const nlohmann::json& rows = file["rosters"]["gemini-cli"]["models"];
    REQUIRE(rows.size() == 3);
    for (const nlohmann::json& row : rows) {
        CHECK(row.size() == 2);
        CHECK(row.contains("id"));
        CHECK(row.contains("name"));
    }
    CHECK(rows[2]["id"] == "gemini-2.5-flash");
    const RosterCache read = load_roster_cache();
    CHECK(read.rosters.size() == 1);
    REQUIRE(read.roster_for("gemini-cli") != nullptr);
    CHECK(*read.roster_for("gemini-cli") == *fetched.roster_for("gemini-cli"));
}

TEST_CASE(
    "Claude Code's carried list is untouched by another type's fetch, and its own replaces it",
    "[backends][roster][aliases][M63]") {
    const RosterHome home;
    const ProviderRoster carried = *apogee::backends::built_in_rosters().roster_for("claude-cli");
    RosterCache fetched;
    fetched.rosters["gemini-cli"] =
        ProviderRoster{{RosterModel{"gemini-2.5-pro", "Gemini 2.5 Pro"}}, "2026-12-01"};
    REQUIRE(save_roster_cache(fetched).empty());
    const RosterCache beside = apogee::backends::known_rosters();
    REQUIRE(beside.roster_for("claude-cli") != nullptr);
    CHECK(*beside.roster_for("claude-cli") == carried);
    CHECK(carried_of(carried) == ids_of(carried));

    // A fetch of Claude Code's own replaces its list whole: no carried row is
    // kept beside it, as before.
    fetched.rosters["claude-cli"] =
        ProviderRoster{{RosterModel{"claude-next", "Next"}}, "2026-12-01"};
    REQUIRE(save_roster_cache(fetched).empty());
    const RosterCache replaced = apogee::backends::known_rosters();
    REQUIRE(replaced.roster_for("claude-cli") != nullptr);
    CHECK(ids_of(*replaced.roster_for("claude-cli")) == std::vector<std::string>{"claude-next"});
    CHECK(carried_of(*replaced.roster_for("claude-cli")).empty());
}
