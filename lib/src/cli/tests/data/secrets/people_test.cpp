#include "secrets/people.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/layout.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The people registry (63a): one row per member, `0600` after every write,
/// ids never reused, names unique ignoring case and mended, and a corrupt
/// file read as no members and never overwritten.
namespace {

using apogee::secrets::AppScope;
using apogee::secrets::PeopleOutcome;
using apogee::secrets::PeopleRegistry;
using apogee::secrets::Person;

struct Fixture {
    apogee::testing::TempDir home{"secrets-people-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    PeopleRegistry people{apogee::secrets::people_path(config)};
};

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool private_file(const std::filesystem::path& path) {
    if (!apogee::harness::supports_private_modes()) {
        return true;
    }
    const std::filesystem::perms mode =
        std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
    return mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
}

AppScope local() {
    return AppScope{.backends = {"mock"}, .tools = {"read"}, .tasks = {"goal"}};
}

}  // namespace

TEST_CASE("the people registry lives beside the config and does not exist until the first add",
          "[secrets][people][63a]") {
    Fixture fixture;
    CHECK(fixture.people.path() == fixture.config.parent_path() / "people.json");
    CHECK(fixture.people.list().empty());
    CHECK_FALSE(fixture.people.exists());
    CHECK(fixture.people.ok());
    CHECK(fixture.people.owner_name() == "Owner");
    CHECK_FALSE(std::filesystem::exists(fixture.people.path()));
}

TEST_CASE("a member round-trips, 0600 after every write", "[secrets][people][63a]") {
    Fixture fixture;
    const Person bob = fixture.people.add("bob", "family", local(), true);
    CHECK(bob.id.starts_with("p_"));
    CHECK(bob.id.size() == 18);
    CHECK(bob.preset == "family");
    CHECK_FALSE(bob.edited);
    CHECK(private_file(fixture.people.path()));

    // A second reader sees the row.
    PeopleRegistry reader{fixture.people.path()};
    const auto read = reader.by_name("BOB");
    REQUIRE(read.has_value());
    CHECK(read->id == bob.id);
    CHECK(read->access == local());
    CHECK(read->keeps);
    CHECK(reader.by_id(bob.id).has_value());

    const AppScope narrower{.backends = {"mock"}};
    CHECK(fixture.people.set_access("bob", "", narrower, true, true).outcome ==
          PeopleOutcome::Done);
    CHECK(private_file(fixture.people.path()));
    // Seen by the reader at its next read: by mtime and size.
    CHECK(reader.by_id(bob.id)->access == narrower);
    CHECK(reader.by_id(bob.id)->edited);
    CHECK(fixture.people.set_access("bob", "", narrower, true, true).outcome ==
          PeopleOutcome::Unchanged);
}

TEST_CASE("names are mended, bounded, unique ignoring case, and never the owner's word",
          "[secrets][people][63a]") {
    Fixture fixture;
    (void)fixture.people.add("  Bob\x01  ", "family", local(), true);
    CHECK(fixture.people.list().front().name == "Bob");
    CHECK_THROWS_AS(fixture.people.add("BOB", "family", local(), true), std::runtime_error);
    CHECK_THROWS_AS(fixture.people.add("owner", "family", local(), true), std::runtime_error);
    CHECK_THROWS_AS(fixture.people.add("   ", "family", local(), true), std::runtime_error);
    const Person bad = fixture.people.add("caf\xC3", "family", local(), true);
    CHECK(bad.name == "caf\xEF\xBF\xBD");
    const Person longer = fixture.people.add(std::string(100, 'x'), "family", local(), true);
    CHECK(longer.name.size() == apogee::secrets::kPersonNameLimit);
}

TEST_CASE("a rename keeps the id, and the owner is renamed by the owner's word",
          "[secrets][people][63a]") {
    Fixture fixture;
    const Person bob = fixture.people.add("bob", "family", local(), true);
    (void)fixture.people.add("carol", "limited", AppScope{}, false);
    const auto renamed = fixture.people.rename("bob", "robert");
    CHECK(renamed.outcome == PeopleOutcome::Done);
    CHECK(renamed.from == "bob");
    CHECK(renamed.person.id == bob.id);
    CHECK(fixture.people.by_name("robert")->id == bob.id);
    CHECK_FALSE(fixture.people.by_name("bob").has_value());
    CHECK(fixture.people.rename("robert", "Carol").outcome == PeopleOutcome::Taken);
    CHECK(fixture.people.rename("robert", "owner").outcome == PeopleOutcome::Invalid);
    CHECK(fixture.people.rename("nobody", "x").outcome == PeopleOutcome::NotFound);

    CHECK(fixture.people.rename("owner", "Taylor").outcome == PeopleOutcome::Done);
    CHECK(fixture.people.owner_name() == "Taylor");
    // No member may then take the owner's name.
    CHECK_THROWS_AS(fixture.people.add("taylor", "family", local(), true), std::runtime_error);
    CHECK(fixture.people.rename("robert", "taylor").outcome == PeopleOutcome::Taken);
}

TEST_CASE("a removed person's id is never reused, and the cascade runs inside the remove",
          "[secrets][people][63a]") {
    Fixture fixture;
    const Person bob = fixture.people.add("bob", "family", local(), true);
    std::string cascaded;
    const auto removed =
        fixture.people.remove("Bob", [&](const Person& person) { cascaded = person.id; });
    CHECK(removed.outcome == PeopleOutcome::Done);
    CHECK(cascaded == bob.id);
    CHECK(fixture.people.list().empty());
    CHECK_FALSE(fixture.people.by_id(bob.id).has_value());
    CHECK(bytes(fixture.people.path()).find(bob.id) != std::string::npos);  // retired
    CHECK(fixture.people.remove("bob", {}).outcome == PeopleOutcome::NotFound);

    // A cascade that fails leaves the person in place.
    (void)fixture.people.add("carol", "family", local(), true);
    CHECK_THROWS_AS(
        fixture.people.remove("carol", [](const Person&) { throw std::runtime_error("locked"); }),
        std::runtime_error);
    CHECK(fixture.people.by_name("carol").has_value());
}

TEST_CASE("a corrupt people registry holds no members, warns, and is never overwritten",
          "[secrets][people][63a]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.people.path().parent_path());
    {
        std::ofstream out{fixture.people.path()};
        out << "{not json";
    }
    CHECK(fixture.people.list().empty());
    CHECK_FALSE(fixture.people.ok());
    CHECK(fixture.people.warning().find("not the expected JSON") != std::string::npos);
    CHECK_THROWS_AS(fixture.people.add("bob", "family", local(), true), std::runtime_error);
    CHECK(bytes(fixture.people.path()) == "{not json");
}

TEST_CASE("people before devices: a remove revokes the person's rows under both locks",
          "[secrets][people][devices][63a]") {
    Fixture fixture;
    apogee::secrets::DeviceRegistry devices{apogee::secrets::devices_path(fixture.config)};
    const Person bob = fixture.people.add("bob", "family", local(), true);
    (void)devices.add("Bob's phone", "phone", "apd_bob", bob.id);
    (void)devices.add_app("helper", "Bob's phone", AppScope{.backends = {"mock"}}, "apa_helper",
                          bob.id);
    (void)devices.add("Owner's mac", "desktop", "apd_owner");
    std::vector<std::string> revoked;
    (void)fixture.people.remove(
        "bob", [&](const Person& person) { revoked = devices.revoke_person(person.id); });
    CHECK(revoked == std::vector<std::string>{"Bob's phone", "helper"});
    REQUIRE(devices.list().size() == 1);
    CHECK(devices.list().front().name == "Owner's mac");
}

TEST_CASE("the registry tells its observer each write by id and name", "[secrets][people][63a]") {
    Fixture fixture;
    std::vector<apogee::secrets::PeopleChange> seen;
    (void)apogee::secrets::set_people_observer(
        [&](const apogee::secrets::PeopleChange& change) { seen.push_back(change); });
    const Person bob = fixture.people.add("bob", "family", local(), true);
    (void)fixture.people.rename("bob", "robert");
    (void)fixture.people.set_access("robert", "full", AppScope{}, false, true);
    (void)fixture.people.remove("robert", {});
    (void)apogee::secrets::set_people_observer({});
    REQUIRE(seen.size() == 4);
    CHECK(seen[0].act == "added");
    CHECK(seen[0].id == bob.id);
    CHECK(seen[1].act == "renamed");
    CHECK(seen[1].names == std::vector<std::string>{"bob", "robert"});
    CHECK(seen[2].act == "access changed");
    CHECK(seen[3].act == "removed");
}

TEST_CASE("a member written before 63c with write keeps the shell, marked so the owner can see it",
          "[secrets][people][63c]") {
    Fixture fixture;
    std::filesystem::create_directories(fixture.people.path().parent_path());
    {
        std::ofstream out{fixture.people.path()};
        out << R"({"version":1,"people":[{"id":"p_0123456789abcdef","name":"bob",)"
            << R"("preset":"full","access":{"backends":["mock"],"tools":["read","write"]}}]})";
    }
    const auto bob = fixture.people.by_name("bob");
    REQUIRE(bob.has_value());
    CHECK(bob->access.tools == std::vector<std::string>{"read", "write", "shell"});
    CHECK(bob->shell_from_write);

    // The owner takes it away; the file is now this build's and stays so.
    AppScope narrower = bob->access;
    narrower.tools = {"read", "write"};
    REQUIRE(fixture.people.set_access("bob", "", narrower, true, true).outcome ==
            PeopleOutcome::Done);
    PeopleRegistry reader{fixture.people.path()};
    CHECK(reader.by_name("bob")->access.tools == std::vector<std::string>{"read", "write"});
    CHECK_FALSE(reader.by_name("bob")->shell_from_write);
}
