#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "agentloop/recall.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/cancellation.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "knowledge/record.h"
#include "knowledge/store.h"
#include "logger/session.h"
#include "support/env_guard.h"
#include "support/temp_mode_watch.h"
#include "tasks/event_log.h"
#include "tasks/ledger.h"
#include "tools/notes.h"

/// The mode census (63g), the writer half's guardrail: under `umask 022`, a
/// home made only by `config init` -- never seeded, as the spike's was -- is
/// written by a chat, an analysis, a note, a task's ledger and log, a
/// capture's raw archive, a recall summary and a member's served session,
/// and then every personal row, the owner's and the member's, is walked:
/// no file is readable or writable beyond its owner and no folder enterable,
/// because each writer made its own private, not `check --fix` after.
namespace {

namespace fs = std::filesystem;

constexpr fs::perms kWider = fs::perms::group_all | fs::perms::others_all;

struct Home {
    apogee::testing::TempDir dir{"private-writers-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", dir.path().string()};

    [[nodiscard]] fs::path path() const {
        return dir.path();
    }

    /// `apogee <args>` in process, `input` on stdin; the exit code.
    int run(const std::vector<std::string>& args, std::string_view input = {},
            std::string* err = nullptr) const {
        std::ostringstream out;
        std::ostringstream errors;
        std::istringstream fed{std::string{input}};
        std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(errors.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        try {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            std::vector<const char*> argv{"apogee"};
            for (const std::string& arg : args) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        } catch (...) {
            std::cout.rdbuf(old_out);
            std::cerr.rdbuf(old_err);
            std::cin.rdbuf(old_in);
            std::cin.clear();
            throw;
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        std::cin.clear();
        if (err != nullptr) {
            *err = errors.str();
        }
        return code;
    }
};

/// Every path under `root` (itself included) that is wider than its owner's.
void collect_wider(const fs::path& root, std::vector<std::string>& wider) {
    std::error_code code;
    if (!fs::exists(root, code)) {
        return;
    }
    const auto check = [&wider](const fs::path& path) {
        std::error_code status_code;
        const fs::perms mode = fs::symlink_status(path, status_code).permissions();
        if ((mode & kWider) != fs::perms::none) {
            wider.push_back(path.string());
        }
    };
    check(root);
    for (fs::recursive_directory_iterator it{root, code}, end; !code && it != end;
         it.increment(code)) {
        check(it->path());
    }
}

}  // namespace

TEST_CASE("under umask 022 every personal writer leaves its file and folder the owner's",
          "[cli][63g][modes]") {
#if defined(_WIN32)
    SKIP("no file modes on Windows");
#else
    const apogee::testing::UmaskGuard umask;
    const Home home;
    std::string err;

    // `config init`, then a config of the test's own beside it.
    REQUIRE(home.run({"config", "init"}, {}, &err) == 0);
    const fs::path config_json = home.path() / "config" / "config.json";
    REQUIRE(fs::is_regular_file(config_json));
    CHECK((fs::status(config_json).permissions() & fs::perms::all) ==
          (fs::perms::owner_read | fs::perms::owner_write));
    const fs::path script = home.path() / "script.json";
    std::ofstream{script, std::ios::binary}
        << R"({"turns": [{"text": "hello there"}, {"text": "a report"}]})";
    const fs::path config = home.path() / "test.yaml";
    std::ofstream{config, std::ios::binary}
        << "models:\n  default: scripted\nbackends:\n  scripted:\n    type: mock\n"
           "    model_path: "
        << script.string() << "\n";

    // A chat.
    INFO(err);
    REQUIRE(home.run({"--config", config.string(), "chat"}, "hi\n", &err) == 0);
    REQUIRE(apogee::logger::list_sessions().size() == 1);

    // An analysis, saved.
    const fs::path prompt = home.path() / "p.txt";
    std::ofstream{prompt} << "Report on it.";
    REQUIRE(home.run({"--config", config.string(), "analyze", "--prompt", prompt.string(), "--save",
                      (apogee::harness::analyses_dir() / "adhoc").string(), "hi"},
                     {}, &err) == 0);

    // A note, through the tool chat registers.
    apogee::agent::ToolRegistry notes;
    apogee::tools::register_notes_tools(notes, apogee::harness::notes_dir());
    REQUIRE_FALSE(notes.find("write_note")->run(R"({"key":"todo","content":"milk"})").is_error);

    // A task's ledger, its request and its event log.
    apogee::tasks::Task task;
    task.id = "task-20261206-120000";
    task.goal = "a goal";
    task.created_at = "2026-12-06T12:00:00Z";
    REQUIRE(apogee::tasks::save_task(apogee::harness::tasks_dir(), task).empty());
    REQUIRE(apogee::tasks::write_request(apogee::harness::tasks_dir(), task.id,
                                         apogee::tasks::Request::Halt)
                .empty());
    std::string error;
    std::optional<apogee::tasks::EventLogWriter> log =
        apogee::tasks::EventLogWriter::open(apogee::harness::tasks_dir(), task.id, error);
    REQUIRE(log.has_value());
    CHECK(log->append(R"({"type":"notice"})") == 1);

    // A capture's raw archive.
    {
        apogee::knowledge::Store store{apogee::harness::embeddings_dir() / "knowledge.db",
                                       apogee::harness::knowledge_raw_dir()};
        apogee::knowledge::Record record;
        record.id = "kr-20261206T120000Z-abcdef";
        record.intent = "why";
        record.decision = "what";
        store.put(record, {}, "the raw conversation");
    }

    // A recall summary.
    {
        apogee::agentloop::RecallIndex index{apogee::harness::recall_index_path(), std::nullopt};
        std::string note;
        REQUIRE(index.put({.chat_id = "c1", .title = "t", .updated_at = "u", .summary = "s"},
                          apogee::harness::CancellationToken{}, note));
    }

    // A member's served session and note, in their own root.
    const std::string member = "p_0123456789abcdef";
    {
        const apogee::harness::ProcessPersonScope as_member{member};
        apogee::logger::Session session;
        session.chat_id = apogee::logger::new_chat_id();
        session.backend = "scripted";
        session.messages = {apogee::harness::ChatMessage::user("q"),
                            apogee::harness::ChatMessage::assistant("a")};
        REQUIRE(apogee::logger::save(session) == apogee::logger::Saved::Written);
        apogee::agent::ToolRegistry theirs;
        apogee::tools::register_notes_tools(theirs, apogee::harness::notes_dir());
        REQUIRE_FALSE(theirs.find("write_note")->run(R"({"key":"n","content":"x"})").is_error);
    }
    REQUIRE(fs::exists(apogee::harness::sessions_dir_of(member)));

    // The walk: every personal row, the owner's and the member's.
    std::vector<std::string> wider;
    for (const apogee::harness::LayoutEntry& row : apogee::harness::personal_rows()) {
        collect_wider(home.path() / row.relative_path, wider);
        collect_wider(apogee::harness::person_home(member) / row.relative_path, wider);
    }
    collect_wider(apogee::harness::person_home(member), wider);
    std::string named;
    for (const std::string& path : wider) {
        named += path + "\n";
    }
    INFO(named);
    CHECK(wider.empty());
    // Each row this run wrote is there to walk: the census never passes on
    // an empty home.
    for (const std::string_view row :
         {"sessions", "analyses", "notes", "tasks", "knowledge", "memory"}) {
        INFO(row);
        CHECK(fs::is_directory(home.path() / row));
    }
    // And no `people/` beyond the member this test made itself.
    std::size_t people = 0;
    for (const auto& entry : fs::directory_iterator{home.path() / "people"}) {
        (void)entry;
        ++people;
    }
    CHECK(people == 1);
#endif
}
