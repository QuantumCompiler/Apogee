#include "tasks/queue.h"

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <vector>

/// The fair order (63e): which waiting task a free slot goes to, and how
/// many start before a given one -- pure functions of the waiting tasks, the
/// running ones, when each person last started one, and the limits. No
/// clock, no files.
namespace {

namespace t = apogee::tasks;

constexpr std::string_view kAlice = "p_a11ce00000000001";
constexpr std::string_view kBob = "p_b0b0000000000001";
constexpr std::string_view kCarol = "p_ca401000000000001";

t::Waiting waiting(std::string_view person, std::string_view id, std::string_view at) {
    return t::Waiting{
        .person = std::string{person}, .id = std::string{id}, .queued_at = std::string{at}};
}

t::Holding holding(std::string_view person, std::string_view id) {
    return t::Holding{.person = std::string{person}, .id = std::string{id}};
}

/// One member queuing `count` tasks from 12:00:01 on, ids `prefix-1`...
void queue_many(t::QueueState& state, std::string_view person, std::string_view prefix, int count,
                int first_second = 1) {
    for (int index = 1; index <= count; ++index) {
        const int second = first_second + index - 1;
        state.waiting.push_back(waiting(person, std::string{prefix} + "-" + std::to_string(index),
                                        "2026-12-06T12:00:" + std::string{second < 10 ? "0" : ""} +
                                            std::to_string(second) + "Z"));
    }
}

}  // namespace

TEST_CASE("the defaults are today's install, and the owner's slots are the owner's alone",
          "[63e][queue]") {
    const t::SlotLimits limits;
    CHECK(limits.owner_slots == 1);
    CHECK(limits.member_slots == 1);
    CHECK(limits.per_member == 1);
    CHECK(limits.queue_per_member == 10);

    // The owner's slot busy: an owner's waiting task never takes a free
    // member slot.
    t::QueueState state;
    state.running = {holding("", "task-owner-running")};
    state.waiting = {waiting("", "task-owner-2", "2026-12-06T12:00:01Z")};
    CHECK_FALSE(t::next_to_start(state, limits).has_value());

    // The owner's slot free: the owner's task starts, whatever members wait
    // and whatever holds the member slot.
    state.running = {holding(kAlice, "task-a")};
    state.waiting = {waiting(kBob, "task-b", "2026-12-06T12:00:00Z"),
                     waiting("", "task-owner-2", "2026-12-06T12:00:05Z")};
    const std::optional<t::Waiting> next = t::next_to_start(state, limits);
    REQUIRE(next.has_value());
    CHECK(next->id == "task-owner-2");

    // A member never takes the owner's free slot.
    state.waiting = {waiting(kBob, "task-b", "2026-12-06T12:00:00Z")};
    CHECK_FALSE(t::next_to_start(state, limits).has_value());
}

TEST_CASE("a free member slot goes to the person whose last start is oldest, never-started first",
          "[63e][queue]") {
    const t::SlotLimits limits;
    t::QueueState state;
    // Alice ran one and queued three more; Bob queued one afterwards.
    queue_many(state, kAlice, "task-a", 3);
    state.waiting.push_back(waiting(kBob, "task-b-1", "2026-12-06T12:00:09Z"));
    state.last_started[std::string{kAlice}] = "2026-12-06T11:59:00Z";

    // The slot is busy: nothing starts, and Bob is next in line.
    state.running = {holding(kAlice, "task-a-0")};
    CHECK_FALSE(t::next_to_start(state, limits).has_value());
    CHECK(t::place_in_line(kBob, "task-b-1", state, limits) == 0);
    CHECK(t::place_in_line(kAlice, "task-a-1", state, limits) == 1);
    CHECK(t::place_in_line(kAlice, "task-a-2", state, limits) == 2);
    CHECK(t::place_in_line(kAlice, "task-a-3", state, limits) == 3);

    // The slot frees: Bob's starts next.
    state.running.clear();
    const std::optional<t::Waiting> next = t::next_to_start(state, limits);
    REQUIRE(next.has_value());
    CHECK(next->id == "task-b-1");

    // Within one person, first in first out.
    state.waiting.pop_back();
    REQUIRE(t::next_to_start(state, limits).has_value());
    CHECK(t::next_to_start(state, limits)->id == "task-a-1");
}

TEST_CASE("ties go to the earlier queued, and the person who started least recently goes first",
          "[63e][queue]") {
    const t::SlotLimits limits;
    t::QueueState state;
    state.waiting = {waiting(kBob, "task-b", "2026-12-06T12:00:02Z"),
                     waiting(kAlice, "task-a", "2026-12-06T12:00:01Z")};
    // Neither ever started one: the earlier queued.
    REQUIRE(t::next_to_start(state, limits).has_value());
    CHECK(t::next_to_start(state, limits)->id == "task-a");
    // Alice started one an hour ago and Bob yesterday: Bob.
    state.last_started[std::string{kAlice}] = "2026-12-06T11:00:00Z";
    state.last_started[std::string{kBob}] = "2026-12-05T11:00:00Z";
    CHECK(t::next_to_start(state, limits)->id == "task-b");
    CHECK(t::place_in_line(kAlice, "task-a", state, limits) == 1);
}

TEST_CASE("starvation-freedom: one person's ten never hold back another's one", "[63e][queue]") {
    const t::SlotLimits limits;
    t::QueueState state;
    queue_many(state, kAlice, "task-a", 10);
    state.waiting.push_back(waiting(kBob, "task-b-1", "2026-12-06T12:00:30Z"));
    state.running = {holding(kCarol, "task-c")};

    // Neither has started one: Bob's is behind at most Alice's first.
    const std::optional<int> ahead = t::place_in_line(kBob, "task-b-1", state, limits);
    REQUIRE(ahead.has_value());
    CHECK(*ahead <= 1);

    // Simulate slot after slot freeing: Bob's starts within two frees.
    t::QueueState sim = state;
    sim.running.clear();
    std::vector<std::string> order;
    for (int free = 0; free < 11; ++free) {
        const std::optional<t::Waiting> next = t::next_to_start(sim, limits);
        REQUIRE(next.has_value());
        order.push_back(next->id);
        sim.last_started[next->person] =
            "2026-12-06T13:00:" + std::string{free < 10 ? "0" : ""} + std::to_string(free) + "Z";
        std::erase_if(sim.waiting, [&](const t::Waiting& one) { return one.id == next->id; });
    }
    CHECK(order[0] == "task-a-1");
    CHECK(order[1] == "task-b-1");
    CHECK(order[2] == "task-a-2");

    // And the owner's start is never held while an owner slot is free.
    state.waiting.push_back(waiting("", "task-owner", "2026-12-06T12:00:59Z"));
    REQUIRE(t::next_to_start(state, limits).has_value());
    CHECK(t::next_to_start(state, limits)->id == "task-owner");
    CHECK(t::place_in_line("", "task-owner", state, limits) == 0);
}

TEST_CASE("per_member caps one person's running tasks, and member_slots the pool", "[63e][queue]") {
    t::SlotLimits limits;
    limits.member_slots = 3;
    limits.per_member = 1;
    t::QueueState state;
    state.running = {holding(kAlice, "task-a-0")};
    queue_many(state, kAlice, "task-a", 2);
    state.waiting.push_back(waiting(kBob, "task-b-1", "2026-12-06T12:00:05Z"));
    state.last_started[std::string{kBob}] = "2026-12-06T12:00:00Z";
    state.last_started[std::string{kAlice}] = "2026-11-06T12:00:00Z";

    // Alice is at her cap: Bob's starts although Alice started longer ago.
    std::vector<t::Waiting> now = t::startable_now(state, limits);
    REQUIRE(now.size() == 1);
    CHECK(now[0].id == "task-b-1");

    // per_member 2: Alice's first and Bob's start, the pool then full.
    limits.per_member = 2;
    now = t::startable_now(state, limits);
    REQUIRE(now.size() == 2);
    CHECK(now[0].id == "task-a-1");
    CHECK(now[1].id == "task-b-1");
}

TEST_CASE("a raised limit starts the next waiting, a lowered one stops nothing", "[63e][queue]") {
    t::SlotLimits limits;
    t::QueueState state;
    state.running = {holding(kAlice, "task-a")};
    state.waiting = {waiting(kBob, "task-b", "2026-12-06T12:00:01Z")};
    CHECK(t::startable_now(state, limits).empty());
    limits.member_slots = 2;
    const std::vector<t::Waiting> now = t::startable_now(state, limits);
    REQUIRE(now.size() == 1);
    CHECK(now[0].id == "task-b");

    // Lowered below what runs: nothing new starts; nothing here stops one.
    limits.member_slots = 1;
    state.running.push_back(holding(kBob, "task-b"));
    state.waiting = {waiting(kCarol, "task-c", "2026-12-06T12:00:02Z")};
    CHECK(t::startable_now(state, limits).empty());
    CHECK(t::place_in_line(kCarol, "task-c", state, limits) == 0);
}

TEST_CASE("member_slots 0 starts no member's task, and places follow a cancel", "[63e][queue]") {
    t::SlotLimits limits;
    limits.member_slots = 0;
    t::QueueState state;
    state.waiting = {waiting(kBob, "task-b", "2026-12-06T12:00:01Z")};
    CHECK(t::startable_now(state, limits).empty());
    CHECK_FALSE(t::place_in_line(kBob, "task-b", state, limits).has_value());

    limits.member_slots = 1;
    state.running = {holding(kCarol, "task-c")};
    queue_many(state, kAlice, "task-a", 3, 2);
    CHECK(t::place_in_line(kAlice, "task-a-3", state, limits) == 3);
    // Alice's second is cancelled: her third moves up one.
    std::erase_if(state.waiting, [](const t::Waiting& one) { return one.id == "task-a-2"; });
    CHECK(t::place_in_line(kAlice, "task-a-3", state, limits) == 2);
    // A task not waiting has no place.
    CHECK_FALSE(t::place_in_line(kAlice, "task-a-2", state, limits).has_value());
}
