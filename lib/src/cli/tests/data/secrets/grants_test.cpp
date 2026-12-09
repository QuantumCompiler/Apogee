#include "secrets/grants.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#include "support/env_guard.h"

/// A person's grants (63d): their `always` answers, kept per person in a
/// `0600` file under a `0700` folder, read fresh by a second reader, forgotten
/// one by one or all at once, and a corrupt file read as empty and never
/// overwritten.
namespace {

using apogee::secrets::ForgetOutcome;
using apogee::secrets::GrantsStore;
using apogee::secrets::PersonGrants;

struct Fixture {
    apogee::testing::TempDir home{"secrets-grants-" + std::to_string(std::random_device{}())};
    std::filesystem::path config = home.path() / "config" / "config.json";
    std::filesystem::path path = apogee::secrets::grants_path(config, "p_0123456789abcdef");
};

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

#if !defined(_WIN32)
bool owner_only(const std::filesystem::path& path) {
    using std::filesystem::perms;
    const perms mode = std::filesystem::status(path).permissions();
    return (mode & (perms::group_all | perms::others_all)) == perms::none;
}
#endif

}  // namespace

TEST_CASE("grants: a person's grants round-trip, private after every write", "[grants][63d]") {
    const Fixture f;
    // A member's in their own folder (63g's), the owner's beside the config.
    CHECK(f.path == f.home.path() / "people" / "p_0123456789abcdef" / "grants.json");
    CHECK(apogee::secrets::grants_path(f.config, "owner") ==
          f.home.path() / "config" / "grants" / "owner.json");
    GrantsStore store{f.path};
    CHECK_FALSE(store.exists());
    CHECK(store.load().empty());

    CHECK(store.add_tool("write_file"));
    CHECK_FALSE(store.add_tool("write_file"));  // already stood: nothing written
    CHECK(store.add_host("Docs.Example.com"));
    CHECK_FALSE(store.add_host("docs.example.com"));
    const PersonGrants grants = store.load();
    REQUIRE(grants.tools.size() == 1);
    CHECK(grants.tools[0].name == "write_file");
    CHECK_FALSE(grants.tools[0].granted_at.empty());
    REQUIRE(grants.hosts.size() == 1);
    CHECK(grants.hosts[0].name == "docs.example.com");
    CHECK(grants.has_tool("write_file"));
    CHECK_FALSE(grants.has_tool("run_command"));
    CHECK(grants.has_host("DOCS.example.com"));
    CHECK_FALSE(grants.has_host("evil.example.com"));
#if !defined(_WIN32)
    CHECK(owner_only(f.path));
    CHECK(owner_only(f.path.parent_path()));
#endif
    // The file holds names and times, never a target.
    const std::string text = bytes(f.path);
    CHECK(text.find("\"write_file\"") != std::string::npos);
    CHECK(text.find("\"version\"") != std::string::npos);

    CHECK_THROWS_AS(store.add_host("not a host at all/"), std::runtime_error);
}

TEST_CASE("grants: a grant made by one reader is seen by another by mtime", "[grants][63d]") {
    const Fixture f;
    const GrantsStore reader{f.path};
    CHECK(reader.load().empty());  // read once, cached
    {
        GrantsStore writer{f.path};
        (void)writer.add_tool("edit_file");
    }
    CHECK(reader.load().has_tool("edit_file"));
    {
        GrantsStore writer{f.path};
        // A second write within the same clock tick still changes the size.
        (void)writer.add_tool("write_file");
    }
    CHECK(reader.load().has_tool("write_file"));
}

TEST_CASE("grants: forget and forget_all", "[grants][63d]") {
    const Fixture f;
    GrantsStore store{f.path};
    CHECK(store.forget("write_file") == ForgetOutcome::NotFound);
    CHECK(store.forget_all() == 0);
    (void)store.add_tool("write_file");
    (void)store.add_tool("edit_file");
    (void)store.add_host("example.com");
    CHECK(store.forget("write_file") == ForgetOutcome::Forgotten);
    CHECK(store.forget("write_file") == ForgetOutcome::NotFound);
    CHECK(store.forget("EXAMPLE.com") == ForgetOutcome::Forgotten);
    CHECK(store.load().tools.size() == 1);
    CHECK(store.load().hosts.empty());
#if !defined(_WIN32)
    CHECK(owner_only(f.path));
#endif
    CHECK(store.forget_all() == 1);
    CHECK_FALSE(std::filesystem::exists(f.path));
    CHECK(store.load().empty());
}

TEST_CASE("grants: a corrupt file reads as empty and is never overwritten", "[grants][63d]") {
    const Fixture f;
    std::filesystem::create_directories(f.path.parent_path());
    {
        std::ofstream out{f.path, std::ios::binary};
        out << "{ not json";
    }
    GrantsStore store{f.path};
    CHECK(store.exists());
    CHECK_FALSE(store.ok());
    CHECK(store.load().empty());
    CHECK(store.warning().find("never overwritten") != std::string::npos);
    CHECK_THROWS_AS(store.add_tool("write_file"), std::runtime_error);
    CHECK_THROWS_AS(store.forget_all(), std::runtime_error);
    CHECK(bytes(f.path) == "{ not json");
}

TEST_CASE("grants: a path-shaped id names no file, and removal cascades", "[grants][63d]") {
    const Fixture f;
    CHECK(apogee::secrets::grants_path(f.config, "../x").empty());
    CHECK(apogee::secrets::grants_path(f.config, "").empty());
    CHECK(apogee::secrets::grants_path(f.config, "a/b").empty());
    GrantsStore store{f.path};
    (void)store.add_tool("write_file");
    apogee::secrets::remove_person_grants(f.config, "p_0123456789abcdef");
    CHECK_FALSE(std::filesystem::exists(f.path));
}
