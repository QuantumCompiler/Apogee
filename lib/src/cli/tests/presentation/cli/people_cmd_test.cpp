#include "cli/people_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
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
