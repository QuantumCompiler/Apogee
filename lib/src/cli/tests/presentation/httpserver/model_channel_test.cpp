#include "httpserver/model_channel.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "backends/channel_provider.h"
#include "backends/factory.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "harness/lanes.h"
#include "support/memory_pipe.h"

/// The model channel end to end (59c): `serve`'s host over its Harness and
/// lanes, a session child's Harness built from the channel alone, over
/// in-memory pipes. The child's answer is the parent's provider's; it
/// builds no provider of its own; a waiting call is told so in the child.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::Harness;
using namespace std::chrono_literals;

constexpr std::string_view kConfig = R"(
models:
  default: local
backends:
  local:
    type: mock
  cloud:
    type: anthropic
)";

}  // namespace

TEST_CASE("a session child answers through the server's provider and builds none of its own",
          "[httpserver][channel]") {
    const apogee::harness::Config config = apogee::harness::parse_config(kConfig, "<test>");
    Harness parent{config};
    MockProvider::Options options;
    options.backend_name = "local";
    options.turns = {MockTurn{.text = "from the server"}};
    auto served = std::make_shared<MockProvider>(std::move(options));
    parent.register_provider("local", served);
    parent.use_default_router();
    apogee::harness::Lanes lanes;
    parent.set_lanes(&lanes);

    const apogee::testing::MemoryPipe pipe;
    apogee::httpserver::ModelChannelHost host{parent, pipe.parent(), "net:one", {"local"}};
    auto client = std::make_shared<apogee::backends::ChannelClient>(pipe.child());
    std::string error;
    REQUIRE(client->wait_described(2s, error));

    Harness child{config};
    apogee::backends::BuildOptions build;
    build.channel = client;
    const apogee::backends::BuildResult built = apogee::backends::build_providers(child, build);
    // The served backend is the channel's; the one the server does not serve
    // is skipped, saying so -- no key resolved, nothing loaded here.
    CHECK(built.constructed_count() == 1);
    for (const apogee::backends::BackendStatus& status : built.statuses) {
        if (status.name == "cloud") {
            CHECK_FALSE(status.constructed);
            CHECK(status.reason == "cloud: not served by the server this session runs on");
        }
    }

    apogee::harness::ChatRequest request;
    request.messages = {apogee::harness::ChatMessage::user("hi")};
    SECTION("an answer, from the parent's provider") {
        const apogee::harness::ChatResponse response = child.chat(request);
        CHECK(response.message.content.plain_text() == "from the server");
        CHECK(served->requests().size() == 1);
    }

    SECTION("a streamed call that waits on the server's lane hears queued") {
        std::optional<apogee::harness::Lanes::Ticket> busy{
            lanes.acquire(parent.lane_for("local"), "local", "someone-else", {}, {})};
        std::vector<apogee::harness::StatusEvent> heard;
        std::string text;
        apogee::harness::StreamOptions stream;
        stream.on_status = [&](const apogee::harness::StatusEvent& event) {
            heard.push_back(event);
        };
        stream.on_token = [&](std::string_view piece) { text += piece; };
        std::thread call{[&] { (void)child.stream_chat(request, stream); }};
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        while (lanes.load(parent.lane_for("local").key).waiting == 0 &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(2ms);
        }
        busy.reset();
        call.join();
        CHECK(text == "from the server");
        REQUIRE(heard.size() >= 2);
        CHECK(heard.front().type == apogee::harness::StatusEvent::Type::Queued);
        CHECK(heard.front().position == 0);
        CHECK(heard.front().name == "local");
        // It names the backend and its place, never the other caller.
        CHECK(heard.front().detail == "busy");
    }

    SECTION("the child's side gone ends the host's calls; the host stops cleanly") {
        pipe.close();
        host.stop();
        CHECK_THROWS(child.chat(request));
    }
}
