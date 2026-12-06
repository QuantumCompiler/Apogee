#include "contracts/layout.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>

#include "contracts/paths.h"
#include "support/env_guard.h"

/// The layout's scope column and each member's personal root (63b): which
/// rows are a person's, where a member's live, and that nothing of it is
/// seeded for an install with no members.
namespace {

using apogee::harness::LayoutEntry;
using apogee::harness::LayoutScope;

struct Home {
    apogee::testing::TempDir dir{"layout-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", dir.path().string()};
};

std::size_t count_of(LayoutScope scope) {
    const auto rows = apogee::harness::data_directories();
    return static_cast<std::size_t>(std::ranges::count_if(
        rows, [scope](const LayoutEntry& row) { return row.scope == scope; }));
}

bool owner_only(const std::filesystem::path& path) {
    const std::filesystem::perms mode =
        std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
    return (mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
           std::filesystem::perms::none;
}

}  // namespace

TEST_CASE("every layout row has a scope: 7 personal, 8 shared, 6 the server's own",
          "[layout][63b]") {
    CHECK(count_of(LayoutScope::Personal) == 7);
    CHECK(count_of(LayoutScope::Shared) == 8);
    CHECK(count_of(LayoutScope::Admin) == 6);
    CHECK(count_of(LayoutScope::Personal) + count_of(LayoutScope::Shared) +
              count_of(LayoutScope::Admin) ==
          apogee::harness::data_directories().size());

    std::set<std::string> personal;
    for (const LayoutEntry& row : apogee::harness::personal_rows()) {
        CHECK(row.scope == LayoutScope::Personal);
        personal.emplace(row.relative_path);
    }
    CHECK(personal == std::set<std::string>{"sessions", "attachments", "memory", "notes",
                                            "analyses", "knowledge", "tasks"});
}

TEST_CASE("a member's root is people/<id> under the home, and an id is never a path",
          "[layout][63b]") {
    const Home home;
    CHECK(apogee::harness::person_home("p_0123456789abcdef") ==
          home.dir.path() / "people" / "p_0123456789abcdef");
    for (const char* bad : {"", "..", "a/b", "a\\b", ".", "p_x y"}) {
        INFO(bad);
        CHECK_THROWS_AS(apogee::harness::person_home(bad), std::invalid_argument);
    }
    // No person is the owner, whose rows stay where they are.
    CHECK(apogee::harness::home_of("") == home.dir.path());
    CHECK(apogee::harness::home_of("p_0123456789abcdef") ==
          home.dir.path() / "people" / "p_0123456789abcdef");
}

TEST_CASE(
    "the personal accessors follow the process's person; the shared and the server's "
    "rows never do",
    "[layout][63b]") {
    const Home home;
    const std::filesystem::path root = home.dir.path();
    {
        // No person: the owner's, exactly as before.
        CHECK(apogee::harness::process_person().empty());
        CHECK(apogee::harness::personal_home() == root);
        CHECK(apogee::harness::sessions_dir() == root / "sessions");
        CHECK(apogee::harness::tasks_dir() == root / "tasks");
    }
    const apogee::harness::ProcessPersonScope alice{"p_a11ce00000000001"};
    const std::filesystem::path mine = root / "people" / "p_a11ce00000000001";
    CHECK(apogee::harness::personal_home() == mine);
    CHECK(apogee::harness::sessions_dir() == mine / "sessions");
    CHECK(apogee::harness::attachments_dir() == mine / "attachments");
    CHECK(apogee::harness::memory_dir() == mine / "memory");
    CHECK(apogee::harness::recall_index_path() == mine / "memory" / "chats.db");
    CHECK(apogee::harness::notes_dir() == mine / "notes");
    CHECK(apogee::harness::analyses_dir() == mine / "analyses");
    CHECK(apogee::harness::knowledge_raw_dir() == mine / "knowledge" / "raw");
    CHECK(apogee::harness::tasks_dir() == mine / "tasks");
    // Shared and the server's own: the install's, whoever runs.
    CHECK(apogee::harness::models_dir() == root / "models");
    CHECK(apogee::harness::embeddings_dir() == root / "embeddings");
    CHECK(apogee::harness::logs_dir() == root / "logs");
    CHECK(apogee::harness::training_dir() == root / "training");
    // A named person's rows, from any process.
    CHECK(apogee::harness::sessions_dir_of("") == root / "sessions");
    CHECK(apogee::harness::sessions_dir_of("p_b0b0000000000001") ==
          root / "people" / "p_b0b0000000000001" / "sessions");
    CHECK(apogee::harness::tasks_dir_of("p_b0b0000000000001") ==
          root / "people" / "p_b0b0000000000001" / "tasks");
}

TEST_CASE(
    "the one task lock stays the install's: a person's ledgers lock at the owner's "
    "tasks folder",
    "[layout][63b]") {
    const Home home;
    const std::filesystem::path root = home.dir.path();
    CHECK(apogee::harness::task_lock_dir(root / "tasks") == root / "tasks");
    CHECK(apogee::harness::task_lock_dir(root / "people" / "p_a11ce00000000001" / "tasks") ==
          root / "tasks");
    // Any other folder -- a test's own -- locks where it is.
    CHECK(apogee::harness::task_lock_dir("/elsewhere/ledgers") == "/elsewhere/ledgers");
}

TEST_CASE("seed_person creates exactly the personal rows, plus embeddings and files, owner-only",
          "[layout][63b]") {
    const Home home;
    const std::string id = "p_a11ce00000000001";
    const apogee::harness::SeedResult seeded = apogee::harness::seed_person(id);
    REQUIRE(seeded.ok());
    const std::filesystem::path mine = apogee::harness::person_home(id);
    std::set<std::string> made;
    for (const auto& item : std::filesystem::directory_iterator(mine)) {
        made.insert(item.path().filename().string());
    }
    std::set<std::string> expected{"embeddings", "files"};
    for (const LayoutEntry& row : apogee::harness::personal_rows()) {
        expected.emplace(row.relative_path);
    }
    CHECK(made == expected);
#if !defined(_WIN32)
    CHECK(owner_only(mine));
    CHECK(owner_only(home.dir.path() / "people"));
    for (const std::string& name : made) {
        INFO(name);
        CHECK(owner_only(mine / name));
    }
#endif
    // Idempotent, and nothing of the owner's rows is made by it.
    CHECK(apogee::harness::seed_person(id).ok());
    CHECK_FALSE(std::filesystem::exists(home.dir.path() / "sessions"));

    // Removing a person takes their root whole.
    std::filesystem::create_directories(mine / "sessions");
    std::ofstream{mine / "sessions" / "x.json"} << "{}";
    CHECK(apogee::harness::remove_person_home(id).empty());
    CHECK_FALSE(std::filesystem::exists(mine));
    CHECK(apogee::harness::remove_person_home(id).empty());  // already gone: nothing to do
}

TEST_CASE("a fresh install seeds no people folder", "[layout][63b]") {
    const Home home;
    REQUIRE(apogee::harness::seed_data_directory().ok());
    CHECK_FALSE(std::filesystem::exists(home.dir.path() / "people"));
}
