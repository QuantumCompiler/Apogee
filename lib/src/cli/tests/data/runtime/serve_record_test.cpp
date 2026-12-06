#include "runtime/serve_record.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>

#include "contracts/layout.h"
#include "support/env_guard.h"

/// The runtime record (62a): round trip, private modes, one file per pid,
/// the dead read as stale and swept alone, a corrupt record reported and
/// never touched, and the scoped holder removing its file however it goes.
namespace {

using apogee::runtime::read_records;
using apogee::runtime::record_path;
using apogee::runtime::records_dir;
using apogee::runtime::ScopedServeRecord;
using apogee::runtime::ServeRecord;

struct Fixture {
    apogee::testing::TempDir home{"runtime-record-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
};

ServeRecord sample(long pid, const std::string& instance = "abc123") {
    ServeRecord record;
    record.pid = pid;
    record.instance = instance;
    record.version = "0.2.4";
    record.channel = "dev";
    record.started = "2026-12-05T10:00:00Z";
    record.address = {.scheme = "http",
                      .host = "127.0.0.1",
                      .port = 54989,
                      .url = "http://127.0.0.1:54989",
                      .loopback = true,
                      .pin = {}};
    record.admin = {.url = "http://127.0.0.1:54989/v1/admin",
                    .token_file = "/home/x/config/admin-token"};
    record.config = "/home/x/config/config.json";
    record.flags = nlohmann::json{{"bind", "127.0.0.1"}, {"port", 0}, {"tools", false}};
    record.served = {"mock"};
    record.default_backend = "mock";
    return record;
}

std::filesystem::perms mode_of(const std::filesystem::path& path) {
    return std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
}

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path} << text;
}

}  // namespace

TEST_CASE("a record round-trips, private, beside the config", "[runtime][serve_record]") {
    const Fixture fixture;
    const std::filesystem::path written = apogee::runtime::write_record(fixture.config, sample(41));
    CHECK(written == fixture.config.parent_path() / "servers" / "41.json");
    CHECK(written == record_path(fixture.config, 41));
    CHECK(records_dir(fixture.config) == fixture.config.parent_path() / "servers");

    const auto read = read_records(fixture.config);
    REQUIRE(read.records.size() == 1);
    CHECK(read.unreadable.empty());
    CHECK(read.error.empty());
    const ServeRecord& back = read.records.front().record;
    CHECK(back.schema == 1);
    CHECK(back.pid == 41);
    CHECK(back.instance == "abc123");
    CHECK(back.address.port == 54989);
    CHECK(back.address.url == "http://127.0.0.1:54989");
    CHECK(back.admin.token_file == "/home/x/config/admin-token");
    CHECK(back.flags.at("bind") == "127.0.0.1");
    CHECK(back.served == std::vector<std::string>{"mock"});
    CHECK(back.default_backend == "mock");
    CHECK(read.records.front().file == written);

    // The document names the token's file and has no field for the token.
    const nlohmann::json document = apogee::runtime::to_json(back);
    CHECK(document.at("schema") == 1);
    CHECK_FALSE(document.at("admin").contains("token"));
    CHECK(document.at("admin").at("token_file") == "/home/x/config/admin-token");

    if (apogee::harness::supports_private_modes()) {
        CHECK(mode_of(written) ==
              (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
        CHECK(mode_of(records_dir(fixture.config)) == std::filesystem::perms::owner_all);
    }
    // Nothing but the record is left in the directory: no temporary file.
    std::size_t files = 0;
    for ([[maybe_unused]] const auto& entry :
         std::filesystem::directory_iterator{records_dir(fixture.config)}) {
        ++files;
    }
    CHECK(files == 1);
}

TEST_CASE("one file per pid: a record under this pid's name is replaced whole",
          "[runtime][serve_record]") {
    const Fixture fixture;
    (void)apogee::runtime::write_record(fixture.config, sample(42, "old"));
    (void)apogee::runtime::write_record(fixture.config, sample(42, "new"));
    const auto read = read_records(fixture.config);
    REQUIRE(read.records.size() == 1);
    CHECK(read.records.front().record.instance == "new");
}

TEST_CASE("reading a home that never served creates nothing", "[runtime][serve_record]") {
    const Fixture fixture;
    std::filesystem::create_directories(fixture.config.parent_path());
    const auto read = read_records(fixture.config);
    CHECK(read.records.empty());
    CHECK(read.unreadable.empty());
    CHECK(read.error.empty());
    CHECK_FALSE(std::filesystem::exists(records_dir(fixture.config)));
    CHECK(apogee::runtime::sweep_stale(fixture.config, [](long) { return false; }).empty());
    CHECK_FALSE(std::filesystem::exists(records_dir(fixture.config)));
}

TEST_CASE("a dead pid is stale, and the sweep removes only the dead", "[runtime][serve_record]") {
    const Fixture fixture;
    (void)apogee::runtime::write_record(fixture.config, sample(100));
    (void)apogee::runtime::write_record(fixture.config, sample(200));
    write_text(records_dir(fixture.config) / "300.json", "{not json");
    const std::set<long> alive{200};
    const apogee::runtime::ProcessProbe running = [&alive](long pid) {
        return alive.contains(pid);
    };
    CHECK(apogee::runtime::is_stale(sample(100), running));
    CHECK_FALSE(apogee::runtime::is_stale(sample(200), running));

    const auto removed = apogee::runtime::sweep_stale(fixture.config, running);
    REQUIRE(removed.size() == 1);
    CHECK(removed.front() == record_path(fixture.config, 100));
    CHECK_FALSE(std::filesystem::exists(record_path(fixture.config, 100)));
    CHECK(std::filesystem::exists(record_path(fixture.config, 200)));
    // A file that is not a record is reported, never deleted.
    CHECK(std::filesystem::exists(records_dir(fixture.config) / "300.json"));
}

TEST_CASE("a corrupt record is reported by name, never thrown, never overwritten",
          "[runtime][serve_record]") {
    const Fixture fixture;
    (void)apogee::runtime::write_record(fixture.config, sample(7));
    write_text(records_dir(fixture.config) / "8.json", "{not json");
    write_text(records_dir(fixture.config) / "9.json", R"({"schema": 1})");
    write_text(records_dir(fixture.config) / "notes.txt", "ignored");
    const auto read = read_records(fixture.config);
    REQUIRE(read.records.size() == 1);
    CHECK(read.records.front().record.pid == 7);
    REQUIRE(read.unreadable.size() == 2);
    CHECK(read.unreadable.at(0).file == "8.json");
    CHECK(read.unreadable.at(1).file == "9.json");
    CHECK_FALSE(read.unreadable.at(0).reason.empty());
    std::ifstream in{records_dir(fixture.config) / "8.json"};
    std::string text;
    std::getline(in, text);
    CHECK(text == "{not json");
}

TEST_CASE("the scoped holder removes its record on return and on a throw",
          "[runtime][serve_record]") {
    const Fixture fixture;
    std::filesystem::path held;
    {
        const ScopedServeRecord scoped{apogee::runtime::write_record(fixture.config, sample(5))};
        held = scoped.path();
        CHECK(std::filesystem::exists(held));
    }
    CHECK_FALSE(std::filesystem::exists(held));

    try {
        const ScopedServeRecord scoped{apogee::runtime::write_record(fixture.config, sample(6))};
        held = scoped.path();
        throw std::runtime_error("the listener failed");
    } catch (const std::runtime_error&) {
    }
    CHECK_FALSE(std::filesystem::exists(held));
}

TEST_CASE("an instance id is fresh each time", "[runtime][serve_record]") {
    const std::string first = apogee::runtime::new_instance_id();
    CHECK(first.size() == 32);
    CHECK(first != apogee::runtime::new_instance_id());
}

TEST_CASE("a record carries its served set's id, its last reload and its SIGHUP word",
          "[62b][runtime][serve_record]") {
    const Fixture fixture;
    ServeRecord record = sample(43);
    record.snapshot = "0123456789abcdef";
    record.last_reload = nlohmann::json{{"trigger", "signal"},
                                        {"at", "2026-12-05T10:01:00Z"},
                                        {"applied", {"models.default"}},
                                        {"needs_restart", nlohmann::json::array()},
                                        {"held_by_flag", nlohmann::json::array()},
                                        {"refused", false}};
    record.hangup_reloads = true;
    (void)apogee::runtime::write_record(fixture.config, record);
    const auto read = read_records(fixture.config);
    REQUIRE(read.records.size() == 1);
    const ServeRecord& back = read.records.front().record;
    CHECK(back.snapshot == "0123456789abcdef");
    CHECK(back.last_reload.at("applied").at(0) == "models.default");
    CHECK(back.hangup_reloads);

    // An older server's record, without them, still reads.
    nlohmann::json older = apogee::runtime::to_json(sample(44));
    older.erase("snapshot");
    older.erase("last_reload");
    older.erase("hangup_reloads");
    const ServeRecord old = apogee::runtime::record_from_json(older);
    CHECK(old.snapshot.empty());
    CHECK(old.last_reload.is_null());
    CHECK_FALSE(old.hangup_reloads);
    CHECK(apogee::runtime::to_json(old).at("last_reload").is_null());
}

TEST_CASE("the service's label rides the record as managed_by, null for a hand-started serve",
          "[runtime][serve_record]") {
    ServeRecord record = sample(45);
    CHECK(apogee::runtime::to_json(record).at("managed_by").is_null());
    record.managed_by = "com.quantumcompiler.apogee-dev.serve";
    const nlohmann::json document = apogee::runtime::to_json(record);
    CHECK(document.at("managed_by") == "com.quantumcompiler.apogee-dev.serve");
    CHECK(apogee::runtime::record_from_json(document).managed_by ==
          "com.quantumcompiler.apogee-dev.serve");
    // An older server's record, without the field, reads as hand-started.
    nlohmann::json older = document;
    older.erase("managed_by");
    CHECK(apogee::runtime::record_from_json(older).managed_by.empty());
}
