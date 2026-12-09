#include "cli/people_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "cli/task_cmd.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/types.h"
#include "httpserver/scope_file.h"
#include "logger/session.h"
#include "secrets/devices.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "support/cli_home.h"
#include "tasks/ledger.h"
#include "tasks/task.h"

/// `apogee people` and the `--for` bindings (63a), run in process against a
/// throwaway home with two local mock backends and a vendor CLI: the access
/// said in plain words before the row, the person column, an app held to
/// its person's access and marked beyond it, the owner's rename, and a
/// removal naming what it revokes.
namespace {

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
  other:
    type: mock
  sub:
    type: claude-cli
)";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

struct Run {
    int code = 0;
    std::string out;
    std::string err;
};

Run run(const apogee::testing::CliHome& home, const std::vector<std::string>& args) {
    Run result;
    result.code = home.run(args, &result.out, &result.err);
    return result;
}

}  // namespace

TEST_CASE("people add says the access and the disk sentence before writing, and only when valid",
          "[cli][people][63a]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const std::filesystem::path file = apogee::secrets::people_path(home.config_path());
    CHECK_FALSE(std::filesystem::exists(file));

    const Run added = run(home, {"people", "add", "bob"});
    REQUIRE(added.code == 0);
    CHECK(has(added.out, "bob may use backends 'mock' and 'other'"));
    CHECK(has(added.out, "Apogee never shows you bob's chats"));
    CHECK(has(added.out, "devices pair --for bob"));
    CHECK(std::filesystem::exists(file));

    // Refused before a word of access is said: a vendor CLI, the owner's
    // word, a name taken, an unknown preset.
    for (const std::vector<std::string>& args :
         std::vector<std::vector<std::string>>{{"people", "add", "dan", "--allow", "backend:sub"},
                                               {"people", "add", "owner"},
                                               {"people", "add", "BOB"},
                                               {"people", "add", "eve", "--preset", "admin"}}) {
        const Run refused = run(home, args);
        CHECK(refused.code != 0);
        CHECK_FALSE(has(refused.out, "may use"));
    }

    const Run limited = run(home, {"people", "add", "carol", "--preset", "limited"});
    REQUIRE(limited.code == 0);
    CHECK(has(limited.out, "Nothing of theirs is kept"));

    const Run listed = run(home, {"people", "list", "--json"});
    REQUIRE(listed.code == 0);
    const nlohmann::json document = nlohmann::json::parse(listed.out);
    REQUIRE(document["data"].size() == 3);
    CHECK(document["data"][0]["owner"] == true);
    CHECK(document["data"][0]["name"] == "Owner");
    CHECK(document["data"][1]["name"] == "bob");
    CHECK(document["data"][2]["keeps"] == false);
}

TEST_CASE("devices pair --for binds a member's device, and list shows whose each is",
          "[cli][people][devices][63a]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    REQUIRE(run(home, {"people", "add", "bob"}).code == 0);
    REQUIRE(run(home, {"devices", "pair", "--for", "bob", "--name", "Bob's phone", "--print-token"})
                .code == 0);
    REQUIRE(run(home, {"devices", "pair", "--name", "Mac", "--print-token"}).code == 0);

    const Run listed = run(home, {"devices", "list"});
    REQUIRE(listed.code == 0);
    CHECK(has(listed.out, "PERSON"));
    CHECK(has(listed.out, "bob"));
    CHECK(has(listed.out, "Owner"));

    const apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const apogee::secrets::DeviceRegistry registry{
        apogee::secrets::devices_path(home.config_path())};
    for (const apogee::secrets::DeviceView& row : registry.list()) {
        CHECK(row.person == (row.name == "Mac" ? std::string{} : people.by_name("bob")->id));
    }

    // Nobody by that name: refused, naming the add that makes them.
    const Run unknown =
        run(home, {"devices", "pair", "--for", "zed", "--name", "z", "--print-token"});
    CHECK(unknown.code != 0);
    CHECK(has(unknown.err, "people add zed"));
    // A member's device is never marked to administer.
    const Run marked = run(home, {"devices", "admin", "Bob's phone", "on"});
    CHECK(marked.code != 0);
    CHECK(has(marked.err, "member's device"));
}

TEST_CASE("an app is its device's person's, held to their access, and marked beyond it",
          "[cli][people][apps][63a]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    REQUIRE(run(home, {"people", "add", "bob"}).code == 0);
    REQUIRE(run(home, {"people", "add", "carol", "--preset", "limited"}).code == 0);
    REQUIRE(run(home, {"devices", "pair", "--for", "bob", "--name", "Bob's phone", "--print-token"})
                .code == 0);
    REQUIRE(run(home, {"devices", "pair", "--for", "carol", "--name", "cphone", "--print-token"})
                .code == 0);

    REQUIRE(run(home, {"apps", "pair", "--name", "helper", "--on", "Bob's phone", "--allow",
                       "backend:other", "--print-token"})
                .code == 0);
    // --for contradicting the device is refused: an app's person is its
    // device's.
    const Run contradicts = run(home, {"apps", "pair", "--name", "h2", "--on", "Bob's phone",
                                       "--for", "carol", "--print-token"});
    CHECK(contradicts.code != 0);
    CHECK(has(contradicts.err, "an app's person is its device's"));
    // Approval within the person's access: Limited has no tools.
    const Run beyond = run(home, {"apps", "pair", "--name", "c1", "--on", "cphone", "--allow",
                                  "tools:edit", "--print-token"});
    CHECK(beyond.code != 0);
    CHECK(has(beyond.err, "people access carol --allow tools:edit"));
    // A this-machine app names its member with --for.
    REQUIRE(
        run(home, {"apps", "pair", "--name", "local", "--for", "carol", "--print-token"}).code ==
        0);

    // Narrowing the access leaves the stored scope, marked beyond it.
    REQUIRE(run(home, {"people", "access", "bob", "--deny", "backend:other"}).code == 0);
    const Run listed = run(home, {"apps", "list"});
    REQUIRE(listed.code == 0);
    CHECK(has(listed.out, "beyond bob's access: backend:other"));
    const Run listed_json = run(home, {"apps", "list", "--json"});
    REQUIRE(listed_json.code == 0);
    CHECK(has(listed_json.out, "\"beyond\""));
    // What a scope change adds is held to the access.
    const Run widened = run(home, {"apps", "scope", "local", "--allow", "backend:other"});
    CHECK(widened.code != 0);
    CHECK(has(widened.err, "beyond carol's access"));
    // Widened again, back with no re-approval.
    REQUIRE(run(home, {"people", "access", "bob", "--allow", "backend:other"}).code == 0);
    CHECK_FALSE(has(run(home, {"apps", "list"}).out, "beyond bob's access"));
}

TEST_CASE("the owner is renamed by the owner's word, and a removal names what it revokes",
          "[cli][people][63a]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    REQUIRE(run(home, {"people", "add", "bob"}).code == 0);
    REQUIRE(run(home, {"devices", "pair", "--for", "bob", "--name", "Bob's phone", "--print-token"})
                .code == 0);
    REQUIRE(run(home, {"devices", "pair", "--name", "Mac", "--print-token"}).code == 0);

    REQUIRE(run(home, {"people", "rename", "owner", "Taylor"}).code == 0);
    CHECK(has(run(home, {"devices", "list"}).out, "Taylor"));
    CHECK(run(home, {"people", "remove", "owner", "--yes"}).code != 0);

    // No terminal to ask on: --yes is required, and nothing goes.
    CHECK(run(home, {"people", "remove", "bob"}).code != 0);
    CHECK(has(run(home, {"devices", "list"}).out, "Bob's phone"));
    const Run removed = run(home, {"people", "remove", "bob", "--yes"});
    REQUIRE(removed.code == 0);
    CHECK(has(removed.out + removed.err, "Bob's phone"));
    const Run after = run(home, {"devices", "list"});
    CHECK_FALSE(has(after.out, "Bob's phone"));
    CHECK(has(after.out, "Mac"));
    CHECK(run(home, {"people", "remove", "bob", "--yes"}).code != 0);
}

TEST_CASE("chat and complete answer byte for byte alike with people.json absent, then unreadable",
          "[cli][people][anti-goal][63a]") {
    const apogee::testing::CliHome home{
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n"};
    const std::filesystem::path file = apogee::secrets::people_path(home.config_path());
    const auto answers = [&home]() {
        std::string out;
        std::string err;
        const int code = home.run({"complete", "-q", "hello"}, &out, &err);
        std::istringstream in{"hi\n"};
        std::streambuf* old = std::cin.rdbuf(in.rdbuf());
        std::string chat_out;
        const int chat_code = home.run({"chat"}, &chat_out, &err);
        std::cin.rdbuf(old);
        return std::to_string(code) + "|" + out + "|" + std::to_string(chat_code);
    };
    const std::string absent = answers();
    REQUIRE(absent.starts_with("0|"));
    CHECK_FALSE(std::filesystem::exists(file));
    {
        std::ofstream{file} << "{not json";
    }
    CHECK(answers() == absent);
    // Neither read it into a rewrite: the corrupt file stands as it was.
    std::ifstream in{file};
    std::ostringstream bytes;
    bytes << in.rdbuf();
    CHECK(bytes.str() == "{not json");
}

// --- 63b: the owner's metadata reads ---------------------------------------------

namespace {

/// Alice, with one saved chat and one task ledger in her own folder, each
/// holding a distinctive string; the owner with one chat of their own.
struct Household {
    apogee::testing::CliHome home{std::string{kConfig}};
    apogee::secrets::Person alice;
    std::string chat = "20261206-100000-a11c";
    std::string task = "task-20261206-100000";

    Household() {
        REQUIRE(run(home, {"people", "add", "Alice"}).code == 0);
        alice = *apogee::secrets::PeopleRegistry{apogee::secrets::people_path(home.config_path())}
                     .by_name("Alice");
        REQUIRE(apogee::harness::seed_person(alice.id).ok());
        apogee::logger::Session session;
        session.chat_id = chat;
        session.backend = "mock";
        session.person = alice.id;
        session.title = "ALICE-TITLE-63B";
        session.custom_name = "ALICE-NAME-63B";
        session.turns = 1;
        session.messages = {apogee::harness::ChatMessage::user("ALICE-PRIVATE-63B"),
                            apogee::harness::ChatMessage::assistant("ok")};
        REQUIRE(apogee::logger::save(session) == apogee::logger::Saved::Written);
        apogee::tasks::Task ledger;
        ledger.id = task;
        ledger.goal = "ALICE-GOAL-63B";
        ledger.session_id = chat;
        ledger.policy.started_by = alice.id;
        ledger.created_at = ledger.updated_at = "2026-12-06T10:00:00Z";
        REQUIRE(apogee::tasks::save_task(apogee::harness::tasks_dir_of(alice.id), ledger).empty());
        apogee::logger::Session mine;
        mine.chat_id = "20261206-090000-0000";
        mine.backend = "mock";
        mine.turns = 1;
        mine.messages = {apogee::harness::ChatMessage::user("owner's own")};
        REQUIRE(apogee::logger::save(mine) == apogee::logger::Saved::Written);
    }
};

}  // namespace

TEST_CASE("chats list --person shows a member's chats as metadata, never a title or a message",
          "[cli][people][63b]") {
    const Household house;
    // The owner's own listing never holds hers.
    const Run own = run(house.home, {"chats", "list", "--output-format", "json"});
    REQUIRE(own.code == 0);
    CHECK_FALSE(has(own.out, house.chat));

    const Run listed =
        run(house.home, {"chats", "list", "--person", "alice", "--output-format", "json"});
    REQUIRE(listed.code == 0);
    const nlohmann::json body = nlohmann::json::parse(listed.out);
    CHECK(body["object"] == "chats.person_list");
    REQUIRE(body["data"].size() == 1);
    const nlohmann::json& row = body["data"][0];
    CHECK(row["object"] == "chat.meta");
    CHECK(row["id"] == house.chat);
    CHECK(row["person"] == house.alice.id);
    CHECK(row["backend"] == "mock");
    CHECK(row["turns"] == 1);
    CHECK(row["bytes"].get<std::uint64_t>() > 0);
    for (const std::string& text : {listed.out, listed.err}) {
        CHECK_FALSE(has(text, "ALICE-PRIVATE-63B"));
        CHECK_FALSE(has(text, "ALICE-TITLE-63B"));
        CHECK_FALSE(has(text, "ALICE-NAME-63B"));
    }
    // The text form says the same facts, and `all` the owner's too.
    const Run text = run(house.home, {"chats", "list", "--person", "all"});
    REQUIRE(text.code == 0);
    CHECK(has(text.out, house.chat));
    CHECK(has(text.out, "20261206-090000-0000"));
    CHECK_FALSE(has(text.out, "ALICE-PRIVATE-63B"));
    CHECK_FALSE(has(text.out, "ALICE-TITLE-63B"));
    // Nobody by that name.
    const Run nobody = run(house.home, {"chats", "list", "--person", "zed"});
    CHECK(nobody.code != 0);
    CHECK(has(nobody.err, "no person named 'zed'"));
}

TEST_CASE("task list --person shows a member's tasks as metadata, never the goal",
          "[cli][people][63b]") {
    const Household house;
    const Run own = run(house.home, {"task", "list", "--output-format", "json"});
    REQUIRE(own.code == 0);
    CHECK_FALSE(has(own.out, house.task));

    const Run listed =
        run(house.home, {"task", "list", "--person", "Alice", "--output-format", "json"});
    REQUIRE(listed.code == 0);
    const nlohmann::json body = nlohmann::json::parse(listed.out);
    CHECK(body["object"] == "tasks.person_list");
    REQUIRE(body["data"].size() == 1);
    CHECK(body["data"][0]["object"] == "task.meta");
    CHECK(body["data"][0]["id"] == house.task);
    CHECK(body["data"][0]["backend"] == "mock");
    CHECK_FALSE(has(listed.out, "ALICE-GOAL-63B"));
    const Run text = run(house.home, {"task", "list", "--person", "alice"});
    REQUIRE(text.code == 0);
    CHECK(has(text.out, house.task));
    CHECK_FALSE(has(text.out, "ALICE-GOAL-63B"));
}

TEST_CASE("chats and task list refuse --person to a member's own process", "[cli][people][63b]") {
    const Household house;
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{.device = "Alice's phone",
                                           .scope = house.alice.access,
                                           .kind = "device",
                                           .person = house.alice.id,
                                           .held = true},
            house.home.home(), error);
    REQUIRE(file != nullptr);
    const std::string grant = file->path().string();
    for (const std::vector<std::string>& line :
         {std::vector<std::string>{"--scope-file", grant, "chats", "list", "--person", "all"},
          std::vector<std::string>{"--scope-file", grant, "task", "list", "--person", "all"}}) {
        const Run refused = run(house.home, line);
        CHECK(refused.code != 0);
        CHECK(has(refused.err, "--person is the owner's"));
    }
    // Her own listing is hers alone.
    const Run hers =
        run(house.home, {"--scope-file", grant, "chats", "list", "--output-format", "json"});
    REQUIRE(hers.code == 0);
    CHECK(has(hers.out, house.chat));
    CHECK_FALSE(has(hers.out, "20261206-090000-0000"));
    const Run tasks =
        run(house.home, {"--scope-file", grant, "task", "list", "--output-format", "json"});
    REQUIRE(tasks.code == 0);
    CHECK(has(tasks.out, house.task));
}

TEST_CASE("people remove deletes the member's root with their credentials", "[cli][people][63b]") {
    const Household house;
    const std::filesystem::path root = apogee::harness::person_home(house.alice.id);
    REQUIRE(std::filesystem::exists(root));
    const Run removed = run(house.home, {"people", "remove", "Alice", "--yes"});
    REQUIRE(removed.code == 0);
    CHECK(has(removed.err + removed.out, "everything kept of theirs"));
    CHECK_FALSE(std::filesystem::exists(root));
}

TEST_CASE("another member cannot attach to, halt, cancel, resume or read a member's task",
          "[cli][people][63b]") {
    Household house;
    REQUIRE(run(house.home, {"people", "add", "Bob"}).code == 0);
    const apogee::secrets::Person bob =
        *apogee::secrets::PeopleRegistry{apogee::secrets::people_path(house.home.config_path())}
             .by_name("Bob");
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(apogee::httpserver::ScopeGrant{.device = "Bob's phone",
                                                                            .scope = bob.access,
                                                                            .kind = "device",
                                                                            .person = bob.id,
                                                                            .held = true},
                                             house.home.home(), error);
    REQUIRE(file != nullptr);
    const std::string grant = file->path().string();
    for (const char* verb : {"halt", "cancel", "status"}) {
        INFO(verb);
        const Run refused = run(house.home, {"--scope-file", grant, "task", verb, house.task});
        CHECK(refused.code != 0);
        CHECK_FALSE(has(refused.out + refused.err, "ALICE-GOAL-63B"));
    }
    const Run listed =
        run(house.home, {"--scope-file", grant, "task", "list", "--output-format", "json"});
    REQUIRE(listed.code == 0);
    CHECK_FALSE(has(listed.out, house.task));
    // Attaching over the network looks in the caller's person's folder alone.
    const auto attach = [&](const std::string& person) {
        return apogee::commands::attach_task_stream(
            house.task, 0, [](std::string_view) { return true; }, [] { return true; },
            apogee::harness::tasks_dir_of(person));
    };
    CHECK_FALSE(attach(bob.id).empty());
    CHECK(attach(house.alice.id).empty());
    // A served resume for bob looks in his folder: not there.
    apogee::commands::TaskRunRequest request;
    request.resuming = true;
    request.resume = house.task;
    request.grant = apogee::httpserver::ScopeGrant{
        .device = "Bob's phone", .kind = "device", .person = bob.id, .held = true};
    std::ostringstream events;
    std::ostringstream said;
    request.diagnostics = &said;
    CHECK(apogee::commands::run_task_events(apogee::commands::RootContext{}, {}, request, events) !=
          0);
    CHECK_FALSE(has(said.str(), "ALICE-GOAL-63B"));
    // 63d: in the same words as an id that does not exist.
    CHECK(has(said.str(), "no task '" + house.task + "' of yours"));
}

TEST_CASE("the owner sees a member's own notes and collections as counts and a size, never names",
          "[cli][people][63f]") {
    const apogee::testing::CliHome home{
        "models:\n  default: mock\nbackends:\n  mock:\n    type: "
        "mock\n"};
    std::string out;
    std::string err;
    REQUIRE(home.run({"people", "add", "Bob"}, &out, &err) == 0);
    const apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const std::string bob = people.by_name("Bob")->id;
    // Nothing kept yet: as before.
    REQUIRE(home.run({"people", "list", "--output-format", "json"}, &out, &err) == 0);
    const nlohmann::json before = nlohmann::json::parse(out);
    CHECK(before["data"][1]["kept"] ==
          nlohmann::json{{"notes", 0}, {"collections", 0}, {"collections_bytes", 0}});
    const std::filesystem::path root = home.home() / "people" / bob;
    std::filesystem::create_directories(root / "notes");
    std::filesystem::create_directories(root / "embeddings");
    std::ofstream{root / "notes" / "SECRETKEY.txt"} << "x";
    std::ofstream{root / "notes" / "other.txt"} << "y";
    std::ofstream{root / "embeddings" / "SECRETNAME.db"} << "12345";
    REQUIRE(home.run({"people", "list", "--output-format", "json"}, &out, &err) == 0);
    CHECK(nlohmann::json::parse(out)["data"][1]["kept"] ==
          nlohmann::json{{"notes", 2}, {"collections", 1}, {"collections_bytes", 5}});
    CHECK(out.find("SECRET") == std::string::npos);
    // The owner's own row carries none.
    CHECK_FALSE(nlohmann::json::parse(out)["data"][0].contains("kept"));
    REQUIRE(home.run({"people", "list"}, &out, &err) == 0);
    CHECK(out.find("Bob keeps 2 notes and 1 collection of their own (5 bytes)") !=
          std::string::npos);
    CHECK(out.find("SECRET") == std::string::npos);
}

TEST_CASE(
    "a member's file tools and shell are said in their own files folder, never the launch one",
    "[people][63c]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const Run added = run(home, {"people", "add", "bob"});
    REQUIRE(added.code == 0);
    const std::string launch = std::filesystem::current_path().string();
    const Run shell =
        run(home, {"people", "access", "bob", "--allow", "tools:write", "--allow", "tools:shell"});
    REQUIRE(shell.code == 0);
    const apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const std::string files = apogee::harness::files_dir_of(people.by_name("bob")->id).string();
    CHECK(has(shell.out, "files and notes under " + files));
    CHECK(has(shell.out, "can reach anything that account can, not only " + files));
    CHECK_FALSE(has(shell.out, "under " + launch + " "));
    CHECK_FALSE(has(shell.out, "under " + launch + ","));
}

// ---------------------------------------------------------------------------
// A person's grants (63d): their `always` answers, shown and forgotten.
// ---------------------------------------------------------------------------

namespace {

/// Alice's grants: two tools and a website whose name reads as contents.
std::filesystem::path plant_grants(const Household& house) {
    const std::filesystem::path path =
        apogee::secrets::grants_path(house.home.config_path(), house.alice.id);
    apogee::secrets::GrantsStore store{path};
    (void)store.add_tool("write_file");
    (void)store.add_tool("edit_file");
    (void)store.add_host("alice-secret-63d.example.com");
    return path;
}

/// Every audit line written so far.
std::string audit_text() {
    std::string out;
    std::error_code code;
    for (std::filesystem::directory_iterator it{apogee::harness::audit_dir(), code}, end;
         !code && it != end; it.increment(code)) {
        std::ifstream in{it->path()};
        out += std::string{std::istreambuf_iterator<char>{in}, {}};
    }
    return out;
}

}  // namespace

TEST_CASE("the owner sees a member's grants as tools and a website count, and clears them",
          "[cli][people][63d]") {
    const Household house;
    const std::filesystem::path path = plant_grants(house);

    const Run text = run(house.home, {"people", "grants", "Alice"});
    REQUIRE(text.code == 0);
    CHECK(has(text.out, "write_file"));
    CHECK(has(text.out, "edit_file"));
    CHECK(has(text.out, "1 website"));
    CHECK_FALSE(has(text.out, "alice-secret-63d"));

    const Run json = run(house.home, {"people", "grants", "Alice", "--json"});
    REQUIRE(json.code == 0);
    const nlohmann::json body = nlohmann::json::parse(json.out);
    CHECK(body["person"] == "Alice");
    REQUIRE(body["tools"].size() == 2);
    CHECK(body["tools"][0]["name"] == "write_file");
    CHECK(body["websites"] == 1);
    CHECK_FALSE(body.contains("hosts"));
    CHECK_FALSE(has(json.out, "alice-secret-63d"));

    // A website is never forgotten by name by anyone but her: that would
    // tell the owner whether she had it.
    const Run by_name =
        run(house.home, {"people", "grants", "Alice", "--forget", "alice-secret-63d.example.com"});
    CHECK(by_name.code != 0);
    CHECK(has(by_name.err, "--forget-all"));
    const Run forgot = run(house.home, {"people", "grants", "Alice", "--forget", "write_file"});
    REQUIRE(forgot.code == 0);
    CHECK(has(forgot.out, "forgot write_file"));
    CHECK_FALSE(apogee::secrets::GrantsStore{path}.load().has_tool("write_file"));
    const Run missing = run(house.home, {"people", "grants", "Alice", "--forget", "write_file"});
    CHECK(missing.code != 0);

    const Run cleared = run(house.home, {"people", "grants", "Alice", "--forget-all"});
    REQUIRE(cleared.code == 0);
    CHECK_FALSE(std::filesystem::exists(path));
    const std::string audited = audit_text();
    CHECK(has(audited, "people grants forget"));
    CHECK_FALSE(has(audited, "alice-secret-63d"));

    // The owner's own, at the server's prompt: none, said plainly.
    const Run mine = run(house.home, {"people", "grants"});
    REQUIRE(mine.code == 0);
    CHECK(has(mine.out, "no standing answers"));
    CHECK(run(house.home, {"people", "grants", "Nobody"}).code != 0);

    // Removing her removes them with her (63a's cascade).
    (void)plant_grants(house);
    REQUIRE(std::filesystem::exists(path));
    REQUIRE(run(house.home, {"people", "remove", "Alice", "--yes"}).code == 0);
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("a member sees and forgets their own grants in full, and never another's",
          "[cli][people][63d]") {
    Household house;
    const std::filesystem::path path = plant_grants(house);
    REQUIRE(run(house.home, {"people", "add", "Bob"}).code == 0);
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{.device = "Alice's phone",
                                           .scope = house.alice.access,
                                           .kind = "device",
                                           .person = house.alice.id,
                                           .held = true,
                                           .person_name = "Alice"},
            house.home.home(), error);
    REQUIRE(file != nullptr);
    const std::string grant = file->path().string();
    const Run own = run(house.home, {"--scope-file", grant, "people", "grants", "--json"});
    REQUIRE(own.code == 0);
    CHECK(has(own.out, "alice-secret-63d.example.com"));
    const Run other = run(house.home, {"--scope-file", grant, "people", "grants", "Bob"});
    CHECK(other.code != 0);
    CHECK(has(other.err, "your own"));
    // The owner's own device reaches its own person's alone, too.
    const std::unique_ptr<apogee::httpserver::ScopeFile> owners =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{.device = "Owner's phone", .kind = "device"},
            house.home.home(), error);
    REQUIRE(owners != nullptr);
    const Run reach =
        run(house.home, {"--scope-file", owners->path().string(), "people", "grants", "Alice"});
    CHECK(reach.code != 0);
    CHECK(has(reach.err, "server's own prompt"));
    CHECK_FALSE(has(reach.out + reach.err, "write_file"));
    const Run forgot = run(house.home, {"--scope-file", grant, "people", "grants", "--forget",
                                        "alice-secret-63d.example.com"});
    REQUIRE(forgot.code == 0);
    CHECK(apogee::secrets::GrantsStore{path}.load().hosts.empty());
}

// ---------------------------------------------------------------------------
// A dry run (63h): the access said, in words and JSON, and nothing written.
// ---------------------------------------------------------------------------

namespace {

/// Every path under the home, relative, with each file's bytes: what a dry
/// run must leave exactly as it found it.
std::string home_tree(const apogee::testing::CliHome& home) {
    std::string out;
    std::error_code code;
    for (std::filesystem::recursive_directory_iterator it{home.home(), code}, end;
         !code && it != end; it.increment(code)) {
        out += std::filesystem::relative(it->path(), home.home()).generic_string() + "\n";
        if (it->is_regular_file()) {
            std::ifstream in{it->path(), std::ios::binary};
            out += std::string{std::istreambuf_iterator<char>{in}, {}} + "\n";
        }
    }
    return out;
}

}  // namespace

TEST_CASE("people add --dry-run says the access and writes nothing", "[cli][people][63h]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const std::string before = home_tree(home);

    const Run said = run(home, {"people", "add", "bob", "--dry-run"});
    REQUIRE(said.code == 0);
    CHECK(has(said.out, "bob may use backends 'mock' and 'other'"));
    CHECK(has(said.out, "Apogee never shows you bob's chats"));
    CHECK(has(said.out, "nothing written"));
    CHECK(has(said.out, "apogee people add bob"));
    CHECK_FALSE(has(said.out, "added bob"));

    const Run json = run(home, {"people", "add", "bob", "--preset", "limited", "--allow",
                                "backend:other", "--dry-run", "--json"});
    REQUIRE(json.code == 0);
    const nlohmann::json body = nlohmann::json::parse(json.out);
    CHECK(body["object"] == "person");
    CHECK(body["name"] == "bob");
    CHECK(body["preset"] == "limited");
    CHECK(body["keeps"] == false);
    CHECK(body["edited"] == true);
    CHECK(body["id"].is_null());
    CHECK(body["added_at"].is_null());
    CHECK(body["dry_run"] == true);
    CHECK(has(body["words"].get<std::string>(), "bob may use"));
    CHECK(has(body["disk"].get<std::string>(), "Apogee never shows you bob's chats"));
    const Run machine = run(home, {"people", "add", "bob", "--dry-run", "--output-format", "json"});
    REQUIRE(machine.code == 0);
    CHECK(nlohmann::json::parse(machine.out)["dry_run"] == true);

    // Refused as the write is: no words of access.
    REQUIRE(run(home, {"people", "add", "carol"}).code == 0);
    const std::string written = home_tree(home);
    for (const std::vector<std::string>& args : std::vector<std::vector<std::string>>{
             {"people", "add", "dan", "--allow", "backend:sub", "--dry-run"},
             {"people", "add", "owner", "--dry-run"},
             {"people", "add", "CAROL", "--dry-run"},
             {"people", "add", "eve", "--preset", "admin", "--dry-run"}}) {
        const Run refused = run(home, args);
        CHECK(refused.code != 0);
        CHECK_FALSE(has(refused.out, "may use"));
    }
    CHECK(home_tree(home) == written);
    // The preview's keys are the write's, key for key.
    const Run real = run(home, {"people", "add", "frank", "--json"});
    REQUIRE(real.code == 0);
    nlohmann::json keys = nlohmann::json::parse(real.out);
    for (auto it = body.begin(); it != body.end(); ++it) {
        INFO(it.key());
        CHECK(keys.contains(it.key()) != (it.key() == "dry_run"));
        keys.erase(it.key());
    }
    CHECK(keys.empty());
    // The previews before the first write left the home as it was.
    CHECK(before.find("people.json") == std::string::npos);
    CHECK(has(written, "people.json"));
}

TEST_CASE("a dry run on a fresh home creates no file, folder or audit row", "[cli][people][63h]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    const std::string before = home_tree(home);
    REQUIRE(run(home, {"people", "add", "bob", "--dry-run"}).code == 0);
    REQUIRE(run(home, {"people", "add", "bob", "--dry-run", "--json"}).code == 0);
    CHECK(home_tree(home) == before);
    CHECK_FALSE(std::filesystem::exists(apogee::secrets::people_path(home.config_path())));
}

TEST_CASE("people access --dry-run says the change and writes nothing", "[cli][people][63h]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    REQUIRE(run(home, {"people", "add", "bob"}).code == 0);
    const std::filesystem::path file = apogee::secrets::people_path(home.config_path());
    const std::string before = home_tree(home);
    const std::string audit_before = audit_text();

    const Run said = run(home, {"people", "access", "bob", "--allow", "tools:edit", "--dry-run"});
    REQUIRE(said.code == 0);
    CHECK(has(said.out, "bob may use"));
    CHECK(has(said.out, "edit"));
    CHECK(has(said.out, "nothing written"));
    CHECK_FALSE(has(said.out, "applies now"));

    const Run json = run(home, {"people", "access", "bob", "--allow", "tools:edit", "--dry-run",
                                "--output-format", "json"});
    REQUIRE(json.code == 0);
    const nlohmann::json body = nlohmann::json::parse(json.out);
    CHECK(body["dry_run"] == true);
    CHECK(body["changed"] == true);
    CHECK(body["edited"] == true);
    CHECK(body["name"] == "bob");
    CHECK_FALSE(body["id"].get<std::string>().empty());
    const nlohmann::json tools = body["access"]["tools"];
    CHECK(std::find(tools.begin(), tools.end(), "edit") != tools.end());

    // Nothing to change: said so, still nothing written.
    const Run same = run(home, {"people", "access", "bob", "--dry-run", "--json"});
    REQUIRE(same.code == 0);
    CHECK(nlohmann::json::parse(same.out)["changed"] == false);

    // A refusal is the write's.
    const Run refused =
        run(home, {"people", "access", "bob", "--allow", "command:devices list", "--dry-run"});
    CHECK(refused.code != 0);
    const Run nobody = run(home, {"people", "access", "zed", "--dry-run"});
    CHECK(nobody.code != 0);

    CHECK(home_tree(home) == before);
    CHECK(audit_text() == audit_before);
    // The write itself still writes.
    REQUIRE(run(home, {"people", "access", "bob", "--allow", "tools:edit"}).code == 0);
    CHECK(home_tree(home) != before);
}

TEST_CASE("people add and access complete --dry-run", "[cli][people][63h][complete]") {
    const apogee::testing::CliHome home{std::string{kConfig}};
    for (const char* verb : {"add", "access"}) {
        INFO(verb);
        const Run offered = run(home, {"__complete", "people", verb, "bob", "--dr"});
        REQUIRE(offered.code == 0);
        CHECK(has(offered.out, "--dry-run"));
    }
}
