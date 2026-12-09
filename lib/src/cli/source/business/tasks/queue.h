#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// The task queue's order (63e): which waiting task a free slot goes to, and
/// how many start before a given one.
///
/// **Pure** -- the waiting tasks, the running ones, when each person last
/// started one, and the limits in; an answer out. No clock and no files, so
/// every case is a table row (`queue_test`). The ledgers and the slot locks
/// are read by `ledger.h`'s `gather_queue`; the dispatcher in `serve`
/// (`httpserver/served_tasks`) and the verbs ask these.
///
/// **Two pools, never borrowed from.** The owner's tasks use the owner's
/// slots (`owner_slots`) alone, in their own first-in-first-out order, so a
/// member's task can never delay the owner's. Members share `member_slots`,
/// each running at most `per_member`: a free member slot goes to the member,
/// among those with a waiting task and below their cap, whose last task
/// started longest ago -- never-started first, ties to the earlier
/// `queued_at` -- and within one person first in first out. One person
/// queuing ten never holds back another's one.
namespace apogee::tasks {

/// The config's `tasks:` limits as the queue reads them. Every default is
/// today's install: with no members only `owner_slots` applies, and at 1 it
/// is the one task at a time an install always ran.
struct SlotLimits {
    int owner_slots = 1;
    int member_slots = 1;
    int per_member = 1;
    /// The most tasks one person may have waiting; a start past it is
    /// refused naming the key.
    int queue_per_member = 10;
};

/// A task waiting for a slot: its person (a member's id, empty for the
/// owner), its id, and when it joined the line.
struct Waiting {
    std::string person{};
    std::string id{};
    std::string queued_at{};
};

/// A task holding a slot.
struct Holding {
    std::string person{};
    std::string id{};
};

/// What the order is decided from.
struct QueueState {
    std::vector<Waiting> waiting{};
    std::vector<Holding> running{};
    /// Each person's newest task start, as a ledger stamps it; a person
    /// absent never started one.
    std::map<std::string, std::string> last_started{};
};

/// The waiting task a free slot goes to now, or nullopt when none may
/// start: the owner's first, when an owner slot is free, then the member
/// the fair order chooses, when a member slot is free.
[[nodiscard]] std::optional<Waiting> next_to_start(const QueueState& state,
                                                   const SlotLimits& limits);

/// Every waiting task that may start now, in order: `next_to_start` asked
/// again after each, as if it had started.
[[nodiscard]] std::vector<Waiting> startable_now(const QueueState& state, const SlotLimits& limits);

/// How many tasks start before `id` (`person`'s) by the fair order under
/// the current limits: the waiting tasks of its own pool ranked by when each
/// person last started one, first in first out within a person, each pick
/// counting as that person's newest start. nullopt when it is not waiting,
/// or is a member's while `member_slots` is 0 -- it would never start.
[[nodiscard]] std::optional<int> place_in_line(std::string_view person, std::string_view id,
                                               const QueueState& state, const SlotLimits& limits);

}  // namespace apogee::tasks
