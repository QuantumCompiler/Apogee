#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "events/bus.h"
#include "httpserver/caller.h"
#include "logger/session.h"

/// Server-owned conversations.
///
/// Every cloud provider Apogee serves is stateless, so a client that wants a
/// conversation either re-sends the whole history on every request or asks the
/// server to keep it. This is the second option: the server holds the
/// transcript, the client sends only its new message, and the server
/// compacts the history before it overflows the model's window.
///
/// **A served session IS a chat session.** The store holds `logger::Session`
/// objects and persists each one through `logger::save` after every completed
/// turn -- the same file, in the same place, as `apogee chat` writes. So a
/// remote client's conversation is resumable from the terminal with
/// `apogee chat --resume <id>`, and nothing about it is a second format.
///
/// Eviction is **from memory only**. An idle session leaves the live set after
/// its TTL so a long-running server does not accumulate every conversation it
/// ever held; the transcript on disk is the user's and stays. A client that
/// sends an evicted id gets a typed 404 and knows to start again.
namespace apogee::httpserver {

struct SessionSummary {
    std::string id;
    std::string backend;
    int turns = 0;
    std::chrono::system_clock::time_point last_active;
    /// Who minted it (59f): `app:<name>`, `device:<name>`, or empty for an
    /// anonymous caller.
    std::string owner{};
    /// Whose it is (63a): a member's id, `owner`, or empty for an anonymous
    /// caller's.
    std::string person{};
};

class SessionStore {
public:
    using Clock = std::function<std::chrono::system_clock::time_point()>;

    /// `clock` is injected so a test can age sessions without sleeping. The
    /// default reads the system clock. `bus` receives `session.created` and
    /// `session.evicted`; null means the process-wide bus.
    explicit SessionStore(Clock clock = {}, events::Bus* bus = nullptr);

    /// Mints a session bound to `backend`, persists it, and returns its id.
    /// The id is a chat id: `apogee chat --resume <id>` finds the file.
    /// `minter` is who asked (62e): `session.created` and the session's
    /// `session.evicted` carry it as `caller` -- a TTL eviction too, since no
    /// request causes that one.
    ///
    /// `kept` false (63a: a Limited guest's) mints a session that is never
    /// written, as `chat --private` is: not one byte of it lands under
    /// `sessions/`.
    [[nodiscard]] std::string create(const std::string& backend,
                                     const logger::InferenceParams& params, std::string owner = {},
                                     CallerView minter = {}, bool kept = true);

    /// Called with a session's id whenever it leaves memory -- deleted or
    /// evicted -- so the activity table lists live sessions alone (62e).
    /// Set before the first request.
    void on_ended(std::function<void(const std::string&)> ended) {
        ended_ = std::move(ended);
    }

    /// Who minted the live session `id` (59f), or empty -- anonymous, or no
    /// such session.
    [[nodiscard]] std::string owner(std::string_view id) const;

    /// Whose the live session `id` is (63a): its minter's person, or empty.
    [[nodiscard]] std::string person(std::string_view id) const;

    /// A copy of the live session, or nullopt when there is none by that id.
    [[nodiscard]] std::optional<logger::Session> get(std::string_view id) const;

    /// Stores `session` back after a completed turn and persists it. A
    /// session evicted while its turn was running is revived here: a session
    /// in use is, by definition, not idle.
    void commit(const logger::Session& session);

    /// Ends the live session. The transcript on disk is untouched. False when
    /// there was none.
    bool erase(std::string_view id);

    [[nodiscard]] std::vector<SessionSummary> list() const;

    /// Drops every session idle for longer than `ttl`. A zero or negative TTL
    /// disables eviction. Returns how many were dropped.
    std::size_t evict_idle(std::chrono::minutes ttl);

    [[nodiscard]] std::size_t size() const;

private:
    struct Live {
        logger::Session session;
        std::chrono::system_clock::time_point last_active;
    };

    Clock clock_;
    events::Bus* bus_;
    mutable std::mutex mutex_;
    std::map<std::string, Live, std::less<>> live_;
    /// Who minted each session, by id (59f): kept apart from `Live`, which
    /// a commit replaces whole.
    std::map<std::string, std::string, std::less<>> owners_;
    /// Who minted each live session, as its events say it (62e).
    std::map<std::string, CallerView, std::less<>> minters_;
    std::function<void(const std::string&)> ended_;

    /// `data` with the minter of `id` as `caller`, when there is one. Under
    /// the lock.
    void add_minter(nlohmann::json& data, std::string_view id) const;
};

/// `when` as an RFC 3339 UTC timestamp, `2026-09-13T10:04:11Z`.
[[nodiscard]] std::string format_utc(std::chrono::system_clock::time_point when);

}  // namespace apogee::httpserver
