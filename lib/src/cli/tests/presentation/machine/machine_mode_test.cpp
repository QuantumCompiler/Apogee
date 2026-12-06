#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "agent/tool_definition.h"
#include "agentloop/embed_func.h"
#include "agentloop/loop.h"
#include "agentloop/recall.h"
#include "agentloop/structured.h"
#include "agentloop/tool_selection.h"
#include "audit/audit.h"
#include "backends/llamacpp.h"
#include "backends/mock.h"
#include "cli/chat_attachments.h"
#include "cli/chat_recall.h"
#include "cli/chat_turn.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/provider.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "httpserver/admin_audit.h"
#include "logger/session.h"
#include "machine/driver_input.h"
#include "machine/json_reporter.h"
#include "machine/protocol.h"
#include "operations/collections.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_llama.h"
#include "support/schema_subset.h"
#include "tasks/ledger.h"
#include "tasks/task.h"
#include "tasks/view.h"
#include "tools/toolsets.h"
#include "transport/jsonl_framer.h"

/// Machine mode: the JSONL protocol a GUI drives Apogee over.
///
/// The suite is shaped by one idea from the vendor-CLI work: Apogee is now on
/// **both sides** of this kind of protocol. Every discipline it demands of the
/// CLIs it drives — a framing-safe stream, diagnostics off stdout, tolerance of
/// unknown event types — it owes its own consumers. So the adversarial
/// chunk-size replay that guards the claude and codex parsers guards this
/// emitter too, from the driver's side.
namespace {

using apogee::commands::DriverMessage;
using apogee::commands::JsonReporter;

/// Every line a run produced, as parsed JSON.
[[nodiscard]] std::vector<nlohmann::json> events(const std::string& stream) {
    std::vector<nlohmann::json> out;
    for (const std::string& line : apogee::backends::split_lines(stream)) {
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
        REQUIRE_FALSE(parsed.is_discarded());
        out.push_back(parsed);
    }
    return out;
}

[[nodiscard]] std::vector<std::string> types(const std::string& stream) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events(stream)) {
        out.push_back(event.value("type", std::string{}));
    }
    return out;
}

/// Drives a reporter through a representative turn.
void one_turn(JsonReporter& reporter) {
    reporter.begin_session("test-model", {});
    reporter.on_thinking();
    reporter.on_thinking_token("reasoning about it");
    reporter.on_tool_status("fetch_url https://example.test");
    reporter.on_clear_status();
    reporter.on_answer_start();
    reporter.on_answer_token("Hello");
    reporter.on_answer_token(", world");
    reporter.on_answer_end();

    apogee::harness::ChatResponse response;
    response.message = apogee::harness::ChatMessage::assistant("Hello, world");
    response.model = "test-model";
    response.usage.prompt_tokens = 12;
    response.usage.completion_tokens = 3;
    reporter.emit_result(response);
}

}  // namespace

TEST_CASE("every emitted line is a JSON object with a type", "[commands][machine]") {
    // The protocol's floor. A driver's parser reads line-oriented JSON, so one
    // stray line of prose breaks it -- which is exactly the failure Apogee
    // guards against when consuming other CLIs.
    std::ostringstream out;
    JsonReporter reporter{out};
    one_turn(reporter);

    const std::vector<nlohmann::json> seen = events(out.str());
    REQUIRE_FALSE(seen.empty());
    for (const nlohmann::json& event : seen) {
        CHECK(event.is_object());
        CHECK(event.contains("type"));
        CHECK(event.at("type").is_string());
    }
}

TEST_CASE("the event vocabulary mirrors the Reporter seam", "[commands][machine]") {
    // One event type per Reporter method, nothing invented. A second vocabulary
    // would be a second thing to keep in sync, and the first time it drifted a
    // driver would see an event the terminal never shows -- or miss one it
    // does.
    std::ostringstream out;
    JsonReporter reporter{out};
    one_turn(reporter);

    CHECK(types(out.str()) == std::vector<std::string>{"session", "thinking", "thinking_delta",
                                                       "tool_status", "answer_start",
                                                       "answer_delta", "answer_delta", "answer_end",
                                                       "result"});
}

TEST_CASE("the session event carries a protocol version", "[commands][machine]") {
    // Versioned so a driver can refuse a stream it does not understand. Adding
    // an event type does NOT bump it -- drivers must ignore unknown types, so
    // an addition is compatible by construction.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {});

    const nlohmann::json session = events(out.str()).front();
    CHECK(session.at("type") == "session");
    CHECK(session.at("protocol_version") == apogee::commands::kMachineProtocolVersion);
    CHECK(session.at("model") == "m");
}

TEST_CASE("a side call is a tool_status line, and no new event type",
          "[commands][machine][side-call]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    apogee::agentloop::SideCall call{.role = "rerank", .detail = "judging 12 results with judge"};
    reporter.on_side_call(call);
    call.done = true;
    reporter.on_side_call(call);
    const std::vector<nlohmann::json> all = events(out.str());
    REQUIRE(all.size() == 1);
    CHECK(all[0].at("type") == "tool_status");
    CHECK(all[0].at("text") == "rerank — judging 12 results with judge");
}

TEST_CASE("what a turn recalled is a memory event, and nothing when it recalled nothing",
          "[commands][machine][recall]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_recall({}, 0);
    reporter.on_recall({{.id = "20261019-142233-a1b2c3",
                         .name = "asyncio timeouts in the scraper",
                         .updated = "2026-10-19T14:40:02Z"},
                        {.id = "20261018-090000-d4e5f6", .name = "", .updated = "2026-10-18"}},
                       1);
    reporter.on_recall({}, 2);
    const std::vector<nlohmann::json> all = events(out.str());
    REQUIRE(all.size() == 2);
    CHECK(all[0].at("type") == "memory");
    CHECK(all[0].at("chats") == 2);
    CHECK(all[0].at("decisions") == 1);
    // Which chats (52a), in the order sent, each linkable by its id.
    CHECK(all[0].at("sessions") ==
          nlohmann::json::parse(R"([{"id":"20261019-142233-a1b2c3",)"
                                R"("name":"asyncio timeouts in the scraper",)"
                                R"("updated":"2026-10-19T14:40:02Z"},)"
                                R"({"id":"20261018-090000-d4e5f6","name":"",)"
                                R"("updated":"2026-10-18"}])"));
    // Decisions alone: the event as it always was, no sessions.
    CHECK(all[1].dump() == R"({"chats":0,"decisions":2,"type":"memory"})");
}

TEST_CASE("the excerpts a turn sent are a sources event, and nothing when none were",
          "[commands][machine][sources]") {
    // 52a: what was sent, in order, each score beside its retriever -- the
    // golden a driver numbers its citations from.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_sources({});
    reporter.on_sources({{.file = "report.pdf",
                          .pages = std::array<std::int64_t, 2>{41, 42},
                          .score = 0.81,
                          .retriever = "vector"},
                         {.file = "notes.md",
                          .lines = std::array<std::int64_t, 2>{12, 40},
                          .score = 0.5,
                          .retriever = "lexical"},
                         {.file = "talk.mp4",
                          .times = std::array<double, 2>{270.0, 300.0},
                          .score = 0.25,
                          .retriever = "hybrid"},
                         {.file = "docs/a.md", .score = 0.75, .retriever = "lexical"}});
    CHECK(out.str() ==
          R"({"sources":[{"file":"report.pdf","pages":[41,42],"retriever":"vector","score":0.81},)"
          R"({"file":"notes.md","lines":[12,40],"retriever":"lexical","score":0.5},)"
          R"({"file":"talk.mp4","retriever":"hybrid","score":0.25,"times":[270.0,300.0]},)"
          R"({"file":"docs/a.md","retriever":"lexical","score":0.75}],"type":"sources"})"
          "\n");
}

TEST_CASE("a job's events: its versions first, unknowns left out, scenes only in a composition",
          "[commands][machine][job]") {
    // 52b: one family across the four verbs, each shape pinned.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_job("video compose");
    reporter.emit_stage(2, 3, "quantize to Q4_K_M", "failed");
    reporter.emit_bytes(64, 0, {}, 0, 0);
    reporter.emit_bytes(64, 128, "a.safetensors", 1, 4);
    reporter.emit_ready("cuda", "bfloat16", "i2v", 0);
    reporter.emit_step(3, 30, 0);
    reporter.emit_frames(49, 832, 480, 2);
    reporter.emit_assembling(49, 0);
    reporter.emit_segment(2, 3, 1.25, 1);
    reporter.emit_scene(2, 5, "rendering");
    reporter.emit_document(nlohmann::json{{"object", "video.project"}, {"status", "done"}});
    const std::vector<std::string> expected{
        R"({"protocol_version":1,"schema":")" +
            std::string{apogee::commands::kMachineSchemaVersion} +
            R"(","type":"job","verb":"video compose"})",
        R"({"count":3,"index":2,"label":"quantize to Q4_K_M","state":"failed","type":"stage"})",
        R"({"done":64,"type":"bytes"})",
        R"({"count":4,"done":64,"file":"a.safetensors","index":1,"total":128,"type":"bytes"})",
        R"({"device":"cuda","dtype":"bfloat16","mode":"i2v","type":"ready"})",
        R"({"step":3,"steps":30,"type":"step"})",
        R"({"frames":49,"height":480,"scene":2,"type":"frames","width":832})",
        R"({"frames":49,"type":"assembling"})",
        R"({"index":2,"of":3,"scene":1,"seconds":1.25,"type":"segment"})",
        R"({"scene":2,"scenes":5,"state":"rendering","type":"scene"})",
        R"({"document":{"object":"video.project","status":"done"},"type":"document"})"};
    std::vector<std::string> lines;
    std::istringstream in{out.str()};
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    CHECK(lines == expected);
}

TEST_CASE("a training run's events: a pipeline's stage in its manifest's words, a tick, a pass",
          "[commands][machine][job][train]") {
    // 55h: the pipeline's fields ride `stage` only where they say something;
    // a tick's total only when the trainer said it; a pass is its line and
    // its state.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_stage(1, 2, "a", "pending", "pipe-20261025-120000");
    reporter.emit_stage(1, 2, "a", "evaluating", "pipe-20261025-120000", "pipe-20261025-120000-s0");
    reporter.emit_stage(1, 2, "a", "passed", "pipe-20261025-120000", "pipe-20261025-120000-s0",
                        0.5);
    reporter.emit_stage(1, 2, "a", "passed", "pipe-20261025-120000", "pipe-20261025-120000-s0",
                        0.0);
    reporter.emit_iteration(10, 600, 1.5, 0.0001, 2.5, 1);
    reporter.emit_iteration(3, 0, 1.5, 0.0001, 2.5, 0);
    reporter.emit_pass("collecting", "[cycle] directory: 1 file(s) in /q");
    const std::vector<std::string> expected{
        R"({"count":2,"index":1,"label":"a","pipeline_run_id":"pipe-20261025-120000","state":"pending","type":"stage"})",
        R"({"count":2,"index":1,"label":"a","pipeline_run_id":"pipe-20261025-120000","run_id":"pipe-20261025-120000-s0","state":"evaluating","type":"stage"})",
        R"({"count":2,"cumulative_score":0.5,"index":1,"label":"a","pipeline_run_id":"pipe-20261025-120000","run_id":"pipe-20261025-120000-s0","state":"passed","type":"stage"})",
        R"({"count":2,"cumulative_score":0.0,"index":1,"label":"a","pipeline_run_id":"pipe-20261025-120000","run_id":"pipe-20261025-120000-s0","state":"passed","type":"stage"})",
        R"({"iteration":10,"iterations":600,"loss":1.5,"lr":0.0001,"stage":1,"throughput":2.5,"type":"iteration"})",
        R"({"iteration":3,"loss":1.5,"lr":0.0001,"throughput":2.5,"type":"iteration"})",
        R"({"state":"collecting","text":"[cycle] directory: 1 file(s) in /q","type":"pass"})"};
    std::vector<std::string> lines;
    std::istringstream in{out.str()};
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    CHECK(lines == expected);
}

TEST_CASE("a job's format words: json only for a verb with a document",
          "[commands][machine][job]") {
    using apogee::commands::JobFormat;
    CHECK(apogee::commands::job_format_from_string("stream-json") == JobFormat::StreamJson);
    CHECK(apogee::commands::job_format_from_string("json") == JobFormat::Json);
    CHECK(apogee::commands::job_format_from_string("") == JobFormat::Text);
    CHECK_FALSE(apogee::commands::job_format_from_string("jsonl").has_value());
    CHECK(apogee::commands::job_format_names(true) ==
          std::vector<std::string_view>{"text", "json", "stream-json"});
    CHECK(apogee::commands::job_format_names(false) ==
          std::vector<std::string_view>{"text", "stream-json"});
}

TEST_CASE("a file writer's permission question carries its diff as detail",
          "[commands][machine][permission][diff]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    const std::string diff = "--- a/x\n+++ b/x\n@@ -1 +1 @@\n-a\n+b\n";
    apogee::agent::GateRequest request{"edit_file", "x", diff};
    request.edits = true;
    reporter.emit_permission_question(request);
    const nlohmann::json event = nlohmann::json::parse(out.str());
    CHECK(event["tool"] == "edit_file");
    CHECK(event["detail"] == diff);
    CHECK_FALSE(event.contains("outbound"));
}

TEST_CASE("a spent thinking budget is said on a thinking event", "[commands][machine][thinking]") {
    // 26i: an added field on an existing event, so a driver that does not
    // know it reads an ordinary thinking event.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_thinking();
    reporter.on_thinking_budget_reached();
    const std::vector<nlohmann::json> all = events(out.str());
    REQUIRE(all.size() == 2);
    CHECK_FALSE(all[0].contains("budget_reached"));
    CHECK(all[1].at("type") == "thinking");
    CHECK(all[1].at("budget_reached") == true);
}

TEST_CASE("thinking is distinctly typed and never reaches the answer",
          "[commands][machine][thinking]") {
    // The harness-wide rule, enforced at this surface: a driver that drops
    // every thinking* event reconstructs exactly what a terminal user saw, and
    // reasoning never appears in the result text.
    std::ostringstream out;
    JsonReporter reporter{out};
    one_turn(reporter);

    std::string answer;
    std::string thinking;
    std::string result_text;
    for (const nlohmann::json& event : events(out.str())) {
        const std::string type = event.value("type", std::string{});
        if (type == "answer_delta") {
            answer += event.value("text", std::string{});
        } else if (type == "thinking_delta") {
            thinking += event.value("text", std::string{});
        } else if (type == "result") {
            result_text = event.value("text", std::string{});
        }
    }

    CHECK(answer == "Hello, world");
    CHECK(thinking == "reasoning about it");
    CHECK(result_text == "Hello, world");
    CHECK(result_text.find("reasoning") == std::string::npos);
    CHECK(answer.find("reasoning") == std::string::npos);
}

TEST_CASE("the result carries the whole answer and its usage", "[commands][machine]") {
    // So a driver that dropped every delta still has the answer -- the same
    // reason stream_chat returns the complete response as well as streaming it.
    std::ostringstream out;
    JsonReporter reporter{out};
    one_turn(reporter);

    const nlohmann::json result = events(out.str()).back();
    REQUIRE(result.at("type") == "result");
    CHECK(result.at("text") == "Hello, world");
    CHECK(result.at("model") == "test-model");
    CHECK(result.at("usage").at("input_tokens") == 12);
    CHECK(result.at("usage").at("output_tokens") == 3);
}

TEST_CASE("a turn with no usage omits the field rather than reporting zero",
          "[commands][machine]") {
    // Zero means "the provider reported none", which is not the same as "no
    // tokens were used". A driver displaying 0 would be stating a measurement
    // nobody made.
    std::ostringstream out;
    JsonReporter reporter{out};

    apogee::harness::ChatResponse response;
    response.message = apogee::harness::ChatMessage::assistant("hi");
    reporter.emit_result(response);

    CHECK_FALSE(events(out.str()).front().contains("usage"));
}

TEST_CASE("clearing a status emits nothing", "[commands][machine]") {
    // Erasing a transient indicator is a terminal concern; there is nothing to
    // erase in a stream of records. An event for it would put a rendering
    // detail into the protocol.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_clear_status();
    CHECK(out.str().empty());
}

TEST_CASE("empty chunks are not emitted", "[commands][machine]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_answer_token("");
    reporter.on_thinking_token("");
    reporter.on_tool_status("");
    CHECK(out.str().empty());
}

TEST_CASE("text with newlines and quotes survives the round trip", "[commands][machine]") {
    // One object per LINE, so an embedded newline would split one event into
    // two invalid halves. JSON escaping is what prevents that, and it is worth
    // pinning because the failure looks like a framing bug rather than an
    // encoding one.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.on_answer_token("line one\nline two \"quoted\"\\ and a backslash");

    const std::vector<nlohmann::json> seen = events(out.str());
    REQUIRE(seen.size() == 1);
    CHECK(seen.front().at("text") == "line one\nline two \"quoted\"\\ and a backslash");
}

namespace {

/// U+FFFD, the replacement character, as UTF-8.
constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

/// A backend that says its reasoning and its answer in exactly the pieces it
/// is given: cut wherever a token or a pipe read ends, which is anywhere --
/// llama.cpp says a byte-fallback token one byte at a time.
class PiecesProvider final : public apogee::harness::LLMProvider {
public:
    std::vector<std::string> thinking;
    std::vector<std::string> answer;

    [[nodiscard]] std::string_view backend_name() const noexcept override {
        return "pieces";
    }

    [[nodiscard]] apogee::harness::ChatResponse chat(
        const apogee::harness::ChatRequest& request,
        const apogee::harness::CancellationToken& cancellation) override {
        apogee::harness::StreamOptions options;
        options.cancellation = cancellation;
        return stream_chat(request, options);
    }

    [[nodiscard]] apogee::harness::ChatResponse stream_chat(
        const apogee::harness::ChatRequest& /*request*/,
        const apogee::harness::StreamOptions& options) override {
        std::string whole;
        for (const std::string& piece : thinking) {
            if (options.on_thinking) {
                options.on_thinking(piece);
            }
        }
        for (const std::string& piece : answer) {
            if (options.on_token) {
                options.on_token(piece);
            }
            whole += piece;
        }
        apogee::harness::ChatResponse response;
        response.message = apogee::harness::ChatMessage::assistant(whole);
        response.model = "pieces-1";
        return response;
    }

    [[nodiscard]] std::vector<apogee::harness::ModelInfo> list_models(
        const apogee::harness::CancellationToken& /*cancellation*/) override {
        return {};
    }
};

/// One machine-mode turn, as `chat --output-format stream-json` runs it: the
/// loop speaking through the reporter, then the turn's `result` from the
/// history it kept. The JSONL it wrote.
[[nodiscard]] std::string machine_turn(std::vector<std::string> thinking,
                                       std::vector<std::string> answer) {
    auto provider = std::make_shared<PiecesProvider>();
    provider->thinking = std::move(thinking);
    provider->answer = std::move(answer);
    apogee::harness::Harness harness{apogee::harness::Config{}};
    harness.register_provider("pieces", provider);
    harness.use_default_router();

    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("pieces", {});
    std::vector<apogee::harness::ChatMessage> history{apogee::harness::ChatMessage::user("hi")};
    apogee::agentloop::Options options;
    options.model = "pieces";
    (void)apogee::agentloop::run(harness, history, options, reporter);
    apogee::harness::ChatResponse response;
    response.message = history.back();
    response.model = "pieces";
    reporter.emit_result(response);
    return out.str();
}

/// The `text` of every event of `type`, in order.
[[nodiscard]] std::vector<std::string> texts(const std::string& stream, std::string_view type) {
    std::vector<std::string> out;
    for (const nlohmann::json& event : events(stream)) {
        if (event.value("type", std::string{}) == type) {
            out.push_back(event.value("text", std::string{}));
        }
    }
    return out;
}

[[nodiscard]] std::string joined(const std::vector<std::string>& pieces) {
    std::string out;
    for (const std::string& piece : pieces) {
        out += piece;
    }
    return out;
}

}  // namespace

TEST_CASE("a character split across streamed pieces reaches the driver whole",
          "[commands][machine][utf8]") {
    // A valid é cut between two pieces, in the reasoning and in the answer:
    // each delta used to be written as it came, and half a character is not
    // JSON -- the session died mid-turn. Every line parses, each delta is
    // whole text, and the deltas add up to the answer the result carries.
    std::string stream;
    REQUIRE_NOTHROW(stream =
                        machine_turn({"r\xC3", "\xA9sum\xC3", "\xA9"}, {"caf\xC3", "\xA9 ok"}));
    CHECK(joined(texts(stream, "thinking_delta")) == "r\xC3\xA9sum\xC3\xA9");
    CHECK(joined(texts(stream, "answer_delta")) == "caf\xC3\xA9 ok");
    REQUIRE(texts(stream, "result").size() == 1);
    CHECK(texts(stream, "result").front() == "caf\xC3\xA9 ok");
}

TEST_CASE("a stream that ends inside a character ends in U+FFFD, and the result says the same",
          "[commands][machine][utf8]") {
    // llama.cpp stopping at max_tokens halfway through a character: the last
    // delta is the replacement character, and the result -- what history,
    // the session file and a task's ledger keep -- is the same text.
    std::string stream;
    REQUIRE_NOTHROW(stream = machine_turn({"hm\xE2\x80"}, {"caf\xC3"}));
    const std::string replaced = "caf" + std::string{kReplacement};
    CHECK(joined(texts(stream, "thinking_delta")) == "hm" + std::string{kReplacement});
    const std::vector<std::string> deltas = texts(stream, "answer_delta");
    CHECK(joined(deltas) == replaced);
    REQUIRE_FALSE(deltas.empty());
    CHECK(deltas.back() == kReplacement);
    REQUIRE(texts(stream, "result").size() == 1);
    CHECK(texts(stream, "result").front() == replaced);
}

TEST_CASE("an event whose text is not UTF-8 is written, never thrown",
          "[commands][machine][utf8]") {
    // A notice or an error can carry bytes no model wrote -- a vendor CLI's
    // stderr tail cut at a byte bound, a Latin-1 name -- and the writer used
    // to throw on them, ending the session over a notice. Each is one line of
    // JSON with U+FFFD where the bytes were not text; valid text is unchanged.
    std::ostringstream out;
    JsonReporter reporter{out};
    REQUIRE_NOTHROW(reporter.on_notice("stderr: caf\xE9"));
    REQUIRE_NOTHROW(reporter.emit_error("ollama: \xE2\x80"));
    REQUIRE_NOTHROW(reporter.on_notice("caf\xC3\xA9"));
    std::istringstream lines{out.str()};
    std::vector<nlohmann::json> events;
    for (std::string line; std::getline(lines, line);) {
        REQUIRE_NOTHROW(events.push_back(nlohmann::json::parse(line)));
    }
    REQUIRE(events.size() == 3);
    CHECK(events[0].dump().find("caf" + std::string{kReplacement}) != std::string::npos);
    CHECK(events[1].dump().find("ollama: " + std::string{kReplacement}) != std::string::npos);
    CHECK(events[2].dump().find("caf\xC3\xA9") != std::string::npos);
}

TEST_CASE("a driver reading at any chunk size sees the same events",
          "[commands][machine][replay]") {
    // The adversarial replay, from the DRIVER's side. Apogee demands this of
    // the CLIs it consumes; it owes the same to whoever consumes it. One byte
    // at a time is the case that puts a boundary between every pair of bytes.
    std::ostringstream out;
    JsonReporter reporter{out};
    one_turn(reporter);
    const std::string stream = out.str();

    const std::vector<std::string> whole = types(stream);
    REQUIRE_FALSE(whole.empty());

    for (const std::size_t chunk :
         {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{4096}}) {
        INFO("chunk " << chunk);
        std::vector<std::string> seen;
        apogee::backends::JsonlFramer framer;
        const auto handle = [&seen](std::string_view line) {
            const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, false);
            if (!parsed.is_discarded()) {
                seen.push_back(parsed.value("type", std::string{}));
            }
        };
        for (std::size_t offset = 0; offset < stream.size(); offset += chunk) {
            framer.feed(stream.substr(offset, std::min(chunk, stream.size() - offset)), handle);
        }
        framer.flush(handle);
        CHECK(seen == whole);
    }
}

TEST_CASE("driver input parses user turns and answers", "[commands][machine][input]") {
    const DriverMessage user =
        apogee::commands::parse_driver_line(R"({"type":"user","text":"what is 2+2?"})");
    CHECK(user.kind == DriverMessage::Kind::User);
    CHECK(user.text == "what is 2+2?");

    const DriverMessage answer =
        apogee::commands::parse_driver_line(R"({"type":"answer","text":"yes"})");
    CHECK(answer.kind == DriverMessage::Kind::Answer);
    CHECK(answer.text == "yes");
}

TEST_CASE("an unrecognised driver line is ignored, never fatal", "[commands][machine][input]") {
    // The tolerance this protocol asks of drivers, applied in the other
    // direction: a driver sending something this build does not know must not
    // kill the session.
    for (const std::string_view line : {R"({"type":"invented_next_year"})", R"({"no":"type"})",
                                        "not json at all", "", "[1,2,3]", R"({"type":"user")"}) {
        INFO(line);
        CHECK(apogee::commands::parse_driver_line(line).kind == DriverMessage::Kind::Unknown);
    }
}

TEST_CASE("the output format round-trips through its name", "[commands][machine]") {
    using apogee::commands::output_format_from_string;
    using apogee::commands::OutputFormat;

    CHECK(output_format_from_string("text") == OutputFormat::Text);
    CHECK(output_format_from_string("stream-json") == OutputFormat::StreamJson);
    // Empty means the default, so a caller need not special-case an unset flag.
    CHECK(output_format_from_string("") == OutputFormat::Text);
    CHECK_FALSE(output_format_from_string("json").has_value());
    CHECK_FALSE(output_format_from_string("STREAM-JSON").has_value());

    CHECK(to_string(OutputFormat::StreamJson) == "stream-json");
    CHECK(to_string(OutputFormat::Text) == "text");
}

TEST_CASE("an error is a machine-readable event", "[commands][machine]") {
    // So a driver need not scrape prose off stderr to know a turn failed.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_error("no usable backend is configured");

    const nlohmann::json error = events(out.str()).front();
    CHECK(error.at("type") == "error");
    CHECK(error.at("message") == "no usable backend is configured");
}

namespace {

/// A question with one answer expected.
[[nodiscard]] apogee::agentloop::QuestionRequest one_question() {
    apogee::agentloop::QuestionRequest request;
    apogee::agentloop::Question question;
    question.header = "Overwrite";
    question.question = "The file already exists. Overwrite it?";
    question.options = {{"Yes", "Replace the current contents"}, {"No", "Leave the file alone"}};
    request.questions.push_back(question);
    return request;
}

}  // namespace

TEST_CASE("a question reaches the driver with its options intact", "[commands][machine][ask]") {
    // ask_user rides the protocol so a driving GUI renders a native dialog.
    // The alternative -- a terminal-only AskFn -- would leave the tool
    // silently unavailable on the one surface built for a real UI.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_question(one_question());

    const nlohmann::json event = events(out.str()).front();
    REQUIRE(event.at("type") == "question");
    const nlohmann::json& question = event.at("questions").at(0);
    CHECK(question.at("header") == "Overwrite");
    CHECK(question.at("multi_select") == false);
    CHECK(question.at("options").size() == 2);
    CHECK(question.at("options").at(0).at("label") == "Yes");
    CHECK(question.at("options").at(1).at("description") == "Leave the file alone");
}

TEST_CASE("the driver's answer comes back through the AskFn", "[commands][machine][ask]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{"{\"type\":\"answer\",\"text\":\"Yes\"}\n"};
    apogee::commands::DriverInput driver{in};

    const apogee::agentloop::Answers answers =
        apogee::commands::make_driver_ask_fn(reporter, driver)(one_question());

    CHECK(answers.values == std::vector<std::string>{"Yes"});
    CHECK(types(out.str()) == std::vector<std::string>{"question"});
}

TEST_CASE("free text is accepted where an option was offered", "[commands][machine][ask]") {
    // The offered options are a convenience, not a constraint on what the user
    // is allowed to say -- the same rule the terminal AskFn follows.
    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{"{\"type\":\"answer\",\"text\":\"only if it is a backup\"}\n"};
    apogee::commands::DriverInput driver{in};

    CHECK(apogee::commands::make_driver_ask_fn(reporter, driver)(one_question()).values ==
          std::vector<std::string>{"only if it is a backup"});
}

TEST_CASE("noise before an answer is skipped, not treated as one", "[commands][machine][ask]") {
    // A driver may not interleave a new user turn into a pending question, and
    // an unknown type must not become the user's answer by accident.
    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{
        "not json\n"
        "{\"type\":\"user\",\"text\":\"a different question\"}\n"
        "{\"type\":\"invented_later\"}\n"
        "{\"type\":\"answer\",\"text\":\"No\"}\n"};
    apogee::commands::DriverInput driver{in};

    CHECK(apogee::commands::make_driver_ask_fn(reporter, driver)(one_question()).values ==
          std::vector<std::string>{"No"});
}

TEST_CASE("a driver that hangs up mid-question fails the turn", "[commands][machine][ask]") {
    // Throwing is what the seam asks for: the loop rolls the half-turn out of
    // history, so nothing dangling is persisted. Fabricating an answer would
    // be worse than failing -- which is why the AskFn is allowed to throw.
    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{""};
    apogee::commands::DriverInput driver{in};

    CHECK_THROWS_AS(apogee::commands::make_driver_ask_fn(reporter, driver)(one_question()),
                    std::runtime_error);
}

TEST_CASE("every question must be answered before the turn resumes", "[commands][machine][ask]") {
    apogee::agentloop::QuestionRequest two = one_question();
    two.questions.push_back(two.questions.front());
    two.questions.back().question = "And overwrite the backup too?";

    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{"{\"type\":\"answer\",\"text\":\"Yes\"}\n"};
    apogee::commands::DriverInput driver{in};

    CHECK_THROWS_AS(apogee::commands::make_driver_ask_fn(reporter, driver)(two),
                    std::runtime_error);
}

namespace {

/// One backend's turns, driven as machine mode drives them -- through the
/// one chat turn, its events on a JsonReporter -- in a throwaway home (57c).
struct DrivenTurns {
    apogee::testing::TempDir home{"machine-failed-turn-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    std::unique_ptr<apogee::harness::Harness> harness;
    apogee::logger::Session session;
    std::ostringstream out;
    JsonReporter reporter{out};
    std::vector<std::string> notices;

    DrivenTurns(const std::string& backend, std::shared_ptr<apogee::harness::LLMProvider> provider,
                const std::string& type) {
        const std::string text = "models:\n  default: " + backend + "\nbackends:\n  " + backend +
                                 ":\n    type: " + type + "\n" +
                                 (type == "llamacpp" ? "    model_path: /models/test.gguf\n" : "");
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{config_path, std::ios::binary} << text;
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(text, config_path.string()));
        harness->register_provider(backend, std::move(provider));
        harness->use_default_router();
        session.chat_id = "failed-turn";
        session.backend = backend;
    }

    /// One `user` line's turn: what it ended in, as machine mode reads it.
    apogee::commands::ChatTurnResult turn(const std::string& text) {
        return apogee::commands::run_chat_turn(
            *harness, session, text, nullptr, nullptr, nullptr, {}, apogee::commands::ToolGate{},
            reporter, [this](const std::string& line) { notices.push_back(line); },
            apogee::commands::RagSettings{.config_path = config_path}, {}, nullptr, nullptr);
    }

    /// The saved conversation, one line per message.
    [[nodiscard]] std::vector<std::string> saved() const {
        std::vector<std::string> lines;
        for (const apogee::harness::ChatMessage& message :
             apogee::logger::load(session.chat_id, {}).session.messages) {
            lines.push_back(std::string{apogee::harness::to_string(message.role)} + ": " +
                            message.content.plain_text());
        }
        return lines;
    }
};

/// A mock whose first turn fails with `failure`, and whose next answers.
std::shared_ptr<apogee::backends::MockProvider> failing_first(std::function<void()> failure) {
    apogee::backends::MockProvider::Options options;
    options.backend_name = "flaky";
    options.turns = {apogee::backends::MockTurn{.text = "fine"}};
    auto calls = std::make_shared<int>(0);
    options.on_request = [calls,
                          failure = std::move(failure)](const apogee::harness::ChatRequest&) {
        if ((*calls)++ == 0) {
            failure();
        }
    };
    return std::make_shared<apogee::backends::MockProvider>(std::move(options));
}

}  // namespace

TEST_CASE("a provider's failure fails its turn, and the session serves the next",
          "[commands][machine][turns][failure]") {
    // A connection refused reached `main` as a bare transport error: exit 1,
    // no `error` event, every queued line lost -- a regression of 28f's "a
    // failed turn ends in `error`" (57c). The providers throw the entry's
    // ProviderError now; anything else a provider lets out is caught by the
    // turn's backstop. Either way: one error, and the next line is served.
    struct Case {
        std::string_view name;
        std::function<void()> failure;
        std::string said;
    };

    const std::vector<Case> cases{
        {"the entry's provider error",
         [] {
             throw apogee::harness::ProviderError("flaky",
                                                  "request failed: Couldn't connect to server");
         },
         "flaky: request failed: Couldn't connect to server"},
        {"a bare runtime error, the backstop's",
         [] { throw std::runtime_error("a provider that let its own failure out"); },
         "a provider that let its own failure out"},
    };
    for (const Case& c : cases) {
        INFO(c.name);
        DrivenTurns driven{"flaky", failing_first(c.failure), "mock"};

        const apogee::commands::ChatTurnResult first = driven.turn("one");
        CHECK_FALSE(first.completed);
        CHECK_FALSE(first.cancelled);
        CHECK(first.error == c.said);
        CHECK(driven.notices == std::vector<std::string>{c.said});  // the terminal's line

        const apogee::commands::ChatTurnResult second = driven.turn("two");
        CHECK(second.completed);
        CHECK(second.error.empty());
        CHECK(second.run.answer == "fine");

        // Both turns on disk: the failed one's question, never an answer.
        CHECK(driven.saved() ==
              std::vector<std::string>{"user: one", "user: two", "assistant: fine"});
    }
}

TEST_CASE("a llama.cpp context or decode failure fails its turn, and the session lives",
          "[commands][machine][turns][failure][llamacpp]") {
    auto owned = std::make_unique<apogee::testing::FakeLlamaRuntime>();
    owned->eog_token = -1;
    apogee::testing::FakeLlamaRuntime* runtime = owned.get();
    runtime->context_error =
        "llama.cpp: could not create a context for this model with "
        "cache_type q8_0 -- try cache_type: f16";
    apogee::backends::LlamaCppProvider::Options options;
    options.backend_name = "local";
    options.model = "test-model";
    options.model_path = "/models/test.gguf";
    DrivenTurns driven{
        "local",
        std::make_shared<apogee::backends::LlamaCppProvider>(std::move(options), std::move(owned)),
        "llamacpp"};

    // The context refused: the turn fails as the entry's.
    const apogee::commands::ChatTurnResult refused = driven.turn("one");
    CHECK_FALSE(refused.completed);
    CHECK(refused.error == "local: " + runtime->context_error);

    // Room again: the next turn makes its context and answers.
    REQUIRE(runtime->model != nullptr);
    runtime->model->context_error.clear();
    const apogee::commands::ChatTurnResult made = driven.turn("two");
    CHECK(made.completed);
    REQUIRE(runtime->model->contexts.size() == 1);

    // A decode refused mid-prompt: that turn fails, the next reads its whole
    // prompt again from position 0 and answers.
    auto context = runtime->model->contexts.front();
    context->decode_error = "llama.cpp: decode failed (-1)";
    const apogee::commands::ChatTurnResult undecoded = driven.turn("three");
    CHECK_FALSE(undecoded.completed);
    CHECK(undecoded.error == "local: llama.cpp: decode failed (-1)");
    const std::size_t before = context->decodes.size();
    const apogee::commands::ChatTurnResult after = driven.turn("four");
    CHECK(after.completed);
    REQUIRE(context->decodes.size() > before);
    CHECK(context->decodes[before].position == 0);
}

namespace {

/// An embedder that answers -- or, while `hold` is set, waits for its call's
/// token as a hung endpoint does, and throws once it is cancelled (57r).
class HoldingEmbedder final : public apogee::harness::LLMProvider,
                              public apogee::harness::EmbeddingCapable {
public:
    std::atomic<bool> hold{false};
    std::atomic<bool> entered{false};
    std::atomic<bool> saw_cancel{false};

    [[nodiscard]] std::string_view backend_name() const noexcept override {
        return "embedder";
    }

    [[nodiscard]] apogee::harness::ChatResponse chat(
        const apogee::harness::ChatRequest& /*request*/,
        const apogee::harness::CancellationToken& /*cancellation*/) override {
        throw apogee::harness::ProviderError("embedder", "an embedder does not chat");
    }

    [[nodiscard]] apogee::harness::ChatResponse stream_chat(
        const apogee::harness::ChatRequest& request,
        const apogee::harness::StreamOptions& options) override {
        return chat(request, options.cancellation);
    }

    [[nodiscard]] std::vector<apogee::harness::ModelInfo> list_models(
        const apogee::harness::CancellationToken& /*cancellation*/) override {
        return {};
    }

    [[nodiscard]] std::vector<std::vector<float>> embed(
        const std::vector<std::string>& inputs,
        const apogee::harness::CancellationToken& cancellation) override {
        if (hold) {
            entered = true;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
            while (!cancellation.stop_requested() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
            }
            saw_cancel = cancellation.stop_requested();
            cancellation.throw_if_cancelled();
        }
        return inner_.embed(inputs, cancellation);
    }

    [[nodiscard]] std::size_t embedding_dimensions() const noexcept override {
        return inner_.embedding_dimensions();
    }

    [[nodiscard]] std::string embedding_model_name() const override {
        return "held-embed";
    }

    [[nodiscard]] bool embedding_is_metered() const noexcept override {
        return false;
    }

private:
    apogee::backends::MockEmbeddingProvider inner_{"embedder"};
};

/// A chat turn whose calls before its loop -- compaction, the rewrite, the
/// embedding, the rerank judge, recall -- can each be held, cancelled while
/// held, the way a driver's `cancel` reaches it (57r).
struct HeldTurn {
    apogee::testing::TempDir home{"machine-held-turn-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    std::unique_ptr<apogee::harness::Harness> harness;
    std::shared_ptr<apogee::backends::MockProvider> chatty;
    std::shared_ptr<apogee::backends::MockProvider> util;
    std::shared_ptr<HoldingEmbedder> embedder = std::make_shared<HoldingEmbedder>();
    apogee::logger::Session session;
    apogee::commands::RagSettings rag{.config_path = config_path};
    std::ostringstream out;
    JsonReporter reporter{out};
    std::vector<std::string> notices;
    /// What the attachments said, when the turn has them.
    std::vector<std::string> said;

    /// `chatty_extra` is YAML under the chat backend's entry; `util_turns`
    /// what the utility model -- the compactor, rewriter and judge -- says;
    /// `chatty_turns` what the chat model answers.
    HeldTurn(const std::string& chatty_extra, std::vector<apogee::backends::MockTurn> util_turns,
             std::vector<apogee::backends::MockTurn> chatty_turns = {
                 apogee::backends::MockTurn{.text = "the answer"}}) {
        const std::string text =
            "models:\n  default: chatty\n  default_utility: util\n  default_embedding: "
            "embedder\nbackends:\n  chatty:\n    type: mock\n" +
            chatty_extra +
            "  util:\n    type: mock\n  embedder:\n    type: mock\n    embedding_model: "
            "held-embed\n";
        std::filesystem::create_directories(config_path.parent_path());
        std::ofstream{config_path, std::ios::binary} << text;
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(text, config_path.string()));
        apogee::backends::MockProvider::Options answers;
        answers.backend_name = "chatty";
        answers.turns = std::move(chatty_turns);
        chatty = std::make_shared<apogee::backends::MockProvider>(std::move(answers));
        harness->register_provider("chatty", chatty);
        apogee::backends::MockProvider::Options helper;
        helper.backend_name = "util";
        helper.turns = std::move(util_turns);
        util = std::make_shared<apogee::backends::MockProvider>(std::move(helper));
        harness->register_provider("util", util);
        harness->register_provider("embedder", embedder);
        harness->use_default_router();
        session.chat_id = "held-turn";
        session.backend = "chatty";
    }

    /// Ingests `chunks` as the collection `name`, its vectors the embedder's.
    void collection(const std::string& name, const std::vector<std::string>& chunks) const {
        apogee::embedstore::Store store{apogee::commands::collection_path(name)};
        store.replace_source("notes.md", chunks, embedder->embed(chunks, {}));
        store.set_embedding_model(embedder->embedding_model_name(),
                                  static_cast<std::int64_t>(embedder->embedding_dimensions()));
    }

    /// The saved conversation, one line per message, and its counts.
    [[nodiscard]] std::vector<std::string> saved() const {
        const apogee::logger::Session filed =
            apogee::logger::load(session.chat_id, apogee::logger::KnownDependencies{}).session;
        std::vector<std::string> lines;
        for (const apogee::harness::ChatMessage& message : filed.messages) {
            lines.push_back(std::string{apogee::harness::to_string(message.role)} + ": " +
                            message.content.plain_text());
        }
        lines.push_back("turns " + std::to_string(filed.turns) + ", compactions " +
                        std::to_string(filed.compactions));
        return lines;
    }

    struct Ended {
        apogee::commands::ChatTurnResult result;
        bool reached = false;  // the held call was under way when Stop came
        bool in_time = false;  // the turn ended within the wait after it
    };

    /// Runs one turn of `text` on a thread, with a live token cancelled once
    /// `held` says the side call is under way.
    Ended cancel_while(const std::string& text, const std::function<bool()>& held,
                       apogee::commands::ChatRecall* recall = nullptr,
                       apogee::agentloop::ToolSelection* selection = nullptr,
                       apogee::commands::ChatAttachments* attached = nullptr) {
        const apogee::harness::CancellationToken stop =
            apogee::harness::CancellationToken::create();
        std::promise<apogee::commands::ChatTurnResult> done;
        std::future<apogee::commands::ChatTurnResult> ended = done.get_future();
        std::thread turn{[&]() {
            try {
                done.set_value(apogee::commands::run_chat_turn(
                    *harness, session, text, nullptr, selection, nullptr, {},
                    apogee::commands::ToolGate{}, reporter,
                    [this](const std::string& line) { notices.push_back(line); }, rag, {}, attached,
                    recall, stop));
            } catch (...) {
                done.set_exception(std::current_exception());
            }
        }};
        Ended ended_as;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (!held() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ended_as.reached = held();
        stop.cancel();
        // Well inside the held call's own bound: a cancel that did not reach
        // it would leave it holding for seconds more, then answering.
        ended_as.in_time = ended.wait_for(std::chrono::seconds{3}) == std::future_status::ready;
        turn.join();
        ended_as.result = ended.get();
        return ended_as;
    }

    /// One turn of `text`, run to its end on this thread.
    apogee::commands::ChatTurnResult run(const std::string& text,
                                         apogee::commands::ChatAttachments* attached = nullptr) {
        return apogee::commands::run_chat_turn(
            *harness, session, text, nullptr, nullptr, nullptr, {}, apogee::commands::ToolGate{},
            reporter, [this](const std::string& line) { notices.push_back(line); }, rag, {},
            attached, nullptr);
    }

    /// The chat's attachments, as a chat at a terminal keeps them: saved
    /// with the session, every line they say kept in `said`.
    [[nodiscard]] std::unique_ptr<apogee::commands::ChatAttachments> attachments() {
        return std::make_unique<apogee::commands::ChatAttachments>(
            *harness, session, apogee::commands::ChatAttachments::index_for(session.chat_id),
            apogee::commands::ChatAttachments::Hooks{
                .say = [this](const std::string& line, bool) { said.push_back(line); },
                .progress = {},
                .confirm_large = {},
                .save = true,
                .built_in_graph = apogee::harness::AttachmentGraphMethod::Code});
    }

    /// Writes `text` to `name` under the home's `work/`.
    void work_file(const std::string& name, const std::string& text) const {
        const std::filesystem::path path = home.path() / "work" / name;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path, std::ios::binary} << text;
    }

    /// The saved session's attachments.
    [[nodiscard]] std::vector<apogee::logger::Attachment> saved_attachments() const {
        return apogee::logger::load(session.chat_id, apogee::logger::KnownDependencies{})
            .session.attachments;
    }

    /// Whether any message of the chat model's last request holds `needle`.
    [[nodiscard]] bool asked_with(std::string_view needle) const {
        const std::vector<apogee::harness::ChatRequest>& asked = chatty->requests();
        return !asked.empty() &&
               std::ranges::any_of(
                   asked.back().messages, [needle](const apogee::harness::ChatMessage& message) {
                       return message.content.plain_text().find(needle) != std::string::npos;
                   });
    }

    /// No notice says a side call failed or degraded: a cancel is a cancel.
    [[nodiscard]] bool said_only_cancelled() const {
        if (notices.empty() || notices.back() != "cancelled") {
            return false;
        }
        return std::ranges::none_of(notices, [](const std::string& line) {
            for (const std::string_view degraded :
                 {"compaction", "failed", "could not be rewritten", "not a query",
                  "raw retrieval order", "lexical only", "retrieval unavailable"}) {
                if (line.find(degraded) != std::string::npos &&
                    line.find("compacting") == std::string::npos) {
                    return true;
                }
            }
            return false;
        });
    }
};

}  // namespace

TEST_CASE("a cancel during compaction ends the turn at once, and the session is as it was",
          "[commands][machine][turns][cancel][57r]") {
    // The second sweep (57r): compaction was handed no token, so Stop waited
    // for the whole summary -- minutes on a local model near a full window.
    HeldTurn turn{"    context_size: 300\n",
                  {apogee::backends::MockTurn{.text = "never said", .until_cancelled = true}}};
    turn.session.messages = {apogee::harness::ChatMessage::user("first question"),
                             apogee::harness::ChatMessage::assistant(std::string(1200, 'a'))};
    turn.session.turns = 1;
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();
    const apogee::logger::Session in_memory = turn.session;
    const std::size_t cancelled_before = apogee::backends::MockProvider::holds_cancelled();

    const HeldTurn::Ended ended = turn.cancel_while(
        "second question", []() { return apogee::backends::MockProvider::calls_held() > 0; });
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    CHECK_FALSE(ended.result.completed);
    CHECK(apogee::backends::MockProvider::holds_cancelled() == cancelled_before + 1);
    REQUIRE(turn.util->requests().size() == 1);  // the compactor was the call held
    INFO(turn.notices.front());
    CHECK(turn.notices.front().find("compacting with util") != std::string::npos);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
    CHECK(turn.session.messages.size() == in_memory.messages.size());
    CHECK(turn.session.compactions == in_memory.compactions);
}

TEST_CASE(
    "an auto_rag written as a path refuses its turn before any model call, and the next turn runs",
    "[commands][machine][turns][rag][M45]") {
    // CLI-M45: the config's auto_rag is read again every turn, so a path
    // there refuses the turn that would read it -- before compaction, the
    // follow-up's rewrite or the chat model -- and the session stays as the
    // last finished turn left it, serving the next line.
    HeldTurn turn{"    context_size: 300\n", {apogee::backends::MockTurn{.text = "a summary"}}};
    turn.session.messages = {apogee::harness::ChatMessage::user("first question"),
                             apogee::harness::ChatMessage::assistant(std::string(1200, 'a'))};
    turn.session.turns = 1;
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();
    std::string original;
    {
        std::ifstream in{turn.config_path, std::ios::binary};
        original.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
    }
    std::ofstream{turn.config_path, std::ios::binary} << original << "auto_rag: ../foreign\n";
    const auto run = [&turn](const std::string& text) {
        return apogee::commands::run_chat_turn(
            *turn.harness, turn.session, text, nullptr, nullptr, nullptr, {},
            apogee::commands::ToolGate{}, turn.reporter,
            [&turn](const std::string& line) { turn.notices.push_back(line); }, turn.rag, {},
            nullptr, nullptr);
    };
    const apogee::commands::ChatTurnResult refused = run("second question");
    CHECK_FALSE(refused.completed);
    CHECK_FALSE(refused.cancelled);
    CHECK(refused.error ==
          "'../foreign' is not a plain collection name -- from auto_rag in the config; 'apogee "
          "check' names the fix");
    REQUIRE(turn.notices.size() == 1);
    CHECK(turn.notices.front() == refused.error);
    CHECK(turn.util->requests().empty());
    CHECK(turn.chatty->requests().empty());
    CHECK(turn.saved() == before);
    CHECK(turn.session.messages.size() == 2);

    std::ofstream{turn.config_path, std::ios::binary} << original;
    const apogee::commands::ChatTurnResult next = run("second question");
    CHECK(next.completed);
    CHECK(next.error.empty());
    CHECK(turn.chatty->requests().size() == 1);
}

TEST_CASE("a cancel during the follow-up's rewrite ends the turn at once, as it was",
          "[commands][machine][turns][cancel][rag][57r]") {
    HeldTurn turn{"", {apogee::backends::MockTurn{.text = "never said", .until_cancelled = true}}};
    turn.collection("notes", {"Pelicans nest on the coast of Peru."});
    turn.rag.flag_given = true;
    turn.rag.flag_value = "notes";
    turn.session.retriever = "lexical";
    turn.session.messages = {apogee::harness::ChatMessage::user("tell me about pelicans"),
                             apogee::harness::ChatMessage::assistant("They are large birds.")};
    turn.session.turns = 1;
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();

    const HeldTurn::Ended ended = turn.cancel_while(
        "where do they nest?", []() { return apogee::backends::MockProvider::calls_held() > 0; });
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    REQUIRE(turn.util->requests().size() == 1);
    CHECK(turn.util->requests().front().messages.front().content.plain_text().find(
              "standalone search query") != std::string::npos);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
}

TEST_CASE("a cancel during the rewrite that ranks the tools ends the turn at once",
          "[commands][machine][turns][cancel][tool_selection][57r]") {
    // The turn's other rewrite: no collection, but tools enough to select
    // from, restated by the utility model for the ranking.
    HeldTurn turn{"", {apogee::backends::MockTurn{.text = "never said", .until_cancelled = true}}};
    apogee::agentloop::ToolSelection selection{
        std::make_shared<apogee::agentloop::ToolRanker>(
            std::vector<apogee::harness::Tool>{}, std::map<std::string, std::string, std::less<>>{},
            std::nullopt),
        apogee::agentloop::kToolSelectionThreshold + 1};
    REQUIRE(selection.active());
    turn.session.messages = {apogee::harness::ChatMessage::user("open the report"),
                             apogee::harness::ChatMessage::assistant("Opened.")};
    turn.session.turns = 1;
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();

    const HeldTurn::Ended ended = turn.cancel_while(
        "and the second one?", []() { return apogee::backends::MockProvider::calls_held() > 0; },
        nullptr, &selection);
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    REQUIRE(turn.util->requests().size() == 1);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
}

TEST_CASE("a cancel during the rerank judge ends the turn at once, never in raw order",
          "[commands][machine][turns][cancel][rag][rerank][57r]") {
    HeldTurn turn{"", {apogee::backends::MockTurn{.text = "never said", .until_cancelled = true}}};
    turn.collection(
        "notes", {"Pelicans nest on the coast of Peru.", "Pelicans nest in colonies on islands."});
    turn.rag.flag_given = true;
    turn.rag.flag_value = "notes";
    turn.session.retriever = "lexical";
    turn.session.rerank = "util";
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();

    const HeldTurn::Ended ended = turn.cancel_while("where do pelicans nest", []() {
        return apogee::backends::MockProvider::calls_held() > 0;
    });
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    REQUIRE(turn.util->requests().size() == 1);
    CHECK(turn.util->requests().front().messages.front().content.plain_text().find(
              "ranking retrieved passages") != std::string::npos);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
}

TEST_CASE("a cancel during the question's embedding ends the turn at once, never lexical",
          "[commands][machine][turns][cancel][rag][vector][57r]") {
    HeldTurn turn{"", {apogee::backends::MockTurn{.text = "unused"}}};
    turn.collection("notes", {"Pelicans nest on the coast of Peru."});
    turn.rag.flag_given = true;
    turn.rag.flag_value = "notes";
    turn.session.retriever = "vector";
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();
    turn.embedder->hold = true;

    HoldingEmbedder& embedder = *turn.embedder;
    const HeldTurn::Ended ended = turn.cancel_while(
        "where do pelicans nest", [&embedder]() { return embedder.entered.load(); });
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    CHECK(embedder.saw_cancel);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
}

TEST_CASE("a cancel during recall ends the turn at once, from either of its searches",
          "[commands][machine][turns][cancel][recall][57r]") {
    // Recall's search was handed no token at all, and its knowledge search
    // an empty one.
    HeldTurn turn{"", {apogee::backends::MockTurn{.text = "unused"}}};
    std::string reason;
    const std::optional<apogee::agentloop::Embedder> embed =
        apogee::agentloop::resolve_embedder(*turn.harness, turn.harness->config(), {}, reason);
    REQUIRE(embed.has_value());

    SECTION("an earlier chat's summary") {
        apogee::agentloop::RecallIndex index{apogee::harness::recall_index_path(), embed};
        std::string note;
        REQUIRE(index.put(apogee::agentloop::RecallEntry{.chat_id = "earlier",
                                                         .title = "Pelicans",
                                                         .updated_at = "2026-11-01T10:00:00Z",
                                                         .summary = "Pelicans nest in Peru."},
                          {}, note));
    }
    SECTION("a recorded decision") {
        turn.collection(turn.harness->config().knowledge.collection(),
                        {"Decided: pelicans nest in Peru."});
    }
    apogee::logger::save(turn.session);
    const std::vector<std::string> before = turn.saved();
    turn.embedder->hold = true;
    apogee::commands::ChatRecall recall{*turn.harness, turn.harness->config(), turn.session, true};

    HoldingEmbedder& embedder = *turn.embedder;
    const HeldTurn::Ended ended = turn.cancel_while(
        "where do pelicans nest", [&embedder]() { return embedder.entered.load(); }, &recall);
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    CHECK(embedder.saw_cancel);
    CHECK(turn.said_only_cancelled());
    CHECK(turn.saved() == before);
}

TEST_CASE("a cancel after the attachments were anchored leaves them inlined on the next turn",
          "[commands][machine][turns][cancel][attachments][57r]") {
    // Found reviewing 57r: the turn anchored the attachment to the message
    // the cancel then dropped, the session went back without the anchor, and
    // what waited for the next message stayed used up -- so the file said to
    // be inlined whole was only searched from then on, and its map never
    // sent. Here the collection's judge, after the attachments, is held.
    HeldTurn turn{"    context_size: 7000\n",
                  {apogee::backends::MockTurn{.text = "never said", .until_cancelled = true}}};
    turn.collection(
        "notes", {"Pelicans nest on the coast of Peru.", "Pelicans nest in colonies on islands."});
    turn.rag.flag_given = true;
    turn.rag.flag_value = "notes";
    turn.session.retriever = "lexical";
    turn.session.rerank = "util";
    turn.work_file("proj/small.md", "Pelican eggs hatch after a month.\n");
    turn.work_file("proj/other.md", "Brown pelicans dive for fish.\n");
    const std::unique_ptr<apogee::commands::ChatAttachments> attached = turn.attachments();
    REQUIRE(attached->attach("proj", turn.home.path() / "work"));
    attached->settle();
    REQUIRE(std::ranges::any_of(turn.said, [](const std::string& line) {
        return line.find("attached proj: 2 files") != std::string::npos &&
               line.find("with a map of its folders") != std::string::npos &&
               line.ends_with("-- inlined whole");
    }));

    const HeldTurn::Ended ended = turn.cancel_while(
        "where do pelicans nest", []() { return apogee::backends::MockProvider::calls_held() > 0; },
        nullptr, nullptr, attached.get());
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    REQUIRE(turn.util->requests().size() == 1);  // the judge, after the attachments
    CHECK(turn.said_only_cancelled());
    CHECK(turn.session.messages.empty());
    // Still waiting for the next message, in memory and on disk.
    CHECK_FALSE(attached->retrieves());
    REQUIRE(attached->describe().size() == 1);
    CHECK(attached->describe().front().find(
              "inlined with your next message, with a map of its folders") != std::string::npos);
    REQUIRE(turn.saved_attachments().size() == 1);
    CHECK_FALSE(turn.saved_attachments().front().inline_at.has_value());

    // The next turn, the collection off: the file rides it whole, its map
    // with it, and nothing of the attachments is searched.
    turn.rag.flag_given = false;
    const apogee::commands::ChatTurnResult next =
        turn.run("and where do they nest?", attached.get());
    CHECK(next.completed);
    CHECK(turn.session.attachments.front().inline_at == std::optional<std::size_t>{0});
    CHECK(turn.session.attachments.front().map_at == std::optional<std::size_t>{0});
    CHECK(turn.asked_with("Pelican eggs hatch after a month."));
    CHECK(turn.asked_with("--- map of attachment: proj ---"));
    REQUIRE(turn.saved_attachments().size() == 1);
    CHECK(turn.saved_attachments().front().inline_at == std::optional<std::size_t>{0});
}

TEST_CASE("a compaction a cancel discards is taken back for the attachments, and said",
          "[commands][machine][turns][cancel][attachments][compaction][57r]") {
    // The compaction finished and said the attachment was retrieved from now
    // on; the cancel after it put the session back with the attachment's
    // inline anchor, so that line is taken back -- once.
    HeldTurn turn{"    context_size: 300\n",
                  {apogee::backends::MockTurn{.text = "Pelicans were discussed."}},
                  {apogee::backends::MockTurn{.text = std::string(1200, 'a')}}};
    turn.session.params.max_tokens = 40;  // a share of the small window to inline into
    turn.work_file("small.md", "Pelicans nest in Peru.\n");
    const std::unique_ptr<apogee::commands::ChatAttachments> attached = turn.attachments();
    REQUIRE(attached->attach("small.md", turn.home.path() / "work"));
    attached->settle();
    REQUIRE(turn.run("first question", attached.get()).completed);
    REQUIRE(turn.session.attachments.front().inline_at == std::optional<std::size_t>{0});
    const std::vector<std::string> before = turn.saved();

    // The second turn compacts, then the attachments' search -- the folded
    // file is retrieved now -- holds on the question's embedding.
    turn.embedder->hold = true;
    HoldingEmbedder& embedder = *turn.embedder;
    const HeldTurn::Ended ended = turn.cancel_while(
        "second question",
        [&embedder]() {
            return embedder.entered.load() || apogee::backends::MockProvider::calls_held() > 0;
        },
        nullptr, nullptr, attached.get());
    CHECK(ended.reached);
    CHECK(ended.in_time);
    CHECK(ended.result.cancelled);
    CHECK(embedder.saw_cancel);
    INFO(turn.said.back());
    CHECK(std::ranges::any_of(turn.said, [](const std::string& line) {
        return line.starts_with("compaction folded the messages the attachments rode");
    }));
    CHECK(turn.said.back() ==
          "the turn's compaction is undone with it -- the attachments are as they were before the "
          "turn");
    CHECK(turn.notices.back() == "cancelled");
    // As the first turn left it: whole, inlined on its message.
    CHECK(turn.saved() == before);
    CHECK(turn.session.attachments.front().inline_at == std::optional<std::size_t>{0});
    CHECK_FALSE(attached->retrieves());
    CHECK(attached->describe().front().ends_with(", inlined"));
}

TEST_CASE("the input format parses independently of the output one", "[commands][machine]") {
    using apogee::commands::input_format_from_string;
    using apogee::commands::InputFormat;

    CHECK(input_format_from_string("text") == InputFormat::Text);
    CHECK(input_format_from_string("stream-json") == InputFormat::StreamJson);
    CHECK(input_format_from_string("") == InputFormat::Text);
    CHECK_FALSE(input_format_from_string("jsonl").has_value());

    CHECK(to_string(InputFormat::StreamJson) == "stream-json");
    CHECK(to_string(InputFormat::Text) == "text");
}

TEST_CASE("a permission prompt is a question event with kind, tool and target",
          "[commands][machine][permission]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_permission_question(apogee::agent::GateRequest{"run_command", "rm -rf build"});
    const nlohmann::json event = nlohmann::json::parse(out.str());
    CHECK(event["type"] == "question");
    CHECK(event["kind"] == "permission");
    CHECK(event["tool"] == "run_command");
    CHECK(event["target"] == "rm -rf build");
    REQUIRE(event["questions"].size() == 1);
    CHECK(event["questions"][0]["header"] == "Permission");
    CHECK(event["questions"][0]["multi_select"] == false);
    std::vector<std::string> labels;
    for (const nlohmann::json& option : event["questions"][0]["options"]) {
        labels.push_back(option["label"].get<std::string>());
    }
    CHECK(labels == std::vector<std::string>{"yes", "no", "always", "session"});
}

TEST_CASE("a tool call is a tool_call event as it moves, and a permission question names it",
          "[commands][machine][tools]") {
    // 56a: the structured twin of tool_status, for a driver that draws each
    // call -- the id the model gave it, the tool, the state, the target.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_turn(4);
    reporter.on_tool_call(apogee::agent::ToolCallReport{
        "call-7", "write_file", apogee::agent::ToolCallState::Pending, "notes/out.txt"});
    reporter.emit_permission_question(apogee::agent::GateRequest{
        .tool = "write_file", .target = "notes/out.txt", .edits = true, .call_id = "call-7"});
    reporter.on_tool_call(apogee::agent::ToolCallReport{
        "call-7", "write_file", apogee::agent::ToolCallState::Running, "notes/out.txt"});
    reporter.on_tool_call(
        apogee::agent::ToolCallReport{"call-8", "git_status", apogee::agent::ToolCallState::Done});
    // Asked outside a call, a question names none.
    reporter.emit_permission_question(apogee::agent::GateRequest{"run_command", "make"});
    reporter.end_turn();

    const std::vector<nlohmann::json> lines = events(out.str());
    REQUIRE(lines.size() == 5);
    CHECK(lines[0] == nlohmann::json{{"type", "tool_call"},
                                     {"id", "call-7"},
                                     {"name", "write_file"},
                                     {"state", "pending"},
                                     {"target", "notes/out.txt"},
                                     {"turn", 4}});
    CHECK(lines[1].at("type") == "question");
    CHECK(lines[1].at("tool_call_id") == "call-7");
    CHECK(lines[2].at("state") == "running");
    // A tool that names no target carries none -- absent, not empty.
    CHECK_FALSE(lines[3].contains("target"));
    CHECK(lines[3].at("state") == "done");
    CHECK_FALSE(lines[4].contains("tool_call_id"));
}

TEST_CASE("an outbound permission prompt names the host, flags it, and carries the URL",
          "[commands][machine][permission]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_permission_question(apogee::agent::GateRequest{
        "fetch_url", "docs.python.org", "https://docs.python.org/3/", true});
    const nlohmann::json event = nlohmann::json::parse(out.str());
    CHECK(event["kind"] == "permission");
    CHECK(event["tool"] == "fetch_url");
    CHECK(event["target"] == "docs.python.org");
    CHECK(event["outbound"] == true);
    CHECK(event["detail"] == "https://docs.python.org/3/");
    CHECK(event["questions"][0]["question"] == "Allow fetch_url to reach docs.python.org?");
    CHECK(event["questions"][0]["options"][2]["description"].get<std::string>().find(
              "tools.allowed_hosts") != std::string::npos);

    // A writing tool's event carries neither field.
    std::ostringstream plain;
    JsonReporter plain_reporter{plain};
    plain_reporter.emit_permission_question(apogee::agent::GateRequest{"write_file", "x"});
    const nlohmann::json write_event = nlohmann::json::parse(plain.str());
    CHECK_FALSE(write_event.contains("outbound"));
    CHECK_FALSE(write_event.contains("detail"));
}

TEST_CASE("a driver attaches a file with an attach line", "[machine][attachments]") {
    const DriverMessage attach =
        apogee::commands::parse_driver_line(R"({"type":"attach","path":"docs/report.pdf"})");
    CHECK(attach.kind == DriverMessage::Kind::Attach);
    CHECK(attach.text == "docs/report.pdf");
    CHECK(attach.graph.empty());

    // 27p: its method, as `/attach`'s `--graph`, kept as written for the
    // chat to resolve -- or refuse by name. A value that is no string arrives
    // as its JSON, never as nothing; a null is no method at all.
    const auto graph_of = [](std::string_view line) {
        return apogee::commands::parse_driver_line(line).graph;
    };
    CHECK(graph_of(R"({"type":"attach","path":"src","graph":"off"})") == "off");
    CHECK(graph_of(R"({"type":"attach","path":"src","graph":"tree"})") == "tree");
    CHECK(graph_of(R"({"type":"attach","path":"src","graph":true})") == "true");
    CHECK(graph_of(R"({"type":"attach","path":"src","graph":null})").empty());
    CHECK(apogee::commands::parse_driver_line(R"({"type":"attach","path":"src","graph":"off"})")
              .text == "src");
    // Only an attach line carries one.
    CHECK(graph_of(R"({"type":"user","text":"hi","graph":"off"})").empty());
}

namespace {

namespace t = apogee::tasks;

constexpr std::string_view kTaskAnswer = "TASK-ANSWER-PROBE-31e8";

/// A task as its run writes it: every transition kind in the ledger, a
/// round with a grant used and a question answered by the declared answer.
[[nodiscard]] t::Task lived_task() {
    t::Task task;
    task.id = "task-20261004-120000";
    task.goal = "Find the answer";
    task.checks = {{t::CheckKind::Require, "42"}};
    task.session_id = "20261004-120000-abcd";
    task.tools = true;
    task.policy.on_question = t::OnQuestion::Answer;
    task.policy.answer = std::string{kTaskAnswer};
    task.policy.grants = {"write_file"};
    t::record_transition(task, t::kCreatedEvent, "t0", 0, task.goal);
    t::record_transition(task, t::kStartedEvent, "t1");
    task.rounds.push_back(t::Round{.index = 0, .kind = std::string{t::kPlanRound}});
    t::record_transition(task, t::kPlanStartedEvent, "t2", 0, "plan");
    task.rounds.back().outcome = std::string{t::kCompleted};
    task.plan = "1. Answer.";
    task.status = std::string{t::kRunning};
    t::record_transition(task, t::kPlanRecordedEvent, "t3");
    task.rounds.push_back(t::Round{.index = 1, .kind = std::string{t::kExecuteRound}});
    t::record_transition(task, t::kRoundStartedEvent, "t4", 1, "execute");
    task.rounds.back().allowed = {{.tool = "write_file", .target = "out.txt", .by = "grant"}};
    task.rounds.back().answered = {
        {.question = "Which colour?", .answer = std::string{kTaskAnswer}, .by = "declared"}};
    t::conclude_round(task, "It is 42.\nTASK STATUS: DONE");
    t::record_transition(task, t::kRoundEndedEvent, "t5", 1, "1 of 1 check passed");
    task.reason = "every check passed";
    t::record_transition(task, t::kFinishedEvent, "t6", 0, task.reason);
    return task;
}

}  // namespace

TEST_CASE("each ledger transition is one task event carrying it as the ledger wrote it",
          "[commands][machine][task]") {
    const t::Task task = lived_task();
    std::ostringstream out;
    JsonReporter reporter{out};
    for (std::size_t index = 0; index < task.transitions.size(); ++index) {
        reporter.emit_task_transition(task, index, std::nullopt);
    }
    const std::vector<nlohmann::json> seen = events(out.str());
    // `created` precedes any run: it reaches a driver as history.
    CHECK(types(out.str()) == std::vector<std::string>{"task_started", "task_plan", "task_plan",
                                                       "task_round", "task_round",
                                                       "task_finished"});
    REQUIRE(seen.size() == task.transitions.size() - 1);
    for (std::size_t index = 0; index < seen.size(); ++index) {
        CHECK(seen[index]["task_id"] == task.id);
        CHECK(seen[index]["transition"] == t::transition_to_json(task.transitions[index + 1]));
    }
    // Started: not resumed, its history the transitions before it, and the
    // task's whole view.
    CHECK(seen[0]["resumed"] == false);
    CHECK(seen[0]["history"] ==
          nlohmann::json::array({t::transition_to_json(task.transitions[0])}));
    CHECK(seen[0]["task"] == t::to_json(t::make_task_view(task, std::nullopt)));
    // The plan turn, and once recorded the plan.
    CHECK(seen[1]["round"]["kind"] == "plan");
    CHECK_FALSE(seen[1].contains("plan"));
    CHECK(seen[2]["plan"] == "1. Answer.");
    // A round, and once ended each check's state and the rounds used.
    CHECK(seen[3]["round"]["round"] == 1);
    CHECK_FALSE(seen[3].contains("checks"));
    CHECK(seen[4]["checks"][0]["passed"] == true);
    CHECK(seen[4]["rounds_used"] == 1);
    CHECK(seen[4]["round"]["allowed"][0]["by"] == "grant");
    // Finished: the outcome and the final view.
    CHECK(seen[5]["status"] == task.status);
    CHECK(seen[5]["reason"] == "every check passed");
    CHECK(seen[5]["task"]["status"] == task.status);
}

TEST_CASE("a resumed task's first event is task_started with resumed and its whole history",
          "[commands][machine][task]") {
    t::Task task = lived_task();
    task.transitions.pop_back();  // as if halted before it finished
    task.status = std::string{t::kRunning};
    t::record_transition(task, t::kResumedEvent, "t7");
    std::ostringstream out;
    JsonReporter reporter{out};
    const t::LockHolder ours{.pid = 4153, .task_id = task.id, .running = true};
    reporter.emit_task_transition(task, task.transitions.size() - 1, ours);
    const nlohmann::json started = events(out.str()).front();
    CHECK(started["type"] == "task_started");
    CHECK(started["resumed"] == true);
    CHECK(started["history"].size() == task.transitions.size() - 1);
    CHECK(started["task"]["process"] == 4153);
    CHECK(started["task"]["rounds_used"] == 1);
}

TEST_CASE("a grant used is a task_grant event", "[commands][machine][task]") {
    const t::Task task = lived_task();
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.emit_task_grant(task, 1, task.rounds.back().allowed.front());
    CHECK(events(out.str()).front() == nlohmann::json::parse(R"({"type": "task_grant",
        "task_id": "task-20261004-120000", "round": 1, "tool": "write_file",
        "target": "out.txt", "by": "grant"})"));
}

TEST_CASE("a declared answer reaches no task event", "[commands][machine][task][leak]") {
    const t::Task task = lived_task();
    REQUIRE(t::task_to_json(task).dump().find(kTaskAnswer) != std::string::npos);
    std::ostringstream out;
    JsonReporter reporter{out};
    for (std::size_t index = 0; index < task.transitions.size(); ++index) {
        reporter.emit_task_transition(task, index, std::nullopt);
    }
    for (const t::Permit& permit : task.rounds.back().allowed) {
        reporter.emit_task_grant(task, 1, permit);
    }
    REQUIRE_FALSE(out.str().empty());
    CHECK(out.str().find(kTaskAnswer) == std::string::npos);
    // The question was answered, and by the declared answer: said, never what.
    CHECK(out.str().find("Which colour?") != std::string::npos);
}

TEST_CASE("a read's format is text or one JSON document, never a stream",
          "[commands][machine][read]") {
    using apogee::commands::read_format_from_string;
    using apogee::commands::ReadFormat;
    CHECK(read_format_from_string("text") == ReadFormat::Text);
    CHECK(read_format_from_string("") == ReadFormat::Text);
    CHECK(read_format_from_string("json") == ReadFormat::Json);
    CHECK_FALSE(read_format_from_string("stream-json").has_value());
    CHECK(apogee::commands::read_format_names() == std::vector<std::string_view>{"text", "json"});
    std::ostringstream out;
    apogee::commands::write_document(out, nlohmann::json{{"a", 1}, {"b", "two"}});
    CHECK(out.str() == "{\"a\":1,\"b\":\"two\"}\n");
}

// --- 28d: the handshake ---------------------------------------------------------

TEST_CASE("the session announces its capabilities, today's fields unchanged",
          "[commands][machine][handshake]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session(
        "m", apogee::commands::MachineCapabilities{
                 .accepts = {"user", "answer", "attach", "hello"}, .tools = true, .ask = true});
    nlohmann::json session = events(out.str()).front();
    const nlohmann::json capabilities = session.at("capabilities");
    CHECK(capabilities.at("accepts") ==
          nlohmann::json::array({"user", "answer", "attach", "hello"}));
    CHECK(capabilities.at("tools") == true);
    CHECK(capabilities.at("ask") == true);
    CHECK(capabilities.at("schema") == std::string{apogee::commands::kMachineSchemaVersion});
    std::vector<std::string> announced;
    for (const nlohmann::json& type : capabilities.at("events")) {
        announced.push_back(type.get<std::string>());
    }
    const auto declared = apogee::commands::machine_event_types();
    CHECK(announced == std::vector<std::string>(declared.begin(), declared.end()));
    for (const std::string_view type :
         {"session", "result", "question", "error", "task_finished"}) {
        CHECK(std::ranges::find(announced, type) != announced.end());
    }
    // The golden: everything a v1 driver read before is byte for byte as it was.
    session.erase("capabilities");
    CHECK(session.dump() == R"({"model":"m","protocol_version":1,"type":"session"})");
    // No secret, path or config value has a slot to ride in: since 59h the
    // sixth is `structured_output`, a boolean.
    CHECK(capabilities.size() == 6);
    CHECK(capabilities.at("structured_output") == false);
}

TEST_CASE("a session with nothing to read accepts nothing and asks nobody",
          "[commands][machine][handshake]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {});
    const nlohmann::json capabilities = events(out.str()).front().at("capabilities");
    CHECK(capabilities.at("accepts").empty());
    CHECK(capabilities.at("tools") == false);
    CHECK(capabilities.at("ask") == false);
}

TEST_CASE("hello is parsed, recorded in words, and malformed fields are just absent",
          "[commands][machine][handshake]") {
    using apogee::commands::DriverMessage;
    const DriverMessage hello = apogee::commands::parse_driver_line(
        R"({"type":"hello","client":{"name":"my-host","version":"1.2"},"wants":["tools"]})");
    CHECK(hello.kind == DriverMessage::Kind::Hello);
    CHECK(hello.client_name == "my-host");
    CHECK(hello.client_version == "1.2");
    CHECK(apogee::commands::describe_hello(hello) == R"(hello from my-host 1.2, wants ["tools"])");

    const DriverMessage odd = apogee::commands::parse_driver_line(
        R"({"type":"hello","client":{"name":7,"version":null},"extra":true})");
    CHECK(odd.kind == DriverMessage::Kind::Hello);
    CHECK(odd.client_name.empty());
    CHECK(apogee::commands::describe_hello(odd) == "hello from an unnamed client");
    CHECK(apogee::commands::parse_driver_line(R"({"type":"hello"})").kind ==
          DriverMessage::Kind::Hello);

    const DriverMessage long_name = apogee::commands::parse_driver_line(
        R"({"type":"hello","client":{"name":")" + std::string(500, 'x') + R"("}})");
    CHECK(apogee::commands::describe_hello(long_name).size() < 260);

    const auto inbound = apogee::commands::machine_inbound_types();
    CHECK(std::vector<std::string_view>(inbound.begin(), inbound.end()) ==
          std::vector<std::string_view>{"user", "answer", "attach", "hello", "cancel", "detach",
                                        "set", "compact"});
}

TEST_CASE("the session's own doors parse: detach, set, compact", "[commands][machine][input]") {
    // 52d: each line an existing core's door. A set line's settings in the
    // order they apply; any key that is no setting, or no text, refused by
    // name.
    using apogee::commands::DriverMessage;
    const DriverMessage detach =
        apogee::commands::parse_driver_line(R"({"type":"detach","path":"notes.md"})");
    CHECK(detach.kind == DriverMessage::Kind::Detach);
    CHECK(detach.text == "notes.md");
    CHECK(apogee::commands::parse_driver_line(R"({"type":"compact"})").kind ==
          DriverMessage::Kind::Compact);

    const DriverMessage set = apogee::commands::parse_driver_line(
        R"({"type":"set","temperature":0.2,"think":"off","model":"helper","system":"be brief"})");
    CHECK(set.kind == DriverMessage::Kind::Set);
    CHECK(set.refused.empty());
    CHECK(set.settings == std::vector<std::pair<std::string, std::string>>{{"model", "helper"},
                                                                           {"system", "be brief"},
                                                                           {"think", "off"},
                                                                           {"temperature", "0.2"}});
    const DriverMessage refused = apogee::commands::parse_driver_line(
        R"({"type":"set","max_tokens":9,"think":["on"],"effort":"high"})");
    CHECK(refused.kind == DriverMessage::Kind::Set);
    CHECK(refused.refused == std::vector<std::string>{"think", "max_tokens"});
    CHECK(refused.settings == std::vector<std::pair<std::string, std::string>>{{"effort", "high"}});
    CHECK(apogee::commands::settable_keys() ==
          std::vector<std::string_view>{"model", "system", "think", "effort", "temperature",
                                        "permission_mode"});
    // 56a: the permission mode, as --permission-mode spells it.
    const DriverMessage mode =
        apogee::commands::parse_driver_line(R"({"type":"set","permission_mode":"plan"})");
    CHECK(mode.refused.empty());
    CHECK(mode.settings ==
          std::vector<std::pair<std::string, std::string>>{{"permission_mode", "plan"}});
}

TEST_CASE("a private session says so on its session event", "[commands][machine][private]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {}, 1, true);
    const nlohmann::json session = events(out.str()).front();
    CHECK(session.at("private") == true);
    std::ostringstream plain;
    JsonReporter plain_reporter{plain};
    plain_reporter.begin_session("m", {}, 1);
    CHECK_FALSE(events(plain.str()).front().contains("private"));
}

TEST_CASE("a session names the chat it writes, and a private one names none",
          "[commands][machine][chat-id]") {
    // M28: the id `chats list` lists the chat by and `--resume` takes, added
    // to the event and nothing else moved.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {}, 1, false, "20261024-120000-a1b2");
    nlohmann::json session = events(out.str()).front();
    session.erase("capabilities");
    CHECK(session.dump() ==
          R"({"chat_id":"20261024-120000-a1b2","model":"m","next_turn":1,"protocol_version":1,)"
          R"("type":"session"})");

    // A private chat writes none, so it names none -- whatever it was minted.
    std::ostringstream hidden;
    JsonReporter private_reporter{hidden};
    private_reporter.begin_session("m", {}, 1, true, "20261024-120000-a1b2");
    const nlohmann::json private_session = events(hidden.str()).front();
    CHECK(private_session.at("private") == true);
    CHECK_FALSE(private_session.contains("chat_id"));

    // A session given none -- complete, an agent's run -- says nothing new.
    std::ostringstream none;
    JsonReporter none_reporter{none};
    none_reporter.begin_session("m", {}, 1);
    CHECK_FALSE(events(none.str()).front().contains("chat_id"));

    // Declared: an optional string, so an older driver ignores it.
    const auto declared = apogee::commands::machine_events();
    const auto line = std::ranges::find_if(
        declared, [](const apogee::commands::LineSpec& spec) { return spec.type == "session"; });
    REQUIRE(line != declared.end());
    const auto field = std::ranges::find_if(
        line->fields,
        [](const apogee::commands::FieldSpec& spec) { return spec.name == "chat_id"; });
    REQUIRE(field != line->fields.end());
    CHECK(field->type == "string");
    CHECK_FALSE(field->required);
}

TEST_CASE("a session names the suite it runs under, and an execute session whether it orchestrates",
          "[commands][machine][suite]") {
    // M29: added to the event and nothing else moved; a session under none,
    // and a chat, say nothing new.
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {}, 1, false, "20261026-120000-a1b2", "research", false);
    nlohmann::json session = events(out.str()).front();
    session.erase("capabilities");
    CHECK(session.dump() ==
          R"({"chat_id":"20261026-120000-a1b2","model":"m","next_turn":1,"orchestrating":false,)"
          R"("protocol_version":1,"suite":"research","type":"session"})");

    std::ostringstream playing;
    JsonReporter playing_reporter{playing};
    playing_reporter.begin_session("m", {}, 1, false, "20261026-120000-a1b2", "research", true);
    CHECK(events(playing.str()).front().at("orchestrating") == true);

    std::ostringstream bare;
    JsonReporter bare_reporter{bare};
    bare_reporter.begin_session("m", {}, 1, false, "20261026-120000-a1b2");
    CHECK_FALSE(events(bare.str()).front().contains("suite"));
    CHECK_FALSE(events(bare.str()).front().contains("orchestrating"));

    // Declared: optional, so an older driver ignores them.
    const auto declared = apogee::commands::machine_events();
    const auto line = std::ranges::find_if(
        declared, [](const apogee::commands::LineSpec& spec) { return spec.type == "session"; });
    REQUIRE(line != declared.end());
    for (const auto& [name, type] :
         {std::pair<std::string_view, std::string_view>{"suite", "string"},
          std::pair<std::string_view, std::string_view>{"orchestrating", "boolean"}}) {
        INFO(name);
        const auto field = std::ranges::find_if(
            line->fields, [&wanted = name](const apogee::commands::FieldSpec& spec) {
                return spec.name == wanted;
            });
        REQUIRE(field != line->fields.end());
        CHECK(field->type == type);
        CHECK_FALSE(field->required);
    }
}

// --- 28f: turn ids and cancel ---------------------------------------------------

TEST_CASE("every event of an open turn carries its number; the session never does",
          "[commands][machine][turns]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {}, 4);
    reporter.on_notice("between turns");
    reporter.begin_turn(4);
    reporter.on_thinking();
    reporter.on_tool_status("reading");
    reporter.on_answer_start();
    reporter.on_answer_token("par");
    reporter.on_answer_token("tial");
    CHECK(reporter.turn_text() == "partial");
    reporter.on_answer_end();
    reporter.emit_error("it broke");
    reporter.end_turn();
    reporter.on_notice("after");
    CHECK(reporter.turn_text().empty());

    const std::vector<nlohmann::json> seen = events(out.str());
    REQUIRE(seen.size() == 10);
    CHECK(seen[0].at("type") == "session");
    CHECK(seen[0].at("next_turn") == 4);
    CHECK_FALSE(seen[0].contains("turn"));
    CHECK_FALSE(seen[1].contains("turn"));  // a notice between turns
    for (std::size_t i = 2; i < 9; ++i) {
        INFO(seen[i].dump());
        CHECK(seen[i].at("turn") == 4);
    }
    CHECK_FALSE(seen[9].contains("turn"));

    // A session with no user lines names no next turn.
    std::ostringstream plain;
    JsonReporter quiet{plain};
    quiet.begin_session("m", {});
    CHECK_FALSE(events(plain.str()).front().contains("next_turn"));
}

TEST_CASE("cancel is read as its own line type", "[commands][machine][turns]") {
    CHECK(apogee::commands::parse_driver_line(R"({"type":"cancel"})").kind ==
          apogee::commands::DriverMessage::Kind::Cancel);
    CHECK(apogee::commands::parse_driver_line(R"({"type":"cancel","turn":3})").kind ==
          apogee::commands::DriverMessage::Kind::Cancel);
}

namespace {

/// An input a test feeds as it goes: a read waits for what was pushed, and
/// ends once closed -- so a test controls which line the reader sees when.
class FeedBuffer final : public std::streambuf {
public:
    void push(const std::string& text) {
        const std::lock_guard lock{mutex_};
        pending_ += text;
        ready_.notify_all();
    }

    void close() {
        const std::lock_guard lock{mutex_};
        closed_ = true;
        ready_.notify_all();
    }

protected:
    int_type underflow() override {
        std::unique_lock lock{mutex_};
        ready_.wait(lock, [this] { return !pending_.empty() || closed_; });
        if (pending_.empty()) {
            return traits_type::eof();
        }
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
    bool closed_ = false;
};

}  // namespace

TEST_CASE("the driver's reader: a cancel reaches the open turn, and is ignored with none",
          "[commands][machine][turns]") {
    using apogee::commands::DriverInput;
    using apogee::commands::DriverLine;

    SECTION("a cancel right after a user line reaches it, even before it starts") {
        std::istringstream in{R"({"type":"user","text":"one"})"
                              "\n"
                              R"({"type":"cancel"})"
                              "\n"};
        DriverInput driver{in};
        const std::optional<DriverLine> line = driver.next_line();
        REQUIRE(line.has_value());
        CHECK(line->sequence == 1);
        // The reader thread reaches the cancel when it reaches that line --
        // possibly after next_line has handed the turn over -- so it is
        // waited for, bounded, rather than raced (8 runs in 40 failed when
        // it was checked at once, 2026-10-13).
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while (!line->turn.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        CHECK(line->turn.stop_requested());
        CHECK_FALSE(driver.next_line().has_value());  // the cancel was consumed, never queued
    }
    SECTION("a cancel with no turn open is ignored, and the next turn is untouched") {
        std::istringstream in{R"({"type":"cancel"})"
                              "\n"
                              R"({"type":"attach","path":"x"})"
                              "\n"
                              R"({"type":"user","text":"two"})"
                              "\n"};
        DriverInput driver{in};
        const std::optional<DriverLine> attach = driver.next_line();
        REQUIRE(attach.has_value());
        CHECK(attach->sequence == 0);
        const std::optional<DriverLine> user = driver.next_line();
        REQUIRE(user.has_value());
        CHECK_FALSE(user->turn.stop_requested());
    }
    SECTION("an ended turn is out of a later cancel's reach") {
        // Fed a line at a time, so the cancel arrives after the turn ended --
        // the race a driver's Stop button loses by a moment.
        FeedBuffer feed;
        std::istream in{&feed};
        DriverInput driver{in};
        feed.push(R"({"type":"user","text":"one"})"
                  "\n");
        const std::optional<DriverLine> line = driver.next_line();
        REQUIRE(line.has_value());
        driver.end_turn(line->sequence);
        feed.push(R"({"type":"cancel"})"
                  "\n"
                  R"({"type":"user","text":"two"})"
                  "\n");
        const std::optional<DriverLine> next = driver.next_line();
        REQUIRE(next.has_value());
        CHECK_FALSE(line->turn.stop_requested());
        CHECK_FALSE(next->turn.stop_requested());
        feed.close();
        CHECK_FALSE(driver.next_line().has_value());
    }
}

TEST_CASE("a question cancelled while it waits fails its turn as Ctrl-C would",
          "[commands][machine][turns][ask]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    std::istringstream in{R"({"type":"user","text":"go"})"
                          "\n"
                          R"({"type":"cancel"})"
                          "\n"};
    apogee::commands::DriverInput driver{in};
    const std::optional<apogee::commands::DriverLine> turn = driver.next_line();
    REQUIRE(turn.has_value());
    CHECK_THROWS_AS(apogee::commands::make_driver_ask_fn(reporter, driver)(one_question()),
                    apogee::harness::CancelledError);
    CHECK(types(out.str()) == std::vector<std::string>{"question"});
}

// --- 28g: the one declaration ----------------------------------------------------

namespace {

/// The declared line for `type`, or null.
[[nodiscard]] const apogee::commands::LineSpec* declared(
    std::span<const apogee::commands::LineSpec> lines, const std::string& type) {
    for (const apogee::commands::LineSpec& line : lines) {
        if (line.type == type) {
            return &line;
        }
    }
    return nullptr;
}

/// Every key of `event` declared for its type, and every required one there.
void held_to_declaration(const nlohmann::json& event) {
    INFO(event.dump());
    const std::string type = event.at("type").get<std::string>();
    const apogee::commands::LineSpec* line = declared(apogee::commands::machine_events(), type);
    REQUIRE(line != nullptr);
    for (const auto& [key, value] : event.items()) {
        if (key == "type" || (key == "turn" && type != "session")) {
            continue;
        }
        INFO("field: " << key);
        CHECK(std::ranges::any_of(line->fields,
                                  [&event_key = key](const apogee::commands::FieldSpec& field) {
                                      return field.name == event_key;
                                  }));
    }
    for (const apogee::commands::FieldSpec& field : line->fields) {
        if (field.required) {
            INFO("required: " << field.name);
            CHECK(event.contains(std::string{field.name}));
        }
    }
}

}  // namespace

TEST_CASE("every event every emitter writes is the declaration's, field for field",
          "[commands][machine][schema]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    apogee::commands::MachineCapabilities capabilities;
    capabilities.accepts = {"user"};
    capabilities.tools = true;
    capabilities.ask = true;
    reporter.begin_session("m", capabilities, 1, true);
    // And a session that names its chat (M28), and one its suite (M29).
    reporter.begin_session("m", capabilities, 1, false, "20261024-120000-a1b2");
    reporter.begin_session("m", capabilities, 1, false, "20261024-120000-a1b2", "research", true);
    reporter.begin_turn(1);
    reporter.on_recall({{.id = "c1", .name = "one", .updated = "2026-10-19T10:00:00Z"}}, 1);
    reporter.on_sources({{.file = "a.md",
                          .lines = std::array<std::int64_t, 2>{1, 9},
                          .score = 0.5,
                          .retriever = "lexical"}});
    reporter.on_thinking();
    reporter.on_thinking_budget_reached();
    reporter.on_thinking_token("hmm");
    reporter.on_tool_status("read_file x");
    reporter.on_tool_call(apogee::agent::ToolCallReport{
        "call-1", "read_file", apogee::agent::ToolCallState::Pending, "x"});
    reporter.on_tool_call(
        apogee::agent::ToolCallReport{"call-1", "todo_write", apogee::agent::ToolCallState::Done});
    apogee::agentloop::SideCall side;
    side.role = "utility";
    side.detail = "titling";
    reporter.on_side_call(side);
    reporter.on_notice("a note");
    reporter.on_todo({{.text = "Read it", .state = apogee::harness::TodoState::Done},
                      {.text = "Fix it", .state = apogee::harness::TodoState::Active}});
    reporter.on_answer_start();
    reporter.on_answer_token("hi");
    reporter.on_answer_end();
    reporter.emit_question(one_question());
    reporter.emit_permission_question(
        apogee::agent::GateRequest{"fetch_url", "example.test", "https://example.test/x", true});
    reporter.emit_permission_question(apogee::agent::GateRequest{
        .tool = "write_file", .target = "out.txt", .edits = true, .call_id = "call-2"});
    apogee::harness::ChatResponse response;
    response.message = apogee::harness::ChatMessage::assistant("hi");
    response.model = "m";
    response.usage.prompt_tokens = 3;
    response.usage.completion_tokens = 1;
    reporter.emit_result(response);
    reporter.emit_error("broke");
    reporter.end_turn();
    const t::Task task = lived_task();
    for (std::size_t index = 0; index < task.transitions.size(); ++index) {
        reporter.emit_task_transition(task, index, std::nullopt);
    }
    reporter.emit_task_grant(task, 1, task.rounds.back().allowed.front());
    // A waiting task's place (63e): a count, and null where it never starts.
    reporter.emit_task_queued(task.id, 2, "2026-12-06T12:00:00Z");
    reporter.emit_task_queued(task.id, std::nullopt, "2026-12-06T12:00:00Z");
    // A long job's events (52b), as each verb's relay writes them.
    reporter.begin_job("models pull");
    reporter.emit_stage(1, 3, "convert to F16", "started");
    reporter.emit_bytes(512, 1024, "model-00001.safetensors", 1, 2);
    reporter.emit_bytes(512, 0, {}, 0, 0);
    reporter.emit_ready("cpu", "float32", "t2v", 0);
    reporter.emit_ready("mps", {}, {}, 2);
    reporter.emit_step(1, 30, 2);
    reporter.emit_frames(49, 832, 480, 0);
    reporter.emit_assembling(49, 1);
    reporter.emit_segment(1, 2, 1.5, 0);
    reporter.emit_scene(1, 2, "speaking");
    // A pipeline's and a cycle pass's (55h), as the training relay writes them.
    reporter.emit_stage(1, 2, "a", "fusing", "pipe-20261025-120000", "pipe-20261025-120000-s0",
                        1.0);
    reporter.emit_iteration(10, 600, 1.73, 1e-4, 2.4, 1);
    reporter.emit_iteration(3, 0, 1.9, 1e-4, 0.0, 0);
    reporter.emit_pass("gating", "[cycle] gate -- current 96%");
    reporter.emit_document(nlohmann::json{{"object", "video.generation"}});

    std::set<std::string> seen_types;
    for (const nlohmann::json& event : events(out.str())) {
        held_to_declaration(event);
        seen_types.insert(event.at("type").get<std::string>());
    }
    // Every declared event was exercised -- a declaration nothing emits is
    // the drift this pins, in the other direction.
    for (const std::string_view type : apogee::commands::machine_event_types()) {
        INFO("never emitted: " << type);
        CHECK(seen_types.contains(std::string{type}));
    }
}

TEST_CASE("the schema is generated from the declaration and keeps the promise",
          "[commands][machine][schema]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    CHECK(schema.at("$schema") == "https://json-schema.org/draft/2020-12/schema");
    CHECK(schema.at("x-apogee").at("schema") ==
          std::string{apogee::commands::kMachineSchemaVersion});
    CHECK(schema.at("x-apogee").at("protocol_version") ==
          apogee::commands::kMachineProtocolVersion);
    const nlohmann::json& defs = schema.at("$defs");
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_events()) {
        const nlohmann::json& def = defs.at("event_" + std::string{line.type});
        CHECK(def.at("additionalProperties") == true);
        CHECK(def.at("properties").at("type").at("const") == std::string{line.type});
        CHECK(def.at("properties").contains("turn") == (line.type != "session"));
    }
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_inbound()) {
        CHECK(defs.contains("line_" + std::string{line.type}));
    }
    // An unknown type is held to nothing but being an object with a string type.
    CHECK(defs.at("outbound").at("allOf").size() ==
          apogee::commands::machine_events().size() +
              apogee::commands::machine_channel_events().size() +
              apogee::commands::machine_attach_events().size() +
              apogee::commands::machine_network_events().size() +
              apogee::commands::machine_device_events().size());
    CHECK(defs.at("outbound").at("properties").at("type").at("type") == "string");
    // A value that may grow is a string, never a closed enum.
    CHECK_FALSE(defs.at("event_result").at("properties").at("finish_reason").contains("enum"));
}

TEST_CASE("the network transport's lines are declared beside the stdio vocabulary (59b)",
          "[commands][machine][schema][59b]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    const nlohmann::json& defs = schema.at("$defs");
    std::set<std::string> network_out;
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_network_events()) {
        network_out.insert(std::string{line.type});
        const nlohmann::json& def = defs.at("event_" + std::string{line.type});
        CHECK(def.at("properties").at("type").at("const") == std::string{line.type});
        CHECK(def.at("properties").contains("seq"));
    }
    CHECK(network_out ==
          std::set<std::string>{"net_connected", "net_replay_gap", "net_answered", "net_refused"});
    std::set<std::string> network_in;
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_network_inbound()) {
        network_in.insert(std::string{line.type});
        CHECK(defs.contains("line_" + std::string{line.type}));
    }
    CHECK(network_in == std::set<std::string>{"net_connect", "net_attach", "net_leave", "net_end"});
    // seq on every event, line_id on every inbound line -- optional, so a
    // stdio stream without them validates as before.
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_events()) {
        const nlohmann::json& def = defs.at("event_" + std::string{line.type});
        CHECK(def.at("properties").contains("seq"));
        CHECK(std::ranges::find(def.at("required"), "seq") == def.at("required").end());
    }
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_inbound()) {
        CHECK(defs.at("line_" + std::string{line.type}).at("properties").contains("line_id"));
    }
    // The stdio session announces what it speaks: the network's lines are not
    // among its capabilities.
    for (const std::string_view type : apogee::commands::machine_event_types()) {
        CHECK_FALSE(type.starts_with("net_"));
    }
    for (const std::string_view type : apogee::commands::machine_inbound_types()) {
        CHECK_FALSE(type.starts_with("net_"));
    }
    CHECK(defs.at("outbound").at("allOf").size() ==
          apogee::commands::machine_events().size() +
              apogee::commands::machine_channel_events().size() +
              apogee::commands::machine_attach_events().size() +
              apogee::commands::machine_network_events().size() +
              apogee::commands::machine_device_events().size());
    CHECK(defs.at("inbound").at("allOf").size() ==
          apogee::commands::machine_inbound().size() +
              apogee::commands::machine_network_inbound().size() +
              apogee::commands::machine_device_inbound().size());
}

TEST_CASE(
    "device tools' lines are declared, and announced only by a session that offers them (60b)",
    "[commands][machine][schema][60b]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    std::set<std::string> out;
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_device_events()) {
        out.insert(std::string{line.type});
    }
    CHECK(out == std::set<std::string>{"tool_request", "tool_cancel"});
    std::set<std::string> in;
    for (const apogee::commands::LineSpec& line : apogee::commands::machine_device_inbound()) {
        in.insert(std::string{line.type});
    }
    CHECK(in == std::set<std::string>{"tools", "tool_progress", "tool_result"});
    // The lines a session and a device's host write validate.
    nlohmann::json request{{"type", "tool_request"},
                           {"call_id", "dt-1"},
                           {"device", "mac"},
                           {"name", "read_file"},
                           {"arguments", {{"path", "a.txt"}}},
                           {"turn", 3}};
    CHECK(apogee::testing::schema_violations(schema, "event_tool_request", request).empty());
    request.erase("call_id");
    CHECK_FALSE(apogee::testing::schema_violations(schema, "event_tool_request", request).empty());
    const nlohmann::json result{
        {"type", "tool_result"}, {"call_id", "dt-1"}, {"content", "hello"}, {"is_error", false}};
    CHECK(apogee::testing::schema_violations(schema, "line_tool_result", result).empty());
    apogee::agent::ToolDefinition read;
    read.name = "read_file";
    read.kind = "read";
    const nlohmann::json tools{{"type", "tools"},
                               {"grant", "/p"},
                               {"tools", nlohmann::json::array({apogee::agent::to_json(read)})}};
    CHECK(apogee::testing::schema_violations(schema, "line_tools", tools).empty());
    // tool_call says where a call ran.
    CHECK(schema.at("$defs").at("event_tool_call").at("properties").contains("device"));
    std::ostringstream said;
    JsonReporter calls{said};
    calls.on_tool_call(apogee::agent::ToolCallReport{.id = "c",
                                                     .name = "device__mac__read_file",
                                                     .state = apogee::agent::ToolCallState::Done,
                                                     .target = "a.txt",
                                                     .device = "mac"});
    calls.on_tool_call(apogee::agent::ToolCallReport{
        .id = "d", .name = "read_file", .state = apogee::agent::ToolCallState::Done});
    const std::vector<nlohmann::json> reported = events(said.str());
    REQUIRE(reported.size() == 2);
    CHECK(reported[0].at("device") == "mac");
    CHECK_FALSE(reported[1].contains("device"));

    // A stdio session announces none of it, byte for byte as before; a
    // network session's child (`--device-tools`) announces all of it.
    const auto announced = [](bool device_tools) {
        std::ostringstream session;
        JsonReporter reporter{session};
        reporter.begin_session(
            "m", apogee::commands::MachineCapabilities{
                     .accepts = {"user"}, .tools = true, .device_tools = device_tools});
        return events(session.str()).front().at("capabilities");
    };
    const nlohmann::json plain = announced(false);
    CHECK_FALSE(plain.contains("device_tools"));
    CHECK(plain.at("accepts") == nlohmann::json::array({"user"}));
    CHECK(std::ranges::find(plain.at("events"), "tool_request") == plain.at("events").end());
    const nlohmann::json offered = announced(true);
    CHECK(offered.at("device_tools") == true);
    CHECK(offered.at("accepts") ==
          nlohmann::json::array({"user", "tools", "tool_progress", "tool_result"}));
    CHECK(std::ranges::find(offered.at("events"), "tool_request") != offered.at("events").end());
    CHECK(std::ranges::find(offered.at("events"), "tool_cancel") != offered.at("events").end());
}

TEST_CASE("a session with tools announces client_tools and the lines an app's own tools ride (60c)",
          "[commands][machine][schema][60c]") {
    const auto announced = [](bool client_tools, bool device_tools) {
        std::ostringstream session;
        JsonReporter reporter{session};
        reporter.begin_session("m",
                               apogee::commands::MachineCapabilities{.accepts = {"user"},
                                                                     .tools = true,
                                                                     .device_tools = device_tools,
                                                                     .client_tools = client_tools});
        return events(session.str()).front().at("capabilities");
    };
    const nlohmann::json plain = announced(false, false);
    CHECK_FALSE(plain.contains("client_tools"));
    const nlohmann::json offered = announced(true, false);
    CHECK(offered.at("client_tools") == true);
    CHECK_FALSE(offered.contains("device_tools"));
    CHECK(offered.at("accepts") ==
          nlohmann::json::array({"user", "tools", "tool_progress", "tool_result"}));
    CHECK(std::ranges::find(offered.at("events"), "tool_request") != offered.at("events").end());
    // Both at once: each line announced once.
    const nlohmann::json both = announced(true, true);
    CHECK(both.at("accepts") ==
          nlohmann::json::array({"user", "tools", "tool_progress", "tool_result"}));
    CHECK(std::ranges::count(both.at("events"), "tool_cancel") == 1);

    // An app's declaration, and the session's announcement, validate.
    const nlohmann::json schema = apogee::commands::machine_schema();
    CHECK(apogee::testing::schema_violations(schema, "event_session",
                                             nlohmann::json{{"type", "session"},
                                                            {"protocol_version", 1},
                                                            {"model", "m"},
                                                            {"capabilities", offered}})
              .empty());
    apogee::agent::ToolDefinition own;
    own.name = "search_postings";
    own.kind = "search";
    own.runs = apogee::agent::ToolRuns::Client;
    own.permission = apogee::agent::ToolPermission::Client;
    own.origin.kind = apogee::agent::ToolOriginKind::Client;
    const nlohmann::json line{{"type", "tools"},
                              {"tools", nlohmann::json::array({apogee::agent::to_json(own)})}};
    CHECK(apogee::testing::schema_violations(schema, "line_tools", line).empty());
    CHECK(apogee::agent::to_json(own).at("runs") == "client");
    std::string error;
    const std::optional<apogee::agent::ToolDefinition> back =
        apogee::agent::from_json(apogee::agent::to_json(own), error);
    REQUIRE(back.has_value());
    CHECK(back->runs == apogee::agent::ToolRuns::Client);
    CHECK(back->permission == apogee::agent::ToolPermission::Client);
    CHECK(back->origin.kind == apogee::agent::ToolOriginKind::Client);
}

TEST_CASE("a device's lines reach the session's sink at once; a host's request opens a turn (60b)",
          "[commands][machine][60b]") {
    {
        std::istringstream in{
            R"({"type":"tools","tools":[]})"
            "\n"
            R"({"type":"user","text":"hi"})"
            "\n"
            R"({"type":"tool_result","call_id":"dt-1","content":"x","is_error":false})"
            "\n"};
        std::mutex mutex;
        std::vector<std::string> taken;
        apogee::commands::DriverInput input{
            in, apogee::commands::DriverInputOptions{.device_lines = [&](const std::string& text) {
                const std::lock_guard lock{mutex};
                taken.push_back(text);
            }}};
        const std::optional<apogee::commands::DriverLine> user = input.next_line();
        REQUIRE(user.has_value());
        CHECK(user->text == R"({"type":"user","text":"hi"})");
        CHECK_FALSE(input.next_line().has_value());
        const std::lock_guard lock{mutex};
        REQUIRE(taken.size() == 2);
        CHECK(taken[0].find("\"tools\"") != std::string::npos);
        CHECK(taken[1].find("tool_result") != std::string::npos);
    }
    {
        // A host: a request is a turn, and the server's cancel ends a
        // question it waits on.
        std::istringstream in{R"({"type":"tool_request","call_id":"dt-1","name":"x"})"
                              "\n"
                              R"({"type":"tool_cancel","call_id":"dt-1"})"
                              "\n"};
        apogee::commands::DriverInput input{
            in, apogee::commands::DriverInputOptions{.device_host = true}};
        const std::optional<apogee::commands::DriverLine> request = input.next_line();
        REQUIRE(request.has_value());
        CHECK(request->sequence == 1);
        bool cancelled = false;
        CHECK_FALSE(input.next_line_in_turn(cancelled).has_value());
        CHECK(cancelled);
    }
}

TEST_CASE("a served session says queued, and announces it; a standalone one announces nothing new",
          "[commands][machine][queued]") {
    // 59c: only a session whose model calls go through serve's lanes says it.
    const auto announced = [](bool served) {
        std::ostringstream out;
        JsonReporter reporter{out};
        reporter.begin_session(
            "m", apogee::commands::MachineCapabilities{.accepts = {}, .served = served});
        return events(out.str()).front().at("capabilities").at("events");
    };
    const nlohmann::json standalone = announced(false);
    CHECK(std::ranges::find(standalone, "queued") == standalone.end());
    CHECK(standalone.size() == apogee::commands::machine_events().size());
    const nlohmann::json served = announced(true);
    CHECK(std::ranges::find(served, "queued") != served.end());

    std::ostringstream out;
    JsonReporter reporter{out};
    apogee::harness::StatusEvent waiting;
    waiting.type = apogee::harness::StatusEvent::Type::Queued;
    waiting.phase = apogee::harness::StatusEvent::Phase::Start;
    waiting.name = "local";
    waiting.detail = "busy";
    waiting.position = 2;
    reporter.on_queued(waiting);
    waiting.phase = apogee::harness::StatusEvent::Phase::Done;
    waiting.position = 0;
    reporter.on_queued(waiting);
    const std::vector<nlohmann::json> said = events(out.str());
    REQUIRE(said.size() == 2);
    CHECK(said[0] ==
          nlohmann::json{
              {"type", "queued"}, {"backend", "local"}, {"position", 2}, {"reason", "busy"}});
    CHECK(said[1].at("position") == 0);
    // Every field it writes is declared.
    const apogee::commands::LineSpec& declared = apogee::commands::machine_channel_events().front();
    CHECK(declared.type == "queued");
    for (const auto& [key, value] : said[0].items()) {
        if (key == "type") {
            continue;
        }
        CHECK(std::ranges::any_of(
            declared.fields,
            [&key](const apogee::commands::FieldSpec& field) { return field.name == key; }));
    }
}

TEST_CASE("the tool definition has its definition in the schema, and every native tool's validates",
          "[commands][machine][schema][60a]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    // The date moved with the vocabulary's growth: 59h's was 2026-11-30.
    CHECK(std::string{apogee::commands::kMachineSchemaVersion} >= "2026-12-05");
    CHECK(schema.at("x-apogee").at("schema") ==
          std::string{apogee::commands::kMachineSchemaVersion});
    REQUIRE(schema.at("$defs").contains("tool_definition"));
    const nlohmann::json& def = schema.at("$defs").at("tool_definition");
    CHECK(def.at("additionalProperties") == true);
    for (const char* key : {"name", "description", "input_schema", "hints", "permission", "kind",
                            "target_is_path", "runs", "origin"}) {
        INFO(key);
        CHECK(def.at("properties").contains(key));
        CHECK(std::ranges::find(def.at("required"), key) != def.at("required").end());
    }
    CHECK(def.at("properties").contains("title"));
    CHECK(std::ranges::find(def.at("required"), "title") == def.at("required").end());
    // A value that may grow is a string, never a closed enum.
    CHECK_FALSE(def.at("properties").at("kind").contains("enum"));
    CHECK_FALSE(def.at("properties").at("permission").contains("enum"));

    // Every native tool's definition validates against it (60a), and so does
    // an imported one's and a device's, with a field from a later build.
    const std::vector<apogee::agent::ToolDefinition> native =
        apogee::tools::native_tool_definitions();
    REQUIRE_FALSE(native.empty());
    for (const apogee::agent::ToolDefinition& definition : native) {
        INFO(definition.name);
        CHECK(apogee::testing::schema_violations(schema, "tool_definition",
                                                 apogee::agent::to_json(definition))
                  .empty());
    }
    apogee::agent::ToolDefinition device;
    device.name = "read_file";
    device.title = "Read a file on studio-mac";
    device.kind = "read";
    device.runs = apogee::agent::ToolRuns::Device;
    device.origin = {.kind = apogee::agent::ToolOriginKind::Device, .server = "studio-mac"};
    nlohmann::json later = apogee::agent::to_json(device);
    later["a_later_key"] = 1;
    CHECK(apogee::testing::schema_violations(schema, "tool_definition", later).empty());
    nlohmann::json broken = later;
    broken["hints"]["read_only"] = "yes";
    CHECK_FALSE(apogee::testing::schema_violations(schema, "tool_definition", broken).empty());
    broken = later;
    broken.erase("name");
    CHECK_FALSE(apogee::testing::schema_violations(schema, "tool_definition", broken).empty());
    broken = later;
    broken["input_schema"] = "not an object";
    CHECK_FALSE(apogee::testing::schema_violations(schema, "tool_definition", broken).empty());
}

TEST_CASE("the capability document has its definition in the schema, under a moved date (59g)",
          "[commands][machine][schema][59g]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    // The date moved with the vocabulary's growth: 59b-59f's was 2026-11-29.
    CHECK(std::string{apogee::commands::kMachineSchemaVersion} >= "2026-11-30");
    REQUIRE(schema.at("$defs").contains("capability_document"));
    const nlohmann::json& def = schema.at("$defs").at("capability_document");
    CHECK(def.at("additionalProperties") == true);
    // Every declared field is in the definition, and every list is required:
    // empty is `[]`, never absent.
    std::set<std::string> declared;
    for (const apogee::commands::FieldSpec& field :
         apogee::commands::capability_document_fields()) {
        declared.insert(std::string{field.name});
        CHECK(def.at("properties").contains(std::string{field.name}));
        if (field.type == "array") {
            INFO(field.name);
            CHECK(field.required);
        }
    }
    for (const char* key :
         {"object", "protocol_version", "schema", "version", "caller", "backends", "collections",
          "graphs", "tools", "mcp_servers", "recipes", "agents", "commands", "problems"}) {
        INFO(key);
        CHECK(declared.contains(key));
    }
    // A value that may grow is a string, never a closed enum.
    CHECK_FALSE(def.at("properties").at("caller").at("properties").at("kind").contains("enum"));

    const nlohmann::json sample = nlohmann::json::parse(R"({
        "object": "capabilities", "protocol_version": 1, "schema": "2026-11-30",
        "version": "0.2.3", "caller": {"kind": "local"},
        "backends": [{"name": "mock", "type": "mock", "kind": "local", "default": true,
                      "generates": true, "embeds": true, "sees": false, "openai": false}],
        "collections": [{"name": "resumes", "chunks": 1, "sources": 1, "graph": false}],
        "graphs": [{"name": "work", "collections": ["resumes"]}],
        "tools": [{"name": "read_file", "description": "Reads", "input_schema": {},
                   "read_only": true}],
        "mcp_servers": [{"name": "files"}],
        "recipes": [{"name": "digest-folder", "description": "d", "input": "", "tools": true}],
        "agents": [{"name": "security-review", "description": "d", "output_schema": true}],
        "commands": [{"family": "models", "leaves": ["models list"]}],
        "problems": [], "a_later_key": 1})");
    CHECK(apogee::testing::schema_violations(schema, "capability_document", sample).empty());
    nlohmann::json broken = sample;
    broken["backends"][0]["embeds"] = "yes";
    CHECK_FALSE(apogee::testing::schema_violations(schema, "capability_document", broken).empty());
    broken = sample;
    broken.erase("problems");
    CHECK_FALSE(apogee::testing::schema_violations(schema, "capability_document", broken).empty());
}

// --- structured output on every door (59h) --------------------------------------

TEST_CASE("a session says whether a user line may carry a schema (59h)",
          "[commands][machine][59h]") {
    std::ostringstream plain;
    JsonReporter quiet{plain};
    quiet.begin_session("m", {});
    CHECK(events(plain.str()).front().at("capabilities").at("structured_output") == false);

    std::ostringstream driven;
    JsonReporter reporter{driven};
    reporter.begin_session("m", apogee::commands::MachineCapabilities{.structured_output = true});
    CHECK(events(driven.str()).front().at("capabilities").at("structured_output") == true);
}

TEST_CASE("a result carries the verdict only on a turn that carried a schema (59h)",
          "[commands][machine][59h]") {
    std::ostringstream out;
    JsonReporter reporter{out};
    reporter.begin_session("m", {});
    apogee::harness::ChatResponse response;
    response.message = apogee::harness::ChatMessage::assistant(R"({"name":"Ada"})");
    response.model = "m";

    apogee::agentloop::StructuredResult conforming;
    conforming.answer = R"({"name":"Ada"})";
    conforming.json = nlohmann::json{{"name", "Ada"}};
    conforming.conforms = true;
    conforming.attempts = 2;
    reporter.emit_result(response, &conforming);

    apogee::agentloop::StructuredResult missed;
    missed.answer = "no JSON here";
    missed.conforms = false;
    missed.attempts = 2;
    missed.errors = {"/: the answer is not a JSON object"};
    response.message = apogee::harness::ChatMessage::assistant("no JSON here");
    reporter.emit_result(response, &missed);

    reporter.emit_result(response);

    const std::vector<nlohmann::json> lines = events(out.str());
    REQUIRE(lines.size() == 4);
    const nlohmann::json& first = lines[1];
    CHECK(first.at("json") == nlohmann::json{{"name", "Ada"}});
    CHECK(first.at("conforms") == true);
    CHECK(first.at("attempts") == 2);
    CHECK(first.at("errors") == nlohmann::json::array());
    const nlohmann::json& second = lines[2];
    CHECK_FALSE(second.contains("json"));
    CHECK(second.at("conforms") == false);
    CHECK(second.at("text") == "no JSON here");
    CHECK(second.at("errors") == nlohmann::json::array({"/: the answer is not a JSON object"}));
    const nlohmann::json& plain = lines[3];
    for (const char* field : {"json", "conforms", "attempts", "errors"}) {
        CHECK_FALSE(plain.contains(field));
    }
    // And every one of them validates against the schema this build prints.
    const nlohmann::json schema = apogee::commands::machine_schema();
    for (std::size_t i = 1; i < lines.size(); ++i) {
        INFO(lines[i].dump());
        CHECK(apogee::testing::schema_violations(schema, "event_result", lines[i]).empty());
    }
    // complete's one document is the same object without `type`.
    const nlohmann::json document = apogee::commands::result_fields(response, &conforming);
    CHECK_FALSE(document.contains("type"));
    CHECK(document.at("conforms") == true);
    CHECK(document.at("json") == nlohmann::json{{"name", "Ada"}});
}

TEST_CASE("a user line's schema is read as its author wrote it, and absent when not sent (59h)",
          "[commands][machine][59h]") {
    const DriverMessage with = apogee::commands::parse_driver_line(
        R"({"type":"user","text":"hi","schema":{"type":"object","properties":{"zeta":{},"alpha":{}}}})");
    CHECK(with.kind == DriverMessage::Kind::User);
    REQUIRE(with.schema.has_value());
    // The order kept (26f): zeta before alpha, as written.
    CHECK(*with.schema == R"({"type":"object","properties":{"zeta":{},"alpha":{}}})");

    const DriverMessage without =
        apogee::commands::parse_driver_line(R"({"type":"user","text":"hi"})");
    CHECK_FALSE(without.schema.has_value());
    const DriverMessage null_schema =
        apogee::commands::parse_driver_line(R"({"type":"user","text":"hi","schema":null})");
    CHECK_FALSE(null_schema.schema.has_value());
    // Not an object: kept, so the turn can refuse it by name, never ignored.
    const DriverMessage wrong =
        apogee::commands::parse_driver_line(R"({"type":"user","text":"hi","schema":7})");
    REQUIRE(wrong.schema.has_value());
    CHECK(*wrong.schema == "7");
}

TEST_CASE("the schema declares the user line's schema, the verdict and the capability (59h)",
          "[commands][machine][schema][59h]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    const nlohmann::json& defs = schema.at("$defs");
    const nlohmann::json& user = defs.at("line_user").at("properties");
    REQUIRE(user.contains("schema"));
    CHECK(user.at("schema").at("type") == "object");
    CHECK(std::ranges::find(defs.at("line_user").at("required"), "schema") ==
          defs.at("line_user").at("required").end());
    const nlohmann::json& result = defs.at("event_result");
    for (const char* field : {"json", "conforms", "attempts", "errors"}) {
        INFO(field);
        CHECK(result.at("properties").contains(field));
        CHECK(std::ranges::find(result.at("required"), field) == result.at("required").end());
    }
    CHECK(result.at("properties").at("json").at("type") ==
          nlohmann::json::array({"object", "array"}));
    const nlohmann::json& capabilities =
        defs.at("event_session").at("properties").at("capabilities").at("properties");
    CHECK(capabilities.at("structured_output").at("type") == "boolean");
}

namespace {

/// A driven chat over the real command tree (59h): the lines fed on stdin,
/// the events read back.
struct DrivenChat {
    apogee::testing::CliHome home{std::string{}};

    explicit DrivenChat(std::string_view script) {
        const std::filesystem::path path = home.home() / "turns.json";
        std::ofstream{path} << script;
        std::ofstream{home.config_path(), std::ios::binary | std::ios::trunc}
            << "backends:\n  mock:\n    type: mock\n    model_path: " << path.generic_string()
            << "\nmodels:\n  default: mock\nmemory:\n  recall: false\n";
    }

    [[nodiscard]] std::vector<nlohmann::json> drive(const std::string& lines,
                                                    const std::string& command = "chat") const {
        const std::istringstream fed{lines};
        std::streambuf* old_in = std::cin.rdbuf(fed.rdbuf());
        std::string out;
        std::string err;
        const int code = home.run({command, "--output-format", "stream-json"}, &out, &err);
        std::cin.rdbuf(old_in);
        std::cin.clear();
        INFO(err);
        REQUIRE(code == 0);
        return events(out);
    }
};

[[nodiscard]] std::vector<nlohmann::json> of_type(const std::vector<nlohmann::json>& all,
                                                  std::string_view type) {
    std::vector<nlohmann::json> out;
    for (const nlohmann::json& event : all) {
        if (event.at("type") == type) {
            out.push_back(event);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a driven chat holds one turn to its schema, and the next turn to none (59h)",
          "[commands][machine][59h]") {
    // Turn 1: prose, then JSON echoing the system prompt that turn was sent;
    // turn 2: a plain answer echoing its own.
    const DrivenChat chat{R"({"turns": [
      {"text": "Let me think about who that is."},
      {"text": "{\"name\": \"Ada\", \"sys\": {{system:json}}}"},
      {"text": "plain: {{system}}"}]})"};
    const std::vector<nlohmann::json> all = chat.drive(
        R"({"type":"user","text":"who?","schema":{"type":"object","properties":{"name":{"type":"string"},"sys":{"type":"string"}},"required":["name"]}})"
        "\n"
        R"({"type":"user","text":"and now?"})"
        "\n");
    CHECK(all.front().at("capabilities").at("structured_output") == true);
    const std::vector<nlohmann::json> results = of_type(all, "result");
    REQUIRE(results.size() == 2);
    const nlohmann::json& held = results[0];
    CHECK(held.at("turn") == 1);
    CHECK(held.at("conforms") == true);
    CHECK(held.at("attempts") == 2);
    CHECK(held.at("json").at("name") == "Ada");
    // The OUTPUT FORMAT block rode that turn's requests...
    CHECK(held.at("json").at("sys").get<std::string>().find("OUTPUT FORMAT") != std::string::npos);
    // ...and both attempts streamed, each its own answer.
    std::size_t first_turn_answers = 0;
    for (const nlohmann::json& event : of_type(all, "answer_start")) {
        first_turn_answers += event.value("turn", 0) == 1 ? 1U : 0U;
    }
    CHECK(first_turn_answers == 2);
    // The next plain line: no verdict, and no schema in its prompt.
    const nlohmann::json& plain = results[1];
    for (const char* field : {"json", "conforms", "attempts", "errors"}) {
        CHECK_FALSE(plain.contains(field));
    }
    CHECK(plain.at("text").get<std::string>().find("OUTPUT FORMAT") == std::string::npos);
}

TEST_CASE("a driven chat's turn that never conforms is still a result, never an error (59h)",
          "[commands][machine][59h]") {
    const DrivenChat chat{R"({"turns": [{"text": "no"}, {"text": "still no"}]})"};
    const std::vector<nlohmann::json> all =
        chat.drive(R"({"type":"user","text":"who?","schema":{"type":"object"}})"
                   "\n");
    CHECK(of_type(all, "error").empty());
    const std::vector<nlohmann::json> results = of_type(all, "result");
    REQUIRE(results.size() == 1);
    CHECK(results[0].at("conforms") == false);
    CHECK(results[0].at("text") == "still no");
    CHECK(results[0].at("errors") == nlohmann::json::array({"/: the answer is not a JSON object"}));
}

TEST_CASE(
    "a user line's schema that cannot be honored ends its turn in an error, no model call (59h)",
    "[commands][machine][59h]") {
    const DrivenChat chat{R"({"turns": [{"text": "answered"}]})"};
    const std::vector<nlohmann::json> all =
        chat.drive(R"({"type":"user","text":"who?","schema":7})"
                   "\n"
                   R"({"type":"user","text":"who?","schema":{"type":7}})"
                   "\n"
                   R"({"type":"user","text":"plain"})"
                   "\n");
    const std::vector<nlohmann::json> errors = of_type(all, "error");
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].at("message").get<std::string>().find("must be a JSON object") !=
          std::string::npos);
    CHECK(errors[1].at("message").get<std::string>().find("not a valid JSON Schema") !=
          std::string::npos);
    CHECK(errors[0].at("turn") == 1);
    // Neither asked the model: the one scripted answer is the third line's.
    const std::vector<nlohmann::json> results = of_type(all, "result");
    REQUIRE(results.size() == 1);
    CHECK(results[0].at("text") == "answered");
    CHECK(of_type(all, "answer_start").size() == 1);
}

TEST_CASE("the audit document has its definition, and a real one holds to it (62f)",
          "[commands][machine][schema][audit][62f]") {
    const nlohmann::json schema = apogee::commands::machine_schema();
    CHECK(std::string{apogee::commands::kMachineSchemaVersion} >= "2026-12-05");
    REQUIRE(schema.at("$defs").contains("audit_document"));
    const nlohmann::json& def = schema.at("$defs").at("audit_document");
    std::set<std::string> declared;
    std::set<std::string> entry_fields;
    for (const apogee::commands::FieldSpec& field : apogee::commands::audit_document_fields()) {
        declared.insert(std::string{field.name});
        CHECK(def.at("properties").contains(std::string{field.name}));
        if (field.name == "entries") {
            for (const apogee::commands::FieldSpec& inner : field.properties) {
                entry_fields.insert(std::string{inner.name});
            }
        }
    }
    CHECK(declared == std::set<std::string>{"object", "entries", "keep_days", "oldest", "newest",
                                            "skipped", "truncated"});
    // Every field the recorder can write is declared -- and no "person":
    // that is 63a's to add.
    for (const char* key : {"v", "time", "actor", "door", "action", "target", "detail", "outcome",
                            "status", "reason", "backend", "session", "tokens", "count"}) {
        INFO(key);
        CHECK(entry_fields.contains(key));
    }
    CHECK_FALSE(entry_fields.contains("person"));

    const apogee::testing::TempDir home{"audit-schema-" + std::to_string(std::random_device{}())};
    const std::filesystem::path dir = home.path() / "audit";
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    apogee::audit::record(
        apogee::audit::AuditEntry{.actor = {.kind = "device", .name = "phone", .peer = "10.0.0.2"},
                                  .door = "inference",
                                  .action = "POST /v1/chat/completions",
                                  .detail = {{"decision", "allow"}},
                                  .status = 200,
                                  .backend = "mock",
                                  .session = "s-1",
                                  .tokens = apogee::audit::Tokens{.prompt = 3, .completion = 4}});
    apogee::audit::close();
    std::string error;
    for (const auto& document :
         {apogee::httpserver::audit_document(dir, 90, {}, std::chrono::system_clock::now(), error),
          apogee::httpserver::audit_document(home.path() / "none", 90, {},
                                             std::chrono::system_clock::now(), error)}) {
        REQUIRE(document.has_value());
        INFO(document->dump());
        CHECK(apogee::testing::schema_violations(schema, "audit_document", *document).empty());
        for (const auto& [key, value] : document->items()) {
            CHECK(declared.contains(key));
        }
        for (const nlohmann::json& entry : document->at("entries")) {
            for (const auto& [key, value] : entry.items()) {
                INFO(key);
                CHECK(entry_fields.contains(key));
            }
        }
    }
}
