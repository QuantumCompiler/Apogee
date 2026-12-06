#include "httpserver/handler.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "agent/fetch_url.h"
#include "agent/tool.h"
#include "audit/audit.h"
#include "backends/anthropic.h"
#include "backends/google.h"
#include "backends/llamacpp.h"
#include "backends/mlx_local.h"
#include "backends/mock.h"
#include "cli/embed.h"
#include "cli/helpers.h"
#include "cli/permissions.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "embedstore/store.h"
#include "harness/harness.h"
#include "harness/lanes.h"
#include "httpserver/mux.h"
#include "logger/session.h"
#include "support/env_guard.h"
#include "support/fake_llama.h"
#include "support/fake_mcp_server.h"
#include "support/fake_mlx_driver.h"
#include "support/fake_transport.h"
#include "tools/git.h"
#include "tools/todo.h"

/// The conformance suite: every route, driven through the listener-free mux.
///
/// No socket, no thread pool, no timing. A test hands the mux an
/// `HttpRequest`, reads the `HttpResponse`, and for a streamed one runs the
/// body inline and collects the frames -- which is how a streaming turn can be
/// asserted frame by frame. The requests are shaped the way a stock OpenAI
/// client library sends them, and the assertions are on the fields such a
/// client reads back.
namespace {

using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::ChatMessage;
using apogee::harness::Config;
using apogee::harness::Harness;
using apogee::harness::Role;
using apogee::harness::ToolCall;
using apogee::httpserver::Handler;
using apogee::httpserver::HandlerOptions;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
  second:
    type: mock
    model: mock-2
    thinking: off
    thinking_budget: 300
  tiny:
    type: mock
    model: mock-tiny
    context_size: 60
  claude-sub:
    type: claude-cli
  local:
    type: llamacpp
    model_path: /nonexistent.gguf
)";

MockTurn text_turn(std::string text, apogee::harness::Usage usage = {}) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, usage};
}

MockTurn tool_turn(std::vector<ToolCall> calls) {
    return MockTurn{"", std::move(calls), apogee::harness::FinishReason::ToolCalls, {}};
}

Tool echo_tool() {
    Tool tool;
    tool.name = "echo";
    tool.description = "echoes its arguments";
    tool.run = [](std::string_view arguments) {
        return ToolOutcome{std::string{arguments}, false};
    };
    return tool;
}

HandlerOptions served_default() {
    HandlerOptions options;
    options.served = {"mock", "second", "tiny"};
    options.default_backend = "mock";
    options.unavailable["local"] = "llama.cpp is not built in";
    return options;
}

/// A provider that streams exactly the pieces it is given -- empty ones
/// included -- and can fail part way. The mock cannot emit an empty piece or
/// throw, and both are what the server's streaming paths must survive.
class ScriptedStreamProvider final : public apogee::harness::LLMProvider {
public:
    std::vector<std::string> pieces;
    /// When non-negative, throws a ProviderError after emitting this many.
    int fail_after = -1;

    [[nodiscard]] std::string_view backend_name() const noexcept override {
        return "mock";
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
        std::string full;
        int emitted = 0;
        for (const std::string& piece : pieces) {
            if (fail_after >= 0 && emitted == fail_after) {
                throw apogee::harness::ProviderError("mock", "the upstream fell over");
            }
            if (options.on_token) {
                options.on_token(piece);
            }
            full += piece;
            ++emitted;
        }
        apogee::harness::ChatResponse response;
        response.message = ChatMessage::assistant(full);
        response.model = "mock-1";
        return response;
    }

    [[nodiscard]] std::vector<apogee::harness::ModelInfo> list_models(
        const apogee::harness::CancellationToken& /*cancellation*/) override {
        return {};
    }
};

struct Fixture {
    // First, so every session file lands in a throwaway home.
    // The label carries a random suffix: ctest may run two of these test
    // processes at once, and the support TempDir's counter is per-process.
    apogee::testing::TempDir home{"serve-handler-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};

    std::shared_ptr<MockProvider> provider;
    std::shared_ptr<MockProvider> second;
    std::shared_ptr<MockProvider> tiny;
    std::unique_ptr<Harness> harness;
    ToolRegistry registry;
    std::unique_ptr<Handler> handler;
    std::unique_ptr<Mux> mux;

    explicit Fixture(std::vector<MockTurn> turns = {text_turn("mock response")},
                     HandlerOptions options = served_default(), bool with_tools = false,
                     std::shared_ptr<apogee::harness::LLMProvider> custom = nullptr) {
        MockProvider::Options primary;
        primary.backend_name = "mock";
        primary.turns = std::move(turns);
        provider = std::make_shared<MockProvider>(std::move(primary));

        MockProvider::Options other;
        other.backend_name = "second";
        other.model = "mock-2";
        other.turns = {text_turn("second response")};
        second = std::make_shared<MockProvider>(std::move(other));

        MockProvider::Options small;
        small.backend_name = "tiny";
        small.model = "mock-tiny";
        small.turns = {text_turn("mock response")};
        tiny = std::make_shared<MockProvider>(std::move(small));

        MockProvider::Options subscription;
        subscription.backend_name = "claude-sub";

        harness = std::make_unique<Harness>(apogee::harness::parse_config(kConfig, "<test>"));
        harness->register_provider("mock", custom != nullptr ? custom : provider);
        harness->register_provider("second", second);
        harness->register_provider("tiny", tiny);
        harness->register_provider("claude-sub",
                                   std::make_shared<MockProvider>(std::move(subscription)));
        harness->use_default_router();

        if (with_tools) {
            registry.add(echo_tool());
        }
        handler = std::make_unique<Handler>(*harness, std::move(options),
                                            with_tools ? &registry : nullptr);
        mux = std::make_unique<Mux>(*handler);
    }

    [[nodiscard]] HttpResponse send(const HttpRequest& request) const {
        return mux->dispatch(request);
    }
};

HttpRequest post(std::string path, const nlohmann::json& body,
                 std::map<std::string, std::string> query = {}) {
    HttpRequest request;
    request.method = "POST";
    request.path = std::move(path);
    request.body = body.dump();
    request.query = std::move(query);
    return request;
}

HttpRequest get(std::string path, std::map<std::string, std::string> query = {}) {
    HttpRequest request;
    request.method = "GET";
    request.path = std::move(path);
    request.query = std::move(query);
    return request;
}

HttpRequest del(std::string path) {
    HttpRequest request;
    request.method = "DELETE";
    request.path = std::move(path);
    return request;
}

nlohmann::json chat_body(std::string text) {
    return nlohmann::json{{"messages", nlohmann::json::array({nlohmann::json{
                                           {"role", "user"}, {"content", std::move(text)}}})}};
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

/// Runs a streamed body inline and returns every byte it wrote.
std::string collect(const HttpResponse& response) {
    REQUIRE(response.streamed());
    std::string out;
    response.stream([&out](std::string_view piece) {
        out += piece;
        return true;
    });
    return out;
}

struct Frames {
    std::vector<nlohmann::json> data;
    bool done = false;
    bool done_last = false;
};

/// Splits an SSE body into its `data:` payloads, insisting on the framing.
Frames frames(const std::string& sse) {
    Frames out;
    std::size_t start = 0;
    while (start < sse.size()) {
        const std::size_t end = sse.find("\n\n", start);
        REQUIRE(end != std::string::npos);  // every frame ends with a blank line
        const std::string block = sse.substr(start, end - start);
        start = end + 2;
        REQUIRE(block.rfind("data: ", 0) == 0);
        const std::string payload = block.substr(6);
        if (payload == "[DONE]") {
            out.done = true;
            out.done_last = start >= sse.size();
            continue;
        }
        REQUIRE_FALSE(out.done);  // nothing follows [DONE]
        const nlohmann::json json = nlohmann::json::parse(payload, nullptr, false);
        REQUIRE_FALSE(json.is_discarded());
        out.data.push_back(json);
    }
    return out;
}

std::string content_of(const Frames& parsed_frames) {
    std::string text;
    for (const nlohmann::json& frame : parsed_frames.data) {
        if (!frame.contains("choices")) {
            continue;
        }
        const nlohmann::json& delta = frame["choices"][0]["delta"];
        if (delta.contains("content") && delta["content"].is_string()) {
            text += delta["content"].get<std::string>();
        }
    }
    return text;
}

std::vector<nlohmann::json> metas(const Frames& parsed_frames) {
    std::vector<nlohmann::json> out;
    for (const nlohmann::json& frame : parsed_frames.data) {
        if (frame.contains("meta")) {
            out.push_back(frame);
        }
    }
    return out;
}

bool has_meta(const std::vector<nlohmann::json>& meta_frames, std::string_view type,
              std::string_view phase = {}) {
    for (const nlohmann::json& frame : meta_frames) {
        if (frame["meta"]["type"] == type && (phase.empty() || frame["meta"]["phase"] == phase)) {
            return true;
        }
    }
    return false;
}

constexpr std::string_view kSecret = "the zarquon protocol requires seventeen widgets";

}  // namespace

// ---------------------------------------------------------------------------
// The OpenAI shape
// ---------------------------------------------------------------------------

TEST_CASE("a non-streamed chat completion has the shape a stock client reads",
          "[httpserver][chat]") {
    const Fixture fixture;
    const HttpResponse response = fixture.send(post("/v1/chat/completions", chat_body("hello")));

    REQUIRE(response.status == 200);
    CHECK(response.content_type == "application/json");
    const nlohmann::json body = parsed(response);
    CHECK(body["object"] == "chat.completion");
    CHECK(body["id"].get<std::string>().rfind("chatcmpl-", 0) == 0);
    CHECK(body["created"].get<std::int64_t>() > 0);
    CHECK(body["model"] == "mock");
    REQUIRE(body["choices"].size() == 1);
    CHECK(body["choices"][0]["index"] == 0);
    CHECK(body["choices"][0]["message"]["role"] == "assistant");
    CHECK(body["choices"][0]["message"]["content"] == "mock response");
    CHECK(body["choices"][0]["finish_reason"] == "stop");
    // The mock reported no usage, so there is none: absent is not zero.
    CHECK_FALSE(body.contains("usage"));
    // Stateless: no session was asked for, so none exists.
    CHECK_FALSE(body.contains("session_id"));
    CHECK(response.headers.find("X-Apogee-Session-Id") == response.headers.end());
    CHECK(fixture.handler->sessions().size() == 0);
}

TEST_CASE("usage is reported exactly when the provider reported it", "[httpserver][chat]") {
    apogee::harness::Usage usage;
    usage.prompt_tokens = 12;
    usage.completion_tokens = 3;
    const Fixture fixture{{text_turn("mock response", usage)}};

    const nlohmann::json body =
        parsed(fixture.send(post("/v1/chat/completions", chat_body("hello"))));
    REQUIRE(body.contains("usage"));
    CHECK(body["usage"]["prompt_tokens"] == 12);
    CHECK(body["usage"]["completion_tokens"] == 3);
    CHECK(body["usage"]["total_tokens"] == 15);
}

TEST_CASE("a truncated answer says length, in both shapes", "[httpserver][chat]") {
    // Found live: a reasoning model that spends its whole budget thinking
    // returns an empty answer, and a server that calls that `stop` tells the
    // client nothing went wrong. `length` is the word a stock client acts on.
    const Fixture fixture{{MockTurn{"cut sh", {}, apogee::harness::FinishReason::Length, {}}}};

    const nlohmann::json body = parsed(fixture.send(post("/v1/chat/completions", chat_body("go"))));
    CHECK(body["choices"][0]["finish_reason"] == "length");

    nlohmann::json streamed = chat_body("go");
    streamed["stream"] = true;
    const Frames parsed_frames =
        frames(collect(fixture.send(post("/v1/chat/completions", streamed))));
    CHECK(parsed_frames.data.back()["choices"][0]["finish_reason"] == "length");
    CHECK(parsed(fixture.send(
              post("/v1/completions",
                   nlohmann::json{{"prompt", "go"}})))["choices"][0]["finish_reason"] == "length");
}

TEST_CASE("a streamed chat completion frames chunks and ends with the DONE sentinel",
          "[httpserver][sse]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hello");
    body["stream"] = true;
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));

    REQUIRE(response.status == 200);
    CHECK(response.content_type == "text/event-stream");
    const Frames parsed_frames = frames(collect(response));

    CHECK(parsed_frames.done);
    CHECK(parsed_frames.done_last);
    REQUIRE(parsed_frames.data.size() >= 3);
    // The first chunk names the role; the last carries the finish reason with
    // an empty delta; the ones between carry the answer, split as the
    // provider streamed it.
    CHECK(parsed_frames.data.front()["choices"][0]["delta"]["role"] == "assistant");
    CHECK(parsed_frames.data.front()["choices"][0]["finish_reason"].is_null());
    CHECK(parsed_frames.data.back()["choices"][0]["finish_reason"] == "stop");
    CHECK(parsed_frames.data.back()["choices"][0]["delta"].empty());
    for (const nlohmann::json& frame : parsed_frames.data) {
        CHECK(frame["object"] == "chat.completion.chunk");
        CHECK(frame["id"] == parsed_frames.data.front()["id"]);
    }
    CHECK(content_of(parsed_frames) == "mock response");
    // Nothing asked for events, so nothing carries a meta field.
    CHECK(metas(parsed_frames).empty());
}

TEST_CASE("stream false never produces SSE", "[httpserver][sse]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hello");
    body["stream"] = false;
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    CHECK_FALSE(response.streamed());
    CHECK(parsed(response)["object"] == "chat.completion");
}

TEST_CASE("a served request thinks as its backend is configured to", "[httpserver][thinking]") {
    // 26i: mode parity -- `serve` applies a backend's `thinking` and
    // `thinking_budget` as chat and complete do. A request carries no override.
    const Fixture fixture;
    nlohmann::json body = chat_body("hello");
    body["model"] = "second";
    REQUIRE(fixture.send(post("/v1/chat/completions", body)).status == 200);
    REQUIRE_FALSE(fixture.second->requests().empty());
    CHECK(fixture.second->requests().back().thinking.off());
    CHECK(fixture.second->requests().back().thinking.budget == 300);

    // The legacy completion route too.
    REQUIRE(
        fixture
            .send(post("/v1/completions", nlohmann::json{{"model", "second"}, {"prompt", "hello"}}))
            .status == 200);
    CHECK(fixture.second->requests().back().thinking.off());

    // A backend that says nothing thinks as its model does.
    REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("hello"))).status == 200);
    CHECK(fixture.provider->requests().back().thinking.mode == apogee::harness::ThinkingMode::On);
    CHECK_FALSE(fixture.provider->requests().back().thinking.budget.has_value());
}

TEST_CASE("meta-frames appear only when asked for, always on an empty delta",
          "[httpserver][sse][events]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hello");
    body["stream"] = true;
    body["apogee_events"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));

    const std::vector<nlohmann::json> meta_frames = metas(parsed_frames);
    REQUIRE_FALSE(meta_frames.empty());
    CHECK(has_meta(meta_frames, "thinking", "start"));
    CHECK(has_meta(meta_frames, "token_count"));
    for (const nlohmann::json& frame : meta_frames) {
        // THE contract: a meta-frame contributes nothing to the answer a
        // spec-compliant client concatenates.
        CHECK(frame["choices"][0]["delta"]["content"] == "");
        CHECK(frame["object"] == "chat.completion.chunk");
        CHECK(frame["meta"].contains("type"));
        CHECK(frame["meta"].contains("phase"));
    }
    // And the answer is still whole.
    CHECK(content_of(parsed_frames) == "mock response");
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

TEST_CASE("tool calls run server-side and the client sees only the final answer",
          "[httpserver][tools]") {
    ToolCall call;
    call.id = "call_1";
    call.name = "echo";
    call.arguments = R"({"text":"hi"})";
    const Fixture fixture{{tool_turn({call}), text_turn("after the tool")}, served_default(), true};

    SECTION("non-streamed") {
        const HttpResponse response =
            fixture.send(post("/v1/chat/completions", chat_body("use the tool")));
        REQUIRE(response.status == 200);
        const nlohmann::json body = parsed(response);
        CHECK(body["choices"][0]["message"]["content"] == "after the tool");
        CHECK_FALSE(body["choices"][0]["message"].contains("tool_calls"));
        REQUIRE(body.contains("apogee_tool_calls"));
        CHECK(body["apogee_tool_calls"] == nlohmann::json::array({"echo"}));
        CHECK(response.headers.at("X-Apogee-Tools-Used") == "echo");
        // The loop ran twice: the tool turn, then the answer.
        CHECK(fixture.provider->turn_count() == 2);
    }

    SECTION("streamed, with events") {
        nlohmann::json body = chat_body("use the tool");
        body["stream"] = true;
        body["apogee_events"] = true;
        const Frames parsed_frames =
            frames(collect(fixture.send(post("/v1/chat/completions", body))));
        CHECK(content_of(parsed_frames) == "after the tool");
        const std::vector<nlohmann::json> meta_frames = metas(parsed_frames);
        CHECK(has_meta(meta_frames, "tool_call", "start"));
        CHECK(has_meta(meta_frames, "tool_call", "done"));
        for (const nlohmann::json& frame : meta_frames) {
            if (frame["meta"]["type"] == "tool_call") {
                CHECK(frame["meta"]["name"] == "echo");
            }
        }
        CHECK(parsed_frames.data.back()["apogee_tool_calls"] == nlohmann::json::array({"echo"}));
    }
}

TEST_CASE("tool_mode selects the tools a request may use", "[httpserver][tools]") {
    const Fixture fixture{{text_turn("mock response")}, served_default(), true};

    nlohmann::json all = chat_body("hi");
    all["tool_mode"] = "all";
    CHECK(fixture.send(post("/v1/chat/completions", all)).status == 200);
    REQUIRE_FALSE(fixture.provider->requests().empty());
    CHECK(fixture.provider->requests().back().tools.size() == 1);
    CHECK(fixture.provider->requests().back().tools.front().name == "echo");

    nlohmann::json none = chat_body("hi");
    none["tool_mode"] = "none";
    CHECK(fixture.send(post("/v1/chat/completions", none)).status == 200);
    CHECK(fixture.provider->requests().back().tools.empty());

    nlohmann::json bogus = chat_body("hi");
    bogus["tool_mode"] = "everything";
    const HttpResponse refused = fixture.send(post("/v1/chat/completions", bogus));
    CHECK(refused.status == 400);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find("tool_mode") !=
          std::string::npos);
}

TEST_CASE("a served request with many tools offers the ones its question needs",
          "[httpserver][tools][tool_selection]") {
    // 26g: past the threshold, each request runs a selection of its own over
    // the server's one ranker.
    const auto numbered = [](int index) {
        Tool tool;
        tool.name = "tool_" + std::to_string(index);
        tool.description = "does thing number " + std::to_string(index);
        tool.run = [](std::string_view) { return ToolOutcome{"ok", false}; };
        return tool;
    };
    ToolRegistry all;
    all.add(echo_tool());
    for (int index = 0; index < 17; ++index) {
        all.add(numbered(index));
    }
    HandlerOptions options = served_default();
    options.tool_ranker = std::make_shared<const apogee::agentloop::ToolRanker>(
        all.definitions(), all.definition_hashes(), std::nullopt);
    Fixture fixture{{text_turn("mock response")}, std::move(options), true};
    for (int index = 0; index < 17; ++index) {
        fixture.registry.add(numbered(index));
    }

    CHECK(
        fixture.send(post("/v1/chat/completions", chat_body("echoes its arguments back"))).status ==
        200);
    REQUIRE_FALSE(fixture.provider->requests().empty());
    const auto& tools = fixture.provider->requests().back().tools;
    CHECK(tools.size() < all.size());
    const auto offers = [&tools](std::string_view name) {
        return std::ranges::any_of(tools, [name](const auto& tool) { return tool.name == name; });
    };
    CHECK(offers("echo"));
    CHECK(offers("find_tools"));
}

// ---------------------------------------------------------------------------
// An app's own tools (60c): handed back, never run
// ---------------------------------------------------------------------------

namespace {

/// One OpenAI function tool, as a stock client sends it.
nlohmann::json function_tool(std::string name) {
    return nlohmann::json{
        {"type", "function"},
        {"function",
         {{"name", std::move(name)},
          {"description", "Searches the app's own job store."},
          {"parameters", {{"type", "object"}, {"properties", {{"q", {{"type", "string"}}}}}}}}}};
}

nlohmann::json with_client_tool(nlohmann::json body) {
    body["tools"] = nlohmann::json::array({function_tool("search_postings")});
    return body;
}

MockTurn calls_search() {
    ToolCall call;
    call.id = "call_1";
    call.name = "search_postings";
    call.arguments = R"({"q":"rust"})";
    return tool_turn({call});
}

}  // namespace

TEST_CASE("an app's tool call is handed back with finish_reason tool_calls, and nothing runs",
          "[httpserver][tools][60c]") {
    const Fixture fixture{{calls_search(), text_turn("saw {{last_tool_result}}")}};
    const HttpResponse response =
        fixture.send(post("/v1/chat/completions", with_client_tool(chat_body("find rust jobs"))));
    REQUIRE(response.status == 200);
    const nlohmann::json body = parsed(response);
    const nlohmann::json& choice = body["choices"][0];
    CHECK(choice["finish_reason"] == "tool_calls");
    CHECK(choice["message"]["role"] == "assistant");
    CHECK(choice["message"]["content"].is_null());
    REQUIRE(choice["message"]["tool_calls"].size() == 1);
    const nlohmann::json& call = choice["message"]["tool_calls"][0];
    CHECK(call["id"] == "call_1");
    CHECK(call["type"] == "function");
    CHECK(call["function"]["name"] == "search_postings");
    CHECK(call["function"]["arguments"] == R"({"q":"rust"})");
    CHECK_FALSE(call.contains("index"));
    CHECK_FALSE(body.contains("apogee_tool_calls"));
    CHECK_FALSE(response.headers.contains("X-Apogee-Tools-Used"));
    // The model was called once: the turn stopped there.
    CHECK(fixture.provider->turn_count() == 1);
    // The app's tool was offered as the app wrote it.
    REQUIRE(fixture.provider->requests().back().tools.size() == 1);
    CHECK(fixture.provider->requests().back().tools[0].name == "search_postings");

    // The stateless continuation: the history re-sent with the tool message.
    nlohmann::json next = with_client_tool(chat_body("find rust jobs"));
    next["messages"].push_back(choice["message"]);
    next["messages"].push_back(
        {{"role", "tool"}, {"tool_call_id", "call_1"}, {"content", "[3 postings]"}});
    const HttpResponse answered = fixture.send(post("/v1/chat/completions", next));
    REQUIRE(answered.status == 200);
    const nlohmann::json final_body = parsed(answered);
    CHECK(final_body["choices"][0]["finish_reason"] == "stop");
    CHECK(final_body["choices"][0]["message"]["content"] == "saw [3 postings]");
    CHECK_FALSE(final_body["choices"][0]["message"].contains("tool_calls"));
}

TEST_CASE("a streamed hand-back sends delta.tool_calls, then tool_calls, then DONE",
          "[httpserver][tools][sse][60c]") {
    const Fixture fixture{{calls_search()}};
    nlohmann::json body = with_client_tool(chat_body("find rust jobs"));
    body["stream"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));
    CHECK(parsed_frames.done);
    CHECK(parsed_frames.done_last);
    REQUIRE(parsed_frames.data.size() >= 2);
    const nlohmann::json& last = parsed_frames.data.back();
    CHECK(last["choices"][0]["finish_reason"] == "tool_calls");
    CHECK_FALSE(last.contains("apogee_tool_calls"));
    const nlohmann::json& calls = parsed_frames.data[parsed_frames.data.size() - 2];
    const nlohmann::json& delta = calls["choices"][0]["delta"]["tool_calls"];
    REQUIRE(delta.size() == 1);
    CHECK(delta[0]["index"] == 0);
    CHECK(delta[0]["id"] == "call_1");
    CHECK(delta[0]["type"] == "function");
    CHECK(delta[0]["function"]["name"] == "search_postings");
    CHECK(delta[0]["function"]["arguments"] == R"({"q":"rust"})");
}

TEST_CASE("on a session the server's tool runs, only the app's is handed back, and the turn ends",
          "[httpserver][tools][session][60c]") {
    ToolCall server_call;
    server_call.id = "c_server";
    server_call.name = "echo";
    server_call.arguments = R"({"text":"hi"})";
    ToolCall client_call;
    client_call.id = "c_client";
    client_call.name = "search_postings";
    client_call.arguments = R"({"q":"rust"})";
    const Fixture fixture{
        {tool_turn({server_call, client_call}), text_turn("done: {{last_tool_result}}")},
        served_default(),
        true};
    nlohmann::json first = with_client_tool(chat_body("look"));
    first["session_id"] = "new";
    const HttpResponse paused = fixture.send(post("/v1/chat/completions", first));
    REQUIRE(paused.status == 200);
    const nlohmann::json paused_body = parsed(paused);
    const std::string id = paused_body["session_id"].get<std::string>();
    const nlohmann::json& handed = paused_body["choices"][0]["message"]["tool_calls"];
    REQUIRE(handed.size() == 1);
    CHECK(handed[0]["id"] == "c_client");
    // The server's own ran, and is named as it always was.
    CHECK(paused_body["apogee_tool_calls"] == nlohmann::json::array({"echo"}));
    // Listed as waiting on the app's call; the paused half not yet saved.
    const nlohmann::json listed = parsed(fixture.send(get("/v1/sessions/" + id)));
    CHECK(listed["waiting_on_client_tools"] == nlohmann::json::array({"c_client"}));
    CHECK(listed["turn_count"] == 0);

    // A continuation that answers nothing is refused, naming the pending id.
    nlohmann::json wrong = with_client_tool(chat_body("never mind"));
    wrong["session_id"] = id;
    const HttpResponse refused = fixture.send(post("/v1/chat/completions", wrong));
    CHECK(refused.status == 400);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find("c_client") !=
          std::string::npos);

    // The continuation carries only the tool message.
    nlohmann::json next{
        {"session_id", id},
        {"tools", nlohmann::json::array({function_tool("search_postings")})},
        {"messages",
         nlohmann::json::array({nlohmann::json{
             {"role", "tool"}, {"tool_call_id", "c_client"}, {"content", "[3 postings]"}}})}};
    const HttpResponse finished = fixture.send(post("/v1/chat/completions", next));
    REQUIRE(finished.status == 200);
    CHECK(parsed(finished)["choices"][0]["message"]["content"] == "done: [3 postings]");
    CHECK(parsed(finished)["choices"][0]["finish_reason"] == "stop");

    // The saved chat holds both calls and both results.
    const nlohmann::json detail = parsed(fixture.send(get("/v1/sessions/" + id)));
    CHECK_FALSE(detail.contains("waiting_on_client_tools"));
    CHECK(detail["turn_count"] == 1);
    const apogee::logger::LoadedSession loaded = apogee::logger::load(id, {});
    std::vector<std::string> results;
    std::size_t calls = 0;
    for (const ChatMessage& message : loaded.session.messages) {
        calls += message.tool_calls.size();
        if (message.role == Role::Tool) {
            results.push_back(message.tool_call_id);
        }
    }
    CHECK(calls == 2);
    std::ranges::sort(results);
    CHECK(results == std::vector<std::string>{"c_client", "c_server"});
}

TEST_CASE("what the door cannot honor is a 400 that says why, never ignored",
          "[httpserver][tools][60c]") {
    const Fixture fixture{{text_turn("mock response")}, served_default(), true};
    const auto refusal = [&fixture](const nlohmann::json& body) {
        const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
        CHECK(response.status == 400);
        return parsed(response)["error"]["message"].get<std::string>();
    };
    nlohmann::json functions = chat_body("hi");
    functions["functions"] = nlohmann::json::array({{{"name", "mine"}}});
    CHECK(refusal(functions).find("send tools") != std::string::npos);
    nlohmann::json function_call = chat_body("hi");
    function_call["function_call"] = "auto";
    CHECK(refusal(function_call).find("function_call") != std::string::npos);
    nlohmann::json required = with_client_tool(chat_body("hi"));
    required["tool_choice"] = "required";
    CHECK(refusal(required).find("accepted: auto, none") != std::string::npos);
    nlohmann::json named = with_client_tool(chat_body("hi"));
    named["tool_choice"] = {{"type", "function"}, {"function", {{"name", "search_postings"}}}};
    CHECK(refusal(named).find("naming a function") != std::string::npos);
    nlohmann::json reserved = chat_body("hi");
    reserved["tools"] = nlohmann::json::array({function_tool("find_tools")});
    CHECK(refusal(reserved).find("reserved") != std::string::npos);
    nlohmann::json prefixed = chat_body("hi");
    prefixed["tools"] = nlohmann::json::array({function_tool("mcp__x__y")});
    CHECK(refusal(prefixed).find("mcp__") != std::string::npos);
    nlohmann::json bad_name = chat_body("hi");
    bad_name["tools"] = nlohmann::json::array({function_tool("no spaces")});
    CHECK(refusal(bad_name).find("letters, digits") != std::string::npos);
    nlohmann::json many = chat_body("hi");
    many["tools"] = nlohmann::json::array();
    for (int index = 0; index < 129; ++index) {
        many["tools"].push_back(function_tool("t" + std::to_string(index)));
    }
    CHECK(refusal(many).find("at most 128") != std::string::npos);
    nlohmann::json big = chat_body("hi");
    nlohmann::json heavy = function_tool("heavy");
    heavy["function"]["description"] = std::string(70 * 1024, 'x');
    big["tools"] = nlohmann::json::array({heavy});
    CHECK(refusal(big).find("64 KB") != std::string::npos);
    nlohmann::json stateless_all = with_client_tool(chat_body("hi"));
    stateless_all["tool_mode"] = "all";
    CHECK(refusal(stateless_all).find("session_id") != std::string::npos);
    nlohmann::json clash = chat_body("hi");
    clash["tools"] = nlohmann::json::array({function_tool("echo")});
    clash["session_id"] = "new";
    const std::string clashed = refusal(clash);
    CHECK(clashed.find("'echo' clashes") != std::string::npos);
    CHECK(clashed.find("tool_mode \"none\"") != std::string::npos);
    // Nothing reached the model.
    CHECK(fixture.provider->turn_count() == 0);
    // An empty list is what some clients send by default, and means nothing.
    nlohmann::json empty = chat_body("hi");
    empty["tools"] = nlohmann::json::array();
    CHECK(fixture.send(post("/v1/chat/completions", empty)).status == 200);
}

TEST_CASE("a stateless request with tools offers the app's tools alone; tool_choice none, none",
          "[httpserver][tools][60c]") {
    const Fixture fixture{{text_turn("mock response")}, served_default(), true};
    CHECK(fixture.send(post("/v1/chat/completions", with_client_tool(chat_body("hi")))).status ==
          200);
    const auto& tools = fixture.provider->requests().back().tools;
    REQUIRE(tools.size() == 1);
    CHECK(tools[0].name == "search_postings");
    nlohmann::json none = with_client_tool(chat_body("hi"));
    none["tool_choice"] = "none";
    CHECK(fixture.send(post("/v1/chat/completions", none)).status == 200);
    // The app's tools withheld; the server's follow tool_mode as before.
    REQUIRE(fixture.provider->requests().back().tools.size() == 1);
    CHECK(fixture.provider->requests().back().tools[0].name == "echo");
}

TEST_CASE("parallel_tool_calls false hands back the first client call and says so",
          "[httpserver][tools][60c]") {
    ToolCall a{"c1", "search_postings", "{}"};
    ToolCall b{"c2", "read_posting", "{}"};
    const Fixture fixture{{tool_turn({a, b})}};
    nlohmann::json body = chat_body("hi");
    body["tools"] =
        nlohmann::json::array({function_tool("search_postings"), function_tool("read_posting")});
    body["parallel_tool_calls"] = false;
    body["stream"] = true;
    body["apogee_events"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));
    const nlohmann::json& delta =
        parsed_frames.data[parsed_frames.data.size() - 2]["choices"][0]["delta"]["tool_calls"];
    REQUIRE(delta.size() == 1);
    CHECK(delta[0]["id"] == "c1");
    bool said = false;
    for (const nlohmann::json& frame : metas(parsed_frames)) {
        said = said || (frame["meta"]["type"] == "notice" &&
                        frame["meta"]["detail"].get<std::string>().find("read_posting") !=
                            std::string::npos);
    }
    CHECK(said);
    nlohmann::json bogus = with_client_tool(chat_body("hi"));
    bogus["parallel_tool_calls"] = "no";
    CHECK(fixture.send(post("/v1/chat/completions", bogus)).status == 400);
}

TEST_CASE("a request without tools answers byte for byte as before", "[httpserver][tools][60c]") {
    // The golden: the fields a stock client reads, and nothing new.
    const Fixture fixture;
    const nlohmann::json body = parsed(fixture.send(post("/v1/chat/completions", chat_body("hi"))));
    const nlohmann::json& message = body["choices"][0]["message"];
    CHECK(message == nlohmann::json{{"role", "assistant"}, {"content", "mock response"}});
    CHECK(body["choices"][0]["finish_reason"] == "stop");
    std::vector<std::string> keys;
    for (const auto& [key, value] : body.items()) {
        keys.push_back(key);
    }
    CHECK(keys == std::vector<std::string>{"choices", "created", "id", "model", "object"});
}

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

TEST_CASE("every refusal takes the OpenAI error shape", "[httpserver][errors]") {
    const Fixture fixture;

    HttpRequest garbage;
    garbage.method = "POST";
    garbage.path = "/v1/chat/completions";
    garbage.body = "not json";
    const HttpResponse not_json = fixture.send(garbage);
    CHECK(not_json.status == 400);
    const nlohmann::json envelope = parsed(not_json);
    CHECK(envelope["error"]["type"] == "invalid_request_error");
    CHECK(envelope["error"]["message"].is_string());

    const HttpResponse empty = fixture.send(post("/v1/chat/completions", nlohmann::json::object()));
    CHECK(empty.status == 400);
    CHECK(parsed(empty)["error"]["message"].get<std::string>().find("messages") !=
          std::string::npos);

    nlohmann::json bad_role{
        {"messages", nlohmann::json::array({nlohmann::json{{"role", "robot"}, {"content", "x"}}})}};
    const HttpResponse role = fixture.send(post("/v1/chat/completions", bad_role));
    CHECK(role.status == 400);
    CHECK(parsed(role)["error"]["message"].get<std::string>().find("robot") != std::string::npos);
}

TEST_CASE("an unknown model is a 400 naming what is served", "[httpserver][routing]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hi");
    body["model"] = "sonnnet";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    CHECK(response.status == 400);
    const std::string message = parsed(response)["error"]["message"];
    CHECK(message.find("sonnnet") != std::string::npos);
    CHECK(message.find("serving: mock") != std::string::npos);
}

TEST_CASE("a vendor-CLI backend is refused by type, even when served and built",
          "[httpserver][routing]") {
    HandlerOptions options = served_default();
    options.served.push_back("claude-sub");
    const Fixture fixture{{text_turn("mock response")}, options};
    nlohmann::json body = chat_body("hi");
    body["model"] = "claude-sub";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    CHECK(response.status == 400);
    CHECK(parsed(response)["error"]["message"].get<std::string>().find("vendor CLI") !=
          std::string::npos);

    // The refusal is about credentials, never runtimes (27c): every vendor
    // CLI is refused by type, and no local type -- llamacpp, mlx -- is.
    using apogee::harness::BackendType;
    for (const BackendType type : {BackendType::ClaudeCli, BackendType::CodexCli,
                                   BackendType::GeminiCli, BackendType::OllamaCli}) {
        CHECK(apogee::httpserver::is_vendor_cli(type));
    }
    for (const BackendType type :
         {BackendType::Mlx, BackendType::LlamaCpp, BackendType::Mock, BackendType::Anthropic,
          BackendType::OpenAI, BackendType::Google}) {
        CHECK_FALSE(apogee::httpserver::is_vendor_cli(type));
    }
}

TEST_CASE(
    "an mlx backend serves a stock client's streamed chat completion: local compute behind the "
    "same loop, not refused by type",
    "[httpserver][routing][mlx]") {
    // 27c: the serve-policy decision made structural. The real provider over
    // a scripted driver -- its own child, its own framing -- behind the
    // listener-free mux, asked as an OpenAI client asks.
    auto driver = std::make_shared<apogee::testing::DriverState>();
    driver->replies = {
        R"({"type":"text","id":{id},"text":"Local "})"
        "\n"
        R"({"type":"text","id":{id},"text":"weights, "})"
        "\n"
        R"({"type":"text","id":{id},"text":"no port."})"
        "\n"
        R"({"type":"done","id":{id},"finish":"stop","prompt_tokens":12,"cached_tokens":0,)"
        R"("completion_tokens":5})"
        "\n"};
    int spawns = 0;
    apogee::backends::MlxLocalProvider::Options mlx_options;
    mlx_options.backend_name = "mlx-local";
    mlx_options.model = "Llama-3.2-1B-Instruct";
    mlx_options.model_dir = "/models/llama";
    mlx_options.info.model_type = "llama";
    mlx_options.info.chat_template = true;
    auto provider = std::make_shared<apogee::backends::MlxLocalProvider>(
        std::move(mlx_options),
        [driver, &spawns](const apogee::platform::ChildCommand&,
                          std::string&) -> std::unique_ptr<apogee::testing::FakeDriver> {
            ++spawns;
            return std::make_unique<apogee::testing::FakeDriver>(driver);
        });

    const apogee::testing::TempDir home{"serve-mlx-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    Harness harness{apogee::harness::parse_config(
        "models:\n  default: mlx-local\nbackends:\n  mlx-local:\n    type: mlx\n"
        "    model_path: /models/llama\n  claude-sub:\n    type: claude-cli\n",
        "<test>")};
    harness.register_provider("mlx-local", provider);
    MockProvider::Options subscription;
    subscription.backend_name = "claude-sub";
    harness.register_provider("claude-sub",
                              std::make_shared<MockProvider>(std::move(subscription)));
    harness.use_default_router();
    HandlerOptions options;
    options.served = {"mlx-local", "claude-sub"};
    options.default_backend = "mlx-local";
    Handler handler{harness, options, nullptr};
    Mux mux{handler};

    nlohmann::json body = chat_body("Where does this run?");
    body["model"] = "mlx-local";
    body["stream"] = true;
    const HttpResponse response = mux.dispatch(post("/v1/chat/completions", body));
    REQUIRE(response.status == 200);
    CHECK(response.content_type == "text/event-stream");
    const Frames streamed = frames(collect(response));
    CHECK(streamed.done);
    CHECK(streamed.done_last);
    CHECK(content_of(streamed) == "Local weights, no port.");
    // Streamed as the driver spoke: more than one content chunk.
    int chunks = 0;
    for (const nlohmann::json& frame : streamed.data) {
        const nlohmann::json& delta = frame["choices"][0]["delta"];
        chunks += delta.contains("content") && delta["content"].is_string() ? 1 : 0;
    }
    CHECK(chunks >= 2);
    CHECK(streamed.data.back()["choices"][0]["finish_reason"] == "stop");
    // The question reached the driver as one generate line.
    REQUIRE_FALSE(driver->writes.empty());
    const nlohmann::json sent = nlohmann::json::parse(driver->writes.front());
    CHECK(sent["type"] == "generate");
    CHECK(sent["messages"].back()["content"] == "Where does this run?");

    // The same server refuses the vendor CLI beside it, by type.
    body["model"] = "claude-sub";
    body["stream"] = false;
    const HttpResponse refused = mux.dispatch(post("/v1/chat/completions", body));
    CHECK(refused.status == 400);
    CHECK(parsed(refused)["error"]["message"].get<std::string>().find("vendor CLI") !=
          std::string::npos);

    // A second turn, unstreamed, on the same child: one driver per provider.
    body["model"] = "mlx-local";
    const HttpResponse again = mux.dispatch(post("/v1/chat/completions", body));
    REQUIRE(again.status == 200);
    CHECK(parsed(again)["choices"][0]["message"]["content"] == "Local weights, no port.");
    CHECK(spawns == 1);
}

TEST_CASE("a configured but unbuilt backend is a 503 with its own reason",
          "[httpserver][routing]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hi");
    body["model"] = "local";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    CHECK(response.status == 503);
    const nlohmann::json envelope = parsed(response);
    CHECK(envelope["error"]["type"] == "backend_unavailable");
    CHECK(envelope["error"]["message"].get<std::string>().find("llama.cpp is not built in") !=
          std::string::npos);
}

TEST_CASE("a request without a model lands on the served default", "[httpserver][routing]") {
    HandlerOptions options = served_default();
    options.default_backend = "second";
    const Fixture fixture{{text_turn("mock response")}, options};
    const nlohmann::json body = parsed(fixture.send(post("/v1/chat/completions", chat_body("hi"))));
    CHECK(body["choices"][0]["message"]["content"] == "second response");
    CHECK(fixture.second->turn_count() == 1);
    CHECK(fixture.provider->turn_count() == 0);
    // Named by its model id rather than its key, the same entry answers.
    nlohmann::json by_id = chat_body("hi");
    by_id["model"] = "mock-2";
    CHECK(fixture.send(post("/v1/chat/completions", by_id)).status == 200);
    CHECK(fixture.second->turn_count() == 2);
}

TEST_CASE("a provider failure is a 502, or an error frame that still ends the stream",
          "[httpserver][errors]") {
    auto scripted = std::make_shared<ScriptedStreamProvider>();
    scripted->pieces = {"one", "two", "three"};
    scripted->fail_after = 1;
    const Fixture fixture{{}, served_default(), false, scripted};

    const HttpResponse blocking = fixture.send(post("/v1/chat/completions", chat_body("hi")));
    CHECK(blocking.status == 502);
    CHECK(parsed(blocking)["error"]["type"] == "backend_error");

    nlohmann::json body = chat_body("hi");
    body["stream"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));
    CHECK(parsed_frames.done_last);
    bool saw_error = false;
    for (const nlohmann::json& frame : parsed_frames.data) {
        if (frame.contains("error")) {
            saw_error = true;
            CHECK(frame["error"]["type"] == "backend_error");
        }
    }
    CHECK(saw_error);
    CHECK(content_of(parsed_frames) == "one");
}

namespace {

/// A provider over a scripted wire, served as `mock`: one attempt, no sleep.
template <typename Provider>
std::shared_ptr<Provider> over_the_wire(apogee::testing::FakeTransport::Reply reply) {
    typename Provider::Options options;
    options.backend_name = "mock";
    options.api_key = "test-key";
    apogee::backends::RetryPolicy policy;
    policy.max_attempts = 1;
    auto client = std::make_unique<apogee::backends::HttpClient>(
        std::make_unique<apogee::testing::FakeTransport>(
            std::vector<apogee::testing::FakeTransport::Reply>{std::move(reply)}),
        policy);
    client->set_sleeper([](std::chrono::milliseconds) {});
    return std::make_shared<Provider>(std::move(options), std::move(client));
}

}  // namespace

TEST_CASE("a direct-API or local backend's failure is a 502 backend_error, streamed and not",
          "[httpserver][errors]") {
    // Each reached `serve` as something other than the entry's failure
    // (57c): a transport failure as a 500 server_error, a cut stream or a
    // blocked prompt as an answer finished with `stop`, a llama.cpp context
    // refused as server_error.
    using apogee::testing::FakeTransport;

    struct Case {
        std::string_view name;
        std::shared_ptr<apogee::harness::LLMProvider> provider;
        std::string said;
    };

    auto local = [] {
        auto runtime = std::make_unique<apogee::testing::FakeLlamaRuntime>();
        runtime->context_error = "llama.cpp: could not create a context for this model";
        apogee::backends::LlamaCppProvider::Options options;
        options.backend_name = "mock";
        options.model = "test-model";
        options.model_path = "/models/test.gguf";
        return std::make_shared<apogee::backends::LlamaCppProvider>(std::move(options),
                                                                    std::move(runtime));
    };
    const std::string anthropic_cut =
        "event: message_start\n"
        R"(data: {"type":"message_start","message":{"model":"m","usage":{"input_tokens":3}}})"
        "\n\nevent: content_block_start\n"
        R"(data: {"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}})"
        "\n\nevent: content_block_delta\n"
        R"(data: {"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"half an"}})"
        "\n\n";
    std::vector<Case> cases;
    cases.push_back({"a connection that could not be made",
                     over_the_wire<apogee::backends::AnthropicProvider>(
                         {.status = 0,
                          .transport_error = true,
                          .error_message = "request failed: Couldn't connect to server"}),
                     "mock: request failed: Couldn't connect to server"});
    cases.push_back(
        {"a stream cut before its end",
         over_the_wire<apogee::backends::AnthropicProvider>({.status = 200, .body = anthropic_cut}),
         "mock: the response stream ended before the answer finished"});
    cases.push_back({"a blocked prompt",
                     over_the_wire<apogee::backends::GoogleProvider>(
                         {.status = 200,
                          .body = "data: {\"promptFeedback\":{\"blockReason\":\"SAFETY\"}}\n\n"}),
                     "mock: the prompt was blocked (SAFETY)"});
    cases.push_back({"a context llama.cpp could not make", local(),
                     "mock: llama.cpp: could not create a context for this model"});

    for (const Case& c : cases) {
        INFO(c.name);
        const Fixture fixture{{}, served_default(), false, c.provider};
        const HttpResponse blocking = fixture.send(post("/v1/chat/completions", chat_body("hi")));
        CHECK(blocking.status == 502);
        CHECK(parsed(blocking)["error"]["type"] == "backend_error");
        CHECK(parsed(blocking)["error"]["message"] == c.said);

        nlohmann::json body = chat_body("hi");
        body["stream"] = true;
        const Frames streamed = frames(collect(fixture.send(post("/v1/chat/completions", body))));
        CHECK(streamed.done_last);
        bool saw_error = false;
        for (const nlohmann::json& frame : streamed.data) {
            if (frame.contains("error")) {
                saw_error = true;
                CHECK(frame["error"]["type"] == "backend_error");
                CHECK(frame["error"]["message"] == c.said);
            }
            // Never an answer finished as if it were whole.
            if (frame.contains("choices")) {
                CHECK(frame["choices"][0]["finish_reason"].is_null());
            }
        }
        CHECK(saw_error);
    }
}

namespace {

/// U+FFFD, the replacement character, as UTF-8.
constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

/// Whether any frame of a stream is an error.
bool any_error(const Frames& parsed_frames) {
    return std::ranges::any_of(parsed_frames.data,
                               [](const nlohmann::json& frame) { return frame.contains("error"); });
}

/// The last message session `id` keeps on disk, or nothing when it keeps none.
std::string last_saved(const std::string& id) {
    const std::vector<ChatMessage> messages = apogee::logger::load(id, {}).session.messages;
    return messages.empty() ? std::string{} : messages.back().content.plain_text();
}

/// The text of a `/v1/completions` stream.
std::string completion_text(const Frames& parsed_frames) {
    std::string text;
    for (const nlohmann::json& frame : parsed_frames.data) {
        if (frame.contains("choices")) {
            text += frame["choices"][0]["text"].get<std::string>();
        }
    }
    return text;
}

}  // namespace

TEST_CASE("a character split across streamed pieces reaches an SSE client whole",
          "[httpserver][sse][utf8]") {
    // A valid é cut between two pieces -- llama.cpp says a byte-fallback
    // token a byte at a time. Each chunk used to be written as it came, and
    // half a character is not JSON: the stream ended in a server_error.
    auto scripted = std::make_shared<ScriptedStreamProvider>();
    scripted->pieces = {"caf\xC3", "\xA9 ok"};
    const Fixture fixture{{}, served_default(), false, scripted};

    nlohmann::json body = chat_body("hi");
    body["stream"] = true;
    body["session_id"] = "new";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    const std::string id = response.headers.at("X-Apogee-Session-Id");
    const Frames chat = frames(collect(response));
    CHECK_FALSE(any_error(chat));
    CHECK(content_of(chat) == "caf\xC3\xA9 ok");
    // What the client read is what the session keeps.
    CHECK(last_saved(id) == "caf\xC3\xA9 ok");

    const Frames completion = frames(collect(
        fixture.send(post("/v1/completions", nlohmann::json{{"prompt", "hi"}, {"stream", true}}))));
    CHECK_FALSE(any_error(completion));
    CHECK(completion_text(completion) == "caf\xC3\xA9 ok");
}

TEST_CASE("an answer that ends inside a character ends in U+FFFD, streamed or not",
          "[httpserver][utf8]") {
    // llama.cpp stopping at max_tokens halfway through a character: every
    // route answers with the replacement character where the bytes stopped,
    // and a session keeps exactly what its client was sent.
    auto scripted = std::make_shared<ScriptedStreamProvider>();
    scripted->pieces = {"caf\xC3"};
    const Fixture fixture{{}, served_default(), false, scripted};
    const std::string replaced = "caf" + std::string{kReplacement};

    nlohmann::json streamed = chat_body("hi");
    streamed["stream"] = true;
    const Frames chat = frames(collect(fixture.send(post("/v1/chat/completions", streamed))));
    CHECK_FALSE(any_error(chat));
    CHECK(content_of(chat) == replaced);

    nlohmann::json blocking = chat_body("hi");
    blocking["session_id"] = "new";
    const HttpResponse answered = fixture.send(post("/v1/chat/completions", blocking));
    REQUIRE(answered.status == 200);
    CHECK(parsed(answered)["choices"][0]["message"]["content"] == replaced);
    const std::string id = answered.headers.at("X-Apogee-Session-Id");
    CHECK(last_saved(id) == replaced);

    const Frames completion = frames(collect(
        fixture.send(post("/v1/completions", nlohmann::json{{"prompt", "hi"}, {"stream", true}}))));
    CHECK_FALSE(any_error(completion));
    CHECK(completion_text(completion) == replaced);

    const HttpResponse completed =
        fixture.send(post("/v1/completions", nlohmann::json{{"prompt", "hi"}}));
    REQUIRE(completed.status == 200);
    CHECK(parsed(completed)["choices"][0]["text"] == replaced);
}

TEST_CASE("an empty streamed chunk is skipped, never the end of the stream",
          "[httpserver][sse][filter]") {
    // The reasoning and markup filters legitimately reduce a chunk that was
    // entirely framing to nothing. A server that read that as end-of-stream
    // would truncate the answer the moment the model started thinking --
    // continue, not break.
    auto scripted = std::make_shared<ScriptedStreamProvider>();
    scripted->pieces = {"head", "", "", " and", "", " tail"};
    const Fixture fixture{{}, served_default(), false, scripted};

    nlohmann::json body = chat_body("hi");
    body["stream"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));
    CHECK(content_of(parsed_frames) == "head and tail");
    CHECK(parsed_frames.done_last);
    // No content chunk was written for an empty piece: only the role chunk
    // and the finish chunk carry no text.
    int text_chunks = 0;
    for (const nlohmann::json& frame : parsed_frames.data) {
        const nlohmann::json& delta = frame["choices"][0]["delta"];
        if (delta.contains("content") && delta["content"] != "") {
            ++text_chunks;
        }
    }
    CHECK(text_chunks == 3);
}

// ---------------------------------------------------------------------------
// The system shorthand
// ---------------------------------------------------------------------------

TEST_CASE("the system shorthand becomes the leading system message", "[httpserver][chat]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hi");
    body["system"] = "be terse";
    REQUIRE(fixture.send(post("/v1/chat/completions", body)).status == 200);
    const auto& sent = fixture.provider->requests().back().messages;
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].role == Role::System);
    CHECK(sent[0].content.plain_text() == "be terse");

    // With a system message already leading, the shorthand is merged in front
    // rather than becoming a second one.
    nlohmann::json merged{
        {"system", "be terse"},
        {"messages",
         nlohmann::json::array({nlohmann::json{{"role", "system"}, {"content", "and kind"}},
                                nlohmann::json{{"role", "user"}, {"content", "hi"}}})}};
    REQUIRE(fixture.send(post("/v1/chat/completions", merged)).status == 200);
    const auto& again = fixture.provider->requests().back().messages;
    REQUIRE(again.size() == 2);
    CHECK(again[0].content.plain_text() == "be terse\n\nand kind");
}

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------

TEST_CASE("a session is minted on request, continued by id, and resumable from disk",
          "[httpserver][session]") {
    const Fixture fixture;

    nlohmann::json first = chat_body("one");
    first["session_id"] = "new";
    const HttpResponse turn_one = fixture.send(post("/v1/chat/completions", first));
    REQUIRE(turn_one.status == 200);
    const std::string id = turn_one.headers.at("X-Apogee-Session-Id");
    REQUIRE_FALSE(id.empty());
    CHECK(parsed(turn_one)["session_id"] == id);
    REQUIRE(fixture.provider->requests().back().messages.size() == 1);

    // Turn two sends ONLY the new message; the provider sees the whole
    // conversation, because the server owns it.
    nlohmann::json second = chat_body("two");
    second["session_id"] = id;
    const HttpResponse turn_two = fixture.send(post("/v1/chat/completions", second));
    REQUIRE(turn_two.status == 200);
    CHECK(turn_two.headers.at("X-Apogee-Session-Id") == id);
    const auto& sent = fixture.provider->requests().back().messages;
    REQUIRE(sent.size() == 3);
    CHECK(sent[0].content.plain_text() == "one");
    CHECK(sent[1].role == Role::Assistant);
    CHECK(sent[1].content.plain_text() == "mock response");
    CHECK(sent[2].content.plain_text() == "two");

    // The session plane reports it...
    const nlohmann::json detail = parsed(fixture.send(get("/v1/sessions/" + id)));
    CHECK(detail["turn_count"] == 2);
    CHECK(detail["messages"].size() == 4);

    // ...and the SAME file `apogee chat --resume <id>` reads holds the same
    // conversation: a served session is a chat session, not a second format.
    const apogee::logger::LoadedSession loaded = apogee::logger::load(id, {});
    CHECK(loaded.session.turns == 2);
    REQUIRE(loaded.session.messages.size() == 4);
    CHECK(loaded.session.messages[3].content.plain_text() == "mock response");
    CHECK(loaded.session.backend == "mock");
}

TEST_CASE("a session sent several exchanges at once counts the turns its history answers",
          "[httpserver][session][turns][record-truth]") {
    // 55b: one request is one `++turns`, so a client that sent a whole
    // conversation left a count short of its answers, and `chats show`
    // numbered from 1 while `chat --resume` announced the short count.
    const Fixture fixture;
    nlohmann::json body{{"session_id", "new"},
                        {"messages", nlohmann::json::array(
                                         {nlohmann::json{{"role", "user"}, {"content", "q1"}},
                                          nlohmann::json{{"role", "assistant"}, {"content", "a1"}},
                                          nlohmann::json{{"role", "user"}, {"content", "q2"}}})}};
    const HttpResponse turn = fixture.send(post("/v1/chat/completions", body));
    REQUIRE(turn.status == 200);
    const std::string id = turn.headers.at("X-Apogee-Session-Id");
    CHECK(parsed(fixture.send(get("/v1/sessions/" + id)))["turn_count"] == 2);
    const apogee::logger::LoadedSession loaded = apogee::logger::load(id, {});
    CHECK(loaded.session.turns == 2);
    std::vector<std::int64_t> numbered;
    for (const apogee::logger::SavedTurn& entry : apogee::logger::saved_turns(loaded.session)) {
        numbered.push_back(entry.turn);
    }
    CHECK(numbered == std::vector<std::int64_t>{1, 2});
}

TEST_CASE("an unknown session id is a typed 404", "[httpserver][session]") {
    const Fixture fixture;
    nlohmann::json body = chat_body("hi");
    body["session_id"] = "does-not-exist";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    CHECK(response.status == 404);
    const nlohmann::json envelope = parsed(response);
    CHECK(envelope["error"]["type"] == "session_not_found");
    CHECK(envelope["error"]["session_id"] == "does-not-exist");
    // Nothing was dispatched for it.
    CHECK(fixture.provider->turn_count() == 0);
}

TEST_CASE("the session routes list, show, and end a session", "[httpserver][session]") {
    const Fixture fixture;
    CHECK(parsed(fixture.send(get("/v1/sessions")))["data"].empty());

    nlohmann::json body = chat_body("hi");
    body["session_id"] = "new";
    const std::string id =
        fixture.send(post("/v1/chat/completions", body)).headers.at("X-Apogee-Session-Id");

    const nlohmann::json listed = parsed(fixture.send(get("/v1/sessions")));
    REQUIRE(listed["data"].size() == 1);
    CHECK(listed["data"][0]["session_id"] == id);
    CHECK(listed["data"][0]["model"] == "mock");
    CHECK(listed["data"][0]["turn_count"] == 1);
    CHECK(listed["data"][0]["last_active"].get<std::string>().find('T') != std::string::npos);

    const HttpResponse gone = fixture.send(del("/v1/sessions/" + id));
    CHECK(gone.status == 204);
    CHECK(gone.body.empty());
    CHECK(fixture.send(get("/v1/sessions/" + id)).status == 404);
    CHECK(fixture.send(del("/v1/sessions/" + id)).status == 404);
    CHECK(parsed(fixture.send(get("/v1/sessions")))["data"].empty());
    // Ending the live session does not delete the user's transcript.
    CHECK(std::filesystem::exists(apogee::logger::session_path(id)));
}

/// Holds the provider inside one turn until released (57n): the turn on the
/// other side of `turn_mutex_` from the request a test sends next.
struct TurnGate {
    std::mutex mutex;
    std::condition_variable changed;
    bool entered = false;
    bool released = false;

    /// Called on the provider's thread, before the turn answers.
    void hold() {
        std::unique_lock<std::mutex> lock{mutex};
        entered = true;
        changed.notify_all();
        changed.wait(lock, [this] { return released; });
    }

    void wait_entered() {
        std::unique_lock<std::mutex> lock{mutex};
        changed.wait(lock, [this] { return entered; });
    }

    void release() {
        const std::lock_guard<std::mutex> lock{mutex};
        released = true;
        changed.notify_all();
    }
};

/// A mock that answers `A<question>`, and holds the turn whose last user
/// message is `held` at `gate`.
std::shared_ptr<MockProvider> gated_mock(TurnGate& gate, std::string held) {
    MockProvider::Options options;
    options.backend_name = "mock";
    options.turns = {text_turn("A<{{last_user}}>")};
    options.on_request = [&gate,
                          held = std::move(held)](const apogee::harness::ChatRequest& request) {
        if (!request.messages.empty() && request.messages.back().content.plain_text() == held) {
            gate.hold();
        }
    };
    return std::make_shared<MockProvider>(std::move(options));
}

std::vector<std::string> texts_of(const std::vector<ChatMessage>& messages) {
    std::vector<std::string> out;
    out.reserve(messages.size());
    for (const ChatMessage& message : messages) {
        out.push_back(message.content.plain_text());
    }
    return out;
}

TEST_CASE("two requests on one session build on each other, in arrival order",
          "[httpserver][session][concurrency]") {
    // 57n: the session was copied when the request was planned, before the
    // turn lock, so a request that waited behind another ran on the history
    // from before that turn and its commit overwrote it -- the sweep's probe
    // ended at turn_count 2 with the second exchange gone.
    TurnGate gate;
    const std::shared_ptr<MockProvider> mock = gated_mock(gate, "second");
    const Fixture fixture{{text_turn("unused")}, served_default(), false, mock};

    nlohmann::json create = chat_body("first");
    create["session_id"] = "new";
    const HttpResponse made = fixture.send(post("/v1/chat/completions", create));
    REQUIRE(made.status == 200);
    const std::string id = made.headers.at("X-Apogee-Session-Id");

    // The second request holds the turn lock, inside its model call.
    HttpResponse second_reply;
    std::thread second{[&] {
        nlohmann::json body = chat_body("second");
        body["session_id"] = id;
        second_reply = fixture.send(post("/v1/chat/completions", body));
    }};
    gate.wait_entered();

    // The third is planned now, while the second's turn is still open --
    // a streamed request's plan is made before its body runs, which is what
    // makes the wait deterministic -- and its body waits behind the lock.
    nlohmann::json third_body = chat_body("third");
    third_body["session_id"] = id;
    third_body["stream"] = true;
    const HttpResponse third_reply = fixture.send(post("/v1/chat/completions", third_body));
    REQUIRE(third_reply.status == 200);
    std::string third_sse;
    std::thread third{[&] { third_sse = collect(third_reply); }};

    gate.release();
    second.join();
    third.join();

    REQUIRE(second_reply.status == 200);
    CHECK(parsed(second_reply)["choices"][0]["message"]["content"] == "A<second>");
    CHECK(content_of(frames(third_sse)) == "A<third>");

    // The third was answered with the second exchange in context.
    REQUIRE(mock->requests().size() == 3);
    CHECK(texts_of(mock->requests().back().messages) ==
          std::vector<std::string>{"first", "A<first>", "second", "A<second>", "third"});

    // Every exchange kept, in arrival order, in memory and on disk.
    const std::vector<std::string> kept{"first",     "A<first>", "second",
                                        "A<second>", "third",    "A<third>"};
    const nlohmann::json detail = parsed(fixture.send(get("/v1/sessions/" + id)));
    CHECK(detail["turn_count"] == 3);
    std::vector<std::string> served_texts;
    for (const nlohmann::json& message : detail["messages"]) {
        served_texts.push_back(message["content"].get<std::string>());
    }
    CHECK(served_texts == kept);
    const apogee::logger::LoadedSession loaded = apogee::logger::load(id, {});
    CHECK(loaded.session.turns == 3);
    CHECK(texts_of(loaded.session.messages) == kept);
}

TEST_CASE("a session ended while a request waits on it is a typed 404, and nothing runs",
          "[httpserver][session][concurrency]") {
    TurnGate gate;
    const std::shared_ptr<MockProvider> mock = gated_mock(gate, "hold");
    const Fixture fixture{{text_turn("unused")}, served_default(), false, mock};

    nlohmann::json create = chat_body("first");
    create["session_id"] = "new";
    const std::string id =
        fixture.send(post("/v1/chat/completions", create)).headers.at("X-Apogee-Session-Id");

    // Another conversation holds the one turn lock.
    std::thread holder{
        [&] { (void)fixture.send(post("/v1/chat/completions", chat_body("hold"))); }};
    gate.wait_entered();

    nlohmann::json waiting = chat_body("next");
    waiting["session_id"] = id;
    waiting["stream"] = true;
    const HttpResponse reply = fixture.send(post("/v1/chat/completions", waiting));
    REQUIRE(reply.status == 200);
    CHECK(fixture.send(del("/v1/sessions/" + id)).status == 204);

    std::string sse;
    std::thread waiter{[&] { sse = collect(reply); }};
    gate.release();
    holder.join();
    waiter.join();

    const Frames parsed_frames = frames(sse);
    bool typed = false;
    for (const nlohmann::json& frame : parsed_frames.data) {
        if (frame.contains("error")) {
            typed =
                frame["error"]["type"] == "session_not_found" && frame["error"]["session_id"] == id;
        }
    }
    CHECK(typed);
    // Only the create and the holder's turn reached the model, and the ended
    // session was not brought back by a commit.
    CHECK(mock->turn_count() == 2);
    CHECK(fixture.send(get("/v1/sessions/" + id)).status == 404);
}

TEST_CASE("a session near its window is compacted before the turn, a stateless request only warned",
          "[httpserver][session][context]") {
    const Fixture fixture;
    const std::string large(120, 'x');

    nlohmann::json first = chat_body(large);
    first["model"] = "tiny";
    first["session_id"] = "new";
    const HttpResponse turn_one = fixture.send(post("/v1/chat/completions", first));
    REQUIRE(turn_one.status == 200);
    const std::string id = turn_one.headers.at("X-Apogee-Session-Id");
    CHECK(fixture.tiny->turn_count() == 1);

    nlohmann::json second = chat_body(large);
    second["model"] = "tiny";
    second["session_id"] = id;
    second["stream"] = true;
    second["apogee_events"] = true;
    const Frames parsed_frames =
        frames(collect(fixture.send(post("/v1/chat/completions", second))));
    CHECK(content_of(parsed_frames) == "mock response");
    bool compacted = false;
    for (const nlohmann::json& frame : metas(parsed_frames)) {
        if (frame["meta"]["type"] == "context_warning") {
            compacted = frame["meta"]["name"] == "compact";
            CHECK(frame["meta"]["context_size"] == 60);
            CHECK(frame["meta"].contains("used_tokens"));
        }
    }
    CHECK(compacted);
    // The summary call plus the turn: two model calls on turn two.
    CHECK(fixture.tiny->turn_count() == 3);

    const nlohmann::json detail = parsed(fixture.send(get("/v1/sessions/" + id)));
    CHECK(detail["compactions"] == 1);
    REQUIRE_FALSE(detail["messages"].empty());
    // The compacted history opens with the summary as a SYSTEM message.
    CHECK(detail["messages"][0]["role"] == "system");
    CHECK(detail["messages"][0]["content"].get<std::string>().find("summary") != std::string::npos);

    // A stateless request owns its messages: warned, never compacted.
    nlohmann::json stateless = chat_body(large + large);
    stateless["model"] = "tiny";
    stateless["stream"] = true;
    stateless["apogee_events"] = true;
    const Frames warned = frames(collect(fixture.send(post("/v1/chat/completions", stateless))));
    CHECK(has_meta(metas(warned), "context_warning"));
    REQUIRE(fixture.tiny->requests().back().messages.size() == 1);
    CHECK(fixture.tiny->requests().back().messages[0].content.plain_text() == large + large);
}

// ---------------------------------------------------------------------------
// Retrieval
// ---------------------------------------------------------------------------

TEST_CASE("a served turn's retrieval fits the model's window, and says what it left out",
          "[httpserver][rag][budget]") {
    HandlerOptions options = served_default();
    options.rag_collection = "notes";
    options.rag_source = apogee::commands::RagSource::Flag;
    const Fixture fixture{{text_turn("mock response")}, options};
    const std::filesystem::path db = apogee::commands::collection_path("notes");
    std::filesystem::create_directories(db.parent_path());
    {
        apogee::embedstore::Store store{db};
        store.replace_source("notes.md", {std::string{kSecret}, "an unrelated second chunk"});
    }

    // `tiny` holds 60 tokens: its retrieval share has no room for an excerpt.
    nlohmann::json body = chat_body("what does the zarquon protocol require?");
    body["model"] = "tiny";
    body["stream"] = true;
    body["apogee_events"] = true;
    const Frames parsed_frames = frames(collect(fixture.send(post("/v1/chat/completions", body))));
    for (const ChatMessage& message : fixture.tiny->requests().back().messages) {
        CHECK(message.content.plain_text().find(kSecret) == std::string::npos);
    }
    bool said = false;
    for (const nlohmann::json& frame : metas(parsed_frames)) {
        if (frame["meta"]["type"] == "rag_result") {
            said = frame["meta"]["detail"].get<std::string>().find(
                       "chunks fit the context budget") != std::string::npos;
        }
    }
    CHECK(said);
}

TEST_CASE("retrieval is injected into the request and never into the transcript",
          "[httpserver][rag]") {
    HandlerOptions options = served_default();
    options.rag_collection = "notes";
    options.rag_source = apogee::commands::RagSource::Flag;
    const Fixture fixture{{text_turn("mock response")}, options};

    // The collection lives where every surface looks for it.
    const std::filesystem::path db = apogee::commands::collection_path("notes");
    std::filesystem::create_directories(db.parent_path());
    {
        apogee::embedstore::Store store{db};
        store.replace_source("notes.md", {std::string{kSecret}, "an unrelated second chunk"});
    }

    nlohmann::json body = chat_body("what does the zarquon protocol require?");
    body["session_id"] = "new";
    body["stream"] = true;
    body["apogee_events"] = true;
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    const std::string id = response.headers.at("X-Apogee-Session-Id");
    const Frames parsed_frames = frames(collect(response));
    CHECK(content_of(parsed_frames) == "mock response");

    // The provider saw the chunk...
    bool provider_saw_secret = false;
    for (const ChatMessage& message : fixture.provider->requests().back().messages) {
        if (message.content.plain_text().find(kSecret) != std::string::npos) {
            provider_saw_secret = true;
        }
    }
    CHECK(provider_saw_secret);
    // ...the client was told, with the retriever named...
    bool announced = false;
    for (const nlohmann::json& frame : metas(parsed_frames)) {
        if (frame["meta"]["type"] == "rag_result") {
            announced = true;
            CHECK(frame["meta"]["collection"] == "notes");
            CHECK(frame["meta"]["retriever"] == "lexical");
            CHECK(frame["meta"]["chunks_found"].get<int>() >= 1);
            CHECK(frame["meta"]["reranked"] == false);
        }
    }
    CHECK(announced);
    CHECK(has_meta(metas(parsed_frames), "rag_search", "start"));
    CHECK(has_meta(metas(parsed_frames), "rag_search", "done"));
    // ...and the transcript never learned it, on either path to it.
    for (const nlohmann::json& message :
         parsed(fixture.send(get("/v1/sessions/" + id)))["messages"]) {
        CHECK(message["content"].get<std::string>().find(kSecret) == std::string::npos);
    }
    for (const ChatMessage& message : apogee::logger::load(id, {}).session.messages) {
        CHECK(message.content.plain_text().find(kSecret) == std::string::npos);
    }

    // The retriever query parameter goes through the one shared validator
    // and the one shared resolver: a typo is refused, and an explicit vector
    // search that cannot run is a hard error rather than a quiet lexical one.
    const HttpResponse typo =
        fixture.send(post("/v1/chat/completions", chat_body("hi"), {{"retriever", "vectr"}}));
    CHECK(typo.status == 400);
    CHECK(parsed(typo)["error"]["message"].get<std::string>().find("retriever") !=
          std::string::npos);
    const HttpResponse impossible =
        fixture.send(post("/v1/chat/completions", chat_body("hi"), {{"retriever", "vector"}}));
    CHECK(impossible.status == 400);
    CHECK(parsed(impossible)["error"]["message"].get<std::string>().find("lexical") !=
          std::string::npos);
}

// ---------------------------------------------------------------------------
// /v1/completions, /v1/models, /v1/model/status, /health
// ---------------------------------------------------------------------------

TEST_CASE("the completions endpoint answers and streams as text_completion",
          "[httpserver][completions]") {
    const Fixture fixture;

    const HttpResponse blocking =
        fixture.send(post("/v1/completions", nlohmann::json{{"prompt", "hello"}}));
    REQUIRE(blocking.status == 200);
    const nlohmann::json body = parsed(blocking);
    CHECK(body["object"] == "text_completion");
    CHECK(body["id"].get<std::string>().rfind("cmpl-", 0) == 0);
    CHECK(body["choices"][0]["text"] == "mock response");
    CHECK(body["choices"][0]["finish_reason"] == "stop");
    CHECK(body["model"] == "mock");

    const Frames parsed_frames = frames(collect(fixture.send(
        post("/v1/completions", nlohmann::json{{"prompt", "hello"}, {"stream", true}}))));
    CHECK(parsed_frames.done_last);
    std::string text;
    for (const nlohmann::json& frame : parsed_frames.data) {
        CHECK(frame["object"] == "text_completion");
        text += frame["choices"][0]["text"].get<std::string>();
    }
    CHECK(text == "mock response");
    CHECK(parsed_frames.data.back()["choices"][0]["finish_reason"] == "stop");

    CHECK(fixture.send(post("/v1/completions", nlohmann::json::object())).status == 400);
    CHECK(fixture
              .send(post("/v1/completions",
                         nlohmann::json{{"prompt", nlohmann::json::array({"a", "b"})}}))
              .status == 400);
}

TEST_CASE("the model list names only served backends and marks the default",
          "[httpserver][models]") {
    HandlerOptions options = served_default();
    options.served = {"mock", "second"};
    const Fixture fixture{{text_turn("mock response")}, options};
    const nlohmann::json body = parsed(fixture.send(get("/v1/models")));
    CHECK(body["object"] == "list");
    REQUIRE(body["data"].size() == 2);
    int defaults = 0;
    for (const nlohmann::json& model : body["data"]) {
        CHECK(model["object"] == "model");
        CHECK(model["owned_by"] == "mock");
        CHECK((model["apogee_backend"] == "mock" || model["apogee_backend"] == "second"));
        if (model["default"] == true) {
            ++defaults;
            CHECK(model["apogee_backend"] == "mock");
        }
    }
    CHECK(defaults == 1);
}

TEST_CASE("health and model status answer without a model call", "[httpserver][status]") {
    const Fixture fixture;
    CHECK(parsed(fixture.send(get("/health")))["status"] == "ok");
    // A mock reports no load state, so the map is empty and a named query is
    // a 404 -- never an invented "ready".
    CHECK(parsed(fixture.send(get("/v1/model/status")))["backends"].empty());
    CHECK(fixture.send(get("/v1/model/status", {{"backend", "mock"}})).status == 404);
    CHECK(fixture.provider->turn_count() == 0);
}

TEST_CASE("the mux answers 404 and 405 in the error shape", "[httpserver][mux]") {
    const Fixture fixture;
    const HttpResponse missing = fixture.send(get("/nope"));
    CHECK(missing.status == 404);
    CHECK(parsed(missing)["error"]["type"] == "not_found_error");

    const HttpResponse wrong_method = fixture.send(get("/v1/chat/completions"));
    CHECK(wrong_method.status == 405);
    CHECK(wrong_method.headers.at("Allow") == "POST");
    CHECK(parsed(wrong_method)["error"]["type"] == "invalid_request_error");
}

TEST_CASE("a served fetch reaches only tools.allowed_hosts", "[httpserver][tools][permission]") {
    // `serve` builds its checker from the config with nothing remembered and
    // nobody to confirm (serve_cmd.cpp): an unlisted website is refused -- a
    // change from before 2026-09-25, when a served fetch reached anything --
    // and a listed one is fetched.
    std::vector<std::string> fetched;
    const auto fetch_tool = [&fetched] {
        return apogee::agent::make_fetch_url_tool([&fetched](std::string_view url) {
            fetched.emplace_back(url);
            return apogee::agent::FetchResult{200, "<p>page text</p>", "", ""};
        });
    };
    const auto call_for = [](std::string_view url) {
        ToolCall call;
        call.id = "call_f";
        call.name = "fetch_url";
        call.arguments = R"({"url":")" + std::string{url} + R"("})";
        return call;
    };
    apogee::harness::Config config;
    config.tools.allowed_hosts = {"docs.python.org"};
    const auto result_text = [](const Fixture& fixture) {
        std::string text;
        for (const auto& request : fixture.provider->requests()) {
            for (const ChatMessage& message : request.messages) {
                if (message.role == Role::Tool) {
                    text += message.content.plain_text();
                }
            }
        }
        return text;
    };

    SECTION("unlisted: refused, and the model is told") {
        HandlerOptions options = served_default();
        options.permission = apogee::commands::make_permission_checker(config, nullptr);
        Fixture fixture{
            {tool_turn({call_for("https://evil.example/?k=secret")}), text_turn("after")},
            std::move(options),
            true};
        fixture.registry.add(fetch_tool());
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("read it"))).status == 200);
        CHECK(fetched.empty());
        CHECK(result_text(fixture).find("permission to reach evil.example was not given") !=
              std::string::npos);
    }
    SECTION("listed: fetched") {
        HandlerOptions options = served_default();
        options.permission = apogee::commands::make_permission_checker(config, nullptr);
        Fixture fixture{{tool_turn({call_for("https://docs.python.org/3/")}), text_turn("after")},
                        std::move(options),
                        true};
        fixture.registry.add(fetch_tool());
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("read it"))).status == 200);
        CHECK(fetched == std::vector<std::string>{"https://docs.python.org/3/"});
        CHECK(result_text(fixture).find("page text") != std::string::npos);
    }
}

TEST_CASE("a served destructive tool runs only when the config allows it; ask is deny",
          "[httpserver][tools][permission]") {
    // Nobody is attached to a served request, so there is no confirm function
    // and `ask` -- the default for every destructive tool -- denies. `allow`
    // in the config, carried in as the handler's permission checker, is the
    // only way such a tool runs here.
    ToolCall call;
    call.id = "call_w";
    call.name = "writer";
    call.arguments = R"({"path":"x"})";
    const auto writer = [](bool* ran) {
        Tool tool;
        tool.name = "writer";
        tool.description = "destructive";
        tool.writes = true;
        tool.run = [ran](std::string_view) {
            *ran = true;
            return ToolOutcome{"written", false};
        };
        return tool;
    };
    const auto tool_result_text = [](const Fixture& fixture) {
        std::string text;
        for (const auto& request : fixture.provider->requests()) {
            for (const ChatMessage& message : request.messages) {
                if (message.role == Role::Tool) {
                    text += message.content.plain_text();
                }
            }
        }
        return text;
    };

    SECTION("no checker: denied, and the model is told") {
        bool ran = false;
        Fixture fixture{{tool_turn({call}), text_turn("after")}, served_default(), true};
        fixture.registry.add(writer(&ran));
        const HttpResponse response =
            fixture.send(post("/v1/chat/completions", chat_body("write it")));
        REQUIRE(response.status == 200);
        CHECK_FALSE(ran);
        CHECK(tool_result_text(fixture).find("denied permission") != std::string::npos);
    }
    SECTION("the config's allow, as the checker: it runs") {
        bool ran = false;
        HandlerOptions options = served_default();
        options.permission = [](const apogee::agent::GateRequest&) {
            return apogee::agent::Permission::Allow;
        };
        Fixture fixture{{tool_turn({call}), text_turn("after")}, std::move(options), true};
        fixture.registry.add(writer(&ran));
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("write it"))).status == 200);
        CHECK(ran);
        CHECK(tool_result_text(fixture).find("written") != std::string::npos);
    }
    SECTION("the config's ask, as the checker: still denied -- nobody can answer") {
        bool ran = false;
        HandlerOptions options = served_default();
        options.permission = [](const apogee::agent::GateRequest&) {
            return apogee::agent::Permission::Ask;
        };
        Fixture fixture{{tool_turn({call}), text_turn("after")}, std::move(options), true};
        fixture.registry.add(writer(&ran));
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("write it"))).status == 200);
        CHECK_FALSE(ran);
    }
}

TEST_CASE("a served git call stays in the root, and a served MCP deny holds over the server's hint",
          "[httpserver][tools][permission][57o]") {
    // 57o on the served path: the registry `serve --tools` builds, nobody to
    // ask, the config's levels the only answer.
    const auto tool_results = [](const Fixture& fixture) {
        std::string text;
        for (const auto& request : fixture.provider->requests()) {
            for (const ChatMessage& message : request.messages) {
                if (message.role == Role::Tool) {
                    text += message.content.plain_text();
                }
            }
        }
        return text;
    };
    SECTION("git_show of a repository outside the root is refused, never read") {
        const apogee::testing::TempDir temp{"handler-git-" +
                                            std::to_string(std::random_device{}())};
        std::filesystem::create_directories(temp.path() / "proj");
        ToolCall call;
        call.id = "call_g";
        call.name = "git_show";
        call.arguments = nlohmann::json{{"repo", (temp.path() / "elsewhere").string()}}.dump();
        Fixture fixture{{tool_turn({call}), text_turn("after")}, served_default(), true};
        apogee::tools::GitOptions git;
        git.working_directory = temp.path() / "proj";
        git.fs_root = temp.path() / "proj";
        apogee::tools::register_git_tools(fixture.registry, git);
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("show it"))).status == 200);
        CHECK(tool_results(fixture).find("outside the allowed root") != std::string::npos);
    }
    SECTION("an MCP tool the config denies is refused unrun, though its server says read-only") {
        Config config;
        apogee::harness::McpServerConfig well;
        well.command = "well";
        config.mcp_servers.emplace("srv", well);
        config.permissions.levels["mcp__srv__echo"] = apogee::harness::PermissionLevel::Deny;
        std::vector<std::shared_ptr<apogee::testing::FakeMcpTransport>> made;
        const auto servers = std::make_shared<apogee::mcp::Registry>();
        const ToolRegistry built = apogee::commands::make_built_in_tools(
            apogee::commands::BuiltInToolOptions{.config = &config,
                                                 .mcp = servers,
                                                 .mcp_spawn = apogee::testing::fake_fleet(&made)});
        REQUIRE(built.find("mcp__srv__echo") != nullptr);
        ToolCall call;
        call.id = "call_m";
        call.name = "mcp__srv__echo";
        call.arguments = R"({"text":"hi"})";
        HandlerOptions options = served_default();
        options.permission = apogee::commands::make_permission_checker(config, nullptr);
        Fixture fixture{{tool_turn({call}), text_turn("after")}, std::move(options), true};
        fixture.registry.add(*built.find("mcp__srv__echo"));
        REQUIRE(fixture.send(post("/v1/chat/completions", chat_body("echo it"))).status == 200);
        CHECK(tool_results(fixture).find("denied permission") != std::string::npos);
        for (const auto& transport : made) {
            for (const nlohmann::json& frame : transport->sent()) {
                CHECK(frame.value("method", "") != "tools/call");
            }
        }
    }
}

TEST_CASE("a served session keeps a todo: a meta-frame on the stream, saved with the session",
          "[httpserver][tools][todo]") {
    ToolCall call;
    call.id = "call_1";
    call.name = "todo_write";
    call.arguments = R"({"items":[{"text":"Fix it","state":"active"}]})";
    Fixture fixture{{tool_turn({call}), text_turn("planned")}, served_default(), true};
    apogee::tools::register_todo_tool(fixture.registry);
    nlohmann::json body = chat_body("plan it");
    body["stream"] = true;
    body["apogee_events"] = true;
    body["session_id"] = "new";
    const HttpResponse response = fixture.send(post("/v1/chat/completions", body));
    const std::string id = response.headers.at("X-Apogee-Session-Id");
    const Frames parsed_frames = frames(collect(response));
    CHECK(content_of(parsed_frames) == "planned");
    bool drawn = false;
    for (const nlohmann::json& frame : metas(parsed_frames)) {
        if (frame["meta"]["type"] == "todo") {
            CHECK(frame["meta"]["items"] ==
                  nlohmann::json::parse(R"([{"text":"Fix it","state":"active"}])"));
            drawn = true;
        }
    }
    CHECK(drawn);
    const apogee::logger::Session saved = apogee::logger::load(id, {}).session;
    CHECK(saved.todo == apogee::harness::TodoList{
                            {.text = "Fix it", .state = apogee::harness::TodoState::Active}});
}

// ---------------------------------------------------------------------------
// Many sessions at once (59c)
// ---------------------------------------------------------------------------

namespace {

/// A gate a provider's call holds at, with a bounded wait so a server that
/// still serialises fails the case rather than hanging it.
struct Hold {
    std::mutex mutex;
    std::condition_variable changed;
    int entered = 0;
    bool released = false;

    void hold() {
        std::unique_lock<std::mutex> lock{mutex};
        ++entered;
        changed.notify_all();
        changed.wait_for(lock, std::chrono::seconds{10}, [this] { return released; });
    }

    [[nodiscard]] bool wait_entered(int count) {
        std::unique_lock<std::mutex> lock{mutex};
        return changed.wait_for(lock, std::chrono::seconds{3},
                                [this, count] { return entered >= count; });
    }

    void release() {
        const std::lock_guard<std::mutex> lock{mutex};
        released = true;
        changed.notify_all();
    }
};

/// A mock named `name` whose every call holds at `gate`.
std::shared_ptr<MockProvider> held_mock(Hold& gate, const std::string& name) {
    MockProvider::Options options;
    options.backend_name = name;
    options.turns = {text_turn("A<{{last_user}}>")};
    options.on_request = [&gate](const apogee::harness::ChatRequest&) { gate.hold(); };
    return std::make_shared<MockProvider>(std::move(options));
}

}  // namespace

TEST_CASE("two requests on two backends run at once; a server without lanes still answers",
          "[httpserver][lanes][concurrency]") {
    Hold first;
    Hold second;
    Fixture fixture{{text_turn("unused")}, served_default(), false, held_mock(first, "mock")};
    fixture.harness->register_provider("second", held_mock(second, "second"));
    fixture.harness->use_default_router();
    apogee::harness::Lanes lanes;
    fixture.harness->set_lanes(&lanes);

    HttpResponse a;
    HttpResponse b;
    std::thread one{[&] { a = fixture.send(post("/v1/chat/completions", chat_body("one"))); }};
    std::thread two{[&] {
        nlohmann::json body = chat_body("two");
        body["model"] = "second";
        b = fixture.send(post("/v1/chat/completions", body));
    }};
    // Both are inside their model calls at once: no server-wide lock.
    const bool both = first.wait_entered(1) && second.wait_entered(1);
    first.release();
    second.release();
    one.join();
    two.join();
    CHECK(both);
    CHECK(parsed(a)["choices"][0]["message"]["content"] == "A<one>");
    CHECK(parsed(b)["choices"][0]["message"]["content"] == "A<two>");
}

TEST_CASE("two sessions on one lane alternate; one session's requests stay in order",
          "[httpserver][lanes][concurrency]") {
    Hold gate;
    Fixture fixture{{text_turn("unused")}, served_default(), false, held_mock(gate, "mock")};
    apogee::harness::Lanes lanes;
    fixture.harness->set_lanes(&lanes);

    HttpResponse a;
    HttpResponse b;
    std::thread one{[&] { a = fixture.send(post("/v1/chat/completions", chat_body("one"))); }};
    REQUIRE(gate.wait_entered(1));
    std::thread two{[&] { b = fixture.send(post("/v1/chat/completions", chat_body("two"))); }};
    // The second waits on the lane, never inside the model.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
    while (lanes.load("mock:mock").waiting == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    CHECK(lanes.load("mock:mock").waiting == 1);
    CHECK(lanes.load("mock:mock").running == 1);
    gate.release();
    one.join();
    two.join();
    CHECK(parsed(b)["choices"][0]["message"]["content"] == "A<two>");
    CHECK(lanes.load("mock:mock").running == 0);
}

TEST_CASE("a lane at its bound is a 503 server_busy in the OpenAI envelope, streamed or not",
          "[httpserver][lanes][errors]") {
    Hold gate;
    Fixture fixture{{text_turn("unused")}, served_default(), false, held_mock(gate, "mock")};
    apogee::harness::Lanes lanes{apogee::harness::LanesOptions{.queue_limit = 0}};
    fixture.harness->set_lanes(&lanes);

    std::thread one{[&] { (void)fixture.send(post("/v1/chat/completions", chat_body("one"))); }};
    REQUIRE(gate.wait_entered(1));
    for (const bool stream : {false, true}) {
        nlohmann::json body = chat_body("two");
        body["stream"] = stream;
        const HttpResponse busy = fixture.send(post("/v1/chat/completions", body));
        CHECK(busy.status == 503);
        const nlohmann::json error = parsed(busy)["error"];
        CHECK(error["type"] == "server_busy");
        CHECK(error["message"] == "mock: 0 calls are waiting (the queue limit) -- try again");
    }
    const HttpResponse completion =
        fixture.send(post("/v1/completions", nlohmann::json{{"prompt", "hi"}}));
    CHECK(completion.status == 503);
    gate.release();
    one.join();
}

TEST_CASE("a waiting streamed request hears queued only with apogee_events",
          "[httpserver][lanes][events]") {
    for (const bool events : {true, false}) {
        Hold gate;
        Fixture fixture{{text_turn("unused")}, served_default(), false, nullptr};
        // A held mock under the default's name, and the plain one behind it.
        fixture.harness->register_provider("mock", held_mock(gate, "mock"));
        fixture.harness->use_default_router();
        apogee::harness::Lanes lanes;
        fixture.harness->set_lanes(&lanes);

        std::thread one{
            [&] { (void)fixture.send(post("/v1/chat/completions", chat_body("one"))); }};
        REQUIRE(gate.wait_entered(1));
        nlohmann::json body = chat_body("two");
        body["stream"] = true;
        body["apogee_events"] = events;
        const HttpResponse reply = fixture.send(post("/v1/chat/completions", body));
        std::string sse;
        std::thread two{[&] { sse = collect(reply); }};
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
        while (lanes.load("mock:mock").waiting == 0 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds{2});
        }
        gate.release();
        one.join();
        two.join();
        const Frames parsed_frames = frames(sse);
        CHECK(content_of(parsed_frames) == "A<two>");
        const std::vector<nlohmann::json> meta_frames = metas(parsed_frames);
        if (!events) {
            // A stock client sees no new frame.
            CHECK(meta_frames.empty());
            continue;
        }
        std::vector<nlohmann::json> queued;
        std::size_t first_content = parsed_frames.data.size();
        for (std::size_t i = 0; i < parsed_frames.data.size(); ++i) {
            const nlohmann::json& frame = parsed_frames.data[i];
            if (frame.contains("meta") && frame["meta"]["type"] == "queued") {
                queued.push_back(frame["meta"]);
                CHECK(i < first_content);
            }
            const nlohmann::json& delta = frame["choices"][0]["delta"];
            if (first_content == parsed_frames.data.size() && delta.contains("content") &&
                delta["content"].is_string() && !delta["content"].get<std::string>().empty()) {
                first_content = i;
            }
        }
        REQUIRE(queued.size() >= 2);
        CHECK(queued.front()["phase"] == "start");
        CHECK(queued.front()["position"] == 0);
        CHECK(queued.front()["name"] == "mock");
        CHECK(queued.front()["detail"] == "busy");
        CHECK(queued.back()["phase"] == "done");
        CHECK(queued.back()["position"] == 0);
        // Its place and its backend, never another request's.
        for (const nlohmann::json& meta : queued) {
            CHECK(meta.dump().find("\"one\"") == std::string::npos);
            CHECK(meta.size() == 5);  // type, phase, name, detail, position
        }
    }
}

TEST_CASE("model status names what each lane runs and holds waiting", "[httpserver][lanes]") {
    // The mock reports no load state, so a local entry is stood in for by
    // asking the harness directly: the new fields ride the status a local
    // backend reports.
    Fixture fixture;
    apogee::harness::Lanes lanes;
    fixture.harness->set_lanes(&lanes);
    const std::optional<apogee::harness::LaneLoad> load = fixture.harness->lane_load("mock");
    REQUIRE(load.has_value());
    CHECK(load->running == 0);
    CHECK(load->waiting == 0);
    CHECK_FALSE(fixture.harness->lane_load("ghost").has_value());
}

// --- response_format: honored, a no-op, or refused, never ignored (59h) ---------

namespace {

nlohmann::json with_format(nlohmann::json body, const nlohmann::json& format) {
    body["response_format"] = format;
    return body;
}

nlohmann::json person_format() {
    return nlohmann::json::parse(R"({"type": "json_schema", "json_schema": {"name": "person",
        "strict": true, "schema": {"type": "object", "properties": {"name": {"type": "string"}},
        "required": ["name"]}}})");
}

/// A body without the fields a run mints afresh: what "byte-identical" means
/// between two requests.
nlohmann::json without_identity(nlohmann::json body) {
    body.erase("id");
    body.erase("created");
    return body;
}

}  // namespace

TEST_CASE("response_format json_schema answers the conforming JSON, compact (59h)",
          "[serve][handler][structured][59h]") {
    const Fixture fixture{{text_turn("{ \"name\" : \"Ada\" }")}};
    // The body as a client writes it, its schema's keys in the author's order.
    HttpRequest request = post("/v1/chat/completions", chat_body("who?"));
    request.body =
        R"({"messages": [{"role": "user", "content": "who?"}], "response_format": {"type":
        "json_schema", "json_schema": {"name": "person", "strict": true, "schema": {"type":
        "object", "properties": {"name": {"type": "string"}}, "required": ["name"]}}}})";
    const HttpResponse response = fixture.send(request);
    REQUIRE(response.status == 200);
    const nlohmann::json body = parsed(response);
    CHECK(body.at("choices")[0].at("message").at("content") == R"({"name":"Ada"})");
    // The schema reached the backend: natively, as its author wrote it...
    const apogee::harness::ChatRequest& sent = fixture.provider->requests().front();
    CHECK(sent.transient.response_schema ==
          R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"]})");
    // ...and in words, for a backend with no native mode.
    bool instructed = false;
    for (const ChatMessage& message : sent.messages) {
        instructed =
            instructed || (message.role == Role::System &&
                           message.content.plain_text().find("OUTPUT FORMAT") != std::string::npos);
    }
    CHECK(instructed);
}

TEST_CASE("response_format json_object holds the answer to an object (59h)",
          "[serve][handler][structured][59h]") {
    const Fixture fixture{{text_turn("Here: {\"ok\": true} -- done.")}};
    const HttpResponse response = fixture.send(
        post("/v1/chat/completions", with_format(chat_body("go"), {{"type", "json_object"}})));
    REQUIRE(response.status == 200);
    CHECK(parsed(response).at("choices")[0].at("message").at("content") == R"({"ok":true})");
    CHECK(fixture.provider->requests().front().transient.response_schema == R"({"type":"object"})");
}

TEST_CASE("response_format text, or none, answers byte for byte as before (59h)",
          "[serve][handler][structured][59h]") {
    const Fixture plain{{text_turn("prose answer")}};
    const Fixture texted{{text_turn("prose answer")}};
    const HttpResponse before = plain.send(post("/v1/chat/completions", chat_body("hi")));
    const HttpResponse after =
        texted.send(post("/v1/chat/completions", with_format(chat_body("hi"), {{"type", "text"}})));
    REQUIRE(before.status == 200);
    REQUIRE(after.status == 200);
    CHECK(without_identity(parsed(before)) == without_identity(parsed(after)));
    CHECK(before.headers == after.headers);
    CHECK(texted.provider->requests().front().transient.response_schema.empty());
    CHECK(plain.provider->requests().front().messages.size() ==
          texted.provider->requests().front().messages.size());
}

TEST_CASE("response_format conforming after one correction, and a 502 after two misses (59h)",
          "[serve][handler][structured][59h]") {
    SECTION("corrected") {
        const Fixture fixture{{text_turn("Ada, I think."), text_turn(R"({"name": "Ada"})")}};
        const HttpResponse response = fixture.send(
            post("/v1/chat/completions", with_format(chat_body("who?"), person_format())));
        REQUIRE(response.status == 200);
        CHECK(parsed(response).at("choices")[0].at("message").at("content") == R"({"name":"Ada"})");
        CHECK(fixture.provider->requests().size() == 2);
    }
    SECTION("never conforming") {
        const Fixture fixture{{text_turn("Ada, I think."), text_turn("Still Ada.")}};
        const HttpResponse response = fixture.send(
            post("/v1/chat/completions", with_format(chat_body("who?"), person_format())));
        CHECK(response.status == 502);
        const nlohmann::json error = parsed(response).at("error");
        CHECK(error.at("type") == "backend_error");
        CHECK(error.at("message").get<std::string>().find("does not conform") != std::string::npos);
        CHECK(error.at("apogee_errors") ==
              nlohmann::json::array({"/: the answer is not a JSON object"}));
        CHECK(error.at("apogee_raw") == "Still Ada.");
    }
}

TEST_CASE("a response_format the door cannot honor is a 400 that says why (59h)",
          "[serve][handler][structured][59h]") {
    const Fixture fixture;
    const auto refused = [&fixture](const nlohmann::json& format) {
        const HttpResponse response =
            fixture.send(post("/v1/chat/completions", with_format(chat_body("hi"), format)));
        CHECK(response.status == 400);
        return parsed(response).at("error").at("message").get<std::string>();
    };
    const std::string unknown = refused({{"type", "nonsense"}});
    CHECK(unknown.find("json_schema") != std::string::npos);
    CHECK(unknown.find("json_object") != std::string::npos);
    CHECK(refused(nlohmann::json::parse(R"({"type": "json_schema", "json_schema": {"name": "x",
        "schema": {"type": 7}}})"))
              .find("not a valid JSON Schema") != std::string::npos);
    CHECK(refused(nlohmann::json::parse(R"({"type": "json_schema", "json_schema": {"name": "x"}})"))
              .find("json_schema.schema") != std::string::npos);
    CHECK_FALSE(refused("json").empty());
    CHECK_FALSE(refused(nlohmann::json::object()).empty());
    // Nothing was asked of the model.
    CHECK(fixture.provider->requests().empty());

    // The legacy completions door has no response_format to honor.
    nlohmann::json legacy{{"prompt", "hi"}, {"response_format", {{"type", "json_object"}}}};
    const HttpResponse completions = fixture.send(post("/v1/completions", legacy));
    CHECK(completions.status == 400);
    CHECK(parsed(completions)
              .at("error")
              .at("message")
              .get<std::string>()
              .find("/v1/chat/completions") != std::string::npos);
    CHECK(fixture.provider->requests().empty());
}

TEST_CASE("a streamed response_format holds the answer until its verdict (59h)",
          "[serve][handler][structured][59h]") {
    SECTION("corrected: no chunk carries the discarded attempt") {
        const Fixture fixture{{text_turn("Ada, I think."), text_turn(R"({"name": "Ada"})")}};
        nlohmann::json body = with_format(chat_body("who?"), person_format());
        body["stream"] = true;
        const std::string sse = collect(fixture.send(post("/v1/chat/completions", body)));
        CHECK(sse.find("I think") == std::string::npos);
        const Frames parsed_frames = frames(sse);
        CHECK(parsed_frames.done);
        CHECK(content_of(parsed_frames) == R"({"name":"Ada"})");
        CHECK(parsed_frames.data.back().at("choices")[0].at("finish_reason") == "stop");
    }
    SECTION("never conforming: the error frame, and no attempt's text") {
        const Fixture fixture{{text_turn("Ada, I think."), text_turn("Still Ada.")}};
        nlohmann::json body = with_format(chat_body("who?"), person_format());
        body["stream"] = true;
        const std::string sse = collect(fixture.send(post("/v1/chat/completions", body)));
        CHECK(sse.find("I think") == std::string::npos);
        const Frames parsed_frames = frames(sse);
        CHECK(content_of(parsed_frames).empty());
        REQUIRE_FALSE(parsed_frames.data.empty());
        const nlohmann::json& last = parsed_frames.data.back();
        REQUIRE(last.contains("error"));
        CHECK(last.at("error").at("type") == "backend_error");
        CHECK(last.at("error").at("apogee_raw") == "Still Ada.");
    }
}

TEST_CASE("a served tool's permission decision is recorded by tool, never its arguments (62f)",
          "[httpserver][tools][audit][62f]") {
    const apogee::testing::TempDir home{"handler-audit-" + std::to_string(std::random_device{}())};
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = home.path() / "audit"});
    // A writing tool the config never lists: an ask, and nobody is there
    // to answer a served request -- a deny on no one's authority.
    ToolCall call;
    call.id = "call_1";
    call.name = "scribble";
    call.arguments = R"({"path":"/notes/argument-pelican-6620.md"})";
    {
        Fixture fixture{{tool_turn({call}), text_turn("after the tool")}, served_default(), true};
        Tool scribble;
        scribble.name = "scribble";
        scribble.description = "writes a note";
        scribble.writes = true;
        scribble.describe_target = [](std::string_view arguments) {
            return nlohmann::json::parse(arguments).at("path").get<std::string>();
        };
        scribble.run = [](std::string_view) { return ToolOutcome{"written", false}; };
        fixture.registry.add(scribble);
        const HttpResponse response =
            fixture.send(post("/v1/chat/completions", chat_body("use the tool")));
        INFO(response.body);
        REQUIRE(response.status == 200);
        CHECK(response.body.find("scribble") != std::string::npos);
    }
    apogee::audit::close();
    std::vector<nlohmann::json> entries;
    for (const auto& item : std::filesystem::directory_iterator(home.path() / "audit")) {
        std::ifstream in{item.path(), std::ios::binary};
        for (std::string line; std::getline(in, line);) {
            CHECK(line.find("pelican") == std::string::npos);
            CHECK(line.find("use the tool") == std::string::npos);
            entries.push_back(nlohmann::json::parse(line));
        }
    }
    const auto permission = std::find_if(entries.begin(), entries.end(), [](const auto& entry) {
        return entry.at("action") == "permission";
    });
    REQUIRE(permission != entries.end());
    CHECK(permission->at("target") == nlohmann::json::array({"scribble"}));
    CHECK(permission->at("door") == "inference");
    CHECK(permission->at("detail") ==
          nlohmann::json{{"decision", "deny"}, {"authority", "nobody"}});
    CHECK(permission->at("outcome") == "refused");
    const auto request = std::find_if(entries.begin(), entries.end(), [](const auto& entry) {
        return entry.at("action") == "POST /v1/chat/completions";
    });
    REQUIRE(request != entries.end());
    CHECK(request->at("outcome") == "ok");
}
