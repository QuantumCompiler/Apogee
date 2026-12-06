#include "audit/audit.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "support/env_guard.h"

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using apogee::audit::AuditEntry;
using Clock = std::chrono::system_clock;

/// A recorder opened on a fresh directory for one case, closed after.
struct OpenRecorder {
    apogee::testing::TempDir root{"audit-" + std::to_string(std::random_device{}())};
    std::filesystem::path dir = root.path() / "audit";
    Clock::time_point now{std::chrono::sys_days{std::chrono::year{2026} / 12 / 5} +
                          std::chrono::hours{10}};
    std::vector<std::string> reports;

    explicit OpenRecorder(int keep = 90) {
        apogee::audit::open(apogee::audit::RecorderOptions{
            .dir = dir,
            .keep_days = keep,
            .clock = [this]() { return now; },
            .report = [this](const std::string& why) { reports.push_back(why); },
        });
    }

    ~OpenRecorder() {
        apogee::audit::close();
        apogee::audit::set_process_scope({});
    }

    OpenRecorder(const OpenRecorder&) = delete;
    OpenRecorder& operator=(const OpenRecorder&) = delete;
    OpenRecorder(OpenRecorder&&) = delete;
    OpenRecorder& operator=(OpenRecorder&&) = delete;
};

std::vector<nlohmann::json> lines_of(const std::filesystem::path& file) {
    std::ifstream in{file};
    std::vector<nlohmann::json> out;
    std::string line;
    while (std::getline(in, line)) {
        out.push_back(nlohmann::json::parse(line));
    }
    return out;
}

AuditEntry cli_entry(std::string action) {
    AuditEntry entry;
    entry.actor = apogee::audit::Actor{.kind = "local", .user = "taylor", .via = "pipe"};
    entry.door = "cli";
    entry.action = std::move(action);
    return entry;
}

}  // namespace

TEST_CASE("an entry is one JSON line of names and outcomes", "[audit][62f]") {
    OpenRecorder recorder;
    AuditEntry entry = cli_entry("config set-permission");
    entry.target = {"permissions.write_file"};
    entry.detail = {{"level", "allow"}};
    apogee::audit::record(entry);

    const std::filesystem::path file = recorder.dir / "audit-2026-12-05.jsonl";
    REQUIRE(std::filesystem::exists(file));
    const std::vector<nlohmann::json> lines = lines_of(file);
    REQUIRE(lines.size() == 1);
    const nlohmann::json& line = lines.front();
    CHECK(line["v"] == 1);
    CHECK(line["time"] == "2026-12-05T10:00:00.000Z");
    CHECK(line["actor"] == nlohmann::json{{"kind", "local"}, {"user", "taylor"}, {"via", "pipe"}});
    CHECK(line["door"] == "cli");
    CHECK(line["action"] == "config set-permission");
    CHECK(line["target"] == nlohmann::json::array({"permissions.write_file"}));
    CHECK(line["detail"] == nlohmann::json{{"level", "allow"}});
    CHECK(line["outcome"] == "ok");
    CHECK_FALSE(line.contains("status"));
    CHECK_FALSE(line.contains("count"));
}

#if !defined(_WIN32)
TEST_CASE("the directory is 0700 and each day file 0600 after the first write", "[audit][62f]") {
    OpenRecorder recorder;
    apogee::audit::record(cli_entry("config set"));
    using std::filesystem::perms;
    CHECK((std::filesystem::status(recorder.dir).permissions() & perms::all) == perms::owner_all);
    CHECK((std::filesystem::status(recorder.dir / "audit-2026-12-05.jsonl").permissions() &
           perms::all) == (perms::owner_read | perms::owner_write));
}

TEST_CASE("two processes appending a thousand lines each tear none", "[audit][62f]") {
    OpenRecorder recorder;
    apogee::audit::record(cli_entry("start"));
    constexpr int kLines = 1000;
    std::vector<pid_t> children;
    for (int child = 0; child < 2; ++child) {
        const pid_t pid = ::fork();
        REQUIRE(pid >= 0);
        if (pid == 0) {
            for (int i = 0; i < kLines; ++i) {
                AuditEntry entry = cli_entry("child " + std::to_string(child));
                entry.target = {std::string(200, static_cast<char>('a' + child))};
                apogee::audit::record(entry);
            }
            ::_exit(0);
        }
        children.push_back(pid);
    }
    for (const pid_t pid : children) {
        int status = 0;
        REQUIRE(::waitpid(pid, &status, 0) == pid);
        CHECK(WIFEXITED(status));
    }
    std::ifstream in{recorder.dir / "audit-2026-12-05.jsonl"};
    std::string line;
    int parsed = 0;
    int torn = 0;
    while (std::getline(in, line)) {
        const nlohmann::json value = nlohmann::json::parse(line, nullptr, false);
        value.is_discarded() ? ++torn : ++parsed;
    }
    CHECK(torn == 0);
    CHECK(parsed == 1 + (2 * kLines));
}
#endif

TEST_CASE("the first write of a new day prunes the days past keep_days, as an entry",
          "[audit][62f]") {
    OpenRecorder recorder{3};
    std::filesystem::create_directories(recorder.dir);
    for (const char* day : {"2026-11-30", "2026-12-01", "2026-12-02", "2026-12-03"}) {
        std::ofstream{recorder.dir / ("audit-" + std::string{day} + ".jsonl")} << "{}\n";
    }
    apogee::audit::record(cli_entry("config set"));
    // Kept: the 3 days ending today (12-03, 12-04, 12-05); 11-30 to 12-02 go.
    CHECK(apogee::audit::day_files(recorder.dir) ==
          std::vector<std::string>{"2026-12-03", "2026-12-05"});
    const std::vector<nlohmann::json> lines = lines_of(recorder.dir / "audit-2026-12-05.jsonl");
    REQUIRE(lines.size() == 2);
    CHECK(lines[0]["action"] == "audit prune");
    CHECK(lines[0]["target"] == nlohmann::json::array({"2026-11-30", "2026-12-01", "2026-12-02"}));
    CHECK(lines[0]["detail"]["keep_days"] == "3");
    CHECK(lines[1]["action"] == "config set");

    // A second write the same day prunes nothing more.
    apogee::audit::record(cli_entry("config set"));
    CHECK(lines_of(recorder.dir / "audit-2026-12-05.jsonl").size() == 3);

    // The clock rolls over: the next day's first write prunes 12-03.
    recorder.now += std::chrono::hours{24};
    apogee::audit::record(cli_entry("config get"));
    CHECK(apogee::audit::day_files(recorder.dir) ==
          std::vector<std::string>{"2026-12-05", "2026-12-06"});
}

TEST_CASE("a malformed line is skipped and counted, never rewritten", "[audit][62f]") {
    OpenRecorder recorder;
    apogee::audit::record(cli_entry("first"));
    {
        std::ofstream out{recorder.dir / "audit-2026-12-05.jsonl", std::ios::app};
        out << "{not json\n";
    }
    apogee::audit::record(cli_entry("second"));
    const apogee::audit::ReadResult result = apogee::audit::read(recorder.dir, {});
    REQUIRE(result.entries.size() == 2);
    CHECK(result.entries[0]["action"] == "second");  // newest first
    CHECK(result.entries[1]["action"] == "first");
    CHECK(result.skipped == 1);
    std::ifstream in{recorder.dir / "audit-2026-12-05.jsonl"};
    std::stringstream text;
    text << in.rdbuf();
    CHECK(text.str().find("{not json\n") != std::string::npos);
}

TEST_CASE("an oversized or invalid UTF-8 field is mended and bounded", "[audit][62f][utf8]") {
    OpenRecorder recorder;
    AuditEntry entry = cli_entry("devices rename");
    entry.target = {std::string(1000, 'x'), "caf\xC3"};
    entry.actor.name = std::string(300, '\xE2');  // lone lead bytes
    apogee::audit::record(entry);
    const std::vector<nlohmann::json> lines = lines_of(recorder.dir / "audit-2026-12-05.jsonl");
    REQUIRE(lines.size() == 1);
    CHECK(lines[0]["target"][0].get<std::string>().size() == apogee::audit::kFieldBound);
    CHECK(lines[0]["target"][1] == "caf\xEF\xBF\xBD");
    CHECK(lines[0]["actor"]["name"].get<std::string>().size() <= apogee::audit::kFieldBound);
}

TEST_CASE("an unwritable directory never throws, and is reported once", "[audit][62f]") {
    OpenRecorder recorder;
    // A file where the directory should be: nothing can be made there.
    std::filesystem::create_directories(recorder.dir.parent_path());
    std::ofstream{recorder.dir} << "in the way";
    apogee::audit::record(cli_entry("one"));
    apogee::audit::record(cli_entry("two"));
    CHECK(recorder.reports.size() == 1);
    CHECK_FALSE(apogee::audit::last_failure().empty());
}

TEST_CASE("nothing is written with no recorder open", "[audit][62f]") {
    apogee::testing::TempDir root{"audit-closed-" + std::to_string(std::random_device{}())};
    apogee::audit::close();
    apogee::audit::record(cli_entry("config set"));
    CHECK_FALSE(apogee::audit::enabled());
    CHECK(std::filesystem::is_empty(root.path()));
}

TEST_CASE("identical refusals from one peer within a minute are one entry with a count",
          "[audit][62f]") {
    OpenRecorder recorder;
    AuditEntry refused;
    refused.actor = apogee::audit::Actor{.kind = "unknown", .peer = "127.0.0.1"};
    refused.door = "admin";
    refused.action = "GET /v1/admin/config";
    refused.outcome = "refused";
    refused.status = 401;
    refused.reason = "authentication_error";
    for (int i = 0; i < 50; ++i) {
        apogee::audit::record(refused);
    }
    CHECK(lines_of(recorder.dir / "audit-2026-12-05.jsonl").size() == 1);
    // Another peer is its own entry.
    AuditEntry other = refused;
    other.actor.peer = "10.0.0.2";
    apogee::audit::record(other);
    // The window passes: the 49 counted are said as one entry.
    recorder.now += std::chrono::seconds{61};
    apogee::audit::record(refused);
    const std::vector<nlohmann::json> lines = lines_of(recorder.dir / "audit-2026-12-05.jsonl");
    REQUIRE(lines.size() == 4);
    CHECK(lines[2]["count"] == 49);
    CHECK_FALSE(lines[3].contains("count"));
}

TEST_CASE("the scope's actor fills an entry, the innermost first", "[audit][62f]") {
    OpenRecorder recorder;
    apogee::audit::set_process_scope(
        apogee::audit::Scope{.actor = {.kind = "local", .user = "taylor", .via = "terminal"},
                             .door = "cli",
                             .action = "config set"});
    CHECK(apogee::audit::in_scope({}).actor.kind == "local");
    {
        const apogee::audit::ScopedActor scoped{
            apogee::audit::Scope{.actor = {.kind = "admin", .peer = "127.0.0.1"},
                                 .door = "admin",
                                 .action = "PUT /v1/admin/permissions/{tool}"}};
        const AuditEntry entry = apogee::audit::in_scope({});
        CHECK(entry.actor.kind == "admin");
        CHECK(entry.actor.peer == "127.0.0.1");
        CHECK(entry.door == "admin");
    }
    CHECK(apogee::audit::in_scope({}).door == "cli");
}

TEST_CASE("config_key_diff names the changed paths and allow-listed values only", "[audit][62f]") {
    const std::string before = R"({
  "backends": {"mock": {"type": "mock", "api_key": "sk-old"}},
  "models": {"default": "mock"},
  "permissions": {"write_file": "ask"},
  "tools": {"allowed_hosts": ["a.example"]},
  "memory": {"recall": true}
})";
    const std::string after = R"({
  "backends": {"mock": {"type": "mock", "api_key": "sk-new-SECRET"}, "mock2": {"type": "mock"}},
  "models": {"default": "mock2"},
  "permissions": {"write_file": "allow"},
  "tools": {"allowed_hosts": ["a.example", "b.example"]},
  "memory": {"recall": false}
})";
    const apogee::audit::ConfigChange change = apogee::audit::config_key_diff(before, after);
    CHECK(change.paths == std::vector<std::string>{"backends.mock", "backends.mock2",
                                                   "models.default", "permissions.write_file",
                                                   "tools.allowed_hosts", "memory.recall"});
    CHECK(change.detail.at("level") == "allow");
    CHECK(change.detail.at("default") == "mock2");
    CHECK(change.detail.at("added") == "b.example");
    CHECK_FALSE(change.detail.contains("removed"));
    for (const auto& [key, value] : change.detail) {
        CHECK(value.find("sk-") == std::string::npos);
    }
    CHECK_FALSE(change.detail.contains("recall"));
}

TEST_CASE("config_key_diff reads the YAML config too", "[audit][62f]") {
    const apogee::audit::ConfigChange change = apogee::audit::config_key_diff(
        "permissions:\n  run_command: ask\n", "permissions:\n  run_command: deny\n");
    CHECK(change.paths == std::vector<std::string>{"permissions.run_command"});
    CHECK(change.detail.at("level") == "deny");
}

TEST_CASE("a config edit inside an absorbing scope is handed over, not written", "[audit][62f]") {
    OpenRecorder recorder;
    std::vector<AuditEntry> absorbed;
    {
        const apogee::audit::ScopedActor scoped{apogee::audit::Scope{
            .actor = {.kind = "admin", .peer = "127.0.0.1"},
            .door = "admin",
            .action = "PUT /v1/admin/permissions/{tool}",
            .absorb = [&absorbed](const AuditEntry& entry) { absorbed.push_back(entry); }}};
        apogee::audit::record_config_edit(R"({"permissions": {"run_command": "ask"}})",
                                          R"({"permissions": {"run_command": "deny"}})", true, "");
    }
    REQUIRE(absorbed.size() == 1);
    CHECK(absorbed[0].target == std::vector<std::string>{"permissions.run_command"});
    CHECK(absorbed[0].detail.at("level") == "deny");
    CHECK_FALSE(std::filesystem::exists(recorder.dir));
}

TEST_CASE("the read filters by actor, door, action, target, outcome and time", "[audit][62f]") {
    OpenRecorder recorder;
    AuditEntry a = cli_entry("config set-permission");
    a.target = {"permissions.write_file"};
    apogee::audit::record(a);
    recorder.now += std::chrono::hours{2};
    AuditEntry b;
    b.actor = {.kind = "admin", .peer = "127.0.0.1"};
    b.door = "admin";
    b.action = "PUT /v1/admin/permissions/{tool}";
    b.target = {"run_command"};
    b.outcome = "refused";
    apogee::audit::record(b);

    const auto count = [&recorder](const apogee::audit::Filter& filter) {
        return apogee::audit::read(recorder.dir, filter).entries.size();
    };
    CHECK(count({.actor = "local"}) == 1);
    CHECK(count({.actor = "admin"}) == 1);
    CHECK(count({.actor = "device:phone"}) == 0);
    CHECK(count({.door = "admin"}) == 1);
    CHECK(count({.action = "config"}) == 1);
    CHECK(count({.target = "permissions.write_file"}) == 1);
    CHECK(count({.outcome = "refused"}) == 1);
    CHECK(count({.since = recorder.now - std::chrono::hours{1}}) == 1);
    CHECK(count({.until = recorder.now - std::chrono::hours{1}}) == 1);
    const apogee::audit::ReadResult limited = apogee::audit::read(recorder.dir, {.limit = 1});
    CHECK(limited.entries.size() == 1);
    CHECK(limited.truncated);
    CHECK(limited.oldest == "2026-12-05");
}

TEST_CASE("WHEN is a date, a UTC time or a duration back from now", "[audit][62f]") {
    const Clock::time_point now{std::chrono::sys_days{std::chrono::year{2026} / 12 / 5}};
    std::string error;
    CHECK(apogee::audit::parse_when("7d", now, error) == now - std::chrono::hours{24 * 7});
    CHECK(apogee::audit::parse_when("12h", now, error) == now - std::chrono::hours{12});
    CHECK(apogee::audit::parse_when("2026-12-01", now, error) ==
          Clock::time_point{std::chrono::sys_days{std::chrono::year{2026} / 12 / 1}});
    CHECK(apogee::audit::parse_when("2026-12-01T10:30:00Z", now, error) ==
          Clock::time_point{std::chrono::sys_days{std::chrono::year{2026} / 12 / 1}} +
              std::chrono::hours{10} + std::chrono::minutes{30});
    CHECK_FALSE(apogee::audit::parse_when("soon", now, error).has_value());
    CHECK_FALSE(error.empty());
}
