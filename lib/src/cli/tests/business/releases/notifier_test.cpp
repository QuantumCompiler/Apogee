#include "releases/notifier.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "support/env_guard.h"

/// The update notifier's rules (64a): every gate a plain fact, any one
/// closed keeping it silent and offline; at most one lookup in 24 hours over
/// a fake clock; the skip-list and machine mode; the variable that turns it
/// off; and the one line it says.
namespace {

using apogee::releases::CheckRecord;
using apogee::releases::NoticeFacts;
using std::chrono::hours;
using std::chrono::system_clock;

[[nodiscard]] NoticeFacts open_gates() {
    return {.release_channel = true,
            .release_binary = true,
            .terminal = true,
            .opted_out = false,
            .skipped_command = false,
            .cache_present = true};
}

}  // namespace

TEST_CASE("the notifier looks only when every gate is open", "[releases][notifier][64a]") {
    CHECK(apogee::releases::notice_allowed(open_gates()));
    NoticeFacts facts = open_gates();
    facts.release_channel = false;  // a dev or test build
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    facts = open_gates();
    facts.release_binary = false;  // a test binary, whatever its channel
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    facts = open_gates();
    facts.terminal = false;  // a pipe, a script, a driver
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    facts = open_gates();
    facts.opted_out = true;
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    facts = open_gates();
    facts.skipped_command = true;
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
    facts = open_gates();
    facts.cache_present = false;  // no install here: nothing made for it
    CHECK_FALSE(apogee::releases::notice_allowed(facts));
}

TEST_CASE("one lookup in 24 hours, over a fake clock", "[releases][notifier][64a]") {
    const system_clock::time_point now{std::chrono::seconds{1764000000}};
    CHECK(apogee::releases::check_due(std::nullopt, now));
    const CheckRecord record{.checked = now, .latest = "0.2.2"};
    CHECK_FALSE(apogee::releases::check_due(record, now));
    CHECK_FALSE(apogee::releases::check_due(record, now + hours{23}));
    CHECK(apogee::releases::check_due(record, now + hours{24}));
    CHECK(apogee::releases::check_due(record, now + hours{24 * 9}));
    // A record from the future (a clock set back) is never trusted to wait.
    CHECK(apogee::releases::check_due(record, now - hours{1}));
}

TEST_CASE("the record of the last check round-trips, and a broken one reads as none",
          "[releases][notifier][64a]") {
    const apogee::testing::TempDir dir{"notifier-" + std::to_string(std::random_device{}())};
    const std::filesystem::path path = dir.path() / "update-check.json";
    CHECK_FALSE(apogee::releases::read_check_record(path).has_value());

    const system_clock::time_point when{std::chrono::seconds{1764000000}};
    REQUIRE(apogee::releases::write_check_record(path, {.checked = when, .latest = "0.2.2"}));
    const auto read = apogee::releases::read_check_record(path);
    REQUIRE(read.has_value());
    CHECK(read->checked == when);
    CHECK(read->latest == "0.2.2");

    std::ofstream{path, std::ios::binary | std::ios::trunc} << "{not json";
    CHECK_FALSE(apogee::releases::read_check_record(path).has_value());
    std::ofstream{path, std::ios::binary | std::ios::trunc} << R"({"latest":"0.2.2"})";
    CHECK_FALSE(apogee::releases::read_check_record(path).has_value());
}

TEST_CASE("APOGEE_NO_UPDATE_CHECK turns it off unless empty, 0 or false",
          "[releases][notifier][64a]") {
    using apogee::releases::opts_out;
    CHECK_FALSE(opts_out(std::nullopt));
    CHECK_FALSE(opts_out(""));
    CHECK_FALSE(opts_out("0"));
    CHECK_FALSE(opts_out("false"));
    CHECK(opts_out("1"));
    CHECK(opts_out("yes"));
    CHECK(opts_out("true"));
}

TEST_CASE("the skip-list and machine mode keep it silent", "[releases][notifier][64a]") {
    using apogee::releases::skipped_run;
    for (const std::vector<std::string>& path :
         std::vector<std::vector<std::string>>{{"update"},
                                               {"version"},
                                               {"serve"},
                                               {"mcp", "serve"},
                                               {"__mcp-tools"},
                                               {"acp"},
                                               {"acp", "registration"},
                                               {"uninstall"},
                                               {"__complete"},
                                               {"__machine-schema"},
                                               {"__quantize"},
                                               {}}) {
        const std::string named = path.empty() ? std::string{"(no command)"} : path.front();
        INFO(named);
        CHECK(skipped_run(path, path));
    }
    CHECK_FALSE(skipped_run({"models", "list"}, {"models", "list"}));
    CHECK_FALSE(skipped_run({"mcp", "list"}, {"mcp", "list"}));
    CHECK_FALSE(skipped_run({"check"}, {"check", "--output-format", "text"}));
    CHECK(skipped_run({"check"}, {"check", "--output-format", "json"}));
    CHECK(skipped_run({"check"}, {"check", "--output-format=json"}));
    CHECK(skipped_run({"chat"},
                      {"chat", "--output-format", "stream-json", "--input-format", "stream-json"}));
    CHECK(skipped_run({"chat"}, {"chat", "--input-format", "stream-json"}));
}

TEST_CASE("the one line names the release and the command, only when it is newer",
          "[releases][notifier][64a]") {
    using apogee::releases::notice_line;
    CHECK(notice_line("0.2.1", "0.2.2", "apogee update") ==
          "0.2.2 is out (0.2.1 is installed) -- run: apogee update");
    CHECK(notice_line("0.2.2", "0.2.2", "apogee update").empty());
    CHECK(notice_line("0.2.3", "0.2.2", "apogee update").empty());
    CHECK(notice_line("0.2.1", "", "apogee update").empty());
    CHECK(notice_line("0.2.1", "nightly", "apogee update").empty());
}
