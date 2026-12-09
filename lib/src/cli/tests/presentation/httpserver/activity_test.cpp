#include "httpserver/activity.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <memory>
#include <string>

/// The activity table (62e): begin and end; a stream's handle ending with its
/// body; the connected window and `connected_since` across an idle gap;
/// reported and estimated tokens kept apart; the anonymous cap folding the
/// oldest idle row; the reads of the table not counted. Every time comes
/// from an injected clock, so nothing here sleeps.
namespace {

using apogee::httpserver::ActivityDocument;
using apogee::httpserver::ActivityEntry;
using apogee::httpserver::ActivityOptions;
using apogee::httpserver::ActivityRowView;
using apogee::httpserver::ActivityTable;
using apogee::httpserver::CallerView;
using apogee::httpserver::TurnTokens;
using Clock = std::chrono::system_clock;

struct Fixture {
    Clock::time_point now = Clock::time_point{} + std::chrono::hours{24 * 365 * 56};
    std::unique_ptr<ActivityTable> table;

    explicit Fixture(std::size_t cap = 256) {
        table = std::make_unique<ActivityTable>(ActivityOptions{
            .clock = [this] { return now; },
            .window = std::chrono::minutes{5},
            .anonymous_cap = cap,
        });
    }

    [[nodiscard]] const ActivityRowView* row(const ActivityDocument& document,
                                             const std::string& key) const {
        for (const ActivityRowView& row : document.rows) {
            if (row.key == key) {
                return &row;
            }
        }
        return nullptr;
    }
};

CallerView phone() {
    return CallerView{.kind = "device", .name = "phone", .address = "10.0.0.7"};
}

CallerView anon(const std::string& address) {
    return CallerView{.kind = "anonymous", .address = address};
}

}  // namespace

TEST_CASE("an entry is listed while open and counted by its outcome when it ends",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    {
        const std::shared_ptr<ActivityEntry> handle =
            fixture.table->begin(phone(), "POST", "/v1/chat/completions");
        handle->backend("mock");
        handle->session("s-1");
        handle->status(200);
        const ActivityDocument open = fixture.table->snapshot();
        const ActivityRowView* row = fixture.row(open, "device:phone");
        REQUIRE(row != nullptr);
        CHECK(row->kind == "device");
        CHECK(row->name == "phone");
        CHECK(row->addresses == std::vector<std::string>{"10.0.0.7"});
        CHECK(row->connected);
        REQUIRE(row->in_flight.size() == 1);
        CHECK(row->in_flight.front().method == "POST");
        CHECK(row->in_flight.front().route == "/v1/chat/completions");
        CHECK(row->in_flight.front().backend == "mock");
        CHECK(row->in_flight.front().session_id == "s-1");
        CHECK(row->in_flight.front().state == "running");
        CHECK(row->requests.ok == 0);  // counted when it ends
        CHECK_FALSE(row->last_seen.has_value());
    }
    const ActivityDocument ended = fixture.table->snapshot();
    const ActivityRowView* row = fixture.row(ended, "device:phone");
    REQUIRE(row != nullptr);
    CHECK(row->in_flight.empty());
    CHECK(row->requests.ok == 1);
    CHECK(row->last_seen == fixture.now);
}

TEST_CASE("outcomes: below 400 ok, 4xx refused, 5xx or a failed stream failed, cancelled",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    const auto once = [&](int code, int how) {
        const std::shared_ptr<ActivityEntry> handle =
            fixture.table->begin(anon("1.2.3.4"), "GET", "/x");
        handle->status(code);
        if (how == 1) {
            handle->failed();
        } else if (how == 2) {
            handle->cancelled();
        }
    };
    once(200, 0);
    once(400, 0);
    once(401, 0);
    once(503, 0);
    once(200, 1);
    once(200, 2);
    const ActivityDocument document = fixture.table->snapshot();
    const ActivityRowView* row = fixture.row(document, "anonymous:1.2.3.4");
    REQUIRE(row != nullptr);
    CHECK(row->requests.ok == 1);
    CHECK(row->requests.refused == 2);
    CHECK(row->requests.failed == 2);
    CHECK(row->requests.cancelled == 1);
}

TEST_CASE("a stream's handle, held by its body, keeps the entry open until the body goes",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    std::function<void()> body;
    {
        std::shared_ptr<ActivityEntry> handle =
            fixture.table->begin(phone(), "POST", "/v1/chat/completions");
        handle->status(200);
        body = [held = std::move(handle)] { held->turn("mock", TurnTokens{1, 2, false}); };
    }
    {
        const ActivityDocument open = fixture.table->snapshot();
        CHECK(fixture.row(open, "device:phone")->in_flight.size() == 1);
    }
    body();
    body = nullptr;
    const ActivityDocument document = fixture.table->snapshot();
    CHECK(fixture.row(document, "device:phone")->in_flight.empty());
    CHECK(fixture.row(document, "device:phone")->requests.ok == 1);
}

TEST_CASE("connected within the window, and connected_since restarts after an idle gap",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    const auto start = fixture.now;
    (void)fixture.table->begin(phone(), "GET", "/v1/models");
    fixture.now += std::chrono::minutes{4};
    (void)fixture.table->begin(phone(), "GET", "/v1/models");
    {
        const ActivityDocument document = fixture.table->snapshot();
        const ActivityRowView* row = fixture.row(document, "device:phone");
        CHECK(row->connected);
        CHECK(row->connected_since == start);  // within the window: one spell
    }
    fixture.now += std::chrono::minutes{5} + std::chrono::seconds{1};
    {
        const ActivityDocument document = fixture.table->snapshot();
        const ActivityRowView* row = fixture.row(document, "device:phone");
        CHECK_FALSE(row->connected);
        CHECK(row->requests.ok == 2);  // a disconnected row keeps its counts
    }
    const auto later = fixture.now;
    (void)fixture.table->begin(phone(), "GET", "/v1/models");
    const ActivityDocument document = fixture.table->snapshot();
    const ActivityRowView* row = fixture.row(document, "device:phone");
    CHECK(row->connected);
    CHECK(row->connected_since == later);
}

TEST_CASE("reported and estimated tokens are kept apart, per backend",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    {
        const auto handle = fixture.table->begin(phone(), "POST", "/v1/chat/completions");
        handle->turn("cloud", TurnTokens{.prompt_tokens = 10, .completion_tokens = 4});
        handle->turn("mock",
                     TurnTokens{.prompt_tokens = 7, .completion_tokens = 3, .estimated = true});
        handle->tool("read_file");
        handle->tool("read_file");
        handle->tool("web_search");
    }
    const ActivityDocument document = fixture.table->snapshot();
    const ActivityRowView* row = fixture.row(document, "device:phone");
    REQUIRE(row->backends.size() == 2);
    CHECK(row->backends.at(0).name == "cloud");
    CHECK(row->backends.at(0).requests == 1);
    CHECK(row->backends.at(0).prompt_tokens == 10);
    CHECK(row->backends.at(0).completion_tokens == 4);
    CHECK(row->backends.at(0).estimated_prompt_tokens == 0);
    CHECK(row->backends.at(0).last_used == fixture.now);
    CHECK(row->backends.at(1).name == "mock");
    CHECK(row->backends.at(1).prompt_tokens == 0);
    CHECK(row->backends.at(1).estimated_prompt_tokens == 7);
    CHECK(row->backends.at(1).estimated_completion_tokens == 3);
    CHECK(row->tools == std::map<std::string, std::int64_t>{{"read_file", 2}, {"web_search", 1}});
}

TEST_CASE("queued, attached and waiting states, and a question's kind and tool only",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    const auto handle = fixture.table->begin(phone(), "POST", "/v1/chat/completions");
    handle->queued(2);
    CHECK(fixture.row(fixture.table->snapshot(), "device:phone")->in_flight.front().state ==
          "queued");
    CHECK(fixture.row(fixture.table->snapshot(), "device:phone")->in_flight.front().place == 2);
    handle->running();
    const auto running = fixture.row(fixture.table->snapshot(), "device:phone")->in_flight.front();
    CHECK(running.state == "running");
    CHECK_FALSE(running.place.has_value());
    handle->waiting("permission", "run_command");
    const auto waiting = fixture.row(fixture.table->snapshot(), "device:phone")->in_flight.front();
    CHECK(waiting.state == "waiting");
    CHECK(waiting.question_kind == "permission");
    CHECK(waiting.tool == "run_command");
    handle->attached();
    CHECK(fixture.row(fixture.table->snapshot(), "device:phone")->in_flight.front().state ==
          "attached");
}

TEST_CASE("a minted session is listed while live, and goes when it ends",
          "[httpserver][activity][62e]") {
    Fixture fixture;
    {
        const auto handle = fixture.table->begin(phone(), "POST", "/v1/chat/completions");
        handle->session_minted("s-9", "mock");
    }
    fixture.table->note_session(anon("1.2.3.4"), "s-10", "other");
    const ActivityDocument document = fixture.table->snapshot();
    CHECK(fixture.row(document, "device:phone")->sessions ==
          std::map<std::string, std::string>{{"s-9", "mock"}});
    CHECK(fixture.row(document, "anonymous:1.2.3.4")->sessions.size() == 1);
    fixture.table->end_session("s-9");
    CHECK(fixture.row(fixture.table->snapshot(), "device:phone")->sessions.empty());
}

TEST_CASE("a read of the table moves last_seen and counts nothing", "[httpserver][activity][62e]") {
    Fixture fixture;
    const CallerView admin{.kind = "admin", .address = "127.0.0.1"};
    fixture.table->touch(admin);
    fixture.table->touch(admin);
    const ActivityDocument document = fixture.table->snapshot();
    const ActivityRowView* row = fixture.row(document, "admin");
    REQUIRE(row != nullptr);
    CHECK(row->last_seen == fixture.now);
    CHECK(row->connected);
    CHECK(row->in_flight.empty());
    CHECK(row->requests.ok == 0);
    CHECK(row->requests.refused == 0);
    CHECK(row->addresses == std::vector<std::string>{"127.0.0.1"});
}

TEST_CASE("anonymous rows are capped: the oldest idle one is folded, its counts kept",
          "[httpserver][activity][62e]") {
    Fixture fixture{2};
    (void)fixture.table->begin(anon("10.0.0.1"), "GET", "/v1/models");
    fixture.now += std::chrono::minutes{10};
    (void)fixture.table->begin(anon("10.0.0.2"), "GET", "/v1/models");
    const std::shared_ptr<ActivityEntry> held = fixture.table->begin(anon("10.0.0.2"), "GET", "/x");
    fixture.now += std::chrono::minutes{1};
    {
        const auto third = fixture.table->begin(anon("10.0.0.3"), "GET", "/v1/models");
        third->status(400);
    }
    const ActivityDocument document = fixture.table->snapshot();
    CHECK(fixture.row(document, "anonymous:10.0.0.1") == nullptr);
    REQUIRE(fixture.row(document, "anonymous:10.0.0.2") != nullptr);
    REQUIRE(fixture.row(document, "anonymous:10.0.0.3") != nullptr);
    const ActivityRowView* others = fixture.row(document, "anonymous (others)");
    REQUIRE(others != nullptr);
    CHECK(others->kind == "anonymous");
    CHECK(others->folded == 1);
    CHECK(others->requests.ok == 1);
    CHECK(others->addresses.empty());
    // A device's row never counts against the anonymous cap.
    (void)fixture.table->begin(phone(), "GET", "/v1/models");
    CHECK(fixture.row(fixture.table->snapshot(), "device:phone") != nullptr);
    CHECK(fixture.row(fixture.table->snapshot(), "anonymous:10.0.0.3") != nullptr);
}

TEST_CASE("with every anonymous row busy, a new address is counted in the others row",
          "[httpserver][activity][62e]") {
    Fixture fixture{1};
    const std::shared_ptr<ActivityEntry> busy = fixture.table->begin(anon("10.0.0.1"), "GET", "/x");
    {
        const auto next = fixture.table->begin(anon("10.0.0.2"), "GET", "/x");
        next->status(200);
    }
    const ActivityDocument document = fixture.table->snapshot();
    CHECK(fixture.row(document, "anonymous:10.0.0.1") != nullptr);
    CHECK(fixture.row(document, "anonymous:10.0.0.2") == nullptr);
    REQUIRE(fixture.row(document, "anonymous (others)") != nullptr);
    CHECK(fixture.row(document, "anonymous (others)")->requests.ok == 1);
}

TEST_CASE("a handle outliving its table ends quietly", "[httpserver][activity][62e]") {
    std::shared_ptr<ActivityEntry> handle;
    {
        Fixture fixture;
        handle = fixture.table->begin(phone(), "GET", "/x");
    }
    handle->turn("mock", TurnTokens{});
    handle.reset();
    SUCCEED();
}
