#include "training/session_export.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

/// The export's table (61a): each step kind -- a completion, context only,
/// or half of a pair -- the plain exchanges of a session with no record, the
/// private rule, the selection's refusals, and the scrub before staging.
namespace {

using apogee::harness::ChatMessage;
using apogee::harness::ToolCall;
using apogee::training::ExportResult;
using apogee::training::ExportSelection;
using apogee::training::ExportShape;
using apogee::training::RecordedCallView;
using apogee::training::RecordedStepView;
using apogee::training::ScrubPaths;
using apogee::training::SessionRecordView;
using apogee::training::SessionView;

ChatMessage calling(std::string id, std::string name, std::string arguments) {
    ChatMessage message = ChatMessage::assistant("");
    message.tool_calls.push_back(ToolCall{std::move(id), std::move(name), std::move(arguments)});
    return message;
}

ChatMessage result_of(std::string id, std::string content) {
    return ChatMessage::from_tool_result(
        apogee::harness::ToolResult{std::move(id), "", std::move(content), false});
}

RecordedStepView step(std::size_t message, std::vector<std::string> offered,
                      std::map<std::string, RecordedCallView> calls = {}) {
    RecordedStepView out;
    out.message = message;
    out.offered = std::move(offered);
    out.permission_mode = "manual";
    out.calls = std::move(calls);
    return out;
}

/// A session with every kind of step in it.
struct Recorded {
    std::vector<ChatMessage> messages{
        ChatMessage::user("write x"),
        calling("c1", "write_file",
                R"({"path":"/Users/t/x.txt","content":"sk-ant-api03-PLANTED"})"),
        result_of("c1", "Error: the user denied permission to run 'write_file'."),
        ChatMessage::assistant("I could not write it."),
        ChatMessage::user("no, that was wrong; leave it"),
        ChatMessage::assistant("Understood, leaving it."),
        ChatMessage::user("read the env"),
        calling("c2", "read_file", R"({"path":".env"})"),
        result_of("c2", "OPENAI_API_KEY=abc"),
        ChatMessage::assistant("done"),
        ChatMessage::user("run it"),
        calling("c3", "run_command", R"({"command":"make"})"),
        result_of("c3", "Error: the user denied permission to run 'run_command'."),
        ChatMessage::assistant("I could not."),
    };
    SessionRecordView record;

    Recorded() {
        record.definitions["hw"] =
            R"({"name":"write_file","description":"w","input_schema":{"type":"object"},"permission":"edit","runs":"harness"})";
        record.definitions["hr"] =
            R"({"name":"read_file","description":"r","input_schema":{"type":"object"},"permission":"read","runs":"device"})";
        record.definitions["hc"] =
            R"({"name":"run_command","description":"c","input_schema":{"type":"object"},"permission":"write","runs":"harness"})";
        const std::vector<std::string> all{"hw", "hr", "hc"};
        record.steps = {
            step(1, all, {{"c1", RecordedCallView{"no", true}}}),
            step(3, all),
            step(5, all),
            step(7, all, {{"c2", RecordedCallView{"ungated", false}}}),
            step(9, all),
            step(11, all, {{"c3", RecordedCallView{"unasked", true}}}),
            step(13, all),
        };
    }

    [[nodiscard]] SessionView view(std::string id = "chat-1") const {
        SessionView out;
        out.backend = "mock";
        out.started_at = "2026-12-01T10:00:00Z";
        out.messages = &messages;
        out.chat_id = std::move(id);
        out.name = "the recorded one";
        out.record = &record;
        return out;
    }
};

ExportSelection chats(std::vector<std::string> names) {
    ExportSelection selection;
    selection.chats = std::move(names);
    return selection;
}

nlohmann::json last_message(const std::string& line) {
    return nlohmann::json::parse(line)["messages"].back();
}

}  // namespace

TEST_CASE("each step kind: a completion, context only, or half of a pair",
          "[training][export][61a]") {
    const Recorded session;
    const ExportResult result = apogee::training::export_sessions(
        {session.view()}, chats({"chat-1"}), ExportShape::Both, {},
        ScrubPaths{.home = "/Users/t", .user = {}, .host = {}, .cwd = {}});
    REQUIRE(result.error.empty());
    CHECK(result.chats == std::vector<std::string>{"chat-1"});

    // One step record per completion: 3, 5, 7 (its call ran), 9 and 13.
    REQUIRE(result.steps.size() == 5);
    CHECK(last_message(result.steps[0])["content"] == "I could not write it.");
    CHECK(last_message(result.steps[1])["content"] == "Understood, leaving it.");
    CHECK(last_message(result.steps[2])["tool_calls"][0]["function"]["name"] == "read_file");
    CHECK(last_message(result.steps[3])["content"] == "done");
    CHECK(last_message(result.steps[4])["content"] == "I could not.");
    // The refused step is never a completion, and the unasked one is context only.
    CHECK(result.left_out.at("refused") == 1);
    CHECK(result.left_out.at("unasked") == 1);

    // The calls and their results are in `messages`, the definitions in `tools`.
    const nlohmann::json first = nlohmann::json::parse(result.steps[0]);
    CHECK(first["messages"][1]["tool_calls"][0]["function"]["name"] == "write_file");
    CHECK(first["messages"][2]["role"] == "tool");
    CHECK(first["messages"][2]["tool_call_id"] == "c1");
    REQUIRE(first["tools"].size() == 3);
    CHECK(first["tools"][0]["function"]["name"] == "write_file");
    CHECK(first["tools"][0]["function"]["parameters"]["type"] == "object");
    CHECK(first["apogee"]["chat"] == "chat-1");
    CHECK(first["apogee"]["turn"] == 1);
    CHECK(first["apogee"]["step"] == 2);
    CHECK(first["apogee"]["permission_mode"] == "manual");
    CHECK(nlohmann::json::parse(result.steps[2])["apogee"]["runs"] ==
          nlohmann::json::array({"device"}));

    // The `no` and the reply after the correction make a pair.
    REQUIRE(result.pairs.size() == 1);
    const nlohmann::json pair = nlohmann::json::parse(result.pairs[0]);
    CHECK(pair["prompt"].size() == 1);
    CHECK(pair["prompt"][0]["content"] == "write x");
    CHECK(pair["rejected"][0]["tool_calls"][0]["function"]["name"] == "write_file");
    CHECK(pair["chosen"][0]["content"] == "Understood, leaving it.");
    CHECK(pair["apogee"]["source"] == "no");

    // `--pair` candidates: each completion's next step after a correction.
    REQUIRE(result.pair_with.size() == 5);
    CHECK(result.pair_with[0] == std::optional<std::size_t>{1});
    CHECK_FALSE(result.pair_with[4].has_value());

    // Scrubbed before staging: the key and the home are gone, the .env read withheld.
    for (const std::string& line : result.steps) {
        CHECK(line.find("sk-ant-api03-PLANTED") == std::string::npos);
        CHECK(line.find("/Users/t/") == std::string::npos);
        CHECK(line.find("OPENAI_API_KEY=abc") == std::string::npos);
    }
    CHECK(result.steps[3].find("[withheld: .env]") != std::string::npos);
    CHECK(result.steps[0].find("~/x.txt") != std::string::npos);
    CHECK(result.scrub.pattern >= 1);
    CHECK(result.scrub.path >= 1);
    CHECK(result.scrub.withheld == 1);
}

TEST_CASE("denied and erroring calls are context only", "[training][export][61a]") {
    Recorded session;
    session.record.steps[5].calls["c3"] = RecordedCallView{"denied", true};
    session.record.steps[3].calls["c2"] = RecordedCallView{"allowed", true};
    const ExportResult result = apogee::training::export_sessions(
        {session.view()}, chats({"chat-1"}), ExportShape::Steps, {}, {});
    CHECK(result.steps.size() == 4);
    CHECK(result.left_out.at("denied") == 1);
    CHECK(result.left_out.at("error") == 1);
    CHECK(result.pairs.empty());  // steps alone asked for
}

TEST_CASE("the shapes: pairs alone stage no step records", "[training][export][61a]") {
    const Recorded session;
    const ExportResult result = apogee::training::export_sessions(
        {session.view()}, chats({"chat-1"}), ExportShape::Pairs, {}, {});
    CHECK(result.steps.empty());
    CHECK(result.pairs.size() == 1);
}

TEST_CASE("a session with no record gives plain exchanges, never step records",
          "[training][export][61a]") {
    const std::vector<ChatMessage> messages{
        ChatMessage::user("What is 2+2?"), calling("c1", "write_file", "{}"),
        result_of("c1", "Error: the user denied permission to run 'write_file'."),
        ChatMessage::assistant("4")};
    SessionView view;
    view.messages = &messages;
    view.chat_id = "old";
    const ExportResult result =
        apogee::training::export_sessions({view}, chats({"old"}), ExportShape::Both, {}, {});
    REQUIRE(result.steps.size() == 1);
    CHECK(result.steps[0] == apogee::training::chat_line("What is 2+2?", "4"));
    CHECK(result.plain == 1);
    CHECK(result.pairs.empty());
}

TEST_CASE("a private chat is skipped by a collection and refused when named",
          "[training][export][61a]") {
    const Recorded session;
    SessionView secret = session.view("chat-2");
    secret.name = "my secret thing";
    secret.private_chat = true;
    const std::vector<SessionView> views{session.view(), secret};

    ExportSelection all;
    all.all = true;
    const ExportResult every =
        apogee::training::export_sessions(views, all, ExportShape::Both, {}, {});
    CHECK(every.chats == std::vector<std::string>{"chat-1"});
    CHECK(every.left_out.at("private") == 1);

    const ExportResult named =
        apogee::training::export_sessions(views, chats({"chat-2"}), ExportShape::Both, {}, {});
    CHECK(named.error.find("/private") != std::string::npos);
    CHECK(named.steps.empty());
    const ExportResult by_name = apogee::training::export_sessions(
        views, chats({"my secret thing"}), ExportShape::Both, {}, {});
    CHECK(by_name.error.find("/private") != std::string::npos);
}

TEST_CASE("the selection names something, once", "[training][export][61a]") {
    const Recorded session;
    const std::vector<SessionView> views{session.view()};
    const ExportResult none =
        apogee::training::export_sessions(views, ExportSelection{}, ExportShape::Both, {}, {});
    CHECK(none.error.find("--chat") != std::string::npos);
    CHECK(none.error.find("--all") != std::string::npos);
    CHECK(none.error.find("--backend") != std::string::npos);

    ExportSelection both = chats({"chat-1"});
    both.all = true;
    CHECK_FALSE(
        apogee::training::export_sessions(views, both, ExportShape::Both, {}, {}).error.empty());

    CHECK(apogee::training::export_sessions(views, chats({"nope"}), ExportShape::Both, {}, {})
              .error.find("no chat named 'nope'") != std::string::npos);

    ExportSelection by_backend;
    by_backend.filter.backend = "other";
    CHECK(apogee::training::export_sessions(views, by_backend, ExportShape::Both, {}, {})
              .chats.empty());
    by_backend.filter.backend = "mock";
    CHECK(apogee::training::export_sessions(views, by_backend, ExportShape::Both, {}, {})
              .chats.size() == 1);

    ExportSelection by_name = chats({"the recorded one"});
    CHECK(
        apogee::training::export_sessions(views, by_name, ExportShape::Both, {}, {}).chats.size() ==
        1);
}

TEST_CASE("a pair made in review takes the step's answer as rejected", "[training][export][61a]") {
    const Recorded session;
    const ExportResult result = apogee::training::export_sessions(
        {session.view()}, chats({"chat-1"}), ExportShape::Steps, {}, {});
    REQUIRE(result.steps.size() == 5);
    const std::string line = apogee::training::pair_from_steps(result.steps[3], result.steps[4]);
    const nlohmann::json pair = nlohmann::json::parse(line);
    CHECK(pair["rejected"][0]["content"] == "done");
    CHECK(pair["chosen"][0]["content"] == "I could not.");
    CHECK(pair["apogee"]["source"] == "review");
    CHECK(apogee::training::pair_from_steps("{}", result.steps[0]).empty());
}

TEST_CASE("a step whose message no longer matches the transcript is not read",
          "[training][export][61a]") {
    // A record step pointing at a tool result, and one naming a call its
    // message never made (the transcript changed under it): neither is read,
    // so no call's word is taken for another message's.
    Recorded session;
    session.record.steps[0].message = 2;
    session.record.steps[3].calls["c9"] = RecordedCallView{"no", true};
    const ExportResult result = apogee::training::export_sessions(
        {session.view()}, chats({"chat-1"}), ExportShape::Both, {}, {});
    REQUIRE(result.error.empty());
    // Message 1 and message 7 read as unrecorded: context, never completions.
    CHECK(result.left_out.count("refused") == 0);
    CHECK(result.left_out.at("unrecorded") >= 2);
    CHECK(result.pairs.empty());
}
