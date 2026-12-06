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

TEST_CASE("every layout row has a scope: 7 personal, 8 shared, 7 the server's own",
          "[layout][63b]") {
    CHECK(count_of(LayoutScope::Personal) == 7);
    CHECK(count_of(LayoutScope::Shared) == 8);
    CHECK(count_of(LayoutScope::Admin) == 7);  // 63c: usage/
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

// --- 63f: a person's own folders and the collection reach -------------------

namespace {

void touch(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path} << "x";
}

}  // namespace

TEST_CASE("a member's own folders are declared beside their root", "[layout][63f]") {
    const Home home;
    const std::filesystem::path mine = home.dir.path() / "people" / "p_a11ce00000000001";
    CHECK(apogee::harness::files_dir_of("p_a11ce00000000001") == mine / "files");
    CHECK(apogee::harness::embeddings_dir_of("p_a11ce00000000001") == mine / "embeddings");
    // The owner's are the install's own, as before.
    CHECK(apogee::harness::embeddings_dir_of("") == apogee::harness::embeddings_dir());
}

TEST_CASE("with no reach a collection resolves at the install's root, as before", "[layout][63f]") {
    const Home home;
    const std::filesystem::path shared = home.dir.path() / "embeddings";
    CHECK_FALSE(apogee::harness::collection_reach().has_value());
    CHECK(apogee::harness::collection_store_path("docs") == shared / "docs.db");
    CHECK(apogee::harness::own_collection_path("docs") == shared / "docs.db");
    CHECK(apogee::harness::graph_store_path("docs") == shared / "graphs" / "docs.db");
    touch(shared / "docs.db");
    touch(shared / "team.db");
    CHECK(apogee::harness::reachable_collection_names() ==
          std::vector<std::string>{"docs", "team"});
}

TEST_CASE("a member reaches their own first, then a shared one handed to them, never another's",
          "[layout][63f]") {
    const Home home;
    const std::string alice = "p_a11ce00000000001";
    const std::string bob = "p_b0b0000000000001";
    const std::filesystem::path shared = home.dir.path() / "embeddings";
    const std::filesystem::path bobs = home.dir.path() / "people" / bob / "embeddings";
    touch(shared / "handed.db");
    touch(shared / "withheld.db");
    touch(shared / "knowledge.db");
    touch(shared / "graphs" / "handed.db");
    touch(shared / "graphs" / "withheld.db");
    touch(home.dir.path() / "people" / alice / "embeddings" / "diary.db");
    touch(bobs / "knowledge.db");

    const apogee::harness::CollectionReachScope reach{
        apogee::harness::CollectionReach{.person = bob, .shared = {"handed", "knowledge"}}};
    REQUIRE(apogee::harness::collection_reach().has_value());
    // Handed out: the shared store.
    CHECK(apogee::harness::collection_store_path("handed") == shared / "handed.db");
    CHECK(apogee::harness::graph_store_path("handed") == shared / "graphs" / "handed.db");
    // Not handed out: his own spelling, which does not exist -- never the shared one.
    CHECK(apogee::harness::collection_store_path("withheld") == bobs / "withheld.db");
    CHECK(apogee::harness::graph_store_path("withheld") == bobs / "graphs" / "withheld.db");
    // His own first, even where a shared one of the name is handed out.
    CHECK(apogee::harness::collection_store_path("knowledge") == bobs / "knowledge.db");
    // Alice's is never his.
    CHECK(apogee::harness::collection_store_path("diary") == bobs / "diary.db");
    // A capture is always his own; a share is always the install's.
    CHECK(apogee::harness::own_collection_path("handed") == bobs / "handed.db");
    CHECK(apogee::harness::shared_collection_path("handed") == shared / "handed.db");
    CHECK(apogee::harness::reachable_collection_names() ==
          std::vector<std::string>{"handed", "knowledge"});
}

TEST_CASE("a reach bound to a thread is that thread's alone, and lets go after", "[layout][63f]") {
    const Home home;
    {
        const apogee::harness::CollectionReachScope reach{
            apogee::harness::CollectionReach{.person = "p_b0b0000000000001", .shared = {}}};
        CHECK(apogee::harness::collection_reach().has_value());
    }
    CHECK_FALSE(apogee::harness::collection_reach().has_value());
}

TEST_CASE("every personal row is private, notes and analyses among them", "[layout][63g]") {
    // 63g: a row whose files are a person's is owner-only in the one table,
    // so seeding and `check --fix` make it 0700 and no writer keeps a second
    // list.
    for (const LayoutEntry& row : apogee::harness::personal_rows()) {
        INFO(row.relative_path);
        CHECK(row.private_mode);
    }
#if !defined(_WIN32)
    const Home home;
    REQUIRE(apogee::harness::seed_data_directory(home.dir.path()).ok());
    CHECK(owner_only(home.dir.path() / "notes"));
    CHECK(owner_only(home.dir.path() / "analyses"));
#endif
}
