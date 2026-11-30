#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/provider.h"
#include "contracts/types.h"

/// A server's model calls, scheduled (59c): a lane per loaded model, a
/// bounded line, a fair turn order.
///
/// **Only `serve` composes lanes.** A Harness with none set runs every call
/// as it always has -- `chat`, `execute`, `complete`, the shell and the Mac
/// app over pipes have one session and nothing to wait for, so they hold no
/// lane, queue nothing and say nothing new.
///
/// **A lane is held for one model call**: never across a tool call, a
/// permission wait or a member call. A session waiting on its person's answer
/// holds no model, and a turn that consults a member on its own base cannot
/// wait on itself. A thread already holding a lane passes straight through a
/// second call on it, so a call made inside a call never waits on its own
/// place.
///
/// **Fair by caller.** Each lane keeps a line per caller -- a served session,
/// a stateless request, a network session's child, a served task -- and
/// serves them round robin, so a five-call turn never holds back another
/// session's one call until it ends. A waiting call is told its place
/// (`StatusEvent::Type::Queued`), again whenever it moves, and once more,
/// with place 0, when it runs; it is never told who else is in line.
namespace apogee::harness {

/// Who the model calls made on this thread are for (59c), and where a call
/// that has to wait says so when its own request carries no status sink.
/// Scoped: the caller before it is restored when it ends. With none set, a
/// call is its own thread's.
class CallerScope {
public:
    explicit CallerScope(std::string caller, StatusSink on_status = {});
    ~CallerScope();

    CallerScope(const CallerScope&) = delete;
    CallerScope& operator=(const CallerScope&) = delete;
    CallerScope(CallerScope&&) = delete;
    CallerScope& operator=(CallerScope&&) = delete;

private:
    std::string previous_caller_;
    StatusSink previous_sink_;
    bool had_previous_ = false;
};

/// The caller this thread's calls are made for: the innermost scope's, else
/// a name of this thread's own.
[[nodiscard]] std::string current_caller();

/// The status sink the innermost scope named, or an empty one.
[[nodiscard]] const StatusSink& current_status_sink();

struct LanesOptions {
    /// The most calls that may wait on one lane (`serve --queue-limit`); the
    /// next is turned away busy.
    std::size_t queue_limit = 16;
    /// How many calls a cloud lane runs at once (`serve --cloud-parallel`).
    std::size_t cloud_width = 4;
};

/// What a lane holds now, for `GET /v1/model/status`.
struct LaneLoad {
    std::size_t running = 0;
    std::size_t waiting = 0;
};

class Lanes {
public:
    explicit Lanes(LanesOptions options = {});
    ~Lanes();

    Lanes(const Lanes&) = delete;
    Lanes& operator=(const Lanes&) = delete;
    Lanes(Lanes&&) = delete;
    Lanes& operator=(Lanes&&) = delete;

    /// A place on a lane, given back when it ends -- whatever the call did,
    /// so a call that fails frees its lane for the next (57c).
    class Ticket {
    public:
        Ticket() = default;
        ~Ticket();
        Ticket(Ticket&& other) noexcept;
        Ticket& operator=(Ticket&& other) noexcept;
        Ticket(const Ticket&) = delete;
        Ticket& operator=(const Ticket&) = delete;

        /// Whether it holds a place (a call nested in one holds none).
        [[nodiscard]] bool held() const noexcept {
            return lanes_ != nullptr;
        }

    private:
        friend class Lanes;

        Ticket(Lanes* lanes, std::string key) : lanes_{lanes}, key_{std::move(key)} {}

        void release() noexcept;

        Lanes* lanes_ = nullptr;
        std::string key_;
    };

    /// Takes a place on `lane` for a call to `backend` made for `caller`:
    /// at once when the lane has room and nobody waits, else in line, told
    /// through `on_status` as its place moves. Throws ServerBusyError when
    /// the line is at its bound, and CancelledError when `cancellation`
    /// fires while it waits -- leaving the line, the calls behind it moving
    /// up.
    [[nodiscard]] Ticket acquire(const Lane& lane, std::string_view backend,
                                 std::string_view caller, const StatusSink& on_status,
                                 const CancellationToken& cancellation);

    /// How many calls `key`'s lane runs and holds waiting now.
    [[nodiscard]] LaneLoad load(std::string_view key) const;

    /// Whether one more call on `lane` would be turned away now.
    [[nodiscard]] bool full(const Lane& lane) const;

    /// How many calls `lane` runs at once on this server.
    [[nodiscard]] std::size_t width(const Lane& lane) const noexcept;

    /// Runs `free` while `key`'s lane runs and holds nothing, no call
    /// starting on it meanwhile -- how the memory check frees an idle model
    /// (59c). False, `free` not run, when the lane is in use.
    bool run_if_idle(std::string_view key, const std::function<void()>& free);

    [[nodiscard]] const LanesOptions& options() const noexcept {
        return options_;
    }

private:
    struct Waiter;
    struct LaneState;

    void give_back(const std::string& key) noexcept;
    /// Grants waiting calls while `state` has room. Under the lock.
    void dispatch(LaneState& state);
    /// `waiter`'s place in line: the calls round robin serves before it.
    /// Under the lock.
    [[nodiscard]] static std::int64_t position_of(const LaneState& state, const Waiter& waiter);
    /// Takes `waiter` out of its line. Under the lock.
    static void leave(LaneState& state, Waiter& waiter);

    LanesOptions options_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, std::unique_ptr<LaneState>, std::less<>> lanes_;
};

}  // namespace apogee::harness
