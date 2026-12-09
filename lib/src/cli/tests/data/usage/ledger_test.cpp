#include "usage/ledger.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "contracts/layout.h"
#include "support/env_guard.h"

/// The usage ledger (63c): one private month file per local calendar month,
/// a row per (day, person, credential, backend), counts merged under the
/// month's lock, 13 months kept, a month that does not parse never
/// overwritten and read as a failure a limit can see.
namespace {

using apogee::testing::TempDir;
namespace usage = apogee::usage;

/// Local noon on `year-month-day`: a calendar day whatever the zone.
std::chrono::system_clock::time_point local_noon(int year, int month, int day) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = 12;
    parts.tm_isdst = -1;
    return std::chrono::system_clock::from_time_t(std::mktime(&parts));
}

usage::UsageRow row(std::string person, std::string backend, usage::UsageCounts counts) {
    usage::UsageRow out;
    out.person = std::move(person);
    out.credential = "bobphone";
    out.credential_kind = "device";
    out.backend = std::move(backend);
    out.metered = true;
    out.counts = counts;
    return out;
}

}  // namespace

TEST_CASE("usage::period_of: a day, a week from Monday, a month, on the local calendar",
          "[usage][ledger]") {
    // 2026-12-06 is a Sunday: its week began Monday 2026-11-30.
    const auto sunday = local_noon(2026, 12, 6);
    const usage::Period day = usage::period_of("day", sunday);
    CHECK(day.start == "2026-12-06");
    CHECK(day.end == "2026-12-07");
    const usage::Period week = usage::period_of("week", sunday);
    CHECK(week.start == "2026-11-30");
    CHECK(week.end == "2026-12-07");
    const usage::Period month = usage::period_of("month", sunday);
    CHECK(month.start == "2026-12-01");
    CHECK(month.end == "2027-01-01");
    CHECK(month.resets > sunday);
    CHECK(usage::is_period("week"));
    CHECK_FALSE(usage::is_period("year"));
    CHECK(usage::add_days("2026-12-31", 1) == "2027-01-01");
    CHECK(usage::is_day("2026-02-28"));
    CHECK_FALSE(usage::is_day("2026-13-01"));
}

TEST_CASE("usage::Ledger merges a row's counts and reads a half-open day range",
          "[usage][ledger]") {
    const TempDir dir{"usage-ledger-" + std::to_string(std::random_device{}())};
    auto now = local_noon(2026, 12, 6);
    usage::Ledger ledger{dir.path() / "usage", [&now] { return now; }};

    std::string error;
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1, .prompt_tokens = 100}), &error));
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1, .completion_tokens = 300}), &error));
    REQUIRE(ledger.add(row("p_1", "mock", {.requests = 1}), &error));
    now = local_noon(2026, 12, 7);
    REQUIRE(ledger.add(row("p_1", "household", {.refusals = 1}), &error));

    const usage::UsageRead first = ledger.read("2026-12-06", "2026-12-07");
    REQUIRE(first.ok);
    REQUIRE(first.rows.size() == 2);
    const auto household = std::ranges::find_if(
        first.rows, [](const usage::UsageRow& r) { return r.backend == "household"; });
    REQUIRE(household != first.rows.end());
    CHECK(household->counts.calls == 2);
    CHECK(household->counts.tokens() == 400);
    CHECK(household->day == "2026-12-06");
    CHECK_FALSE(household->last_used.empty());

    const usage::UsageRead both = ledger.read("2026-12-06", "2026-12-08");
    CHECK(both.rows.size() == 3);
    CHECK(ledger.earliest_day() == std::optional<std::string>{"2026-12-06"});

    // Private: the month 0600, the folder 0700 -- where the platform has those modes.
    if (apogee::harness::supports_private_modes()) {
        const auto file = std::filesystem::status(ledger.month_path("2026-12")).permissions();
        CHECK((file & std::filesystem::perms::group_all) == std::filesystem::perms::none);
        CHECK((file & std::filesystem::perms::others_all) == std::filesystem::perms::none);
        const auto folder = std::filesystem::status(dir.path() / "usage").permissions();
        CHECK((folder & std::filesystem::perms::others_all) == std::filesystem::perms::none);
    }
}

TEST_CASE("usage::Ledger never overwrites a month that does not parse, and says it failed",
          "[usage][ledger]") {
    const TempDir dir{"usage-corrupt-" + std::to_string(std::random_device{}())};
    const auto now = local_noon(2026, 12, 6);
    usage::Ledger ledger{dir.path(), [now] { return now; }};
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1})));
    {
        std::ofstream out{ledger.month_path("2026-12"), std::ios::trunc};
        out << "{ not json";
    }
    std::string error;
    CHECK_FALSE(ledger.add(row("p_1", "household", {.calls = 1}), &error));
    CHECK_FALSE(error.empty());
    std::ifstream in{ledger.month_path("2026-12")};
    const std::string kept{std::istreambuf_iterator<char>{in}, {}};
    CHECK(kept == "{ not json");
    const usage::UsageRead read = ledger.read("2026-12-01", "2027-01-01");
    CHECK_FALSE(read.ok);
    CHECK_FALSE(read.warnings.empty());
}

TEST_CASE("usage::Ledger keeps 13 months: a new month's first write removes older files",
          "[usage][ledger]") {
    const TempDir dir{"usage-prune-" + std::to_string(std::random_device{}())};
    auto now = local_noon(2025, 11, 15);
    usage::Ledger ledger{dir.path(), [&now] { return now; }};
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1})));
    now = local_noon(2025, 12, 15);
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1})));
    std::ofstream{dir.path() / "notes.txt"} << "not the ledger's";
    now = local_noon(2026, 12, 6);
    REQUIRE(ledger.add(row("p_1", "household", {.calls = 1})));
    CHECK_FALSE(std::filesystem::exists(ledger.month_path("2025-11")));
    CHECK(std::filesystem::exists(ledger.month_path("2025-12")));
    CHECK(std::filesystem::exists(dir.path() / "notes.txt"));
}

TEST_CASE("usage::Ledger holds names and counts: no field for anything else", "[usage][ledger]") {
    const TempDir dir{"usage-names-" + std::to_string(std::random_device{}())};
    const auto now = local_noon(2026, 12, 6);
    usage::Ledger ledger{dir.path(), [now] { return now; }};
    usage::UsageRow wide = row(std::string(400, 'x'), "household", {.calls = 1});
    REQUIRE(ledger.add(wide));
    const usage::UsageRead read = ledger.read("2026-12-06", "2026-12-07");
    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows.front().person.size() == 256);
    std::ifstream in{ledger.month_path("2026-12")};
    const std::string text{std::istreambuf_iterator<char>{in}, {}};
    CHECK(text.find("prompt\"") == std::string::npos);
    CHECK(text.find("api_key") == std::string::npos);
}
