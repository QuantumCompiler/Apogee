#include "tasks/queue.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <tuple>

namespace apogee::tasks {
namespace {

/// A person's place in the fair order: never started (0), started at a
/// stamp (1), or picked earlier in this simulation (2, in pick order).
struct Recency {
    int rank = 0;
    std::string at{};
    int pick = 0;

    [[nodiscard]] bool operator<(const Recency& other) const {
        return std::tie(rank, at, pick) < std::tie(other.rank, other.at, other.pick);
    }
};

/// Whether `left` joined the line before `right`: by `queued_at`, then id.
[[nodiscard]] bool earlier(const Waiting& left, const Waiting& right) {
    return std::tie(left.queued_at, left.id) < std::tie(right.queued_at, right.id);
}

/// The person's first in line among `waiting`, or null.
[[nodiscard]] const Waiting* head_of(const std::vector<Waiting>& waiting,
                                     const std::string& person) {
    const Waiting* head = nullptr;
    for (const Waiting& one : waiting) {
        if (one.person == person && (head == nullptr || earlier(one, *head))) {
            head = &one;
        }
    }
    return head;
}

[[nodiscard]] int running_of(const std::vector<Holding>& running, const std::string& person) {
    return static_cast<int>(
        std::ranges::count_if(running, [&](const Holding& one) { return one.person == person; }));
}

[[nodiscard]] int members_running(const std::vector<Holding>& running) {
    return static_cast<int>(
        std::ranges::count_if(running, [](const Holding& one) { return !one.person.empty(); }));
}

[[nodiscard]] Recency recency_of(const std::map<std::string, Recency>& picked,
                                 const std::map<std::string, std::string>& last_started,
                                 const std::string& person) {
    if (const auto found = picked.find(person); found != picked.end()) {
        return found->second;
    }
    if (const auto found = last_started.find(person);
        found != last_started.end() && !found->second.empty()) {
        return Recency{.rank = 1, .at = found->second, .pick = 0};
    }
    return Recency{};
}

/// The member the fair order picks among `waiting`, each person allowed by
/// `eligible`; null when none.
template <typename Eligible>
[[nodiscard]] const Waiting* fair_member_pick(const std::vector<Waiting>& waiting,
                                              const std::map<std::string, Recency>& picked,
                                              const std::map<std::string, std::string>& last,
                                              const Eligible& eligible) {
    const Waiting* best = nullptr;
    Recency best_recency;
    for (const Waiting& one : waiting) {
        if (one.person.empty() || !eligible(one.person)) {
            continue;
        }
        const Waiting* head = head_of(waiting, one.person);
        if (head != &one) {
            continue;  // a person's first in line speaks for them
        }
        const Recency recency = recency_of(picked, last, one.person);
        if (best == nullptr || recency < best_recency ||
            (!(best_recency < recency) && earlier(one, *best))) {
            best = &one;
            best_recency = recency;
        }
    }
    return best;
}

}  // namespace

std::optional<Waiting> next_to_start(const QueueState& state, const SlotLimits& limits) {
    // The owner's pool: their own slots, their own order.
    if (running_of(state.running, std::string{}) < limits.owner_slots) {
        if (const Waiting* owner = head_of(state.waiting, std::string{}); owner != nullptr) {
            return *owner;
        }
    }
    // The members' pool.
    if (members_running(state.running) >= limits.member_slots) {
        return std::nullopt;
    }
    const Waiting* pick =
        fair_member_pick(state.waiting, {}, state.last_started, [&](const std::string& person) {
            return running_of(state.running, person) < limits.per_member;
        });
    if (pick == nullptr) {
        return std::nullopt;
    }
    return *pick;
}

std::vector<Waiting> startable_now(const QueueState& state, const SlotLimits& limits) {
    QueueState sim = state;
    std::vector<Waiting> out;
    // Each start is its person's newest, after every real one.
    for (std::size_t picks = 0; picks <= state.waiting.size(); ++picks) {
        const std::optional<Waiting> next = next_to_start(sim, limits);
        if (!next.has_value()) {
            break;
        }
        out.push_back(*next);
        sim.running.push_back(Holding{.person = next->person, .id = next->id});
        sim.last_started[next->person] = "~" + std::to_string(1000000 + picks);
        std::erase_if(sim.waiting, [&](const Waiting& one) {
            return one.person == next->person && one.id == next->id;
        });
    }
    return out;
}

std::optional<int> place_in_line(std::string_view person, std::string_view id,
                                 const QueueState& state, const SlotLimits& limits) {
    const std::string who{person};
    const auto mine = std::ranges::find_if(
        state.waiting, [&](const Waiting& one) { return one.person == who && one.id == id; });
    if (mine == state.waiting.end()) {
        return std::nullopt;
    }
    if (who.empty()) {
        // The owner's line is first in first out.
        return static_cast<int>(std::ranges::count_if(state.waiting, [&](const Waiting& one) {
            return one.person.empty() && earlier(one, *mine);
        }));
    }
    if (limits.member_slots <= 0) {
        return std::nullopt;
    }
    std::vector<Waiting> members;
    std::ranges::copy_if(state.waiting, std::back_inserter(members),
                         [](const Waiting& one) { return !one.person.empty(); });
    std::map<std::string, Recency> picked;
    int ahead = 0;
    for (int pick = 1; !members.empty(); ++pick) {
        const Waiting* next = fair_member_pick(members, picked, state.last_started,
                                               [](const std::string&) { return true; });
        if (next == nullptr) {
            break;
        }
        if (next->person == who && next->id == id) {
            return ahead;
        }
        ++ahead;
        picked[next->person] = Recency{.rank = 2, .at = {}, .pick = pick};
        const Waiting taken = *next;
        std::erase_if(members, [&](const Waiting& one) {
            return one.person == taken.person && one.id == taken.id;
        });
    }
    return ahead;
}

}  // namespace apogee::tasks
