#include "harness/lanes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <set>
#include <utility>

#include "contracts/errors.h"

namespace apogee::harness {
namespace {

/// The innermost scope on this thread.
struct ScopeState {
    bool set = false;
    std::string caller;
    StatusSink sink;
};

thread_local ScopeState g_scope;

/// The lanes this thread holds a place on, by key: a call inside a call
/// passes through rather than waiting on its own place.
thread_local std::set<std::string, std::less<>> g_held;

/// How often a waiting call looks at its cancellation.
constexpr std::chrono::milliseconds kWaitSlice{50};

[[nodiscard]] std::string thread_caller() {
    static std::atomic<std::uint64_t> next{0};
    thread_local const std::string name = "thread-" + std::to_string(++next);
    return name;
}

[[nodiscard]] StatusEvent queued_event(std::string_view backend, std::int64_t position, bool done,
                                       std::string_view reason = "busy") {
    StatusEvent event;
    event.type = StatusEvent::Type::Queued;
    event.phase = done ? StatusEvent::Phase::Done : StatusEvent::Phase::Start;
    event.name = std::string{backend};
    event.detail = std::string{reason};
    event.position = position;
    return event;
}

void say(const StatusSink& sink, const StatusEvent& event) noexcept {
    if (!sink) {
        return;
    }
    try {
        sink(event);
    } catch (...) {
        // Telling a waiter costs nothing of its place.
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// CallerScope
// ---------------------------------------------------------------------------

CallerScope::CallerScope(std::string caller, StatusSink on_status)
    : previous_caller_{std::move(g_scope.caller)},
      previous_sink_{std::move(g_scope.sink)},
      had_previous_{g_scope.set} {
    g_scope.set = true;
    g_scope.caller = std::move(caller);
    g_scope.sink = std::move(on_status);
}

CallerScope::~CallerScope() {
    g_scope.set = had_previous_;
    g_scope.caller = std::move(previous_caller_);
    g_scope.sink = std::move(previous_sink_);
}

std::string current_caller() {
    return g_scope.set && !g_scope.caller.empty() ? g_scope.caller : thread_caller();
}

const StatusSink& current_status_sink() {
    return g_scope.sink;
}

// ---------------------------------------------------------------------------
// Lanes
// ---------------------------------------------------------------------------

struct Lanes::Waiter {
    std::string caller;
    bool granted = false;
};

struct Lanes::LaneState {
    std::size_t width = 1;
    std::size_t running = 0;
    std::size_t waiting = 0;
    /// Each caller's line, in arrival order.
    std::map<std::string, std::deque<Waiter*>, std::less<>> lines;
    /// The callers with someone waiting, in the order round robin serves.
    std::vector<std::string> order;
    /// The next caller round robin serves, an index into `order`.
    std::size_t cursor = 0;
    /// A memory check is freeing this lane's model: no call starts.
    bool closed = false;
};

Lanes::Lanes(LanesOptions options) : options_{options} {}

Lanes::~Lanes() = default;

Lanes::Ticket::~Ticket() {
    release();
}

Lanes::Ticket::Ticket(Ticket&& other) noexcept
    : lanes_{std::exchange(other.lanes_, nullptr)}, key_{std::move(other.key_)} {}

Lanes::Ticket& Lanes::Ticket::operator=(Ticket&& other) noexcept {
    if (this != &other) {
        release();
        lanes_ = std::exchange(other.lanes_, nullptr);
        key_ = std::move(other.key_);
    }
    return *this;
}

void Lanes::Ticket::release() noexcept {
    if (lanes_ != nullptr) {
        g_held.erase(key_);
        lanes_->give_back(key_);
        lanes_ = nullptr;
    }
}

std::size_t Lanes::width(const Lane& lane) const noexcept {
    if (lane.cloud) {
        const std::size_t cloud = std::max<std::size_t>(options_.cloud_width, 1);
        return lane.width == 0 ? cloud : std::min(lane.width, cloud);
    }
    return std::max<std::size_t>(lane.width, 1);
}

void Lanes::leave(LaneState& state, Waiter& waiter) {
    const auto line = state.lines.find(waiter.caller);
    if (line == state.lines.end()) {
        return;
    }
    std::deque<Waiter*>& queue = line->second;
    const auto found = std::ranges::find(queue, &waiter);
    if (found == queue.end()) {
        return;
    }
    queue.erase(found);
    --state.waiting;
    if (queue.empty()) {
        state.lines.erase(line);
        const auto at = std::ranges::find(state.order, waiter.caller);
        const auto index = static_cast<std::size_t>(at - state.order.begin());
        state.order.erase(at);
        if (index < state.cursor) {
            --state.cursor;
        }
        if (state.cursor >= state.order.size()) {
            state.cursor = 0;
        }
    }
}

void Lanes::dispatch(LaneState& state) {
    while (!state.closed && state.running < state.width && state.waiting > 0 &&
           !state.order.empty()) {
        if (state.cursor >= state.order.size()) {
            state.cursor = 0;
        }
        const std::string caller = state.order[state.cursor];
        std::deque<Waiter*>& queue = state.lines[caller];
        Waiter* next = queue.front();
        queue.pop_front();
        --state.waiting;
        ++state.running;
        next->granted = true;
        if (queue.empty()) {
            state.lines.erase(caller);
            state.order.erase(state.order.begin() + static_cast<std::ptrdiff_t>(state.cursor));
        } else {
            ++state.cursor;
        }
        if (state.cursor >= state.order.size()) {
            state.cursor = 0;
        }
    }
}

std::int64_t Lanes::position_of(const LaneState& state, const Waiter& waiter) {
    const auto line = state.lines.find(waiter.caller);
    if (line == state.lines.end()) {
        return 0;
    }
    const auto index =
        static_cast<std::size_t>(std::ranges::find(line->second, &waiter) - line->second.begin());
    // Round robin from the cursor: each round takes one call of every caller
    // in line. A call `index` deep waits for `index` rounds of everyone --
    // every caller's first `index` calls, its own earlier ones among them --
    // and in its own round for the callers the rotation reaches before it.
    std::int64_t ahead = 0;
    bool before = true;
    const std::size_t callers = state.order.size();
    for (std::size_t offset = 0; offset < callers; ++offset) {
        const std::string& other = state.order[(state.cursor + offset) % callers];
        const std::size_t length = state.lines.find(other)->second.size();
        ahead += static_cast<std::int64_t>(std::min(length, index));
        if (other == waiter.caller) {
            before = false;
        } else if (before && length > index) {
            ++ahead;
        }
    }
    return ahead;
}

Lanes::Ticket Lanes::acquire(const Lane& lane, std::string_view backend, std::string_view caller,
                             const StatusSink& on_status, const CancellationToken& cancellation) {
    if (g_held.contains(lane.key)) {
        return {};  // a call inside a call on this lane: it holds the place already
    }
    std::unique_lock lock{mutex_};
    auto [entry, created] = lanes_.try_emplace(lane.key, nullptr);
    if (created) {
        entry->second = std::make_unique<LaneState>();
    }
    LaneState& state = *entry->second;
    state.width = width(lane);

    if (!state.closed && state.running < state.width && state.waiting == 0) {
        ++state.running;
        g_held.insert(lane.key);
        return Ticket{this, lane.key};
    }
    if (state.waiting >= options_.queue_limit) {
        throw ServerBusyError(std::string{backend},
                              std::string{backend} + ": " + std::to_string(state.waiting) +
                                  " calls are waiting (the queue limit) -- try again");
    }

    Waiter waiter{.caller = std::string{caller}};
    if (!state.lines.contains(waiter.caller)) {
        state.order.push_back(waiter.caller);
    }
    state.lines[waiter.caller].push_back(&waiter);
    ++state.waiting;
    changed_.notify_all();

    std::int64_t told = -1;
    for (;;) {
        if (waiter.granted) {
            break;
        }
        if (cancellation.stop_requested()) {
            leave(state, waiter);
            dispatch(state);
            changed_.notify_all();
            lock.unlock();
            throw CancelledError();
        }
        const std::int64_t position = position_of(state, waiter);
        if (position != told) {
            told = position;
            lock.unlock();
            say(on_status, queued_event(backend, position, false));
            lock.lock();
            continue;
        }
        changed_.wait_for(lock, kWaitSlice);
    }
    g_held.insert(lane.key);
    lock.unlock();
    say(on_status, queued_event(backend, 0, true));
    return Ticket{this, lane.key};
}

void Lanes::give_back(const std::string& key) noexcept {
    const std::lock_guard lock{mutex_};
    const auto found = lanes_.find(key);
    if (found == lanes_.end()) {
        return;
    }
    LaneState& state = *found->second;
    if (state.running > 0) {
        --state.running;
    }
    dispatch(state);
    changed_.notify_all();
}

LaneLoad Lanes::load(std::string_view key) const {
    const std::lock_guard lock{mutex_};
    const auto found = lanes_.find(key);
    if (found == lanes_.end()) {
        return {};
    }
    return LaneLoad{.running = found->second->running, .waiting = found->second->waiting};
}

bool Lanes::full(const Lane& lane) const {
    const std::lock_guard lock{mutex_};
    const auto found = lanes_.find(lane.key);
    if (found == lanes_.end()) {
        return false;
    }
    const LaneState& state = *found->second;
    const bool runs_now = state.running < width(lane) && state.waiting == 0 && !state.closed;
    return !runs_now && state.waiting >= options_.queue_limit;
}

bool Lanes::run_if_idle(std::string_view key, const std::function<void()>& free) {
    {
        const std::lock_guard lock{mutex_};
        auto [entry, created] = lanes_.try_emplace(std::string{key}, nullptr);
        if (created) {
            entry->second = std::make_unique<LaneState>();
        }
        LaneState& state = *entry->second;
        if (state.running > 0 || state.waiting > 0 || state.closed) {
            return false;
        }
        state.closed = true;
    }
    try {
        free();
    } catch (...) {
        // Freeing is best effort: the lane opens again either way.
    }
    const std::lock_guard lock{mutex_};
    LaneState& state = *lanes_.find(key)->second;
    state.closed = false;
    dispatch(state);
    changed_.notify_all();
    return true;
}

}  // namespace apogee::harness
