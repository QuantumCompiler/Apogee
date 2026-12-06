#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "httpserver/caller.h"

/// What a running `serve` is doing, and for whom (62e): one row per
/// credential, held in memory for the server's run.
///
/// **Keyed by credential.** A row is a paired device (`device:<name>`), a
/// paired app (`app:<name>`), the admin token (`admin`, one row: the token
/// is one per install) or an anonymous caller, one row per peer address
/// (`anonymous:<address>`). The key is what 59a's and 59f's gates resolved
/// the bearer to before the table sees the request; the table never holds a
/// token, a hash or a pairing code.
///
/// **Metadata, never contents -- by construction.** Every type here holds
/// names (credentials, backends, routes, tools), ids, times, addresses and
/// counts. None has a field for a message, a prompt, an answer, a retrieved
/// passage, a session's title or its person's name for it, a tool's
/// arguments, or a question's target or text, so no surface built on it can
/// show one.
///
/// **Fed directly, never from the bus**: the mux opens an `ActivityEntry` for
/// each routed request and the handlers report to it, because the bus's
/// delivery is advisory and may drop (`events/bus.h`). Thread-safe behind
/// one mutex, with an injected clock so a test ages it without sleeping.
///
/// **Bounded.** In-flight entries end with their request; counts are fixed
/// per backend and per tool name; a row's sessions are the live ones; and
/// anonymous rows are capped, the oldest idle one folded into one
/// `anonymous (others)` row past the cap, its counts kept.
namespace apogee::httpserver {

/// A turn's tokens: the backend's reported numbers, or the handler's
/// estimate, said as such.
struct TurnTokens {
    std::int64_t prompt_tokens = 0;
    std::int64_t completion_tokens = 0;
    bool estimated = false;
};

struct ActivityOptions {
    using Clock = std::function<std::chrono::system_clock::time_point()>;
    /// Null reads the system clock.
    Clock clock{};
    /// A row is connected while it holds an open request, or finished one
    /// within this window.
    std::chrono::seconds window{std::chrono::minutes{5}};
    /// Anonymous rows kept before the oldest idle one is folded.
    std::size_t anonymous_cap = 256;
};

/// One request in flight, as the document says it.
struct InFlightView {
    std::string method{};
    /// The matched route pattern (`/v1/sessions/{id}`), never the raw path.
    std::string route{};
    std::string backend{};
    std::string session_id{};
    /// `running`, `queued`, `attached` or `waiting`.
    std::string state{};
    /// `queued`'s place in line (59c).
    std::optional<std::int64_t> place{};
    /// `waiting`'s question kind and tool name -- never its target or text.
    std::string question_kind{};
    std::string tool{};
    std::chrono::system_clock::time_point started{};
};

/// A backend's counts on one row.
struct BackendCountsView {
    std::string name{};
    std::int64_t requests = 0;
    std::int64_t prompt_tokens = 0;
    std::int64_t completion_tokens = 0;
    std::int64_t estimated_prompt_tokens = 0;
    std::int64_t estimated_completion_tokens = 0;
    std::optional<std::chrono::system_clock::time_point> last_used{};
};

/// Requests by outcome: `ok` (below 400), `refused` (4xx, a gate's
/// included), `failed` (5xx, or a stream that ended in an error frame),
/// `cancelled` (the client went away mid-turn).
struct OutcomeCounts {
    std::int64_t ok = 0;
    std::int64_t refused = 0;
    std::int64_t failed = 0;
    std::int64_t cancelled = 0;
};

struct ActivityRowView {
    std::string key{};
    std::string kind{};
    std::string name{};
    /// The addresses it called from, in first-seen order.
    std::vector<std::string> addresses{};
    bool connected = false;
    std::optional<std::chrono::system_clock::time_point> connected_since{};
    std::optional<std::chrono::system_clock::time_point> last_seen{};
    std::vector<InFlightView> in_flight{};
    /// The live sessions its credential minted or attached to, by id, with
    /// their backend.
    std::map<std::string, std::string> sessions{};
    OutcomeCounts requests{};
    std::vector<BackendCountsView> backends{};
    /// Tool names it ran, counted. Never their arguments.
    std::map<std::string, std::int64_t> tools{};
    /// How many anonymous addresses the `anonymous (others)` row holds.
    std::int64_t folded = 0;
};

struct ActivityDocument {
    /// When the table started: the server's start.
    std::chrono::system_clock::time_point since{};
    std::chrono::seconds window{};
    /// By key.
    std::vector<ActivityRowView> rows{};
};

class ActivityState;
class RequestAudit;

/// One routed request's entry, opened by `ActivityTable::begin`. It ends on
/// destruction -- so a streamed response that holds the handle in its body
/// ends it when the stream closes -- and is counted then, by its outcome.
/// Shared: the mux, the request a handler reads and a stream's body each
/// hold it.
class ActivityEntry {
public:
    ActivityEntry(std::shared_ptr<ActivityState> state, std::string key, std::uint64_t id,
                  CallerView caller);
    ~ActivityEntry();
    ActivityEntry(const ActivityEntry&) = delete;
    ActivityEntry& operator=(const ActivityEntry&) = delete;
    ActivityEntry(ActivityEntry&&) = delete;
    ActivityEntry& operator=(ActivityEntry&&) = delete;

    [[nodiscard]] const CallerView& caller() const noexcept {
        return caller_;
    }

    void backend(std::string_view name);
    void session(std::string_view id);
    void running();
    void queued(std::int64_t place);
    void attached();
    /// A question waits: its kind and the tool it is about, nothing else.
    void waiting(std::string_view kind, std::string_view tool);
    /// A turn finished on `backend` with `tokens`.
    void turn(std::string_view backend, const TurnTokens& tokens);
    /// One run of the tool `name`.
    void tool(std::string_view name);
    /// A session this request minted, noted against its caller.
    void session_minted(std::string_view id, std::string_view backend);
    /// The response's status; the outcome is decided from it at the end
    /// unless the stream failed or was cancelled meanwhile.
    void status(int code);
    void failed();
    void cancelled();

    /// The request's audit entry (62f): told what this entry is told, and
    /// let go of when this entry ends -- so a streamed request is recorded
    /// when its stream closes.
    void audit(std::shared_ptr<RequestAudit> request);
    [[nodiscard]] std::shared_ptr<RequestAudit> request_audit() const;

private:
    std::shared_ptr<ActivityState> state_;
    std::string key_;
    std::uint64_t id_;
    CallerView caller_;
    std::shared_ptr<RequestAudit> audit_;
};

class ActivityTable {
public:
    explicit ActivityTable(ActivityOptions options = {});
    ~ActivityTable();
    ActivityTable(const ActivityTable&) = delete;
    ActivityTable& operator=(const ActivityTable&) = delete;
    ActivityTable(ActivityTable&&) = delete;
    ActivityTable& operator=(ActivityTable&&) = delete;

    /// Opens an entry for a routed request from `caller`.
    [[nodiscard]] std::shared_ptr<ActivityEntry> begin(const CallerView& caller, std::string method,
                                                       std::string route);

    /// A read of the table itself, or of 62a's status: the caller is seen
    /// (its `last_seen` moves) and nothing is counted or listed in flight.
    void touch(const CallerView& caller);

    /// A session minted by `caller`, listed on its row while it is live.
    void note_session(const CallerView& caller, std::string_view id, std::string_view backend);

    /// The session `id` left memory.
    void end_session(std::string_view id);

    [[nodiscard]] ActivityDocument snapshot() const;

    [[nodiscard]] std::chrono::system_clock::time_point now() const;

private:
    std::shared_ptr<ActivityState> state_;
};

/// The `anonymous (others)` row's key.
inline constexpr std::string_view kAnonymousOthers = "anonymous (others)";

}  // namespace apogee::httpserver
