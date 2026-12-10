#include "logger/session.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "contracts/config_edit.h"
#include "contracts/paths.h"
#include "contracts/types.h"
#include "support/env_guard.h"

using apogee::harness::ChatMessage;
using apogee::harness::Role;
using apogee::harness::ToolCall;
using apogee::harness::ToolResult;
using apogee::logger::deserialize;
using apogee::logger::KnownDependencies;
using apogee::logger::Session;
using apogee::logger::WarningKind;
using apogee::testing::EnvGuard;
using apogee::testing::TempDir;

namespace {

Session sample() {
    Session session;
    session.chat_id = "20260826-120000-abcd";
    session.backend = "claude";
    session.started_at = "2026-08-26T12:00:00Z";
    session.updated_at = "2026-08-26T12:05:00Z";
    session.turns = 2;
    session.params.temperature = 0.4;
    session.params.max_tokens = 512;
    session.messages = {ChatMessage::user("hello"), ChatMessage::assistant("hi there")};
    return session;
}

}  // namespace

TEST_CASE("a session round-trips through serialize/deserialize", "[chat][session]") {
    const Session original = sample();
    const auto loaded = deserialize(apogee::logger::serialize(original), {});

    CHECK(loaded.session.chat_id == original.chat_id);
    CHECK(loaded.session.backend == original.backend);
    CHECK(loaded.session.turns == original.turns);
    CHECK(loaded.session.params.temperature == 0.4);
    CHECK(loaded.session.params.max_tokens == 512);
    REQUIRE(loaded.session.messages.size() == 2);
    CHECK(loaded.session.messages[0].content.plain_text() == "hello");
    CHECK(loaded.session.messages[1].role == Role::Assistant);
    CHECK(loaded.warnings.empty());
}

TEST_CASE("a session's thinking setting is saved and read back", "[chat][session][thinking]") {
    // 26i: a resumed chat thinks as it did, whether `/think` changed it or
    // `--think` began it.
    Session session = sample();
    session.params.thinking = apogee::harness::ThinkingMode::Off;
    session.params.thinking_budget = 256;
    const std::string text = apogee::logger::serialize(session);
    const auto loaded = deserialize(text, {});
    CHECK(loaded.session.params.thinking == apogee::harness::ThinkingMode::Off);
    CHECK(loaded.session.params.thinking_budget == 256);
    // The setting, never the reasoning: the file still says no "thinking".
    CHECK(text.find("thinking") == std::string::npos);
    // An older file has none, and gets the backend's.
    CHECK_FALSE(deserialize(apogee::logger::serialize(sample()), {}).session.params.thinking);
    // A mode this build does not know reads as unset, not as a failure.
    auto json = nlohmann::json::parse(text);
    json["params"]["think"] = "sometimes";
    CHECK_FALSE(deserialize(json.dump(), {}).session.params.thinking);
}

TEST_CASE("a private chat stays private when saved and read back", "[chat][session][recall]") {
    Session session = sample();
    CHECK(nlohmann::json::parse(apogee::logger::serialize(session)).contains("private") == false);
    session.private_chat = true;
    const auto loaded = deserialize(apogee::logger::serialize(session), {});
    CHECK(loaded.session.private_chat);
    CHECK_FALSE(deserialize(apogee::logger::serialize(sample()), {}).session.private_chat);
}

TEST_CASE("every written session carries the current schema version", "[chat][session]") {
    const auto json = nlohmann::json::parse(apogee::logger::serialize(sample()));
    CHECK(json.at("schema_version") == apogee::logger::kCurrentSchemaVersion);
}

TEST_CASE("a legacy session resumes best-effort with a warning", "[chat][session][resume]") {
    // Refusing would make a schema bump destroy conversations. It resumes, and
    // says so.
    constexpr std::string_view legacy = R"({
        "chat_id": "old-chat",
        "backend": "claude",
        "messages": [{"role":"user","content":"from before"}]
    })";

    const auto loaded = deserialize(legacy, {});

    CHECK(loaded.session.chat_id == "old-chat");
    CHECK(loaded.session.schema_version == 0);
    REQUIRE(loaded.session.messages.size() == 1);
    REQUIRE(loaded.warnings.size() == 1);
    CHECK(loaded.warnings[0].kind == WarningKind::SchemaLegacy);
    CHECK(loaded.warnings[0].message.find("best-effort") != std::string::npos);
}

TEST_CASE("a vanished backend is a warning, not a failure", "[chat][session][resume]") {
    // A conversation that cannot be reopened because one config key moved is
    // worse than one that reopens with a note.
    Session session = sample();
    session.backend = "removed-backend";

    KnownDependencies known;
    known.backends = {"claude", "mock"};

    const auto loaded = deserialize(apogee::logger::serialize(session), known);

    REQUIRE_FALSE(loaded.warnings.empty());
    const auto& warning = loaded.warnings.front();
    CHECK(warning.kind == WarningKind::BackendMissing);
    CHECK(warning.subject == "removed-backend");
    // And the session is intact and usable.
    CHECK(loaded.session.messages.size() == 2);
}

TEST_CASE("an empty known list disables backend checking", "[chat][session][resume]") {
    Session session = sample();
    session.backend = "anything";
    CHECK(deserialize(apogee::logger::serialize(session), {}).warnings.empty());
}

TEST_CASE("a field of the wrong shape is dropped with a warning", "[chat][session][resume]") {
    // Degrade, never fail.
    constexpr std::string_view odd = R"({
        "schema_version": 1, "chat_id": "c", "backend": 42,
        "messages": []
    })";
    const auto loaded = deserialize(odd, {});

    CHECK(loaded.session.chat_id == "c");
    CHECK(loaded.session.backend.empty());
    REQUIRE_FALSE(loaded.warnings.empty());
    CHECK(loaded.warnings[0].kind == WarningKind::FieldDropped);
}

TEST_CASE("one unreadable message does not cost the conversation", "[chat][session][resume]") {
    constexpr std::string_view mixed = R"({
        "schema_version": 1, "chat_id": "c",
        "messages": [
            {"role":"user","content":"kept"},
            {"role":"wizard","content":"bad role"},
            {"role":"assistant","content":"also kept"}
        ]
    })";
    const auto loaded = deserialize(mixed, {});

    REQUIRE(loaded.session.messages.size() == 2);
    CHECK(loaded.session.messages[0].content.plain_text() == "kept");
    CHECK(loaded.session.messages[1].content.plain_text() == "also kept");
    CHECK_FALSE(loaded.warnings.empty());
}

TEST_CASE("unparseable JSON is the one hard failure", "[chat][session]") {
    CHECK_THROWS_AS(deserialize("{not json", {}), std::runtime_error);
}

TEST_CASE("tool calls and results survive a round trip", "[chat][session]") {
    // Needed for a faithful resume: without them the model sees an assistant
    // turn whose tool calls were never answered, which several providers reject.
    Session session = sample();
    ChatMessage assistant = ChatMessage::assistant("");
    assistant.tool_calls = {ToolCall{"c1", "search", R"({"q":"x"})"}};
    session.messages.push_back(assistant);
    session.messages.push_back(
        ChatMessage::from_tool_result(ToolResult{"c1", "search", "3 results", false}));

    const auto loaded = deserialize(apogee::logger::serialize(session), {});

    REQUIRE(loaded.session.messages.size() == 4);
    REQUIRE(loaded.session.messages[2].tool_calls.size() == 1);
    CHECK(loaded.session.messages[2].tool_calls[0].id == "c1");
    CHECK(loaded.session.messages[3].role == Role::Tool);
    CHECK(loaded.session.messages[3].tool_call_id == "c1");
}

TEST_CASE("a persisted session contains no thinking", "[chat][session][cleanliness]") {
    // The cleanliness constraint, locked from this end. It holds because the
    // loop never puts thinking into history in the first place -- this asserts
    // nothing downstream reintroduces it.
    Session session = sample();
    session.messages.push_back(ChatMessage::assistant("the visible answer"));

    const std::string text = apogee::logger::serialize(session);
    CHECK(text.find("thinking") == std::string::npos);
    CHECK(text.find("reasoning") == std::string::npos);
    CHECK(text.find("the visible answer") != std::string::npos);
}

TEST_CASE("display_name prefers custom name, then title, then id", "[chat][session]") {
    Session session;
    session.chat_id = "the-id";
    CHECK(session.display_name() == "the-id");

    session.title = "A Title";
    CHECK(session.display_name() == "A Title");

    session.custom_name = "My Name";
    CHECK(session.display_name() == "My Name");
}

TEST_CASE("chat ids are unique and sort chronologically", "[chat][session]") {
    const std::string a = apogee::logger::new_chat_id();
    const std::string b = apogee::logger::new_chat_id();
    CHECK(a != b);
    // The date prefix makes a directory listing sort by time.
    CHECK(a.size() > 8);
    CHECK(a.substr(0, 8) == b.substr(0, 8));
}

// ---------------------------------------------------------------------------
// The filesystem paths
// ---------------------------------------------------------------------------

TEST_CASE("save then load round-trips through the filesystem", "[chat][session]") {
    const TempDir dir{"session"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    Session original = sample();
    apogee::logger::save(original);

    const auto loaded = apogee::logger::load(original.chat_id, {});
    CHECK(loaded.session.chat_id == original.chat_id);
    CHECK(loaded.session.messages.size() == 2);
    // save() stamps the write time.
    CHECK_FALSE(loaded.session.updated_at.empty());
}

TEST_CASE("a new chat is written once it has a turn, and a loaded one with none still is",
          "[chat][session][unwritten]") {
    // M28: a session closed before its first turn leaves no file -- whatever
    // it set -- so no empty row joins `chats list`.
    const TempDir dir{"session-unwritten-" + std::to_string(std::random_device{}())};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    Session fresh;
    fresh.chat_id = apogee::logger::new_chat_id();
    fresh.backend = "claude";
    fresh.new_chat = true;
    CHECK(fresh.unwritten());
    apogee::logger::save(fresh);
    fresh.custom_name = "named before asking";
    fresh.params.temperature = 0.3;
    apogee::logger::save(fresh);
    CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(fresh.chat_id)));
    CHECK(apogee::logger::list_sessions().empty());

    // Its first turn writes it, with what was set before.
    fresh.messages = {ChatMessage::user("hello"), ChatMessage::assistant("hi")};
    fresh.turns = 1;
    CHECK_FALSE(fresh.unwritten());
    apogee::logger::save(fresh);
    const auto loaded = apogee::logger::load(fresh.chat_id, {});
    CHECK(loaded.session.custom_name == "named before asking");
    CHECK(loaded.session.params.temperature == 0.3);
    // The mark is this process's: a chat read back is not new.
    CHECK_FALSE(loaded.session.new_chat);

    // A chat already saved with no turn -- an older binary's -- is written as
    // ever: `chats title` still renames it.
    Session empty = sample();
    empty.chat_id = "20260826-120000-0e0e";
    empty.turns = 0;
    empty.messages.clear();
    CHECK_FALSE(empty.unwritten());
    apogee::logger::save(empty);
    CHECK(std::filesystem::exists(apogee::logger::session_path(empty.chat_id)));

    // A private chat is never written, turns or not.
    Session secret = sample();
    secret.chat_id = "20260826-120000-5ec7";
    secret.never_written = true;
    CHECK(secret.unwritten());
    apogee::logger::save(secret);
    CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(secret.chat_id)));
}

TEST_CASE("an ACP host's new chat closed before an answered turn writes nothing, origin or not",
          "[chat][session][unwritten][acp]") {
    // 56c on M28: a session an ACP host opened and closed with nothing
    // answered leaves no file, no row and no title -- its origin and folder
    // ride only the first answered turn's save.
    const TempDir dir{"session-acp-unwritten-" + std::to_string(std::random_device{}())};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    Session hosted;
    hosted.chat_id = apogee::logger::new_chat_id();
    hosted.backend = "claude";
    hosted.new_chat = true;
    hosted.origin = "Xcode";
    hosted.cwd = "/Users/me/Project";
    CHECK(hosted.unwritten());
    CHECK(apogee::logger::save(hosted) == apogee::logger::Saved::Unwritten);
    CHECK_FALSE(std::filesystem::exists(apogee::logger::session_path(hosted.chat_id)));
    CHECK(apogee::logger::list_sessions().empty());

    hosted.messages = {ChatMessage::user("hello"), ChatMessage::assistant("hi")};
    hosted.turns = 1;
    CHECK(apogee::logger::save(hosted) == apogee::logger::Saved::Written);
    const auto loaded = apogee::logger::load(hosted.chat_id, {});
    CHECK(loaded.session.origin == "Xcode");
    CHECK(loaded.session.cwd == "/Users/me/Project");
    REQUIRE(apogee::logger::list_sessions().size() == 1);
    CHECK(apogee::logger::list_sessions().front().origin == "Xcode");
}

TEST_CASE("a session is loadable by its custom name", "[chat][session]") {
    const TempDir dir{"session-name"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    Session session = sample();
    session.custom_name = "my project";
    apogee::logger::save(session);

    CHECK(apogee::logger::load("my project", {}).session.chat_id == session.chat_id);
    CHECK_THROWS_AS(apogee::logger::load("no such chat", {}), std::runtime_error);
}

TEST_CASE("listing is newest first and skips corrupt files", "[chat][session]") {
    // One bad file must not make `apogee chats list` unusable.
    const TempDir dir{"session-list"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    // Written directly rather than through save(), because save() replaces
    // updated_at with timestamp_now() -- and that is whole-second. Two saves
    // in the same second therefore carry IDENTICAL timestamps, the "newest
    // first" comparator sees a tie, and which one lands in front falls out of
    // directory-iteration order. This case had never really tested ordering;
    // it was a coin flip that happened to land right, until linux-arm64 lost
    // the toss on 2026-09-22. Writing the file preserves the intended age.
    Session older = sample();
    older.chat_id = "older";
    older.started_at = "2026-08-01T00:00:00Z";
    older.updated_at = "2026-08-01T00:00:00Z";
    apogee::harness::write_file_atomically(apogee::logger::session_path("older"),
                                           apogee::logger::serialize(older));

    Session newer = sample();
    newer.chat_id = "newer";
    apogee::logger::save(newer);

    apogee::harness::write_file_atomically(apogee::logger::session_path("broken"), "{not json");

    const auto sessions = apogee::logger::list_sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions.front().chat_id == "newer");
    CHECK(apogee::logger::most_recent()->chat_id == "newer");
}

TEST_CASE("sessions saved in the same second list by id, newest started first", "[chat][session]") {
    // save() stamps whole seconds, so a tie is ordinary; it falls to the ids,
    // never to the directory's order, which differs by filesystem. Enough of
    // them, written out of order, that no directory lists them right by luck.
    const TempDir dir{"session-tie"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    std::vector<std::string> ids;
    for (int i = 0; i < 24; ++i) {
        const int minute = (i * 7) % 24;  // every minute once, out of order
        ids.push_back("20261009-09" + std::string{minute < 10 ? "0" : ""} + std::to_string(minute) +
                      "00-" + std::string(4, static_cast<char>('a' + i)));
    }
    for (const std::string& id : ids) {
        Session session = sample();
        session.chat_id = id;
        session.updated_at = "2026-10-12T03:37:36Z";
        apogee::harness::write_file_atomically(apogee::logger::session_path(id),
                                               apogee::logger::serialize(session));
    }
    std::ranges::sort(ids, std::greater<>{});
    std::vector<std::string> listed;
    for (const Session& session : apogee::logger::list_sessions()) {
        listed.push_back(session.chat_id);
    }
    CHECK(listed == ids);
    CHECK(apogee::logger::most_recent()->chat_id == ids.front());
}

TEST_CASE("most_recent is empty when nothing is saved", "[chat][session]") {
    const TempDir dir{"session-empty"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    CHECK(apogee::logger::list_sessions().empty());
    CHECK_FALSE(apogee::logger::most_recent().has_value());
}

TEST_CASE("a partially written session cannot replace a good one", "[chat][session][crash]") {
    // Crash safety: save() goes through temp-file-then-rename, so an
    // interrupted write leaves the previous session intact rather than a
    // truncated file that will not parse.
    const TempDir dir{"session-atomic"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};

    Session session = sample();
    apogee::logger::save(session);

    session.messages.push_back(ChatMessage::user("a later turn"));
    apogee::logger::save(session);

    // No temp files left behind.
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator{apogee::logger::sessions_dir()}) {
        ++files;
        CHECK(entry.path().extension() == ".json");
    }
    CHECK(files == 1);
    CHECK(apogee::logger::load(session.chat_id, {}).session.messages.size() == 3);
}

TEST_CASE("retriever and rerank settings round-trip and default to empty",
          "[logger][session][retrieval]") {
    // The SETTING, never a per-turn resolution: what the user chose is what a
    // resumed session continues with.
    apogee::logger::Session session;
    session.chat_id = "abc";
    session.backend = "mock";
    session.retriever = "lexical";
    session.rerank = "haiku";
    const std::string text = apogee::logger::serialize(session);
    const auto json = nlohmann::json::parse(text);
    CHECK(json.at("retriever") == "lexical");
    CHECK(json.at("rerank") == "haiku");

    const auto loaded = apogee::logger::deserialize(text, {{"mock", "haiku"}});
    CHECK(loaded.session.retriever == "lexical");
    CHECK(loaded.session.rerank == "haiku");
    CHECK(loaded.warnings.empty());

    // Unset settings are omitted, not written as empty strings, so an older
    // reader sees nothing new and a newer one reads auto.
    apogee::logger::Session plain;
    plain.chat_id = "p";
    plain.backend = "mock";
    const std::string plain_text = apogee::logger::serialize(plain);
    CHECK(plain_text.find("retriever") == std::string::npos);
    CHECK(apogee::logger::deserialize(plain_text, {{"mock"}}).session.retriever.empty());
}

TEST_CASE("a rerank judge that has since been deleted is dropped with a warning, never fatal",
          "[logger][session][retrieval]") {
    apogee::logger::Session session;
    session.chat_id = "abc";
    session.backend = "mock";
    session.rerank = "vanished";
    const auto loaded = apogee::logger::deserialize(apogee::logger::serialize(session), {{"mock"}});
    CHECK(loaded.session.rerank.empty());
    REQUIRE(loaded.warnings.size() == 1);
    CHECK(loaded.warnings.front().kind == apogee::logger::WarningKind::RerankBackendMissing);
    CHECK(loaded.warnings.front().message.find("vanished") != std::string::npos);

    // `off` is a setting, not a backend, and is never checked against the list.
    session.rerank = "off";
    CHECK(apogee::logger::deserialize(apogee::logger::serialize(session), {{"mock"}})
              .warnings.empty());
}

TEST_CASE("transcript_text renders the participants' turns and nothing else",
          "[logger][session][transcript]") {
    using apogee::harness::ChatMessage;
    apogee::harness::ToolResult result;
    result.tool_call_id = "c1";
    result.name = "git_diff";
    result.content = "TOOL OUTPUT";
    ChatMessage calls = ChatMessage::assistant("");
    calls.tool_calls.push_back(apogee::harness::ToolCall{"c1", "git_diff", "{}"});
    const std::vector<ChatMessage> messages{
        ChatMessage::system("You are terse."),
        ChatMessage::user("  drop the cancel button?  "),
        calls,
        ChatMessage::from_tool_result(result),
        ChatMessage::assistant("yes -- testers mistook it for back\n"),
        ChatMessage::user("   "),
    };
    const std::string text = apogee::logger::transcript_text(messages);
    CHECK(text == "User: drop the cancel button?\n\nAssistant: yes -- testers mistook it for back");
    CHECK(text.find("terse") == std::string::npos);
    CHECK(text.find("TOOL OUTPUT") == std::string::npos);
    CHECK(apogee::logger::transcript_text({}).empty());
    CHECK(apogee::logger::transcript_text({ChatMessage::system("only")}).empty());
}

TEST_CASE("attachments round-trip by reference, and an older file has none",
          "[chat][session][attachments]") {
    Session session;
    session.chat_id = "c";
    session.backend = "mock";
    session.attachments = {apogee::logger::Attachment{.name = "src",
                                                      .files = {{.name = "src/a.cpp",
                                                                 .path = "/work/src/a.cpp",
                                                                 .sha256 = "ab12",
                                                                 .reader = "text",
                                                                 .bytes = 42}},
                                                      .inline_at = 3,
                                                      .map_at = 3,
                                                      .graph = {},
                                                      .unread_images = {"src/icon.png"}},
                           apogee::logger::Attachment{.name = "report.pdf",
                                                      .files = {{.name = "report.pdf",
                                                                 .path = "/work/report.pdf",
                                                                 .sha256 = "cd34",
                                                                 .reader = "pdftotext",
                                                                 .bytes = 9000}},
                                                      .inline_at = {},
                                                      .map_at = {},
                                                      .graph = {}}};
    const Session back = deserialize(apogee::logger::serialize(session), {}).session;
    REQUIRE(back.attachments.size() == 2);
    CHECK(back.attachments[0].name == "src");
    CHECK(back.attachments[0].inline_at == std::optional<std::size_t>{3});
    CHECK(back.attachments[0].files[0].sha256 == "ab12");
    CHECK(back.attachments[0].files[0].bytes == 42);
    CHECK(back.attachments[1].files[0].reader == "pdftotext");
    CHECK_FALSE(back.attachments[1].inline_at.has_value());
    // A folder's map card rides by reference too (26q); one file has none.
    CHECK(back.attachments[0].map_at == std::optional<std::size_t>{3});
    // A folder's images listed and not read keep their names (APG-29).
    CHECK(back.attachments[0].unread_images == std::vector<std::string>{"src/icon.png"});
    CHECK(back.attachments[1].unread_images.empty());
    CHECK_FALSE(back.attachments[1].map_at.has_value());
    // By reference: an attachment is these fields, and never its text.
    const nlohmann::json written = nlohmann::json::parse(apogee::logger::serialize(session));
    std::vector<std::string> keys;
    for (const auto& [key, value] : written["attachments"][0].items()) {
        keys.push_back(key);
    }
    CHECK(keys ==
          std::vector<std::string>{"files", "inline_at", "map_at", "name", "unread_images"});
    keys.clear();
    for (const auto& [key, value] : written["attachments"][0]["files"][0].items()) {
        keys.push_back(key);
    }
    CHECK(keys == std::vector<std::string>{"bytes", "name", "path", "reader", "sha256"});

    const Session older =
        deserialize(R"({"schema_version": 1, "chat_id": "c", "backend": "mock"})", {}).session;
    CHECK(older.attachments.empty());

    const auto bad =
        deserialize(R"({"schema_version": 2, "chat_id": "c", "attachments": [{"name": 7}]})", {});
    CHECK(bad.session.attachments.empty());
    REQUIRE_FALSE(bad.warnings.empty());
    CHECK(bad.warnings.front().kind == WarningKind::FieldDropped);
}

TEST_CASE("an attachment's code graph is kept by its member and its notice, never the graph",
          "[chat][session][attachments][graph]") {
    // 27n: which part of the index's graph is the folder's, and what its line
    // said -- or why there is none -- additive to the schema-2 record.
    Session session;
    session.chat_id = "c";
    session.backend = "mock";
    apogee::logger::Attachment built{
        .name = "src",
        .files = {{.name = "src/a.py",
                   .path = "/work/src/a.py",
                   .sha256 = "ab12",
                   .reader = "text",
                   .bytes = 42}},
        .inline_at = {},
        .map_at = {},
        .graph = apogee::logger::AttachmentGraph{.label = "src",
                                                 .supported = {{"python", 3}, {"cpp", 1}},
                                                 .skipped = {{".md", 2}, {"third_party/", 9}},
                                                 .absent = {}}};
    apogee::logger::Attachment cancelled = built;
    cancelled.name = "lib";
    cancelled.graph = apogee::logger::AttachmentGraph{
        .label = {}, .supported = {}, .skipped = {}, .absent = "cancelled"};
    apogee::logger::Attachment none = built;
    none.name = "notes.md";
    none.graph.reset();
    session.attachments = {built, cancelled, none};

    const std::string text = apogee::logger::serialize(session);
    const nlohmann::json written = nlohmann::json::parse(text);
    CHECK(written["attachments"][0]["graph"] ==
          nlohmann::json::parse(R"({"label": "src", "supported": {"cpp": 1, "python": 3},
                                    "skipped": {".md": 2, "third_party/": 9}})"));
    CHECK(written["attachments"][1]["graph"] ==
          nlohmann::json::parse(R"({"absent": "cancelled"})"));
    CHECK_FALSE(written["attachments"][2].contains("graph"));

    const Session back = deserialize(text, {}).session;
    REQUIRE(back.attachments.size() == 3);
    REQUIRE(back.attachments[0].graph.has_value());
    CHECK(back.attachments[0].graph->label == "src");
    CHECK(back.attachments[0].graph->supported == built.graph->supported);
    CHECK(back.attachments[0].graph->skipped == built.graph->skipped);
    CHECK(back.attachments[0].graph->absent.empty());
    REQUIRE(back.attachments[1].graph.has_value());
    CHECK(back.attachments[1].graph->label.empty());
    CHECK(back.attachments[1].graph->absent == "cancelled");
    CHECK_FALSE(back.attachments[2].graph.has_value());

    // An older file, and a malformed record: no graph, the attachment kept.
    const Session older =
        deserialize(
            R"({"schema_version": 2, "chat_id": "c", "attachments": [{"name": "src", "files": []}]})",
            {})
            .session;
    REQUIRE(older.attachments.size() == 1);
    CHECK_FALSE(older.attachments[0].graph.has_value());
    const Session odd =
        deserialize(R"({"schema_version": 2, "chat_id": "c", "attachments": [{"name": "src",
                       "files": [], "graph": {"label": "", "supported": 3}}]})",
                    {})
            .session;
    REQUIRE(odd.attachments.size() == 1);
    CHECK_FALSE(odd.attachments[0].graph.has_value());
    const Session wrong =
        deserialize(R"({"schema_version": 2, "chat_id": "c", "attachments": [{"name": "src",
                       "files": [], "graph": {"label": "src", "supported": {"python": "x"}}}]})",
                    {})
            .session;
    REQUIRE(wrong.attachments.size() == 1);
    CHECK_FALSE(wrong.attachments[0].graph.has_value());
}

TEST_CASE("a chat's suite is saved as left, and a chat with none saves as before",
          "[logger][session][suites]") {
    // 27d: no suite, no new key -- the file is the one an older Apogee wrote.
    const Session plain = sample();
    const std::string plain_text = apogee::logger::serialize(plain);
    CHECK(plain_text.find("suite") == std::string::npos);
    CHECK_FALSE(deserialize(plain_text, {}).session.suite.has_value());

    // A suite's name, and "" -- a suite turned off, which a resume keeps off.
    for (const std::string& suite : {std::string{"research"}, std::string{}}) {
        Session session = sample();
        session.suite = suite;
        const std::string text = apogee::logger::serialize(session);
        CHECK(nlohmann::json::parse(text).at("suite") == suite);
        KnownDependencies known;
        known.suites = {"Research"};
        known.check_suites = true;
        const auto loaded = deserialize(text, known);
        CHECK(loaded.warnings.empty());
        CHECK(loaded.session.suite == suite);
    }
}

TEST_CASE("a chat's roster pin is saved with it, and a chat with none saves as before",
          "[logger][session][roster]") {
    // 33: no pin, no new key -- the file is the one an older Apogee wrote.
    const Session plain = sample();
    const std::string plain_text = apogee::logger::serialize(plain);
    CHECK_FALSE(nlohmann::json::parse(plain_text).contains("model"));
    CHECK(deserialize(plain_text, {}).session.model.empty());

    Session pinned = sample();
    pinned.model = "claude-sonnet-5-5";
    const std::string text = apogee::logger::serialize(pinned);
    CHECK(nlohmann::json::parse(text).at("model") == "claude-sonnet-5-5");
    const auto loaded = deserialize(text, {});
    CHECK(loaded.warnings.empty());
    CHECK(loaded.session.model == "claude-sonnet-5-5");
    CHECK(loaded.session.backend == pinned.backend);

    // A shape it cannot read is dropped with a warning, the chat resumed.
    const auto odd = deserialize(R"({"schema_version": 2, "chat_id": "c", "model": 7})", {});
    CHECK(odd.session.model.empty());
    REQUIRE(odd.warnings.size() == 1);
    CHECK(odd.warnings.front().kind == WarningKind::FieldDropped);
}

TEST_CASE("a chat an ACP host began names it and its folder, and every other saves as before",
          "[logger][session][acp]") {
    // 56c, additive (ADR 0006): a chat begun anywhere else is byte for byte
    // the file it was before -- the golden is today's -- and the schema stays
    // 2.
    const Session plain = sample();
    const std::string plain_text = apogee::logger::serialize(plain);
    CHECK(plain_text == R"({
  "backend": "claude",
  "chat_id": "20260826-120000-abcd",
  "compactions": 0,
  "messages": [
    {
      "content": "hello",
      "role": "user"
    },
    {
      "content": "hi there",
      "role": "assistant"
    }
  ],
  "params": {
    "max_tokens": 512,
    "temperature": 0.4
  },
  "schema_version": 2,
  "started_at": "2026-08-26T12:00:00Z",
  "turns": 2,
  "updated_at": "2026-08-26T12:05:00Z"
}
)");
    const auto read_plain = deserialize(plain_text, {});
    CHECK(read_plain.warnings.empty());
    CHECK(read_plain.session.origin.empty());
    CHECK(read_plain.session.cwd.empty());

    // A host's: both written, both read back, and nothing else moved.
    Session hosted = sample();
    hosted.origin = "Xcode";
    hosted.cwd = "/Users/me/Project";
    const std::string text = apogee::logger::serialize(hosted);
    nlohmann::json written = nlohmann::json::parse(text);
    CHECK(written.at("origin") == "Xcode");
    CHECK(written.at("cwd") == "/Users/me/Project");
    CHECK(written.at("schema_version") == apogee::logger::kCurrentSchemaVersion);
    written.erase("origin");
    written.erase("cwd");
    CHECK(written == nlohmann::json::parse(plain_text));
    const auto loaded = deserialize(text, {});
    CHECK(loaded.warnings.empty());
    CHECK(loaded.session.origin == "Xcode");
    CHECK(loaded.session.cwd == "/Users/me/Project");
    CHECK(apogee::logger::serialize(loaded.session) == text);

    // A shape it cannot read is dropped with a warning, the chat resumed.
    const auto odd =
        deserialize(R"({"schema_version": 2, "chat_id": "c", "origin": 7, "cwd": []})", {});
    CHECK(odd.session.origin.empty());
    CHECK(odd.session.cwd.empty());
    REQUIRE(odd.warnings.size() == 2);
    CHECK(odd.warnings.front().kind == WarningKind::FieldDropped);
}

TEST_CASE("a suite since deleted is dropped with a warning, never fatal",
          "[logger][session][suites]") {
    Session session = sample();
    session.suite = "vanished";
    KnownDependencies known;
    known.suites = {"research"};
    known.check_suites = true;
    const auto loaded = deserialize(apogee::logger::serialize(session), known);
    CHECK_FALSE(loaded.session.suite.has_value());
    REQUIRE(loaded.warnings.size() == 1);
    CHECK(loaded.warnings.front().kind == WarningKind::SuiteMissing);
    CHECK(loaded.warnings.front().message.find("vanished") != std::string::npos);
    CHECK(apogee::logger::to_string(WarningKind::SuiteMissing) == "suite_missing");

    // Unchecked, it is kept as written.
    CHECK(deserialize(apogee::logger::serialize(session), {}).session.suite == "vanished");
    // A wrong shape is a dropped field, the chat still opens.
    const auto odd = deserialize(R"({"chat_id":"x","backend":"b","suite":7})", {});
    CHECK_FALSE(odd.session.suite.has_value());
    REQUIRE(odd.warnings.size() == 2);  // the shape, and the missing schema
    CHECK(odd.warnings.front().kind == WarningKind::FieldDropped);
}

TEST_CASE("a session's todo is saved and read back, and one without writes no key",
          "[chat][session][todo]") {
    Session original = sample();
    CHECK(apogee::logger::serialize(original).find("\"todo\"") == std::string::npos);
    original.todo = {{.text = "Read it", .state = apogee::harness::TodoState::Done},
                     {.text = "Fix it", .state = apogee::harness::TodoState::Active}};
    const auto loaded = deserialize(apogee::logger::serialize(original), {});
    CHECK(loaded.session.todo == original.todo);
    CHECK(loaded.warnings.empty());
    // A malformed entry is left out, never fatal: the session still loads.
    nlohmann::json edited = nlohmann::json::parse(apogee::logger::serialize(original));
    edited["todo"].push_back({{"text", "bad"}, {"state", "doing"}});
    const auto degraded = deserialize(edited.dump(), {});
    CHECK(degraded.session.todo == original.todo);
}

// ---------------------------------------------------------------------------
// A saved conversation's turns (M27)
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] ChatMessage calling(std::vector<ToolCall> calls, std::string text = {}) {
    ChatMessage message = ChatMessage::assistant(std::move(text));
    message.tool_calls = std::move(calls);
    return message;
}

[[nodiscard]] ChatMessage compaction(const std::string& summary) {
    return ChatMessage::system(std::string{apogee::logger::kCompactionPreamble} + summary);
}

[[nodiscard]] std::vector<std::int64_t> numbers(
    const std::vector<apogee::logger::SavedTurn>& turns) {
    std::vector<std::int64_t> out;
    for (const apogee::logger::SavedTurn& turn : turns) {
        out.push_back(turn.turn);
    }
    return out;
}

}  // namespace

TEST_CASE("a saved history reads as turns, each user message and what followed it",
          "[logger][session][turns]") {
    Session session = sample();
    session.turns = 2;
    session.messages = {
        ChatMessage::system("You are terse."),
        ChatMessage::user("  hello  "),
        ChatMessage::assistant("hi there"),
        ChatMessage::user("what is in notes.md?"),
        calling({ToolCall{"c1", "read_file", R"({"path": "notes.md"})"}}, "Let me look."),
        ChatMessage::from_tool_result(ToolResult{"c1", "read_file", "line one\nline two\n", false}),
        ChatMessage::assistant("It holds two lines."),
    };
    const std::vector<apogee::logger::SavedTurn> turns = apogee::logger::saved_turns(session);
    REQUIRE(turns.size() == 2);
    // The system prompt is a setting, not a turn.
    CHECK(turns[0].user == "hello");
    CHECK(turns[0].answer == std::vector<std::string>{"hi there"});
    CHECK(turns[0].tools.empty());
    CHECK(turns[0].answered);
    CHECK_FALSE(turns[0].compacted.has_value());
    // What the model said before calling is the answer's too, in order; the
    // call is named with its arguments in one line, its result only sized.
    CHECK(turns[1].user == "what is in notes.md?");
    CHECK(turns[1].answer == std::vector<std::string>{"Let me look.", "It holds two lines."});
    REQUIRE(turns[1].tools.size() == 1);
    CHECK(turns[1].tools[0].name == "read_file");
    CHECK(turns[1].tools[0].summary == R"({"path":"notes.md"})");
    CHECK(turns[1].tools[0].result_bytes == std::optional<std::size_t>{18});
    // Numbered as the session counts them: the last is `turns`.
    CHECK(numbers(turns) == std::vector<std::int64_t>{1, 2});
    // transcript_text renders the same grouping.
    CHECK(apogee::logger::transcript_text(session.messages) ==
          "User: hello\n\nAssistant: hi there\n\nUser: what is in notes.md?\n\nAssistant: Let "
          "me look.\n\nAssistant: It holds two lines.");
}

TEST_CASE("a compaction is an entry of its own where it happened, with the answer it kept",
          "[logger][session][turns][compaction]") {
    Session session = sample();
    // Five turns: the first four folded, twice -- a second compaction keeps
    // the first's summary beside its own -- then the fifth.
    session.turns = 5;
    session.messages = {
        ChatMessage::system("You are terse."),
        compaction("They met."),
        compaction("They chose Postgres.\nOn port 5432."),
        ChatMessage::assistant("Postgres it is."),
        ChatMessage::user("and the backups?"),
        ChatMessage::assistant("Nightly."),
    };
    const std::vector<apogee::logger::SavedTurn> turns = apogee::logger::saved_turns(session);
    REQUIRE(turns.size() == 3);
    CHECK(turns[0].compacted == std::optional<std::string>{"They met."});
    CHECK(turns[0].answer.empty());
    CHECK_FALSE(turns[0].answered);
    CHECK(turns[1].compacted == std::optional<std::string>{"They chose Postgres.\nOn port 5432."});
    CHECK(turns[1].user.empty());
    CHECK(turns[1].answer == std::vector<std::string>{"Postgres it is."});
    CHECK(turns[1].answered);
    CHECK(turns[2].user == "and the backups?");
    // A compaction adds nothing to the count: it carries the turns it folded.
    CHECK(numbers(turns) == std::vector<std::int64_t>{4, 4, 5});
    // The summaries are not the participants' words; the answer kept is.
    CHECK(apogee::logger::transcript_text(session.messages) ==
          "Assistant: Postgres it is.\n\nUser: and the backups?\n\nAssistant: Nightly.");
}

TEST_CASE("a turn left unanswered adds nothing to the count, so the last entry stays the count",
          "[logger][session][turns]") {
    Session session = sample();
    // A failed turn keeps its user message and no answer; a cancelled one at
    // a terminal keeps the tool phase it finished, and no answer.
    session.turns = 2;
    session.messages = {
        ChatMessage::user("first"),
        ChatMessage::assistant("one"),
        ChatMessage::user("this one failed"),
        ChatMessage::user("second"),
        calling({ToolCall{"c1", "run_command", R"({"command":"ls"})"}}),
        ChatMessage::from_tool_result(ToolResult{"c1", "run_command", "a b", false}),
        ChatMessage::assistant("two"),
        ChatMessage::user("third, cancelled"),
        calling({ToolCall{"c2", "read_file", R"({"path":"x"})"},
                 ToolCall{"c3", "read_file", R"({"path":"y"})"}}),
        ChatMessage::from_tool_result(ToolResult{"c3", "read_file", "yy", false}),
    };
    const std::vector<apogee::logger::SavedTurn> turns = apogee::logger::saved_turns(session);
    REQUIRE(turns.size() == 4);
    CHECK(numbers(turns) == std::vector<std::int64_t>{1, 1, 2, 2});
    CHECK_FALSE(turns[1].answered);
    CHECK(turns[2].answered);
    CHECK_FALSE(turns[3].answered);
    // A result is sized against its own call; one never answered says so.
    REQUIRE(turns[3].tools.size() == 2);
    CHECK_FALSE(turns[3].tools[0].result_bytes.has_value());
    CHECK(turns[3].tools[1].result_bytes == std::optional<std::size_t>{2});

    // A count short of the history's own answers -- a file older than the
    // count -- numbers from 1, never below.
    session.turns = 0;
    CHECK(numbers(apogee::logger::saved_turns(session)) == std::vector<std::int64_t>{1, 1, 2, 2});
    // Nothing said yet: no entries.
    CHECK(apogee::logger::saved_turns(Session{}).empty());
}

TEST_CASE("a saved turn names what rode its message, and never carries its bytes",
          "[logger][session][turns][attachments]") {
    const std::string image = "iVBORw0KGgoAAAANSUhEUg==";
    Session session = sample();
    session.turns = 2;
    session.messages = {
        ChatMessage::user("read the report"),
        ChatMessage::assistant("It covers Q3."),
        ChatMessage::user(apogee::harness::MessageContent::from_parts(
            {apogee::harness::ContentPart::from_text("and this chart?"),
             apogee::harness::ContentPart::from_image_url("data:image/png;base64," + image),
             apogee::harness::ContentPart::from_image_url("https://example.com/c.png")})),
        ChatMessage::assistant("A rising line."),
    };
    session.attachments = {
        apogee::logger::Attachment{.name = "report.pdf",
                                   .files = {{.name = "report.pdf",
                                              .path = "/work/report.pdf",
                                              .sha256 = "ab12",
                                              .reader = "pdftotext",
                                              .bytes = 9000}},
                                   .inline_at = 0,
                                   .map_at = {},
                                   .graph = {}},
        apogee::logger::Attachment{.name = "src",
                                   .files = {{.name = "src/a.cpp",
                                              .path = "/work/src/a.cpp",
                                              .sha256 = "cd34",
                                              .reader = "text",
                                              .bytes = 40},
                                             {.name = "src/b.cpp",
                                              .path = "/work/src/b.cpp",
                                              .sha256 = "ef56",
                                              .reader = "text",
                                              .bytes = 2}},
                                   .inline_at = {},
                                   .map_at = 2,
                                   .graph = {}},
        // Retrieved rather than inlined: no message carries it.
        apogee::logger::Attachment{.name = "big.log",
                                   .files = {{.name = "big.log",
                                              .path = "/work/big.log",
                                              .sha256 = "0a",
                                              .reader = "text",
                                              .bytes = 5000000}},
                                   .inline_at = {},
                                   .map_at = {},
                                   .graph = {}},
    };
    const std::vector<apogee::logger::SavedTurn> turns = apogee::logger::saved_turns(session);
    REQUIRE(turns.size() == 2);
    REQUIRE(turns[0].attachments.size() == 1);
    CHECK(turns[0].attachments[0].name == "report.pdf");
    CHECK(turns[0].attachments[0].files == 1);
    CHECK(turns[0].attachments[0].bytes == std::optional<std::uint64_t>{9000});
    // The message's own media first, by media type or URL, then the chat's.
    REQUIRE(turns[1].attachments.size() == 3);
    CHECK(turns[1].user == "and this chart?");
    CHECK(turns[1].attachments[0].name == "image/png");
    CHECK(turns[1].attachments[0].bytes == std::optional<std::uint64_t>{16});
    CHECK(turns[1].attachments[1].name == "https://example.com/c.png");
    CHECK_FALSE(turns[1].attachments[1].bytes.has_value());
    CHECK(turns[1].attachments[2].name == "src");
    CHECK(turns[1].attachments[2].files == 2);
    CHECK(turns[1].attachments[2].bytes == std::optional<std::uint64_t>{42});
    // Every one the chat holds, the retrieved one too.
    std::vector<std::string> held;
    for (const apogee::logger::SavedAttachment& attachment :
         apogee::logger::saved_attachments(session)) {
        held.push_back(attachment.name);
    }
    CHECK(held == std::vector<std::string>{"report.pdf", "src", "big.log"});
    // No byte of the image, nor any path, anywhere in what was read.
    for (const apogee::logger::SavedTurn& turn : turns) {
        for (const apogee::logger::SavedAttachment& attachment : turn.attachments) {
            CHECK(attachment.name.find(image) == std::string::npos);
            CHECK(attachment.name.find("/work") == std::string::npos);
        }
        CHECK(turn.user.find(image) == std::string::npos);
    }
}

TEST_CASE("a tool call's summary is its arguments in one clipped line",
          "[logger][session][turns]") {
    using apogee::logger::tool_call_summary;
    CHECK(tool_call_summary(ToolCall{"c", "t", R"({ "path" : "a b.md" })"}) ==
          R"({"path":"a b.md"})");
    // A line break inside a value stays escaped; text that is not JSON has
    // its own made spaces.
    CHECK(tool_call_summary(ToolCall{"c", "t", R"({"text":"a\nb"})"}) == R"({"text":"a\nb"})");
    CHECK(tool_call_summary(ToolCall{"c", "t", "not\njson\tat all"}) == "not json at all");
    // Clipped on a character boundary.
    const std::string long_path = std::string(119, 'p') + "é" + std::string(100, 'p');
    CHECK(tool_call_summary(ToolCall{"c", "t", long_path}) == std::string(119, 'p') + "...");
}

// ---------------------------------------------------------------------------
// The session record tells the truth (55b): one turn count, and a save that
// keeps an outside rename or deletion
// ---------------------------------------------------------------------------

TEST_CASE("the turn count is the count kept, or the answers the history holds when more",
          "[logger][session][turns][record-truth]") {
    Session session = sample();
    session.messages.push_back(ChatMessage::user("again"));
    session.messages.push_back(ChatMessage::assistant("hi again"));  // two answered turns
    session.turns = 0;                                               // a file older than the count
    CHECK(apogee::logger::counted_turns(session) == 2);
    session.turns = 5;  // turns a compaction folded are in the count
    CHECK(apogee::logger::counted_turns(session) == 5);
    session.messages.push_back(ChatMessage::user("unanswered"));
    session.turns = 1;
    CHECK(apogee::logger::counted_turns(session) == 2);
    CHECK(apogee::logger::counted_turns(Session{}) == 0);

    // A read carries it: `chats list`, `chats show` and a resume agree.
    session.messages.pop_back();  // the unanswered question
    nlohmann::json record = nlohmann::json::parse(apogee::logger::serialize(session));
    record.erase("turns");
    const auto loaded = deserialize(record.dump(), {});
    CHECK(loaded.session.turns == 2);
    CHECK(numbers(apogee::logger::saved_turns(loaded.session)) == std::vector<std::int64_t>{1, 2});
}

TEST_CASE("a save keeps a name given outside the session, and its own rename too",
          "[logger][session][record-truth]") {
    // `chats title` on a chat a session runs: the session's next save takes
    // the file's name rather than writing its own copy over it.
    const TempDir dir{"session-outside-name-" + std::to_string(std::random_device{}())};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    Session running = sample();
    CHECK(apogee::logger::save(running) == apogee::logger::Saved::Written);

    Session outside = apogee::logger::load(running.chat_id, {}).session;
    outside.custom_name = "Renamed By GUI";
    CHECK(apogee::logger::save(outside) == apogee::logger::Saved::Written);

    running.messages.push_back(ChatMessage::user("next"));
    running.messages.push_back(ChatMessage::assistant("answer"));
    running.turns = 3;
    CHECK(apogee::logger::save(running) == apogee::logger::Saved::Written);
    CHECK(running.custom_name == "Renamed By GUI");
    const Session saved = apogee::logger::load(running.chat_id, {}).session;
    CHECK(saved.custom_name == "Renamed By GUI");
    CHECK(saved.turns == 3);

    // The session's own rename, with none outside since, is written.
    running.custom_name = "renamed in the session";
    REQUIRE(apogee::logger::save(running) == apogee::logger::Saved::Written);
    CHECK(apogee::logger::load(running.chat_id, {}).session.custom_name ==
          "renamed in the session");
    // And a name cleared outside wins too.
    Session cleared = apogee::logger::load(running.chat_id, {}).session;
    cleared.custom_name.clear();
    REQUIRE(apogee::logger::save(cleared) == apogee::logger::Saved::Written);
    REQUIRE(apogee::logger::save(running) == apogee::logger::Saved::Written);
    CHECK(running.custom_name.empty());
}

TEST_CASE("a chat deleted outside a running session stays deleted",
          "[logger][session][unwritten][record-truth]") {
    // `chats delete` on a chat a session runs: its next save finds the file
    // gone, writes nothing, and writes nothing again.
    const TempDir dir{"session-outside-delete-" + std::to_string(std::random_device{}())};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    Session running = sample();
    running.chat_id = apogee::logger::new_chat_id();
    running.new_chat = true;
    REQUIRE(apogee::logger::save(running) == apogee::logger::Saved::Written);
    const std::filesystem::path file = apogee::logger::session_path(running.chat_id);
    REQUIRE(std::filesystem::remove(file));

    running.turns = 3;
    CHECK(apogee::logger::save(running) == apogee::logger::Saved::Deleted);
    CHECK(running.deleted);
    CHECK(running.unwritten());
    CHECK_FALSE(std::filesystem::exists(file));
    CHECK(apogee::logger::save(running) == apogee::logger::Saved::Unwritten);
    CHECK_FALSE(std::filesystem::exists(file));

    // A loaded chat is the same: the file it was read from, gone, stays gone.
    Session kept = sample();
    REQUIRE(apogee::logger::save(kept) == apogee::logger::Saved::Written);
    Session resumed = apogee::logger::load(kept.chat_id, {}).session;
    REQUIRE(std::filesystem::remove(apogee::logger::session_path(kept.chat_id)));
    CHECK(apogee::logger::save(resumed) == apogee::logger::Saved::Deleted);
    CHECK(apogee::logger::list_sessions().empty());

    // A session that has read no file and written none writes its first.
    Session fresh = sample();
    fresh.chat_id = "20260826-120000-f1f1";
    CHECK(apogee::logger::save(fresh) == apogee::logger::Saved::Written);
    CHECK(std::filesystem::exists(apogee::logger::session_path(fresh.chat_id)));
}

TEST_CASE("a delete is learned without a save, and only of a file this process filed",
          "[logger][session][unwritten][record-truth]") {
    // 57a: a close that writes nothing -- a resumed chat left as it was --
    // never called `save`, so never learned its chat was deleted, and went
    // on to summarise, capture and call it saved. `learn_deleted` asks only
    // whether the file this process read or wrote is still there.
    const TempDir dir{"session-learn-delete-" + std::to_string(std::random_device{}())};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    Session kept = sample();
    REQUIRE(apogee::logger::save(kept) == apogee::logger::Saved::Written);
    Session resumed = apogee::logger::load(kept.chat_id, {}).session;
    const std::filesystem::path file = apogee::logger::session_path(kept.chat_id);
    const std::string before = [&file] {
        std::ifstream in{file, std::ios::binary};
        return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    }();

    // Still there: nothing learned, nothing written.
    CHECK_FALSE(apogee::logger::filed_and_gone(resumed));
    CHECK_FALSE(apogee::logger::learn_deleted(resumed));
    CHECK_FALSE(resumed.deleted);
    {
        std::ifstream in{file, std::ios::binary};
        CHECK(std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}} ==
              before);
    }

    // Deleted outside: learned, and kept -- the save after it writes nothing.
    REQUIRE(std::filesystem::remove(file));
    CHECK(apogee::logger::filed_and_gone(resumed));
    CHECK_FALSE(resumed.deleted);  // the query alone marks nothing
    CHECK(apogee::logger::learn_deleted(resumed));
    CHECK(resumed.deleted);
    CHECK(resumed.unwritten());
    CHECK(apogee::logger::save(resumed) == apogee::logger::Saved::Unwritten);
    CHECK_FALSE(std::filesystem::exists(file));

    // A session that filed nothing has nothing to lose: a new chat before its
    // first save, and a private one.
    Session fresh = sample();
    fresh.chat_id = "20260826-120000-f2f2";
    fresh.new_chat = true;
    CHECK_FALSE(apogee::logger::filed_and_gone(fresh));
    CHECK_FALSE(apogee::logger::learn_deleted(fresh));
    Session secret = sample();
    secret.chat_id = "20260826-120000-f3f3";
    secret.never_written = true;
    secret.filed_name = "";  // even had it one
    CHECK_FALSE(apogee::logger::learn_deleted(secret));
    CHECK_FALSE(secret.deleted);
}

TEST_CASE("a backend rename sweeps every chat naming it, in any case, and no other",
          "[chat][session][rename][CLI-M54]") {
    const TempDir dir{"session-rename"};
    const EnvGuard home{"APOGEE_HOME", dir.path().string()};
    std::filesystem::create_directories(apogee::logger::sessions_dir());
    // Written as a rename finds them -- by `serialize`, so `updated_at` is the
    // file's own and a sweep that kept it is seen keeping it.
    const auto write = [](const std::string& id, const std::string& backend,
                          const std::string& rerank) {
        Session session = sample();
        session.chat_id = id;
        session.backend = backend;
        session.rerank = rerank;
        std::ofstream{apogee::logger::session_path(id), std::ios::binary}
            << apogee::logger::serialize(session);
    };
    write("20260826-120000-0001", "FOO", "");
    write("20260826-120000-0002", "Foo", "");
    write("20260826-120000-0003", "foo", "");
    write("20260826-120000-0004", "claude", "FOO");
    write("20260826-120000-0005", "food", "Food");

    const apogee::logger::SessionSweep sweep = apogee::logger::rename_session_backend("foo", "bar");
    CHECK(sweep.renamed == 4);
    CHECK(sweep.failed.empty());
    const auto read = [](const std::string& id) { return apogee::logger::load(id, {}).session; };
    for (const char* id :
         {"20260826-120000-0001", "20260826-120000-0002", "20260826-120000-0003"}) {
        CAPTURE(id);
        CHECK(read(id).backend == "bar");
        CHECK(read(id).updated_at == "2026-08-26T12:05:00Z");
    }
    CHECK(read("20260826-120000-0004").backend == "claude");
    CHECK(read("20260826-120000-0004").rerank == "bar");
    // A name that only begins with it is another backend's.
    CHECK(read("20260826-120000-0005").backend == "food");
    CHECK(read("20260826-120000-0005").rerank == "Food");

    // A change of case: a chat already naming the new spelling is left as it
    // is, and only the ones that change are counted.
    write("20260826-120000-0006", "Baz", "");
    write("20260826-120000-0007", "baz", "BAZ");
    const apogee::logger::SessionSweep recased =
        apogee::logger::rename_session_backend("baz", "Baz");
    CHECK(recased.renamed == 1);
    CHECK(read("20260826-120000-0007").backend == "Baz");
    CHECK(read("20260826-120000-0007").rerank == "Baz");

    // A rerank of `off` or `on` is a word, never a backend's name: a backend
    // `OFF` renamed leaves it, while `Off` names that backend.
    write("20260826-120000-0008", "claude", "off");
    write("20260826-120000-0009", "claude", "on");
    write("20260826-120000-0010", "claude", "Off");
    CHECK(apogee::logger::rename_session_backend("OFF", "judge").renamed == 1);
    CHECK(read("20260826-120000-0008").rerank == "off");
    CHECK(read("20260826-120000-0010").rerank == "judge");
    CHECK(apogee::logger::rename_session_backend("On", "helper").renamed == 0);
    CHECK(read("20260826-120000-0009").rerank == "on");
}

// ---------------------------------------------------------------------------
// A chat is named, never pathed (CLI-M57)
// ---------------------------------------------------------------------------

using apogee::logger::chat_id_error;

namespace {

/// A session file as the probes planted it (CLI-M57): schema 1, backend
/// `foo`, no turns, holding `chat_id` -- written by hand under `file`, so
/// the id inside need not be the file's name.
void plant(const std::filesystem::path& file, const std::string& chat_id) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream{file, std::ios::binary} << nlohmann::json{
        {"schema_version", 1},
        {"chat_id", chat_id},
        {"backend", "foo"},
        {"started_at", "2026-11-26T00:00:00Z"},
        {"updated_at", "2026-11-26T00:00:00Z"},
        {"turns", 0},
        {"compactions", 0},
        {"messages", nlohmann::json::array()}}.dump();
}

[[nodiscard]] std::string slurp(const std::filesystem::path& file) {
    std::ifstream in{file, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

}  // namespace

TEST_CASE("a chat id that could name another file is refused, in the rule's words",
          "[chat][session][CLI-M57]") {
    CHECK(chat_id_error("") == "a chat needs an id");
    for (const std::string id : {".", "..", "a/b", "a\\b", "../x", "/abs", "x/", "\\x"}) {
        INFO(id);
        CHECK(chat_id_error(id) == "'" + id + "' is not a plain chat id");
    }
    // A NUL would cut the path where a C API reads it.
    CHECK_FALSE(chat_id_error(std::string{"a\0b", 3}).empty());
#ifdef _WIN32
    // Joined to the folder, a drive-relative name rebases the path.
    for (const std::string id : {"C:x", "C:"}) {
        INFO(id);
        CHECK_FALSE(chat_id_error(id).empty());
    }
#endif
}

TEST_CASE("every id a chat can have in its folder passes the rule", "[chat][session][CLI-M57]") {
    // Wider than the prompt cache's character set: a hand-named chat keeps
    // reading for its characters.
    for (const std::string id :
         {"20261126-000001-abce", "my chat", "a..b", "café", "-x", ".hidden", "older"}) {
        INFO(id);
        CHECK(chat_id_error(id).empty());
    }
    // The id every chat Apogee makes has.
    CHECK(chat_id_error(apogee::logger::new_chat_id()).empty());
}

TEST_CASE("a session file whose id names another file is refused by name, and never listed",
          "[chat][session][CLI-M57]") {
    const TempDir dir{"session-m57"};
    const std::filesystem::path home = dir.path() / "one" / "two" / "three";
    const EnvGuard guard{"APOGEE_HOME", home.string()};
    const std::filesystem::path sessions = apogee::logger::sessions_dir();

    // Two ordinary chats, each named by its id.
    Session first = sample();
    first.chat_id = "20261126-000003-0001";
    apogee::logger::save(first);
    Session second = sample();
    second.chat_id = "D";
    apogee::logger::save(second);
    const std::string second_bytes = slurp(sessions / "D.json");

    // The plants: an id that climbs out, a plain id that is not its stem, an
    // empty id (a JSON file that is no session), and an id `.`.
    plant(sessions / "A.json", "../victim2");
    plant(sessions / "C.json", "D");
    std::ofstream{sessions / "E.json", std::ios::binary} << R"({"victim": 2})";
    plant(sessions / "F.json", ".");
    std::ofstream{home / "victim2.json", std::ios::binary} << R"({"victim": 2})";

    for (const char* stem : {"A", "C", "E", "F"}) {
        INFO(stem);
        const std::string file = (sessions / (std::string{stem} + ".json")).string();
        try {
            (void)apogee::logger::load(stem, {});
            FAIL("loaded " << stem);
        } catch (const std::runtime_error& e) {
            CHECK(std::string{e.what()} ==
                  file + " is not a chat this home saved: its id names another file");
        }
    }

    // The listing keeps every chat that names its own file, and only those.
    std::vector<std::string> listed;
    for (const Session& session : apogee::logger::list_sessions()) {
        listed.push_back(session.chat_id);
    }
    std::ranges::sort(listed);
    CHECK(listed == std::vector<std::string>{"20261126-000003-0001", "D"});
    CHECK(slurp(sessions / "D.json") == second_bytes);
    CHECK(slurp(home / "victim2.json") == R"({"victim": 2})");
}

TEST_CASE("a typed name joins the folder only when it is a plain id, and else is a name",
          "[chat][session][CLI-M57]") {
    const TempDir dir{"session-m57-typed"};
    const std::filesystem::path home = dir.path() / "one" / "two" / "three";
    const EnvGuard guard{"APOGEE_HOME", home.string()};
    std::filesystem::create_directories(apogee::logger::sessions_dir());
    // A session-shaped file one folder up, which the join would have read.
    plant(home / "victim2.json", "victim2");
    for (const std::string& name : {std::string{"../victim2"}, (home / "victim2").string()}) {
        INFO(name);
        try {
            (void)apogee::logger::load(name, {});
            FAIL("loaded " << name);
        } catch (const std::runtime_error& e) {
            CHECK(std::string{e.what()} == "no chat named '" + name + "'");
        }
    }
    // A custom name holds any characters, and is found by the search.
    Session named = sample();
    named.custom_name = "a/b";
    apogee::logger::save(named);
    CHECK(apogee::logger::load("a/b", {}).session.chat_id == named.chat_id);
    // And a name longer than any file's is searched as a name, never failed
    // at the join.
    Session long_named = sample();
    long_named.chat_id = "20261126-000004-0001";
    long_named.custom_name = std::string(300, 'n');
    apogee::logger::save(long_named);
    CHECK(apogee::logger::load(long_named.custom_name, {}).session.chat_id == long_named.chat_id);
}

TEST_CASE("a hand-written file named by its id loads as before, a legacy one with its warning",
          "[chat][session][CLI-M57]") {
    const TempDir dir{"session-m57-legacy"};
    const EnvGuard guard{"APOGEE_HOME", dir.path().string()};
    std::filesystem::create_directories(apogee::logger::sessions_dir());
    std::ofstream{apogee::logger::session_path("legacy-chat"), std::ios::binary} << R"({
        "chat_id": "legacy-chat",
        "backend": "claude",
        "messages": [{"role":"user","content":"from before"}]
    })";
    plant(apogee::logger::session_path("my chat"), "my chat");
    const auto loaded = apogee::logger::load("legacy-chat", {});
    CHECK(loaded.session.chat_id == "legacy-chat");
    REQUIRE(loaded.warnings.size() == 1);
    CHECK(loaded.warnings[0].kind == WarningKind::SchemaLegacy);
    CHECK(apogee::logger::load("my chat", {}).session.chat_id == "my chat");
    CHECK(apogee::logger::list_sessions().size() == 2);
}

// --- 63b: a session carries its person ------------------------------------------

namespace {

constexpr const char* kAlice = "p_a11ce00000000001";

[[nodiscard]] bool private_file(const std::filesystem::path& path) {
    const std::filesystem::perms mode =
        std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
    return (mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
           std::filesystem::perms::none;
}

}  // namespace

TEST_CASE("a member's session carries its person and lives in their own folder, 0600",
          "[chat][session][63b]") {
    const TempDir home{"session-person-" + std::to_string(std::random_device{}())};
    const EnvGuard guard{"APOGEE_HOME", home.path().string()};

    // The owner's: no person written, at the root, private too.
    Session owners = sample();
    owners.chat_id = "20261206-100000-0001";
    REQUIRE(apogee::logger::save(owners) == apogee::logger::Saved::Written);
    const std::filesystem::path owner_file = home.path() / "sessions" / (owners.chat_id + ".json");
    REQUIRE(std::filesystem::exists(owner_file));
    CHECK_FALSE(nlohmann::json::parse(std::ifstream{owner_file}).contains("person"));
#if !defined(_WIN32)
    CHECK(private_file(owner_file));
#endif

    // A member's, saved by the server's own process (no person of its own).
    Session alices = sample();
    alices.chat_id = "20261206-100000-0002";
    alices.person = kAlice;
    REQUIRE(apogee::logger::save(alices) == apogee::logger::Saved::Written);
    const std::filesystem::path alice_file =
        home.path() / "people" / kAlice / "sessions" / (alices.chat_id + ".json");
    REQUIRE(std::filesystem::exists(alice_file));
    CHECK(nlohmann::json::parse(std::ifstream{alice_file}).value("person", "") == kAlice);
#if !defined(_WIN32)
    CHECK(private_file(alice_file));
#endif
    CHECK_FALSE(std::filesystem::exists(home.path() / "sessions" / (alices.chat_id + ".json")));

    // The owner lists their own alone, and cannot load hers by id.
    std::vector<std::string> listed;
    for (const Session& session : apogee::logger::list_sessions()) {
        listed.push_back(session.chat_id);
    }
    CHECK(listed == std::vector<std::string>{owners.chat_id});
    CHECK_THROWS(apogee::logger::load(alices.chat_id, {}));

    // Alice's process lists hers alone, and a session it starts is stamped.
    const apogee::harness::ProcessPersonScope alice{kAlice};
    listed.clear();
    for (const Session& session : apogee::logger::list_sessions()) {
        listed.push_back(session.chat_id);
    }
    CHECK(listed == std::vector<std::string>{alices.chat_id});
    CHECK(apogee::logger::load(alices.chat_id, {}).session.person == kAlice);
    CHECK_THROWS(apogee::logger::load(owners.chat_id, {}));
    Session fresh = sample();
    fresh.chat_id = "20261206-100000-0003";
    REQUIRE(apogee::logger::save(fresh) == apogee::logger::Saved::Written);
    CHECK(fresh.person == kAlice);
    CHECK(std::filesystem::exists(home.path() / "people" / kAlice / "sessions" /
                                  (fresh.chat_id + ".json")));
}

TEST_CASE("a session file whose person disagrees with its folder is refused and never listed",
          "[chat][session][63b]") {
    const TempDir home{"session-misplaced-" + std::to_string(std::random_device{}())};
    const EnvGuard guard{"APOGEE_HOME", home.path().string()};
    // A member's file dropped into the owner's folder.
    Session stray = sample();
    stray.chat_id = "20261206-100000-0004";
    stray.person = kAlice;
    std::filesystem::create_directories(home.path() / "sessions");
    std::ofstream{home.path() / "sessions" / (stray.chat_id + ".json")}
        << apogee::logger::serialize(stray);
    CHECK(apogee::logger::list_sessions().empty());
    CHECK_THROWS(apogee::logger::load(stray.chat_id, {}));
    // And one with no person in a member's folder is not theirs either.
    Session bare = sample();
    bare.chat_id = "20261206-100000-0005";
    std::filesystem::create_directories(home.path() / "people" / kAlice / "sessions");
    std::ofstream{home.path() / "people" / kAlice / "sessions" / (bare.chat_id + ".json")}
        << apogee::logger::serialize(bare);
    const apogee::harness::ProcessPersonScope alice{kAlice};
    CHECK(apogee::logger::list_sessions().empty());
    CHECK_THROWS(apogee::logger::load(bare.chat_id, {}));
}

TEST_CASE("the tool turns' record round-trips, and an older file reads with none",
          "[chat][session][61a]") {
    // The record is additive (61a): new optional fields, read back whole,
    // and a file written before it reads as it did.
    Session session = sample();
    apogee::logger::RecordedStep step;
    step.message = 1;
    step.offered = {"h1", "h2"};
    step.permission_mode = "accept-edits";
    step.ask_offered = true;
    step.calls["call_1"] = apogee::logger::RecordedCall{"no", true};
    step.calls["call_2"] = apogee::logger::RecordedCall{"ungated", false};
    session.record.definitions["h1"] = R"({"name":"write_file","runs":"harness"})";
    session.record.definitions["h2"] = R"({"name":"ask_user"})";
    session.record.steps.push_back(step);

    const std::string text = apogee::logger::serialize(session);
    const nlohmann::json parsed = nlohmann::json::parse(text);
    REQUIRE(parsed.contains("record"));
    CHECK(parsed["record"]["definitions"]["h1"]["name"] == "write_file");
    CHECK(parsed["record"]["steps"][0]["calls"]["call_1"]["permission"] == "no");

    const Session back = deserialize(text, KnownDependencies{}).session;
    REQUIRE(back.record.steps.size() == 1);
    CHECK(back.record.steps[0].message == 1);
    CHECK(back.record.steps[0].offered == std::vector<std::string>{"h1", "h2"});
    CHECK(back.record.steps[0].permission_mode == "accept-edits");
    CHECK(back.record.steps[0].ask_offered);
    CHECK(back.record.steps[0].calls.at("call_1").permission == "no");
    CHECK(back.record.steps[0].calls.at("call_1").error);
    CHECK_FALSE(back.record.steps[0].calls.at("call_2").error);
    CHECK(nlohmann::json::parse(back.record.definitions.at("h1"))["runs"] == "harness");
    CHECK(apogee::logger::serialize(back) == text);

    // An older file: no record, no warning.
    nlohmann::json older = parsed;
    older.erase("record");
    const apogee::logger::LoadedSession loaded = deserialize(older.dump(), KnownDependencies{});
    CHECK(loaded.session.record.empty());
    CHECK(loaded.warnings.empty());

    // A malformed record is dropped with a warning, never fatal.
    nlohmann::json broken = parsed;
    broken["record"] = "nonsense";
    const apogee::logger::LoadedSession dropped = deserialize(broken.dump(), KnownDependencies{});
    CHECK(dropped.session.record.empty());
    CHECK(std::ranges::any_of(dropped.warnings, [](const apogee::logger::ResumeWarning& warning) {
        return warning.subject == "record";
    }));
}

TEST_CASE("a chat with no tool turns saves byte for byte as before the record",
          "[chat][session][61a]") {
    const Session session = sample();
    REQUIRE(session.record.empty());
    const std::string text = apogee::logger::serialize(session);
    CHECK(text.find("\"record\"") == std::string::npos);
    // The same bytes as a session that never had the field at all.
    CHECK(apogee::logger::serialize(deserialize(text, KnownDependencies{}).session) == text);
}

TEST_CASE("a turn's record merges into the session's, each definition kept once",
          "[chat][session][61a]") {
    apogee::logger::SessionRecord whole;
    apogee::logger::SessionRecord first;
    first.definitions["h1"] = "{}";
    first.steps.emplace_back().message = 1;
    apogee::logger::SessionRecord second;
    second.definitions["h1"] = "{}";
    second.definitions["h2"] = "{}";
    second.steps.emplace_back().message = 3;
    whole.merge(first);
    whole.merge(second);
    CHECK(whole.definitions.size() == 2);
    REQUIRE(whole.steps.size() == 2);
    CHECK(whole.steps[1].message == 3);
}

TEST_CASE("a record's steps follow their messages when the transcript moves",
          "[chat][session][61a]") {
    apogee::logger::SessionRecord record;
    record.definitions["h1"] = "{}";
    record.steps.emplace_back().message = 0;
    record.steps.emplace_back().message = 3;
    // A system prompt added at the head moves every message after it by one.
    record.move_steps(0, 1);
    CHECK(record.steps[0].message == 1);
    CHECK(record.steps[1].message == 4);
    // Taken out again, the steps after it move back.
    record.move_steps(1, -1);
    CHECK(record.steps[0].message == 0);
    CHECK(record.steps[1].message == 3);
    // A compaction folds the messages the steps named: they are forgotten,
    // the definitions kept for the steps still to come.
    record.forget_steps();
    CHECK(record.steps.empty());
    CHECK(record.definitions.size() == 1);
}
