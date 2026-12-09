#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "agentloop/reporter.h"
#include "agentloop/tool_selection.h"
#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "harness/harness.h"
#include "httpserver/http_types.h"
#include "httpserver/session.h"
#include "operations/retrieval.h"
#include "scope/meter.h"

/// The OpenAI-compatible inference plane, one handler per route.
///
/// Every chat request -- streamed or not, with tools or without -- runs the
/// same `agentloop::run` every other surface runs, behind a Reporter: a
/// `NullReporter` when the client wants one JSON object back, an
/// `SseReporter` when it wants frames. That is the whole design. There is no
/// second loop for HTTP, so a tool, a retriever, a reasoning filter or a
/// compaction rule reaches a remote client the day it reaches the terminal.
///
/// **Many sessions at once** (59c, superseding Milestone T's one turn at a
/// time). Every model call takes its backend's lane in the Harness `serve`
/// composes -- a local model's calls take turns on it, round robin by
/// session, cloud backends side by side -- so the plane holds no lock of its
/// own around a turn. A lock per session keeps one session's turns in
/// arrival order: a turn reads the session once it holds that lock (57n), so
/// a request that waited builds on the turn it waited behind. A stateless
/// request is its own caller and waits for nobody but its lane. A call turned
/// away at a lane's bound is `503 server_busy`.
namespace apogee::httpserver {

/// Which tools a request may use: its `tool_mode` field.
enum class ToolMode : std::uint8_t {
    /// Every tool the server was started with (`--tools`). The default.
    All,
    /// None -- the request goes straight to the model.
    None,
};

[[nodiscard]] std::optional<ToolMode> tool_mode_from_string(std::string_view name) noexcept;

/// A finish reason in the OpenAI vocabulary: `stop`, `length`, or
/// `content_filter`. A turn that ended with tool calls the loop could not run
/// (the iteration limit) still produced an answer, and a cancelled or otherwise
/// ended one has nothing better to say than `stop` -- the two words a client
/// acts on are `length` (cut short) and `content_filter`. `tool_calls` is
/// said by the handler alone, and only when an app's calls are handed back
/// (60c), never from a reason a provider reported.
[[nodiscard]] std::string_view openai_finish_reason(harness::FinishReason reason) noexcept;

/// Whether `type` is a vendor-CLI backend -- a personal subscription login
/// driven as a child process. **Serve refuses these by type**, even when the
/// provider was built: re-serving a subscription to remote REST clients is the
/// "third-party product routes subscription credentials" line the vendor-CLI
/// design notes draw, and likely hostile to the vendors' terms.
[[nodiscard]] bool is_vendor_cli(harness::BackendType type) noexcept;

class SseReporter;
class SnapshotHolder;
struct ServedSnapshot;

struct HandlerOptions {
    /// Backend keys a request may name. Computed by the serve command: the
    /// default (or `-m`) alone, or every constructed non-CLI backend under
    /// `--all-backends`.
    std::vector<std::string> served;

    /// The backend a request without a `model` lands on.
    std::string default_backend;

    /// Configured backends that failed to construct, with the reason, so a
    /// request naming one gets a 503 that says why rather than a 400 that
    /// says "not served".
    std::map<std::string, std::string> unavailable;

    /// Retrieval, fixed for the server's lifetime. Empty means none.
    std::string rag_collection;
    commands::RagSource rag_source = commands::RagSource::None;
    int rag_limit = 4;

    /// Server-wide `--retriever` / `--rerank`. A request's `?retriever=` /
    /// `?rerank=` query parameter overrides them for that turn, through the
    /// same resolver.
    std::string retriever;
    std::string rerank;

    std::chrono::minutes session_ttl{60};

    /// The permission gate's config half. No confirm function exists on a
    /// served request, so `ask` resolves to deny; `allow` in the config is
    /// the only way a destructive tool runs here.
    agent::PermissionChecker permission;

    /// Ranks the tools when there are many (26g): each request offers the
    /// ones its question needs, through a selection of its own. Null offers
    /// every tool.
    std::shared_ptr<const agentloop::ToolRanker> tool_ranker;

    /// A served backend the active suite pins a toolset on (27d): what a
    /// request on it is offered instead of every tool -- the registry
    /// narrowed to the pin, with a ranker of its own when it is still large.
    struct PinnedTools {
        std::shared_ptr<const agent::ToolRegistry> registry;
        std::shared_ptr<const agentloop::ToolRanker> ranker;
    };

    /// By backend key. Empty -- no suite, or none pinning a served backend --
    /// offers every request the whole registry, as before.
    std::map<std::string, PinnedTools, std::less<>> pinned_tools;
};

class Handler {
public:
    /// `tools` may be null: no tool is ever advertised, whatever a request's
    /// `tool_mode` says. Non-owning; both outlive the handler. A plane made
    /// this way serves one set for its life and never reloads.
    Handler(const harness::Harness& harness, HandlerOptions options,
            const agent::ToolRegistry* tools);

    /// A plane over a server's holder (62b): each request runs under the
    /// snapshot current at its start, and a reload serves the next one.
    /// Non-owning; the holder outlives the handler.
    explicit Handler(SnapshotHolder& holder);

    ~Handler();
    Handler(const Handler&) = delete;
    Handler& operator=(const Handler&) = delete;
    Handler(Handler&&) = delete;
    Handler& operator=(Handler&&) = delete;

    [[nodiscard]] HttpResponse chat_completions(const HttpRequest& request);
    [[nodiscard]] HttpResponse completions(const HttpRequest& request);
    [[nodiscard]] HttpResponse list_models(const HttpRequest& request);
    [[nodiscard]] HttpResponse model_status(const HttpRequest& request);
    [[nodiscard]] HttpResponse health(const HttpRequest& request);
    [[nodiscard]] HttpResponse list_sessions(const HttpRequest& request);
    [[nodiscard]] HttpResponse get_session(const HttpRequest& request, std::string_view id);
    [[nodiscard]] HttpResponse delete_session(const HttpRequest& request, std::string_view id);

    [[nodiscard]] SessionStore& sessions() noexcept {
        return sessions_;
    }

    /// The set a request starting now runs under (62b): its Harness, its
    /// options, its tools. The admin plane's knowledge, graph and dataset
    /// routes run their clerk on its Harness -- one set of providers per
    /// server -- and an async job holds it to its end, as a turn does.
    [[nodiscard]] std::shared_ptr<const ServedSnapshot> snapshot() const;

    /// The holder this plane reads.
    [[nodiscard]] SnapshotHolder& holder() noexcept {
        return *holder_;
    }

    /// Resolves a request's `model` to a served backend key, or throws the
    /// error the request should get. Public so the rule is testable on its
    /// own: unknown → 400 naming what is served; vendor CLI → 400 saying why;
    /// configured but unbuilt → 503 with the backend's own reason.
    [[nodiscard]] std::string resolve_served(std::string_view model) const;

    /// `resolve_served` against `snap`, the set a caller already holds
    /// (62b): what the admin plane's clerk routes resolve against, so the
    /// backend they name is one the Harness they run on serves.
    [[nodiscard]] std::string resolve_served(const ServedSnapshot& snap,
                                             std::string_view model) const;

    /// `resolve_served` for `caller` (59f): an app names only its scope's
    /// backends -- anything else, whether or not it exists, is `403
    /// scope_refused` naming the `apps scope` line -- and a request naming
    /// none lands on the default, or the first of its backends served when
    /// the default is outside it. Anyone else resolves as before.
    [[nodiscard]] std::string resolve_for(std::string_view model,
                                          const std::optional<secrets::DeviceView>& caller) const;

    /// Meters every request from now on (63c): what each person used goes to
    /// the ledger `meters` holds, and a member's metered calls are held to
    /// their allowance. Null (a plane made for a test, or before `serve`
    /// sets it) meters nothing, byte for byte as before. Set before serving.
    void set_meters(std::shared_ptr<const scope::MeterShared> meters);

    /// The config whose people's grants answer (63d, `secrets::grants_path`:
    /// a member's in `people/<id>/`, the owner's beside the config): a
    /// device's request -- a member's or the owner's -- has that person's
    /// `always` answers answer its asks. Empty (a test's plane, or before
    /// `serve` sets it) reads none. Set before serving.
    void set_grants_config(std::filesystem::path config_path);

    /// The meter a request by `caller` runs under, or null with none set:
    /// the person's (a member's `p_` id, `owner` for the owner's
    /// credentials, `anonymous` for none), held to a member's allowance.
    [[nodiscard]] std::shared_ptr<scope::PersonMeter> meter_for(
        const std::optional<secrets::DeviceView>& caller, const ServedSnapshot& snap) const;

private:
    struct ChatCall;
    struct TurnPlan;
    struct TurnOutcome;

    [[nodiscard]] TurnPlan plan_turn(const ChatCall& call);
    [[nodiscard]] TurnOutcome run_turn(TurnPlan& plan, agentloop::Reporter& reporter,
                                       SseReporter* sse,
                                       const harness::CancellationToken& cancellation);
    void stream_turn(TurnPlan& plan, const WriteFn& write);

    [[nodiscard]] std::string resolve_for(const ServedSnapshot& snap, std::string_view model,
                                          const std::optional<secrets::DeviceView>& caller) const;
    /// The checker a turn's tool calls ask: the holder's current one at each
    /// call (62b), so a reload's levels and hosts reach a turn mid-way.
    [[nodiscard]] agent::PermissionChecker live_permission(const ServedSnapshot& snap) const;

    /// Set when the plane was made over a harness of the caller's.
    std::unique_ptr<SnapshotHolder> owned_holder_;
    SnapshotHolder* holder_;
    /// The lock one session's turns take, by its id (59c): held weakly, so a
    /// lock goes with the last turn through it.
    [[nodiscard]] std::shared_ptr<std::mutex> session_lock(const std::string& id);

    /// `running` and `waiting` on a model status entry, from its lane.
    void add_lane_load(const ServedSnapshot& snap, nlohmann::json& entry,
                       const std::string& backend) const;

    std::shared_ptr<const scope::MeterShared> meters_;
    std::filesystem::path grants_config_;
    SessionStore sessions_;
    std::mutex session_locks_mutex_;
    std::map<std::string, std::weak_ptr<std::mutex>, std::less<>> session_locks_;

    /// A session's turn paused on an app's own calls (60c), by session id:
    /// the whole history so far -- the assistant message and the server's
    /// results -- kept in memory and never persisted until the turn
    /// completes. The next request on the session must answer every pending
    /// call first. A session that ends drops its paused turn with it.
    [[nodiscard]] std::optional<std::vector<harness::ChatMessage>> take_paused(
        const std::string& id);
    void pause(const std::string& id, std::vector<harness::ChatMessage> history);
    /// The pending call ids a paused session waits on; empty when it waits
    /// on none.
    [[nodiscard]] std::vector<std::string> waiting_on(const std::string& id);

    std::mutex paused_mutex_;
    std::map<std::string, std::vector<harness::ChatMessage>, std::less<>> paused_;
};

}  // namespace apogee::httpserver
