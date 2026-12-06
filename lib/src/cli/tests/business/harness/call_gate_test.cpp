#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "backends/mock.h"
#include "contracts/config.h"
#include "contracts/errors.h"
#include "contracts/provider.h"
#include "harness/harness.h"

/// The gate at the Harness (63c): asked before every model call a gated
/// caller's work makes, told after it returns -- and with none in force the
/// Harness asks nothing and sends the request it was given.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::AllowanceExhaustedError;
using apogee::harness::CallGate;
using apogee::harness::CallGateScope;
using apogee::harness::ChatMessage;
using apogee::harness::ChatRequest;
using apogee::harness::GateRefusal;
using apogee::harness::Harness;
using apogee::harness::Usage;

/// Says what it was asked and told; refuses when `refuse` is set.
struct RecordingGate final : CallGate {
    std::vector<std::string> asked;
    std::vector<std::string> told;
    std::optional<GateRefusal> refuse;
    std::optional<std::int64_t> bound;

    std::optional<GateRefusal> admit(std::string_view backend, bool metered,
                                     ChatRequest* request) override {
        asked.push_back(std::string{backend} + (metered ? ":metered" : ":free"));
        if (bound.has_value() && request != nullptr) {
            request->max_tokens = bound;
        }
        return refuse;
    }

    void record(std::string_view backend, bool, const Usage& usage,
                bool estimated) noexcept override {
        told.push_back(std::string{backend} + ":" + std::to_string(usage.total_tokens()) +
                       (estimated ? ":estimated" : ":reported"));
    }
};

struct Fixture {
    apogee::harness::Config config =
        apogee::harness::parse_config("backends:\n  household:\n    type: mock\n", "<test>");
    Harness harness{config};
    std::vector<std::optional<std::int64_t>> bounds_sent;

    explicit Fixture(bool reported = true) {
        MockProvider::Options options;
        options.backend_name = "household";
        options.metered = true;
        MockTurn turn;
        turn.text = "PAID";
        if (reported) {
            turn.usage.prompt_tokens = 100;
            turn.usage.completion_tokens = 300;
        }
        options.turns = {turn};
        options.on_request = [this](const ChatRequest& request) {
            bounds_sent.push_back(request.max_tokens);
        };
        harness.register_provider("household", std::make_shared<MockProvider>(options));
        harness.use_default_router();
    }
};

ChatRequest hello() {
    ChatRequest request;
    request.model = "household";
    request.messages = {ChatMessage::user("hello")};
    return request;
}

}  // namespace

TEST_CASE("with no gate in force the Harness asks nothing and sends the request as given",
          "[harness][gate]") {
    Fixture f;
    ChatRequest request = hello();
    request.max_tokens = 4096;
    CHECK(f.harness.chat(request).message.content.plain_text() == "PAID");
    REQUIRE(f.bounds_sent.size() == 1);
    CHECK(f.bounds_sent.front() == std::optional<std::int64_t>{4096});
    CHECK(apogee::harness::scoped_call_gate() == nullptr);
}

TEST_CASE("a scoped gate is asked first, may lower the bound, and is told the usage",
          "[harness][gate]") {
    Fixture f;
    auto gate = std::make_shared<RecordingGate>();
    gate->bound = 250;
    {
        const CallGateScope scope{gate};
        CHECK(f.harness.chat(hello()).message.content.plain_text() == "PAID");
    }
    CHECK(gate->asked == std::vector<std::string>{"household:metered"});
    CHECK(gate->told == std::vector<std::string>{"household:400:reported"});
    REQUIRE(f.bounds_sent.size() == 1);
    CHECK(f.bounds_sent.front() == std::optional<std::int64_t>{250});
    // Out of scope: nothing asked.
    CHECK(f.harness.chat(hello()).message.content.plain_text() == "PAID");
    CHECK(gate->asked.size() == 1);
}

TEST_CASE("a gate's refusal stops the call before the provider sees it", "[harness][gate]") {
    Fixture f;
    auto gate = std::make_shared<RecordingGate>();
    gate->refuse = GateRefusal{.backend = "household",
                               .message = "Bob's cloud allowance is used up",
                               .retry_after_seconds = 42,
                               .resets_on = "2026-12-07"};
    const CallGateScope scope{gate};
    try {
        (void)f.harness.chat(hello());
        FAIL("the refused call was made");
    } catch (const AllowanceExhaustedError& e) {
        CHECK(e.backend() == "household");
        CHECK(e.retry_after_seconds() == 42);
        CHECK(e.resets_on() == "2026-12-07");
    }
    CHECK(f.bounds_sent.empty());
    CHECK(gate->told.empty());
}

TEST_CASE("usage a provider does not report is estimated, and said so", "[harness][gate]") {
    Fixture f{/*reported=*/false};
    auto gate = std::make_shared<RecordingGate>();
    const CallGateScope scope{gate};
    (void)f.harness.chat(hello());
    REQUIRE(gate->told.size() == 1);
    CHECK(gate->told.front().ends_with(":estimated"));
}

TEST_CASE("the process gate meters every thread a scope does not", "[harness][gate]") {
    Fixture f;
    auto gate = std::make_shared<RecordingGate>();
    apogee::harness::set_process_call_gate(gate);
    (void)f.harness.chat(hello());
    apogee::harness::set_process_call_gate(nullptr);
    CHECK(gate->asked.size() == 1);
    (void)f.harness.chat(hello());
    CHECK(gate->asked.size() == 1);
}
