#include "cli/datasets.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/app_view.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/assets.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "contracts/suggested_command.h"
#include "contracts/types.h"
#include "httpserver/scope_file.h"
#include "logger/session.h"
#include "secrets/people.h"
#include "support/env_guard.h"
#include "training/datasets.h"

/// `apogee datasets` on the scripted mock: create from the template, from
/// nothing and from the user's sessions with every filter; synth through a
/// teacher that must be named and must not be a vendor CLI, de-duplicating
/// and stopping at the bound, refusing an existing dataset; kits, list, info,
/// delete; prepare refusing on a pipe before the environment exists, naming
/// `apogee train setup`.
namespace {

using apogee::training::chat_line;

constexpr std::string_view kBatch =
    R"([{"prompt": "What is 15% of 240?", "completion": "36"},
        {"prompt": "what is 15% of 240?", "completion": "dup"},
        {"prompt": "If 3x = 21, what is x?", "completion": "7"}])";

void write(const std::filesystem::path& path, std::string_view content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << content;
}

std::string bytes(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Every entry's name in `folder`, sorted: a refusal that wrote nothing
/// leaves it as it was, temporary files included.
std::vector<std::string> entries(const std::filesystem::path& folder) {
    std::vector<std::string> names;
    std::error_code code;
    for (const auto& entry : std::filesystem::directory_iterator(folder, code)) {
        names.push_back(entry.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

/// The last line `err` holds, without its newline.
std::string last_line(const std::string& err) {
    std::string text = err;
    while (!text.empty() && text.back() == '\n') {
        text.pop_back();
    }
    const std::size_t start = text.rfind('\n');
    return start == std::string::npos ? text : text.substr(start + 1);
}

std::string script_of(std::string_view text, bool metered = false) {
    nlohmann::json script{{"turns", nlohmann::json::array({{{"text", std::string{text}}}})}};
    if (metered) {
        script["metered"] = true;
    }
    return script.dump();
}

/// The home: the temp directory itself, or a folder below it (CLI-M55), so
/// a name that climbs out of the datasets folder still lands inside the
/// temp directory.
struct Home {
    std::filesystem::path at;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return at;
    }
};

struct Fixture {
    apogee::testing::TempDir tmp{"datasets-cli-" + std::to_string(std::random_device{}())};
    Home home;
    apogee::testing::EnvGuard guard;
    std::filesystem::path config_path;

    explicit Fixture(const std::filesystem::path& below = {})
        : home{below.empty() ? tmp.path() : tmp.path() / below},
          guard{"APOGEE_HOME", home.path().string()},
          config_path{home.path() / "config" / "config.yaml"} {
        write(home.path() / "teacher.json", script_of(kBatch));
        write(home.path() / "metered.json", script_of(kBatch, true));
        write(home.path() / "prose.json", script_of("I only speak prose."));
        std::string config = "models:\n  default: teacher\nbackends:\n";
        config += "  teacher:\n    type: mock\n    model_path: " +
                  (home.path() / "teacher.json").string() + "\n";
        config +=
            "  paid:\n    type: mock\n    model_path: " + (home.path() / "metered.json").string() +
            "\n";
        config +=
            "  prose:\n    type: mock\n    model_path: " + (home.path() / "prose.json").string() +
            "\n";
        config += "  vendor:\n    type: claude-cli\n";
        write(config_path, config);
        REQUIRE(apogee::harness::seed_data_directory(home.path()).ok());
    }

    int run(const std::vector<std::string>& args, std::string* out = nullptr,
            std::string* err = nullptr, std::string_view input = {}) const {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::istringstream fed{std::string{input}};
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        try {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<std::string> full{"--config", config_path.string()};
            full.insert(full.end(), args.begin(), args.end());
            std::vector<const char*> argv{"apogee"};
            for (const std::string& arg : full) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        } catch (...) {
            std::cout.rdbuf(old_out);
            std::cerr.rdbuf(old_err);
            std::cin.rdbuf(old_in);
            throw;
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        if (out != nullptr) {
            *out = captured_out.str();
        }
        if (err != nullptr) {
            *err = captured_err.str();
        }
        return code;
    }

    [[nodiscard]] std::filesystem::path dataset(std::string_view name) const {
        return home.path() / "training" / "datasets" / (std::string{name} + ".jsonl");
    }

    void save_session(std::string backend, std::string started_at,
                      std::vector<apogee::harness::ChatMessage> messages) const {
        apogee::logger::Session session;
        session.chat_id = apogee::logger::new_chat_id();
        session.backend = std::move(backend);
        session.started_at = std::move(started_at);
        session.messages = std::move(messages);
        apogee::logger::save(session);
    }
};

}  // namespace

TEST_CASE("datasets create scaffolds the template, refuses a duplicate, overwrites on --force",
          "[commands][datasets][create]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "create", "starter"}, &out, &err) == 0);
    CHECK(out.find("2 example(s)") != std::string::npos);
    const std::vector<std::string> expected = apogee::training::template_lines();
    CHECK(bytes(fixture.dataset("starter")) == expected[0] + "\n" + expected[1] + "\n");

    CHECK(fixture.run({"datasets", "create", "starter"}, &out, &err) == 1);
    CHECK(err.find("already exists") != std::string::npos);
    CHECK(err.find("--force") != std::string::npos);

    REQUIRE(fixture.run({"datasets", "create", "starter", "--from", "empty", "--force"}, &out,
                        &err) == 0);
    CHECK(bytes(fixture.dataset("starter")).empty());
    CHECK(out.find("0 example(s)") != std::string::npos);

    CHECK(fixture.run({"datasets", "create", "x", "--from", "chat-logs"}, &out, &err) == 1);
    CHECK(err.find("--from must be") != std::string::npos);
    CHECK(fixture.run({"datasets", "create", "../escape"}, &out, &err) == 1);
}

TEST_CASE("datasets create --from sessions mines completed exchanges with the filters",
          "[commands][datasets][sessions]") {
    using apogee::harness::ChatMessage;
    const Fixture fixture;
    fixture.save_session("teacher", "2026-09-19T10:00:00Z",
                         {ChatMessage::user("What is 2+2?"), ChatMessage::assistant("4"),
                          ChatMessage::user("unanswered")});
    fixture.save_session("paid", "2026-09-01T10:00:00Z",
                         {ChatMessage::user("Q"), ChatMessage::assistant("A")});
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "create", "mine", "--from", "sessions"}, &out, &err) == 0);
    CHECK(out.find("2 example(s) from 2 session(s), 1 exchange(s) skipped") != std::string::npos);
    const std::string content = bytes(fixture.dataset("mine"));
    CHECK(content.find(chat_line("What is 2+2?", "4")) != std::string::npos);
    CHECK(content.find(chat_line("Q", "A")) != std::string::npos);

    REQUIRE(
        fixture.run({"datasets", "create", "paid-only", "--from", "sessions", "--backend", "paid"},
                    &out, &err) == 0);
    CHECK(bytes(fixture.dataset("paid-only")) == chat_line("Q", "A") + "\n");

    REQUIRE(
        fixture.run({"datasets", "create", "recent", "--from", "sessions", "--since", "2026-09-10"},
                    &out, &err) == 0);
    CHECK(bytes(fixture.dataset("recent")) == chat_line("What is 2+2?", "4") + "\n");

    CHECK(fixture.run({"datasets", "create", "bad", "--from", "sessions", "--since", "soon"}, &out,
                      &err) == 1);
    CHECK(err.find("--since: invalid date") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("bad")));
}

TEST_CASE("datasets synth's next step is rendered, and a dash-led name is never made",
          "[commands][datasets][synth][M48][M56]") {
    // CLI-M48 rendered the hint, so `--dataset -x` would parse whole (the
    // renderer's own table holds a dash-led option value bare); since
    // CLI-M56 synth refuses `-x` before the teacher, so a plain name's line,
    // today's bytes, is the one this verb prints.
    const Fixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "synth", "--teacher", "teacher", "--kit", "reasoning", "--count",
                       "1", "--", "-x"},
                      &out, &err) == 1);
    CHECK(out.empty());
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("-x")));
    REQUIRE(fixture.run({"datasets", "synth", "plain", "--teacher", "teacher", "--kit", "reasoning",
                         "--count", "1"},
                        &out, &err) == 0);
    CHECK(out.find("Train on it with:  apogee train run <snapshot> --dataset plain\n") !=
          std::string::npos);
}

TEST_CASE("datasets synth distils through a named teacher, de-duplicates, and stops at the bound",
          "[commands][datasets][synth]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "synth", "maths", "--teacher", "teacher", "--kit", "reasoning",
                         "--count", "2"},
                        &out, &err) == 0);
    INFO(err);
    CHECK(out.find("2 example(s)") != std::string::npos);
    CHECK(bytes(fixture.dataset("maths")) == chat_line("What is 15% of 240?", "36") + "\n" +
                                                 chat_line("If 3x = 21, what is x?", "7") + "\n");
    // The mock is not an API backend: one batch in flight.
    CHECK(err.find("1 batch(es) in flight") != std::string::npos);

    // The same teacher can only ever produce these two: asked for more, the
    // run ends at the call bound with what it got rather than spinning.
    REQUIRE(fixture.run({"datasets", "synth", "more", "--teacher", "teacher", "--kit", "reasoning",
                         "--count", "5"},
                        &out, &err) == 0);
    CHECK(out.find("2 example(s)") != std::string::npos);
    CHECK(out.find("batch(es) skipped") == std::string::npos);

    CHECK(fixture.run({"datasets", "synth", "maths", "--teacher", "teacher", "--kit", "reasoning"},
                      &out, &err) == 1);
    CHECK(err.find("already exists") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "synth", "maths", "--teacher", "teacher", "--kit", "reasoning",
                         "--count", "1", "--force"},
                        &out, &err) == 0);
    CHECK(bytes(fixture.dataset("maths")) == chat_line("What is 15% of 240?", "36") + "\n");
}

TEST_CASE(
    "datasets synth refuses an unknown teacher, a vendor CLI, an unknown kit, and a "
    "teacher that never produces; a metered teacher is fine because it was named",
    "[commands][datasets][synth][policy]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "synth", "a", "--teacher", "nope", "--kit", "reasoning"}, &out,
                      &err) == 1);
    CHECK(err.find("'nope' is not a configured backend") != std::string::npos);

    CHECK(fixture.run({"datasets", "synth", "a", "--teacher", "vendor", "--kit", "reasoning"}, &out,
                      &err) == 1);
    CHECK(err.find("vendor-CLI backend") != std::string::npos);

    CHECK(fixture.run({"datasets", "synth", "a", "--teacher", "teacher", "--kit", "nokit"}, &out,
                      &err) == 1);
    CHECK(err.find("no kit named 'nokit'") != std::string::npos);

    // A kit that parses but cannot gate is refused by name, before any call.
    write(fixture.home.path() / "training" / "kits" / "noeval.yaml",
          "name: noeval\nsynth:\n  system: teach\neval: []\n");
    CHECK(fixture.run({"datasets", "synth", "a", "--teacher", "teacher", "--kit", "noeval"}, &out,
                      &err) == 1);
    CHECK(err.find("kit 'noeval': at least one eval item") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("a")));

    CHECK(fixture.run({"datasets", "synth", "a", "--teacher", "prose", "--kit", "reasoning",
                       "--count", "1"},
                      &out, &err) == 1);
    CHECK(err.find("no usable examples") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("a")));

    REQUIRE(fixture.run({"datasets", "synth", "a", "--teacher", "paid", "--kit", "reasoning",
                         "--count", "1"},
                        &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.dataset("a")));
}

TEST_CASE("datasets kits, list, info and delete", "[commands][datasets][listing]") {
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "kits"}, &out, &err) == 0);
    CHECK(out.find("instruction-following") != std::string::npos);
    CHECK(out.find("reasoning") != std::string::npos);
    CHECK(out.find("structured-output") != std::string::npos);
    CHECK(out.find("summarization") != std::string::npos);
    CHECK(out.find("tool-use") == std::string::npos);

    REQUIRE(fixture.run({"datasets", "list"}, &out, &err) == 0);
    CHECK(out.find("no datasets") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "create", "one"}, &out, &err) == 0);
    REQUIRE(fixture.run({"datasets", "list"}, &out, &err) == 0);
    CHECK(out.find("one") != std::string::npos);
    CHECK(out.find("chat") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "info", "one"}, &out, &err) == 0);
    CHECK(out.find("lines:  2") != std::string::npos);
    CHECK(fixture.run({"datasets", "info", "two"}, &out, &err) == 1);

    REQUIRE(fixture.run({"datasets", "delete", "one"}, &out, &err) == 0);
    CHECK(out.find("--yes") != std::string::npos);
    CHECK(std::filesystem::exists(fixture.dataset("one")));
    REQUIRE(fixture.run({"datasets", "delete", "one", "-y"}, &out, &err) == 0);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("one")));
    CHECK(fixture.run({"datasets", "delete", "one", "-y"}, &out, &err) == 1);
}

TEST_CASE("datasets info and delete take a name, never a path: nothing outside the folder is read",
          "[commands][datasets][M55]") {
    // CLI-M55's bug as a fixture: the home three levels down, so
    // `../../../victim` is `<tmp>/l1/l2/l3/victim.jsonl` -- removed, with
    // `removed.` and exit 0, before the read rule.
    const Fixture fixture{std::filesystem::path{"l1"} / "l2" / "l3" / "home"};
    const std::filesystem::path datasets = fixture.home.path() / "training" / "datasets";
    const std::filesystem::path victim = fixture.tmp.path() / "l1" / "l2" / "l3" / "victim.jsonl";
    const std::filesystem::path absolute = fixture.tmp.path() / "abs" / "victim.jsonl";
    const std::filesystem::path inner = datasets / "sub" / "inner.jsonl";
    const std::string line = chat_line("q", "a") + "\n";
    for (const std::filesystem::path& file : {victim, absolute, inner}) {
        write(file, line);
    }
    const auto refuses = [&fixture, &line](const std::vector<std::string>& names,
                                           const std::vector<std::filesystem::path>& kept) {
        for (const std::string& name : names) {
            INFO(name);
            const std::string said =
                "apogee datasets: '" + name + "' is not a dataset name -- a name, never a path\n";
            std::string out;
            std::string err;
            CHECK(fixture.run({"datasets", "info", "--", name}, &out, &err) == 1);
            CHECK(err == said);
            CHECK(out.empty());
            CHECK(fixture.run({"datasets", "delete", "--yes", "--", name}, &out, &err) == 1);
            CHECK(err == said);
            CHECK(out.find("will remove:") == std::string::npos);
            for (const std::filesystem::path& file : kept) {
                INFO(file.string());
                REQUIRE(std::filesystem::exists(file));
                CHECK(bytes(file) == line);
            }
        }
    };
    const std::string absolute_name = (fixture.tmp.path() / "abs" / "victim").string();
    refuses({"../../../victim", absolute_name, "sub/inner"}, {victim, absolute, inner});

    // The same with no datasets folder at all.
    std::filesystem::remove_all(datasets);
    refuses({"../../../victim", absolute_name}, {victim, absolute});
}

TEST_CASE("every listed dataset reads and deletes by its listed name",
          "[commands][datasets][M55]") {
    // The read rule refuses only what can leave the folder, so the names the
    // full-screen shell and the Mac app pass from `datasets list` all reach
    // the verb -- a dash-led one after `--`.
    const Fixture fixture;
    std::vector<std::string> names{"my set", "café", ".hidden",
                                   "a..b",   "-h",   std::string(130, 'n')};
#ifndef _WIN32
    names.emplace_back("a:b");
#endif
    for (const std::string& name : names) {
        write(fixture.dataset(name), chat_line("q", "a") + "\n");
    }
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "list"}, &out, &err) == 0);
    const std::string listed = out;
    for (const std::string& name : names) {
        INFO(name);
        CHECK(listed.find(name) != std::string::npos);
        CHECK(fixture.run({"datasets", "info", "--", name}, &out, &err) == 0);
        CHECK(out.find("lines:  1") != std::string::npos);
        CHECK(fixture.run({"datasets", "delete", "--yes", "--", name}, &out, &err) == 0);
        CHECK(out.find("removed.") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(fixture.dataset(name)));
    }
#ifndef _WIN32
    // A `\` is refused on every platform (the item's default), so a
    // hand-placed POSIX `back\slash.jsonl` stops reading here and stays.
    write(fixture.dataset("back\\slash"), "{}\n");
    CHECK(fixture.run({"datasets", "info", "--", "back\\slash"}, &out, &err) == 1);
    CHECK(err.find("is not a dataset name -- a name, never a path") != std::string::npos);
    CHECK(fixture.run({"datasets", "delete", "--yes", "--", "back\\slash"}, &out, &err) == 1);
    CHECK(std::filesystem::exists(fixture.dataset("back\\slash")));
#endif
    // Guards: create's names and the preview without --yes are today's.
    REQUIRE(fixture.run({"datasets", "create", "--from", "empty", "ok"}, &out, &err) == 0);
    REQUIRE(fixture.run({"datasets", "delete", "ok"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.dataset("ok")));
}

TEST_CASE("datasets synth asks the create rule before the existence check, the kit and the teacher",
          "[commands][datasets][synth][M55]") {
    // `prose` yields nothing usable, so a teacher that ran ends `no usable
    // examples`; refused first, the teacher is never called.
    const Fixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "synth", "--teacher", "prose", "--kit", "reasoning", "--count",
                       "1", "--", "my set"},
                      &out, &err) == 1);
    CHECK(err ==
          "apogee datasets: 'my set' is not a dataset name: letters, digits, '-', '_' and '.', "
          "at most 128 bytes\n");
    CHECK(err.find("[synth] teacher") == std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("my set")));

    // An existing file reached by a climb (the home's own `outside.jsonl`)
    // is never "already exists": the name is refused before the store is
    // asked -- in the read rule's words, which the create rule keeps
    // (CLI-M56).
    write(fixture.home.path() / "outside.jsonl", "{}\n");
    CHECK(fixture.run(
              {"datasets", "synth", "--teacher", "prose", "--kit", "nokit", "--", "../../outside"},
              &out, &err) == 1);
    CHECK(err ==
          "apogee datasets: '../../outside' is not a dataset name -- a name, never a "
          "path\n");
    CHECK(err.find("already exists") == std::string::npos);
    CHECK(err.find("no kit named") == std::string::npos);
}

TEST_CASE("a new dataset name some verb would misread is refused at create, and nothing is written",
          "[commands][datasets][create][M56]") {
    // CLI-M56's bug as a fixture: each of these exited 0 and wrote
    // `<n>.jsonl` -- `-h` a name every verb reads as its help flag, `CON` a
    // Windows device, `x.eval` the eval-suite slot, `x.jsonl.jsonl` the
    // dataset `x`.
    const Fixture fixture;
    const std::filesystem::path folder = fixture.home.path() / "training" / "datasets";
    std::filesystem::create_directories(folder);
    const std::string dash = "it starts with '-', which every verb reads as an option";
    const std::string device = "is a Windows device name";
    const std::string slot = "is the eval-suite slot 'train eval --suite x' reads";
    const std::string doubled = "one '.jsonl' is dropped, and 'x.jsonl' would be the dataset 'x'";
    const std::vector<std::pair<std::string, std::string>> refused{
        {"-h", dash},
        {"CON", device},
        {"con", device},
        {"con.txt", device},
        {"Lpt1", device},
        {"x.eval", slot},
        {"x.EVAL", "is the eval-suite slot"},
        {"x.jsonl.jsonl", doubled}};
    const auto refuses = [&fixture, &folder](const std::string& name, const std::string& clause,
                                             const std::vector<std::string>& extra = {}) {
        INFO(name);
        const std::vector<std::string> before = entries(folder);
        std::string out;
        std::string err;
        std::vector<std::string> line{"datasets", "create", "--from", "empty"};
        line.insert(line.end(), extra.begin(), extra.end());
        line.insert(line.end(), {"--", name});
        CHECK(fixture.run(line, &out, &err) == 1);
        const std::string said = last_line(err);
        CHECK(said.starts_with("apogee datasets: '" + name + "' is not a dataset name: "));
        CHECK(said.find(clause) != std::string::npos);
        CHECK(said.find("already exists") == std::string::npos);
        CHECK(out.empty());
        CHECK(entries(folder) == before);
    };
    for (const auto& [name, clause] : refused) {
        refuses(name, clause);
    }
    // `x.jsonl.jsonl` names the dataset `x`, whether or not it exists: with
    // `x` present, refused in the rule's words, not "already exists", and
    // `x.jsonl` untouched, `--force` or not.
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"datasets", "create", "x"}, &out, &err) == 0);
    const std::string kept = bytes(fixture.dataset("x"));
    refuses("x.jsonl.jsonl", doubled);
    refuses("x.jsonl.jsonl", doubled, {"--force"});
    CHECK(bytes(fixture.dataset("x")) == kept);

    // The rule binds `--force` over a file whose name it refuses: the file
    // is left as it was, and `datasets delete --yes -- -h` is the way out.
    write(fixture.dataset("-h"), chat_line("q", "a") + "\n");
    refuses("-h", dash, {"--force"});
    CHECK(bytes(fixture.dataset("-h")) == chat_line("q", "a") + "\n");

    // No new `x` is offered as an eval suite (a hand-placed one is: the
    // completion reads the folder).
    REQUIRE(fixture.run({"__complete", "train", "eval", "--suite", ""}, &out, &err) == 0);
    CHECK(("\n" + out).find("\nx\n") == std::string::npos);
    write(folder / "y.eval.jsonl", "{\"prompt\": \"p\", \"expected\": \"e\"}\n");
    REQUIRE(fixture.run({"__complete", "train", "eval", "--suite", ""}, &out, &err) == 0);
    CHECK(("\n" + out).find("\ny\n") != std::string::npos);
}

TEST_CASE("the names today's rule takes still create, and every existing odd name still reads",
          "[commands][datasets][create][M56]") {
    // Guards: what created before still creates, a 129-byte name is refused
    // as before, and a dataset already on disk keeps reading and deleting
    // through CLI-M55's read rule, whatever the create rule says of its name.
    const Fixture fixture;
    std::string out;
    std::string err;
    for (const std::string& name :
         {std::string{"a..b"}, std::string(128, 'a'), std::string{"my-set_1.v2"}}) {
        INFO(name);
        CHECK(fixture.run({"datasets", "create", "--from", "empty", "--", name}, &out, &err) == 0);
        CHECK(std::filesystem::exists(fixture.dataset(name)));
    }
    // One `.jsonl` is dropped: `x.jsonl` is the dataset `x`, as today.
    CHECK(fixture.run({"datasets", "create", "--from", "empty", "x.jsonl"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.dataset("x")));
    CHECK(fixture.run({"datasets", "create", "--from", "empty", std::string(129, 'a')}, &out,
                      &err) == 1);
    CHECK(last_line(err).find("at most 128 bytes") != std::string::npos);
    // `--force` over a plain name still overwrites.
    REQUIRE(fixture.run({"datasets", "create", "starter"}, &out, &err) == 0);
    REQUIRE(fixture.run({"datasets", "create", "--force", "--from", "empty", "starter"}, &out,
                        &err) == 0);
    CHECK(bytes(fixture.dataset("starter")).empty());

    std::vector<std::string> existing{"-h", "x.eval"};
#ifndef _WIN32
    // Windows keeps no file named `CON`, which is why new ones are refused.
    existing.emplace_back("CON");
#endif
    for (const std::string& name : existing) {
        INFO(name);
        write(fixture.dataset(name), chat_line("q", "a") + "\n");
        CHECK(fixture.run({"datasets", "info", "--", name}, &out, &err) == 0);
        CHECK(out.find("lines:  1") != std::string::npos);
        CHECK(fixture.run({"datasets", "delete", "--yes", "--", name}, &out, &err) == 0);
        CHECK_FALSE(std::filesystem::exists(fixture.dataset(name)));
    }
}

TEST_CASE("datasets synth refuses a name some verb would misread before the kit and the teacher",
          "[commands][datasets][synth][M56]") {
    // Today `synth -- -h` called the teacher once, wrote `-h.jsonl` and
    // printed its next step. The create rule is synth's first check, so the
    // refusal costs nothing: no `[synth]` line, nothing written.
    const Fixture fixture;
    const std::filesystem::path folder = fixture.home.path() / "training" / "datasets";
    std::filesystem::create_directories(folder);
    const std::vector<std::string> before = entries(folder);
    for (const std::string name : {"-h", "CON", "x.eval", "x.jsonl.jsonl"}) {
        INFO(name);
        std::string out;
        std::string err;
        CHECK(fixture.run({"datasets", "synth", "--teacher", "teacher", "--kit", "reasoning",
                           "--count", "1", "--", name},
                          &out, &err) == 1);
        CHECK(err == "apogee datasets: " + apogee::training::dataset_create_error(name) + "\n");
        CHECK(err.find("[synth]") == std::string::npos);
        CHECK(out.empty());
        CHECK(entries(folder) == before);
    }
    // `--force` over an existing `-h.jsonl` is refused too, its bytes kept.
    write(fixture.dataset("-h"), "{}\n");
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "synth", "--force", "--teacher", "teacher", "--kit", "reasoning",
                       "--count", "1", "--", "-h"},
                      &out, &err) == 1);
    CHECK(err.find("it starts with '-'") != std::string::npos);
    CHECK(bytes(fixture.dataset("-h")) == "{}\n");
}

TEST_CASE("datasets prepare judges the name it derives before the environment, never an --out",
          "[commands][datasets][prepare][M56]") {
    // The fixture has no Python environment, so a name judged after it
    // would be refused as `train setup` first: these refuse before it, in
    // the create rule's words and `pass --out`.
    const Fixture fixture;
    const std::filesystem::path folder = fixture.home.path() / "training" / "datasets";
    std::filesystem::create_directories(folder);
    const std::vector<std::string> before = entries(folder);
    std::vector<std::pair<std::string, std::string>> sources{
        {"-h.csv", "'-h.jsonl' is not a dataset name: it starts with '-'"},
        {"x.eval.csv", "'x.eval.jsonl' is the eval-suite slot"},
        {"x.jsonl.csv", "'x.jsonl' would be the dataset 'x'"}};
#ifndef _WIN32
    // A source named `CON.csv` exists only off Windows.
    sources.emplace_back("CON.csv", "'CON' is a Windows device name");
#endif
    for (const auto& [file, clause] : sources) {
        INFO(file);
        const std::filesystem::path source = fixture.home.path() / "raw" / file;
        write(source, "prompt,completion\np,c\n");
        std::string out;
        std::string err;
        CHECK(fixture.run({"datasets", "prepare", source.string()}, &out, &err) == 1);
        const std::string said = last_line(err);
        CHECK(said.starts_with("apogee datasets: '"));
        CHECK(said.find(clause) != std::string::npos);
        CHECK(said.ends_with("; pass --out"));
        CHECK(err.find("train setup") == std::string::npos);
        CHECK(err.find("never touching the system Python") == std::string::npos);
        CHECK(entries(folder) == before);
    }
    // An explicit `--out` is a path, never judged by the rule: the run goes
    // on to the environment's refusal.
    const std::filesystem::path source = fixture.home.path() / "raw" / "-h.csv";
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "prepare", source.string(), "--out",
                       (fixture.home.path() / "-h.jsonl").string()},
                      &out, &err) == 1);
    CHECK(err.find("apogee train setup") != std::string::npos);
    CHECK(err.find("is not a dataset name") == std::string::npos);
}

TEST_CASE("datasets prepare refuses on a pipe until the environment exists, naming the command",
          "[commands][datasets][prepare][python]") {
    const Fixture fixture;
    write(fixture.home.path() / "raw.jsonl", "{\"prompt\": \"p\", \"completion\": \"c\"}\n");
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "prepare", (fixture.home.path() / "raw.jsonl").string()}, &out,
                      &err) == 1);
    CHECK(err.find("apogee train setup") != std::string::npos);
    CHECK(err.find("never touching the system Python") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("raw")));

    CHECK(fixture.run({"datasets", "prepare", (fixture.home.path() / "missing.csv").string()}, &out,
                      &err) == 1);
    CHECK(err.find("no such file") != std::string::npos);
}

TEST_CASE("the teacher resolution and the parallel rule", "[commands][datasets][teacher]") {
    apogee::harness::Config config = apogee::harness::parse_config(
        "backends:\n  api:\n    type: openai\n    api_key: k\n  local:\n    type: mock\n  cli:\n"
        "    type: gemini-cli\n",
        "<test>");
    apogee::commands::TeacherResolution api = apogee::commands::resolve_teacher(config, "api");
    CHECK(api.key == "api");
    CHECK(api.parallel_safe);
    CHECK(apogee::commands::effective_parallel(api, 4) == 4);
    CHECK(apogee::commands::effective_parallel(api, 0) == 1);
    CHECK(apogee::commands::effective_parallel(api, 99) == 16);
    apogee::commands::TeacherResolution local = apogee::commands::resolve_teacher(config, "local");
    CHECK(local.key == "local");
    CHECK_FALSE(local.parallel_safe);
    CHECK(apogee::commands::effective_parallel(local, 4) == 1);
    CHECK(apogee::commands::resolve_teacher(config, "cli").key.empty());
    CHECK(apogee::commands::resolve_teacher(config, "").error.find("--teacher") !=
          std::string::npos);
}

// --- M30: `datasets pull` streams as a job ------------------------------------------
//
// The pull's progress as events, the text run's words as notices, and where
// the dataset landed last -- over a scripted Hugging Face, the pull's own
// transport seam. A Ctrl-C ends the stream on its error and leaves nothing.

#include <CLI/CLI.hpp>

#include <algorithm>
#include <csignal>
#include <map>
#include <memory>
#include <utility>

#include "cli/helpers.h"
#include "transport/http_client.h"

namespace {

using apogee::backends::HttpRequest;
using apogee::backends::HttpResponse;

/// A Hugging Face dataset repository in memory: its tree and each file --
/// the one named `interrupted` met by a Ctrl-C halfway through its bytes, or
/// the listing itself when `interrupted` is `listing`.
class ScriptedDatasets final : public apogee::backends::HttpTransport {
public:
    ScriptedDatasets(std::string repo, std::map<std::string, std::string> files,
                     std::string interrupted = {})
        : repo_{std::move(repo)}, files_{std::move(files)}, interrupted_{std::move(interrupted)} {}

    HttpResponse send(const HttpRequest& request, const apogee::backends::BodySink& sink,
                      const apogee::harness::CancellationToken& cancellation) override {
        cancellation.throw_if_cancelled();
        HttpResponse response;
        response.status = 200;
        if (request.url ==
            "https://huggingface.co/api/datasets/" + repo_ + "/tree/main?recursive=true") {
            if (interrupted_ == "listing") {
                (void)std::raise(SIGINT);
                cancellation.throw_if_cancelled();
            }
            nlohmann::json tree = nlohmann::json::array();
            for (const auto& [path, bytes] : files_) {
                tree.push_back({{"type", "file"}, {"path", path}, {"size", bytes.size()}});
            }
            response.body = tree.dump();
            return response;
        }
        const std::string prefix = "https://huggingface.co/datasets/" + repo_ + "/resolve/main/";
        const auto file = request.url.starts_with(prefix)
                              ? files_.find(request.url.substr(prefix.size()))
                              : files_.end();
        if (file == files_.end()) {
            response.status = 404;
            return response;
        }
        const std::string& bytes = file->second;
        if (file->first == interrupted_) {
            (void)sink(std::string_view{bytes}.substr(0, bytes.size() / 2));
            (void)std::raise(SIGINT);
            // The transport notices between chunks, as libcurl's does.
            cancellation.throw_if_cancelled();
        }
        (void)sink(bytes);
        return response;
    }

private:
    std::string repo_;
    std::map<std::string, std::string> files_;
    std::string interrupted_;
};

/// One client's handle onto the one repository.
class DatasetsHandle final : public apogee::backends::HttpTransport {
public:
    explicit DatasetsHandle(std::shared_ptr<ScriptedDatasets> hub) : hub_{std::move(hub)} {}

    HttpResponse send(const HttpRequest& request, const apogee::backends::BodySink& sink,
                      const apogee::harness::CancellationToken& cancellation) override {
        return hub_->send(request, sink, cancellation);
    }

private:
    std::shared_ptr<ScriptedDatasets> hub_;
};

/// What a pull ended with: its exit code (0 when it returned) and its streams.
struct Pulled {
    int code = 0;
    std::string out{};
    std::string err{};

    [[nodiscard]] std::vector<nlohmann::json> events() const {
        std::vector<nlohmann::json> found;
        std::istringstream in{out};
        for (std::string line; std::getline(in, line);) {
            INFO(line);
            const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
            REQUIRE(event.is_object());
            found.push_back(event);
        }
        return found;
    }
};

[[nodiscard]] Pulled pull_dataset(const apogee::commands::DatasetPullRequest& request,
                                  std::shared_ptr<ScriptedDatasets> hub) {
    const std::ostringstream out;
    const std::ostringstream err;
    std::streambuf* const old_out = std::cout.rdbuf(out.rdbuf());
    std::streambuf* const old_err = std::cerr.rdbuf(err.rdbuf());
    Pulled pulled;
    try {
        apogee::commands::run_dataset_pull(
            request, [hub]() -> std::unique_ptr<apogee::backends::HttpTransport> {
                return std::make_unique<DatasetsHandle>(hub);
            });
    } catch (const CLI::RuntimeError& e) {
        pulled.code = e.get_exit_code();
    }
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    pulled.out = out.str();
    pulled.err = err.str();
    return pulled;
}

/// Every entry under the raw datasets folder, relative to it.
[[nodiscard]] std::vector<std::string> raw_entries(const std::filesystem::path& raw) {
    std::vector<std::string> out;
    std::error_code code;
    if (std::filesystem::exists(raw, code)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(raw)) {
            out.push_back(entry.path().lexically_relative(raw).generic_string());
        }
    }
    std::ranges::sort(out);
    return out;
}

[[nodiscard]] std::vector<std::string> said_lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in{text};
    for (std::string line; std::getline(in, line);) {
        if (line.find_first_not_of(" \t") != std::string::npos) {
            out.push_back(line);
        }
    }
    return out;
}

const std::map<std::string, std::string> kDatasetFiles{
    {"README.md", "# a card\n"},
    {"data/train.jsonl", "{\"text\": \"one\"}\n{\"text\": \"two\"}\n"},
    {"data/test.jsonl", std::string(4096, 'x') + "\n"}};

}  // namespace

TEST_CASE("datasets pull refused as a stream is its job and its error, the words on stderr too",
          "[commands][datasets][pull][job]") {
    // M30: `datasets pull` had no stream -- the flag was refused as an
    // argument nobody expected.
    const Fixture fixture;
    std::string out;
    std::string err;
    CHECK(fixture.run({"datasets", "pull", "nope", "--output-format", "stream-json"}, &out, &err) ==
          1);
    INFO(out << err);
    const Pulled refused{.code = 1, .out = out, .err = err};
    const std::vector<nlohmann::json> events = refused.events();
    REQUIRE(events.size() == 2);
    CHECK(events[0].at("type") == "job");
    CHECK(events[0].at("verb") == "datasets pull");
    const std::string said = "'nope' is not a Hugging Face dataset ref (expected owner/name)";
    CHECK(events[1] == nlohmann::json{{"type", "error"}, {"message", said}});
    CHECK(err == "apogee datasets: " + said + "\n");
    // A pull has no document to print alone.
    CHECK(fixture.run({"datasets", "pull", "org/ds", "--output-format", "json"}, &out, &err) != 0);
    CHECK(err.find("expected 'text' or 'stream-json'") != std::string::npos);
    CHECK(out.empty());
}

TEST_CASE("datasets pull streams as a job: its bytes, the text run's words, where it landed last",
          "[commands][datasets][pull][job]") {
    const Fixture fixture;
    const std::filesystem::path raw = fixture.home.path() / "training" / "datasets" / "raw";
    const auto hub = std::make_shared<ScriptedDatasets>("org/ds", kDatasetFiles);
    const Pulled pulled = pull_dataset({.ref = "org/ds", .stream = true}, hub);
    INFO(pulled.out << pulled.err);
    REQUIRE(pulled.code == 0);
    CHECK(pulled.err.empty());
    const std::vector<nlohmann::json> events = pulled.events();
    REQUIRE(events.size() >= 3);
    CHECK(events.front() == nlohmann::json{{"type", "job"},
                                           {"verb", "datasets pull"},
                                           {"protocol_version", 1},
                                           {"schema", events.front().at("schema")}});
    std::vector<nlohmann::json> moved;
    std::vector<std::string> notices;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "bytes") {
            moved.push_back(event);
        } else if (event.at("type") == "notice") {
            notices.push_back(event.at("text").get<std::string>());
        }
    }
    // Each file's bytes to its total, said as the files move.
    REQUIRE_FALSE(moved.empty());
    CHECK(moved.back().at("done") == moved.back().at("total"));
    CHECK(moved.back().at("count") == 2);
    // Last: where the dataset landed, the folder `datasets prepare` takes.
    const std::filesystem::path landed = raw / "org--ds";
    CHECK(events.back() ==
          nlohmann::json{{"type", "document"},
                         {"document",
                          {{"object", "dataset.pull"},
                           {"ref", "org/ds"},
                           {"path", landed.string()},
                           {"files", 2},
                           {"bytes", kDatasetFiles.at("data/train.jsonl").size() +
                                         kDatasetFiles.at("data/test.jsonl").size()}}}});
    CHECK(raw_entries(raw) == std::vector<std::string>{"org--ds", "org--ds/data",
                                                       "org--ds/data/test.jsonl",
                                                       "org--ds/data/train.jsonl"});
    CHECK(bytes(landed / "data" / "train.jsonl") == kDatasetFiles.at("data/train.jsonl"));

    // Pulled again as text: the same lines, by the same producers -- the
    // stream's notices are the person's words, and the line naming each file
    // as it moves is that file's bytes.
    std::filesystem::remove_all(landed);
    const Pulled text = pull_dataset({.ref = "org/ds"}, hub);
    REQUIRE(text.code == 0);
    CHECK(text.out.find("{\"") == std::string::npos);
    std::vector<std::string> people = said_lines(text.out);
    std::vector<std::string> files_said;
    std::erase_if(people, [&files_said](const std::string& line) {
        if (line.starts_with("  [")) {
            files_said.push_back(line);
            return true;
        }
        return false;
    });
    CHECK(people == notices);
    CHECK(people.back() == "Convert it with:  apogee datasets prepare " +
                               apogee::harness::shell_word(landed.string()));
    std::vector<std::string> files_moved;
    for (const nlohmann::json& event : moved) {
        const std::string line = "  [" + std::to_string(event.at("index").get<int>()) + "/" +
                                 std::to_string(event.at("count").get<int>()) + "] " +
                                 event.at("file").get<std::string>();
        if (files_moved.empty() || files_moved.back() != line) {
            files_moved.push_back(line);
        }
    }
    CHECK(files_moved == files_said);
}

TEST_CASE("datasets pull Ctrl-C'd mid-download ends its stream on the cancel, nothing kept",
          "[commands][datasets][pull][job][interrupt]") {
    const Fixture fixture;
    const std::filesystem::path raw = fixture.home.path() / "training" / "datasets" / "raw";
    const std::string said = "cancelled -- nothing was written";
    for (const std::string interrupted : {"data/train.jsonl", "listing"}) {
        INFO(interrupted);
        const Pulled pulled =
            pull_dataset({.ref = "org/ds", .stream = true},
                         std::make_shared<ScriptedDatasets>("org/ds", kDatasetFiles, interrupted));
        INFO(pulled.out << pulled.err);
        CHECK(pulled.code == apogee::commands::kCancelled);
        CHECK(pulled.err == "apogee datasets: " + said + "\n");
        const std::vector<nlohmann::json> events = pulled.events();
        REQUIRE(events.size() >= 2);
        CHECK(events.front().at("verb") == "datasets pull");
        CHECK(events.back() == nlohmann::json{{"type", "error"}, {"message", said}});
        for (const nlohmann::json& event : events) {
            CHECK(event.at("type") != "document");
        }
        CHECK(raw_entries(raw).empty());
    }

    // As text: the same exit and words, nothing kept, stdout no stream.
    const Pulled text = pull_dataset(
        {.ref = "org/ds"},
        std::make_shared<ScriptedDatasets>("org/ds", kDatasetFiles, "data/train.jsonl"));
    CHECK(text.code == apogee::commands::kCancelled);
    CHECK(text.err == "apogee datasets: " + said + "\n");
    CHECK(text.out.find("{\"") == std::string::npos);
    CHECK(raw_entries(raw).empty());
}

TEST_CASE("datasets pull's failures end its stream on their words, and nothing is kept",
          "[commands][datasets][pull][job]") {
    const Fixture fixture;
    const std::filesystem::path raw = fixture.home.path() / "training" / "datasets" / "raw";
    const Pulled empty = pull_dataset(
        {.ref = "org/ds", .stream = true},
        std::make_shared<ScriptedDatasets>(
            "org/ds", std::map<std::string, std::string>{{"README.md", "# a card\n"}}));
    CHECK(empty.code == 1);
    const std::string said =
        "'org/ds' holds no data files (Parquet, JSONL, JSON, CSV, Arrow, text)";
    CHECK(empty.err == "apogee datasets: " + said + "\n");
    CHECK(empty.events().back() == nlohmann::json{{"type", "error"}, {"message", said}});
    CHECK(raw_entries(raw).empty());
}

TEST_CASE("datasets create --person reads a member's chats only with their datasets consent",
          "[commands][datasets][sessions][63g]") {
    using apogee::harness::ChatMessage;
    const Fixture fixture;
    std::string out;
    std::string err;
    REQUIRE(fixture.run({"people", "add", "bob"}, &out, &err) == 0);
    const std::string bob =
        apogee::secrets::PeopleRegistry{apogee::secrets::people_path(fixture.config_path)}
            .by_name("bob")
            ->id;
    fixture.save_session("teacher", "2026-12-06T10:00:00Z",
                         {ChatMessage::user("owner Q"), ChatMessage::assistant("owner A")});
    {
        const apogee::harness::ProcessPersonScope as_bob{bob};
        fixture.save_session("teacher", "2026-12-06T11:00:00Z",
                             {ChatMessage::user("bob Q"), ChatMessage::assistant("bob A")});
    }

    // The owner's alone, with bob's chats on the disk beside them.
    REQUIRE(fixture.run({"datasets", "create", "mine", "--from", "sessions"}, &out, &err) == 0);
    CHECK(bytes(fixture.dataset("mine")) == chat_line("owner Q", "owner A") + "\n");

    // Named without his consent: refused, naming the command he runs.
    CHECK(fixture.run({"datasets", "create", "his", "--from", "sessions", "--person", "bob"}, &out,
                      &err) == 1);
    CHECK(err.find("bob's chats join a dataset only with bob's own consent") != std::string::npos);
    CHECK(err.find("datasets consent on") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("his")));
    // Nobody of that name, and the owner by name: as `people` reads them.
    CHECK(fixture.run({"datasets", "create", "x", "--from", "sessions", "--person", "zed"}, &out,
                      &err) == 1);
    REQUIRE(fixture.run({"datasets", "create", "own", "--from", "sessions", "--person", "owner"},
                        &out, &err) == 0);
    CHECK(bytes(fixture.dataset("own")) == chat_line("owner Q", "owner A") + "\n");

    // The owner has nothing to consent to.
    CHECK(fixture.run({"datasets", "consent", "on"}, &out, &err) == 1);
    CHECK(err.find("a member's own say") != std::string::npos);

    // Bob, as himself -- his device's child, handed his person by serve's
    // scope file: on, and the owner's dataset holds his chats alone.
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> grant =
        apogee::httpserver::ScopeFile::write(
            apogee::httpserver::ScopeGrant{
                .device = "Bob's phone",
                .scope = {.backends = {"teacher"}, .commands = {"datasets consent"}},
                .kind = "device",
                .person = bob,
                .held = true},
            fixture.home.path(), error);
    REQUIRE(grant != nullptr);
    const std::string scope_file = grant->path().string();
    REQUIRE(fixture.run({"--scope-file", scope_file, "datasets", "consent", "on"}, &out, &err) ==
            0);
    CHECK(out.find("datasets consent: on") != std::string::npos);
    CHECK(std::filesystem::is_regular_file(apogee::harness::datasets_consent_path(bob)));
    // `--person` is the owner's, never a member's.
    CHECK(fixture.run({"--scope-file", scope_file, "datasets", "create", "y", "--from", "sessions",
                       "--person", "owner"},
                      &out, &err) == 1);
    CHECK(err.find("--person is the owner's") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "create", "his", "--from", "sessions", "--person", "bob"},
                        &out, &err) == 0);
    CHECK(bytes(fixture.dataset("his")) == chat_line("bob Q", "bob A") + "\n");
    REQUIRE(fixture.run({"--scope-file", scope_file, "datasets", "consent", "off"}, &out, &err) ==
            0);
    CHECK_FALSE(std::filesystem::exists(apogee::harness::datasets_consent_path(bob)));
    CHECK(fixture.run(
              {"datasets", "create", "his", "--from", "sessions", "--person", "bob", "--force"},
              &out, &err) == 1);
    // --person reads sessions only.
    CHECK(fixture.run({"datasets", "create", "z", "--person", "bob"}, &out, &err) == 1);
    CHECK(err.find("--person") != std::string::npos);
    REQUIRE(apogee::commands::adopt_scope_file({}).empty());
}

// --- Sessions as training data (61a) ----------------------------------------

namespace {

/// A home whose default model calls `write_file` with a planted key into the
/// home's own path, then answers twice -- the ticket's acceptance chat. HOME
/// is the scratch home too, so its path is the one the scrub writes `~`; and
/// USERPROFILE with it, which Windows reads first.
struct ToolChat {
    Fixture fixture;
    apogee::testing::EnvGuard home_guard{"HOME", fixture.home.path().string()};
    apogee::testing::EnvGuard profile_guard{"USERPROFILE", fixture.home.path().string()};
    std::filesystem::path work = fixture.home.path() / "work";

    ToolChat() {
        std::filesystem::create_directories(work);
        const nlohmann::json turns = nlohmann::json::array(
            {{{"tool_calls",
               {{{"name", "write_file"},
                 {"arguments",
                  {{"path", (work / "x.txt").string()}, {"content", "sk-ant-api03-PLANTED"}}}}}}},
             {{"text", "I could not write it."}},
             {{"text", "Understood, leaving it."}}});
        write(fixture.home.path() / "toolsy.json", nlohmann::json{{"turns", turns}}.dump());
        write(fixture.config_path,
              "models:\n  default: toolsy\nbackends:\n  toolsy:\n    type: mock\n"
              "    model_path: " +
                  (fixture.home.path() / "toolsy.json").string() +
                  "\ntools:\n  fs_root: " + work.string() + "\n");
    }

    /// The one saved chat.
    [[nodiscard]] static apogee::logger::Session only_session() {
        const std::vector<apogee::logger::Session> sessions = apogee::logger::list_sessions();
        REQUIRE(sessions.size() == 1);
        return sessions.front();
    }

    /// The permission word the record kept for the chat's one call.
    [[nodiscard]] static std::string recorded_permission(const apogee::logger::Session& session) {
        for (const apogee::logger::RecordedStep& step : session.record.steps) {
            for (const auto& [id, call] : step.calls) {
                return call.permission;
            }
        }
        return {};
    }
};

std::string staged_file(const Fixture& fixture, std::string_view name, std::string_view file) {
    return bytes(fixture.home.path() / "training" / "staged" / std::string{name} /
                 std::string{file});
}

}  // namespace

TEST_CASE("a chat's tool call is recorded unasked on a pipe, and no when the driver refuses",
          "[commands][datasets][export][61a]") {
    SECTION("on a pipe nobody can be asked") {
        const ToolChat chat;
        std::string out;
        std::string err;
        INFO(err);
        REQUIRE(chat.fixture.run({"chat", "--tools"}, &out, &err, "write x\n") == 0);
        const apogee::logger::Session session = ToolChat::only_session();
        CHECK(ToolChat::recorded_permission(session) == "unasked");
        REQUIRE_FALSE(session.record.definitions.empty());
        CHECK_FALSE(std::filesystem::exists(chat.work / "x.txt"));
    }
    SECTION("a driver's no") {
        const ToolChat chat;
        std::string out;
        std::string err;
        const std::string input = std::string{R"({"type":"user","text":"write x"})"} + "\n" +
                                  R"({"type":"answer","text":"no"})" + "\n";
        INFO(out << err);
        REQUIRE(chat.fixture.run({"chat", "--tools", "--input-format", "stream-json",
                                  "--output-format", "stream-json"},
                                 &out, &err, input) == 0);
        CHECK(ToolChat::recorded_permission(ToolChat::only_session()) == "no");
    }
}

TEST_CASE("datasets export stages step records and the no's pair, scrubbed; review accepts them",
          "[commands][datasets][export][61a]") {
    const ToolChat chat;
    const Fixture& fixture = chat.fixture;
    std::string out;
    std::string err;
    const std::string input = std::string{R"({"type":"user","text":"write x"})"} + "\n" +
                              R"({"type":"answer","text":"no"})" + "\n" +
                              R"({"type":"user","text":"no, that was wrong; leave it"})" + "\n";
    REQUIRE(fixture.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                         "stream-json"},
                        &out, &err, input) == 0);
    const std::string id = ToolChat::only_session().chat_id;

    INFO(out << err);
    REQUIRE(fixture.run({"datasets", "export", "mine", "--chat", id}, &out, &err) == 0);
    CHECK(out.find("staged 'mine' from 1 chat(s)") != std::string::npos);
    CHECK(out.find("1 pair(s)") != std::string::npos);
    CHECK(last_line(err).find(apogee::harness::render(
              {.verbs = {"datasets", "review"}, .parts = {apogee::harness::operand("mine")}})) !=
          std::string::npos);

    // Staged with the call and its result in `messages`, the definitions in
    // `tools`; the refused step is no completion, and the pair is staged.
    const std::string steps = staged_file(fixture, "mine", "steps.jsonl");
    const std::string pairs = staged_file(fixture, "mine", "pairs.jsonl");
    std::vector<nlohmann::json> records;
    std::istringstream lines{steps};
    for (std::string line; std::getline(lines, line);) {
        records.push_back(nlohmann::json::parse(line));
    }
    REQUIRE(records.size() == 2);
    const nlohmann::json& first = records.front();
    CHECK(first["messages"].back()["content"] == "I could not write it.");
    bool called = false;
    bool answered = false;
    for (const nlohmann::json& message : first["messages"]) {
        called = called || message.contains("tool_calls");
        answered = answered || message["role"] == "tool";
    }
    CHECK(called);
    CHECK(answered);
    CHECK_FALSE(first["tools"].empty());
    for (const nlohmann::json& record : records) {
        CHECK_FALSE(record["messages"].back().contains("tool_calls"));
    }
    const nlohmann::json pair = nlohmann::json::parse(pairs);
    CHECK(pair["rejected"][0]["tool_calls"][0]["function"]["name"] == "write_file");
    CHECK(pair["chosen"][0]["content"] == "Understood, leaving it.");

    // The planted key and the home are nowhere staged, and the summary counts both.
    for (const std::string& staged : {steps, pairs, staged_file(fixture, "mine", "review.json")}) {
        CHECK(staged.find("sk-ant-api03-PLANTED") == std::string::npos);
        CHECK(staged.find(fixture.home.path().string()) == std::string::npos);
    }
    CHECK(steps.find("[secret]") != std::string::npos);
    // The call's path as its JSON holds it: `~/work/x.txt`, or on Windows
    // `~\\work\\x.txt`, the home's spelling with each `\` doubled.
#ifdef _WIN32
    const std::string sep{R"(\\)"};
#else
    const std::string sep{"/"};
#endif
    CHECK(steps.find("~" + sep + "work" + sep + "x.txt") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "review", "mine"}, &out, &err) == 0);
    CHECK(out.find("0 key-shaped value(s)") == std::string::npos);
    CHECK(out.find("0 path(s)") == std::string::npos);
    CHECK(out.find("left out: refused 1") != std::string::npos);

    // Staged is not a dataset: nothing in training/datasets until accepted.
    const std::filesystem::path datasets = fixture.home.path() / "training" / "datasets";
    CHECK_FALSE(std::filesystem::exists(fixture.dataset("mine")));
    REQUIRE(fixture.run({"datasets", "list"}, &out, &err) == 0);
    CHECK(out.find("staged for review") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "review", "mine", "--accept"}, &out, &err) == 0);
    CHECK(std::filesystem::exists(fixture.dataset("mine")));
    CHECK(std::filesystem::exists(datasets / "mine.from-sessions.json"));
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "staged" / "mine"));
    REQUIRE(fixture.run({"datasets", "info", "mine"}, &out, &err) == 0);
    CHECK(out.find("chat") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "info", "mine-pairs", "--output-format", "json"}, &out,
                        &err) == 0);
    CHECK(nlohmann::json::parse(out)["shape"] == "preference");
    const nlohmann::json provenance =
        nlohmann::json::parse(bytes(datasets / "mine.from-sessions.json"));
    CHECK(provenance["chats"] == nlohmann::json::array({id}));
    CHECK(provenance["selection"]["chats"] == nlohmann::json::array({id}));
    CHECK_FALSE(provenance["version"].get<std::string>().empty());

    // Deleting the dataset takes its provenance with it.
    REQUIRE(fixture.run({"datasets", "delete", "mine", "--yes"}, &out, &err) == 0);
    CHECK_FALSE(std::filesystem::exists(datasets / "mine.from-sessions.json"));
}

TEST_CASE("datasets export refuses a bare name, a /private chat, and an export already staged",
          "[commands][datasets][export][61a]") {
    using apogee::harness::ChatMessage;
    const Fixture fixture;
    fixture.save_session("teacher", "2026-09-19T10:00:00Z",
                         {ChatMessage::user("What is 2+2?"), ChatMessage::assistant("4")});
    apogee::logger::Session secret;
    secret.chat_id = apogee::logger::new_chat_id();
    secret.backend = "teacher";
    secret.started_at = "2026-09-20T10:00:00Z";
    secret.private_chat = true;
    secret.messages = {ChatMessage::user("tell no one"), ChatMessage::assistant("my secret thing")};
    apogee::logger::save(secret);
    std::string out;
    std::string err;

    CHECK(fixture.run({"datasets", "export", "mine"}, &out, &err) == 1);
    for (const char* way : {"--chat", "--backend", "--all"}) {
        CHECK(err.find(way) != std::string::npos);
    }
    CHECK(fixture.run({"datasets", "export", "mine", "--chat", secret.chat_id}, &out, &err) == 1);
    CHECK(err.find("/private") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "staged" / "mine"));

    // A collection skips it: a session with no record is plain exchanges.
    REQUIRE(fixture.run({"datasets", "export", "mine", "--all"}, &out, &err) == 0);
    CHECK(out.find("1 plain exchange(s)") != std::string::npos);
    CHECK(out.find("private 1") != std::string::npos);
    CHECK(staged_file(fixture, "mine", "steps.jsonl").find("my secret thing") == std::string::npos);
    CHECK(fixture.run({"datasets", "export", "mine", "--all"}, &out, &err) == 1);
    CHECK(err.find("--discard") != std::string::npos);

    // Review's flags: drop, show, discard.
    CHECK(fixture.run({"datasets", "review", "mine", "--drop", "9"}, &out, &err) == 1);
    REQUIRE(fixture.run({"datasets", "review", "mine", "--show", "1"}, &out, &err) == 0);
    CHECK(out.find("What is 2+2?") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "review", "mine", "--drop", "1"}, &out, &err) == 0);
    CHECK(out.find("0 of 1 entries kept") != std::string::npos);
    CHECK(fixture.run({"datasets", "review", "mine", "--accept"}, &out, &err) == 1);
    CHECK(err.find("nothing to accept") != std::string::npos);
    REQUIRE(fixture.run({"datasets", "review", "mine", "--discard"}, &out, &err) == 0);
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "training" / "staged" / "mine"));
    CHECK(fixture.run({"datasets", "review", "mine"}, &out, &err) == 1);

    // `create --from sessions` skips the private chat too.
    REQUIRE(fixture.run({"datasets", "create", "all", "--from", "sessions"}, &out, &err) == 0);
    CHECK(bytes(fixture.dataset("all")).find("my secret thing") == std::string::npos);
    CHECK(bytes(fixture.dataset("all")) == chat_line("What is 2+2?", "4") + "\n");
}
