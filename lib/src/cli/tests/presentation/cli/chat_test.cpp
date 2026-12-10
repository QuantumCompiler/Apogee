#include "cli/chat.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "agentloop/recall.h"
#include "backends/mock.h"
#include "cli/chat_attachments.h"
#include "cli/chat_history.h"
#include "cli/chat_recall.h"
#include "cli/chat_session.h"
#include "cli/chat_turn.h"
#include "cli/registry.h"
#include "cli/root.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "embedstore/store.h"
#include "logger/operational.h"
#include "logger/session.h"
#include "platform/child_process.h"
#include "platform/platform.h"
#include "support/env_guard.h"
#include "tools/toolsets.h"

using apogee::commands::ChatAttachments;
using apogee::commands::format_session_info;
using apogee::commands::format_session_row;
using apogee::commands::parse_slash;
using apogee::commands::sanitize_title;
using apogee::harness::ChatMessage;
using apogee::harness::Config;
using apogee::harness::Harness;

// ---------------------------------------------------------------------------
// Slash parsing
// ---------------------------------------------------------------------------

TEST_CASE("slash commands parse into a verb and an argument", "[chat][slash]") {
    const auto help = parse_slash("/help");
    REQUIRE(help.has_value());
    CHECK(help->name == "help");
    CHECK(help->argument.empty());

    const auto model = parse_slash("/model claude-opus");
    REQUIRE(model.has_value());
    CHECK(model->name == "model");
    CHECK(model->argument == "claude-opus");

    // Everything after the first space, including further spaces.
    const auto system = parse_slash("/system  You are terse.  ");
    REQUIRE(system.has_value());
    CHECK(system->argument == "You are terse.");
}

TEST_CASE("a path is not a slash command", "[chat][slash]") {
    // `/usr/bin/env is a path` is a perfectly reasonable question, and treating
    // it as a command would swallow it.
    CHECK_FALSE(parse_slash("/usr/bin/env is a path").has_value());
    CHECK_FALSE(parse_slash("/etc/hosts").has_value());
}

TEST_CASE("ordinary prompts are not commands", "[chat][slash]") {
    CHECK_FALSE(parse_slash("what is 2+2?").has_value());
    CHECK_FALSE(parse_slash("").has_value());
    CHECK_FALSE(parse_slash("/").has_value());
    // A leading slash mid-sentence is still a prompt.
    CHECK_FALSE(parse_slash("tell me about /proc").has_value());
}

// ---------------------------------------------------------------------------
// Titles and listings
// ---------------------------------------------------------------------------

TEST_CASE("a title is cleaned to one bounded line", "[chat][title]") {
    // A model asked for a title will sometimes answer with a sentence, a quoted
    // phrase, or a paragraph explaining its choice.
    CHECK(sanitize_title("Refactoring the parser") == "Refactoring the parser");
    CHECK(sanitize_title("\"Quoted Title\"") == "Quoted Title");
    CHECK(sanitize_title("Title with a period.") == "Title with a period");
    CHECK(sanitize_title("First line\nAn explanation underneath") == "First line");
    CHECK(sanitize_title("   padded   ") == "padded");
}

TEST_CASE("a runaway title is truncated without breaking a codepoint", "[chat][title]") {
    // Otherwise one long answer makes every listing row wrap.
    const std::string title = sanitize_title(std::string(200, 'x'));
    CHECK(title.size() <= 64);
    CHECK(title.back() != 'x');  // ends with the ellipsis

    const std::string unicode = sanitize_title(std::string(100, 'a') + "héllo wörld");
    // Valid UTF-8 throughout: no truncation mid-sequence.
    for (std::size_t i = 0; i < unicode.size();) {
        const auto lead = static_cast<unsigned char>(unicode[i]);
        std::size_t length = 1;
        if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
        }
        REQUIRE(i + length <= unicode.size());
        i += length;
    }
}

TEST_CASE("a title is the first line with anything on it", "[chat][title]") {
    // A reasoning model's answer begins with the blank lines its closed think
    // block leaves. Taking the first line outright gave "" every time -- and
    // an empty title was asked for again after every turn.
    CHECK(sanitize_title("\n\nRefactoring the parser") == "Refactoring the parser");
    CHECK(sanitize_title("  \r\n\t\nA title\nwhy I chose it") == "A title");
    CHECK(sanitize_title("**Bold Title**") == "Bold Title");
    CHECK(sanitize_title("# Heading Title") == "Heading Title");
    CHECK(sanitize_title("\n\n\n").empty());
}

TEST_CASE("a truncated title never keeps half a codepoint", "[chat][title]") {
    // The cut backed up over continuation bytes and kept the lead byte they
    // belonged to: a title ending in a stray 0xC3 or 0xE2.
    CHECK(sanitize_title(std::string(59, 'a') + "\xC3\xA9\xC3\xA9") ==
          std::string(59, 'a') + "\xE2\x80\xA6");
    CHECK(sanitize_title(std::string(58, 'a') + "\xE2\x82\xAC\xE2\x82\xAC") ==
          std::string(58, 'a') + "\xE2\x80\xA6");
}

TEST_CASE("the title request carries the questions, not the answers", "[chat][title]") {
    // The answers are most of a conversation's length and none of what it is
    // about; sending them made a title cost a full re-read.
    apogee::logger::Session session;
    session.backend = "local";
    session.messages = {ChatMessage::system("be terse"), ChatMessage::user("How do I parse YAML?"),
                        ChatMessage::assistant(std::string(5000, 'x')),
                        ChatMessage::user("And JSON?")};
    const apogee::harness::ChatRequest request = apogee::commands::title_request(session);
    CHECK(request.model == "local");
    REQUIRE(request.messages.size() == 1);
    const std::string text = request.messages.front().content.plain_text();
    CHECK(text.find(apogee::commands::title_prompt()) != std::string::npos);
    CHECK(text.find("How do I parse YAML?") != std::string::npos);
    CHECK(text.find("And JSON?") != std::string::npos);
    CHECK(text.find("xxxx") == std::string::npos);
    CHECK(text.find("be terse") == std::string::npos);
    // Cheap to run: no history of its own, no reasoning first, a small cap.
    CHECK(request.transient.side_request);
    CHECK(request.thinking.off());
    REQUIRE(request.max_tokens.has_value());
    CHECK(*request.max_tokens <= 64);

    // However long the conversation, the request stays small.
    session.messages.clear();
    for (int i = 0; i < 100; ++i) {
        session.messages.push_back(ChatMessage::user(std::string(1000, 'q')));
    }
    CHECK(apogee::commands::title_request(session).messages.front().content.plain_text().size() <
          2000);
}

TEST_CASE("the title prompt asks for a title and nothing else", "[chat][title]") {
    const std::string prompt = apogee::commands::title_prompt();
    CHECK(prompt.find("title") != std::string::npos);
    CHECK(prompt.find("only") != std::string::npos);
    // A small utility model answered the question it was shown, and the
    // invented answer became the title.
    CHECK(prompt.find("do not answer them") != std::string::npos);
}

TEST_CASE("listing rows and info carry what identifies a session", "[chat][history]") {
    apogee::logger::Session session;
    session.chat_id = "20260826-120000-abcd";
    session.custom_name = "the refactor";
    session.backend = "claude";
    session.updated_at = "2026-08-26T12:05:00Z";
    session.turns = 7;
    session.messages = {ChatMessage::user("x")};

    const std::string row = format_session_row(session);
    CHECK(row.find("20260826-120000-abcd") != std::string::npos);
    CHECK(row.find("the refactor") != std::string::npos);
    CHECK(row.find("7 turns") != std::string::npos);

    const std::string info = format_session_info(session);
    CHECK(info.find("claude") != std::string::npos);
    CHECK(info.find("2026-08-26T12:05:00Z") != std::string::npos);
}

TEST_CASE("a legacy session says so in its info", "[chat][history]") {
    apogee::logger::Session session;
    session.chat_id = "old";
    session.schema_version = 0;
    CHECK(format_session_info(session).find("legacy") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The operational log
// ---------------------------------------------------------------------------

TEST_CASE("an operational log line is one greppable row", "[chat][log]") {
    // One event per line is the only thing anyone ever does with this file.
    const std::string line = apogee::logger::format_line(
        apogee::logger::Level::Warn, "chat", "something happened", "2026-08-26T12:00:00Z");

    CHECK(line.find("WARN") != std::string::npos);
    CHECK(line.find("[chat]") != std::string::npos);
    CHECK(line.find("something happened") != std::string::npos);
    CHECK(line.back() == '\n');
    CHECK(std::count(line.begin(), line.end(), '\n') == 1);
}

TEST_CASE("an embedded newline cannot break the one-line contract", "[chat][log]") {
    const std::string line = apogee::logger::format_line(apogee::logger::Level::Error, "c",
                                                         "line one\nline two\r\nthree", "t");
    CHECK(std::count(line.begin(), line.end(), '\n') == 1);
    CHECK(line.find("line one line two") != std::string::npos);
}

TEST_CASE("logging never throws, even with nowhere to write", "[chat][log]") {
    // A full disk degrades to a missing log line, never to a failed
    // conversation.
    const apogee::testing::EnvGuard home{"APOGEE_HOME", "/proc/nonexistent/cannot/write"};
    CHECK_NOTHROW(apogee::logger::log(apogee::logger::Level::Info, "test", "message"));
}

// ---------------------------------------------------------------------------
// Auto-titling, through the real command
// ---------------------------------------------------------------------------

namespace {

/// `apogee chat` in process on a scripted mock, fed `input` as its stdin.
struct ScriptedChat {
    apogee::testing::TempDir home{"chat-title-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";

    explicit ScriptedChat(const std::vector<std::string>& replies) {
        nlohmann::json turns = nlohmann::json::array();
        for (const std::string& reply : replies) {
            turns.push_back({{"text", reply}});
        }
        const std::filesystem::path script = home.path() / "script.json";
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{script, std::ios::binary} << nlohmann::json{{"turns", turns}}.dump();
        std::ofstream{config_path, std::ios::binary}
            << "models:\n  default: scripted\nbackends:\n  scripted:\n    type: mock\n"
               "    model_path: "
            << script.string() << "\n";
    }

    [[nodiscard]] apogee::logger::Session run(std::string_view input) const {
        std::ostringstream out;
        std::ostringstream err;
        std::istringstream fed{std::string{input}};
        std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            const std::string path = config_path.string();
            std::vector<const char*> argv{"apogee", "--config", path.c_str(), "chat"};
            code = root.run(static_cast<int>(argv.size()), argv.data());
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        std::cin.clear();
        INFO(err.str());
        REQUIRE(code == 0);
        const std::vector<apogee::logger::Session> sessions = apogee::logger::list_sessions();
        REQUIRE(sessions.size() == 1);
        return sessions.front();
    }
};

/// The assistant's replies in `session`, in order.
[[nodiscard]] std::vector<std::string> replies(const apogee::logger::Session& session) {
    std::vector<std::string> out;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::Assistant) {
            out.push_back(message.content.plain_text());
        }
    }
    return out;
}

}  // namespace

TEST_CASE("the first exchange titles the conversation, between turns", "[chat][title][cli]") {
    // The title runs in the background while the next question is typed, and
    // settles before that question reaches the model: the mock answers in
    // script order, so the second reply being the second answer proves the
    // title took exactly its one turn, in between. The leading blank lines are
    // what a reasoning model's closed think block leaves.
    const ScriptedChat chat{{"first answer", "\n\n**Parsing Config Files**", "second answer"}};
    const apogee::logger::Session session = chat.run("first question\nsecond question\n");
    CHECK(session.title == "Parsing Config Files");
    CHECK(replies(session) == std::vector<std::string>{"first answer", "second answer"});
}

TEST_CASE("a title that comes back empty is not asked for again", "[chat][title][cli]") {
    // It was asked for after EVERY turn, each time re-reading the whole
    // conversation: the wait before the next prompt grew with every answer.
    // Were it asked again after turn two, it would take "third answer" -- and
    // title the conversation with it.
    const ScriptedChat chat{{"first answer", "\n\n", "second answer", "third answer"}};
    const apogee::logger::Session session =
        chat.run("first question\nsecond question\nthird question\n");
    CHECK(session.title.empty());
    CHECK(replies(session) ==
          std::vector<std::string>{"first answer", "second answer", "third answer"});
}

// ---------------------------------------------------------------------------
// The utility model does the chat's chores (26b)
// ---------------------------------------------------------------------------

namespace {

/// A chat on two scripted models, `chatty` and the utility model `helper`,
/// each answering from its own script in order -- so which one was asked is
/// read straight off what the chat ends up with.
struct HelperChat {
    apogee::testing::TempDir home{"chat-helper-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    std::string out;
    std::string err;

    /// `chatty_extra` is YAML under the chat backend's entry; `extra` goes at
    /// the top level.
    HelperChat(const nlohmann::json& chatty_turns, const std::vector<std::string>& helper_replies,
               const std::string& chatty_extra = {}, const std::string& extra = {}) {
        std::filesystem::create_directories(config_path.parent_path());
        nlohmann::json helper_turns = nlohmann::json::array();
        for (const std::string& reply : helper_replies) {
            helper_turns.push_back({{"text", reply}});
        }
        std::ofstream{config_path, std::ios::binary}
            << "models:\n  default: chatty\n  default_utility: helper\nbackends:\n"
            << "  chatty:\n    type: mock\n    model_path: " << script("chatty", chatty_turns)
            << "\n"
            << chatty_extra
            << "  helper:\n    type: mock\n    model_path: " << script("helper", helper_turns)
            << "\n"
            << extra;
    }

    [[nodiscard]] std::string script(const std::string& name, const nlohmann::json& turns) const {
        const std::filesystem::path path = home.path() / (name + ".json");
        std::ofstream{path, std::ios::binary} << nlohmann::json{{"turns", turns}}.dump();
        return path.string();
    }

    /// Runs `apogee <args>` in process with `input` on stdin.
    int run(const std::vector<std::string>& args, const std::string& input = {}) {
        std::ostringstream captured_out;
        std::ostringstream captured_err;
        std::istringstream fed{input};
        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        int code = -1;
        {
            apogee::commands::RootCommand root{apogee::commands::default_registry()};
            const std::string path = config_path.string();
            std::vector<const char*> argv{"apogee", "--config", path.c_str()};
            for (const std::string& arg : args) {
                argv.push_back(arg.c_str());
            }
            code = root.run(static_cast<int>(argv.size()), argv.data());
        }
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        std::cin.clear();
        out = captured_out.str();
        err = captured_err.str();
        return code;
    }

    [[nodiscard]] static apogee::logger::Session only_session() {
        const std::vector<apogee::logger::Session> sessions = apogee::logger::list_sessions();
        REQUIRE(sessions.size() == 1);
        return sessions.front();
    }
};

[[nodiscard]] nlohmann::json texts(const std::vector<std::string>& replies) {
    nlohmann::json turns = nlohmann::json::array();
    for (const std::string& reply : replies) {
        turns.push_back({{"text", reply}});
    }
    return turns;
}

}  // namespace

TEST_CASE("a utility model titles and compacts the chat, and the chat's answers stay its own",
          "[chat][title][cli][helpers]") {
    HelperChat chat{texts({"first answer", "second answer"}),
                    {"Helper Title", "what was said, in short"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--verbose"}, "first question\nsecond question\n/compact\n") == 0);

    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.title == "Helper Title");
    CHECK(session.compactions == 1);
    // The summary is the helper's; the one answer kept is the chat's.
    bool summarised = false;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::System &&
            message.content.plain_text().find("what was said, in short") != std::string::npos) {
            summarised = true;
        }
    }
    CHECK(summarised);
    CHECK(replies(session) == std::vector<std::string>{"second answer"});
    // Said under --verbose, naming the model that did it.
    CHECK(chat.err.find("titled by helper: Helper Title") != std::string::npos);
    CHECK(chat.err.find("history compacted by helper") != std::string::npos);
}

TEST_CASE("a utility model restates a follow-up for retrieval; the chat is asked it as written",
          "[chat][rag][cli][helpers]") {
    HelperChat chat{texts({"Heron is the billing ledger.", "It deploys to Frankfurt."}),
                    {"Heron Notes", "Project Heron deployment region"}};
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    std::ofstream{docs / "heron.md", std::ios::binary}
        << "Project Heron is the billing ledger. It deploys to Frankfurt.\n";
    std::ofstream{docs / "kestrel.md", std::ios::binary}
        << "Project Kestrel is the push service. It deploys to Sydney.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);
    REQUIRE(chat.run({"chat", "--verbose", "--rag", "notes"},
                     "Tell me about Project Heron.\nwhere does it deploy?\n") == 0);

    // The first question stands alone and is searched as asked; the follow-up
    // is restated by the helper before the search.
    CHECK(chat.err.find("search query by helper: Project Heron deployment region") !=
          std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.title == "Heron Notes");
    CHECK(replies(session) ==
          std::vector<std::string>{"Heron is the billing ledger.", "It deploys to Frankfurt."});
    // What the chat model was asked is the user's own words.
    std::vector<std::string> asked;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::User) {
            asked.push_back(message.content.plain_text());
        }
    }
    CHECK(asked ==
          std::vector<std::string>{"Tell me about Project Heron.", "where does it deploy?"});
    // The rewrite was a side call (26n): on a pipe it is drawn nowhere, and
    // no message of the chat carries it.
    CHECK(chat.err.find("rewriting the follow-up") == std::string::npos);
    CHECK(chat.out.find("rewriting the follow-up") == std::string::npos);
    for (const ChatMessage& message : session.messages) {
        CHECK(message.content.plain_text().find("rewriting the follow-up") == std::string::npos);
    }
}

TEST_CASE("a utility model summarises a large tool result, and compacts a full context",
          "[chat][cli][helpers]") {
    // The chat model reads a 12 KB file, then answers at length; the second
    // question finds the 300-token window over 90% full.
    const std::string long_answer(1200, 'a');
    const nlohmann::json chatty = nlohmann::json::array(
        {{{"tool_calls", {{{"name", "read_file"}, {"arguments", {{"path", "big.log"}}}}}}},
         {{"text", long_answer}},
         {{"text", "second answer"}}});
    HelperChat chat{chatty,
                    {"the log, in short", "Log Review", "what was said, in short"},
                    "    context_size: 300\n",
                    ""};
    const std::filesystem::path work = chat.home.path() / "work";
    std::filesystem::create_directories(work);
    {
        std::ofstream log{work / "big.log", std::ios::binary};
        for (int line = 0; line < 400; ++line) {
            log << "INFO worker processed a batch\n";
        }
    }
    {
        std::ofstream{chat.config_path, std::ios::binary | std::ios::app}
            << "tools:\n  fs_root: " << work.string() << "\n";
    }
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--verbose", "--tools"}, "what is in big.log?\nand then?\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find("read_file's 12 KB result summarised by helper") != std::string::npos);
    CHECK(chat.err.find("compacting with helper") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.title == "Log Review");
    CHECK(session.compactions == 1);
    bool summarised = false;
    for (const ChatMessage& message : session.messages) {
        if (message.content.plain_text().find("what was said, in short") != std::string::npos) {
            summarised = true;
        }
    }
    CHECK(summarised);
    CHECK(replies(session).back() == "second answer");
}

TEST_CASE("a chat with many tools offers each turn the ones its question needs",
          "[chat][cli][tool_selection]") {
    // 26g: the native toolsets are past the threshold, so the chat holds a
    // selection, and --verbose says what each turn offered.
    const nlohmann::json chatty = nlohmann::json::array({{{"text", "it is a log"}}});
    HelperChat chat{chatty, {"Log Notes"}};
    REQUIRE(chat.run({"chat", "--verbose", "--tools"}, "what is in big.log?\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find("registered: each turn offers the ones its question needs, ranked by") !=
          std::string::npos);
    CHECK(chat.err.find("offered, and find_tools, ranked by") != std::string::npos);
}

TEST_CASE("a follow-up's tools are ranked for it restated by the utility model",
          "[chat][cli][tool_selection]") {
    // No retrieval runs, so the restatement is asked for the tools alone --
    // and only of a utility model the config names.
    const nlohmann::json chatty =
        nlohmann::json::array({{{"text", "first"}}, {{"text", "second"}}});
    HelperChat chat{chatty, {"Notes Chat", "show the commit history"}};
    REQUIRE(chat.run({"chat", "--verbose", "--tools"}, "what is in notes.txt?\nand then?\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find("tools ranked for, by helper: show the commit history") !=
          std::string::npos);
    // And the turn's tools are ranked for that restatement -- the git ones,
    // where this build can start git at all (57k: elsewhere none is offered).
    CHECK((chat.err.find("for this question: git_") != std::string::npos) ==
          apogee::tools::ToolsetOptions{}.child_processes);
}

TEST_CASE("complete with many tools offers the ones its question needs",
          "[chat][cli][tool_selection]") {
    const nlohmann::json chatty = nlohmann::json::array({{{"text", "done"}}});
    HelperChat chat{chatty, {}};
    REQUIRE(chat.run({"complete", "--verbose", "--tools", "show the commit history"}) == 0);
    INFO(chat.err);
    CHECK(chat.err.find("registered: the turn offers the ones its question needs") !=
          std::string::npos);
    CHECK(chat.err.find("offered, and find_tools, ranked by") != std::string::npos);
}

TEST_CASE("the next turn sends an earlier turn's tool result as a stub, and says so",
          "[chat][cli][budget]") {
    // 6 KB: under the utility model's summary threshold, so read whole.
    const nlohmann::json chatty = nlohmann::json::array(
        {{{"tool_calls", {{{"name", "read_file"}, {"arguments", {{"path", "notes.log"}}}}}}},
         {{"text", "it is a log"}},
         {{"text", "second answer"}}});
    HelperChat chat{chatty, {"Log Notes"}};
    const std::filesystem::path work = chat.home.path() / "work";
    std::filesystem::create_directories(work);
    {
        std::ofstream log{work / "notes.log", std::ios::binary};
        for (int line = 0; line < 200; ++line) {
            log << "INFO worker processed a batch\n";
        }
    }
    {
        std::ofstream{chat.config_path, std::ios::binary | std::ios::app}
            << "tools:\n  fs_root: " << work.string() << "\n";
    }
    REQUIRE(chat.run({"chat", "--verbose", "--tools"}, "what is in notes.log?\nand then?\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find("earlier turns' tool results sent as 1 stub") != std::string::npos);
    // The transcript keeps the result whole.
    const apogee::logger::Session session = HelperChat::only_session();
    bool whole = false;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::Tool &&
            message.content.plain_text().find("INFO worker processed a batch") !=
                std::string::npos) {
            whole = true;
        }
    }
    CHECK(whole);
    CHECK(replies(session).back() == "second answer");
}

TEST_CASE("chat and complete fit retrieval to the model's window, and say what they left out",
          "[chat][rag][cli][budget]") {
    // A 400-token window: its retrieval share has no room for an excerpt.
    HelperChat chat{
        texts({"a chat answer", "a complete answer"}), {"Budget Notes"}, "    context_size: 400\n"};
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    std::ofstream{docs / "heron.md", std::ios::binary}
        << "Project Heron is the billing ledger. It deploys to Frankfurt.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);

    REQUIRE(chat.run({"chat", "--verbose", "--rag", "notes"}, "Where does Heron deploy?\n") == 0);
    CHECK(chat.err.find("chunks fit the context budget") != std::string::npos);

    REQUIRE(chat.run({"complete", "--verbose", "--rag", "notes", "Where does Heron deploy?"}) == 0);
    CHECK(chat.err.find("chunks fit the context budget") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Attachments (26d)
// ---------------------------------------------------------------------------

TEST_CASE("a small file attached is inlined; the transcript keeps the message as typed",
          "[chat][cli][attachments]") {
    HelperChat chat{texts({"it is 7731", "yes"}), {"Code Notes"}, "    context_size: 8000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    const std::string mention = "summarize @" + notes.string() + " please";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--verbose"},
                     "/attach " + notes.string() + "\nwhat is the code?\n" + mention + "\n") == 0);
    // Named as the user typed it: a Windows path keeps its backslashes.
    CHECK(chat.err.find("attached " + notes.string() + ": 1 file, 1 chunk") != std::string::npos);
    CHECK(chat.err.find("-- inlined whole") != std::string::npos);

    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK(session.attachments[0].name == notes.string());
    // It rides the first question; the mention names what is already attached.
    CHECK(session.attachments[0].inline_at == std::optional<std::size_t>{0});
    std::vector<std::string> asked;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::User) {
            asked.push_back(message.content.plain_text());
        }
    }
    CHECK(asked == std::vector<std::string>{"what is the code?", mention});
    CHECK(std::filesystem::exists(ChatAttachments::index_for(session.chat_id)));

    // Deleting the chat deletes its index.
    REQUIRE(chat.run({"chats", "delete", session.chat_id}) == 0);
    CHECK_FALSE(std::filesystem::exists(ChatAttachments::index_for(session.chat_id)));
}

TEST_CASE("an @ mention attaches exactly as /attach would; one naming nothing stays text",
          "[chat][cli][attachments]") {
    HelperChat chat{texts({"a summary"}), {"Report"}, "    context_size: 8000\n"};
    const std::filesystem::path report = chat.home.path() / "report.md";
    std::ofstream{report, std::ios::binary} << "# Report\nSales rose.\n";
    const std::string message = "summarize @" + report.string() + " and @nowhere.txt";
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, message + "\n") == 0);
    CHECK(chat.err.find("@nowhere.txt: no file or folder there -- left as text") !=
          std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK(session.attachments[0].name == report.string());
    CHECK(session.attachments[0].inline_at == std::optional<std::size_t>{0});
    REQUIRE_FALSE(session.messages.empty());
    CHECK(session.messages.front().content.plain_text() == message);
}

namespace {

/// `chat`'s config with the helper model as the vision role too.
void with_vision_helper(const HelperChat& chat) {
    std::ifstream in{chat.config_path};
    std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    const std::string utility = "  default_utility: helper\n";
    text.replace(text.find(utility), utility.size(), utility + "  default_vision: helper\n");
    std::ofstream{chat.config_path, std::ios::binary} << text;
}

}  // namespace

TEST_CASE("chat --image attaches the picture: seen with the first message, described after",
          "[chat][cli][attachments][media]") {
    HelperChat chat{texts({"{{last_user}}", "second"}),
                    {"A red screen that says STOP.", "Pic"},
                    "    context_size: 8000\n"};
    with_vision_helper(chat);
    const std::filesystem::path picture = chat.home.path() / "stop.png";
    std::ofstream{picture, std::ios::binary} << "PNGBYTES";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--image", picture.string()}, "what is it?\nand now?\n") == 0);
    CHECK(chat.err.find("attached " + picture.string() +
                        ": 1 file, 1 chunk, described by helper") != std::string::npos);
    CHECK(chat.err.find("-- read as it is with your next message, then inlined whole") !=
          std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    REQUIRE(session.attachments[0].files.size() == 1);
    CHECK(session.attachments[0].files[0].reader == "vision: helper");
    // The transcript keeps the messages as typed: no picture saved in it.
    for (const ChatMessage& message : session.messages) {
        CHECK_FALSE(message.content.is_rich());
    }
}

TEST_CASE("a driver attaches a picture with an attach line, and hears it described",
          "[chat][cli][attachments][media][machine]") {
    HelperChat chat{
        texts({"driven answer"}), {"A chart of sales.", "Driven"}, "    context_size: 8000\n"};
    with_vision_helper(chat);
    const std::filesystem::path picture = chat.home.path() / "chart.png";
    std::ofstream{picture, std::ios::binary} << "PNGBYTES";
    const std::string input = R"({"type":"attach","path":")" + picture.generic_string() + "\"}\n" +
                              R"({"type":"user","text":"what is it?"})" + "\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
    CHECK(chat.out.find("described by helper") != std::string::npos);
    CHECK(chat.out.find("driven answer") != std::string::npos);
}

TEST_CASE("complete --image a model cannot see is described for it; a file that is no image fails",
          "[chat][cli][attachments][media]") {
    HelperChat chat{
        texts({"{{last_user}}"}), {"An invoice for 1,284.50 EUR."}, "    context_size: 8000\n"};
    with_vision_helper(chat);
    const std::filesystem::path picture = chat.home.path() / "invoice.png";
    std::ofstream{picture, std::ios::binary} << "PNGBYTES";
    INFO(chat.err);
    REQUIRE(chat.run({"complete", "--image", picture.string(), "how much?"}) == 0);
    CHECK(chat.err.find("described by helper") != std::string::npos);
    CHECK(chat.out.find("how much?") != std::string::npos);
    // Not an image, or not there: refused before anything runs.
    const std::filesystem::path notes = chat.home.path() / "notes.txt";
    std::ofstream{notes} << "text";
    CHECK(chat.run({"complete", "--image", notes.string(), "x"}) != 0);
    CHECK(chat.err.find("unsupported image type") != std::string::npos);
    CHECK(chat.run({"complete", "--image", (chat.home.path() / "gone.png").string(), "x"}) != 0);
    CHECK(chat.err.find("cannot open file") != std::string::npos);
}

TEST_CASE("complete --attach answers over a temporary index", "[chat][cli][attachments]") {
    HelperChat chat{texts({"a one-shot answer"}), {}, "    context_size: 8000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"complete", "--attach", notes.string(), "what is the code?"}) == 0);
    CHECK(chat.out.find("a one-shot answer") != std::string::npos);
    CHECK(chat.err.find("-- inlined whole") != std::string::npos);
    // Nothing kept: no chat index was made.
    std::error_code code;
    const std::filesystem::path chats = apogee::harness::attachments_dir();
    CHECK((!std::filesystem::exists(chats, code) || std::filesystem::is_empty(chats, code)));
}

TEST_CASE("a driver attaches with an attach line and hears how it went",
          "[chat][cli][attachments][machine]") {
    HelperChat chat{texts({"driven answer"}), {"Driven"}, "    context_size: 8000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    const std::string input = R"({"type":"attach","path":")" + notes.generic_string() + "\"}\n" +
                              R"({"type":"user","text":"what is the code?"})" + "\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
    CHECK(chat.out.find(R"("type":"notice")") != std::string::npos);
    CHECK(chat.out.find("-- inlined whole") != std::string::npos);
    CHECK(chat.out.find("driven answer") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.attachments.size() == 1);
}

TEST_CASE("complete --attach sends an inlined file on the prompt", "[chat][cli][attachments]") {
    HelperChat chat{texts({"{{last_user}}"}), {}, "    context_size: 8000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"complete", "--attach", notes.string(), "what is the code?"}) == 0);
    CHECK(chat.out.find("--- attached file: " + notes.generic_string() + " ---") !=
          std::string::npos);
    CHECK(chat.out.find("The launch code is 7731.") != std::string::npos);
    CHECK(chat.out.find("what is the code?") != std::string::npos);
}

TEST_CASE("a folder attached sends its map on the prompt, and never into the saved chat",
          "[chat][cli][attachments][map]") {
    const auto folder = [](const std::filesystem::path& root) {
        std::filesystem::create_directories(root / "src");
        std::filesystem::create_directories(root / "docs");
        std::ofstream{root / "src" / "main.cpp"} << "int main() {}\n";
        std::ofstream{root / "docs" / "guide.md"} << "the guide\n";
    };
    {
        // complete: the one-shot surface, through the same class.
        HelperChat chat{texts({"{{last_user}}"}), {}, "    context_size: 8000\n"};
        folder(chat.home.path() / "proj");
        INFO(chat.err);
        REQUIRE(chat.run({"complete", "--attach", (chat.home.path() / "proj").string(),
                          "where is main?"}) == 0);
        CHECK(chat.err.find("2 files, 2 chunks, with a map of its folders") != std::string::npos);
        CHECK(chat.out.find("--- map of attachment: ") != std::string::npos);
        CHECK(chat.out.find("docs/  1 file\nsrc/  1 file\n") != std::string::npos);
        CHECK(chat.out.find("where is main?") != std::string::npos);
        // A one-shot has no follow-up to walk a graph in: none is built (27n).
        CHECK(chat.err.find("graph:") == std::string::npos);
    }
    {
        // complete in machine mode: the same one-shot, the same answer.
        HelperChat chat{texts({"{{last_user}}"}), {}, "    context_size: 8000\n"};
        folder(chat.home.path() / "proj");
        INFO(chat.err);
        REQUIRE(chat.run({"complete", "--output-format", "stream-json", "--attach",
                          (chat.home.path() / "proj").string(), "where is main?"}) == 0);
        CHECK(chat.out.find("with a map of its folders") != std::string::npos);
        CHECK(chat.out.find("graph:") == std::string::npos);
    }
    {
        // chat: the map rides the request; the saved message is as typed.
        HelperChat chat{texts({"{{last_user}}"}), {"Mapped"}, "    context_size: 8000\n"};
        folder(chat.home.path() / "proj");
        INFO(chat.err);
        REQUIRE(chat.run({"chat"}, "/attach " + (chat.home.path() / "proj").string() +
                                       "\nwhere is main?\n") == 0);
        CHECK(chat.out.find("--- map of attachment: ") != std::string::npos);
        const apogee::logger::Session session = HelperChat::only_session();
        REQUIRE(session.attachments.size() == 1);
        REQUIRE(session.attachments[0].map_at.has_value());
        const apogee::harness::ChatMessage& asked =
            session.messages.at(*session.attachments[0].map_at);
        CHECK(asked.content.plain_text() == "where is main?");
        // A chat's folder of code is graphed in its index, and said (27n).
        CHECK(chat.err.find("graph: ") != std::string::npos);
        CHECK(chat.err.find("(supported: cpp 1; skipped: .md 1)") != std::string::npos);
        REQUIRE(session.attachments[0].graph.has_value());
        CHECK(session.attachments[0].graph->label == "proj");
    }
}

TEST_CASE("an inlined attachment whose exchange the budget dropped is retrieved from then on",
          "[chat][cli][attachments]") {
    // A 4,000-token window holds 2,000 after the reserve; the second question
    // alone is 1,600, so the first exchange -- and the file it carried -- go.
    HelperChat chat{texts({"one", "two"}), {"Dropped"}, "    context_size: 4000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << std::string(1600, 'n') << "\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, "/attach " + notes.string() + "\nfirst\n" + std::string(6400, 'q') +
                                   "\n") == 0);
    CHECK(chat.err.find("-- inlined whole") != std::string::npos);
    CHECK(chat.err.find("no longer fits the conversation whole") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK_FALSE(session.attachments[0].inline_at.has_value());
}

TEST_CASE("compaction moves an inlined attachment to retrieval", "[chat][cli][attachments]") {
    // A 2,000-token window: the second question takes it past 90%.
    HelperChat chat{
        texts({"one", "two"}), {"Compacted", "what was said"}, "    context_size: 2000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << std::string(600, 'n') << "\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, "/attach " + notes.string() + "\nfirst\n" + std::string(7200, 'q') +
                                   "\n") == 0);
    CHECK(chat.err.find("-- inlined whole") != std::string::npos);
    CHECK(chat.err.find("compaction folded the messages the attachments rode") !=
          std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK_FALSE(session.attachments[0].inline_at.has_value());
}

namespace {

/// The user text of the turn `chats show` lists `name` on, or empty.
[[nodiscard]] std::string shown_on(HelperChat& chat, const std::string& chat_id,
                                   const std::string& name) {
    if (chat.run({"chats", "show", chat_id, "--output-format", "json"}) != 0) {
        return {};
    }
    const nlohmann::json shown = nlohmann::json::parse(chat.out);
    for (const nlohmann::json& turn : shown.at("turns")) {
        for (const nlohmann::json& attachment : turn.at("user").at("attachments")) {
            if (attachment.at("name") == name) {
                return turn.at("user").at("text").get<std::string>();
            }
        }
    }
    return {};
}

}  // namespace

TEST_CASE("a system prompt added moves the attachments with the messages they ride",
          "[chat][cli][attachments][doors][57q]") {
    // The prompt is added at the head (52d), so every message after it moves
    // by one; the anchors did not, and the file inlined on turn one was
    // dropped as gone -- "no longer fits" on a 32k window -- and retrieved
    // for good.
    HelperChat chat{
        texts({"one", "two sent: {{first_user}}"}), {"Prompted"}, "    context_size: 32768\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.txt";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, "/attach " + notes.string() + "\none\n/system Be terse.\ntwo\n") ==
            0);
    CHECK(chat.err.find("-- inlined whole") != std::string::npos);
    CHECK(chat.err.find("no longer fits") == std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.messages.front().content.plain_text() == "Be terse.");
    REQUIRE(session.attachments.size() == 1);
    REQUIRE(session.attachments[0].inline_at.has_value());
    CHECK(session.messages.at(*session.attachments[0].inline_at).content.plain_text() == "one");
    // Turn two's request still carried the file on turn one's message.
    CHECK(replies(session).back().find("The launch code is 7731.") != std::string::npos);
    CHECK(shown_on(chat, session.chat_id, session.attachments[0].name) == "one");
}

TEST_CASE("a collection gets what the attachments leave of the retrieval share",
          "[chat][cli][attachments][rag]") {
    // A 7,000-token window: 3,500 after the reserve, 700 of it retrieval's.
    // The attachment's four excerpts take about 600; a collection's chunk
    // needs about 180, and so none fits beside them.
    HelperChat chat{texts({"answered"}), {"Shared"}, "    context_size: 7000\n"};
    std::string manual;
    for (int chunk = 0; chunk < 12; ++chunk) {
        std::string piece(448, 'x');
        for (std::size_t at = 63; at < piece.size(); at += 64) {
            piece[at] = ' ';  // words, not one long token
        }
        if (chunk % 3 == 0) {
            piece.replace(200, 9, " zarquon ");  // a word in this chunk alone
        }
        manual += piece;
    }
    const std::filesystem::path file = chat.home.path() / "manual.txt";
    std::ofstream{file, std::ios::binary} << manual;
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    for (const char* name : {"a.md", "b.md"}) {
        std::ofstream{docs / name, std::ios::binary} << "zarquon " << std::string(480, 'w') << "\n";
    }
    INFO(chat.err);
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);
    REQUIRE(chat.run({"chat", "--rag", "notes"}, "/attach " + file.string() + "\nzarquon?\n") == 0);
    CHECK(chat.err.find("excerpts from the attachments") != std::string::npos);
    CHECK(chat.err.find("0 of 2 chunks fit the context budget") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Whether the model thinks first (26i)
// ---------------------------------------------------------------------------

TEST_CASE("/think shows and sets the chat's thinking, and the session keeps it",
          "[chat][cli][thinking]") {
    HelperChat chat{texts({"first answer"}), {"Thinking Title"}, "    thinking_budget: 512\n"};
    REQUIRE(chat.run({"chat"}, "/think\n/think off\nfirst question\n/think sometimes\n") == 0);
    const std::string said = chat.out + chat.err;
    // Bare: what the next question gets -- the backend's budget included.
    CHECK(said.find("thinking: on, at most 512 tokens") != std::string::npos);
    CHECK(said.find("not a thinking mode: 'sometimes' (on, off or auto)") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.params.thinking == apogee::harness::ThinkingMode::Off);
    // The budget stayed the backend's: only what was set is saved.
    CHECK_FALSE(session.params.thinking_budget.has_value());
    // Off asks no judge: the helper's one reply went to the title.
    CHECK(session.title == "Thinking Title");
}

TEST_CASE(
    "chat --think auto asks the utility model per question, and --verbose says what it decided",
    "[chat][cli][thinking][helpers]") {
    HelperChat chat{texts({"Rayleigh scattering."}), {"no", "Sky Title"}};
    REQUIRE(chat.run({"chat", "--think", "auto", "--think-budget", "256", "--verbose"},
                     "Why is the sky blue?\n") == 0);
    CHECK(chat.err.find("thinking: auto -- off, by the utility model") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.params.thinking == apogee::harness::ThinkingMode::Auto);
    CHECK(session.params.thinking_budget == 256);
    // The judge took exactly its one reply, before the title.
    CHECK(session.title == "Sky Title");
    CHECK(replies(session) == std::vector<std::string>{"Rayleigh scattering."});
}

TEST_CASE("what --think asks for reaches the model, and the backend's default otherwise",
          "[chat][cli][thinking]") {
    // The mock's `{{thinking}}` says what the request carried.
    HelperChat chat{texts({"{{thinking}}", "{{thinking}}"}),
                    {"Title"},
                    "    thinking: off\n    thinking_budget: 128\n"};
    REQUIRE(chat.run({"chat", "--think", "on"}, "first\n/think auto\nsecond\n") == 0);
    // `/think auto` with a judge that says nothing useful ("Title") -- the
    // rule, and "second" is short and plain.
    CHECK(replies(HelperChat::only_session()) == std::vector<std::string>{"on:128", "off:128"});

    HelperChat complete{texts({"{{thinking}}"}), {"unused"}, "    thinking: off\n"};
    REQUIRE(complete.run({"complete", "hello"}) == 0);
    CHECK(complete.out.find("off") != std::string::npos);
    REQUIRE(complete.run({"complete", "--think", "on", "--think-budget", "64", "hello"}) == 0);
    CHECK(complete.out.find("on:64") != std::string::npos);
}

TEST_CASE("/effort shows and sets the chat's level, which reaches the model and is saved",
          "[chat][cli][thinking][effort]") {
    // The mock's `{{thinking}}` says what each request carried (39a).
    HelperChat chat{texts({"{{thinking}}", "{{thinking}}", "{{thinking}}"}),
                    {"Title"},
                    "    thinking: off\n    thinking_budget: 128\n"};
    REQUIRE(chat.run({"chat"},
                     "/effort\nfirst\n/effort high\nsecond\n/effort bogus\n/think\n"
                     "/effort auto\nthird\n") == 0);
    const std::string said = chat.out + chat.err;
    INFO(said);
    // Bare: no level, the backend's budget, and the choices.
    CHECK(said.find("effort: auto (thinking off, at most 128 tokens) -- low, medium, high, "
                    "xhigh, max, or auto") != std::string::npos);
    // A level asked for turns thinking on, and stands in for the budget.
    CHECK(said.find("effort: high (thinking on)") != std::string::npos);
    CHECK(said.find("not an effort level: 'bogus' (low, medium, high, xhigh or max, or auto)") !=
          std::string::npos);
    CHECK(said.find("thinking: on, effort high") != std::string::npos);
    CHECK(said.find("effort: auto (thinking on, at most 128 tokens)") != std::string::npos);
    CHECK(replies(HelperChat::only_session()) ==
          std::vector<std::string>{"off:128", "on@high", "on:128"});
    CHECK_FALSE(HelperChat::only_session().params.effort.has_value());
}

TEST_CASE(
    "the --effort flag sets the level at launch, is saved and resumed, and never joins a budget",
    "[chat][cli][thinking][effort]") {
    HelperChat chat{texts({"{{thinking}}", "{{thinking}}"}), {"Title"}};
    REQUIRE(chat.run({"chat", "--effort", "max"}, "first\n") == 0);
    const apogee::logger::Session saved = HelperChat::only_session();
    CHECK(saved.params.effort == apogee::harness::Effort::Max);
    CHECK_FALSE(saved.params.thinking_budget.has_value());
    // Resumed, the level holds.
    REQUIRE(chat.run({"chat", "--resume", saved.chat_id}, "second\n") == 0);
    CHECK(replies(HelperChat::only_session()) == std::vector<std::string>{"on@max", "on@max"});
    // A level and a budget are one control: both at once is a usage error.
    CHECK(chat.run({"chat", "--effort", "low", "--think-budget", "64"}, "") != 0);
    CHECK(chat.err.find("--effort") != std::string::npos);
    CHECK(chat.run({"chat", "--effort", "extreme"}, "") != 0);

    HelperChat complete{texts({"{{thinking}}"}), {"unused"}};
    REQUIRE(complete.run({"complete", "--effort", "medium", "hello"}) == 0);
    CHECK(complete.out.find("on@medium") != std::string::npos);
    CHECK(complete.run({"complete", "--effort", "low", "--think-budget", "64", "hello"}) != 0);
}

TEST_CASE("/thinking-display says who writes the line, and flips the display for the chat",
          "[chat][cli][thinking][summary]") {
    // 43: chatty's reasoning, by the helper -- the utility model, local and
    // not the chat model.
    HelperChat chat{texts({"fine"}), {"Title"}};
    REQUIRE(chat.run({"chat"},
                     "/thinking-display\n/thinking-display raw\n"
                     "/thinking-display sideways\n/thinking-display\n") == 0);
    const std::string said = chat.out + chat.err;
    INFO(said);
    CHECK(said.find("thinking display: summary -- a line of what it is doing, written by helper "
                    "(summary or raw)") != std::string::npos);
    CHECK(said.find("thinking display: raw -- the reasoning as it streams\n") != std::string::npos);
    CHECK(said.find("not a thinking display: 'sideways' (summary or raw)") != std::string::npos);
    CHECK(said.find("thinking display: raw -- the reasoning as it streams (summary or raw)") !=
          std::string::npos);
    REQUIRE(chat.run({"config", "get", "ui.thinking_display"}) == 0);
    CHECK(chat.out == "summary\n");

    // The config's default, read and said; and a word outside the two refused.
    HelperChat raw{texts({"fine"}), {"Title"}, "", "ui:\n  thinking_display: raw\n"};
    REQUIRE(raw.run({"chat"}, "/thinking-display\n") == 0);
    CHECK((raw.out + raw.err).find("thinking display: raw") != std::string::npos);
    REQUIRE(raw.run({"config", "get", "ui.thinking_display"}) == 0);
    CHECK(raw.out == "raw\n");
    HelperChat bad{texts({"fine"}), {"Title"}, "", "ui:\n  thinking_display: sideways\n"};
    CHECK(bad.run({"chat"}, "") != 0);
    CHECK(bad.err.find("ui.thinking_display: unknown value 'sideways' (accepted: summary, raw)") !=
          std::string::npos);
}

TEST_CASE("complete takes the same thinking flags, and refuses a bad one",
          "[chat][cli][thinking][helpers]") {
    HelperChat chat{texts({"391"}), {"yes"}};
    REQUIRE(chat.run({"complete", "--think", "auto", "--verbose", "Hello there!"}) == 0);
    CHECK(chat.err.find("thinking: auto -- on, by the utility model") != std::string::npos);
    CHECK(chat.run({"complete", "--think", "sometimes", "Hello"}) != 0);
    CHECK(chat.run({"complete", "--think-budget", "-1", "Hello"}) != 0);
    CHECK(chat.run({"chat", "--think", "sometimes"}, "") != 0);
}

// ---------------------------------------------------------------------------
// The conversation's saved state (26j)
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] std::size_t occurrences(std::string_view text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE("a chat names its conversation to its backend, and saves it at a clean exit",
          "[chat][cli][prompt-cache]") {
    // The mock's `{{conversation}}` says which chat it was named for, and its
    // save says it was asked.
    HelperChat chat{texts({"{{conversation}}"}), {"Title"}};
    REQUIRE(chat.run({"chat", "--verbose"}, "hello\n") == 0);
    const apogee::logger::Session first = HelperChat::only_session();
    CHECK(replies(first) == std::vector<std::string>{first.chat_id});
    CHECK(occurrences(chat.err, "nothing saved for " + first.chat_id) == 1);

    // Resumed, the same conversation is named again.
    REQUIRE(chat.run({"chat", "--resume", first.chat_id}, "again\n") == 0);
    CHECK(replies(HelperChat::only_session()) ==
          std::vector<std::string>{first.chat_id, first.chat_id});
}

TEST_CASE("a compacted chat's state is saved after the turn that reads it",
          "[chat][cli][prompt-cache][helpers]") {
    HelperChat chat{texts({"one", "two", "three"}), {"Title", "what was said"}};
    REQUIRE(chat.run({"chat", "--verbose"}, "first\nsecond\n/compact\nthird\n") == 0);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.compactions == 1);
    // Once after the third turn, once at the exit.
    CHECK(occurrences(chat.err, "nothing saved for " + session.chat_id) == 2);
}

// ---------------------------------------------------------------------------
// Recall across chats (26l)
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] std::size_t recalled_chats(const HelperChat& chat) {
    return apogee::agentloop::RecallIndex{chat.home.path() / "memory" / "chats.db", std::nullopt}
        .chats();
}

/// The first chat: two turns stating a fact, summarised at its exit.
[[nodiscard]] std::string first_chat(HelperChat& chat) {
    REQUIRE(chat.run({"chat", "--verbose"}, "Our project uses Postgres 16.\nThanks.\n") == 0);
    CHECK(chat.err.find("[memory] summarised for recall by helper") != std::string::npos);
    const std::string id = HelperChat::only_session().chat_id;
    // The next chat echoes what it was sent, and titles itself.
    (void)chat.script("chatty", texts({"{{system}}"}));
    (void)chat.script("helper", texts({"Later Title"}));
    return id;
}

}  // namespace

TEST_CASE("a finished chat is recalled in a new one, and never written into it",
          "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    CHECK(recalled_chats(chat) == 1);

    REQUIRE(chat.run({"chat"}, "Which Postgres version does the project use?\n") == 0);
    CHECK((chat.out + chat.err).find("[memory] 1 past chat") != std::string::npos);
    const auto sessions = apogee::logger::list_sessions();
    REQUIRE(sessions.size() == 2);
    const apogee::logger::Session& later =
        sessions.front().chat_id == first ? sessions.back() : sessions.front();
    // The model was handed the summary, as notes on an earlier conversation.
    const std::string sent = replies(later).front();
    CHECK(sent.find(std::string{apogee::agentloop::kRecallHeader}) != std::string::npos);
    CHECK(sent.find("Postgres 16") != std::string::npos);
    // Transient: no message of the new chat carries it.
    for (const ChatMessage& message : later.messages) {
        if (message.role != apogee::harness::Role::Assistant) {
            CHECK(message.content.plain_text().find("Postgres 16") == std::string::npos);
        }
    }
}

TEST_CASE("a driven chat's memory event names the chats it recalled",
          "[chat][cli][recall][helpers][machine]") {
    // 52a: the id the driver can open, and the title and date the model was
    // handed in the summary.
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     R"({"type":"user","text":"Which Postgres version does the project use?"})"
                     "\n") == 0);
    std::optional<nlohmann::json> memory;
    std::istringstream lines{chat.out};
    for (std::string line; std::getline(lines, line);) {
        const nlohmann::json event = nlohmann::json::parse(line);
        if (event.at("type") == "memory") {
            memory = event;
        }
    }
    REQUIRE(memory.has_value());
    CHECK(memory->at("chats") == 1);
    REQUIRE(memory->at("sessions").size() == 1);
    const nlohmann::json& recalled = memory->at("sessions")[0];
    CHECK(recalled.at("id") == first);
    CHECK(recalled.at("name") == "Title");
    // The file's date, stamped by the save after the chat's last turn.
    CHECK(recalled.at("updated") ==
          apogee::logger::load(first, apogee::logger::KnownDependencies{}).session.updated_at);
}

TEST_CASE("recall stops for a run, for a session, and for good when the chat is deleted",
          "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    const std::string question = "Which Postgres version does the project use?\n";
    const auto recalled_in_last = [] {
        const auto sessions = apogee::logger::list_sessions();
        for (const auto& session : sessions) {
            for (const std::string& reply : replies(session)) {
                if (reply.find(std::string{apogee::agentloop::kRecallHeader}) !=
                    std::string::npos) {
                    return true;
                }
            }
        }
        return false;
    };

    REQUIRE(chat.run({"chat", "--no-recall"}, question) == 0);
    CHECK_FALSE(recalled_in_last());
    REQUIRE(chat.run({"chat"}, "/recall off\n" + question) == 0);
    CHECK_FALSE(recalled_in_last());

    REQUIRE(chat.run({"chats", "delete", first}) == 0);
    CHECK(recalled_chats(chat) == 0);
    REQUIRE(chat.run({"chat"}, question) == 0);
    CHECK_FALSE(recalled_in_last());
}

TEST_CASE("a private chat, or one of a single turn, is never summarised",
          "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    REQUIRE(chat.run({"chat", "--verbose"}, "Postgres 16.\n/private\nThanks.\n") == 0);
    CHECK(chat.err.find("summarised for recall by") == std::string::npos);
    CHECK(chat.err.find("it will never be summarised for recall") != std::string::npos);
    CHECK(recalled_chats(chat) == 0);
    CHECK(HelperChat::only_session().private_chat);

    HelperChat single{texts({"Noted."}), {"Title", "The project uses Postgres 16."}};
    REQUIRE(single.run({"chat", "--verbose"}, "Postgres 16.\n") == 0);
    CHECK(recalled_chats(single) == 0);
}

TEST_CASE("complete never recalls", "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    (void)first_chat(chat);
    REQUIRE(chat.run({"complete", "Which Postgres version does the project use?"}) == 0);
    CHECK(chat.out.find(std::string{apogee::agentloop::kRecallHeader}) == std::string::npos);
}

TEST_CASE("a chat a process left behind is summarised at the next start, an open one is not",
          "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "Left behind: Postgres 16."}};
    REQUIRE(chat.run({"chat", "--no-recall"}, "Our project uses Postgres 16.\nThanks.\n") == 0);
    const std::string id = HelperChat::only_session().chat_id;
    // As if it had died: no summary, and a marker naming a process gone.
    apogee::agentloop::RecallIndex{chat.home.path() / "memory" / "chats.db", std::nullopt}.remove(
        id);
    std::filesystem::create_directories(chat.home.path() / "memory" / "pending");
    std::ofstream{chat.home.path() / "memory" / "pending" / id} << "999999999\n";
    // And another chat still open in a process that is running: init or
    // launchd on POSIX, the System process on Windows, where there is no 1.
#if defined(_WIN32)
    constexpr std::string_view kAlwaysRunning = "4\n";
#else
    constexpr std::string_view kAlwaysRunning = "1\n";
#endif
    std::ofstream{chat.home.path() / "memory" / "pending" / "open-elsewhere"} << kAlwaysRunning;

    (void)chat.script("helper", texts({"Left behind: Postgres 16."}));
    REQUIRE(chat.run({"chat"}, "") == 0);
    CHECK(chat.err.find("left by a chat that did not finish") != std::string::npos);
    CHECK(recalled_chats(chat) == 1);
    CHECK_FALSE(std::filesystem::exists(chat.home.path() / "memory" / "pending" / id));
    CHECK(std::filesystem::exists(chat.home.path() / "memory" / "pending" / "open-elsewhere"));
}

TEST_CASE("a chat never recalls itself, and is not summarised again unchanged",
          "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    // Resumed and asked: its own summary is not "an earlier conversation".
    REQUIRE(chat.run({"chat", "--resume", first},
                     "Which Postgres version does the project use?\n") == 0);
    CHECK((chat.out + chat.err).find("past chat") == std::string::npos);
    // Continued, it is summarised again, as it now stands.
    CHECK(chat.err.find("[memory] summarised for recall") != std::string::npos);
    // Resumed and left as it was: the summary it has stands.
    REQUIRE(chat.run({"chat", "--resume", first, "--verbose"}, "") == 0);
    CHECK(chat.err.find("summarised for recall") == std::string::npos);
}

TEST_CASE("/private takes back a summary already kept", "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    REQUIRE(recalled_chats(chat) == 1);
    REQUIRE(chat.run({"chat", "--resume", first}, "/private\n") == 0);
    CHECK(recalled_chats(chat) == 0);
}

TEST_CASE("a recorded decision is recalled beside past chats", "[chat][cli][recall][helpers]") {
    HelperChat chat{texts({"{{system}}"}), {"Title"}};
    std::filesystem::create_directories(chat.home.path() / "embeddings");
    apogee::embedstore::Store{chat.home.path() / "embeddings" / "knowledge.db"}.replace_source(
        "record-1", {"Decision: the migration targets Postgres 16, chosen for its JSON support."});
    REQUIRE(chat.run({"chat"}, "Which Postgres version does the migration target?\n") == 0);
    CHECK((chat.out + chat.err).find("[memory] 1 decision") != std::string::npos);
    CHECK(replies(HelperChat::only_session()).front().find("Postgres 16") != std::string::npos);
}

TEST_CASE("recall never bills a backend for a summary", "[chat][recall]") {
    apogee::harness::Harness harness{apogee::harness::Config{}};
    apogee::backends::MockProvider::Options billed;
    billed.backend_name = "billed";
    billed.metered = true;
    harness.register_provider("billed", std::make_shared<apogee::backends::MockProvider>(billed));
    apogee::backends::MockProvider::Options local;
    local.backend_name = "local";
    harness.register_provider("local", std::make_shared<apogee::backends::MockProvider>(local));
    harness.use_default_router();
    std::string reason;
    CHECK(apogee::commands::recall_summariser(harness, {}, "local", reason) == "local");
    CHECK(apogee::commands::recall_summariser(harness, {}, "billed", reason).empty());
    CHECK(reason.find("billed per call") != std::string::npos);
    apogee::harness::Config config;
    config.models.default_utility = "local";
    CHECK(apogee::commands::recall_summariser(harness, config, "billed", reason) == "local");
}

TEST_CASE("machine mode hears a turn's side calls as tool_status lines",
          "[chat][cli][helpers][machine][side-call]") {
    // The tool-summary and compaction turn of the test above, driven: each
    // side call is the existing display-prose event (26n), never new vocabulary.
    const std::string long_answer(1200, 'a');
    const nlohmann::json chatty = nlohmann::json::array(
        {{{"tool_calls", {{{"name", "read_file"}, {"arguments", {{"path", "big.log"}}}}}}},
         {{"text", long_answer}},
         {{"text", "second answer"}}});
    HelperChat chat{chatty,
                    {"the log, in short", "Log Review", "what was said, in short"},
                    "    context_size: 300\n",
                    ""};
    const std::filesystem::path work = chat.home.path() / "work";
    std::filesystem::create_directories(work);
    {
        std::ofstream log{work / "big.log", std::ios::binary};
        for (int line = 0; line < 400; ++line) {
            log << "INFO worker processed a batch\n";
        }
    }
    std::ofstream{chat.config_path, std::ios::binary | std::ios::app}
        << "tools:\n  fs_root: " << work.string() << "\n";
    const std::string input = std::string{R"({"type":"user","text":"what is in big.log?"})"} +
                              "\n" + R"({"type":"user","text":"and then?"})" + "\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                      "stream-json"},
                     input) == 0);
    CHECK(chat.out.find(R"("type":"tool_status")") != std::string::npos);
    CHECK(chat.out.find("utility — summarising read_file's 12 KB result with helper") !=
          std::string::npos);
    CHECK(chat.out.find("utility — compacting the conversation with helper") != std::string::npos);
    // Display prose only: the saved chat carries none of it.
    for (const ChatMessage& message : HelperChat::only_session().messages) {
        CHECK(message.content.plain_text().find("compacting the conversation") ==
              std::string::npos);
    }
}

TEST_CASE("machine mode hears a follow-up's rewrite as a tool_status line",
          "[chat][rag][cli][helpers][machine][side-call]") {
    HelperChat chat{texts({"Heron is the billing ledger.", "It deploys to Frankfurt."}),
                    {"Heron Notes", "Project Heron deployment region"}};
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    std::ofstream{docs / "heron.md", std::ios::binary}
        << "Project Heron is the billing ledger. It deploys to Frankfurt.\n";
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);
    const std::string input =
        std::string{R"({"type":"user","text":"Tell me about Project Heron."})"} + "\n" +
        R"({"type":"user","text":"where does it deploy?"})" + "\n";
    REQUIRE(chat.run({"chat", "--rag", "notes", "--input-format", "stream-json", "--output-format",
                      "stream-json"},
                     input) == 0);
    // Once: the first question stands alone and is not restated.
    const std::string said = "utility — rewriting the follow-up into a search query with helper";
    CHECK(chat.out.find(said) != std::string::npos);
    CHECK(chat.out.find(said) == chat.out.rfind(said));
}

TEST_CASE("machine mode hears the rerank judge as a tool_status line",
          "[chat][rag][cli][helpers][machine][side-call]") {
    HelperChat chat{texts({"Heron is the billing ledger."}), {"[1]", "Heron Notes"}};
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    std::ofstream{docs / "heron.md", std::ios::binary}
        << "Project Heron is the billing ledger. It deploys to Frankfurt.\n";
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);
    REQUIRE(chat.run({"chat", "--rag", "notes", "--rerank", "on", "--input-format", "stream-json",
                      "--output-format", "stream-json"},
                     std::string{R"({"type":"user","text":"Tell me about Project Heron."})"} +
                         "\n") == 0);
    CHECK(chat.out.find("rerank — judging") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Session permission presets (26o)
// ---------------------------------------------------------------------------

namespace {

/// A chat model that writes a file, then says what the tool answered.
[[nodiscard]] nlohmann::json writes_a_file() {
    return nlohmann::json::array(
        {{{"tool_calls",
           {{{"name", "write_file"}, {"arguments", {{"path", "out.txt"}, {"content", "hello"}}}}}}},
         {{"text", "{{last_tool_result}}"}}});
}

void sandboxed(HelperChat& chat) {
    std::filesystem::create_directories(chat.home.path() / "work");
    std::ofstream{chat.config_path, std::ios::binary | std::ios::app}
        << "tools:\n  fs_root: " << (chat.home.path() / "work").string() << "\n";
}

}  // namespace

TEST_CASE("complete --allow is the user answering at invocation; without it, denied as ever",
          "[chat][cli][permissions][presets]") {
    HelperChat chat{writes_a_file(), {"unused"}};
    sandboxed(chat);
    const std::filesystem::path written = chat.home.path() / "work" / "out.txt";
    REQUIRE(chat.run({"complete", "--tools", "write it"}) == 0);
    CHECK_FALSE(std::filesystem::exists(written));
    CHECK(chat.out.find("denied") != std::string::npos);

    REQUIRE(chat.run({"complete", "--tools", "--allow", "write_file", "write it"}) == 0);
    CHECK(std::filesystem::exists(written));

    // A typo grants nothing, and says what would have.
    CHECK(chat.run({"complete", "--tools", "--allow", "wrte_file", "write it"}) != 0);
    CHECK(chat.err.find("write_file") != std::string::npos);
    // Without tools there is nothing to answer for.
    CHECK(chat.run({"complete", "--allow", "write_file", "write it"}) != 0);
}

namespace {

/// A gated tool every chat holds, eleven letters wide as the permission
/// table's longest names are: `run_command` where this build can start a
/// program, `delete_note` where it cannot and the shell is not offered (57k).
[[nodiscard]] std::string_view denied_tool() {
    return apogee::tools::ToolsetOptions{}.child_processes ? "run_command" : "delete_note";
}

}  // namespace

TEST_CASE("a repeated --allow, --deny or --allow-host is taken whole, on chat and complete",
          "[chat][cli][permissions][presets]") {
    // Each flag is repeatable for real: a second use was refused by the
    // parser ("At Most 1 required but received 2") until 27i.
    HelperChat chat{texts({"fine"}), {"Title"}};
    const std::string denied{denied_tool()};
    REQUIRE(chat.run({"chat", "--tools", "--allow", "write_file", "--allow", "edit_file", "--deny",
                      denied, "--deny", "example.org", "--allow-host", "docs.python.org",
                      "--allow-host", "en.wikipedia.org"},
                     "/permissions\n") == 0);
    const std::string said = chat.out + chat.err;
    CHECK(said.find("write_file   allow  (this session)") != std::string::npos);
    CHECK(said.find("edit_file    allow  (this session)") != std::string::npos);
    CHECK(said.find(denied + "  deny   (this session)") != std::string::npos);
    CHECK(said.find("website example.org: deny (this session)") != std::string::npos);
    CHECK(said.find("website docs.python.org: allow (this session)") != std::string::npos);
    CHECK(said.find("website en.wikipedia.org: allow (this session)") != std::string::npos);

    HelperChat once{writes_a_file(), {"unused"}};
    sandboxed(once);
    REQUIRE(once.run({"complete", "--tools", "--allow", "edit_file", "--allow", "write_file",
                      "--deny", denied, "--deny", "delete_file", "--allow-host", "docs.python.org",
                      "--allow-host", "en.wikipedia.org", "write it"}) == 0);
    CHECK(std::filesystem::exists(once.home.path() / "work" / "out.txt"));
}

TEST_CASE("chat --allow writes without asking, and a fresh chat asks again",
          "[chat][cli][permissions][presets]") {
    HelperChat chat{writes_a_file(), {"Title"}};
    sandboxed(chat);
    const std::filesystem::path written = chat.home.path() / "work" / "out.txt";
    REQUIRE(chat.run({"chat", "--tools", "--allow", "write_file"}, "write it\n") == 0);
    CHECK(std::filesystem::exists(written));
    std::filesystem::remove(written);
    // Grants die with the process: on a pipe nobody can be asked, so denied.
    REQUIRE(chat.run({"chat", "--tools"}, "write it\n") == 0);
    CHECK_FALSE(std::filesystem::exists(written));
}

TEST_CASE("a permission mode at launch: accept-edits writes unasked, plan refuses and says so",
          "[chat][cli][permissions][modes]") {
    // 39b, on a pipe where nobody can be asked: manual is denied as ever.
    HelperChat chat{writes_a_file(), {"Title"}};
    sandboxed(chat);
    const std::filesystem::path written = chat.home.path() / "work" / "out.txt";
    REQUIRE(chat.run({"chat", "--tools", "--permission-mode", "accept-edits"}, "write it\n") == 0);
    CHECK(std::filesystem::exists(written));
    std::filesystem::remove(written);

    // Plan: refused at the gate over an allow, the refusal naming the mode,
    // and the turn's system prompt carrying the note.
    HelperChat plan{
        nlohmann::json::array({{{"tool_calls",
                                 {{{"name", "write_file"},
                                   {"arguments", {{"path", "out.txt"}, {"content", "hello"}}}}}}},
                               {{"text", "{{last_tool_result}} || {{system}}"}}}),
        {"Title"}};
    sandboxed(plan);
    REQUIRE(plan.run({"chat", "--tools", "--allow", "write_file", "--permission-mode", "plan"},
                     "write it\n") == 0);
    CHECK_FALSE(std::filesystem::exists(plan.home.path() / "work" / "out.txt"));
    const std::vector<std::string> said = replies(HelperChat::only_session());
    REQUIRE_FALSE(said.empty());
    CHECK(said.back().find("'write_file' was not run: plan mode is on") != std::string::npos);
    CHECK(said.back().find("Plan mode is on. Research the request") != std::string::npos);
    // The note rode the turn alone: the saved chat holds no system line of it
    // (the answer above only echoes what the request carried).
    for (const ChatMessage& message : HelperChat::only_session().messages) {
        if (message.role == apogee::harness::Role::System) {
            CHECK(message.content.plain_text().find("Plan mode is on.") == std::string::npos);
        }
    }
    CHECK(chat.run({"chat", "--permission-mode", "sideways"}, "") != 0);
}

TEST_CASE("/permission-mode shows and sets the mode, bypass asked for unless allowed at launch",
          "[chat][cli][permissions][modes]") {
    HelperChat chat{writes_a_file(), {"Title"}};
    sandboxed(chat);
    const std::filesystem::path written = chat.home.path() / "work" / "out.txt";
    REQUIRE(chat.run({"chat", "--tools"},
                     "/permission-mode\n/permission-mode plan\n/permissions\n"
                     "/permission-mode bypass\n/permission-mode sideways\n"
                     "/permission-mode accept-edits\nwrite it\n") == 0);
    const std::string said = chat.out + chat.err;
    INFO(said);
    CHECK(said.find("permission mode: manual -- each gated tool asks, as configured (manual, "
                    "accept-edits, plan, dont-ask or bypass; Shift+Tab cycles)") !=
          std::string::npos);
    CHECK(said.find("permission mode: plan -- nothing that writes runs; the model plans") !=
          std::string::npos);
    CHECK(said.find("mode: plan -- nothing that writes runs; the model plans\n") !=
          std::string::npos);
    CHECK(said.find("write_file   deny   (plan mode)") != std::string::npos);
    // Bypass not allowed at launch is asked for -- and a pipe has nobody to
    // say yes, so it is refused.
    CHECK(said.find("bypass needs a yes from someone at the keyboard, or --allow-bypass at "
                    "launch") != std::string::npos);
    CHECK(said.find("not a permission mode: 'sideways'") != std::string::npos);
    // Accept-edits holds from the next call: the write ran unasked.
    CHECK(std::filesystem::exists(written));
    std::filesystem::remove(written);

    // Allowed at launch, bypass is a mode like any other.
    REQUIRE(chat.run({"chat", "--tools", "--allow-bypass"},
                     "/permission-mode bypass\nwrite it\n") == 0);
    CHECK((chat.out + chat.err)
              .find("permission mode: bypass -- nothing asks; a deny still "
                    "refuses") != std::string::npos);
    CHECK(std::filesystem::exists(written));
}

TEST_CASE("machine mode takes the permission mode at launch, asking nothing it covers",
          "[chat][cli][permissions][modes][machine]") {
    HelperChat chat{writes_a_file(), {"Title"}};
    sandboxed(chat);
    const std::string input = std::string{R"({"type":"user","text":"write it"})"} + "\n";
    REQUIRE(chat.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                      "stream-json", "--permission-mode", "accept-edits"},
                     input) == 0);
    CHECK(chat.out.find(R"("type":"question")") == std::string::npos);
    CHECK(std::filesystem::exists(chat.home.path() / "work" / "out.txt"));
    std::filesystem::remove(chat.home.path() / "work" / "out.txt");
    // Dont-ask: what would have been a question is refused unasked.
    REQUIRE(chat.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                      "stream-json", "--permission-mode", "dont-ask"},
                     input) == 0);
    CHECK(chat.out.find(R"("type":"question")") == std::string::npos);
    CHECK(chat.out.find("dont-ask") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(chat.home.path() / "work" / "out.txt"));
}

TEST_CASE("a chat's --deny, /deny and /revoke take every host --allow-host takes, IPv6 too",
          "[chat][cli][permissions][presets][57o]") {
    // The sweep (57o): `--deny localhost`, `[::1]`, `::1` and `intranet` were
    // refused as "not a tool this chat asks about" while `--allow-host`
    // took them, so a bypass session could not keep the model off a local
    // service, and a localhost yes could not be taken back.
    const nlohmann::json fetches_localhost = nlohmann::json::array(
        {{{"tool_calls",
           {{{"name", "fetch_url"}, {"arguments", {{"url", "http://localhost:9/status"}}}}}}},
         {{"text", "{{last_tool_result}}"}}});
    HelperChat chat{fetches_localhost, {"Title"}};
    for (const auto& [given, canonical] :
         std::vector<std::pair<std::string, std::string>>{{"localhost", "localhost"},
                                                          {"[::1]", "::1"},
                                                          {"::1", "::1"},
                                                          {"intranet", "intranet"}}) {
        INFO(given);
        REQUIRE(chat.run({"chat", "--tools", "--deny", given}, "/permissions\n") == 0);
        CHECK((chat.out + chat.err).find("website " + canonical + ": deny (this session)") !=
              std::string::npos);
    }

    // In bypass mode, where nothing asks, the session's no still refuses --
    // unrun, the model told so.
    REQUIRE(chat.run({"chat", "--tools", "--allow-bypass", "--deny", "localhost"},
                     "/permission-mode bypass\nfetch it\n") == 0);
    CHECK((chat.out + chat.err).find("permission to reach localhost was not given") !=
          std::string::npos);

    // A yes for localhost -- `--allow-host`, as the prompt's `s` gives one --
    // is taken back by /deny and forgotten by /revoke.
    REQUIRE(chat.run({"chat", "--tools", "--allow-host", "localhost"},
                     "/deny localhost\n/permissions\n/allow localhost\n/revoke localhost\n"
                     "/permissions\n") == 0);
    const std::string said = chat.out + chat.err;
    CHECK(said.find("website localhost denied for this chat") != std::string::npos);
    CHECK(said.find("website localhost: deny (this session)") != std::string::npos);
    CHECK(said.find("website localhost: asked again from now on") != std::string::npos);
    CHECK(said.find("is not a tool this chat asks about") == std::string::npos);

    // A tool-shaped typo is still caught as one.
    CHECK(chat.run({"chat", "--tools", "--deny", "write_flie"}, "") != 0);
    CHECK((chat.out + chat.err).find("'write_flie' is not a tool this chat asks about") !=
          std::string::npos);
}

namespace {

/// How many `notice` events in `stream` say `text`, exactly: a note decided
/// before the servers start and again after must still be said once.
[[nodiscard]] std::size_t notices_saying(const std::string& stream, const std::string& text) {
    std::size_t count = 0;
    std::istringstream lines{stream};
    for (std::string line; std::getline(lines, line);) {
        const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
        if (event.is_object() && event.value("type", "") == "notice" &&
            event.value("text", "") == text) {
            ++count;
        }
    }
    return count;
}

}  // namespace

TEST_CASE("a toolset's name given to --deny stays a website deny, and says how to refuse the tool",
          "[chat][cli][permissions][presets][M39]") {
    // CLI-M39: `--deny shell` was taken silently as the website `shell`, and
    // the shell's tool still ran. By the user's call it stays a website deny
    // (an intranet `git` or `web` is denied that way today), and now says so.
    const std::string fs_note =
        "'fs' is taken as a website; to refuse the fs tools, --deny write_file, --deny edit_file "
        "and --deny delete_file, or leave the toolset out with tools.disabled: [fs]";
    HelperChat chat{writes_a_file(), {"unused"}, "", "permissions:\n  write_file: allow\n"};
    sandboxed(chat);
    REQUIRE(chat.run({"complete", "--tools", "--deny", "fs", "write it"}) == 0);
    CHECK(occurrences(chat.err, fs_note) == 1);
    // The tool's behaviour is unchanged: the config's allow still writes.
    CHECK(std::filesystem::exists(chat.home.path() / "work" / "out.txt"));

    // In machine mode the note is a notice, and nothing on stderr.
    REQUIRE(chat.run({"complete", "--tools", "--deny", "git", "--output-format", "stream-json",
                      "write it"}) == 0);
    CHECK(notices_saying(chat.out,
                         "'git' is taken as a website; git's tools only read and never ask -- "
                         "leave them out with tools.disabled: [git]") == 1);
    CHECK(chat.err.find("taken as a website") == std::string::npos);
    const std::string driven = std::string{R"({"type":"user","text":"write it"})"} + "\n";
    REQUIRE(chat.run({"chat", "--tools", "--deny", "web", "--input-format", "stream-json",
                      "--output-format", "stream-json"},
                     driven) == 0);
    CHECK(notices_saying(chat.out,
                         "'web' is taken as a website; fetch_url and web_search are asked about "
                         "per website -- name the website, like docs.python.org") == 1);

    // A chat stores the deny as the website, by its canonical name, and says
    // the given spelling.
    REQUIRE(chat.run({"chat", "--tools", "--deny", "SHELL", "--deny", "run_command."},
                     "/permissions\n") == 0);
    std::string said = chat.out + chat.err;
    CHECK(said.find("website shell: deny (this session)") != std::string::npos);
    CHECK(said.find("website run_command: deny (this session)") != std::string::npos);
    CHECK(occurrences(said,
                      "'SHELL' is taken as the website shell; to refuse the shell's tool, "
                      "--deny run_command, or leave the toolset out with tools.disabled: "
                      "[shell]") == 1);
    if (apogee::platform::supports_child_processes()) {
        CHECK(said.find("'run_command.' is taken as the website run_command; to refuse the "
                        "tool, --deny run_command") != std::string::npos);
    } else {
        // A build that starts no program (Windows, 57k) has no run_command:
        // there `run_command.` is a website like any other.
        CHECK(said.find("'run_command.' is taken as") == std::string::npos);
    }

    // The slash verbs say the website, as before, and the same pointer in
    // the chat's own words -- until the chat has answered for the host,
    // which then is its own, said plainly.
    REQUIRE(chat.run({"chat", "--tools"},
                     "/allow shell\n/revoke shell\n/deny shell\n/deny mcp\n/allow shell\n") == 0);
    said = chat.out + chat.err;
    CHECK(said.find("website shell allowed for this chat\n") != std::string::npos);
    CHECK(said.find("website shell denied for this chat; to refuse the shell's tool, /deny "
                    "run_command, or leave the toolset out with tools.disabled: [shell]") !=
          std::string::npos);
    CHECK(said.find("website shell allowed for this chat; to allow the shell's tool, /allow "
                    "run_command") != std::string::npos);
    CHECK(said.find("website mcp denied for this chat; refuse an MCP tool by its name, "
                    "mcp__<server>__<tool>") != std::string::npos);

    // Where programs start: the shell's tool still runs under --deny shell,
    // and the note says how to refuse it.
    if (apogee::tools::ToolsetOptions{}.child_processes) {
        HelperChat shell{
            nlohmann::json::array({{{"tool_calls",
                                     {{{"name", "run_command"},
                                       {"arguments", {{"command", "echo RAN_SHELL_MARKER"}}}}}}},
                                   {{"text", "DONE<{{last_tool_result}}>"}}}),
            {"unused"},
            "",
            "permissions:\n  run_command: allow\n"};
        sandboxed(shell);
        REQUIRE(shell.run({"complete", "--tools", "--deny", "shell", "hi"}) == 0);
        CHECK(shell.out.find("RAN_SHELL_MARKER") != std::string::npos);
        CHECK(shell.err.find("'shell' is taken as a website; to refuse the shell's tool, --deny "
                             "run_command, or leave the toolset out with tools.disabled: "
                             "[shell]") != std::string::npos);
    }
}

TEST_CASE("a host the config lists or the session answered is deniable whatever its shape",
          "[chat][cli][permissions][presets][M39]") {
    // CLI-M39: `config add-allowed-host my_host` is accepted and reached
    // unasked, but `--deny my_host` was refused as a mistyped tool.
    const nlohmann::json fetches_my_host = nlohmann::json::array(
        {{{"tool_calls", {{{"name", "fetch_url"}, {"arguments", {{"url", "http://my_host/"}}}}}}},
         {{"text", "{{last_tool_result}}"}}});
    HelperChat listed{fetches_my_host, {"unused"}, "", "tools:\n  allowed_hosts:\n    - my_host\n"};
    REQUIRE(listed.run({"complete", "--tools", "--deny", "my_host", "hi"}) == 0);
    CHECK(listed.out.find("permission to reach my_host was not given, so nothing was sent to it") !=
          std::string::npos);
    CHECK(listed.err.find("taken as a website") == std::string::npos);

    // Answered for the session -- `--allow-host`, as the prompt's `s` gives
    // one -- it is taken back by /deny and forgotten by /revoke.
    HelperChat answered{fetches_my_host, {"Title"}};
    REQUIRE(answered.run({"chat", "--tools", "--allow-host", "my_host", "--deny", "my_host"},
                         "/permissions\n") == 0);
    CHECK((answered.out + answered.err).find("website my_host: deny (this session)") !=
          std::string::npos);
    REQUIRE(answered.run({"chat", "--tools", "--allow-host", "my_host"},
                         "/deny my_host\n/permissions\n/revoke my_host\n/permissions\n") == 0);
    const std::string said = answered.out + answered.err;
    CHECK(said.find("website my_host denied for this chat") != std::string::npos);
    CHECK(said.find("website my_host: deny (this session)") != std::string::npos);
    CHECK(said.find("website my_host: asked again from now on") != std::string::npos);
    CHECK(said.find("is not a tool this chat asks about") == std::string::npos);

    // Known to nothing, it is still refused as shaped like a tool, naming the
    // spelling that works.
    CHECK(answered.run({"complete", "--tools", "--deny", "my_host", "hi"}) != 0);
    CHECK(answered.err.find("'my_host' is not a tool this chat asks about") != std::string::npos);
    CHECK(answered.err.find("'my_host.' is the website my_host") != std::string::npos);
}

TEST_CASE("the slash verbs answer for the chat, and /permissions says from where",
          "[chat][cli][permissions][presets]") {
    HelperChat chat{texts({"fine"}), {"Title"}, "", "permissions:\n  delete_file: allow\n"};
    const std::string denied{denied_tool()};
    // A turn last, so the chat is written to be resumed (M28).
    REQUIRE(chat.run({"chat", "--tools", "--deny", "example.org"},
                     "/allow write_file\n/deny " + denied + "\n/permissions\n/revoke " + denied +
                         "\n/revoke delete_file\n/allow wrte_file\n/permissions\nhello\n") == 0);
    const std::string said = chat.out + chat.err;
    CHECK(said.find("write_file allowed for this chat") != std::string::npos);
    CHECK(said.find(denied + " denied for this chat") != std::string::npos);
    CHECK(said.find(denied + "  deny   (this session)") != std::string::npos);
    CHECK(said.find("delete_file  allow  (config)") != std::string::npos);
    CHECK(said.find("website example.org: deny (this session)") != std::string::npos);
    CHECK(said.find(denied + ": asked again from now on") != std::string::npos);
    CHECK(said.find("delete_file is the config's answer") != std::string::npos);
    CHECK(said.find("'wrte_file' is not a tool this chat asks about") != std::string::npos);
    CHECK(said.find(denied + "  ask    (default)") != std::string::npos);

    // Resumed, it starts clean: nothing a session answered survives it.
    const std::string id = HelperChat::only_session().chat_id;
    REQUIRE(chat.run({"chat", "--tools", "--resume", id}, "/permissions\n") == 0);
    CHECK((chat.out + chat.err).find("write_file   ask    (default)") != std::string::npos);
    CHECK((chat.out + chat.err).find("this session") == std::string::npos);
}

TEST_CASE(
    "a base model's turns run without tools, said once at the start; an instruct one keeps them",
    "[chat][cli][tools][base]") {
    const auto count_of = [](std::string_view haystack, std::string_view needle) {
        std::size_t n = 0;
        for (std::size_t at = haystack.find(needle); at != std::string_view::npos;
             at = haystack.find(needle, at + needle.size())) {
            ++n;
        }
        return n;
    };
    const auto base_script = [](HelperChat& chat, const std::vector<std::string>& replies) {
        // A script that says its model is a base model: one with no chat
        // template (26r).
        std::ofstream{chat.home.path() / "chatty.json", std::ios::binary}
            << nlohmann::json{{"turns", texts(replies)}, {"base_model", true}}.dump();
    };
    {
        HelperChat chat{texts({}), {"Base"}};
        base_script(chat, {"tools {{tool_count}}", "still {{tool_count}}"});
        INFO(chat.err);
        REQUIRE(chat.run({"chat", "--tools"}, "hello\nagain\n") == 0);
        // Asked and answered, ungated -- with no tool in either request.
        CHECK(chat.out.find("tools 0") != std::string::npos);
        CHECK(chat.out.find("still 0") != std::string::npos);
        // Said once, at the start.
        CHECK(count_of(chat.err, "tools off: chatty is a base model") == 1);
    }
    {
        HelperChat chat{texts({}), {}};
        base_script(chat, {"tools {{tool_count}}"});
        INFO(chat.err);
        REQUIRE(chat.run({"complete", "--tools", "hello"}) == 0);
        CHECK(chat.out.find("tools 0") != std::string::npos);
        CHECK(count_of(chat.err, "tools off: chatty is a base model") == 1);
    }
    {
        // An instruct model keeps every tool, and nothing is said.
        HelperChat chat{texts({"tools {{tool_count}}"}), {"Instruct"}};
        INFO(chat.err);
        REQUIRE(chat.run({"chat", "--tools"}, "hello\n") == 0);
        CHECK(chat.out.find("tools 0") == std::string::npos);
        CHECK(chat.out.find("tools ") != std::string::npos);
        CHECK(chat.err.find("tools off") == std::string::npos);
    }
}

TEST_CASE("an attachment with nothing relevant injects nothing, says so the same way everywhere",
          "[chat][cli][attachments][floor]") {
    // A window nobody knows inlines nothing, so a one-line file is retrieved
    // per turn -- the probe's case (26s): an unrelated question matched it on
    // "is" and "the", and the excerpt reached the model at 0.000.
    const std::string floored_line =
        "nothing relevant in the attachments -- the best match is under "
        "the floor (";
    std::string terminal_line;
    {
        HelperChat chat{texts({"answered: {{last_user}}"}), {}};
        const std::filesystem::path notes = chat.home.path() / "notes.md";
        std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
        INFO(chat.err);
        REQUIRE(chat.run({"complete", "--attach", notes.string(),
                          "What is the capital of France?"}) == 0);
        // The turn still answers -- with nothing injected into it.
        CHECK(chat.out.find("answered: What is the capital of France?") != std::string::npos);
        CHECK(chat.out.find("7731") == std::string::npos);
        const std::size_t at = chat.err.find(floored_line);
        REQUIRE(at != std::string::npos);
        terminal_line = chat.err.substr(at, chat.err.find('\n', at) - at);
        // The raw score and its retriever ride beside the words.
        CHECK(terminal_line.find("[lexical], none of the question's words)") != std::string::npos);
    }
    {
        // Machine mode says the identical line: one renderer.
        HelperChat chat{texts({"driven"}), {"Driven"}};
        const std::filesystem::path notes = chat.home.path() / "notes.md";
        std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
        const std::string input =
            R"({"type":"attach","path":")" + notes.generic_string() + "\"}\n" +
            R"({"type":"user","text":"What is the capital of France?"})" + "\n";
        INFO(chat.err);
        REQUIRE(
            chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
        // Its diagnostics ride stderr, stdout being the protocol's alone.
        CHECK(chat.err.find("apogee: " + terminal_line + "\n") != std::string::npos);
        CHECK(chat.out.find("7731") == std::string::npos);
    }
}

TEST_CASE("chat and complete offer consult under a suite that designates a member",
          "[chat][cli][consult]") {
    // 27f: the root calls consult; the member answers with the brief it was
    // sent -- so the relayed answer is the wire's own record -- on every
    // surface that registers the tool, each opening the turn's budget.
    const nlohmann::json chatty = nlohmann::json::array(
        {{{"tool_calls",
           {{{"name", "consult"},
             {"arguments", {{"member", "utility"}, {"question", "What is the codeword?"}}}}}}},
         {{"text", "relayed {{last_tool_result}}"}}});
    HelperChat chat{chatty,
                    {"MEMBER-ANSWER heard [{{last_user}}] system [{{system}}]"},
                    {},
                    "suites:\n  research:\n    members:\n      chat: chatty\n"
                    "      utility: helper\n    consultable: [utility]\n"};
    const std::string relayed =
        "relayed utility (helper) answered:\nMEMBER-ANSWER heard [What is the codeword?] "
        "system []";

    // Under the suite as the config's default: complete, on a terminal's
    // path and on machine mode's.
    std::string text;
    {
        std::ifstream in{chat.config_path, std::ios::binary};
        std::ostringstream read;
        read << in.rdbuf();
        text = read.str();
    }
    const std::string models = "models:\n  default: chatty\n";
    text.replace(text.find(models), models.size(), models + "  default_suite: research\n");
    std::ofstream{chat.config_path, std::ios::binary} << text;
    REQUIRE(chat.run({"complete", "--tools", "what is the codeword?"}) == 0);
    INFO(chat.err);
    CHECK(chat.out.find(relayed) != std::string::npos);
    REQUIRE(chat.run({"complete", "--tools", "--output-format", "stream-json",
                      "what is the codeword?"}) == 0);
    CHECK(chat.out.find("\"consult — asking utility (helper): What is the codeword?\"") !=
          std::string::npos);
    CHECK(chat.out.find("MEMBER-ANSWER heard [What is the codeword?] system []") !=
          std::string::npos);
    // Without --tools nothing is offered, as for every tool.
    REQUIRE(chat.run({"complete", "what is the codeword?"}) == 0);
    CHECK(chat.out.find("MEMBER-ANSWER") == std::string::npos);

    // And chat.
    REQUIRE(chat.run({"chat", "--tools"}, "what is the codeword?\n") == 0);
    CHECK(chat.out.find(relayed) != std::string::npos);
    // With the suite off, no consult: the call names a tool that is not there.
    REQUIRE(chat.run({"chat", "--tools", "--suite", "off"}, "what is the codeword?\n") == 0);
    CHECK(chat.out.find("MEMBER-ANSWER") == std::string::npos);
    CHECK(chat.out.find("relayed Error: no tool named 'consult'") != std::string::npos);
}

TEST_CASE("/check has the suite's verifier check the last answer once, and says both sides",
          "[chat][cli][validate]") {
    // 27g: the verifier, once, briefed with the question and the answer; the
    // chat's model answers the objection once; both said; the conversation
    // untouched. The helper titles the chat first, as the utility member.
    HelperChat chat{texts({"381", "You're right: 391."}),
                    {"Helper Title", "OBJECT: 17 x 23 is 391, not 381."},
                    {},
                    "suites:\n  checked:\n    members:\n      chat: chatty\n"
                    "      utility: helper\n"};
    REQUIRE(chat.run({"chat", "--suite", "checked"}, "what is 17 x 23?\n/check\n") == 0);
    INFO(chat.err);
    const std::string said = chat.out + chat.err;
    CHECK(said.find("check: utility (helper) objects to the answer -- \"17 x 23 is 391, not "
                    "381.\"") != std::string::npos);
    CHECK(said.find("check: shown the objection, the model answered -- \"You're right: 391.\"") !=
          std::string::npos);
    // Never a transcript mutation: the question and the answer as given.
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.messages.size() == 2);
    CHECK(session.messages.back().content.plain_text() == "381");
}

TEST_CASE("/check says why it cannot run, and asks nobody", "[chat][cli][validate]") {
    HelperChat chat{texts({"381"}),
                    {"Helper Title"},
                    {},
                    "suites:\n  lonely:\n    members:\n      chat: chatty\n"};
    REQUIRE(chat.run({"chat"}, "/check\n") == 0);
    CHECK((chat.out + chat.err).find("check: no suite is active") != std::string::npos);
    REQUIRE(chat.run({"chat", "--suite", "lonely"}, "what?\n/check\n") == 0);
    CHECK((chat.out + chat.err).find("check: suite lonely has no utility member to check with") !=
          std::string::npos);
    HelperChat fresh{texts({"381"}),
                     {"Helper Title"},
                     {},
                     "suites:\n  checked:\n    members:\n      chat: chatty\n"
                     "      utility: helper\n"};
    REQUIRE(fresh.run({"chat", "--suite", "checked"}, "/check\n") == 0);
    CHECK((fresh.out + fresh.err).find("check: there is no answer to check yet") !=
          std::string::npos);
}

TEST_CASE("answers always: every answer checked, in chat and machine mode alike",
          "[chat][cli][validate]") {
    HelperChat chat{texts({"381", "You're right: 391."}),
                    {"OBJECT: 17 x 23 is 391, not 381.", "Helper Title"},
                    {},
                    "suites:\n  checked:\n    members:\n      chat: chatty\n"
                    "      utility: helper\n    validate:\n      answers: always\n"};
    REQUIRE(chat.run({"chat", "--suite", "checked", "--output-format", "stream-json"},
                     R"({"type":"user","text":"what is 17 x 23?"})"
                     "\n") == 0);
    INFO(chat.out);
    // Said as notices: events of a type the protocol already has.
    // Inside the turn, so it carries the turn's number (28f).
    CHECK(chat.out.find("{\"text\":\"validate: utility (helper) objects to the answer -- \\\"17 x "
                        "23 is 391, not 381.\\\"\",\"turn\":1,\"type\":\"notice\"}") !=
          std::string::npos);
    CHECK(chat.out.find("\"validate — asking utility (helper): Check an answer against the "
                        "question it answers.") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.messages.size() == 2);
    CHECK(session.messages.back().content.plain_text() == "381");
}

TEST_CASE("answers always reaches complete, with tools or without", "[chat][cli][validate]") {
    HelperChat chat{texts({"381", "You're right: 391."}),
                    {"OBJECT: 17 x 23 is 391, not 381."},
                    {},
                    "suites:\n  checked:\n    members:\n      chat: chatty\n"
                    "      utility: helper\n    validate:\n      answers: always\n"};
    std::string text;
    {
        const std::ifstream in{chat.config_path, std::ios::binary};
        std::ostringstream read;
        read << in.rdbuf();
        text = read.str();
    }
    const std::string models = "models:\n  default: chatty\n";
    text.replace(text.find(models), models.size(), models + "  default_suite: checked\n");
    std::ofstream{chat.config_path, std::ios::binary} << text;
    REQUIRE(chat.run({"complete", "what is 17 x 23?"}) == 0);
    INFO(chat.err);
    CHECK(chat.out.find("381") != std::string::npos);
    CHECK((chat.out + chat.err)
              .find("validate: utility (helper) objects to the answer -- \"17 x 23 is 391, not "
                    "381.\"") != std::string::npos);
}

namespace {

/// The tool results `session` holds, in order.
[[nodiscard]] std::vector<std::string> tool_results(const apogee::logger::Session& session) {
    std::vector<std::string> out;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::Tool) {
            out.push_back(message.content.plain_text());
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a chat with a graphed folder offers the graph tools scoped to it; detached, they go",
          "[chat][cli][attachments][graph]") {
    // 27o: the scripted model calls graph_explain each question. With the
    // folder of code attached, the call reads the chat's own graph; after it
    // is detached -- a folder of notes still attached, chunks only -- the
    // same call reads what the unscoped toolset reads: here, nothing built.
    // Few enough toolsets that every tool is offered (26g selects past 16).
    const nlohmann::json explain = {
        {"tool_calls", {{{"name", "graph_explain"}, {"arguments", {{"node", "make_user"}}}}}}};
    HelperChat chat{nlohmann::json::array({explain,
                                           {{"text", "offered {{tool_names}}"}},
                                           explain,
                                           {{"text", "offered {{tool_names}}"}}}),
                    {"Graph chat", "make_user"},
                    {},
                    "tools:\n  disabled: [git, notes, shell, rag]\n"};
    const std::filesystem::path app = chat.home.path() / "app";
    std::filesystem::copy(std::filesystem::path{APOGEE_TEST_FIXTURES} / "code_graph" / "python",
                          app, std::filesystem::copy_options::recursive);
    const std::filesystem::path notes = chat.home.path() / "notes";
    std::filesystem::create_directories(notes);
    std::ofstream{notes / "a.md", std::ios::binary} << "alpha\n";
    std::ofstream{notes / "b.md", std::ios::binary} << "beta\n";

    const std::string input = "/attach " + notes.generic_string() + "\n/attach " +
                              app.generic_string() + "\nwho makes users?\n/detach " +
                              app.generic_string() + "\nand now?\n";
    REQUIRE(chat.run({"chat", "--tools"}, input) == 0);
    INFO(chat.err);
    CHECK(chat.err.find("graph: ") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    const std::vector<std::string> results = tool_results(session);
    REQUIRE(results.size() == 2);
    // Scoped: the chat's graph, its member and file.
    const nlohmann::json card = nlohmann::json::parse(results[0], nullptr, false);
    REQUIRE_FALSE(card.is_discarded());
    CHECK(card["graph"] == "attachments");
    CHECK(card["node"]["member"] == "app");
    CHECK(card["node"]["file"] == "pkg/service.py");
    // All four offered beside the rest.
    std::vector<std::string> answers;
    for (const ChatMessage& message : session.messages) {
        if (message.role == apogee::harness::Role::Assistant && message.tool_calls.empty()) {
            answers.push_back(message.content.plain_text());
        }
    }
    REQUIRE(answers.size() == 2);
    for (const std::string_view tool :
         {"graph_explain", "graph_path", "graph_query", "graph_neighbors"}) {
        CHECK(answers[0].find(tool) != std::string::npos);
    }
    // Detached -- notes, chunks only, still attached: the scoped set is gone
    // with it, and the name reads what the unscoped set reads.
    CHECK(results[1].find("attachments") == std::string::npos);
    CHECK(results[1].find("no graph is built yet") != std::string::npos);
    CHECK(session.attachments.size() == 1);
}

TEST_CASE("a driven chat walks its attached folder's graph through the scoped tools",
          "[chat][cli][attachments][graph][machine]") {
    HelperChat chat{
        nlohmann::json::array(
            {{{"tool_calls",
               {{{"name", "graph_path"},
                 {"arguments", {{"from", "main"}, {"to", "make_user"}, {"directed", true}}}}}}},
             {{"text", "walked"}}}),
        {"Driven"}};
    const std::filesystem::path app = chat.home.path() / "app";
    std::filesystem::copy(std::filesystem::path{APOGEE_TEST_FIXTURES} / "code_graph" / "python",
                          app, std::filesystem::copy_options::recursive);
    const std::string input = R"({"type":"attach","path":")" + app.generic_string() + "\"}\n" +
                              R"({"type":"user","text":"how does main reach make_user?"})" + "\n";
    REQUIRE(chat.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                      "stream-json"},
                     input) == 0);
    INFO(chat.err);
    CHECK(chat.out.find("graph: ") != std::string::npos);
    const std::vector<std::string> results = tool_results(HelperChat::only_session());
    REQUIRE(results.size() == 1);
    const nlohmann::json path = nlohmann::json::parse(results[0], nullptr, false);
    REQUIRE_FALSE(path.is_discarded());
    CHECK(path["graph"] == "attachments");
    CHECK(path["found"] == true);
    CHECK(path["hops"] == 2);
}

TEST_CASE("a suite's toolset pin keeps the graph tools scoped to the chat's folder",
          "[chat][cli][attachments][graph][suites]") {
    // The pin narrows what the scoped registry offers -- never back to the
    // unscoped set (27d's pin over 27o's scope).
    const nlohmann::json explain = {
        {"tool_calls", {{{"name", "graph_explain"}, {"arguments", {{"node", "make_user"}}}}}}};
    HelperChat chat{nlohmann::json::array({explain, {{"text", "offered {{tool_names}}"}}}),
                    {"Pinned"},
                    {},
                    "suites:\n  research:\n    members:\n      chat:\n        backend: chatty\n"
                    "        toolset: [graph]\n"};
    const std::filesystem::path app = chat.home.path() / "app";
    std::filesystem::copy(std::filesystem::path{APOGEE_TEST_FIXTURES} / "code_graph" / "python",
                          app, std::filesystem::copy_options::recursive);
    REQUIRE(chat.run({"chat", "--tools", "--suite", "research"},
                     "/attach " + app.generic_string() + "\nwho makes users?\n") == 0);
    INFO(chat.err);
    const apogee::logger::Session session = HelperChat::only_session();
    const std::vector<std::string> results = tool_results(session);
    REQUIRE(results.size() == 1);
    CHECK(nlohmann::json::parse(results[0], nullptr, false)["graph"] == "attachments");
    REQUIRE_FALSE(session.messages.empty());
    CHECK(session.messages.back().content.plain_text() ==
          "offered graph_explain,graph_neighbors,graph_path,graph_query");
}

// ---------------------------------------------------------------------------
// Attachment options (27p)
// ---------------------------------------------------------------------------

namespace {

/// The Python mini-repo 27k commits, copied to `<home>/app`.
std::filesystem::path python_app(const HelperChat& chat) {
    const std::filesystem::path app = chat.home.path() / "app";
    std::filesystem::copy(std::filesystem::path{APOGEE_TEST_FIXTURES} / "code_graph" / "python",
                          app, std::filesystem::copy_options::recursive);
    return app;
}

}  // namespace

TEST_CASE("/attach --graph=off indexes chunks only; the folder re-attached with code is graphed",
          "[chat][cli][attachments][options]") {
    HelperChat chat{texts({"one", "two"}), {"Options"}, "    context_size: 8000\n"};
    const std::string app = python_app(chat).generic_string();
    REQUIRE(chat.run({"chat"}, "/attach " + app + " --graph=off\nfirst?\n/attachments\n/attach " +
                                   app + " --graph code\nsecond?\n/attachments\n") == 0);
    INFO(chat.err);
    // Off: the attach line names the method, and nothing of a graph follows.
    const std::size_t off = chat.err.find(") -- without its code graph (--graph=off)");
    const std::size_t on = chat.err.find(") -- with its code graph (--graph=code)");
    REQUIRE(off != std::string::npos);
    REQUIRE(on != std::string::npos);
    CHECK(off < on);
    CHECK(chat.err.substr(off, on - off).find("graph: ") == std::string::npos);
    // Code: built then, and said.
    CHECK(chat.err.find("graph: ", on) != std::string::npos);
    CHECK(chat.err.find("(supported: python 4; skipped: none)", on) != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    REQUIRE(session.attachments[0].graph.has_value());
    CHECK(session.attachments[0].graph->label == "app");
    // The path as typed, without its flags.
    CHECK(session.attachments[0].name == app);
}

TEST_CASE("the config's graph: off makes /attach skip the graph; --graph=code overrides once",
          "[chat][cli][attachments][options]") {
    HelperChat chat{
        texts({"one"}), {"Options"}, "    context_size: 8000\n", "attachments: { graph: off }\n"};
    const std::filesystem::path app = python_app(chat);
    std::filesystem::copy(app, chat.home.path() / "again",
                          std::filesystem::copy_options::recursive);
    REQUIRE(chat.run({"chat"}, "/attach " + app.generic_string() + "\n/attach " +
                                   (chat.home.path() / "again").generic_string() +
                                   " --graph=code\nfirst?\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find(") -- without its code graph (attachments.graph: off in the config)") !=
          std::string::npos);
    CHECK(chat.err.find(") -- with its code graph (--graph=code)") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 2);
    CHECK_FALSE(session.attachments[0].graph.has_value());
    REQUIRE(session.attachments[1].graph.has_value());
    CHECK(session.attachments[1].graph->label == "again");
}

TEST_CASE("/attach refuses a flag before the path, an unknown flag and a bad value, by name",
          "[chat][cli][attachments][options]") {
    HelperChat chat{texts({"one"}), {"Options"}, "    context_size: 8000\n"};
    const std::string app = python_app(chat).generic_string();
    REQUIRE(chat.run({"chat"}, "/attach --graph=off " + app + "\n/attach " + app +
                                   " --depth=2\n/attach " + app + " --graph=tree\n/attach\n" +
                                   "/attachments\n") == 0);
    INFO(chat.err);
    CHECK(chat.err.find("the path comes first -- /attach <path> [--graph=code|off]") !=
          std::string::npos);
    CHECK(chat.err.find("unknown flag '--depth' -- /attach <path> [--graph=code|off]") !=
          std::string::npos);
    CHECK(chat.err.find("--graph: unknown value 'tree' (accepted: code, off)") !=
          std::string::npos);
    CHECK(chat.err.find("/attach takes a file, a folder or a glob -- /attach <path>") !=
          std::string::npos);
    CHECK(chat.err.find("nothing attached -- /attach <path>") != std::string::npos);
}

TEST_CASE("an @ mention is a bare path: the message is sent as typed, the default method taken",
          "[chat][cli][attachments][options]") {
    HelperChat chat{texts({"{{last_user}}"}), {"Mention"}, "    context_size: 8000\n"};
    const std::filesystem::path app = python_app(chat);
    const std::string message = "what does @" + app.generic_string() + " --graph=off do?";
    REQUIRE(chat.run({"chat"}, message + "\n") == 0);
    INFO(chat.err);
    // No mention syntax: `--graph=off` is prose, so the default ran.
    CHECK(chat.err.find("code graph (") == std::string::npos);
    CHECK(chat.err.find("graph: ") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK(session.attachments[0].name == app.generic_string());
    CHECK(session.attachments[0].graph.has_value());
    // The message's bytes, unchanged, in the transcript and to the model.
    REQUIRE_FALSE(session.messages.empty());
    CHECK(session.messages.front().content.plain_text() == message);
    CHECK(chat.out.find(message) != std::string::npos);
}

TEST_CASE("chat --graph takes the launch's --attach, and alone is refused",
          "[chat][cli][attachments][options]") {
    {
        HelperChat chat{texts({"one"}), {"Launch"}, "    context_size: 8000\n"};
        const std::filesystem::path app = python_app(chat);
        REQUIRE(chat.run({"chat", "--attach", app.string(), "--graph=off"}, "first?\n") == 0);
        INFO(chat.err);
        CHECK(chat.err.find(") -- without its code graph (--graph=off)") != std::string::npos);
        CHECK_FALSE(HelperChat::only_session().attachments.at(0).graph.has_value());
    }
    {
        HelperChat chat{texts({"one"}), {"Launch"}, "    context_size: 8000\n"};
        CHECK(chat.run({"chat", "--graph=off"}, "first?\n") != 0);
        CHECK(chat.err.find("--graph applies to the --attach given with it") != std::string::npos);
        CHECK(chat.run({"chat", "--attach", "x", "--graph=tree"}, "first?\n") != 0);
        CHECK(chat.err.find("unknown value 'tree' (accepted: code, off)") != std::string::npos);
    }
}

TEST_CASE("a driver's attach line takes a graph method, and a bad one attaches nothing",
          "[chat][cli][attachments][options][machine]") {
    HelperChat chat{texts({"driven"}), {"Driven"}, "    context_size: 8000\n"};
    const std::filesystem::path app = python_app(chat);
    const std::string input = R"({"type":"attach","path":")" + app.generic_string() +
                              R"(","graph":"tree"})" + "\n" + R"({"type":"attach","path":")" +
                              app.generic_string() + R"(","graph":"off"})" + "\n" +
                              R"({"type":"user","text":"what is it?"})" + "\n";
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
    INFO(chat.out);
    CHECK(chat.out.find(" not attached: graph: unknown value 'tree' (accepted: code, off)") !=
          std::string::npos);
    CHECK(chat.out.find(") -- without its code graph (--graph=off)") != std::string::npos);
    CHECK(chat.out.find("\"text\":\"graph: ") == std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE(session.attachments.size() == 1);
    CHECK_FALSE(session.attachments[0].graph.has_value());
}

TEST_CASE("complete --attach --graph=code builds the graph in the one-shot store",
          "[chat][cli][attachments][options]") {
    {
        // 27n's one-shot default stands without the flag; with it, a graph.
        HelperChat chat{texts({"a", "b"}), {}, "    context_size: 8000\n"};
        const std::string app = python_app(chat).string();
        REQUIRE(chat.run({"complete", "--attach", app, "where is main?"}) == 0);
        CHECK(chat.err.find("graph: ") == std::string::npos);
        REQUIRE(chat.run({"complete", "--attach", app, "--graph=code", "where is main?"}) == 0);
        INFO(chat.err);
        CHECK(chat.err.find(") -- with its code graph (--graph=code)") != std::string::npos);
        CHECK(chat.err.find("graph: ") != std::string::npos);
        CHECK(chat.err.find("(supported: python 4; skipped: none)") != std::string::npos);
        // Nothing kept: the one-shot store goes with the run.
        std::error_code code;
        const std::filesystem::path chats = apogee::harness::attachments_dir();
        CHECK((!std::filesystem::exists(chats, code) || std::filesystem::is_empty(chats, code)));
    }
    {
        // The config's default reaches complete too; machine mode the same.
        HelperChat chat{
            texts({"a", "b"}), {}, "    context_size: 8000\n", "attachments:\n  graph: code\n"};
        const std::string app = python_app(chat).string();
        REQUIRE(chat.run({"complete", "--output-format", "stream-json", "--attach", app,
                          "where is main?"}) == 0);
        INFO(chat.out);
        CHECK(chat.out.find("with its code graph (attachments.graph: code in the config)") !=
              std::string::npos);
        CHECK(chat.out.find("\"text\":\"graph: ") != std::string::npos);
        REQUIRE(chat.run({"complete", "--output-format", "stream-json", "--attach", app, "--graph",
                          "off", "where is main?"}) == 0);
        CHECK(chat.out.find("without its code graph (--graph=off)") != std::string::npos);
        CHECK(chat.out.find("\"text\":\"graph: ") == std::string::npos);
    }
    {
        HelperChat chat{texts({"a"}), {}, "    context_size: 8000\n"};
        CHECK(chat.run({"complete", "--graph=code", "q"}) != 0);
        CHECK(chat.err.find("--graph applies to --attach") != std::string::npos);
        CHECK(chat.run({"complete", "--attach", "x", "--graph=tree", "q"}) != 0);
        CHECK(chat.err.find("unknown value 'tree' (accepted: code, off)") != std::string::npos);
    }
}

namespace {

/// The python app with a picture among its files (APG-29).
std::filesystem::path python_app_with_icon(const HelperChat& chat) {
    const std::filesystem::path app = python_app(chat);
    std::filesystem::create_directories(app / "assets");
    std::ofstream{app / "assets" / "icon.png", std::ios::binary} << "PNGBYTES";
    return app;
}

}  // namespace

TEST_CASE("an attached folder's images are listed, not read, unless --attach-images asks",
          "[chat][cli][attachments][options][APG-29]") {
    {
        // complete: the image counted and the way to read it said; the
        // question answered all the same.
        HelperChat chat{texts({"a", "b", "c"}), {}, "    context_size: 8000\n"};
        const std::string app = python_app_with_icon(chat).string();
        REQUIRE(chat.run({"complete", "--attach", app, "where is main?"}) == 0);
        INFO(chat.err);
        CHECK(chat.err.find("; 1 image not read (add --attach-images to read it)") !=
              std::string::npos);
        CHECK(chat.err.find("described by") == std::string::npos);
        // Asked for: the picture is read -- the scripted model describes it --
        // and the rest attached all the same.
        REQUIRE(chat.run({"complete", "--attach", app, "--attach-images", "where is main?"}) == 0);
        CHECK(chat.err.find("image not read") == std::string::npos);
        CHECK(chat.err.find("described by chatty") != std::string::npos);
        // Alone, it is refused.
        CHECK(chat.run({"complete", "--attach-images", "q"}) != 0);
        CHECK(chat.err.find("--attach-images applies to --attach") != std::string::npos);
    }
    {
        // chat: the launch's flag, and /attach's switch; /attachments says it.
        HelperChat chat{texts({"one", "two", "three"}), {"Images"}, "    context_size: 8000\n"};
        const std::string app = python_app_with_icon(chat).generic_string();
        REQUIRE(chat.run({"chat", "--attach", app},
                         "first?\n/attachments\n/attach " + app + " --images\nsecond?\n") == 0);
        INFO(chat.err);
        INFO(chat.out);
        const std::string both = chat.out + chat.err;
        CHECK(both.find("; 1 image not read (add --attach-images to read it)") !=
              std::string::npos);
        CHECK(both.find("; 1 image not read\n") != std::string::npos);
        CHECK(both.find("described by chatty") != std::string::npos);
        CHECK(chat.run({"chat", "--attach-images"}, "first?\n") != 0);
        CHECK(chat.err.find("--attach-images applies to the --attach given with it") !=
              std::string::npos);
    }
    {
        // /attach without the switch names it as the way to read them.
        HelperChat chat{texts({"one"}), {"Slash"}, "    context_size: 8000\n"};
        const std::string app = python_app_with_icon(chat).generic_string();
        REQUIRE(chat.run({"chat"}, "/attach " + app + "\nfirst?\n") == 0);
        INFO(chat.err);
        CHECK(
            (chat.out + chat.err).find("; 1 image not read (add --images to /attach to read it)") !=
            std::string::npos);
    }
}

TEST_CASE("a driver's attach line reads a folder's images only with images: true",
          "[chat][cli][attachments][options][machine][APG-29]") {
    HelperChat chat{texts({"driven", "again"}), {"Driven"}, "    context_size: 8000\n"};
    const std::string app = python_app_with_icon(chat).generic_string();
    const std::string input = R"({"type":"attach","path":")" + app + R"(","images":"yes"})" + "\n" +
                              R"({"type":"attach","path":")" + app + R"("})" + "\n" +
                              R"({"type":"attach","path":")" + app + R"(","images":true})" + "\n" +
                              R"({"type":"user","text":"what is it?"})" + "\n";
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
    INFO(chat.out);
    CHECK(chat.out.find(" not attached: images takes true or false, not ") != std::string::npos);
    CHECK(chat.out.find("1 image not read (add \\\"images\\\": true to the attach line to read "
                        "it)") != std::string::npos);
    CHECK(chat.out.find("described by chatty") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The session's own doors (52d): detach, set, compact; and a private chat
// ---------------------------------------------------------------------------

namespace {

/// A driven chat's events, one per stdout line.
[[nodiscard]] std::vector<nlohmann::json> driven_events(const std::string& out) {
    std::vector<nlohmann::json> events;
    std::istringstream lines{out};
    for (std::string line; std::getline(lines, line);) {
        events.push_back(nlohmann::json::parse(line));
    }
    return events;
}

[[nodiscard]] std::vector<std::string> notices_of(const std::vector<nlohmann::json>& events) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "notice") {
            out.push_back(event.at("text").get<std::string>());
        }
    }
    return out;
}

[[nodiscard]] bool said(const std::vector<std::string>& lines, const std::string& line) {
    return std::ranges::find(lines, line) != lines.end();
}

[[nodiscard]] std::size_t files_under(const std::filesystem::path& dir) {
    std::error_code code;
    std::size_t count = 0;
    for (std::filesystem::recursive_directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        count += it->is_regular_file(code) ? 1U : 0U;
    }
    return count;
}

}  // namespace

TEST_CASE("a set line moves the run settings from the next turn, as the slash commands do",
          "[chat][cli][machine][doors]") {
    // One core, two doors: the settings a driven chat's `set` line leaves are
    // exactly the ones the slash commands leave, and the next turn is sent
    // under them.
    HelperChat chat{texts({"[{{system}}]", "[{{system}}]"}), {"Title"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     std::string{R"({"type":"user","text":"one"})"} + "\n" +
                         R"({"type":"set","system":"be brief","temperature":0.3,"think":"off"})" +
                         "\n" + R"({"type":"user","text":"two"})" + "\n") == 0);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(said(notices, "system prompt updated -- from the next turn"));
    CHECK(said(notices, "temperature: 0.3 -- from the next turn"));
    CHECK(said(notices, "thinking: off -- from the next turn"));
    const apogee::logger::Session driven = HelperChat::only_session();
    CHECK(replies(driven).back() == "[be brief]");
    CHECK(driven.params.system_prompt == "be brief");
    CHECK(driven.params.temperature == std::optional<double>{0.3});
    CHECK(driven.params.thinking == apogee::harness::ThinkingMode::Off);

    // The same through the slash commands: the same session.
    std::filesystem::remove(apogee::logger::session_path(driven.chat_id));
    REQUIRE(chat.run({"chat"}, "one\n/system be brief\n/temperature 0.3\n/think off\ntwo\n") == 0);
    const apogee::logger::Session typed = HelperChat::only_session();
    // Sent under it, as the line's turn was -- /system once changed only the
    // setting, and the next request kept the old prompt.
    CHECK(replies(typed).back() == "[be brief]");
    CHECK(typed.params.system_prompt == driven.params.system_prompt);
    CHECK(typed.params.temperature == driven.params.temperature);
    CHECK(typed.params.thinking == driven.params.thinking);
}

TEST_CASE("the probe's four lines: after a set system line, turn two still sends the file",
          "[chat][cli][attachments][machine][doors][57q]") {
    // What the macOS app sends from its settings: an attach, a question, a
    // `set` line, a question. Turn two once said the file no longer fit.
    HelperChat chat{
        texts({"one", "two sent: {{first_user}}"}), {"Driven"}, "    context_size: 32768\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.txt";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     R"({"type":"attach","path":")" + notes.generic_string() + "\"}\n" +
                         R"({"type":"user","text":"one"})" + "\n" +
                         R"({"type":"set","system":"Be terse."})" + "\n" +
                         R"({"type":"user","text":"two"})" + "\n") == 0);
    INFO(chat.out);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(said(notices, "system prompt updated -- from the next turn"));
    CHECK(std::ranges::none_of(notices, [](const std::string& line) {
        return line.find("no longer fits") != std::string::npos;
    }));
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(replies(session).back().find("The launch code is 7731.") != std::string::npos);
    REQUIRE(session.attachments.size() == 1);
    CHECK(shown_on(chat, session.chat_id, session.attachments[0].name) == "one");
}

TEST_CASE("a system prompt cleared moves a file and a folder's map back with their messages",
          "[chat][cli][attachments][machine][doors][map][57q]") {
    // The other head edit: a prompt taken out moves every message after it
    // back by one, and the anchors with them.
    HelperChat chat{
        texts({"one", "two sent: {{first_user}}"}), {"Cleared"}, "    context_size: 32768\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.txt";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    const std::filesystem::path proj = chat.home.path() / "proj";
    std::filesystem::create_directories(proj / "docs");
    std::filesystem::create_directories(proj / "notes");
    std::ofstream{proj / "docs" / "guide.md"} << "the guide\n";
    std::ofstream{proj / "notes" / "todo.md"} << "the list\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--system", "Be terse.", "--input-format", "stream-json",
                      "--output-format", "stream-json"},
                     R"({"type":"attach","path":")" + notes.generic_string() + "\"}\n" +
                         R"({"type":"attach","path":")" + proj.generic_string() + "\"}\n" +
                         R"({"type":"user","text":"one"})" + "\n" +
                         R"({"type":"set","system":""})" + "\n" +
                         R"({"type":"user","text":"two"})" + "\n") == 0);
    INFO(chat.out);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(said(notices, "system prompt updated -- from the next turn"));
    CHECK(std::ranges::none_of(notices, [](const std::string& line) {
        return line.find("no longer fits") != std::string::npos;
    }));
    const apogee::logger::Session session = HelperChat::only_session();
    REQUIRE_FALSE(session.messages.empty());
    CHECK(session.messages.front().role == apogee::harness::Role::User);
    REQUIRE(session.attachments.size() == 2);
    for (const apogee::logger::Attachment& attachment : session.attachments) {
        INFO(attachment.name);
        const std::optional<std::size_t> at =
            attachment.inline_at.has_value() ? attachment.inline_at : attachment.map_at;
        REQUIRE(at.has_value());
        CHECK(session.messages.at(*at).content.plain_text() == "one");
        CHECK(shown_on(chat, session.chat_id, attachment.name) == "one");
    }
    const std::string sent = replies(session).back();
    CHECK(sent.find("The launch code is 7731.") != std::string::npos);
    CHECK(sent.find("--- map of attachment: ") != std::string::npos);
}

TEST_CASE("a set line names what it refuses and sets nothing; a model moves the next turn",
          "[chat][cli][machine][doors]") {
    HelperChat chat{texts({"chatty answers"}), {"Title", "helper answers"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     std::string{R"({"type":"set","system":"x","max_tokens":5})"} + "\n" +
                         R"({"type":"set","effort":"loud"})" + "\n" + R"({"type":"set"})" + "\n" +
                         R"({"type":"set","model":"helper"})" + "\n" +
                         R"({"type":"user","text":"who answers?"})" + "\n") == 0);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(said(notices,
               "set: 'max_tokens' is not a setting a session moves, as text -- model, system, "
               "think, effort, temperature or permission_mode; nothing was set"));
    CHECK(std::ranges::any_of(notices, [](const std::string& line) {
        return line.starts_with("set effort: not an effort level: 'loud'");
    }));
    CHECK(said(notices,
               "set: nothing to set -- model, system, think, effort, temperature or "
               "permission_mode"));
    CHECK(said(notices, "switched to helper -- from the next turn"));
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.params.system_prompt.empty());  // the refused line set nothing
    CHECK(session.backend == "helper");
}

TEST_CASE("a set line moves the permission mode, bypass only where the launch allowed it",
          "[chat][cli][machine][doors][modes]") {
    // 56a: `/permission-mode`'s setting through the driver's door -- what an
    // ACP host's mode menu sends -- in the words --permission-mode takes.
    HelperChat chat{texts({"one"}), {"Title"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     std::string{R"({"type":"set","permission_mode":"plan"})"} + "\n" +
                         R"({"type":"set","permission_mode":"bypass"})" + "\n" +
                         R"({"type":"set","permission_mode":"reckless"})" + "\n") == 0);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(std::ranges::any_of(notices, [](const std::string& line) {
        return line.starts_with("permission mode: plan -- ") &&
               line.ends_with(" -- from the next turn");
    }));
    CHECK(said(notices,
               "set permission_mode: bypass needs --allow-bypass (or --permission-mode bypass) at "
               "launch -- permission mode: plan"));
    CHECK(said(notices,
               "set permission_mode: not a permission mode: 'reckless' (manual, accept-edits, "
               "plan, dont-ask or bypass)"));

    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json",
                      "--allow-bypass"},
                     std::string{R"({"type":"set","permission_mode":"bypass"})"} + "\n") == 0);
    const std::vector<std::string> allowed = notices_of(driven_events(chat.out));
    CHECK(std::ranges::any_of(allowed, [](const std::string& line) {
        return line.starts_with("permission mode: bypass -- ");
    }));
}

TEST_CASE("detach and compact lines reach the chat's own detach and compaction",
          "[chat][cli][machine][doors]") {
    HelperChat chat{texts({"one", "two", "three"}),
                    {"Title", "what was said, in short"},
                    "    context_size: 8000\n"};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     std::string{R"({"type":"attach","path":")"} + notes.generic_string() +
                         "\"}\n" + R"({"type":"user","text":"first"})" + "\n" +
                         R"({"type":"user","text":"second"})" + "\n" +
                         R"({"type":"detach","path":"nothing.md"})" + "\n" +
                         R"({"type":"detach","path":")" + notes.generic_string() + "\"}\n" +
                         R"({"type":"compact"})" + "\n") == 0);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    CHECK(said(notices, "nothing attached as 'nothing.md' -- /attachments lists them"));
    CHECK(said(notices, "detached " + notes.generic_string()));
    CHECK(said(notices, "history compacted by helper"));
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.attachments.empty());
    CHECK(session.compactions == 1);
}

TEST_CASE("a private chat writes nothing: no transcript, no recall, no index left",
          "[chat][cli][private]") {
    HelperChat chat{texts({"one", "two"}), {"Title", "a summary"}};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);
    // Two turns -- what a summary for recall needs -- and an attachment.
    REQUIRE(chat.run({"chat", "--private", "--attach", notes.string()},
                     "Our project uses Postgres 16.\nThanks.\n") == 0);
    CHECK(chat.err.find("private: nothing of this chat is written -- no transcript, no recall") !=
          std::string::npos);
    CHECK(apogee::logger::list_sessions().empty());
    CHECK(files_under(apogee::harness::sessions_dir()) == 0);
    CHECK(files_under(apogee::harness::attachments_dir()) == 0);
    CHECK_FALSE(std::filesystem::exists(apogee::harness::recall_index_path()));
    CHECK(files_under(apogee::harness::memory_dir()) == 0);

    // Driven: the session event says so, and a notice.
    REQUIRE(chat.run({"chat", "--private", "--input-format", "stream-json", "--output-format",
                      "stream-json"},
                     std::string{R"({"type":"user","text":"hello"})"} + "\n") == 0);
    const std::vector<nlohmann::json> events = driven_events(chat.out);
    REQUIRE_FALSE(events.empty());
    CHECK(events.front().at("private") == true);
    CHECK(said(notices_of(events),
               "private: nothing of this chat is written -- no transcript, no recall"));
    CHECK(apogee::logger::list_sessions().empty());

    // A saved chat is not made private after the fact.
    CHECK(chat.run({"chat", "--private", "--continue"}, "x\n") != 0);
    CHECK(chat.err.find("--private starts a chat that is never written") != std::string::npos);
}

namespace {

/// What `chats list --output-format json` lists, by id.
[[nodiscard]] std::vector<std::string> listed_ids(HelperChat& chat) {
    REQUIRE(chat.run({"chats", "list", "--output-format", "json"}) == 0);
    const nlohmann::json listed = nlohmann::json::parse(chat.out);
    std::vector<std::string> ids;
    for (const nlohmann::json& row : listed.at("data")) {
        ids.push_back(row.at("id").get<std::string>());
    }
    return ids;
}

/// The bytes of a file, or nothing.
[[nodiscard]] std::string bytes_of(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// `chat` driven over the protocol, with `extra` flags after.
[[nodiscard]] std::vector<std::string> driven_args(const std::vector<std::string>& extra = {}) {
    std::vector<std::string> args{"chat", "--input-format", "stream-json", "--output-format",
                                  "stream-json"};
    args.insert(args.end(), extra.begin(), extra.end());
    return args;
}

}  // namespace

TEST_CASE("a driven chat names the chat it writes, a resumed one the chat it resumed",
          "[chat][cli][machine][chat-id]") {
    // M28: the id `chats list`, `chats show` and `--resume` use, so a driver
    // never guesses its chat from what appeared in the list.
    HelperChat chat{texts({"one", "two"}), {"Title"}};
    INFO(chat.err);
    REQUIRE(chat.run(driven_args(), std::string{R"({"type":"user","text":"hello"})"} + "\n") == 0);
    const nlohmann::json opened = driven_events(chat.out).front();
    REQUIRE(opened.at("type") == "session");
    REQUIRE(opened.contains("chat_id"));
    const std::string id = opened.at("chat_id").get<std::string>();
    CHECK(listed_ids(chat) == std::vector<std::string>{id});

    // Resumed by its name, it names the id -- and its next turn the same chat.
    REQUIRE(chat.run({"chats", "title", id, "the first chat"}) == 0);
    REQUIRE(chat.run(driven_args({"--resume", "the first chat"}),
                     std::string{R"({"type":"user","text":"again"})"} + "\n") == 0);
    const nlohmann::json resumed = driven_events(chat.out).front();
    CHECK(resumed.at("chat_id") == id);
    CHECK(resumed.at("next_turn") == 2);
    CHECK(HelperChat::only_session().turns == 2);

    // A private chat writes none and names none.
    REQUIRE(chat.run(driven_args({"--private"}),
                     std::string{R"({"type":"user","text":"secret"})"} + "\n") == 0);
    const nlohmann::json hidden = driven_events(chat.out).front();
    CHECK(hidden.at("private") == true);
    CHECK_FALSE(hidden.contains("chat_id"));
    CHECK(listed_ids(chat) == std::vector<std::string>{id});
}

TEST_CASE("a driven chat names the suite it runs under, fresh and resumed, and none without one",
          "[chat][cli][machine][suites]") {
    // M29: the saved chat held `suite: fast`, and a driver read it from
    // stderr's admission line alone -- the design's contract board's G23.
    HelperChat chat{texts({"chatty answer"}),
                    {"helper answer"},
                    {},
                    "suites:\n  fast:\n    members:\n      chat: helper\n"};
    INFO(chat.err);
    const std::string hi = std::string{R"({"type":"user","text":"hi"})"} + "\n";
    REQUIRE(chat.run(driven_args({"--suite", "fast"}), hi) == 0);
    const nlohmann::json opened = driven_events(chat.out).front();
    CHECK(opened.at("suite") == "fast");
    // Execute's alone: a chat orchestrates nothing.
    CHECK_FALSE(opened.contains("orchestrating"));
    const std::string id = opened.at("chat_id").get<std::string>();

    // Resumed, it runs under the suite it saved, and says so.
    REQUIRE(chat.run(driven_args({"--resume", id}), hi) == 0);
    CHECK(driven_events(chat.out).front().at("suite") == "fast");

    // Turned off, and with none named or configured: no suite to name.
    REQUIRE(chat.run(driven_args({"--resume", id, "--suite", "off"}), hi) == 0);
    CHECK_FALSE(driven_events(chat.out).front().contains("suite"));
    REQUIRE(chat.run(driven_args(), hi) == 0);
    CHECK_FALSE(driven_events(chat.out).front().contains("suite"));
}

TEST_CASE("a chat closed before its first turn writes nothing, whatever it set, and keeps no index",
          "[chat][cli][unwritten]") {
    // M28: no empty row in `chats list` -- the open call's default, nothing
    // at all: not its title, not its settings, not its attachments' index.
    HelperChat chat{texts({"an answer"}), {"Title", "a summary"}};
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    INFO(chat.err);

    // Driven, its stdin closed at once -- the user's run.
    REQUIRE(chat.run(driven_args()) == 0);
    REQUIRE(driven_events(chat.out).front().contains("chat_id"));
    CHECK(apogee::logger::list_sessions().empty());

    // Driven, every door but a turn.
    REQUIRE(chat.run(driven_args(),
                     std::string{R"({"type":"set","model":"helper","temperature":0.3})"} + "\n" +
                         R"({"type":"attach","path":")" + notes.generic_string() + "\"}\n" +
                         R"({"type":"compact"})" + "\n") == 0);
    CHECK(apogee::logger::list_sessions().empty());
    CHECK(files_under(apogee::harness::sessions_dir()) == 0);
    CHECK(files_under(apogee::harness::attachments_dir()) == 0);

    // At a pipe, every command that saves when it is run.
    REQUIRE(chat.run({"chat", "--attach", notes.string()},
                     "/title renamed\n/retriever lexical\n/rerank off\n/temperature 0.3\n"
                     "/private\n/compact\n/exit\n") == 0);
    CHECK(apogee::logger::list_sessions().empty());
    CHECK(files_under(apogee::harness::sessions_dir()) == 0);
    CHECK(files_under(apogee::harness::attachments_dir()) == 0);

    // The first turn writes it, with what was set before it.
    REQUIRE(chat.run({"chat"}, "/title renamed\n/temperature 0.3\nhello\n") == 0);
    const apogee::logger::Session saved = HelperChat::only_session();
    CHECK(saved.custom_name == "renamed");
    CHECK(saved.params.temperature == std::optional<double>{0.3});
    CHECK(saved.turns == 1);
}

TEST_CASE("a resumed chat closed with no new turn keeps its file; one it changed is saved",
          "[chat][cli][unwritten][resume]") {
    HelperChat chat{texts({"one"}), {"Title"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, "hello\n") == 0);
    const std::string id = HelperChat::only_session().chat_id;
    const std::filesystem::path file = apogee::logger::session_path(id);
    // A time no save writes, so a rewrite in the same second still shows.
    nlohmann::json record = nlohmann::json::parse(bytes_of(file));
    record["updated_at"] = "2001-01-01T00:00:00Z";
    std::ofstream{file, std::ios::binary | std::ios::trunc} << record.dump(2);
    const std::string held = bytes_of(file);

    REQUIRE(chat.run(driven_args({"--resume", id})) == 0);
    CHECK(driven_events(chat.out).front().at("chat_id") == id);
    CHECK(bytes_of(file) == held);
    REQUIRE(chat.run({"chat", "-c"}, "/model\n/attachments\n") == 0);
    CHECK(bytes_of(file) == held);

    // A setting moved on a chat that has turns is saved, as ever.
    REQUIRE(chat.run(driven_args({"--resume", id}),
                     std::string{R"({"type":"set","temperature":0.3})"} + "\n") == 0);
    const apogee::logger::Session moved = HelperChat::only_session();
    CHECK(moved.params.temperature == std::optional<double>{0.3});
    CHECK(moved.updated_at != "2001-01-01T00:00:00Z");
    CHECK(moved.turns == 1);
}

TEST_CASE("chats compact folds a saved chat's history, asked first or --yes",
          "[chat][cli][doors][history]") {
    HelperChat chat{texts({"one", "two", "three"}), {"Title", "what was said, in short"}};
    INFO(chat.err);
    REQUIRE(chat.run({"chat"}, "first\nsecond\nthird\n") == 0);
    const apogee::logger::Session saved = HelperChat::only_session();
    REQUIRE(saved.compactions == 0);

    // No terminal to ask at: refused, the chat as it was.
    CHECK(chat.run({"chats", "compact", saved.chat_id}) != 0);
    CHECK(chat.err.find("add --yes") != std::string::npos);
    CHECK(HelperChat::only_session().compactions == 0);

    REQUIRE(chat.run({"chats", "compact", saved.chat_id, "--yes"}) == 0);
    const apogee::logger::Session compacted = HelperChat::only_session();
    CHECK(compacted.compactions == 1);
    CHECK(chat.out.starts_with("compacted " + saved.chat_id + ": " +
                               std::to_string(saved.messages.size()) + " messages into " +
                               std::to_string(compacted.messages.size()) + ", by helper"));
    CHECK(chat.run({"chats", "compact", "no-such-chat", "--yes"}) != 0);
}

TEST_CASE(
    "chats compact never leaves a tool call without its result, and a chat that has one "
    "answers",
    "[chat][cli][doors][history][compaction][57q]") {
    // The state a failed or cancelled step leaves: a finished tool phase at
    // the end of history. Compaction kept the call and folded its result,
    // and every later Anthropic request was refused with a 400.
    using apogee::harness::ChatMessage;
    HelperChat chat{texts({"calls sent: [{{tool_call_ids}}]"}), {"what was said, in short"}};
    INFO(chat.err);
    ChatMessage listing = ChatMessage::assistant("");
    listing.tool_calls = {apogee::harness::ToolCall{
        .id = "call-A", .name = "list_directory", .arguments = R"({"path":"."})"}};
    apogee::harness::ToolResult listed;
    listed.tool_call_id = "call-A";
    listed.name = "list_directory";
    listed.content = "a.txt";
    apogee::logger::Session probe;
    probe.chat_id = "20261108-120000-a57c";
    probe.backend = "chatty";
    probe.turns = 1;
    probe.messages = {ChatMessage::user("q1"), ChatMessage::assistant("done"),
                      ChatMessage::user("list it"), listing, ChatMessage::from_tool_result(listed)};
    apogee::logger::save(probe);

    REQUIRE(chat.run({"chats", "compact", probe.chat_id, "--yes"}) == 0);
    CHECK(chat.out.starts_with("compacted " + probe.chat_id + ": 5 messages into 2"));
    const apogee::logger::Session compacted = apogee::logger::load(probe.chat_id, {}).session;
    for (const ChatMessage& message : compacted.messages) {
        CHECK(message.tool_calls.empty());
    }
    CHECK(compacted.messages.back().content.plain_text() == "done");

    // A chat an older compaction already saved this way: its next turn is
    // sent without the call, and answers -- the file itself untouched.
    apogee::logger::Session stuck;
    stuck.chat_id = "20261108-120001-b57c";
    stuck.backend = "chatty";
    stuck.turns = 1;
    stuck.messages = {
        ChatMessage::system(std::string{apogee::logger::kCompactionPreamble} + "SUMMARY"), listing};
    apogee::logger::save(stuck);
    REQUIRE(chat.run({"chat", "--resume", stuck.chat_id}, "next?\n") == 0);
    const apogee::logger::Session answered = apogee::logger::load(stuck.chat_id, {}).session;
    CHECK(replies(answered).back() == "calls sent: []");
    CHECK(answered.messages.at(1).tool_calls.size() == 1);
}

TEST_CASE("chats recall shows what recall holds, and forgets it with consent, transcripts kept",
          "[chat][cli][recall][helpers][forget]") {
    // 52e: the design's "Forget all session summaries" -- the index emptied,
    // asked first or --yes, every transcript left as it was.
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    REQUIRE(recalled_chats(chat) == 1);
    INFO(chat.err);

    REQUIRE(chat.run({"chats", "recall"}) == 0);
    CHECK(chat.out.starts_with("recall holds 1 chat summary in "));

    // No terminal to ask at: refused, nothing forgotten.
    CHECK(chat.run({"chats", "recall", "--forget"}) != 0);
    CHECK(chat.err.find("add --yes") != std::string::npos);
    CHECK(recalled_chats(chat) == 1);
    CHECK(chat.run({"chats", "recall", "--yes"}) != 0);  // --yes alone answers nothing

    REQUIRE(chat.run({"chats", "recall", "--forget", "--yes"}) == 0);
    CHECK(chat.out.starts_with("forgot 1 chat summary -- every transcript stays"));
    CHECK(recalled_chats(chat) == 0);
    CHECK_FALSE(std::filesystem::exists(apogee::harness::recall_index_path()));
    // The transcript, untouched.
    const auto sessions = apogee::logger::list_sessions();
    REQUIRE(sessions.size() == 1);
    CHECK(sessions.front().chat_id == first);
    CHECK(replies(sessions.front()).size() == 2);

    REQUIRE(chat.run({"chats", "recall", "--forget", "--yes"}) == 0);
    CHECK(chat.out == "recall holds nothing -- nothing to forget\n");
}

TEST_CASE("chats recall lists the summaries themselves: their names in text, each whole in JSON",
          "[chat][cli][recall][helpers][reads][json]") {
    // M31: the read gave a count and a path -- `recall holds 1 chat summary
    // in ...` -- and with --output-format json it exited 109. The summaries
    // existed only in the index.
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    INFO(chat.err);
    const std::string updated = apogee::logger::load(first, {}).session.updated_at;
    const std::string index = apogee::harness::recall_index_path().string();

    // The count line as it was, then each summary's chat, date and name.
    REQUIRE(chat.run({"chats", "recall"}) == 0);
    CHECK(chat.out == "recall holds 1 chat summary in " + index + "\n  " + first + "  " + updated +
                          "  Title\n");

    REQUIRE(chat.run({"chats", "recall", "--output-format", "json"}) == 0);
    CHECK(std::ranges::count(chat.out, '\n') == 1);
    CHECK(nlohmann::json::parse(chat.out) ==
          nlohmann::json{
              {"object", "list"},
              {"data", nlohmann::json::array({{{"chat", first},
                                               {"name", "Title"},
                                               {"updated", updated},
                                               {"summary", "The project uses Postgres 16."}}})},
              {"index", index},
              {"pending", 0}});

    // A chat marked due one is counted, as the count line counts it.
    std::filesystem::create_directories(apogee::harness::memory_dir() / "pending");
    std::ofstream{apogee::harness::memory_dir() / "pending" / "20261020-000000-due1"} << "1\n";
    REQUIRE(chat.run({"chats", "recall"}) == 0);
    CHECK(chat.out.starts_with("recall holds 1 chat summary in " + index + ", 1 more due one\n"));
    REQUIRE(chat.run({"chats", "recall", "--output-format", "json"}) == 0);
    CHECK(nlohmann::json::parse(chat.out).at("pending") == 1);

    // --forget answers in text: refused with the JSON face, nothing forgotten.
    CHECK(chat.run({"chats", "recall", "--forget", "--yes", "--output-format", "json"}) == 1);
    CHECK(chat.out.empty());
    CHECK(chat.err.find("--forget") != std::string::npos);
    CHECK(recalled_chats(chat) == 1);

    // Nothing held: an empty list, never null; the count line alone.
    REQUIRE(chat.run({"chats", "recall", "--forget", "--yes"}) == 0);
    REQUIRE(chat.run({"chats", "recall", "--output-format", "json"}) == 0);
    CHECK(nlohmann::json::parse(chat.out) == nlohmann::json{{"object", "list"},
                                                            {"data", nlohmann::json::array()},
                                                            {"index", index},
                                                            {"pending", 0}});
    REQUIRE(chat.run({"chats", "recall"}) == 0);
    CHECK(chat.out == "recall holds 0 chat summaries in " + index + "\n");
}

TEST_CASE("chats recall reads an index written before a summary had a field of its own",
          "[chat][cli][recall][reads][json][compat]") {
    // M31: a summary was stored only inside its indexed text, under its
    // date-and-title prefix (26l). An index written then still reads, each
    // summary taken from its prefix -- and nothing is migrated in place.
    HelperChat chat{texts({"Noted."}), {"Title"}};
    INFO(chat.err);
    const std::filesystem::path index = apogee::harness::recall_index_path();
    std::filesystem::create_directories(index.parent_path());
    const std::string old_text =
        "An earlier conversation (2026-10-01), \"Deploys: the plan\": We ship on Fridays: never "
        "on Mondays.";
    const std::string old_record =
        R"({"chat_id":"20261001-090000-old1","title":"Deploys: the plan",)"
        R"("updated_at":"2026-10-01T09:30:00Z"})";
    {
        // As 26l's `put` wrote them: the text, and the record beside it.
        apogee::embedstore::Store store{index};
        store.replace_source("20261001-090000-old1", {old_text}, {}, {old_record});
        store.replace_source("20261002-090000-old2",
                             {"An earlier conversation: Untitled, undated."}, {},
                             {R"({"chat_id":"20261002-090000-old2","title":"","updated_at":""})"});
    }
    // And one written now, beside them.
    std::string note;
    REQUIRE(apogee::agentloop::RecallIndex{index, std::nullopt}.put(
        {.chat_id = "20261003-100000-new1",
         .title = "Fresh",
         .updated_at = "2026-10-03T10:00:00Z",
         .summary = "Uses Postgres 17."},
        {}, note));

    REQUIRE(chat.run({"chats", "recall", "--output-format", "json"}) == 0);
    CHECK(nlohmann::json::parse(chat.out).at("data") == nlohmann::json::parse(R"([
        {"chat": "20261003-100000-new1", "name": "Fresh", "updated": "2026-10-03T10:00:00Z",
         "summary": "Uses Postgres 17."},
        {"chat": "20261001-090000-old1", "name": "Deploys: the plan",
         "updated": "2026-10-01T09:30:00Z", "summary": "We ship on Fridays: never on Mondays."},
        {"chat": "20261002-090000-old2", "name": "", "updated": "",
         "summary": "Untitled, undated."}
    ])"));
    REQUIRE(chat.run({"chats", "recall"}) == 0);
    CHECK(chat.out == "recall holds 3 chat summaries in " + index.string() +
                          "\n"
                          "  20261003-100000-new1  2026-10-03T10:00:00Z  Fresh\n"
                          "  20261001-090000-old1  2026-10-01T09:30:00Z  Deploys: the plan\n"
                          "  20261002-090000-old2\n");

    // Read, never rewritten: the older records are as they were written.
    const apogee::embedstore::Store store{index};
    const std::vector<apogee::embedstore::Chunk> old =
        store.chunks_by_source("20261001-090000-old1");
    REQUIRE(old.size() == 1);
    CHECK(old.front().text == old_text);
    CHECK(old.front().metadata == old_record);
}

// ---------------------------------------------------------------------------
// Private stays private, and a title waits its turn (55a)
// ---------------------------------------------------------------------------

namespace {

/// The `text` of each `result` a driven chat wrote, in order.
[[nodiscard]] std::vector<std::string> results_of(const std::vector<nlohmann::json>& events) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "result") {
            out.push_back(event.at("text").get<std::string>());
        }
    }
    return out;
}

/// The lines a driven turn, a compaction and a turn after it send.
[[nodiscard]] std::string turn_compact_turn() {
    return std::string{R"({"type":"user","text":"our merger with Acme closes Friday"})"} + "\n" +
           R"({"type":"compact"})" + "\n" + R"({"type":"user","text":"and after that?"})" + "\n";
}

}  // namespace

TEST_CASE("a private chat asks no model for a title, at either door",
          "[chat][cli][private][title]") {
    // A private chat's title would be written nowhere, and asking for it sent
    // the chat's questions to the utility model -- perhaps a cloud one (the
    // CLI/GUI audit, 2026-10-22). The helper answers in script order, so the
    // compaction's summary, read back by the next turn, says which call was
    // its first: with no title asked, the compaction's own.
    HelperChat chat{texts({"first answer", "[{{system}}]"}),
                    {"Helper First Call", "Helper Second Call"}};
    INFO(chat.err);
    REQUIRE(chat.run(driven_args({"--private", "--no-recall"}), turn_compact_turn()) == 0);
    const std::vector<std::string> driven = results_of(driven_events(chat.out));
    REQUIRE(driven.size() == 2);
    CHECK(driven.back().find("Helper First Call") != std::string::npos);
    CHECK(driven.back().find("Helper Second Call") == std::string::npos);

    // The REPL, on a pipe: the same.
    REQUIRE(chat.run({"chat", "--private", "--no-recall"},
                     "our merger with Acme closes Friday\n/compact\nand after that?\n") == 0);
    CHECK(chat.out.find("Helper First Call") != std::string::npos);
    CHECK(chat.out.find("Helper Second Call") == std::string::npos);
    CHECK(apogee::logger::list_sessions().empty());

    // The measure: a chat that is written is titled by the helper's first
    // call, settled before the compaction takes its second.
    REQUIRE(chat.run(driven_args({"--no-recall"}), turn_compact_turn()) == 0);
    const std::vector<std::string> written = results_of(driven_events(chat.out));
    REQUIRE(written.size() == 2);
    CHECK(written.back().find("Helper Second Call") != std::string::npos);
    CHECK(HelperChat::only_session().title == "Helper First Call");
}

#if !defined(_WIN32)
namespace {

/// std::cout for a run, and a mark in `log` -- where the slow utility logs
/// its calls -- as each line holding `marker` is written: what the session
/// said, ordered against what the model was doing. Machine mode flushes
/// every event, which is when a line is read here.
class MarkedOut final : public std::stringbuf {
public:
    MarkedOut(std::filesystem::path log, std::string marker)
        : log_{std::move(log)}, marker_{std::move(marker)} {}

protected:
    int sync() override {
        const std::string text = str();
        for (std::size_t end = text.find('\n', seen_); end != std::string::npos;
             end = text.find('\n', seen_)) {
            if (text.substr(seen_, end - seen_).find(marker_) != std::string::npos) {
                std::ofstream{log_, std::ios::app} << "said " << marker_ << "\n";
            }
            seen_ = end + 1;
        }
        return 0;
    }

private:
    std::filesystem::path log_{};
    std::string marker_{};
    std::size_t seen_ = 0;
};

/// The lines of `path`, or none.
[[nodiscard]] std::vector<std::string> lines_of(const std::filesystem::path& path) {
    std::vector<std::string> out;
    std::ifstream in{path};
    for (std::string line; std::getline(in, line);) {
        out.push_back(line);
    }
    return out;
}

/// `chat`'s config driven with `lines`, the line saying `marker` marked in
/// `log`; its stdout and stderr kept on `chat`.
int run_marked(HelperChat& chat, const std::filesystem::path& log, const std::string& marker,
               const std::string& lines) {
    MarkedOut marked{log, marker};
    std::ostringstream err;
    std::istringstream fed{lines};
    std::streambuf* const old_out = std::cout.rdbuf(&marked);
    std::streambuf* const old_err = std::cerr.rdbuf(err.rdbuf());
    std::streambuf* const old_in = std::cin.rdbuf(fed.rdbuf());
    int code = -1;
    {
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        const std::string config = chat.config_path.string();
        std::vector<const char*> argv{"apogee",      "--config",        config.c_str(),
                                      "chat",        "--no-recall",     "--input-format",
                                      "stream-json", "--output-format", "stream-json"};
        code = root.run(static_cast<int>(argv.size()), argv.data());
    }
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    std::cin.rdbuf(old_in);
    std::cin.clear();
    chat.out = marked.str();
    chat.err = err.str();
    return code;
}

}  // namespace

TEST_CASE("a driven compact, model change or attach waits for the title in flight",
          "[chat][cli][machine][doors][title]") {
    // One model call at a time (55a): a title still being asked for when a
    // driver's `compact`, `set` or `attach` line arrives settles first, as
    // before the REPL's slash commands -- a local model is not safe from two
    // threads.
    // The utility -- which titles and compacts -- is a claude-cli entry whose
    // binary is a script taking a second over each call and logging its
    // start and end, so a line that did not wait is caught mid-title.
    if (!apogee::platform::supports_child_processes()) {
        SKIP("this platform spawns no child processes");
    }
    HelperChat chat{texts({"first answer"}), {"Title"}};
    INFO(chat.err);
    const std::filesystem::path log = chat.home.path() / "utility.log";
    const std::filesystem::path script = chat.home.path() / "bin" / "claude";
    std::filesystem::create_directories(script.parent_path());
    std::ofstream{script, std::ios::binary}
        << "#!/bin/sh\n"
           "for last in \"$@\"; do :; done\n"
           "case \"$last\" in *\"The conversation's questions\"*) what=title ;; *) what=other ;; "
           "esac\n"
           "echo \"begin $what\" >> '"
        << log.string()
        << "'\nsleep 1\n"
           "echo \"end $what\" >> '"
        << log.string()
        << "'\nprintf '%s\\n' "
           "'{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,\"result\":\"Slow "
           "Title\"}'\n";
    std::filesystem::permissions(script, std::filesystem::perms::owner_all);
    REQUIRE(chat.run({"config", "add-backend", "util", "--type", "claude-cli"}) == 0);
    REQUIRE(chat.run({"config", "set-backend", "util", "--binary", script.string()}) == 0);
    REQUIRE(chat.run({"config", "set-default-utility", "util"}) == 0);

    // `compact` straight after the first answer: the title's call ends
    // before the compaction's begins.
    REQUIRE(chat.run(driven_args({"--no-recall"}),
                     std::string{R"({"type":"user","text":"first question"})"} + "\n" +
                         R"({"type":"compact"})" + "\n") == 0);
    CHECK(said(notices_of(driven_events(chat.out)), "history compacted by util"));
    CHECK(lines_of(log) ==
          std::vector<std::string>{"begin title", "end title", "begin other", "end other"});
    CHECK(HelperChat::only_session().title == "Slow Title");
    std::filesystem::remove(log);
    std::filesystem::remove(apogee::logger::session_path(HelperChat::only_session().chat_id));

    // `set` with a model, and `attach` -- whose reading may reach the
    // embedder or the vision helper -- straight after the first answer: the
    // title is settled before the line is answered.
    const std::filesystem::path notes = chat.home.path() / "notes.md";
    std::ofstream{notes, std::ios::binary} << "The launch code is 7731.\n";
    const std::string first = std::string{R"({"type":"user","text":"first question"})"} + "\n";
    const std::vector<std::pair<std::string, std::string>> doors{
        {R"({"type":"set","model":"helper"})", "switched to helper"},
        {R"({"type":"attach","path":")" + notes.generic_string() + "\"}",
         "attaching " + notes.generic_string()}};
    for (const auto& [line, marker] : doors) {
        const int code = run_marked(chat, log, marker, first + line + "\n");
        INFO(line + "\n" + chat.err);
        REQUIRE(code == 0);
        CHECK(lines_of(log) ==
              std::vector<std::string>{"begin title", "end title", "said " + marker});
        CHECK(HelperChat::only_session().title == "Slow Title");
        std::filesystem::remove(log);
        std::filesystem::remove(apogee::logger::session_path(HelperChat::only_session().chat_id));
    }
}
#endif

// ---------------------------------------------------------------------------
// The session record tells the truth (55b): compaction, names, degradations
// ---------------------------------------------------------------------------

namespace {

/// A protocol line, newline-ended.
[[nodiscard]] std::string line_of(const nlohmann::json& line) {
    return line.dump() + "\n";
}

}  // namespace

TEST_CASE("a compaction with nothing to fold says so and counts nothing, at every door",
          "[chat][cli][compaction][record-truth]") {
    // The probe: a `compact` line on an empty conversation answered `history
    // compacted`. Nothing to fold asks no model, is said as nothing, and adds
    // nothing to the count.
    HelperChat chat{texts({"one", "two"}), {"Title", "what was said, in short"}};
    INFO(chat.err);
    const std::string nothing = "nothing to compact -- no exchange to fold yet";

    // Driven, before any turn: said, and nothing written (M28).
    REQUIRE(chat.run(driven_args({"--no-recall"}), line_of({{"type", "compact"}})) == 0);
    CHECK(notices_of(driven_events(chat.out)) == std::vector<std::string>{nothing});
    CHECK(apogee::logger::list_sessions().empty());
    // At a pipe, before any turn.
    REQUIRE(chat.run({"chat", "--no-recall"}, "/compact\n") == 0);
    CHECK((chat.out + chat.err).find(nothing) != std::string::npos);
    CHECK((chat.out + chat.err).find("history compacted") == std::string::npos);

    // Two turns compacted, then a compaction straight after: only the answer
    // the first kept is left, and nothing is folded again.
    REQUIRE(chat.run(driven_args({"--no-recall"}),
                     line_of({{"type", "user"}, {"text", "first"}}) +
                         line_of({{"type", "user"}, {"text", "second"}}) +
                         line_of({{"type", "compact"}}) + line_of({{"type", "compact"}})) == 0);
    CHECK(notices_of(driven_events(chat.out)) ==
          std::vector<std::string>{"history compacted by helper", nothing});
    const apogee::logger::Session once = HelperChat::only_session();
    CHECK(once.compactions == 1);

    // `chats compact` on it: nothing to fold, the file as it was.
    const std::filesystem::path file = apogee::logger::session_path(once.chat_id);
    const std::string held = bytes_of(file);
    REQUIRE(chat.run({"chats", "compact", once.chat_id, "--yes"}) == 0);
    CHECK(chat.out == "nothing to compact in " + once.chat_id + " -- no exchange to fold yet\n");
    CHECK(bytes_of(file) == held);
    REQUIRE(chat.run({"chats", "info", once.chat_id}) == 0);
    CHECK(chat.out.find("compacted: 1 time(s)") != std::string::npos);
}

TEST_CASE("a compaction that fails names the failure and counts nothing, at every door",
          "[chat][cli][compaction][record-truth]") {
    // The utility titles, then answers every summary with nothing: no
    // compaction happened, and none is said or counted.
    HelperChat chat{texts({"one", "two", "three"}), {"Title", ""}};
    INFO(chat.err);
    const std::string failed =
        "compaction by helper failed: the summary came back empty -- the history is unchanged";

    REQUIRE(
        chat.run(driven_args({"--no-recall"}), line_of({{"type", "user"}, {"text", "first"}}) +
                                                   line_of({{"type", "user"}, {"text", "second"}}) +
                                                   line_of({{"type", "compact"}})) == 0);
    CHECK(notices_of(driven_events(chat.out)) == std::vector<std::string>{failed});
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.compactions == 0);
    CHECK(replies(session) == std::vector<std::string>{"one", "two"});

    // `/compact` says it as a warning, and leaves the file as it was -- each
    // run's utility answering its first call, the summary, with nothing.
    (void)chat.script("helper", texts({""}));
    const std::filesystem::path file = apogee::logger::session_path(session.chat_id);
    const std::string held = bytes_of(file);
    REQUIRE(chat.run({"chat", "--no-recall", "--resume", session.chat_id}, "/compact\n") == 0);
    CHECK((chat.out + chat.err).find(failed) != std::string::npos);
    CHECK(bytes_of(file) == held);

    // `chats compact` is refused, naming the failure.
    CHECK(chat.run({"chats", "compact", session.chat_id, "--yes"}) == 1);
    CHECK(chat.out.empty());
    CHECK(chat.err == "apogee chats: compaction by helper failed: the summary came back empty -- " +
                          session.chat_id + " is unchanged\n");
    CHECK(bytes_of(file) == held);
    REQUIRE(chat.run({"chats", "info", session.chat_id}) == 0);
    CHECK(chat.out.find("compacted:") == std::string::npos);
}

TEST_CASE("a full context's compaction that fails is said, and the turn goes on uncounted",
          "[chat][cli][compaction][record-truth]") {
    // The door no one asks at: the second question finds the 300-token window
    // over 90% full, and the utility's summary comes back empty.
    const std::string long_answer(1200, 'a');
    HelperChat chat{
        texts({long_answer, "second answer"}), {"Title", ""}, "    context_size: 300\n"};
    INFO(chat.err);
    REQUIRE(chat.run({"chat", "--no-recall"}, "first\nsecond\n") == 0);
    CHECK(chat.err.find("compacting with helper") != std::string::npos);
    CHECK(chat.err.find("compaction by helper failed: the summary came back empty -- the history "
                        "is unchanged") != std::string::npos);
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.compactions == 0);
    CHECK(replies(session) == std::vector<std::string>{long_answer, "second answer"});
}

TEST_CASE("a renamed chat is recalled by the name it was given",
          "[chat][cli][recall][helpers][record-truth]") {
    // The probe: renamed with `chats title` (the app's Rename), a chat
    // summarised again kept its old title in the recall index, and the
    // `memory` event named it so forever.
    HelperChat chat{texts({"Noted.", "Fine."}), {"Title", "The project uses Postgres 16."}};
    const std::string first = first_chat(chat);
    INFO(chat.err);
    REQUIRE(chat.run({"chats", "title", first, "Postgres notes"}) == 0);
    // One more turn: summarised again at its exit, under its name.
    (void)chat.script("helper", texts({"The project uses Postgres 16."}));
    REQUIRE(chat.run({"chat", "--verbose", "--resume", first}, "One more thing.\n") == 0);
    CHECK(chat.err.find("[memory] summarised for recall by helper") != std::string::npos);

    (void)chat.script("helper", texts({"Later Title"}));
    REQUIRE(chat.run(driven_args(), line_of({{"type", "user"},
                                             {"text",
                                              "Which Postgres version does the project "
                                              "use?"}})) == 0);
    std::optional<nlohmann::json> memory;
    for (const nlohmann::json& event : driven_events(chat.out)) {
        if (event.at("type") == "memory") {
            memory = event;
        }
    }
    REQUIRE(memory.has_value());
    REQUIRE(memory->at("sessions").size() == 1);
    CHECK(memory->at("sessions")[0].at("id") == first);
    CHECK(memory->at("sessions")[0].at("name") == "Postgres notes");
}

TEST_CASE("a resumed chat says what it could not carry over, as notices to a driver",
          "[chat][cli][machine][resume][record-truth]") {
    // The probe: a legacy chat resumed over stream-json carried only events
    // on stdout, its `[resume]` warnings on stderr, which a driver never
    // draws -- and its missing backend silently replaced.
    HelperChat chat{texts({"three"}), {"Title"}};
    INFO(chat.err);
    const auto write_legacy = []() {
        std::filesystem::create_directories(apogee::logger::sessions_dir());
        std::ofstream{apogee::logger::session_path("legacy-chat"),
                      std::ios::binary | std::ios::trunc}
            << R"({"chat_id": "legacy-chat", "backend": "gone-backend", "messages": [
                {"role": "user", "content": "first question"},
                {"role": "assistant", "content": "first answer"},
                {"role": "user", "content": "second question"},
                {"role": "assistant", "content": "second answer"},
                {"role": "nonsense", "content": 42}]})";
    };
    write_legacy();
    REQUIRE(chat.run(driven_args({"--no-recall", "--resume", "legacy-chat"})) == 0);
    const std::vector<nlohmann::json> events = driven_events(chat.out);
    REQUIRE(events.size() == 4);
    CHECK(events[0].at("type") == "session");
    CHECK(events[0].at("model") == "chatty");
    CHECK(events[0].at("next_turn") == 3);
    CHECK(notices_of(events) ==
          std::vector<std::string>{
              "resume: a message could not be read and was skipped",
              "resume: this chat predates session metadata; resuming best-effort with current "
              "defaults",
              "resume: backend 'gone-backend' is no longer configured; using the default instead"});
    // Said between turns: no notice carries a turn.
    for (const nlohmann::json& event : events) {
        CHECK_FALSE(event.contains("turn"));
    }
    CHECK(chat.err.find("[resume]") == std::string::npos);

    // At a terminal or a pipe, the warning lines, as ever.
    write_legacy();
    REQUIRE(chat.run({"chat", "--no-recall", "--resume", "legacy-chat"}, "/exit\n") == 0);
    CHECK((chat.out + chat.err).find("[resume] this chat predates session metadata") !=
          std::string::npos);
    CHECK((chat.out + chat.err).find("[resume] backend 'gone-backend' is no longer configured") !=
          std::string::npos);
}

// ---------------------------------------------------------------------------
// A deleted chat stays deleted, and a private one leaves nothing (57a)
// ---------------------------------------------------------------------------

namespace {

/// An input a test feeds as it goes, as `machine_mode_test`'s: a read waits
/// for what was pushed, and ends once the buffer is closed. `wait_reading`
/// returns once a read waits on it with nothing left to take -- how a test
/// knows the session has opened, or has finished the line it was handed,
/// before it acts on the chat from outside.
class FeedBuffer final : public std::streambuf {
public:
    void push(const std::string& text) {
        const std::lock_guard lock{mutex_};
        pending_ += text;
        waiting_ = false;
        ready_.notify_all();
    }

    void close() {
        const std::lock_guard lock{mutex_};
        closed_ = true;
        ready_.notify_all();
    }

    /// False when no read came within half a minute.
    [[nodiscard]] bool wait_reading() {
        std::unique_lock lock{mutex_};
        return ready_.wait_for(lock, std::chrono::seconds{30}, [this] { return waiting_; });
    }

protected:
    int_type underflow() override {
        std::unique_lock lock{mutex_};
        if (pending_.empty() && !closed_) {
            waiting_ = true;
            ready_.notify_all();
        }
        ready_.wait(lock, [this] { return !pending_.empty() || closed_; });
        if (pending_.empty()) {
            return traits_type::eof();
        }
        waiting_ = false;
        current_ = std::move(pending_);
        pending_.clear();
        setg(current_.data(), current_.data(), current_.data() + current_.size());
        return traits_type::to_int_type(current_.front());
    }

private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::string pending_;
    std::string current_;
    bool waiting_ = false;
    bool closed_ = false;
};

/// `apogee <args>` on `chat`'s config with `feed` on stdin, run on a thread
/// of its own; once it first waits for a line, `meanwhile` acts from outside
/// -- as another terminal, or the app's Delete, would -- and the input is
/// then closed. Its exit code; stdout and stderr kept on `chat`.
int run_fed(HelperChat& chat, const std::vector<std::string>& args,
            const std::function<void(FeedBuffer&)>& meanwhile) {
    FeedBuffer feed;
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    std::streambuf* const old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* const old_err = std::cerr.rdbuf(captured_err.rdbuf());
    std::streambuf* const old_in = std::cin.rdbuf(&feed);
    int code = -1;
    std::thread session{[&chat, &args, &code]() {
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        const std::string path = chat.config_path.string();
        std::vector<const char*> argv{"apogee", "--config", path.c_str()};
        for (const std::string& arg : args) {
            argv.push_back(arg.c_str());
        }
        code = root.run(static_cast<int>(argv.size()), argv.data());
    }};
    const auto finish = [&]() {
        feed.close();
        session.join();
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        std::cin.clear();
        chat.out = captured_out.str();
        chat.err = captured_err.str();
    };
    bool opened = false;
    try {
        opened = feed.wait_reading();
        if (opened) {
            meanwhile(feed);
        }
    } catch (...) {
        finish();
        throw;
    }
    finish();
    REQUIRE(opened);
    return code;
}

/// A saved chat of two exchanges on `chatty`, written as a session writes
/// one, with `extra` merged in; its id.
std::string write_saved_chat(const std::string& id, const nlohmann::json& extra = {}) {
    nlohmann::json chat = {{"schema_version", apogee::logger::kCurrentSchemaVersion},
                           {"chat_id", id},
                           {"backend", "chatty"},
                           {"title", "Zebra chat"},
                           {"turns", 2},
                           {"started_at", "2026-10-31T20:00:00Z"},
                           {"updated_at", "2026-10-31T20:00:00Z"},
                           {"messages",
                            {{{"role", "user"}, {"content", "first q about the zebra"}},
                             {{"role", "assistant"}, {"content", "first a"}},
                             {{"role", "user"}, {"content", "second q"}},
                             {{"role", "assistant"}, {"content", "second a"}}}}};
    if (extra.is_object()) {
        chat.update(extra);
    }
    std::filesystem::create_directories(apogee::logger::sessions_dir());
    std::ofstream{apogee::logger::session_path(id), std::ios::binary | std::ios::trunc}
        << chat.dump();
    return id;
}

/// How many times `needle` occurs in `text`.
[[nodiscard]] std::size_t times(std::string_view text, std::string_view needle) {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string_view::npos;
         at = text.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

/// What a session says, once, of a chat deleted while it ran (55b).
[[nodiscard]] std::string deleted_said(const std::string& id) {
    return "chat " + id +
           " was deleted while this session ran -- it stays deleted, and nothing more of it is "
           "saved";
}

/// Every file under `dir` with its bytes, by path relative to it.
[[nodiscard]] std::map<std::string, std::string> tree_of(const std::filesystem::path& dir) {
    std::map<std::string, std::string> out;
    std::error_code code;
    for (std::filesystem::recursive_directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = std::filesystem::relative(it->path(), dir).generic_string();
        if (it->is_directory(code)) {
            out[name + "/"] = "";
        } else {
            std::ifstream in{it->path(), std::ios::binary};
            out[name] =
                std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
        }
    }
    return out;
}

/// The private folders left in `dir`.
[[nodiscard]] std::vector<std::string> private_folders(const std::filesystem::path& dir) {
    std::vector<std::string> out;
    std::error_code code;
    for (std::filesystem::directory_iterator it{dir, code}, end; !code && it != end;
         it.increment(code)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with(apogee::commands::kPrivateFolderPrefix)) {
            out.push_back(name);
        }
    }
    std::ranges::sort(out);
    return out;
}

constexpr std::string_view kCaptureRecord =
    R"({"intent": "Zebra deleted chat intent.", "decision": "Keep the zebra.", "status": "shipped", "discipline": "ux", "downstream_link": "", "provenance": {"source": "chat", "attribution": "test"}})";

}  // namespace

TEST_CASE("a chat deleted while its session runs and closed with no turn is never kept or saved",
          "[chat][cli][record-truth][deleted]") {
    // The sweep's probe (57a, finding 1): a resumed chat deleted from
    // another terminal, then left with no new turn, wrote nothing -- so its
    // close never learned of the delete, distilled the deleted conversation
    // into a knowledge record, archived its transcript, saved the backend's
    // state for it and called it saved.
    HelperChat chat{
        texts({"unused"}), {std::string{kCaptureRecord}}, {}, "knowledge:\n  auto_capture: true\n"};
    const std::filesystem::path raw = chat.home.path() / "knowledge" / "raw";

    // At the REPL -- on a pipe here, as the terminal closes the same way.
    const std::string repl = write_saved_chat("20261031-201806-2f51");
    REQUIRE(run_fed(chat, {"chat", "--verbose", "--resume", repl}, [&repl](FeedBuffer&) {
                CHECK(apogee::commands::delete_chat(repl) == "deleted " + repl);
            }) == 0);
    INFO(chat.out + chat.err);
    CHECK(times(chat.out + chat.err, deleted_said(repl)) == 1);
    CHECK((chat.out + chat.err).find("captured") == std::string::npos);
    CHECK((chat.out + chat.err).find("nothing saved for " + repl) == std::string::npos);
    CHECK(files_under(raw) == 0);
    CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(repl)));

    // Driven: the deleted `notice`, said once, and nothing kept -- no model
    // state saved either, which machine mode shows nothing of, so the mock's
    // own count says it.
    const std::string driven = write_saved_chat("20261031-201806-3a62");
    const std::size_t states_before = apogee::backends::MockProvider::conversations_saved();
    REQUIRE(run_fed(chat, driven_args({"--resume", driven}), [&driven](FeedBuffer&) {
                CHECK(apogee::commands::delete_chat(driven) == "deleted " + driven);
            }) == 0);
    CHECK(notices_of(driven_events(chat.out)) == std::vector<std::string>{deleted_said(driven)});
    CHECK(apogee::backends::MockProvider::conversations_saved() == states_before);
    CHECK(files_under(raw) == 0);
    CHECK(apogee::logger::list_sessions().empty());
    CHECK(apogee::commands::recall_summaries().empty());

    // The control: a resumed chat left as it was, not deleted, is still
    // captured at its clean exit, and its state saved -- at the REPL and
    // driven.
    const std::string kept = write_saved_chat("20261031-201806-4b73");
    REQUIRE(chat.run({"chat", "--verbose", "--resume", kept}, "") == 0);
    CHECK((chat.out + chat.err).find("captured") != std::string::npos);
    CHECK((chat.out + chat.err).find("nothing saved for " + kept) != std::string::npos);
    const std::size_t kept_before = apogee::backends::MockProvider::conversations_saved();
    REQUIRE(chat.run(driven_args({"--resume", kept}), "") == 0);
    CHECK(apogee::backends::MockProvider::conversations_saved() == kept_before + 1);
}

TEST_CASE("/title says when an outside name won, and a second /title replaces it",
          "[chat][cli][record-truth][title]") {
    // The sweep's probe (57a, finding 6): `/title` said "renamed" while the
    // name `chats title` gave the chat from outside won (55b's rule) -- and
    // said it over a chat deleted meanwhile, where nothing was written.
    HelperChat chat{texts({"unused"}), {"unused"}};
    const std::string id = write_saved_chat("20261031-202000-5c84");
    const auto filed_name = [&id]() {
        return apogee::logger::load(id, apogee::logger::KnownDependencies{}).session.custom_name;
    };
    REQUIRE(run_fed(chat, {"chat", "--no-recall", "--resume", id}, [&](FeedBuffer& feed) {
                // Renamed from outside, as the app's Rename does it.
                std::ifstream in{apogee::logger::session_path(id), std::ios::binary};
                nlohmann::json record = nlohmann::json::parse(in);
                in.close();
                record["custom_name"] = "Outside Name";
                std::ofstream{apogee::logger::session_path(id), std::ios::binary | std::ios::trunc}
                    << record.dump();
                feed.push("/title Mine Later\n");
                REQUIRE(feed.wait_reading());
                CHECK(filed_name() == "Outside Name");
                feed.push("/title Mine Later\n");
                REQUIRE(feed.wait_reading());
            }) == 0);
    INFO(chat.out + chat.err);
    CHECK(times(chat.out + chat.err,
                "not renamed -- " + id +
                    " was renamed outside to 'Outside Name' meanwhile; /title again to replace "
                    "it") == 1);
    CHECK(times(chat.out + chat.err, " renamed\n") == 1);
    CHECK(filed_name() == "Mine Later");

    // Over a chat deleted meanwhile: the deleted line, once, and no file.
    const std::string gone = write_saved_chat("20261031-202000-6d95");
    REQUIRE(run_fed(chat, {"chat", "--no-recall", "--resume", gone}, [&gone](FeedBuffer& feed) {
                REQUIRE(apogee::commands::delete_chat(gone) == "deleted " + gone);
                feed.push("/title Too Late\n");
                REQUIRE(feed.wait_reading());
            }) == 0);
    CHECK(times(chat.out + chat.err, "not renamed -- " + deleted_said(gone)) == 1);
    CHECK(times(chat.out + chat.err, deleted_said(gone)) == 1);
    CHECK(times(chat.out + chat.err, " renamed\n") == 0);
    CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(gone)));
}

TEST_CASE("a cancelled driven turn keeps the title settled before it",
          "[chat][cli][machine][title][record-truth]") {
    // The sweep's probe (57a, finding 5): the turn's snapshot was taken
    // before the title asked after the last turn was settled, so Stop put
    // the chat back to its bare id -- in the file and in `chats list`.
    HelperChat chat{texts({"first answer", "second answer"}), {"Cool Title Here"}};
    INFO(chat.err);
    // The cancel is read as soon as it is sent, so it reaches the second
    // turn before it starts: settled, then stopped.
    REQUIRE(
        chat.run(driven_args({"--no-recall"}), line_of({{"type", "user"}, {"text", "first"}}) +
                                                   line_of({{"type", "user"}, {"text", "second"}}) +
                                                   line_of({{"type", "cancel"}})) == 0);
    const std::vector<nlohmann::json> events = driven_events(chat.out);
    std::vector<std::string> finishes;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "result") {
            finishes.push_back(event.at("finish_reason").get<std::string>());
        }
    }
    REQUIRE(finishes.size() == 2);
    CHECK(finishes.back() == "cancelled");
    const apogee::logger::Session session = HelperChat::only_session();
    CHECK(session.title == "Cool Title Here");
    CHECK(session.turns == 1);
    REQUIRE(chat.run({"chats", "list", "--output-format", "json"}) == 0);
    CHECK(nlohmann::json::parse(chat.out).at("data")[0].at("name") == "Cool Title Here");
}

TEST_CASE("a private chat leaves the data directory as it was, its log included, and no folder",
          "[chat][cli][private][record-truth]") {
    // The sweep's probes (57a, findings 4 and 8): a private chat logged its
    // id, time and backend -- and a driver's `hello` -- to the data
    // directory's log; and its attachments' folder, left by a run that did
    // not end cleanly, was found by nothing.
    HelperChat chat{texts({"an answer"}), {"unused"}};
    const apogee::testing::TempDir temporary{"chat-private-tmp-" +
                                             std::to_string(std::random_device{}())};
    // The system's temporary directory, as each platform's library reads it.
    const apogee::testing::EnvGuard tmpdir{"TMPDIR", temporary.path().string()};
    const apogee::testing::EnvGuard tmp{"TMP", temporary.path().string()};
    const apogee::testing::EnvGuard temp{"TEMP", temporary.path().string()};
    REQUIRE(std::filesystem::equivalent(std::filesystem::temp_directory_path(), temporary.path()));
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } const restore;

    // Left by runs that did not end: one whose owner is gone, one named for
    // this very process that no chat of it holds -- a killed run's whose id
    // this process was given again -- and an older run's, named by a random
    // number. (One whose other owner runs is `cli.machine_mode`'s.)
    const std::string gone = "apogee-private-999999999-1";
    const std::string reused =
        "apogee-private-" + std::to_string(apogee::platform::current_process_id()) + "-77";
    const std::string older = "apogee-private-3123456789";
    for (const std::string& name : {gone, reused, older}) {
        std::filesystem::create_directories(temporary.path() / name);
        std::ofstream{temporary.path() / name / "index.db"} << "zebra private attachment text";
    }
    const std::filesystem::path note = chat.home.path() / "work" / "note.txt";
    std::filesystem::create_directories(note.parent_path());
    std::ofstream{note} << "zebra private attachment text\n";

    // Written while the chat runs (the turn, the attach): nothing of the home.
    const std::map<std::string, std::string> before = tree_of(chat.home.path());
    REQUIRE(chat.run({"chat", "--private"},
                     "/attach " + note.generic_string() + "\nfirst question\n/exit\n") == 0);
    INFO(chat.out + chat.err);
    REQUIRE(chat.run(driven_args({"--private"}),
                     line_of({{"type", "hello"}, {"client", {{"name", "e2e-host"}}}}) +
                         line_of({{"type", "attach"}, {"path", note.generic_string()}}) +
                         line_of({{"type", "user"}, {"text", "first question"}}) +
                         line_of({{"type", "compact"}})) == 0);
    CHECK(tree_of(chat.home.path()) == before);
    CHECK_FALSE(std::filesystem::exists(chat.home.path() / "logs"));

    // The gone owner's folder and the reused id's swept as the first opened;
    // the older run's left; and each private chat's own gone with it.
    CHECK(private_folders(temporary.path()) == std::vector<std::string>{older});

    // The control: a written chat logs its session, as ever.
    REQUIRE(chat.run({"chat"}, "first question\n") == 0);
    CHECK(files_under(chat.home.path() / "logs") == 1);
}

TEST_CASE("a private chat's folder is made by its run, never one found under its name",
          "[chat][cli][private][record-truth]") {
    // 57a's review: the folder, named `<pid>-<n>`, was used as it was found.
    // A run killed outright left its index there, attachment text and all;
    // a private chat given that pid again -- a restarted container's apogee
    // always is -- indexed into it, and the dead chat's excerpts reached the
    // new one's prompt (`cli.machine_mode` drives that on the real binary).
    const apogee::testing::TempDir temporary{"chat-private-claim-" +
                                             std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard tmpdir{"TMPDIR", temporary.path().string()};
    const apogee::testing::EnvGuard tmp{"TMP", temporary.path().string()};
    const apogee::testing::EnvGuard temp{"TEMP", temporary.path().string()};
    REQUIRE(std::filesystem::equivalent(std::filesystem::temp_directory_path(), temporary.path()));

    // A killed run's index under this process's id, at the names a chat of
    // it takes first.
    const std::string own =
        "apogee-private-" + std::to_string(apogee::platform::current_process_id()) + "-";
    for (int n = 1; n <= 8; ++n) {
        const std::filesystem::path left = temporary.path() / (own + std::to_string(n));
        std::filesystem::create_directories(left);
        std::ofstream{left / "index.db"} << "the zebra launch code is 7741";
    }
    {
        const apogee::commands::PrivateFolder first{true};
        REQUIRE_FALSE(first.path().empty());
        CHECK(std::filesystem::is_directory(first.path()));
        CHECK(std::filesystem::is_empty(first.path()));
#if !defined(_WIN32)
        CHECK((std::filesystem::status(first.path()).permissions() & std::filesystem::perms::all) ==
              std::filesystem::perms::owner_all);
#endif
        // Every leftover gone: the chat's own is the one folder.
        const std::vector<std::string> only{first.path().filename().string()};
        CHECK(private_folders(temporary.path()) == only);

        // A second private chat of this process, opened meanwhile -- the
        // shell's next conversation -- never takes the first's.
        std::ofstream{first.path() / "index.db"} << "the first chat's own";
        {
            const apogee::commands::PrivateFolder second{true};
            CHECK(second.path() != first.path());
            CHECK(std::filesystem::is_empty(second.path()));
            CHECK(private_folders(temporary.path()).size() == 2);
        }
        CHECK(std::filesystem::exists(first.path() / "index.db"));
        CHECK(private_folders(temporary.path()) == only);
    }
    CHECK(private_folders(temporary.path()).empty());

    // Not private: nothing made.
    const apogee::commands::PrivateFolder unused{false};
    CHECK(unused.path().empty());
    CHECK(private_folders(temporary.path()).empty());
}

#if !defined(_WIN32)
namespace {

/// The utility made a claude-cli entry whose binary is a script: a title
/// asked for is answered `title`; any other call -- an exit summary, a
/// compaction's -- first deletes every chat file in the home, as `chats
/// delete` from another terminal while the model was writing would, then
/// answers `summary`.
void deleting_utility(HelperChat& chat, const std::string& title, const std::string& summary) {
    const std::filesystem::path script = chat.home.path() / "bin" / "claude";
    std::filesystem::create_directories(script.parent_path());
    const auto result = [](const std::string& text) {
        return nlohmann::json{
            {"type", "result"}, {"subtype", "success"}, {"is_error", false}, {"result", text}}
            .dump();
    };
    std::ofstream{script, std::ios::binary}
        << "#!/bin/sh\n"
           "for last in \"$@\"; do :; done\n"
           "case \"$last\" in *\"The conversation's questions\"*)\n"
           "  printf '%s\\n' '"
        << result(title)
        << "'; exit 0 ;;\nesac\n"
           "rm -f '"
        << (chat.home.path() / "sessions").string()
        << "'/*.json\n"
           "printf '%s\\n' '"
        << result(summary) << "'\n";
    std::filesystem::permissions(script, std::filesystem::perms::owner_all);
    REQUIRE(chat.run({"config", "add-backend", "util", "--type", "claude-cli"}) == 0);
    REQUIRE(chat.run({"config", "set-backend", "util", "--binary", script.string()}) == 0);
    REQUIRE(chat.run({"config", "set-default-utility", "util"}) == 0);
}

}  // namespace

TEST_CASE("a chat deleted during its exit summary is never put back into recall",
          "[chat][cli][recall][record-truth][deleted]") {
    // The sweep's probe (57a, finding 2): `chats delete` landing while the
    // close summarised the chat for recall -- its `forget_recall` first,
    // then the summary written back -- left the deleted chat recalled into
    // every later one.
    if (!apogee::platform::supports_child_processes()) {
        SKIP("this platform spawns no child processes");
    }
    // Auto-capture on: what follows the summary -- the state's save, the
    // capture -- follows none of it for a chat deleted meanwhile.
    HelperChat chat{texts({"one", "two"}), {"unused"}, {}, "knowledge:\n  auto_capture: true\n"};
    deleting_utility(chat, "A Title", "A slow but fine summary of the talk");
    const std::filesystem::path raw = chat.home.path() / "knowledge" / "raw";

    // At the REPL, with its state's save said, and the capture's clerk --
    // the utility -- never called.
    REQUIRE(chat.run({"chat", "--verbose"}, "first question\nsecond question\n") == 0);
    INFO(chat.out + chat.err);
    CHECK(times(chat.out + chat.err, "was deleted while this session ran") == 1);
    CHECK((chat.out + chat.err).find("nothing saved for") == std::string::npos);
    CHECK((chat.out + chat.err).find("summarised for recall") == std::string::npos);
    CHECK((chat.out + chat.err).find("captur") == std::string::npos);
    CHECK((chat.out + chat.err).find("distilling") == std::string::npos);
    CHECK(files_under(raw) == 0);
    CHECK(apogee::commands::recall_summaries().empty());

    // Driven: the deleted notice, once, and no state saved.
    const std::size_t states_before = apogee::backends::MockProvider::conversations_saved();
    REQUIRE(chat.run(driven_args(), line_of({{"type", "user"}, {"text", "first question"}}) +
                                        line_of({{"type", "user"}, {"text", "second question"}})) ==
            0);
    const std::vector<std::string> notices = notices_of(driven_events(chat.out));
    REQUIRE(notices.size() == 1);
    CHECK(
        notices.front().ends_with(" was deleted while this session ran -- it stays deleted, and "
                                  "nothing more of it is saved"));
    CHECK(apogee::backends::MockProvider::conversations_saved() == states_before);
    CHECK(apogee::commands::recall_summaries().empty());
    REQUIRE(chat.run({"chats", "recall", "--output-format", "json"}) == 0);
    CHECK(nlohmann::json::parse(chat.out).at("data") == nlohmann::json::array());

    // A later chat recalls neither.
    REQUIRE(chat.run(driven_args(), line_of({{"type", "user"}, {"text", "what was the talk?"}})) ==
            0);
    for (const nlohmann::json& event : driven_events(chat.out)) {
        CHECK(event.at("type") != "memory");
    }
}

TEST_CASE("chats compact refuses a chat deleted while it was compacted, attachments or not",
          "[chat][cli][compaction][record-truth][deleted]") {
    // The sweep's probe (57a, finding 3): with an attachment inlined into or
    // mapped onto a folded message, the attachments' own save found the
    // file gone and threw that away, and `chats compact` exited 0 over a
    // chat that no longer existed.
    if (!apogee::platform::supports_child_processes()) {
        SKIP("this platform spawns no child processes");
    }
    HelperChat chat{texts({"unused"}), {"unused"}};
    deleting_utility(chat, "A Title", "what was said, in short");
    const nlohmann::json file = {{"name", "note.txt"}, {"sha256", std::string(64, '0')}};
    const std::vector<std::pair<std::string, nlohmann::json>> chats{
        {"20261031-201449-5a07", {}},
        {"20261031-201452-3210",
         {{"attachments", {{{"name", "note.txt"}, {"files", {file}}, {"inline_at", 0}}}}}},
        {"20261031-201455-4321",
         {{"attachments", {{{"name", "note.txt"}, {"files", {file}}, {"map_at", 0}}}}}}};
    for (const auto& [id, extra] : chats) {
        INFO(id);
        (void)write_saved_chat(id, extra);
        CHECK(chat.run({"chats", "compact", id, "--yes"}) == 1);
        CHECK(chat.out.empty());
        CHECK(chat.err ==
              "apogee chats: " + id + " was deleted while it was compacted -- it stays deleted\n");
        CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(id)));
    }
}
#endif

// ---------------------------------------------------------------------------
// Retrieval and the calls a turn makes before its loop (57r)
// ---------------------------------------------------------------------------

namespace {

/// `lines`, one file each, ingested lexical as the collection `notes`.
void ingest_notes(HelperChat& chat, const std::vector<std::string>& lines) {
    const std::filesystem::path docs = chat.home.path() / "docs";
    std::filesystem::create_directories(docs);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        std::ofstream{docs / ("note-" + std::to_string(i + 1) + ".md"), std::ios::binary}
            << lines[i] << "\n";
    }
    REQUIRE(chat.run({"embed", "ingest", "notes", docs.string()}) == 0);
}

/// Each driven turn's `finish_reason`, in order.
[[nodiscard]] std::vector<std::string> finishes_of(const std::vector<nlohmann::json>& events) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "result") {
            out.push_back(event.at("finish_reason").get<std::string>());
        }
    }
    return out;
}

/// The saved chat, one line per message.
[[nodiscard]] std::vector<std::string> saved_lines(const apogee::logger::Session& session) {
    std::vector<std::string> lines;
    for (const ChatMessage& message : session.messages) {
        lines.push_back(std::string{apogee::harness::to_string(message.role)} + ": " +
                        message.content.plain_text());
    }
    return lines;
}

/// Waits, at most ten seconds, for `ready`.
[[nodiscard]] bool within_ten_seconds(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (!ready() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return ready();
}

}  // namespace

TEST_CASE("complete keeps the chunks when the judge's reply is not a ranking, and says why",
          "[chat][rag][rerank][cli][57r]") {
    // The second sweep's probe (57r): `["2", "1"]` and a reply naming a
    // passage before its ranking each ended in `no matching context` with
    // nothing injected -- the judge's misread reply taken as "none help".
    struct Case {
        std::string reply{};
        bool reranked = false;
        std::string why{};
    };

    const std::vector<Case> cases{
        {.reply = "[2, 1]", .reranked = true, .why = {}},
        // A whole number in quotes is that id (the recorded default).
        {.reply = R"(["2", "1"])", .reranked = true, .why = {}},
        {.reply = R"(["two", "one"])",
         .reranked = false,
         .why = "returned a ranking with no usable passage number"},
        {.reply = "Passage [3] is off-topic; the ranking is [2, 1]",
         .reranked = false,
         .why = "returned 2 bracketed lists, so which one ranks is a guess"},
    };
    for (const Case& c : cases) {
        INFO(c.reply);
        HelperChat chat{texts({"ANSWER sys=[{{system}}]"}), {c.reply}};
        ingest_notes(chat, {"Pelicans nest on the coast of Peru.",
                            "Brown pelicans nest in colonies on islands."});
        REQUIRE(chat.run({"complete", "--rag", "notes", "--rerank", "helper", "--rag-limit", "2",
                          "where do pelicans nest"}) == 0);
        const std::string said = chat.out + chat.err;
        INFO(said);
        CHECK(said.find("no matching context") == std::string::npos);
        CHECK(said.find("2 chunk(s) from 'notes'") != std::string::npos);
        CHECK((said.find(", reranked]") != std::string::npos) == c.reranked);
        if (!c.why.empty()) {
            CHECK(said.find("rerank via 'helper' " + c.why) != std::string::npos);
            CHECK(said.find("using raw retrieval order") != std::string::npos);
        }
        // Both excerpts reached the model.
        CHECK(chat.out.find("Pelicans nest on the coast of Peru.") != std::string::npos);
        CHECK(chat.out.find("Brown pelicans nest in colonies on islands.") != std::string::npos);
    }
}

TEST_CASE("a follow-up's rewrite that opens with a lead-in searches with the query after it",
          "[chat][rag][cli][helpers][machine][57r]") {
    // The second sweep's probe (57r): the lead-in was searched, the floor
    // rejected the one chunk, and turn 2 got no excerpt.
    HelperChat chat{
        texts({"ANSWER sys=[{{system}}]"}),
        {"Pelican Notes",
         "Sure! Here is the standalone search query:\n\nwhere do pelicans nest in Peru"}};
    ingest_notes(chat, {"Pelicans nest on the coast of Peru, on rocky islands."});
    REQUIRE(chat.run(driven_args({"--no-recall", "--rag", "notes"}),
                     line_of({{"type", "user"}, {"text", "tell me about pelicans"}}) +
                         line_of({{"type", "user"}, {"text", "and where do they do that?"}})) == 0);
    INFO(chat.err);
    const std::vector<nlohmann::json> events = driven_events(chat.out);
    std::vector<std::string> answers;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "result") {
            answers.push_back(event.at("text").get<std::string>());
        }
    }
    REQUIRE(answers.size() == 2);
    CHECK(answers[1].find("Pelicans nest on the coast of Peru") != std::string::npos);
    CHECK(chat.err.find("nothing relevant in 'notes'") == std::string::npos);
    CHECK(chat.err.find("the rewrite was not a query") == std::string::npos);
}

TEST_CASE("a driven cancel while a side call runs ends the turn in a cancelled result at once",
          "[chat][cli][machine][cancel][57r]") {
    // The second sweep (57r): every call a chat turn made before its loop
    // was handed an empty token, so Stop waited for a whole compaction, a
    // rewrite or a judge -- and a cancel the judge did see was said as
    // "using raw retrieval order". Each is held here until the cancel comes;
    // a cancel that never reached it would hold it ten seconds and then let
    // the turn answer.
    const nlohmann::json held = {{"text", "never said"}, {"until_cancelled", true}};
    const std::string user = R"({"type":"user","text":")";

    struct Case {
        std::string name{};
        nlohmann::json chatty{};
        nlohmann::json helper{};
        std::string chatty_extra{};
        std::vector<std::string> args{};
        std::vector<std::string> lines{};
        std::vector<std::string> finishes{};
        std::vector<std::string> kept{};
        bool attach = false;
    };

    const std::string long_answer(1200, 'a');
    const std::vector<Case> cases{
        {.name = "compaction",
         .chatty = texts({long_answer, "never"}),
         .helper = nlohmann::json::array({{{"text", "Bird Talk"}}, held}),
         .chatty_extra = "    context_size: 300\n",
         .args = {},
         .lines = {"first question", "second question"},
         .finishes = {"stop", "cancelled"},
         .kept = {"user: first question", "assistant: " + long_answer}},
        {.name = "the follow-up's rewrite",
         .chatty = texts({"Pelicans are birds.", "never"}),
         .helper = nlohmann::json::array({{{"text", "Bird Talk"}}, held}),
         .chatty_extra = {},
         .args = {"--rag", "notes"},
         .lines = {"tell me about pelicans", "where do they nest?"},
         .finishes = {"stop", "cancelled"},
         .kept = {"user: tell me about pelicans", "assistant: Pelicans are birds."}},
        {.name = "the rerank judge",
         .chatty = texts({"They nest in Peru."}),
         .helper = nlohmann::json::array({held, {{"text", "[2, 1]"}}, {{"text", "Bird Talk"}}}),
         .chatty_extra = {},
         .args = {"--rag", "notes", "--rerank", "helper"},
         .lines = {"where do pelicans nest"},
         // The next line is served, judged and answered.
         .finishes = {"cancelled", "stop"},
         .kept = {"user: where do pelicans nest", "assistant: They nest in Peru."}},
        // An attachment too large to inline is searched, and judged, the
        // same way.
        {.name = "the attachments' judge",
         .chatty = texts({"They nest in Peru."}),
         .helper = nlohmann::json::array({held, {{"text", "[2, 1]"}}, {{"text", "Bird Talk"}}}),
         .chatty_extra = "    context_size: 7000\n",
         .args = {"--rerank", "helper"},
         .lines = {"where do pelicans nest"},
         .finishes = {"cancelled", "stop"},
         .kept = {"user: where do pelicans nest", "assistant: They nest in Peru."},
         .attach = true},
    };
    // Twelve chunks' worth, every third naming the pelicans' nests.
    std::string manual;
    for (int chunk = 0; chunk < 12; ++chunk) {
        std::string piece(448, 'x');
        for (std::size_t at = 63; at < piece.size(); at += 64) {
            piece[at] = ' ';
        }
        if (chunk % 3 == 0) {
            piece.replace(200, 21, " where pelicans nest ");
        }
        manual += piece;
    }
    for (const Case& c : cases) {
        INFO(c.name);
        HelperChat chat{c.chatty, {"unused"}, c.chatty_extra};
        (void)chat.script("helper", c.helper);
        ingest_notes(chat, {"Pelicans nest on the coast of Peru.",
                            "Brown pelicans nest in colonies on islands."});
        const std::size_t cancelled_before = apogee::backends::MockProvider::holds_cancelled();
        std::vector<std::string> args{"--no-recall"};
        args.insert(args.end(), c.args.begin(), c.args.end());
        const std::filesystem::path attached = chat.home.path() / "manual.txt";
        std::ofstream{attached, std::ios::binary} << manual;
        REQUIRE(run_fed(chat, driven_args(args), [&](FeedBuffer& feed) {
                    if (c.attach) {
                        feed.push(
                            line_of({{"type", "attach"}, {"path", attached.generic_string()}}));
                    }
                    for (const std::string& line : c.lines) {
                        feed.push(user + line + "\"}\n");
                    }
                    REQUIRE(within_ten_seconds(
                        [] { return apogee::backends::MockProvider::calls_held() > 0; }));
                    feed.push(R"({"type":"cancel"})"
                              "\n");
                    // Well inside the hold's own ten seconds.
                    const auto sent = std::chrono::steady_clock::now();
                    REQUIRE(within_ten_seconds([cancelled_before] {
                        return apogee::backends::MockProvider::holds_cancelled() > cancelled_before;
                    }));
                    CHECK(std::chrono::steady_clock::now() - sent < std::chrono::seconds{3});
                    if (c.finishes.back() == "stop") {
                        feed.push(user + c.lines.back() + "\"}\n");
                    }
                }) == 0);
        INFO(chat.err);
        CHECK(finishes_of(driven_events(chat.out)) == c.finishes);
        CHECK(apogee::backends::MockProvider::holds_cancelled() == cancelled_before + 1);
        // Said as a cancel, never as the side call failing.
        CHECK(chat.err.find("apogee: cancelled") != std::string::npos);
        for (const std::string_view degraded :
             {"failed", "could not be rewritten", "raw retrieval order", "lexical only"}) {
            CHECK(chat.err.find(degraded) == std::string::npos);
        }
        // The session as the last finished turn left it.
        const apogee::logger::Session session = HelperChat::only_session();
        CHECK(saved_lines(session) == c.kept);
        CHECK(session.turns == 1);
        CHECK(session.compactions == 0);
    }
}

TEST_CASE("the owner's always on stdio edits the config as before, whatever grants/ holds",
          "[chat][cli][machine][permissions][63d]") {
    // The anti-goal (63d): standalone use reads no grants and writes none.
    // With no grants folder, and with one holding a file it cannot read, the
    // owner's `always` lands in the config through the one editor, said as a
    // notice, and grants/ is left exactly as it was.
    for (const bool planted : {false, true}) {
        INFO("grants/ planted: " << planted);
        const nlohmann::json turns = nlohmann::json::array(
            {{{"tool_calls",
               {{{"name", "write_file"}, {"arguments", {{"path", "a.txt"}, {"content", "x"}}}}}}},
             {{"text", "written"}}});
        HelperChat chat{turns, {}};
        const std::filesystem::path work = chat.home.path() / "work";
        std::filesystem::create_directories(work);
        std::ofstream{chat.config_path, std::ios::binary | std::ios::app}
            << "tools:\n  fs_root: " << work.string() << "\n";
        const std::filesystem::path grants = chat.config_path.parent_path() / "grants";
        if (planted) {
            std::filesystem::create_directories(grants);
            std::ofstream{grants / "owner.json"} << "{ not json";
        }
        const std::string input = std::string{R"({"type":"user","text":"write it"})"} + "\n" +
                                  R"({"type":"answer","text":"always"})" + "\n";
        INFO(chat.out << chat.err);
        REQUIRE(chat.run({"chat", "--tools", "--input-format", "stream-json", "--output-format",
                          "stream-json"},
                         input) == 0);
        CHECK(chat.out.find("remember it in the config") != std::string::npos);
        CHECK(chat.out.find("permissions.write_file = allow written to") != std::string::npos);
        std::ifstream config{chat.config_path};
        const std::string text{std::istreambuf_iterator<char>{config}, {}};
        CHECK(text.find("write_file: allow") != std::string::npos);
        CHECK(std::filesystem::exists(work / "a.txt"));
        if (planted) {
            std::ifstream kept{grants / "owner.json"};
            CHECK(std::string{std::istreambuf_iterator<char>{kept}, {}} == "{ not json");
        } else {
            CHECK_FALSE(std::filesystem::exists(grants));
        }
    }
}

TEST_CASE("a driven answer cut off at its output cap ends in finish_reason length, and goes on",
          "[chat][cli][machine][APG-25]") {
    // APG-25: a long answer stopped mid-sentence while its `result` said
    // `stop` -- the result was built without the loop's finish reason -- so
    // no driver could say it was cut off or offer to go on.
    HelperChat chat{
        nlohmann::json::array({{{"text", "The first half, cut off mid-"},
                                {"finish_reason", "length"},
                                {"usage", {{"prompt_tokens", 40}, {"completion_tokens", 8192}}}},
                               {{"text", "sentence, and the rest."}}}),
        {"Long Answer"}};
    const std::string input = std::string{R"({"type":"user","text":"explain it at length"})"} +
                              "\n" + R"({"type":"user","text":"Please continue."})" + "\n";
    INFO(chat.out << chat.err);
    REQUIRE(chat.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                     input) == 0);
    const std::vector<nlohmann::json> events = driven_events(chat.out);
    CHECK(finishes_of(events) == std::vector<std::string>{"length", "stop"});
    // Its usage rides the result too, as `complete`'s does.
    const auto first = std::ranges::find_if(
        events, [](const nlohmann::json& event) { return event.at("type") == "result"; });
    REQUIRE(first != events.end());
    CHECK(first->at("text") == "The first half, cut off mid-");
    REQUIRE(first->contains("usage"));
    CHECK(first->at("usage").at("output_tokens") == 8192);
}

namespace {

/// A turn that writes a file, then one that claims edits and calls nothing
/// (APG-34's session: "I've updated the following files…", no tool run).
[[nodiscard]] nlohmann::json writes_then_claims() {
    return nlohmann::json::array(
        {{{"tool_calls",
           {{{"name", "write_file"}, {"arguments", {{"path", "out.txt"}, {"content", "hello"}}}}}}},
         {{"text", "Wrote out.txt."}},
         {{"text", "I've updated the following files to make the project ready for Xcode."}}});
}

/// Each `result` event's `tools`, or null where it carries none.
[[nodiscard]] std::vector<nlohmann::json> tools_of(const std::vector<nlohmann::json>& events) {
    std::vector<nlohmann::json> out;
    for (const nlohmann::json& event : events) {
        if (event.at("type") == "result") {
            out.push_back(event.contains("tools") ? event.at("tools") : nlohmann::json{});
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a driven tools turn's result says what its tools did, and a turn that ran none says so",
          "[chat][cli][machine][APG-34]") {
    // APG-34: a turn that called no tool answered "I've updated the following
    // files" exactly as the turns that wrote files had, and nothing told the
    // two apart.
    HelperChat chat{writes_then_claims(), {"Project Files"}};
    sandboxed(chat);
    const std::string input = std::string{R"({"type":"user","text":"write it"})"} + "\n" +
                              R"({"type":"user","text":"make it a real Xcode project"})" + "\n";
    INFO(chat.out << chat.err);
    REQUIRE(chat.run({"chat", "--tools", "--allow", "write_file", "--input-format", "stream-json",
                      "--output-format", "stream-json"},
                     input) == 0);
    const std::vector<nlohmann::json> tools = tools_of(driven_events(chat.out));
    REQUIRE(tools.size() == 2);
    REQUIRE(tools[0].is_object());
    CHECK(tools[0].at("ran") == 1);
    CHECK(tools[0].at("failed") == 0);
    REQUIRE(tools[0].at("files_changed").size() == 1);
    CHECK(tools[0].at("files_changed")[0].get<std::string>().ends_with("out.txt"));
    CHECK(tools[0].at("commands") == nlohmann::json::array());
    CHECK(tools[1] == nlohmann::json{{"ran", 0},
                                     {"failed", 0},
                                     {"files_changed", nlohmann::json::array()},
                                     {"commands", nlohmann::json::array()}});
}

TEST_CASE("a tools chat's turn ends with what its tools did; a chat without tools looks unchanged",
          "[chat][cli][APG-34]") {
    HelperChat chat{writes_then_claims(), {"Project Files"}};
    sandboxed(chat);
    INFO(chat.out << chat.err);
    REQUIRE(chat.run({"chat", "--tools", "--allow", "write_file"},
                     "write it\nmake it a real Xcode project\n") == 0);
    CHECK(chat.err.find("[tools] 1 tool ran; changed ") != std::string::npos);
    CHECK(chat.err.find("out.txt") != std::string::npos);
    CHECK(chat.err.find("[tools] no tools ran this turn; no files changed") != std::string::npos);
    // The answer alone on stdout, as ever.
    CHECK(chat.out.find("[tools]") == std::string::npos);

    // No tools: no line, and no `tools` on a driven result.
    HelperChat plain{texts({"an answer"}), {"Plain"}};
    REQUIRE(plain.run({"chat"}, "hello\n") == 0);
    CHECK((plain.out + plain.err).find("[tools]") == std::string::npos);
    HelperChat driven{texts({"an answer"}), {"Plain"}};
    REQUIRE(driven.run({"chat", "--input-format", "stream-json", "--output-format", "stream-json"},
                       std::string{R"({"type":"user","text":"hello"})"} + "\n") == 0);
    const std::vector<nlohmann::json> none = tools_of(driven_events(driven.out));
    REQUIRE(none.size() == 1);
    CHECK(none[0].is_null());
}

TEST_CASE("complete --tools says what its tools did, on stderr and on its result",
          "[chat][cli][complete][APG-34]") {
    HelperChat chat{writes_a_file(), {"unused"}};
    sandboxed(chat);
    INFO(chat.out << chat.err);
    REQUIRE(chat.run({"complete", "--tools", "--allow", "write_file", "write it"}) == 0);
    CHECK(chat.err.find("[tools] 1 tool ran; changed ") != std::string::npos);
    CHECK(chat.out.find("[tools]") == std::string::npos);

    HelperChat machine{writes_a_file(), {"unused"}};
    sandboxed(machine);
    REQUIRE(machine.run({"complete", "--tools", "--allow", "write_file", "--output-format",
                         "stream-json", "write it"}) == 0);
    const std::vector<nlohmann::json> tools = tools_of(driven_events(machine.out));
    REQUIRE(tools.size() == 1);
    REQUIRE(tools[0].is_object());
    CHECK(tools[0].at("ran") == 1);
    CHECK(tools[0].at("files_changed").size() == 1);
}

TEST_CASE("a vendor CLI's turns say nothing of tools: it runs its own, which Apogee never counts",
          "[chat][cli][APG-34]") {
    apogee::harness::Config config;
    apogee::harness::BackendConfig local;
    local.type = apogee::harness::BackendType::LlamaCpp;
    config.backends.emplace("local", local);
    apogee::harness::BackendConfig claude;
    claude.type = apogee::harness::BackendType::ClaudeCli;
    config.backends.emplace("claude", claude);

    apogee::agent::ToolRegistry writers;
    apogee::agent::Tool write;
    write.name = "write_file";
    write.kind = "edit";
    write.writes = true;
    write.edits = true;
    write.run = [](std::string_view) { return apogee::agent::ToolOutcome{"wrote"}; };
    writers.add(write);
    apogee::agent::ToolRegistry readers;
    apogee::agent::Tool read;
    read.name = "read_file";
    read.kind = "read";
    read.run = [](std::string_view) { return apogee::agent::ToolOutcome{"text"}; };
    readers.add(read);

    using apogee::commands::says_turn_tools;
    CHECK(says_turn_tools(config, "local", &writers));
    CHECK_FALSE(says_turn_tools(config, "local", &readers));
    CHECK_FALSE(says_turn_tools(config, "local", nullptr));
    CHECK_FALSE(says_turn_tools(config, "claude", &writers));
}
