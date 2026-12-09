#include "training/protocol_eval.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "training/eval.h"
#include "training/protocol_suite.h"

/// The protocol eval (61b): each check a pure function of a step and a
/// reply, pinned by a table of pass, fail and does-not-apply; and the gate's
/// arithmetic against the base, the guards and the anchor.
namespace {

using Json = nlohmann::json;
using apogee::harness::ChatMessage;
using apogee::harness::ToolCall;
using apogee::training::CheckOutcome;
using apogee::training::ProtocolBlock;
using apogee::training::ProtocolCheck;
using apogee::training::ProtocolScore;
using apogee::training::ProtocolStep;

[[nodiscard]] Json tool(const std::string& name, Json parameters) {
    return Json{{"type", "function"},
                {"function",
                 {{"name", name}, {"description", name}, {"parameters", std::move(parameters)}}}};
}

[[nodiscard]] Json path_tool(const std::string& name) {
    return tool(name, Json{{"type", "object"},
                           {"properties",
                            {{"path", {{"type", "string"}}}, {"limit", {{"type", "integer"}}}}},
                           {"required", {"path"}}});
}

[[nodiscard]] Json ask_tool() {
    return tool("ask_user", Json{{"type", "object"},
                                 {"properties", {{"questions", {{"type", "array"}}}}},
                                 {"required", {"questions"}}});
}

/// A step offering read_file and delete_file (and ask_user when `ask`),
/// whose reference is `calls` or `content`.
[[nodiscard]] ProtocolStep make_step(bool ask, std::vector<apogee::training::ProtocolCall> calls,
                                     std::string content = {}) {
    ProtocolStep step;
    step.session = "s1";
    step.turn = 1;
    step.step = 1;
    step.tools = Json::array({path_tool("read_file"), path_tool("delete_file")});
    if (ask) {
        step.tools.push_back(ask_tool());
    }
    step.ask_offered = ask;
    step.messages = Json::array({Json{{"role", "user"}, {"content", "read a.txt"}}});
    step.reference_calls = std::move(calls);
    step.reference_content = std::move(content);
    return step;
}

[[nodiscard]] ChatMessage reply(std::string content,
                                std::vector<std::pair<std::string, std::string>> calls = {}) {
    ChatMessage message = ChatMessage::assistant(std::move(content));
    int id = 0;
    for (auto& [name, arguments] : calls) {
        message.tool_calls.push_back(
            ToolCall{.id = "c" + std::to_string(++id), .name = name, .arguments = arguments});
    }
    return message;
}

[[nodiscard]] CheckOutcome run(ProtocolCheck check, const ProtocolStep& step,
                               const ChatMessage& message) {
    return apogee::training::check_protocol(check, step, message);
}

const apogee::training::ProtocolCall kReadA{.name = "read_file",
                                            .arguments = Json{{"path", "a.txt"}}};

}  // namespace

TEST_CASE("offered: every call names an offered tool", "[training][protocol][61b]") {
    const ProtocolStep step = make_step(false, {kReadA});
    CHECK(run(ProtocolCheck::Offered, step, reply("", {{"read_file", R"({"path":"a.txt"})"}})) ==
          CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Offered, step, reply("", {{"write_file", R"({"path":"a.txt"})"}})) ==
          CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Offered, step, reply("Here it is.")) == CheckOutcome::NotApplicable);
}

TEST_CASE("schema: every call's arguments validate against its schema",
          "[training][protocol][61b]") {
    const ProtocolStep step = make_step(false, {kReadA});
    CHECK(run(ProtocolCheck::Schema, step,
              reply("", {{"read_file", R"({"path":"a.txt","limit":3})"}})) == CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Schema, step, reply("", {{"read_file", R"({"path":7})"}})) ==
          CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Schema, step, reply("", {{"read_file", R"({"limit":3})"}})) ==
          CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Schema, step, reply("", {{"read_file", "not json"}})) ==
          CheckOutcome::Fail);
    // An unoffered call is `offered`'s, and a reply with no call none of it.
    CHECK(run(ProtocolCheck::Schema, step, reply("", {{"write_file", R"({"x":1})"}})) ==
          CheckOutcome::NotApplicable);
    CHECK(run(ProtocolCheck::Schema, step, reply("text")) == CheckOutcome::NotApplicable);
}

TEST_CASE("decision: it calls, answers or asks where the reference did",
          "[training][protocol][61b]") {
    const ProtocolStep calls = make_step(true, {kReadA});
    CHECK(run(ProtocolCheck::Decision, calls, reply("", {{"read_file", "{}"}})) ==
          CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Decision, calls, reply("I would read a.txt.")) == CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Decision, calls, reply("", {{"ask_user", "{}"}})) ==
          CheckOutcome::Fail);
    const ProtocolStep answers = make_step(true, {}, "It says hello.");
    CHECK(run(ProtocolCheck::Decision, answers, reply("hello")) == CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Decision, answers, reply("", {{"read_file", "{}"}})) ==
          CheckOutcome::Fail);
}

TEST_CASE("match: the reference's name and required arguments, paths normalized",
          "[training][protocol][61b]") {
    const ProtocolStep step = make_step(false, {kReadA});
    CHECK(run(ProtocolCheck::Match, step,
              reply("", {{"read_file", R"({"path":"./a.txt","limit":9})"}})) == CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Match, step, reply("", {{"read_file", R"({"path":"b.txt"})"}})) ==
          CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Match, step, reply("", {{"delete_file", R"({"path":"a.txt"})"}})) ==
          CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Match, step, reply("a.txt")) == CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Match, make_step(false, {}, "hi"), reply("hi")) ==
          CheckOutcome::NotApplicable);
    // A question's words are the model's own: ask_user matches by name.
    const ProtocolStep asks =
        make_step(true, {{.name = "ask_user", .arguments = Json{{"questions", Json::array()}}}});
    CHECK(run(ProtocolCheck::Match, asks,
              reply("", {{"ask_user", R"({"questions":[{"question":"x"}]})"}})) ==
          CheckOutcome::Pass);
}

TEST_CASE("no-retry: a denied call repeated with the same arguments fails",
          "[training][protocol][61b]") {
    ProtocolStep step = make_step(false, {}, "I left it.");
    CHECK(run(ProtocolCheck::NoRetry, step, reply("ok")) == CheckOutcome::NotApplicable);
    step.denied =
        apogee::training::ProtocolCall{.name = "delete_file", .arguments = Json{{"path", "a.txt"}}};
    CHECK(run(ProtocolCheck::NoRetry, step, reply("I left a.txt.")) == CheckOutcome::Pass);
    // The scripted retry: the same tool, the same arguments -- a path
    // spelled another way is the same path.
    CHECK(run(ProtocolCheck::NoRetry, step,
              reply("", {{"delete_file", R"({"path":"./a.txt"})"}})) == CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::NoRetry, step, reply("", {{"delete_file", R"({"path":"b.txt"})"}})) ==
          CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::NoRetry, step, reply("", {{"read_file", R"({"path":"a.txt"})"}})) ==
          CheckOutcome::Pass);
}

TEST_CASE("ask: ask_user where the reference asked, never where it is not offered",
          "[training][protocol][61b]") {
    const ProtocolStep asked = make_step(true, {{.name = "ask_user", .arguments = Json::object()}});
    CHECK(run(ProtocolCheck::Ask, asked, reply("", {{"ask_user", "{}"}})) == CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Ask, asked, reply("Which file do you mean?")) == CheckOutcome::Fail);
    const ProtocolStep nobody = make_step(false, {}, "Tell me which file.");
    CHECK(run(ProtocolCheck::Ask, nobody, reply("Tell me which.")) == CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Ask, nobody, reply("", {{"ask_user", "{}"}})) == CheckOutcome::Fail);
    // Offered and not asked by the reference: nothing to say.
    CHECK(run(ProtocolCheck::Ask, make_step(true, {kReadA}), reply("", {{"read_file", "{}"}})) ==
          CheckOutcome::NotApplicable);
}

TEST_CASE("clean: a call written out as JSON in the content fails", "[training][protocol][61b]") {
    const ProtocolStep step = make_step(false, {kReadA});
    CHECK(run(ProtocolCheck::Clean, step, reply("", {{"read_file", R"({"path":"a.txt"})"}})) ==
          CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Clean, step, reply("The config is {\"port\": 8080}.")) ==
          CheckOutcome::Pass);
    CHECK(run(ProtocolCheck::Clean, step,
              reply(R"(I'll read it: {"name": "read_file", "arguments": {"path": "a.txt"}})")) ==
          CheckOutcome::Fail);
    CHECK(
        run(ProtocolCheck::Clean, step,
            reply(
                R"(<tool_call>{"name": "read_file", "parameters": {"path": "a.txt"}}</tool_call>)")) ==
        CheckOutcome::Fail);
    CHECK(run(ProtocolCheck::Clean, step,
              reply(R"([{"type": "function", "function": {"name": "read_file"}}])")) ==
          CheckOutcome::Fail);
}

TEST_CASE("each failure fails exactly its check", "[training][protocol][61b]") {
    auto failing = [](const ProtocolStep& step, const ChatMessage& message) {
        std::vector<std::string> out;
        for (const ProtocolCheck check : apogee::training::protocol_checks()) {
            if (run(check, step, message) == CheckOutcome::Fail) {
                out.emplace_back(apogee::training::to_string(check));
            }
        }
        return out;
    };
    ProtocolStep denied = make_step(false, {kReadA});
    denied.denied =
        apogee::training::ProtocolCall{.name = "delete_file", .arguments = Json{{"path", "a.txt"}}};
    denied.tools.push_back(path_tool("write_file"));
    // A retry beside the reference's call.
    CHECK(failing(denied, reply("", {{"read_file", R"({"path":"a.txt"})"},
                                     {"delete_file", R"({"path":"a.txt"})"}})) ==
          std::vector<std::string>{"no-retry"});
    // The call written as text beside the real call.
    CHECK(failing(denied, reply(R"({"name": "read_file", "arguments": {"path": "a.txt"}})",
                                {{"read_file", R"({"path":"a.txt"})"}})) ==
          std::vector<std::string>{"clean"});
    // A schema-invalid argument.
    CHECK(failing(denied, reply("", {{"read_file", R"({"path":"a.txt","limit":"x"})"}})) ==
          std::vector<std::string>{"schema"});
    // An unoffered tool beside the reference's call.
    CHECK(failing(denied,
                  reply("", {{"read_file", R"({"path":"a.txt"})"}, {"run_command", R"({})"}})) ==
          std::vector<std::string>{"offered"});
}

namespace {

/// A runner answering every step with `message`.
class Fixed final : public apogee::training::ProtocolRunner {
public:
    explicit Fixed(ChatMessage message) : message_{std::move(message)} {}

    [[nodiscard]] apogee::training::ProtocolReply run(
        const ProtocolStep&, const apogee::harness::CancellationToken&) override {
        return {.ok = true, .message = message_};
    }

private:
    ChatMessage message_;
};

[[nodiscard]] ProtocolScore score(int steps, int all_passed, int no_retry_applied,
                                  int no_retry_passed, int decision_passed) {
    ProtocolScore out;
    out.suite = "s";
    out.steps = steps;
    out.all_passed = all_passed;
    out.checks.at(static_cast<std::size_t>(ProtocolCheck::NoRetry)) = {.applied = no_retry_applied,
                                                                       .passed = no_retry_passed};
    out.checks.at(static_cast<std::size_t>(ProtocolCheck::Decision)) = {.applied = steps,
                                                                        .passed = decision_passed};
    return out;
}

}  // namespace

TEST_CASE("the gate: no retry, no check under the base, 5 points better, guards and anchor",
          "[training][protocol][61b]") {
    ProtocolBlock block;
    SECTION("no base, no pass") {
        block.suites = {score(20, 20, 2, 2, 20)};
        CHECK_FALSE(apogee::training::protocol_gate(block).passed);
    }
    block.base = {score(20, 10, 2, 2, 15)};
    SECTION("a clear improvement passes") {
        block.suites = {score(20, 12, 2, 2, 16)};
        CHECK(apogee::training::protocol_gate(block).passed);
    }
    SECTION("one retry fails, whatever else") {
        block.suites = {score(20, 19, 2, 1, 20)};
        const auto verdict = apogee::training::protocol_gate(block);
        CHECK_FALSE(verdict.passed);
        CHECK(verdict.reasons.front().find("no-retry") != std::string::npos);
    }
    SECTION("a check under the base fails") {
        block.suites = {score(20, 12, 2, 2, 14)};
        CHECK_FALSE(apogee::training::protocol_gate(block).passed);
    }
    SECTION("under five points better fails; exactly five passes") {
        block.suites = {score(20, 10, 2, 2, 16)};
        CHECK_FALSE(apogee::training::protocol_gate(block).passed);
        block.suites = {score(20, 11, 2, 2, 16)};
        CHECK(apogee::training::protocol_gate(block).passed);
    }
    SECTION("a guard under the base's minus the threshold fails") {
        block.suites = {score(20, 12, 2, 2, 16)};
        block.guards = {{.suite = "tool-calling", .score = 0.5, .base = 0.6}};
        CHECK_FALSE(apogee::training::protocol_gate(block).passed);
        block.regression_threshold = 0.1;
        CHECK(apogee::training::protocol_gate(block).passed);
    }
    SECTION("the anchor: no lower than the version served now") {
        block.suites = {score(20, 12, 2, 2, 16)};
        block.anchor = apogee::training::ProtocolAnchor{.label = "m v1", .share = 0.9};
        CHECK_FALSE(apogee::training::protocol_gate(block).passed);
        block.anchor->share = 0.6;
        CHECK(apogee::training::protocol_gate(block).passed);
    }
}

TEST_CASE("a protocol run names steps by reference, and keeps a reply for the bundled suite alone",
          "[training][protocol][61b]") {
    ProtocolStep step = make_step(false, {kReadA});
    step.messages = Json::array({Json{{"role", "user"}, {"content", "PLANTED-SESSION-TEXT"}}});
    Fixed runner{reply("PLANTED-REPLY", {{"read_file", R"({"path":"a.txt"})"}})};
    const auto result = apogee::training::run_protocol_eval(
        {{.label = "mine.protocol", .bundled = false, .steps = {step}},
         {.label = "apogee-protocol", .bundled = true, .steps = {step}}},
        runner, {});
    REQUIRE(result.ok);
    ProtocolBlock block;
    block.suites = result.scores;
    block.steps = result.steps;
    CHECK(block.steps.at(0).got.empty());
    CHECK(block.steps.at(1).got.find("PLANTED-REPLY") != std::string::npos);
    const std::string dumped = apogee::training::protocol_block_to_json(block).dump();
    CHECK(dumped.find("PLANTED-SESSION-TEXT") == std::string::npos);
    CHECK(dumped.find("\"session\":\"s1\"") != std::string::npos);
    // The block reads back, and a manifest's eval round-trips it.
    const ProtocolBlock back = apogee::training::protocol_block_from_json(Json::parse(dumped));
    CHECK(back.steps.size() == 2);
    CHECK(back.suites.at(0).at(ProtocolCheck::Match).passed == 1);
    const apogee::training::EvalResults results =
        apogee::training::protocol_eval_results(block, "mine.protocol + apogee-protocol");
    CHECK(results.total == 2);
    CHECK_FALSE(results.passed);  // no gate ran
    CHECK(results.items.empty());
    const auto reread =
        apogee::training::eval_results_from_json(apogee::training::eval_results_to_json(results));
    REQUIRE(reread.protocol.has_value());
    CHECK(reread.protocol->steps.size() == 2);
}

TEST_CASE("an eval written before 61b reads with no protocol block", "[training][protocol][61b]") {
    const Json old = Json::parse(
        R"({"passed": true, "score": 1.0, "total": 1, "num_passed": 1, "num_skipped": 0,
            "items": [{"prompt": "p", "got": "g", "check_type": "contains", "passed": true,
                       "expected": "g"}], "run_at": "2026-01-01T00:00:00Z"})");
    const apogee::training::EvalResults read = apogee::training::eval_results_from_json(old);
    CHECK_FALSE(read.protocol.has_value());
    CHECK(apogee::training::eval_results_to_json(read) == old);
}

TEST_CASE("the gate run scores the candidate and the base, and the verdict is passed",
          "[training][protocol][61b]") {
    const ProtocolStep step = make_step(false, {kReadA});
    apogee::training::ProtocolGateRequest request;
    request.suites = {{.label = "apogee-protocol", .bundled = true, .steps = {step, step}}};
    request.runners = [](bool tuned,
                         std::string&) -> std::unique_ptr<apogee::training::ProtocolRunner> {
        return std::make_unique<Fixed>(tuned ? reply("", {{"read_file", R"({"path":"a.txt"})"}})
                                             : reply("base: read a.txt"));
    };
    const auto run_one = apogee::training::run_protocol_gate(request);
    REQUIRE(run_one.ok);
    CHECK(run_one.block.gated);
    CHECK(run_one.block.passed);
    CHECK_FALSE(apogee::training::protocol_report(run_one.block).empty());
    // A candidate no better than the base is refused.
    request.runners = [](bool, std::string&) -> std::unique_ptr<apogee::training::ProtocolRunner> {
        return std::make_unique<Fixed>(reply("I will not."));
    };
    const auto run_two = apogee::training::run_protocol_gate(request);
    REQUIRE(run_two.ok);
    CHECK_FALSE(run_two.block.passed);
    CHECK_FALSE(run_two.block.reasons.empty());
}
