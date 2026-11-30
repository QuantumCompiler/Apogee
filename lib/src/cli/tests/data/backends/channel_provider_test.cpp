#include "backends/channel_provider.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "backends/model_channel_protocol.h"
#include "contracts/errors.h"
#include "support/memory_pipe.h"

/// The model channel's child side (59c), over in-memory pipes against a
/// scripted parent: the describe, a streamed chat with `Queued` frames, a
/// count, an embedding, a cancel mid-stream, a malformed line, a busy lane
/// and the parent gone.
namespace {

using apogee::backends::ChannelClient;
using apogee::backends::channel::Described;
using apogee::harness::StatusEvent;
using apogee::testing::MemoryPipe;
using nlohmann::json;
using namespace std::chrono_literals;

/// The parent as a script: reads the child's lines, writes what it is told.
struct Parent {
    MemoryPipe pipe;
    apogee::backends::channel::LineReader reader{pipe.parent()};

    void say(const json& line) const {
        REQUIRE(pipe.parent().write(line.dump() + "\n"));
    }

    [[nodiscard]] json heard() {
        std::string line;
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (reader.next(line, 50ms) == apogee::platform::ReadStatus::Data) {
                return json::parse(line);
            }
        }
        FAIL("the child sent nothing");
        return {};
    }

    void describe(bool embeds = false) const {
        Described local{.name = "local", .window = 8192, .in_text_tools = true, .metered = false};
        local.behavior.profile = "qwen";
        local.images = false;
        Described cloud{.name = "cloud", .window = 200000};
        cloud.embeds = embeds;
        cloud.embedding_dimensions = 3;
        cloud.embedding_model = "embed-1";
        say(apogee::backends::channel::describe_line({local, cloud}));
    }
};

[[nodiscard]] apogee::harness::ChatRequest asking(std::string text) {
    apogee::harness::ChatRequest request;
    request.messages = {apogee::harness::ChatMessage::user(std::move(text))};
    request.transient.side_request = true;
    request.thinking.mode = apogee::harness::ThinkingMode::Off;
    return request;
}

[[nodiscard]] json answer(std::int64_t id, std::string text) {
    apogee::harness::ChatResponse response;
    response.message = apogee::harness::ChatMessage::assistant(std::move(text));
    return json{{"type", "done"}, {"id", id}, {"response", response}};
}

}  // namespace

TEST_CASE("the describe makes each backend the parent serves, as the parent says it is",
          "[backends][channel]") {
    Parent parent;
    auto client = std::make_shared<ChannelClient>(parent.pipe.child());
    std::string error;
    CHECK_FALSE(client->wait_described(50ms, error));
    CHECK(error == "the server described no backend in time");
    parent.describe(true);
    REQUIRE(client->wait_described(2s, error));
    const std::vector<Described> described = client->described();
    REQUIRE(described.size() == 2);
    const auto local = apogee::backends::make_channel_provider(client, described[0]);
    const auto cloud = apogee::backends::make_channel_provider(client, described[1]);
    CHECK(local->backend_name() == "local");
    CHECK_FALSE(local->generation_is_metered());
    CHECK(dynamic_cast<apogee::harness::InTextToolCalling&>(*local).uses_in_text_tool_calls());
    CHECK_FALSE(dynamic_cast<apogee::harness::VisionCapable&>(*local).accepts_images());
    CHECK(dynamic_cast<apogee::harness::ContextWindowReporting&>(*local).context_window() == 8192);
    CHECK(dynamic_cast<apogee::harness::ModelBehaviorReporting&>(*local).model_behavior().profile ==
          "qwen");
    CHECK(dynamic_cast<apogee::harness::EmbeddingCapable*>(local.get()) == nullptr);
    auto* embedder = dynamic_cast<apogee::harness::EmbeddingCapable*>(cloud.get());
    REQUIRE(embedder != nullptr);
    CHECK(embedder->embedding_dimensions() == 3);
    CHECK(embedder->embedding_model_name() == "embed-1");
}

TEST_CASE("a streamed chat, a count and an embedding cross the channel whole",
          "[backends][channel]") {
    Parent parent;
    auto client = std::make_shared<ChannelClient>(parent.pipe.child());
    parent.describe(true);
    std::string error;
    REQUIRE(client->wait_described(2s, error));
    const auto local = apogee::backends::make_channel_provider(client, client->described()[0]);
    const auto cloud = apogee::backends::make_channel_provider(client, client->described()[1]);

    SECTION("a streamed chat: queued, tokens in order, the response") {
        std::vector<StatusEvent> statuses;
        std::string streamed;
        apogee::harness::StreamOptions options;
        options.on_status = [&](const StatusEvent& event) { statuses.push_back(event); };
        options.on_token = [&](std::string_view piece) { streamed += piece; };
        apogee::harness::ChatResponse response;
        std::thread child{[&] { response = local->stream_chat(asking("hi"), options); }};
        const json asked = parent.heard();
        CHECK(asked["type"] == "chat");
        CHECK(asked["stream"] == true);
        // The parent routes by the backend; the request crosses whole.
        CHECK(asked["request"]["model"] == "local");
        CHECK(asked["request"]["transient"]["side_request"] == true);
        CHECK(asked["request"]["thinking"]["mode"] == "off");
        const std::int64_t id = asked["id"];
        StatusEvent queued;
        queued.type = StatusEvent::Type::Queued;
        queued.name = "local";
        queued.detail = "busy";
        queued.position = 1;
        parent.say({{"type", "status"},
                    {"id", id},
                    {"event", apogee::backends::channel::status_json(queued)}});
        parent.say("this line is not json");
        parent.say({{"type", "token"}, {"id", id + 99}, {"text", "nobody's"}});
        parent.say({{"type", "token"}, {"id", id}, {"text", "hel"}});
        parent.say({{"type", "token"}, {"id", id}, {"text", "lo"}});
        parent.say(answer(id, "hello"));
        child.join();
        CHECK(streamed == "hello");
        CHECK(response.message.content.plain_text() == "hello");
        REQUIRE(statuses.size() == 1);
        CHECK(statuses[0].type == StatusEvent::Type::Queued);
        CHECK(statuses[0].position == 1);
        CHECK(statuses[0].detail == "busy");
    }

    SECTION("a count and an embedding") {
        std::int64_t tokens = 0;
        std::thread counting{[&] {
            tokens = dynamic_cast<apogee::harness::TokenCounting&>(*local).count_prompt_tokens(
                asking("count me"));
        }};
        json asked = parent.heard();
        CHECK(asked["type"] == "count");
        parent.say({{"type", "counted"}, {"id", asked["id"]}, {"tokens", 42}});
        counting.join();
        CHECK(tokens == 42);

        std::vector<std::vector<float>> vectors;
        std::thread embedding{[&] {
            vectors = dynamic_cast<apogee::harness::EmbeddingCapable&>(*cloud).embed({"a"}, {});
        }};
        asked = parent.heard();
        CHECK(asked["type"] == "embed");
        CHECK(asked["backend"] == "cloud");
        parent.say({{"type", "vectors"}, {"id", asked["id"]}, {"vectors", {{1.0, 2.0, 3.0}}}});
        embedding.join();
        CHECK(vectors == std::vector<std::vector<float>>{{1.0F, 2.0F, 3.0F}});
    }

    SECTION("a cancel mid-stream is sent, and the call ends cancelled") {
        const apogee::harness::CancellationToken cancel =
            apogee::harness::CancellationToken::create();
        apogee::harness::StreamOptions options;
        options.cancellation = cancel;
        bool cancelled = false;
        std::thread child{[&] {
            try {
                (void)local->stream_chat(asking("long"), options);
            } catch (const apogee::harness::CancelledError&) {
                cancelled = true;
            }
        }};
        const std::int64_t id = parent.heard()["id"];
        cancel.cancel();
        const json cancel_line = parent.heard();
        CHECK(cancel_line == json{{"type", "cancel"}, {"id", id}});
        parent.say({{"type", "error"}, {"id", id}, {"kind", "cancelled"}});
        child.join();
        CHECK(cancelled);
    }

    SECTION("the parent's busy lane and its backend's failure, each in its own words") {
        std::string busy;
        std::string failed;
        std::thread child{[&] {
            try {
                (void)local->chat(asking("one"), {});
            } catch (const apogee::harness::ServerBusyError& e) {
                busy = e.what();
            }
            try {
                (void)local->chat(asking("two"), {});
            } catch (const apogee::harness::ProviderError& e) {
                failed = e.what();
            }
        }};
        std::int64_t id = parent.heard()["id"];
        parent.say({{"type", "error"},
                    {"id", id},
                    {"kind", "busy"},
                    {"message", "local: 16 calls are waiting (the queue limit) -- try again"}});
        id = parent.heard()["id"];
        parent.say({{"type", "error"}, {"id", id}, {"kind", "backend"}, {"message", "local: oom"}});
        child.join();
        CHECK(busy == "local: 16 calls are waiting (the queue limit) -- try again");
        CHECK(failed == "local: oom");
    }

    SECTION("the parent gone fails the call in flight and every later one, said") {
        std::string failed;
        std::thread child{[&] {
            try {
                (void)local->chat(asking("one"), {});
            } catch (const apogee::harness::ProviderError& e) {
                failed = e.what();
            }
        }};
        (void)parent.heard();
        parent.pipe.close();
        child.join();
        CHECK(failed == "local: the server's model channel closed");
        CHECK_THROWS_AS(local->chat(asking("two"), {}), apogee::harness::ProviderError);
    }
}

TEST_CASE("no key and no credential cross the channel", "[backends][channel][leak]") {
    // The child's requests carry its conversation and nothing of a provider.
    Parent parent;
    auto client = std::make_shared<ChannelClient>(parent.pipe.child());
    parent.describe();
    std::string error;
    REQUIRE(client->wait_described(2s, error));
    const auto local = apogee::backends::make_channel_provider(client, client->described()[0]);
    std::thread child{[&] { (void)local->chat(asking("hello"), {}); }};
    const json asked = parent.heard();
    parent.say(answer(asked["id"], "ok"));
    child.join();
    const std::string sent = asked.dump();
    CHECK(sent.find("api_key") == std::string::npos);
    CHECK(sent.find("sk-") == std::string::npos);
}
