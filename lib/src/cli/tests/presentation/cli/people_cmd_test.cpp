#include "cli/people_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "secrets/devices.h"
#include "secrets/people.h"
#include "support/cli_home.h"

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
