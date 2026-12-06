#include "scope/meter.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "harness/lanes.h"
#include "support/env_guard.h"

/// The one meter (63c): a member's metered call is held to their cloud grant
/// and limit, a local call and the owner's never are, every call is counted,
/// and a meter that cannot read its month fails closed.
namespace {

using apogee::testing::TempDir;
namespace sc = apogee::scope;
namespace usage = apogee::usage;
namespace harness = apogee::harness;

std::chrono::system_clock::time_point local_noon(int year, int month, int day) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = 12;
    parts.tm_isdst = -1;
    return std::chrono::system_clock::from_time_t(std::mktime(&parts));
}

struct Fixture {
    TempDir dir{"meter-" + std::to_string(std::random_device{}())};
    std::chrono::system_clock::time_point now = local_noon(2026, 12, 6);
    std::shared_ptr<sc::MeterShared> shared = std::make_shared<sc::MeterShared>();
    std::vector<std::string> refusals_told;
    int notices = 0;

    Fixture() {
        shared->ledger =
            std::make_shared<usage::Ledger>(dir.path() / "usage", [this] { return now; });
        shared->on_first_refusal = [this](std::string_view id, std::string_view backend) {
            refusals_told.push_back(std::string{id} + ":" + std::string{backend});
        };
        bool said = false;
        shared->notify_once = [said](std::string_view, std::string_view) mutable {
            const bool first = !said;
            said = true;
            return first;
        };
    }

    [[nodiscard]] sc::PersonMeter member(
        std::optional<apogee::secrets::Allowance> allowance,
        std::map<std::string, harness::BackendPrice, std::less<>> prices = {}) const {
        return sc::PersonMeter{shared,
                               sc::MeterCaller{.person = "p_bob",
                                               .person_name = "Bob",
                                               .credential = "bobphone",
                                               .credential_kind = "device",
                                               .allowance = std::move(allowance),
                                               .local_backends = {"mock"}},
                               std::move(prices)};
    }
};

apogee::secrets::Allowance tokens_a_day(double amount) {
    return apogee::secrets::Allowance{
        .cloud = {"household"},
        .limit =
            apogee::secrets::AllowanceLimit{.unit = "tokens", .amount = amount, .period = "day"},
        .files_root = {}};
}

harness::Usage spent(std::int64_t prompt, std::int64_t completion) {
    harness::Usage out;
    out.prompt_tokens = prompt;
    out.completion_tokens = completion;
    return out;
}

}  // namespace

TEST_CASE("PersonMeter: a member's metered call is held to the limit, then refused",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(tokens_a_day(1000));
    for (int call = 0; call < 3; ++call) {
        harness::ChatRequest request;
        REQUIRE_FALSE(bob.admit("household", true, &request).has_value());
        bob.record("household", true, spent(100, 300), false);
    }
    harness::ChatRequest request;
    const std::optional<harness::GateRefusal> refused = bob.admit("household", true, &request);
    REQUIRE(refused.has_value());
    CHECK(refused->message.find("Bob's cloud allowance for 2026-12-06 is used up (1,200 of "
                                "1,000 tokens)") != std::string::npos);
    CHECK(refused->message.find("still Bob's: mock") != std::string::npos);
    CHECK(refused->resets_on == "2026-12-07");
    CHECK(refused->retry_after_seconds > 0);
    // Local calls are still his; the refusal was counted and told once.
    CHECK_FALSE(bob.admit("mock", false, &request).has_value());
    CHECK(bob.admit("household", true, &request).has_value());
    CHECK(f.refusals_told == std::vector<std::string>{"p_bob:household"});
    const usage::UsageRead read = f.shared->ledger->read("2026-12-06", "2026-12-07");
    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows.front().counts.calls == 3);
    CHECK(read.rows.front().counts.refusals == 2);
    // The next day is a new period.
    f.now = local_noon(2026, 12, 7);
    CHECK_FALSE(bob.admit("household", true, &request).has_value());
}

TEST_CASE("PersonMeter: the bound is lowered to what the limit leaves", "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(tokens_a_day(1000));
    bob.record("household", true, spent(100, 650), false);
    harness::ChatRequest request;
    request.max_tokens = 4096;
    REQUIRE_FALSE(bob.admit("household", true, &request).has_value());
    CHECK(request.max_tokens == std::optional<std::int64_t>{250});
}

TEST_CASE("PersonMeter: no cloud grant refuses a metered call naming the line that grants one",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(apogee::secrets::Allowance{});
    harness::ChatRequest request;
    const auto refused = bob.admit("household", true, &request);
    REQUIRE(refused.has_value());
    CHECK(refused->message.find("--cloud household --limit") != std::string::npos);
    CHECK_FALSE(bob.admit("mock", false, &request).has_value());
}

TEST_CASE("PersonMeter: the owner and anonymous callers are counted, never refused",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter owner{
        f.shared, sc::MeterCaller{.person = "owner", .credential_kind = "device"}, {}};
    for (int call = 0; call < 5; ++call) {
        harness::ChatRequest request;
        REQUIRE_FALSE(owner.admit("household", true, &request).has_value());
        CHECK_FALSE(request.max_tokens.has_value());
        owner.record("household", true, spent(10'000, 10'000), false);
    }
    owner.count_request("household", true);
    const usage::UsageRead read = f.shared->ledger->read("2026-12-06", "2026-12-07");
    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows.front().person == "owner");
    CHECK(read.rows.front().counts.calls == 5);
    CHECK(read.rows.front().counts.requests == 1);
}

TEST_CASE("PersonMeter: a cost limit reads the estimated cost from the owner's prices",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(
        apogee::secrets::Allowance{
            .cloud = {"household"},
            .limit =
                apogee::secrets::AllowanceLimit{.unit = "cost", .amount = 0.01, .period = "day"},
            .files_root = {}},
        {{"household",
          harness::BackendPrice{.input_per_million = 3.0, .output_per_million = 15.0}}});
    harness::ChatRequest request;
    REQUIRE_FALSE(bob.admit("household", true, &request).has_value());
    // 1000 in at 3/M and 1000 out at 15/M: 0.018, past 0.01.
    bob.record("household", true, spent(1000, 1000), false);
    const usage::UsageRead read = f.shared->ledger->read("2026-12-06", "2026-12-07");
    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows.front().counts.cost > 0.0179);
    CHECK(read.rows.front().counts.cost < 0.0181);
    const auto refused = bob.admit("household", true, &request);
    REQUIRE(refused.has_value());
    CHECK(refused->message.find("estimated cost") != std::string::npos);
}

TEST_CASE("PersonMeter: an unreadable month fails closed for metered calls alone",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(tokens_a_day(1000));
    bob.record("household", true, spent(1, 1), false);
    {
        std::ofstream out{f.shared->ledger->month_path("2026-12"), std::ios::trunc};
        out << "garbage";
    }
    harness::ChatRequest request;
    const auto refused = bob.admit("household", true, &request);
    REQUIRE(refused.has_value());
    CHECK(refused->message.find("cannot be read") != std::string::npos);
    CHECK_FALSE(bob.admit("mock", false, &request).has_value());
}

TEST_CASE("PersonMeter: the 80% notice is said once a period, through the status sink",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(tokens_a_day(1000));
    bob.record("household", true, spent(200, 650), false);
    std::vector<std::string> said;
    const harness::CallerScope sink{
        "bobphone", [&said](const harness::StatusEvent& event) { said.push_back(event.detail); }};
    harness::ChatRequest request;
    REQUIRE_FALSE(bob.admit("household", true, &request).has_value());
    REQUIRE_FALSE(bob.admit("household", true, &request).has_value());
    REQUIRE(said.size() == 1);
    CHECK(said.front().find("Bob has used 850 of 1,000 tokens") != std::string::npos);
}

TEST_CASE("PersonMeter: a cost limit over a backend with no price holds its calls",
          "[scope][meter]") {
    Fixture f;
    sc::PersonMeter bob = f.member(apogee::secrets::Allowance{
        .cloud = {"household"},
        .limit = apogee::secrets::AllowanceLimit{.unit = "cost", .amount = 5.0, .period = "month"},
        .files_root = {}});
    harness::ChatRequest request;
    const auto refused = bob.admit("household", true, &request);
    REQUIRE(refused.has_value());
    CHECK(refused->message.find("has no price") != std::string::npos);
    CHECK_FALSE(bob.admit("mock", false, &request).has_value());
}
