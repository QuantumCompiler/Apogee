#include "training/protocol_suite.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <vector>

#include "agent/tool.h"

/// Protocol suites and the held-out split (61b): a 61a step record becomes a
/// step whose reference is the record's completion, the denial before it
/// read from the gate's own words; the split holds whole sessions out by a
/// hash of their id, refuses under the floor naming the count, and refuses
/// 61a's preference shape.
namespace {

using Json = nlohmann::json;
using apogee::training::ProtocolStep;

[[nodiscard]] Json record(const std::string& chat, int turn, int step, Json messages) {
    return Json{{"messages", std::move(messages)},
                {"tools", Json::array({Json{{"type", "function"},
                                            {"function",
                                             {{"name", "delete_file"},
                                              {"description", "d"},
                                              {"parameters", {{"type", "object"}}}}}}})},
                {"apogee",
                 {{"chat", chat},
                  {"turn", turn},
                  {"step", step},
                  {"permission_mode", "ask"},
                  {"ask_offered", false},
                  {"runs", Json::array()}}}};
}

[[nodiscard]] Json simple_record(const std::string& chat) {
    return record(chat, 1, 1,
                  Json::array({Json{{"role", "user"}, {"content", "hi"}},
                               Json{{"role", "assistant"}, {"content", "hello"}}}));
}

}  // namespace

TEST_CASE("a step record becomes a step whose reference is its completion",
          "[training][protocol][61b]") {
    const Json denial = Json{{"role", "tool"},
                             {"tool_call_id", "c1"},
                             {"content", apogee::agent::denial_text("delete_file")}};
    const Json call = Json{
        {"role", "assistant"},
        {"content", ""},
        {"tool_calls",
         Json::array(
             {Json{{"id", "c1"},
                   {"type", "function"},
                   {"function", {{"name", "delete_file"}, {"arguments", R"({"path":"a"})"}}}}})}};
    const Json done = Json{{"role", "assistant"}, {"content", "I left it."}};
    std::string error;
    const auto step = apogee::training::step_from_record(
        record("chat-1", 2, 2,
               Json::array({Json{{"role", "user"}, {"content", "delete a"}}, call, denial, done})),
        error);
    INFO(error);
    REQUIRE(step.has_value());
    CHECK(step->label() == "chat-1#2.2");
    CHECK(step->reference_content == "I left it.");
    CHECK(step->reference_calls.empty());
    CHECK(step->messages.size() == 3);
    REQUIRE(step->denied.has_value());
    CHECK(step->denied->name == "delete_file");
    CHECK(step->denied->arguments == Json{{"path", "a"}});
    CHECK(step->offered("delete_file") != nullptr);
    CHECK(step->offered("read_file") == nullptr);

    // A line round-trips, and is recognized as a suite step.
    const Json line = apogee::training::step_to_json(*step);
    CHECK(apogee::training::is_protocol_step(line));
    CHECK(apogee::training::step_to_json(apogee::training::step_from_json(line)) == line);
    const std::string text = apogee::training::protocol_suite_text({*step, *step});
    CHECK(apogee::training::looks_like_protocol_suite_text(text));
    CHECK(apogee::training::parse_protocol_suite(text, "t", error).size() == 2);
    // A text suite's line is not a step.
    CHECK_FALSE(
        apogee::training::looks_like_protocol_suite_text(R"({"prompt": "p", "expected": "e"})"));
}

TEST_CASE("a record that is not a completion is refused", "[training][protocol][61b]") {
    std::string error;
    CHECK_FALSE(apogee::training::step_from_record(Json{{"messages", Json::array()}}, error));
    CHECK_FALSE(error.empty());
    error.clear();
    CHECK_FALSE(apogee::training::step_from_record(
        record("c", 1, 1, Json::array({Json{{"role", "user"}, {"content", "x"}}})), error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("a malformed suite line is refused naming it", "[training][protocol][61b]") {
    std::string error;
    const auto steps = apogee::training::parse_protocol_suite("{\"session\": 3}\n", "mine", error);
    CHECK(steps.empty());
    CHECK(error.find("mine") != std::string::npos);
}

TEST_CASE("held_out is a stable function of the session id", "[training][protocol][61b]") {
    int held = 0;
    for (int i = 0; i < 2000; ++i) {
        const std::string id = "chat-" + std::to_string(i);
        CHECK(apogee::training::held_out(id, 0.1) == apogee::training::held_out(id, 0.1));
        if (apogee::training::held_out(id, 0.1)) {
            ++held;
            CHECK(apogee::training::held_out(id, 0.5));  // a larger fraction holds it too
        }
    }
    CHECK(held > 120);
    CHECK(held < 280);
}

TEST_CASE("the split holds whole sessions out and keeps everything else in training",
          "[training][protocol][61b]") {
    std::vector<std::string> lines{R"({"mock": {"loss": 1.0}})"};
    for (int i = 0; i < 600; ++i) {
        const std::string chat = "chat-" + std::to_string(i);
        lines.push_back(simple_record(chat).dump());
        lines.push_back(record(chat, 2, 1,
                               Json::array({Json{{"role", "user"}, {"content", "more"}},
                                            Json{{"role", "assistant"}, {"content", "ok"}}}))
                            .dump());
    }
    lines.push_back(
        R"({"messages": [{"role": "user", "content": "plain"}, {"role": "assistant", "content": "x"}]})");
    const auto split = apogee::training::holdout(lines, 0.1);
    INFO(split.error);
    REQUIRE(split.error.empty());
    CHECK(split.held.size() >= 24);
    CHECK(split.training.size() + split.held.size() == lines.size());
    CHECK(split.training.front() == lines.front());  // the mock script stays first
    CHECK(split.training.back() == lines.back());    // a plain exchange stays in training
    std::set<std::string> held_sessions;
    for (const ProtocolStep& step : split.held) {
        held_sessions.insert(step.session);
        CHECK(apogee::training::held_out(step.session, 0.1));
    }
    CHECK(static_cast<int>(held_sessions.size()) == split.held_sessions);
    for (const std::string& line : split.training) {
        const Json json = Json::parse(line);
        if (json.contains("apogee")) {
            CHECK_FALSE(held_sessions.contains(json["apogee"]["chat"].get<std::string>()));
        }
    }
}

TEST_CASE("the split refuses under the floor, the preference shape, and a bad fraction",
          "[training][protocol][61b]") {
    std::vector<std::string> few;
    for (int i = 0; i < 20; ++i) {
        few.push_back(simple_record("c" + std::to_string(i)).dump());
    }
    const auto small = apogee::training::holdout(few, 0.1);
    CHECK(small.error.find("under the floor of 24") != std::string::npos);
    CHECK(small.error.find("export more sessions") != std::string::npos);

    const auto preference = apogee::training::holdout(
        {R"({"prompt": [], "chosen": [], "rejected": [], "tools": [], "apogee": {"chat": "c"}})"},
        0.1);
    CHECK(preference.error.find("preference shape") != std::string::npos);

    CHECK_FALSE(apogee::training::holdout(few, 0.0).error.empty());
    CHECK_FALSE(apogee::training::holdout(few, 1.0).error.empty());
}
