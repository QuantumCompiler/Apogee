#include "harness/lanes.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "contracts/errors.h"
#include "harness/harness.h"

/// A server's lanes (59c): one call at a time on a local lane, lanes side by
/// side, round robin by caller, a bounded line, a waiter that leaves, and
/// each waiter told its place and nobody else's.
namespace {

using apogee::harness::CancellationToken;
using apogee::harness::Lane;
using apogee::harness::Lanes;
using apogee::harness::StatusEvent;

using namespace std::chrono_literals;

/// Waits until `ready` holds, or fails the case after two seconds.
void until(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!ready()) {
        REQUIRE(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(2ms);
    }
}

/// Counts how many calls are open at once, and the most it saw.
struct Overlap {
    std::atomic<int> open{0};
    std::atomic<int> most{0};

    void run(std::chrono::milliseconds length) {
        const int now = ++open;
        int seen = most.load();
        while (now > seen && !most.compare_exchange_weak(seen, now)) {
        }
        std::this_thread::sleep_for(length);
        --open;
    }
};

}  // namespace

TEST_CASE("two calls on one lane run in turn, and two lanes run side by side", "[harness][lanes]") {
    Lanes lanes;
    const Lane local{.key = "base-a", .width = 1};
    const Lane other{.key = "base-b", .width = 1};

    SECTION("one lane never passes its width") {
        Overlap overlap;
        std::vector<std::thread> calls;
        for (int i = 0; i < 4; ++i) {
            calls.emplace_back([&, i] {
                const Lanes::Ticket ticket =
                    lanes.acquire(local, "a", "caller-" + std::to_string(i), {}, {});
                overlap.run(30ms);
            });
        }
        for (std::thread& call : calls) {
            call.join();
        }
        CHECK(overlap.most == 1);
    }

    SECTION("two lanes overlap") {
        Overlap overlap;
        std::thread first{[&] {
            const Lanes::Ticket ticket = lanes.acquire(local, "a", "one", {}, {});
            overlap.run(150ms);
        }};
        std::thread second{[&] {
            const Lanes::Ticket ticket = lanes.acquire(other, "b", "two", {}, {});
            overlap.run(150ms);
        }};
        first.join();
        second.join();
        CHECK(overlap.most == 2);
    }

    SECTION("a cloud lane runs the server's cloud width at once") {
        Lanes wide{apogee::harness::LanesOptions{.queue_limit = 16, .cloud_width = 3}};
        CHECK(wide.width(Lane{.key = "api", .width = 0, .cloud = true}) == 3);
        CHECK(wide.width(Lane{.key = "mock", .width = 2, .cloud = true}) == 2);
        CHECK(wide.width(Lane{.key = "mock", .width = 9, .cloud = true}) == 3);
        Overlap overlap;
        std::vector<std::thread> calls;
        for (int i = 0; i < 5; ++i) {
            calls.emplace_back([&, i] {
                const Lanes::Ticket ticket =
                    wide.acquire(Lane{.key = "api", .width = 0, .cloud = true}, "api",
                                 std::to_string(i), {}, {});
                overlap.run(80ms);
            });
        }
        for (std::thread& call : calls) {
            call.join();
        }
        CHECK(overlap.most == 3);
    }

    SECTION("a call inside a call on its own lane passes through") {
        const Lanes::Ticket outer = lanes.acquire(local, "a", "one", {}, {});
        const Lanes::Ticket inner = lanes.acquire(local, "a", "one", {}, {});
        CHECK(outer.held());
        CHECK_FALSE(inner.held());
        CHECK(lanes.load("base-a").running == 1);
    }

    SECTION("a call that ends however it ends gives its place back") {
        try {
            const Lanes::Ticket ticket = lanes.acquire(local, "a", "one", {}, {});
            throw std::runtime_error("the call failed");
        } catch (const std::runtime_error&) {
        }
        CHECK(lanes.load("base-a").running == 0);
        const Lanes::Ticket next = lanes.acquire(local, "a", "two", {}, {});
        CHECK(next.held());
    }
}

TEST_CASE("round robin by caller: a one-call caller is not held behind a five-call one",
          "[harness][lanes]") {
    Lanes lanes;
    const Lane local{.key = "base", .width = 1};
    std::mutex mutex;
    std::vector<std::string> served;

    std::optional<Lanes::Ticket> blocker{lanes.acquire(local, "m", "x", {}, {})};
    std::vector<std::thread> calls;
    const auto call = [&](const std::string& caller, const std::string& name) {
        calls.emplace_back([&, caller, name] {
            const Lanes::Ticket ticket = lanes.acquire(local, "m", caller, {}, {});
            const std::lock_guard lock{mutex};
            served.push_back(name);
        });
    };
    for (int i = 1; i <= 5; ++i) {
        call("a", "a" + std::to_string(i));
        until([&] { return lanes.load("base").waiting == static_cast<std::size_t>(i); });
    }
    call("b", "b1");
    until([&] { return lanes.load("base").waiting == 6; });
    blocker.reset();
    for (std::thread& each : calls) {
        each.join();
    }
    REQUIRE(served.size() == 6);
    CHECK(served[0] == "a1");
    CHECK(served[1] == "b1");
    CHECK(served[2] == "a2");
}

TEST_CASE("the line is bounded, and a waiter that leaves moves the rest up", "[harness][lanes]") {
    Lanes lanes{apogee::harness::LanesOptions{.queue_limit = 2, .cloud_width = 4}};
    const Lane local{.key = "base", .width = 1};
    std::optional<Lanes::Ticket> blocker{lanes.acquire(local, "slowa", "x", {}, {})};

    std::mutex mutex;
    std::vector<StatusEvent> heard_by_second;
    const CancellationToken first_cancel = CancellationToken::create();
    std::atomic<bool> first_cancelled{false};
    std::thread first{[&] {
        try {
            const Lanes::Ticket ticket = lanes.acquire(local, "slowa", "a", {}, first_cancel);
        } catch (const apogee::harness::CancelledError&) {
            first_cancelled = true;
        }
    }};
    until([&] { return lanes.load("base").waiting == 1; });
    std::thread second{[&] {
        const Lanes::Ticket ticket = lanes.acquire(local, "slowa", "b",
                                                   [&](const StatusEvent& event) {
                                                       const std::lock_guard lock{mutex};
                                                       heard_by_second.push_back(event);
                                                   },
                                                   {});
    }};
    until([&] { return lanes.load("base").waiting == 2; });

    SECTION("the next call past the bound is busy, in words that name the bound") {
        CHECK(lanes.full(local));
        // From a thread of its own: this one holds the blocker's place.
        std::string refused;
        std::string backend;
        std::thread third{[&] {
            try {
                (void)lanes.acquire(local, "slowa", "c", {}, {});
            } catch (const apogee::harness::ServerBusyError& e) {
                refused = e.what();
                backend = e.backend();
            }
        }};
        third.join();
        CHECK(refused == "slowa: 2 calls are waiting (the queue limit) -- try again");
        CHECK(backend == "slowa");
    }

    first_cancel.cancel();
    until([&] { return first_cancelled.load(); });
    until([&] { return lanes.load("base").waiting == 1; });
    until([&] {
        const std::lock_guard lock{mutex};
        return !heard_by_second.empty() && heard_by_second.back().position == 0;
    });
    blocker.reset();
    first.join();
    second.join();

    // The second waiter was told 1, then 0 as the first left, then that it runs.
    const std::lock_guard lock{mutex};
    REQUIRE(heard_by_second.size() == 3);
    CHECK(heard_by_second[0].type == StatusEvent::Type::Queued);
    CHECK(heard_by_second[0].phase == StatusEvent::Phase::Start);
    CHECK(heard_by_second[0].position == 1);
    CHECK(heard_by_second[1].position == 0);
    CHECK(heard_by_second[1].phase == StatusEvent::Phase::Start);
    CHECK(heard_by_second[2].phase == StatusEvent::Phase::Done);
    CHECK(heard_by_second[2].position == 0);
    for (const StatusEvent& event : heard_by_second) {
        // The backend and the place in line: never another caller.
        CHECK(event.name == "slowa");
        CHECK(event.detail == "busy");
        CHECK(event.detail.find('a') == std::string::npos);
    }
}

TEST_CASE("a call that runs at once says nothing, and the scope names its caller",
          "[harness][lanes]") {
    Lanes lanes;
    std::vector<StatusEvent> heard;
    {
        const Lanes::Ticket ticket =
            lanes.acquire(Lane{.key = "k"}, "m", "a",
                          [&](const StatusEvent& event) { heard.push_back(event); }, {});
    }
    CHECK(heard.empty());

    const std::string mine = apogee::harness::current_caller();
    {
        const apogee::harness::CallerScope scope{"session-1"};
        CHECK(apogee::harness::current_caller() == "session-1");
        {
            const apogee::harness::CallerScope inner{"child-2"};
            CHECK(apogee::harness::current_caller() == "child-2");
        }
        CHECK(apogee::harness::current_caller() == "session-1");
    }
    CHECK(apogee::harness::current_caller() == mine);
}

TEST_CASE("a lane in use is never freed; an idle one is, no call starting meanwhile",
          "[harness][lanes]") {
    Lanes lanes;
    const Lane local{.key = "base", .width = 1};
    bool freed = false;
    {
        const Lanes::Ticket ticket = lanes.acquire(local, "m", "a", {}, {});
        CHECK_FALSE(lanes.run_if_idle("base", [&] { freed = true; }));
        CHECK_FALSE(freed);
    }
    CHECK(lanes.run_if_idle("base", [&] { freed = true; }));
    CHECK(freed);
}

namespace {

/// A provider that counts how many of its calls are open at once.
class Counting final : public apogee::harness::LLMProvider,
                       public apogee::harness::ConcurrentCalls {
public:
    Counting(std::string name, Lane lane) : name_{std::move(name)}, lane_{std::move(lane)} {}

    [[nodiscard]] std::string_view backend_name() const noexcept override {
        return name_;
    }

    [[nodiscard]] apogee::harness::ChatResponse chat(
        const apogee::harness::ChatRequest& /*request*/,
        const CancellationToken& /*cancellation*/) override {
        overlap.run(80ms);
        apogee::harness::ChatResponse response;
        response.message = apogee::harness::ChatMessage::assistant("ok");
        return response;
    }

    [[nodiscard]] apogee::harness::ChatResponse stream_chat(
        const apogee::harness::ChatRequest& request,
        const apogee::harness::StreamOptions& options) override {
        return chat(request, options.cancellation);
    }

    [[nodiscard]] std::vector<apogee::harness::ModelInfo> list_models(
        const CancellationToken& /*cancellation*/) override {
        return {};
    }

    [[nodiscard]] Lane lane() const override {
        return lane_;
    }

    Overlap overlap;

private:
    std::string name_;
    Lane lane_;
};

/// Two calls at once on `harness`, each its own caller.
void two_at_once(const apogee::harness::Harness& harness, const std::string& first,
                 const std::string& second) {
    const auto call = [&harness](const std::string& model, const std::string& caller) {
        const apogee::harness::CallerScope scope{caller};
        apogee::harness::ChatRequest request;
        request.model = model;
        request.messages = {apogee::harness::ChatMessage::user("hi")};
        (void)harness.chat(request);
    };
    std::thread a{call, first, "one"};
    std::thread b{call, second, "two"};
    a.join();
    b.join();
}

}  // namespace

TEST_CASE("a Harness without lanes takes none; with them, one lane per base", "[harness][lanes]") {
    apogee::harness::Harness harness{apogee::harness::Config{}};
    auto shared = std::make_shared<Counting>("a", Lane{.key = "base", .width = 1});
    auto sibling = std::make_shared<Counting>("b", Lane{.key = "base", .width = 1});
    auto apart = std::make_shared<Counting>("c", Lane{.key = "other", .width = 1});
    harness.register_provider("a", shared);
    harness.register_provider("b", sibling);
    harness.register_provider("c", apart);
    harness.use_default_router();

    SECTION("standalone: nothing is scheduled, as before") {
        CHECK_FALSE(harness.has_lanes());
        CHECK_FALSE(harness.lane_load("a").has_value());
        two_at_once(harness, "a", "a");
        CHECK(shared->overlap.most == 2);
    }

    SECTION("served: one lane's calls take turns, two lanes overlap") {
        Lanes lanes;
        harness.set_lanes(&lanes);
        CHECK(harness.lane_for("a").key == "base");
        CHECK(harness.lane_load("a").has_value());
        two_at_once(harness, "a", "b");
        CHECK(shared->overlap.most + sibling->overlap.most == 2);
        CHECK(std::max(shared->overlap.most.load(), sibling->overlap.most.load()) == 1);
        two_at_once(harness, "a", "c");
        CHECK(apart->overlap.most == 1);
        CHECK(lanes.load("base").running == 0);
    }

    SECTION("a provider that says nothing is its own entry's lane, one call at a time") {
        Lanes lanes;
        harness.set_lanes(&lanes);
        CHECK(harness.lane_for("unregistered").key == "backend:unregistered");
        CHECK(harness.lane_for("unregistered").width == 1);
    }
}
