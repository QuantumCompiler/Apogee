#include "cli/audit_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "audit/audit.h"
#include "contracts/layout.h"
#include "platform/platform.h"
#include "support/cli_home.h"

/// `apogee audit list` (62f), the real command tree in process: what the
/// CLI's own acts write (a config change as the local user, by the command's
/// words), every filter, the text and the JSON, an empty log, a duration
/// back from now, and a bad filter word refused by name.
namespace {

using apogee::testing::CliHome;
using Clock = std::chrono::system_clock;

constexpr const char* kConfig = "backends:\n  local:\n    type: mock\n";

/// One entry line, as the recorder writes it.
std::string line(Clock::time_point when, const nlohmann::json& actor, std::string door,
                 std::string action, std::vector<std::string> target, std::string outcome) {
    nlohmann::json entry{{"v", 1},
                         {"time", apogee::audit::entry_time(when)},
                         {"actor", actor},
                         {"door", std::move(door)},
                         {"action", std::move(action)},
                         {"target", std::move(target)},
                         {"outcome", std::move(outcome)}};
    return entry.dump() + "\n";
}

void append(const std::filesystem::path& dir, Clock::time_point when, const std::string& text) {
    std::filesystem::create_directories(dir);
    std::ofstream out{dir / apogee::audit::day_file_name(apogee::audit::utc_day(when)),
                      std::ios::binary | std::ios::app};
    out << text;
}

/// A log of four acts over ten days: two today, one three days back, one
/// ten days back.
void seed(const std::filesystem::path& dir, Clock::time_point now) {
    using std::chrono::hours;
    append(dir, now - hours{240},
           line(now - hours{240}, {{"kind", "local"}, {"user", "taylor"}, {"via", "terminal"}},
                "cli", "config set", {"audit.keep_days"}, "ok"));
    append(dir, now - hours{72},
           line(now - hours{72}, {{"kind", "device"}, {"name", "phone"}, {"peer", "10.0.0.2"}},
                "inference", "POST /v1/chat/completions", {}, "ok"));
    append(dir, now - hours{1},
           line(now - hours{1}, {{"kind", "unknown"}, {"peer", "10.0.0.8"}}, "admin",
                "PUT /v1/admin/permissions/{id}", {"write_file"}, "refused"));
    append(dir, now - std::chrono::minutes{5},
           line(now - std::chrono::minutes{5}, {{"kind", "admin"}, {"peer", "127.0.0.1"}}, "admin",
                "PUT /v1/admin/permissions/{id}", {"write_file", "permissions.write_file"}, "ok"));
}

nlohmann::json listed(const CliHome& home, std::vector<std::string> args) {
    args.insert(args.begin(), {"audit", "list"});
    args.insert(args.end(), {"--output-format", "json"});
    std::string out;
    std::string err;
    INFO(err);
    REQUIRE(home.run(args, &out, &err) == 0);
    return nlohmann::json::parse(out);
}

std::size_t count(const CliHome& home, std::vector<std::string> args) {
    return listed(home, std::move(args)).at("entries").size();
}

}  // namespace

TEST_CASE("audit list reads every filter, newest first, as JSON and as text",
          "[commands][audit][62f]") {
    const CliHome home{kConfig};
    const std::filesystem::path dir = home.home() / "audit";
    seed(dir, Clock::now());

    const nlohmann::json all = listed(home, {});
    CHECK(all.at("object") == "audit");
    CHECK(all.at("keep_days") == 90);
    REQUIRE(all.at("entries").size() == 4);
    CHECK(all.at("entries").at(0).at("actor").at("kind") == "admin");
    CHECK(all.at("entries").at(3).at("actor").at("kind") == "local");
    CHECK(all.at("oldest").is_string());
    CHECK(all.at("newest").is_string());

    CHECK(count(home, {"--since", "7d"}) == 3);
    CHECK(count(home, {"--since", "2h"}) == 2);
    CHECK(count(home, {"--until", "2h"}) == 2);
    CHECK(count(home, {"--actor", "device"}) == 1);
    CHECK(count(home, {"--actor", "device:phone"}) == 1);
    CHECK(count(home, {"--actor", "device:tablet"}) == 0);
    CHECK(count(home, {"--door", "admin"}) == 2);
    CHECK(count(home, {"--action", "PUT /v1/admin"}) == 2);
    CHECK(count(home, {"--action", "config"}) == 1);
    CHECK(count(home, {"--target", "write_file"}) == 2);
    CHECK(count(home, {"--target", "permissions.write_file"}) == 1);
    CHECK(count(home, {"--outcome", "refused"}) == 1);
    CHECK(count(home, {"--door", "admin", "--outcome", "ok"}) == 1);
    const nlohmann::json cut = listed(home, {"--limit", "1"});
    CHECK(cut.at("entries").size() == 1);
    CHECK(cut.at("truncated") == true);

    std::string text;
    std::string err;
    REQUIRE(home.run({"audit", "list"}, &text, &err) == 0);
    std::istringstream lines{text};
    std::vector<std::string> rows;
    for (std::string row; std::getline(lines, row);) {
        rows.push_back(row);
    }
    REQUIRE(rows.size() == 4);
    CHECK(rows.at(0).find("admin @127.0.0.1  admin  PUT /v1/admin/permissions/{id}  "
                          "write_file,permissions.write_file  ok") != std::string::npos);
    CHECK(rows.at(1).find("unknown @10.0.0.8") != std::string::npos);
    CHECK(rows.at(1).find("refused") != std::string::npos);
    CHECK(rows.at(3).find("local:taylor (terminal)  cli  config set  audit.keep_days") !=
          std::string::npos);
}

TEST_CASE("audit list on an empty log says so; a bad filter word is refused by name",
          "[commands][audit][62f]") {
    const CliHome home{kConfig};
    std::string out;
    std::string err;
    REQUIRE(home.run({"audit", "list"}, &out, &err) == 0);
    CHECK(out == "no audit entries match\n");
    const nlohmann::json empty = listed(home, {});
    CHECK(empty.at("entries").empty());
    CHECK(empty.at("oldest").is_null());
    CHECK(empty.at("newest").is_null());

    out.clear();
    err.clear();
    CHECK(home.run({"audit", "list", "--since", "yesterday"}, &out, &err) != 0);
    INFO(err);
    CHECK(err.find("since: 'yesterday' is not a date") != std::string::npos);
    err.clear();
    CHECK(home.run({"audit", "list", "--limit", "0"}, &out, &err) != 0);
    CHECK(err.find("limit") != std::string::npos);
    err.clear();
    // The closed sets are CLI11's, named with their words.
    CHECK(home.run({"audit", "list", "--outcome", "sometimes"}, &out, &err) != 0);
    CHECK(home.run({"audit", "list", "--door", "window"}, &out, &err) != 0);
}

TEST_CASE("the CLI's own config change is recorded as the local user, by its words",
          "[commands][audit][62f]") {
    const CliHome home{kConfig};
    std::string out;
    std::string err;
    REQUIRE(home.run({"config", "set", "audit.keep_days", "30"}, &out, &err) == 0);
    // A no-op edit is no act.
    REQUIRE(home.run({"config", "set", "audit.keep_days", "30"}, &out, &err) == 0);
    // A refused edit is recorded refused, the file unchanged.
    CHECK(home.run({"config", "set", "audit.keep_days", "0"}, &out, &err) != 0);

    const nlohmann::json document = listed(home, {"--action", "config set"});
    CHECK(document.at("keep_days") == 30);
    REQUIRE(document.at("entries").size() == 2);
    const nlohmann::json& refused = document.at("entries").at(0);
    INFO(refused.dump());
    CHECK(refused.at("outcome") == "refused");
    const nlohmann::json& set = document.at("entries").at(1);
    CHECK(set.at("actor").at("kind") == "local");
    CHECK(set.at("actor").at("user") == apogee::platform::current_user().name);
    // The suite runs with stdin empty and stdout captured: a pipe.
    CHECK(set.at("actor").at("via") == "pipe");
    CHECK(set.at("door") == "cli");
    CHECK(set.at("action") == "config set");
    CHECK(set.at("target") == nlohmann::json::array({"audit.keep_days"}));
    CHECK(set.at("detail") == nlohmann::json{{"keep_days", "30"}});
    CHECK(set.at("outcome") == "ok");

    // Its files are the owner's alone.
    if (apogee::harness::supports_private_modes()) {
        const std::filesystem::path dir = home.home() / "audit";
        CHECK((std::filesystem::status(dir).permissions() & std::filesystem::perms::mask) ==
              std::filesystem::perms::owner_all);
        for (const auto& item : std::filesystem::directory_iterator(dir)) {
            if (item.path().extension() == ".jsonl") {
                CHECK((item.status().permissions() & std::filesystem::perms::mask) ==
                      (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
            }
        }
    }
}

TEST_CASE("run_audit_list: a duration counts back from the now it is given",
          "[commands][audit][62f]") {
    const CliHome home{kConfig};
    const std::filesystem::path dir = home.home() / "audit";
    const Clock::time_point now = Clock::now();
    seed(dir, now);
    std::ostringstream out;
    apogee::audit::FilterWords words;
    words.since = "7d";
    REQUIRE(apogee::commands::run_audit_list(dir, 90, words, apogee::commands::ReadFormat::Json,
                                             now, out) == 0);
    CHECK(nlohmann::json::parse(out.str()).at("entries").size() == 3);
    std::ostringstream later;
    REQUIRE(apogee::commands::run_audit_list(dir, 90, words, apogee::commands::ReadFormat::Json,
                                             now + std::chrono::hours{24 * 5}, later) == 0);
    CHECK(nlohmann::json::parse(later.str()).at("entries").size() == 2);
}

TEST_CASE("chat and complete answer as before with the audit absent, read-only or blocked",
          "[commands][audit][anti-goal][62f]") {
    const CliHome home{"models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n"};
    const std::filesystem::path dir = home.home() / "audit";
    const auto answers = [&home](const std::string& state) {
        INFO(state);
        std::string out;
        std::string err;
        CHECK(home.run({"complete", "hello"}, &out, &err) == 0);
        CHECK(out.find("mock response") != std::string::npos);
        // A config change too: the act lands, whatever becomes of its record.
        CHECK(home.run({"config", "set", "memory.recall", state == "absent" ? "false" : "true"},
                       &out, &err) == 0);
        std::istringstream in{"hi\n"};
        std::streambuf* old = std::cin.rdbuf(in.rdbuf());
        out.clear();
        const int code = home.run({"chat"}, &out, &err);
        std::cin.rdbuf(old);
        std::cin.clear();
        CHECK(code == 0);
        CHECK(out.find("mock response") != std::string::npos);
    };
    std::filesystem::remove_all(dir);
    answers("absent");
    if (apogee::harness::supports_private_modes()) {
        std::filesystem::create_directories(dir);
        std::filesystem::permissions(
            dir, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
            std::filesystem::perm_options::replace);
        answers("read-only");
        std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace);
    }
    std::filesystem::remove_all(dir);
    std::ofstream{dir} << "a file where the directory goes, as a full disk refuses a write\n";
    answers("blocked");
    std::filesystem::remove(dir);
}
