#include "httpserver/handler.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <random>
#include <set>
#include <sstream>
#include <utility>

#include "agentloop/content.h"
#include "agentloop/loop.h"
#include "agentloop/query_rewrite.h"
#include "agentloop/rag.h"
#include "agentloop/retriever.h"
#include "agentloop/structured.h"
#include "agentloop/thinking.h"
#include "contracts/errors.h"
#include "contracts/layout.h"
#include "contracts/utf8.h"
#include "events/bus.h"
#include "harness/lanes.h"
#include "harness/roles.h"
#include "httpserver/activity.h"
#include "httpserver/caller.h"
#include "httpserver/request_audit.h"
#include "httpserver/served.h"
#include "httpserver/sse_reporter.h"
#include "httpserver/sse_writer.h"
#include "logger/operational.h"
#include "operations/backend_names.h"
#include "operations/run_settings.h"
#include "scope/scope.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "tools/todo.h"
#include "tools/toolsets.h"

namespace apogee::httpserver {
namespace {

/// The sentinel a client sends as `session_id` to have one minted. A session
/// is asked for, never implied -- a request without one is stateless, which is
/// exactly what a stock OpenAI client expects.
constexpr std::string_view kNewSession = "new";
constexpr std::string_view kSessionHeader = "X-Apogee-Session-Id";
constexpr std::string_view kToolsHeader = "X-Apogee-Tools-Used";
constexpr std::string_view kBackendError = "backend_error";
constexpr int kNotFound = 404;
constexpr int kUnavailable = 503;
constexpr int kBadGateway = 502;
constexpr int kForbidden = 403;
/// An app asked for something outside its scope (59f).
constexpr std::string_view kScopeRefused = "scope_refused";
/// What a request's scope kept from it that the server would otherwise
/// have used: `rag:<collection>` (59f).
constexpr std::string_view kWithheldHeader = "Apogee-Scope-Withheld";

using Caller = std::optional<secrets::DeviceView>;

/// The caller's scope when it is held to one, else null: an app's (59f),
/// and since 63a a member's device's -- their access -- and a member's app's
/// within it, both composed by the gate (`bind_person`). The owner's devices
/// and an anonymous caller keep the whole plane.
[[nodiscard]] const secrets::AppScope* app_scope_of(const Caller& caller) {
    return caller.has_value() && caller->scope.has_value() ? &*caller->scope : nullptr;
}

/// Whether a record's person is a member's (63a): `p_…`, never `owner` or an
/// anonymous caller's empty.
[[nodiscard]] bool members_record(std::string_view person) {
    return person.starts_with(secrets::kPersonIdPrefix);
}

/// Who a session is recorded as minted by: the row's id (62h), so a rename
/// never orphans it.
[[nodiscard]] std::string owner_of(const Caller& caller) {
    if (!caller.has_value()) {
        return {};
    }
    return secrets::record_owner(*caller);
}

/// Whether `caller` may see a session `owner` minted for `person` (59f,
/// keyed by person since 63a): an app its own alone, an anonymous caller
/// only anonymous ones, a member's device what any of that member's
/// credentials started, and the owner's devices the owner's and anonymous
/// ones -- never a member's, whose turns are contents.
[[nodiscard]] bool may_see(const std::string& owner, const std::string& person,
                           const Caller& caller) {
    if (!caller.has_value()) {
        return owner.empty();
    }
    if (caller->is_app()) {
        return secrets::owns_record(owner, *caller);
    }
    if (!caller->person.empty()) {
        return person == caller->person;
    }
    return !members_record(person);
}

[[nodiscard]] HttpError session_not_found(std::string_view id) {
    return HttpError{.status = kNotFound,
                     .message = "session not found",
                     .type = std::string{kSessionNotFound},
                     .extra = nlohmann::json{{"session_id", std::string{id}}}};
}

[[nodiscard]] HttpError scope_error(const secrets::DeviceView& app, const std::string& what,
                                    const std::string& item) {
    if (!app.is_app()) {
        // A member's device (63a): held to their access, widened by the
        // owner with `people access`.
        return HttpError{.status = kForbidden,
                         .message = what + " is outside " + app.person_name +
                                    "'s access -- the owner grants it on the server: " +
                                    scope::access_line(app.person_name, item),
                         .type = std::string{kScopeRefused}};
    }
    return HttpError{.status = kForbidden,
                     .message = scope::scope_refused(what, app.name, item),
                     .type = std::string{kScopeRefused}};
}

// `HttpError`, `error_json` and `to_response` live in http_types.h: the
// admin plane borrows `resolve_served` and needs to catch what it throws.

[[nodiscard]] std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

[[nodiscard]] std::string fresh_id(std::string_view prefix) {
    static thread_local std::mt19937_64 engine{std::random_device{}()};
    std::ostringstream out;
    out << prefix << std::hex << std::setw(16) << std::setfill('0') << engine();
    return out.str();
}

[[nodiscard]] nlohmann::json parse_object(const std::string& body) {
    const nlohmann::json parsed = nlohmann::json::parse(body, nullptr, false);
    if (parsed.is_discarded()) {
        throw HttpError{.message = "the request body is not valid JSON"};
    }
    if (!parsed.is_object()) {
        throw HttpError{.message = "the request body must be a JSON object"};
    }
    return parsed;
}

[[nodiscard]] std::string optional_string(const nlohmann::json& in, const char* key) {
    const auto it = in.find(key);
    if (it == in.end() || it->is_null()) {
        return {};
    }
    if (!it->is_string()) {
        throw HttpError{.message = std::string{key} + " must be a string"};
    }
    return it->get<std::string>();
}

[[nodiscard]] bool optional_bool(const nlohmann::json& in, const char* key) {
    const auto it = in.find(key);
    if (it == in.end() || it->is_null()) {
        return false;
    }
    if (!it->is_boolean()) {
        throw HttpError{.message = std::string{key} + " must be true or false"};
    }
    return it->get<bool>();
}

[[nodiscard]] std::optional<double> optional_number(const nlohmann::json& in, const char* key) {
    const auto it = in.find(key);
    if (it == in.end() || it->is_null()) {
        return std::nullopt;
    }
    if (!it->is_number()) {
        throw HttpError{.message = std::string{key} + " must be a number"};
    }
    return it->get<double>();
}

[[nodiscard]] std::optional<std::int64_t> optional_integer(const nlohmann::json& in,
                                                           const char* key) {
    const auto it = in.find(key);
    if (it == in.end() || it->is_null()) {
        return std::nullopt;
    }
    if (!it->is_number_integer()) {
        throw HttpError{.message = std::string{key} + " must be an integer"};
    }
    return it->get<std::int64_t>();
}

[[nodiscard]] std::string join(const std::vector<std::string>& items, std::string_view separator) {
    std::string out;
    for (const std::string& item : items) {
        out += out.empty() ? "" : std::string{separator};
        out += item;
    }
    return out;
}

[[nodiscard]] std::string last_user_text(const std::vector<harness::ChatMessage>& messages) {
    for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
        if (it->role == harness::Role::User) {
            return it->content.plain_text();
        }
    }
    return {};
}

/// The `system` shorthand: prepended as a system message, or merged in front
/// of an existing leading one. Equivalent to sending it as `messages[0]`.
void apply_system_shorthand(std::vector<harness::ChatMessage>& messages,
                            const std::string& system) {
    if (system.empty()) {
        return;
    }
    if (!messages.empty() && messages.front().role == harness::Role::System) {
        messages.front().content =
            harness::MessageContent{system + "\n\n" + messages.front().content.plain_text()};
        return;
    }
    messages.insert(messages.begin(), harness::ChatMessage::system(system));
}

/// A completion's tokens for the activity table (62e): reported, else
/// estimated from the prompt and the text.
[[nodiscard]] TurnTokens completion_tokens(const harness::Usage& usage, std::string_view prompt,
                                           std::string_view text) {
    if (usage.reported()) {
        return TurnTokens{.prompt_tokens = usage.prompt_tokens,
                          .completion_tokens = usage.completion_tokens};
    }
    return TurnTokens{.prompt_tokens = agentloop::estimate_tokens(prompt).tokens,
                      .completion_tokens = agentloop::estimate_tokens(text).tokens,
                      .estimated = true};
}

/// A stream that ended in an error frame, or with its client gone (62e).
void ended(const std::shared_ptr<ActivityEntry>& activity, bool cancelled) {
    if (activity == nullptr) {
        return;
    }
    if (cancelled) {
        activity->cancelled();
    } else {
        activity->failed();
    }
}

[[nodiscard]] nlohmann::json usage_json(const harness::Usage& usage) {
    return nlohmann::json{{"prompt_tokens", usage.prompt_tokens},
                          {"completion_tokens", usage.completion_tokens},
                          {"total_tokens", usage.total_tokens()}};
}

[[nodiscard]] harness::StatusEvent simple_event(harness::StatusEvent::Type type,
                                                harness::StatusEvent::Phase phase,
                                                std::string name = {}) {
    harness::StatusEvent event;
    event.type = type;
    event.phase = phase;
    event.name = std::move(name);
    return event;
}

}  // namespace

std::optional<ToolMode> tool_mode_from_string(std::string_view name) noexcept {
    if (name.empty() || name == "all") {
        return ToolMode::All;
    }
    if (name == "none") {
        return ToolMode::None;
    }
    return std::nullopt;
}

std::string_view openai_finish_reason(harness::FinishReason reason) noexcept {
    switch (reason) {
        case harness::FinishReason::Length:
            return "length";
        case harness::FinishReason::ContentFilter:
            return "content_filter";
        case harness::FinishReason::Stop:
        case harness::FinishReason::ToolCalls:
        case harness::FinishReason::Cancelled:
        case harness::FinishReason::Other:
            return "stop";
    }
    return "stop";
}

bool is_vendor_cli(harness::BackendType type) noexcept {
    // The one predicate lives in the harness, shared with `analyze`; this
    // name stays so the handler's callers and tests read unchanged.
    return harness::is_vendor_cli(type);
}

// ---------------------------------------------------------------------------
// The shapes a chat turn moves through
// ---------------------------------------------------------------------------

/// A chat request, parsed and validated.
struct Handler::ChatCall {
    std::string model;
    std::vector<harness::ChatMessage> messages;
    bool stream = false;
    std::optional<double> temperature;
    std::optional<std::int64_t> max_tokens;
    std::string system;
    ToolMode tool_mode = ToolMode::All;
    bool events = false;
    std::string session_id;
    /// From the query string; empty defers to the server-wide setting.
    std::string retriever;
    std::string rerank;
    /// Who asked (59f).
    Caller caller;
    /// The socket's peer, for the events' `caller` (62e).
    std::string address;
    /// The activity table's entry for this request (62e), or null.
    std::shared_ptr<ActivityEntry> activity;
    /// The audit's entry for this request (62f), or null.
    std::shared_ptr<RequestAudit> audit;
    /// `response_format`'s schema as its author wrote it (59h); empty for
    /// prose -- no `response_format`, or `text`.
    std::string response_schema;
    /// The app's own tools (60c), from `tools`: handed back, never run.
    /// Empty when the request sent none, or `tool_choice: "none"`.
    std::vector<agent::Tool> client_tools;
    /// `tool_mode` was given, not defaulted.
    bool tool_mode_given = false;
    /// `parallel_tool_calls: false`: one client call handed back a step.
    bool one_call = false;
};

/// Everything one turn needs, decided before any model is called.
struct Handler::TurnPlan {
    /// The set this turn runs under (62b), copied at its start and held to
    /// its end: a reload meanwhile serves the next request.
    std::shared_ptr<const ServedSnapshot> served;
    std::string backend;
    std::vector<harness::ChatMessage> incoming;
    std::optional<logger::Session> session;
    std::string retriever;
    std::string rerank;
    /// Whether SOMEONE asked for a retriever explicitly -- the query
    /// parameter or the server flag -- so an impossible ask is an error
    /// rather than a fallback.
    bool explicit_retriever = false;
    bool stream = false;
    bool events = false;
    ToolMode tool_mode = ToolMode::All;
    std::optional<double> temperature;
    std::optional<std::int64_t> max_tokens;
    StreamIdentity identity;
    /// Who asked (59f), and what the server would have used that its scope
    /// keeps from it (`rag:<collection>`).
    Caller caller;
    /// The socket's peer, and the request's activity entry (62e): what the
    /// turn reports its backend, session, tokens and tools to. Held by a
    /// streamed body, so the entry ends when the stream does.
    std::string address;
    std::shared_ptr<ActivityEntry> activity;
    /// The audit's entry (62f): what the permission gate's decisions on
    /// this turn are recorded beneath.
    std::shared_ptr<RequestAudit> audit;
    std::vector<std::string> withheld;
    /// The schema the answer is held to (59h); empty for prose.
    std::string response_schema;
    /// The app's own tools (60c), and `parallel_tool_calls: false`.
    std::vector<agent::Tool> client_tools;
    bool one_call = false;
};

struct Handler::TurnOutcome {
    std::string answer;
    std::vector<std::string> tools_used;
    harness::Usage usage;
    harness::FinishReason finish_reason = harness::FinishReason::Stop;
    bool hit_iteration_limit = false;
    std::string session_id;
    /// A turn held to a schema (59h): its verdict. `answer` is then the
    /// conforming JSON, compact.
    std::optional<agentloop::StructuredResult> structured;
    /// The app's calls handed back (60c): the turn waits on its `tool`
    /// messages, and the response says `finish_reason: "tool_calls"`.
    std::vector<harness::ToolCall> pending_calls;
};

std::shared_ptr<std::mutex> Handler::session_lock(const std::string& id) {
    const std::lock_guard lock{session_locks_mutex_};
    std::erase_if(session_locks_, [](const auto& entry) { return entry.second.expired(); });
    std::weak_ptr<std::mutex>& slot = session_locks_[id];
    std::shared_ptr<std::mutex> held = slot.lock();
    if (held == nullptr) {
        held = std::make_shared<std::mutex>();
        slot = held;
    }
    return held;
}

namespace {

/// A set held by no one: the harness and the registry belong to the caller,
/// who keeps them alive for the handler's life.
std::shared_ptr<const ServedSnapshot> borrowed_snapshot(const harness::Harness& harness,
                                                        HandlerOptions options,
                                                        const agent::ToolRegistry* tools) {
    auto snapshot = std::make_shared<ServedSnapshot>();
    snapshot->file = harness.config();
    snapshot->engine = std::shared_ptr<const harness::Harness>{std::shared_ptr<void>{}, &harness};
    snapshot->options = std::move(options);
    if (tools != nullptr) {
        snapshot->tools =
            std::shared_ptr<const agent::ToolRegistry>{std::shared_ptr<void>{}, tools};
    }
    return snapshot;
}

}  // namespace

Handler::Handler(const harness::Harness& harness, HandlerOptions options,
                 const agent::ToolRegistry* tools)
    : owned_holder_{
          std::make_unique<SnapshotHolder>(borrowed_snapshot(harness, std::move(options), tools))},
      holder_{owned_holder_.get()} {}

Handler::Handler(SnapshotHolder& holder) : holder_{&holder} {}

Handler::~Handler() = default;

std::shared_ptr<const ServedSnapshot> Handler::snapshot() const {
    return holder_->current();
}

agent::PermissionChecker Handler::live_permission(const ServedSnapshot& snap) const {
    if (!snap.options.permission) {
        return {};
    }
    // Read at each tool call (62b): a level tightened or a host removed by a
    // reload applies to the next call of a turn already running.
    return
        [holder = holder_, started = snap.options.permission](const agent::GateRequest& request) {
            const std::shared_ptr<const ServedSnapshot> now = holder->current();
            const agent::PermissionChecker& checker =
                now != nullptr && now->options.permission ? now->options.permission : started;
            return checker(request);
        };
}

std::string Handler::resolve_served(std::string_view model) const {
    const std::shared_ptr<const ServedSnapshot> held = holder_->current();
    return resolve_served(*held, model);
}

std::string Handler::resolve_for(std::string_view model, const Caller& caller) const {
    const std::shared_ptr<const ServedSnapshot> held = holder_->current();
    return resolve_for(*held, model, caller);
}

void Handler::set_grants_config(std::filesystem::path config_path) {
    grants_config_ = std::move(config_path);
}

void Handler::set_meters(std::shared_ptr<const scope::MeterShared> meters) {
    meters_ = std::move(meters);
}

std::shared_ptr<scope::PersonMeter> Handler::meter_for(const Caller& caller,
                                                       const ServedSnapshot& snap) const {
    if (meters_ == nullptr || meters_->ledger == nullptr) {
        return nullptr;
    }
    scope::MeterCaller who;
    if (!caller.has_value()) {
        who.person = std::string{usage::kAnonymousPerson};
        who.credential_kind = std::string{kCallerAnonymous};
    } else {
        who.person =
            members_record(caller->person) ? caller->person : std::string{usage::kOwnerPerson};
        who.person_name = caller->person_name;
        who.credential = caller->name;
        who.credential_kind =
            caller->is_app() ? std::string{kCallerApp} : std::string{kCallerDevice};
        if (members_record(caller->person)) {
            who.allowance = caller->allowance;
            // The local models still theirs, for a refusal's last words.
            for (const std::string& backend :
                 caller->scope.value_or(secrets::AppScope{}).backends) {
                if (!snap.engine->generation_is_metered(backend)) {
                    who.local_backends.push_back(backend);
                }
            }
        }
    }
    return std::make_shared<scope::PersonMeter>(meters_, std::move(who),
                                                scope::prices_of(snap.engine->config()));
}

// ---------------------------------------------------------------------------
// Backend resolution
// ---------------------------------------------------------------------------

std::string Handler::resolve_served(const ServedSnapshot& snap, std::string_view model) const {
    const harness::Config& config = snap.engine->config();
    const auto served_suffix = [&snap]() {
        return snap.options.served.empty() ? std::string{}
                                           : " (serving: " + join(snap.options.served, ", ") + ")";
    };

    std::string key;
    if (model.empty()) {
        key = snap.options.default_backend;
        if (key.empty()) {
            throw HttpError{.message =
                                "no model named and no default configured -- pass "
                                "\"model\", or set models.default" +
                                served_suffix()};
        }
    } else {
        key = commands::configured_backend_key(config, model);
        if (key.empty()) {
            throw HttpError{.message =
                                "no backend named '" + std::string{model} + "'" + served_suffix()};
        }
    }

    if (const harness::BackendConfig* entry = config.find_backend(key);
        entry != nullptr && httpserver::is_vendor_cli(entry->type)) {
        throw HttpError{.message = "backend '" + key +
                                   "' runs through a vendor CLI on a personal subscription "
                                   "and is not served over HTTP; serve dispatches to "
                                   "API-billing and local backends only" +
                                   served_suffix()};
    }

    const bool served = std::ranges::find(snap.options.served, key) != snap.options.served.end();
    if (!served) {
        if (const auto reason = snap.options.unavailable.find(key);
            reason != snap.options.unavailable.end()) {
            throw HttpError{.status = kUnavailable,
                            .message = "backend '" + key + "' is configured but unavailable -- " +
                                       reason->second,
                            .type = std::string{kBackendUnavailable}};
        }
        throw HttpError{.message = "backend '" + key + "' is not served" + served_suffix()};
    }
    return key;
}

std::string Handler::resolve_for(const ServedSnapshot& snap, std::string_view model,
                                 const Caller& caller) const {
    const secrets::AppScope* scope = app_scope_of(caller);
    if (scope == nullptr) {
        return resolve_served(snap, model);
    }
    if (model.empty()) {
        if (scope::has_backend(*scope, snap.options.default_backend)) {
            return resolve_served(snap, model);
        }
        // The default re-pointed, as `narrow_config` re-points it.
        for (const std::string& backend : scope->backends) {
            if (std::ranges::find(snap.options.served, backend) != snap.options.served.end()) {
                return resolve_served(snap, backend);
            }
        }
        throw HttpError{.status = kForbidden,
                        .message = "none of app '" + caller->name +
                                   "''s backends is served here -- name one with \"model\"",
                        .type = std::string{kScopeRefused}};
    }
    const std::string key = commands::configured_backend_key(snap.engine->config(), model);
    if (key.empty() || !scope::has_backend(*scope, key)) {
        // A member's device naming a metered backend outside their grant
        // (63c): the line that grants one is --cloud with a limit, never
        // --allow, so that is the line named.
        if (!caller->is_app() && members_record(caller->person) && !key.empty() &&
            snap.engine->generation_is_metered(key)) {
            throw HttpError{.status = kForbidden,
                            .message = "backend '" + std::string{model} + "' is outside " +
                                       caller->person_name +
                                       "'s access -- the owner grants a metered backend on the "
                                       "server, with a limit: " +
                                       scope::cloud_line(caller->person_name, key),
                            .type = std::string{kScopeRefused}};
        }
        // The same words whether or not it exists: a refusal tells an app
        // nothing about what else the server holds.
        throw scope_error(*caller, "backend '" + std::string{model} + "'",
                          "backend:" + std::string{model});
    }
    return resolve_served(snap, key);
}

// ---------------------------------------------------------------------------
// POST /v1/chat/completions
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] std::vector<harness::ChatMessage> parse_messages(const nlohmann::json& body) {
    const auto messages = body.find("messages");
    if (messages == body.end() || !messages->is_array() || messages->empty()) {
        throw HttpError{.message = "messages is required and must be a non-empty array"};
    }
    try {
        return messages->get<std::vector<harness::ChatMessage>>();
    } catch (const harness::InvalidRequestError& e) {
        throw HttpError{.message = e.what()};
    } catch (const nlohmann::json::exception& e) {
        throw HttpError{.message = std::string{"messages: "} + e.what()};
    }
}

/// `response_format` read (59h): honored for `json_schema` and
/// `json_object`, a no-op for `text`, and anything else a 400 that says
/// why -- never ignored. The schema's text is read from the body as written,
/// so its order rides the request (26f).
[[nodiscard]] std::string response_format_schema(const std::string& body_text) {
    const nlohmann::ordered_json body = nlohmann::ordered_json::parse(body_text, nullptr, false);
    const auto format = body.find("response_format");
    if (format == body.end() || format->is_null()) {
        return {};
    }
    constexpr std::string_view kAccepted = "(accepted: text, json_object, json_schema)";
    if (!format->is_object() || !format->contains("type") || !format->at("type").is_string()) {
        throw HttpError{.message = "response_format must be an object with a type " +
                                   std::string{kAccepted}};
    }
    const std::string type = format->at("type").get<std::string>();
    std::string text;
    if (type == "text") {
        return {};
    }
    if (type == "json_object") {
        text = R"({"type":"object"})";
    } else if (type == "json_schema") {
        // `name`, `description` and `strict` are accepted; `strict` is moot,
        // since every answer is checked, and is not passed on.
        const auto wrapper = format->find("json_schema");
        if (wrapper == format->end() || !wrapper->is_object() || !wrapper->contains("schema")) {
            throw HttpError{.message =
                                "response_format json_schema needs json_schema.schema: the JSON "
                                "Schema the answer must satisfy"};
        }
        text = wrapper->at("schema").dump(-1, ' ', false,
                                          nlohmann::ordered_json::error_handler_t::replace);
    } else {
        throw HttpError{.message = "response_format: unknown type '" + harness::valid_utf8(type) +
                                   "' " + std::string{kAccepted}};
    }
    agentloop::RequestSchema parsed = agentloop::parse_request_schema(text);
    if (!parsed.refusal.empty()) {
        throw HttpError{.message = "response_format: " + parsed.refusal};
    }
    return std::move(parsed.text);
}

/// The 502 for an answer that did not conform after its correction (59h),
/// as the knowledge clerk's empty record is one: what the validator said,
/// and the raw answer, so a client can see what came back.
[[nodiscard]] HttpError not_conforming(const agentloop::StructuredResult& structured) {
    std::string why;
    for (std::size_t i = 0; i < structured.errors.size() && i < 3; ++i) {
        why += (i == 0 ? "" : "; ") + structured.errors[i];
    }
    return HttpError{.status = kBadGateway,
                     .message = "the answer does not conform to response_format's schema after " +
                                std::to_string(structured.attempts) + " attempts: " + why,
                     .type = std::string{kBackendError},
                     .extra = nlohmann::json{{"apogee_errors", structured.errors},
                                             {"apogee_raw", structured.answer}}};
}

/// The server's own tools a request on `backend` is offered, before
/// `tool_mode`: the suite's pin on it, else every tool, narrowed to an app's
/// scope (59f) -- with the ranker that goes with them.
struct ServerOffer {
    const agent::ToolRegistry* registry = nullptr;
    std::shared_ptr<const agentloop::ToolRanker> ranker;
    std::unique_ptr<agent::ToolRegistry> narrowed;
};

[[nodiscard]] ServerOffer server_offer(const HandlerOptions& options,
                                       const agent::ToolRegistry* tools, const std::string& backend,
                                       const secrets::AppScope* scope) {
    ServerOffer out;
    out.registry = tools;
    out.ranker = options.tool_ranker;
    if (const auto pinned = options.pinned_tools.find(backend);
        tools != nullptr && pinned != options.pinned_tools.end()) {
        out.registry = pinned->second.registry.get();
        out.ranker = pinned->second.ranker;
    }
    // An app is offered its scope's classes alone (59f): the registry
    // narrowed, a tool outside never registered, and a granted class a
    // standing grant the config's deny still beats.
    if (scope != nullptr && out.registry != nullptr) {
        out.narrowed =
            std::make_unique<agent::ToolRegistry>(scope::narrow_tools(*out.registry, *scope));
        out.registry = out.narrowed.get();
        // The server's ranker ranks the whole registry; the narrowed one is
        // offered whole.
        out.ranker = nullptr;
    }
    return out;
}

/// What OpenAI's function calling asks that this door reads (60c), parsed:
/// the app's tools, and whether a step hands back one call or all.
struct ClientTools {
    std::vector<agent::Tool> tools;
    bool one_call = false;
};

/// `tools`, `tool_choice` and `parallel_tool_calls` read (60c), and the
/// legacy `functions` and `function_call` refused: what this door cannot
/// honor is a 400 that says why, never ignored. `origin` names the app, or
/// is empty on the open plane.
[[nodiscard]] ClientTools parse_client_tools(const nlohmann::json& body,
                                             const std::string& origin) {
    for (const char* legacy : {"functions", "function_call"}) {
        if (const auto found = body.find(legacy); found != body.end() && !found->is_null()) {
            throw HttpError{.message = std::string{legacy} +
                                       " is the legacy form of function calling, which this "
                                       "server does not take: send tools, each {\"type\": "
                                       "\"function\", \"function\": {...}}"};
        }
    }
    ClientTools out;
    bool offered = true;
    if (const auto choice = body.find("tool_choice"); choice != body.end() && !choice->is_null()) {
        constexpr std::string_view kAccepted = "(accepted: auto, none)";
        if (choice->is_string() && choice->get<std::string>() == "none") {
            offered = false;
        } else if (choice->is_string() && choice->get<std::string>() == "auto") {
            // The default.
        } else if (choice->is_string() && choice->get<std::string>() == "required") {
            throw HttpError{.message =
                                "tool_choice: 'required' is not honored here -- no backend "
                                "this server drives can be held to a tool call " +
                                std::string{kAccepted}};
        } else if (choice->is_object()) {
            throw HttpError{.message =
                                "tool_choice: naming a function is not honored here -- no "
                                "backend this server drives can be held to one " +
                                std::string{kAccepted}};
        } else {
            throw HttpError{
                .message = "tool_choice: unknown value " +
                           choice->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) +
                           " " + std::string{kAccepted}};
        }
    }
    if (const auto parallel = body.find("parallel_tool_calls");
        parallel != body.end() && !parallel->is_null()) {
        if (!parallel->is_boolean()) {
            throw HttpError{.message = "parallel_tool_calls must be true or false"};
        }
        out.one_call = !parallel->get<bool>();
    }
    const auto tools = body.find("tools");
    if (tools == body.end() || tools->is_null()) {
        return out;
    }
    if (!tools->is_array()) {
        throw HttpError{.message = "tools must be an array of {\"type\": \"function\", ...}"};
    }
    if (tools->size() > agent::kMostClientTools) {
        throw HttpError{.message = "tools holds " + std::to_string(tools->size()) +
                                   " tools; a request may offer at most " +
                                   std::to_string(agent::kMostClientTools)};
    }
    std::set<std::string, std::less<>> names;
    std::size_t index = 0;
    for (const nlohmann::json& entry : *tools) {
        const std::string at = "tools[" + std::to_string(index++) + "]";
        if (!entry.is_object() || !entry.contains("type") || !entry["type"].is_string() ||
            entry["type"].get<std::string>() != "function") {
            throw HttpError{.message = at + ": only type \"function\" is taken"};
        }
        if (entry.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).size() >
            agent::kMostClientDefinitionBytes) {
            throw HttpError{.message = at + " is over the " +
                                       std::to_string(agent::kMostClientDefinitionBytes / 1024) +
                                       " KB one tool may take"};
        }
        const auto function = entry.find("function");
        if (function == entry.end() || !function->is_object() || !function->contains("name") ||
            !(*function)["name"].is_string()) {
            throw HttpError{.message = at + ": function.name is required"};
        }
        agent::Tool tool;
        tool.name = harness::valid_utf8((*function)["name"].get<std::string>());
        if (const auto description = function->find("description");
            description != function->end() && description->is_string()) {
            tool.description = harness::valid_utf8(description->get<std::string>());
        }
        if (const auto parameters = function->find("parameters");
            parameters != function->end() && !parameters->is_null()) {
            if (!parameters->is_object()) {
                throw HttpError{.message =
                                    at + ": function.parameters must be a JSON Schema object"};
            }
            tool.parameters_schema =
                parameters->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        }
        tool.kind = "other";
        tool.runs = agent::ToolRuns::Client;
        tool.permission = agent::ToolPermission::Client;
        tool.origin = agent::ToolOrigin{.kind = agent::ToolOriginKind::Client, .server = origin};
        tool.hints =
            agent::ToolHints{.read_only = false, .destructive = false, .open_world = false};
        tool.device_gated = true;
        // Never run here: the loop hands its calls back. A body that ran would
        // be a server-side execution of the app's tool, which nothing may be.
        tool.run = [name = tool.name](std::string_view) {
            return agent::ToolOutcome{
                "Error: " + name + " is the client's own tool; this server never runs it.", true};
        };
        if (const std::string refused = agent::validate(tool); !refused.empty()) {
            throw HttpError{.message = at + ": " + refused};
        }
        if (!names.insert(tool.name).second) {
            throw HttpError{.message = at + ": the tool '" + tool.name + "' is offered twice"};
        }
        out.tools.push_back(std::move(tool));
    }
    if (!offered) {
        out.tools.clear();
    }
    return out;
}

/// The pending client calls `history` ends on (60c): the last assistant
/// message's calls that no `tool` message after it answers.
[[nodiscard]] std::vector<std::string> unanswered_calls(
    const std::vector<harness::ChatMessage>& history) {
    std::size_t at = history.size();
    while (at > 0 && history[at - 1].role == harness::Role::Tool) {
        --at;
    }
    if (at == 0 || history[at - 1].role != harness::Role::Assistant) {
        return {};
    }
    std::set<std::string, std::less<>> answered;
    for (std::size_t index = at; index < history.size(); ++index) {
        answered.insert(history[index].tool_call_id);
    }
    std::vector<std::string> out;
    for (const harness::ToolCall& call : history[at - 1].tool_calls) {
        if (!answered.contains(call.id)) {
            out.push_back(call.id);
        }
    }
    return out;
}

/// A call handed back, in OpenAI's shape (60c): `index` only when streamed.
[[nodiscard]] nlohmann::json handed_call(const harness::ToolCall& call,
                                         std::optional<std::size_t> index) {
    nlohmann::json out = nlohmann::json::object();
    if (index.has_value()) {
        out["index"] = *index;
    }
    out["id"] = call.id;
    out["type"] = "function";
    out["function"] = {{"name", call.name}, {"arguments", harness::valid_utf8(call.arguments)}};
    return out;
}

}  // namespace

Handler::TurnPlan Handler::plan_turn(const ChatCall& call) {
    TurnPlan plan;
    plan.served = holder_->current();
    const ServedSnapshot& snap = *plan.served;
    plan.caller = call.caller;
    plan.address = call.address;
    plan.activity = call.activity;
    plan.audit = call.audit;
    plan.backend = resolve_for(snap, call.model, call.caller);
    if (plan.activity != nullptr) {
        plan.activity->backend(plan.backend);
    }
    const secrets::AppScope* scope = app_scope_of(call.caller);
    plan.stream = call.stream;
    plan.events = call.events;
    plan.tool_mode = call.tool_mode;
    plan.response_schema = call.response_schema;
    plan.client_tools = call.client_tools;
    plan.one_call = call.one_call;
    if (!plan.client_tools.empty() && call.session_id.empty()) {
        // A stateless request is offered the app's tools alone (60c): the
        // server-run half of a paused step would have nowhere to be kept.
        if (call.tool_mode_given && call.tool_mode == ToolMode::All) {
            throw HttpError{.message =
                                "tool_mode \"all\" with tools needs a session: the "
                                "server's own tools join an app's only on one -- send "
                                "session_id (\"new\" mints one), or leave tool_mode out"};
        }
        plan.tool_mode = ToolMode::None;
    }
    if (!plan.client_tools.empty() && plan.tool_mode == ToolMode::All) {
        // On a session the server's own tools sit beside the app's (60c): a
        // name both offer would leave the model one name for two tools.
        const ServerOffer offer = server_offer(snap.options, snap.tools.get(), plan.backend, scope);
        for (const agent::Tool& tool : plan.client_tools) {
            if (offer.registry != nullptr && offer.registry->find(tool.name) != nullptr) {
                throw HttpError{.message = "the tool '" + tool.name +
                                           "' clashes with a tool this server offers the "
                                           "session -- rename yours, or send tool_mode \"none\" "
                                           "to leave the server's own tools out"};
            }
        }
    }

    const harness::Config& config = snap.engine->config();
    plan.temperature = call.temperature.has_value()
                           ? call.temperature
                           : commands::resolve_temperature(std::nullopt, config, plan.backend);
    plan.max_tokens = call.max_tokens.has_value()
                          ? call.max_tokens
                          : commands::resolve_max_tokens(std::nullopt, config, plan.backend);

    // The query parameter beats the server flag; both beat the collection's
    // pin -- inside the one resolver, which is handed the raw spelling.
    plan.retriever = call.retriever.empty() ? snap.options.retriever : call.retriever;
    plan.rerank = call.rerank.empty() ? snap.options.rerank : call.rerank;
    if (scope != nullptr && call.rerank.empty() && !plan.rerank.empty() &&
        !scope::has_backend(*scope, plan.rerank)) {
        // The server's own reranker outside the scope is not used for it.
        plan.rerank.clear();
    }
    plan.explicit_retriever = !plan.retriever.empty();
    if (scope != nullptr && !snap.options.rag_collection.empty() &&
        !scope::has_collection(*scope, snap.options.rag_collection)) {
        // Withheld, not refused: the app did not ask for it, and refusing
        // would lock a default-scope app out of every request on a --rag
        // server. Said in the response.
        plan.withheld.push_back("rag:" + snap.options.rag_collection);
    }

    if (call.session_id == kNewSession) {
        logger::InferenceParams params;
        params.temperature = plan.temperature;
        params.max_tokens = plan.max_tokens;
        params.system_prompt = call.system;
        plan.session = sessions_.get(sessions_.create(
            plan.backend, params, owner_of(call.caller), caller_view(call.caller, call.address),
            !call.caller.has_value() || call.caller->keeps));
        if (plan.activity != nullptr && plan.session.has_value()) {
            plan.activity->session_minted(plan.session->chat_id, plan.backend);
        }
    } else if (!call.session_id.empty()) {
        // Read here so an unknown id is a 404 before a stream's first byte;
        // the turn reads it again under the lock, and builds on that. A
        // session another caller minted is the same 404 (59f).
        plan.session = sessions_.get(call.session_id);
        if (!plan.session.has_value() || !may_see(sessions_.owner(call.session_id),
                                                  sessions_.person(call.session_id), call.caller)) {
            throw session_not_found(call.session_id);
        }
        if (plan.activity != nullptr) {
            plan.activity->session(call.session_id);
        }
    }

    plan.incoming = call.messages;
    // A session created with a system prompt already carries it; the
    // shorthand applies to the incoming messages of a stateless request, and
    // to a continued session's new messages only when it is given again.
    if (!plan.session.has_value() || call.session_id != kNewSession) {
        apply_system_shorthand(plan.incoming, call.system);
    }

    plan.identity.id = fresh_id("chatcmpl-");
    plan.identity.model = plan.backend;
    plan.identity.created = now_seconds();
    return plan;
}

Handler::TurnOutcome Handler::run_turn(TurnPlan& plan, agentloop::Reporter& reporter,
                                       SseReporter* sse,
                                       const harness::CancellationToken& cancellation) {
    const ServedSnapshot& snap = *plan.served;
    // One session's turns in arrival order (59c): its lock, from the first
    // model call to the persisted result. The model calls themselves take
    // their lanes in the Harness, for this session or this request alone,
    // and a call that waits is told through the reporter.
    std::shared_ptr<std::mutex> ordered;
    std::unique_lock<std::mutex> lock;
    if (plan.session.has_value()) {
        ordered = session_lock(plan.session->chat_id);
        lock = std::unique_lock{*ordered};
    }
    const harness::CallerScope caller{
        plan.session.has_value() ? "session:" + plan.session->chat_id
                                 : "request:" + plan.identity.id,
        [&reporter, &plan](const harness::StatusEvent& event) {
            if (event.type == harness::StatusEvent::Type::Queued) {
                if (plan.activity != nullptr) {
                    // 59c's place in line, and running once the lane is taken.
                    if (event.phase == harness::StatusEvent::Phase::Done) {
                        plan.activity->running();
                    } else {
                        plan.activity->queued(event.position.value_or(0));
                    }
                }
                reporter.on_queued(event);
            } else if (event.type == harness::StatusEvent::Type::Notice && !event.detail.empty()) {
                reporter.on_notice(event.detail);
            }
        }};
    // One meter, at the Harness (63c): every model call this turn makes --
    // the answer, a tool loop's steps, a compaction, a retrieval's rewrite
    // and embeddings -- asked and counted for the caller's person.
    const std::shared_ptr<scope::PersonMeter> meter = meter_for(plan.caller, snap);
    std::optional<harness::CallGateScope> gated;
    if (meter != nullptr) {
        meter->count_request(plan.backend, snap.engine->generation_is_metered(plan.backend));
        gated.emplace(meter);
    }
    // The session as it stands NOW, under the lock (57n): the copy the plan
    // took predates any turn this request waited behind, and building on it
    // dropped that turn's exchange from context and from the commit. Turns
    // on one session build on each other in arrival order; one ended while
    // this request waited is the typed 404 a vanished session always is.
    if (plan.session.has_value()) {
        const std::string id = plan.session->chat_id;
        plan.session = sessions_.get(id);
        if (!plan.session.has_value()) {
            throw HttpError{.status = kNotFound,
                            .message = "session not found",
                            .type = std::string{kSessionNotFound},
                            .extra = nlohmann::json{{"session_id", id}}};
        }
    }
    const auto started = std::chrono::steady_clock::now();
    const harness::Config& config = snap.engine->config();

    TurnOutcome outcome;
    std::vector<harness::ChatMessage> history =
        plan.session.has_value() ? plan.session->messages : std::vector<harness::ChatMessage>{};
    // A turn paused on the app's own calls (60c): this request continues it,
    // and must answer every pending call first, with nothing ahead of them.
    bool continuing = false;
    if (plan.session.has_value()) {
        if (std::optional<std::vector<harness::ChatMessage>> paused =
                take_paused(plan.session->chat_id);
            paused.has_value()) {
            const std::vector<std::string> pending = unanswered_calls(*paused);
            std::set<std::string, std::less<>> answered;
            bool foreign = false;
            for (const harness::ChatMessage& message : plan.incoming) {
                if (message.role != harness::Role::Tool) {
                    break;
                }
                foreign =
                    foreign || std::ranges::find(pending, message.tool_call_id) == pending.end();
                answered.insert(message.tool_call_id);
            }
            if (foreign || answered.size() != pending.size()) {
                pause(plan.session->chat_id, std::move(*paused));
                throw HttpError{.message = "this session's turn waits on the app's calls " +
                                           join(pending, ", ") +
                                           ": send a tool message answering each of them "
                                           "first, and nothing else before them"};
            }
            history = std::move(*paused);
            continuing = true;
        }
    }

    // Context is measured against what is ABOUT TO BE SENT -- the history plus
    // this turn -- the same rule the chat surface earned the hard way.
    std::vector<harness::ChatMessage> prospective = history;
    prospective.insert(prospective.end(), plan.incoming.begin(), plan.incoming.end());
    const agentloop::ContextUsage usage =
        agentloop::measure_context(*snap.engine, prospective, plan.backend);

    if (usage.should_warn() && sse != nullptr) {
        harness::StatusEvent warning = simple_event(harness::StatusEvent::Type::ContextWarning,
                                                    harness::StatusEvent::Phase::Start,
                                                    usage.should_compact() ? "compact" : "warn");
        warning.used_tokens = usage.used_tokens;
        warning.context_size = usage.window;
        warning.usage_percent = usage.fraction();
        if (!usage.exact) {
            warning.detail = "estimated";
        }
        sse->emit_meta(warning);
    }
    if (plan.session.has_value() && !continuing && usage.should_compact() && !history.empty()) {
        // Compacts the PRIOR history only: folding the message the client
        // just sent into a summary of the conversation so far would summarise
        // away the question being asked. A stateless request owns its own
        // messages and is never compacted -- only warned.
        // The utility model summarises when one is set, else the session's
        // own backend (26b).
        const std::string compactor =
            commands::helper_backend(config, harness::ModelRole::Utility, plan.backend);
        agentloop::Compaction compaction =
            agentloop::compact_history(*snap.engine, history, compactor, cancellation);
        // Counted only when it folded something (55b); a failure is logged,
        // the request going on over the history as it stands.
        if (compaction.compacted()) {
            history = std::move(compaction.history);
            ++plan.session->compactions;
        } else if (compaction.outcome == agentloop::Compaction::Outcome::Failed) {
            logger::log(logger::Level::Warn, "serve",
                        "compaction by " + compactor + " failed: " + compaction.failure);
        }
    }

    for (const harness::ChatMessage& message : plan.incoming) {
        history.push_back(message);
    }
    const std::size_t base = history.size();

    agentloop::Options loop_options;
    loop_options.model = plan.backend;
    loop_options.temperature = plan.temperature;
    loop_options.max_tokens = plan.max_tokens;
    // The backend's thinking default (26i); a request carries no override.
    loop_options.thinking =
        commands::resolve_thinking(std::nullopt, std::nullopt, config, plan.backend);
    loop_options.thinking_judge = commands::named_utility(config);
    loop_options.stream_answer = plan.stream;
    loop_options.cancellation = cancellation;
    // A large tool result is summarised by the utility model, when one is
    // set, before the model reads it (26b).
    loop_options.summary_model = commands::named_utility(config);
    // A selection of the request's own (26g): a served request carries its
    // whole conversation, so there is no last turn here to keep tools from.
    std::optional<agentloop::ToolSelection> selection;
    // The toolset the active suite pins on this backend, when it pins one
    // (27d); every tool otherwise -- narrowed to an app's scope (59f).
    const secrets::AppScope* scope = app_scope_of(plan.caller);
    const ServerOffer offer = server_offer(snap.options, snap.tools.get(), plan.backend, scope);
    const agent::ToolRegistry* offered = offer.registry;
    // A member's request is theirs (63f): retrieval reaches their own
    // collections and the shared ones handed out to them, through the
    // layout's one read rule, and the tools that work in a folder work in
    // theirs -- one served registry, bound per request as the todo board is.
    // The owner's credentials and an anonymous caller run as before.
    const bool member = plan.caller.has_value() && members_record(plan.caller->person);
    std::optional<harness::CollectionReachScope> reach;
    std::optional<agent::ToolRegistry> personal;
    if (member) {
        const std::string& person = plan.caller->person;
        const bool keeps = plan.caller->keeps;
        reach.emplace(scope::reach_for(person, config,
                                       scope != nullptr ? *scope : secrets::AppScope{}, keeps));
        if (offered != nullptr) {
            if (keeps) {
                if (const harness::SeedResult seeded = harness::seed_person(person); !seeded.ok()) {
                    logger::log(logger::Level::Warn, "serve", seeded.error);
                }
            }
            tools::ToolsetOptions limits;
            limits.disabled = config.tools.disabled;
            personal.emplace(tools::with_person_folders(
                *offered,
                tools::PersonFolders{.files = scope::files_root_of(person, plan.caller->allowance),
                                     .notes = harness::notes_dir_of(person),
                                     .keeps = keeps},
                std::move(limits)));
            offered = &*personal;
        }
    }
    const std::shared_ptr<const agentloop::ToolRanker>& ranker = offer.ranker;
    const bool server_tools =
        offered != nullptr && plan.tool_mode == ToolMode::All && !offered->empty();
    // The app's own tools (60c) beside them: offered every step, never
    // ranked, and handed back -- never run.
    std::optional<agent::ToolRegistry> with_client;
    if (!plan.client_tools.empty()) {
        with_client.emplace(server_tools ? *offered : agent::ToolRegistry{});
        for (const agent::Tool& tool : plan.client_tools) {
            with_client->add(tool);
        }
        loop_options.tools = &*with_client;
        loop_options.hand_back = true;
        loop_options.hand_back_one = plan.one_call;
    }
    if (server_tools) {
        if (!with_client.has_value()) {
            loop_options.tools = offered;
        }
        if (ranker != nullptr) {
            selection.emplace(ranker, loop_options.tools->size());
            loop_options.tool_selection = &*selection;
        }
        // Each decision on a served request is audited (62f): the tool, the
        // decision and its authority, never the target.
        // A device's person's own `always` answers (63d) answer its asks: a
        // member's, or the owner's own from their devices. An app never
        // answers a card, so it has none.
        agent::PermissionChecker answers = live_permission(snap);
        const bool device = plan.caller.has_value() && !plan.caller->is_app();
        if (device && !grants_config_.empty()) {
            const std::string person = plan.caller->person.empty()
                                           ? std::string{secrets::kOwnerWord}
                                           : plan.caller->person;
            // The person is the gate's own (`owner`, or a `p_` id it
            // resolved), never a caller's word.
            answers = scope::with_grants(std::move(answers),
                                         std::make_shared<const secrets::GrantsStore>(
                                             secrets::grants_path(grants_config_, person)));
        }
        agent::PermissionChecker gate = audited_permission(std::move(answers), plan.audit);
        // A member's access offers tools and never answers for them (63d);
        // an app's scope stays a standing grant (59f).
        if (scope != nullptr) {
            gate = device ? scope::offered_permission(std::move(gate), *scope)
                          : scope::scoped_permission(std::move(gate), *scope);
        }
        loop_options.permission = std::move(gate);
        // No AskFn, ever: nobody is attached to a served request, so the
        // loop's rule leaves ask_user out of the request entirely. And no
        // confirm function, so a destructive tool that asks resolves to deny.
    }

    const bool rag_withheld =
        std::ranges::find(plan.withheld, "rag:" + snap.options.rag_collection) !=
        plan.withheld.end();
    if (rag_withheld) {
        reporter.on_notice("retrieval over '" + snap.options.rag_collection +
                           "' withheld: it is outside this app's scope");
    }
    if (!snap.options.rag_collection.empty() && !rag_withheld) {
        if (sse != nullptr) {
            sse->emit_meta(simple_event(harness::StatusEvent::Type::RagSearch,
                                        harness::StatusEvent::Phase::Start,
                                        snap.options.rag_collection));
        }
        // A follow-up is searched as a standalone question (26b); the model
        // is still asked what the client sent.
        const agentloop::QueryRewrite rewrite = agentloop::rewrite_query(
            *snap.engine,
            commands::helper_backend(config, harness::ModelRole::Utility, plan.backend), history,
            last_user_text(plan.incoming), cancellation);
        loop_options.selection_query = rewrite.query;
        const agentloop::RagResult rag = commands::retrieve_for_collection(
            *snap.engine, config, snap.options.rag_collection, rewrite.query,
            snap.options.rag_limit, plan.retriever, plan.rerank, cancellation, plan.backend,
            agentloop::turn_budget(*snap.engine, plan.backend, plan.max_tokens));
        if (sse != nullptr) {
            sse->emit_meta(simple_event(harness::StatusEvent::Type::RagSearch,
                                        harness::StatusEvent::Phase::Done,
                                        snap.options.rag_collection));
        }
        // Explicitly asked for and impossible -- `?retriever=vector` with no
        // vectors -- is the client's request failing, not a fallback; and so
        // is a name the read rule refused (CLI-M45), which serve's start
        // refuses first.
        if (!rag.error.empty() && (rag.refused || plan.explicit_retriever)) {
            throw HttpError{.message = rag.error};
        }
        if (rag.error.empty() && !rag.prefix.empty()) {
            // Spliced into the OUTGOING request only; never into the history
            // the session persists.
            loop_options.transient_prefix =
                agentloop::injected_as(rag.prefix, agentloop::InjectedSource::Retrieval);
        }
        if (sse != nullptr) {
            harness::StatusEvent result =
                simple_event(harness::StatusEvent::Type::RagResult,
                             harness::StatusEvent::Phase::Done, snap.options.rag_collection);
            harness::RAGMeta meta;
            meta.db = snap.options.rag_collection;
            meta.chunks_found = static_cast<int>(rag.chunks);
            meta.top_score = rag.top_score;
            meta.retriever = rag.retriever;
            meta.reranked = rag.reranked;
            meta.graph_entities = rag.graph_entities;
            meta.sources = rag.error.empty() ? rag.sources : std::vector<harness::ExcerptSource>{};
            result.rag = meta;
            result.detail = rag.error.empty() ? join(rag.notes, "; ") : rag.error;
            sse->emit_meta(result);
        }
    }

    events::emit(
        events::kAgentRunStarted,
        nlohmann::json{{"model", plan.backend},
                       {"tools", loop_options.tools == nullptr ? 0 : loop_options.tools->size()},
                       {"stream", plan.stream},
                       {"session_id", plan.session.has_value() ? plan.session->chat_id : ""},
                       {"caller", caller_json(caller_view(plan.caller, plan.address))}});
    // The session's todo (41d): `todo_write` writes to the conversation's own
    // list, saved with it -- a stateless request's dies with it -- and each
    // change crosses the reporter: a meta-frame on a stream that asked for
    // events.
    harness::TodoList unsaved;
    const tools::TodoScope todo_scope{tools::TodoBoard{
        .list = plan.session.has_value() ? &plan.session->todo : &unsaved,
        .changed = [&reporter](const harness::TodoList& todo) { reporter.on_todo(todo); }}};
    // A turn held to a schema (59h): its OUTPUT FORMAT block rides this
    // turn's requests -- a backend with no native mode reads it there -- and
    // never the session's history.
    if (!plan.response_schema.empty()) {
        loop_options.transient_prefix.insert(
            loop_options.transient_prefix.begin(),
            agentloop::Injected{
                .message = harness::ChatMessage::system(
                    agentloop::schema_instruction({plan.response_schema}, /*markdown=*/false)),
                .source = agentloop::InjectedSource::Format});
    }
    agentloop::RunResult result;
    try {
        if (plan.response_schema.empty()) {
            result = agentloop::run(*snap.engine, history, loop_options, reporter);
        } else {
            outcome.structured =
                agentloop::run_structured(*snap.engine, history, loop_options, reporter,
                                          std::string_view{plan.response_schema});
            result = outcome.structured->run;
        }
    } catch (...) {
        events::emit(
            events::kAgentRunCompleted,
            nlohmann::json{{"model", plan.backend},
                           {"ok", false},
                           {"caller", caller_json(caller_view(plan.caller, plan.address))}});
        throw;
    }
    // The turn's tokens (62e): the backend's own where it reports them, else
    // the estimate the token-count meta-frame makes, said as such.
    const TurnTokens tokens =
        result.usage.reported()
            ? TurnTokens{.prompt_tokens = result.usage.prompt_tokens,
                         .completion_tokens = result.usage.completion_tokens}
            : TurnTokens{.prompt_tokens = usage.used_tokens,
                         .completion_tokens = agentloop::estimate_tokens(result.answer).tokens,
                         .estimated = true};
    events::emit(events::kAgentRunCompleted,
                 nlohmann::json{{"model", plan.backend},
                                {"ok", true},
                                {"caller", caller_json(caller_view(plan.caller, plan.address))},
                                {"usage",
                                 {{"prompt_tokens", tokens.prompt_tokens},
                                  {"completion_tokens", tokens.completion_tokens},
                                  {"estimated", tokens.estimated}}}});
    outcome.answer = result.answer;
    if (outcome.structured.has_value() && outcome.structured->conforms &&
        outcome.structured->json.has_value()) {
        // The parsed object, compact: no fence and no prose (59h).
        outcome.answer = outcome.structured->json->dump(-1, ' ', false,
                                                        nlohmann::json::error_handler_t::replace);
    }
    outcome.usage = result.usage;
    outcome.finish_reason = result.finish_reason;
    outcome.hit_iteration_limit = result.hit_iteration_limit;
    outcome.pending_calls = result.pending_calls;
    // What the server ran, and nothing else: an app's own calls are in
    // `tool_calls`, never `apogee_tool_calls` (60c).
    const auto clients = [&plan](const std::string& name) {
        return std::ranges::any_of(plan.client_tools,
                                   [&name](const agent::Tool& tool) { return tool.name == name; });
    };
    for (auto it = history.begin() + static_cast<std::ptrdiff_t>(base); it != history.end(); ++it) {
        for (const harness::ToolCall& call : it->tool_calls) {
            if (!clients(call.name)) {
                outcome.tools_used.push_back(call.name);
            }
        }
    }

    if (plan.activity != nullptr) {
        plan.activity->turn(plan.backend, tokens);
        for (const std::string& name : outcome.tools_used) {
            plan.activity->tool(name);
        }
    }

    if (plan.session.has_value() && !outcome.pending_calls.empty()) {
        // Paused on the app (60c): held in memory, committed once the turn
        // completes. No lane is held while the app works.
        pause(plan.session->chat_id, std::move(history));
        outcome.session_id = plan.session->chat_id;
    } else if (plan.session.has_value()) {
        // The history the loop extended is the transcript: transient context
        // never landed in it, and thinking never reached it. What the client
        // received is what is saved.
        plan.session->messages = history;
        // What the turn's tool steps did (61a), committed with the turn.
        plan.session->record.merge(result.record);
        // One count (55b): a client that sent several exchanges at once has
        // the turns its history answers, as `chats show` numbers them.
        ++plan.session->turns;
        plan.session->turns = logger::counted_turns(*plan.session);
        sessions_.commit(*plan.session);
        outcome.session_id = plan.session->chat_id;
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    logger::log(logger::Level::Info, "serve",
                "chat " + plan.backend +
                    (outcome.session_id.empty() ? "" : " session " + outcome.session_id) +
                    (outcome.tools_used.empty() ? "" : " tools " + join(outcome.tools_used, ",")) +
                    " " + std::to_string(elapsed.count()) + "ms");
    return outcome;
}

void Handler::stream_turn(TurnPlan& plan, const WriteFn& write) {
    const ServedSnapshot& snap = *plan.served;
    const harness::CancellationToken cancellation = harness::CancellationToken::create();
    SseWriter writer{write, cancellation};

    const std::optional<harness::StatusEvent> status = snap.engine->model_status(plan.backend);
    const bool loading =
        status.has_value() && status->type == harness::StatusEvent::Type::ModelLoading;
    SseReporter reporter{writer, plan.identity,
                         SseReporter::Options{.emit_events = plan.events,
                                              .model_loading_pending = loading,
                                              .hold_answer = !plan.response_schema.empty()}};
    if (loading) {
        reporter.emit_meta(simple_event(harness::StatusEvent::Type::ModelLoading,
                                        harness::StatusEvent::Phase::Start, plan.backend));
    }

    // A stream that ends in an error frame was a failed request (62e),
    // whatever status its headers said.
    const auto failed = [&plan] {
        if (plan.activity != nullptr) {
            plan.activity->failed();
        }
    };

    // The first chunk names the role, as the vendors' own streams do.
    (void)writer.send(chat_chunk(
        plan.identity, nlohmann::json{{"role", "assistant"}, {"content", ""}}, std::nullopt));

    try {
        const TurnOutcome outcome = run_turn(plan, reporter, &reporter, cancellation);
        if (outcome.structured.has_value()) {
            // Held until its verdict (59h): the conforming JSON as content,
            // or the stream's error frame -- never an attempt's text.
            if (!outcome.structured->conforms) {
                throw not_conforming(*outcome.structured);
            }
            reporter.send_content(outcome.answer);
        }

        if (plan.events) {
            harness::StatusEvent count = simple_event(harness::StatusEvent::Type::TokenCount,
                                                      harness::StatusEvent::Phase::Done);
            const std::int64_t tokens = outcome.usage.reported()
                                            ? outcome.usage.completion_tokens
                                            : agentloop::estimate_tokens(outcome.answer).tokens;
            count.tokens = tokens;
            if (!outcome.usage.reported()) {
                count.detail = "estimated";
            }
            const double seconds = std::chrono::duration<double>(reporter.answer_elapsed()).count();
            if (seconds > 0.0) {
                count.tokens_per_second = static_cast<double>(tokens) / seconds;
            }
            reporter.emit_meta(count);
        }

        std::string finish{openai_finish_reason(outcome.finish_reason)};
        if (!outcome.pending_calls.empty()) {
            // The app's calls, handed back (60c): `delta.tool_calls`, keyed
            // by index, then the finish that says so.
            nlohmann::json calls = nlohmann::json::array();
            for (std::size_t index = 0; index < outcome.pending_calls.size(); ++index) {
                calls.push_back(handed_call(outcome.pending_calls[index], index));
            }
            (void)writer.send(chat_chunk(
                plan.identity, nlohmann::json{{"tool_calls", std::move(calls)}}, std::nullopt));
            finish = "tool_calls";
        }
        nlohmann::json last = chat_chunk(plan.identity, nlohmann::json::object(), finish);
        if (!outcome.session_id.empty()) {
            last["session_id"] = outcome.session_id;
        }
        if (!outcome.tools_used.empty()) {
            last["apogee_tool_calls"] = outcome.tools_used;
        }
        if (outcome.usage.reported()) {
            last["usage"] = usage_json(outcome.usage);
        }
        (void)writer.send(last);
    } catch (const HttpError& e) {
        failed();
        (void)writer.send(error_json(e));
    } catch (const harness::ServerBusyError& e) {
        // Turned away at a lane's bound, or by memory (59c).
        failed();
        (void)writer.send(error_body(e.what(), kServerBusy));
    } catch (const harness::AllowanceExhaustedError& e) {
        // A later call of the turn past the allowance (63c): the stream has
        // begun, so the error rides it, as server_busy's does.
        failed();
        (void)writer.send(error_json(
            allowance_error(e.what(), e.backend(), e.retry_after_seconds(), e.resets_on())));
    } catch (const harness::CancelledError&) {
        // The client went away mid-turn. There is nobody to tell, but the
        // operator may want to know the slot was spent on nothing.
        if (plan.activity != nullptr) {
            plan.activity->cancelled();
        }
        logger::log(logger::Level::Info, "serve", "client disconnected mid-turn; turn cancelled");
    } catch (const harness::NoAvailableBackendError& e) {
        failed();
        (void)writer.send(error_body(e.what(), kInvalidRequestError));
    } catch (const harness::HarnessError& e) {
        failed();
        logger::log(logger::Level::Error, "serve", e.what());
        (void)writer.send(error_body(e.what(), kBackendError));
    } catch (const std::exception& e) {
        failed();
        logger::log(logger::Level::Error, "serve", e.what());
        (void)writer.send(error_body(e.what(), kServerError));
    }
    writer.done();
}

HttpResponse Handler::chat_completions(const HttpRequest& request) {
    try {
        const nlohmann::json body = parse_object(request.body);

        ChatCall call;
        call.model = optional_string(body, "model");
        call.messages = parse_messages(body);
        // The app's own tools (60c): OpenAI's function calling, handed back.
        ClientTools client = parse_client_tools(
            body, request.caller.has_value() ? request.caller->name : std::string{});
        call.client_tools = std::move(client.tools);
        call.one_call = client.one_call;
        if (const secrets::AppScope* scope = app_scope_of(request.caller);
            scope != nullptr && !call.client_tools.empty() &&
            !scope::has_tool_class(*scope, "client")) {
            throw scope_error(*request.caller, "offering its own tools", "tools:client");
        }
        call.stream = optional_bool(body, "stream");
        call.temperature = optional_number(body, "temperature");
        call.max_tokens = optional_integer(body, "max_tokens");
        call.system = optional_string(body, "system");
        const std::string mode = optional_string(body, "tool_mode");
        const std::optional<ToolMode> parsed_mode = tool_mode_from_string(mode);
        if (!parsed_mode.has_value()) {
            throw HttpError{.message =
                                "tool_mode: unknown value '" + mode + "' (accepted: all, none)"};
        }
        call.tool_mode = *parsed_mode;
        call.tool_mode_given = !mode.empty();
        call.events = optional_bool(body, "apogee_events");
        call.session_id = optional_string(body, "session_id");
        // Honored, a no-op, or refused (59h); independent of `tools`, so an
        // app's own tools (60c) compose with it: it governs the final answer.
        call.response_schema = response_format_schema(request.body);

        call.retriever = request.query_value("retriever");
        if (!call.retriever.empty() && !agentloop::valid_retriever(call.retriever)) {
            throw HttpError{.message =
                                agentloop::retriever_values_message("retriever", call.retriever)};
        }
        call.rerank = request.query_value("rerank");
        call.caller = request.caller;
        call.address = request.remote_address;
        call.activity = request.activity;
        call.audit = request.audit;
        if (const secrets::AppScope* scope = app_scope_of(call.caller);
            scope != nullptr && !call.rerank.empty() && !scope::has_backend(*scope, call.rerank)) {
            throw scope_error(*call.caller, "backend '" + call.rerank + "' (as ?rerank=)",
                              "backend:" + call.rerank);
        }

        TurnPlan plan = plan_turn(call);
        const ServedSnapshot& snap = *plan.served;
        // A lane already at its bound turns the request away before anything
        // runs (59c): an OpenAI error a stock client reads, streamed or not.
        if (const std::string busy = snap.engine->lane_refusal(plan.backend); !busy.empty()) {
            throw HttpError{
                .status = kUnavailable, .message = busy, .type = std::string{kServerBusy}};
        }

        if (!plan.stream) {
            agentloop::NullReporter quiet;
            TurnOutcome outcome;
            try {
                outcome = run_turn(plan, quiet, nullptr, {});
            } catch (const harness::ServerBusyError& e) {
                throw HttpError{
                    .status = kUnavailable, .message = e.what(), .type = std::string{kServerBusy}};
            } catch (const harness::AllowanceExhaustedError& e) {
                // A member's cloud allowance used up (63c): 429 with when.
                throw allowance_error(e.what(), e.backend(), e.retry_after_seconds(),
                                      e.resets_on());
            } catch (const harness::NoAvailableBackendError& e) {
                throw HttpError{.message = e.what()};
            } catch (const harness::HarnessError& e) {
                logger::log(logger::Level::Error, "serve", e.what());
                throw HttpError{
                    .status = kBadGateway, .message = e.what(), .type = std::string{kBackendError}};
            }

            if (outcome.structured.has_value() && !outcome.structured->conforms) {
                throw not_conforming(*outcome.structured);
            }
            nlohmann::json message{{"role", "assistant"}, {"content", outcome.answer}};
            std::string finish{openai_finish_reason(outcome.finish_reason)};
            if (!outcome.pending_calls.empty()) {
                // The app's calls, handed back (60c): OpenAI's shape, its
                // content null when the step said nothing.
                if (outcome.answer.empty()) {
                    message["content"] = nullptr;
                }
                nlohmann::json calls = nlohmann::json::array();
                for (const harness::ToolCall& handed : outcome.pending_calls) {
                    calls.push_back(handed_call(handed, std::nullopt));
                }
                message["tool_calls"] = std::move(calls);
                finish = "tool_calls";
            }
            nlohmann::json choice{
                {"index", 0}, {"message", std::move(message)}, {"finish_reason", finish}};
            nlohmann::json response{{"id", plan.identity.id},
                                    {"object", "chat.completion"},
                                    {"created", plan.identity.created},
                                    {"model", plan.identity.model},
                                    {"choices", nlohmann::json::array({std::move(choice)})}};
            if (outcome.usage.reported()) {
                // Absent when the provider reported nothing. A zero would be
                // a measurement nobody made.
                response["usage"] = usage_json(outcome.usage);
            }
            if (!outcome.session_id.empty()) {
                response["session_id"] = outcome.session_id;
            }
            if (!outcome.tools_used.empty()) {
                response["apogee_tool_calls"] = outcome.tools_used;
            }

            HttpResponse out = json_response(200, response);
            if (!plan.withheld.empty()) {
                out.headers[std::string{kWithheldHeader}] = join(plan.withheld, ", ");
            }
            if (!outcome.session_id.empty()) {
                out.headers[std::string{kSessionHeader}] = outcome.session_id;
            }
            if (!outcome.tools_used.empty()) {
                out.headers[std::string{kToolsHeader}] = join(outcome.tools_used, ",");
            }
            return out;
        }

        // A streamed answer's status is sent before its first model call, so
        // a member already past their allowance is told now (63c), as a
        // stock client reads a 429 -- and counted as the refusal it is.
        if (const std::shared_ptr<scope::PersonMeter> meter = meter_for(plan.caller, snap);
            meter != nullptr) {
            if (const std::optional<harness::GateRefusal> refused = meter->admit(
                    plan.backend, snap.engine->generation_is_metered(plan.backend), nullptr);
                refused.has_value()) {
                throw allowance_error(refused->message, refused->backend,
                                      refused->retry_after_seconds, refused->resets_on);
            }
        }

        HttpResponse out;
        out.status = 200;
        out.content_type = "text/event-stream";
        out.headers["Cache-Control"] = "no-cache";
        if (!plan.withheld.empty()) {
            out.headers[std::string{kWithheldHeader}] = join(plan.withheld, ", ");
        }
        if (plan.session.has_value()) {
            // Known before the first byte, so it can ride a header. It rides
            // the final chunk too, for a client that only reads the body.
            out.headers[std::string{kSessionHeader}] = plan.session->chat_id;
        }
        out.stream = [this, plan](const WriteFn& write) mutable { stream_turn(plan, write); };
        return out;
    } catch (const HttpError& e) {
        return to_response(e);
    }
}

// ---------------------------------------------------------------------------
// POST /v1/completions
// ---------------------------------------------------------------------------

HttpResponse Handler::completions(const HttpRequest& request) {
    try {
        const nlohmann::json body = parse_object(request.body);
        const auto prompt_field = body.find("prompt");
        if (prompt_field == body.end() || prompt_field->is_null()) {
            throw HttpError{.message = "prompt is required"};
        }
        if (!prompt_field->is_string()) {
            throw HttpError{.message = "prompt must be a single string"};
        }
        const std::string prompt = prompt_field->get<std::string>();
        if (prompt.empty()) {
            throw HttpError{.message = "prompt is required"};
        }
        // Refused, never ignored (59h): the legacy door holds no answer to a
        // schema.
        if (const auto format = body.find("response_format");
            format != body.end() && !format->is_null()) {
            throw HttpError{.message =
                                "response_format is not taken by /v1/completions -- send it to "
                                "/v1/chat/completions, which holds the answer to it"};
        }
        const std::shared_ptr<const ServedSnapshot> held = holder_->current();
        const ServedSnapshot& snap = *held;
        const std::string backend =
            resolve_for(snap, optional_string(body, "model"), request.caller);
        const bool stream = optional_bool(body, "stream");
        const std::shared_ptr<ActivityEntry> activity = request.activity;
        if (activity != nullptr) {
            activity->backend(backend);
        }
        if (const std::string busy = snap.engine->lane_refusal(backend); !busy.empty()) {
            throw HttpError{
                .status = kUnavailable, .message = busy, .type = std::string{kServerBusy}};
        }

        harness::ChatRequest chat_request;
        chat_request.model = backend;
        chat_request.messages = {harness::ChatMessage::user(prompt)};
        const harness::Config& config = snap.engine->config();
        const std::optional<double> temperature = optional_number(body, "temperature");
        chat_request.temperature =
            temperature.has_value() ? temperature
                                    : commands::resolve_temperature(std::nullopt, config, backend);
        const std::optional<std::int64_t> max_tokens = optional_integer(body, "max_tokens");
        chat_request.max_tokens = max_tokens.has_value()
                                      ? max_tokens
                                      : commands::resolve_max_tokens(std::nullopt, config, backend);
        // The backend's thinking default (26i), `auto` decided for the prompt.
        chat_request.thinking = agentloop::resolve_turn_thinking(
            *snap.engine, commands::resolve_thinking(std::nullopt, std::nullopt, config, backend),
            commands::named_utility(config), prompt, {});

        StreamIdentity identity;
        identity.id = fresh_id("cmpl-");
        identity.model = backend;
        identity.created = now_seconds();

        // The legacy door is metered as the chat door is (63c).
        const std::shared_ptr<scope::PersonMeter> meter = meter_for(request.caller, snap);
        if (meter != nullptr) {
            meter->count_request(backend, snap.engine->generation_is_metered(backend));
        }
        if (!stream) {
            harness::ChatResponse response;
            try {
                // Its own caller (59c): it waits for nobody but its lane.
                const harness::CallerScope caller{"request:" + identity.id};
                const harness::CallGateScope gated{meter};
                response = snap.engine->chat(chat_request, {});
            } catch (const harness::ServerBusyError& e) {
                throw HttpError{
                    .status = kUnavailable, .message = e.what(), .type = std::string{kServerBusy}};
            } catch (const harness::AllowanceExhaustedError& e) {
                throw allowance_error(e.what(), e.backend(), e.retry_after_seconds(),
                                      e.resets_on());
            } catch (const harness::NoAvailableBackendError& e) {
                throw HttpError{.message = e.what()};
            } catch (const harness::HarnessError& e) {
                throw HttpError{
                    .status = kBadGateway, .message = e.what(), .type = std::string{kBackendError}};
            }
            if (activity != nullptr) {
                activity->turn(backend, completion_tokens(response.usage, prompt,
                                                          response.message.content.plain_text()));
            }
            nlohmann::json choice{
                {"index", 0},
                {"text", response.message.content.plain_text()},
                {"finish_reason", std::string{openai_finish_reason(response.finish_reason)}}};
            nlohmann::json out{{"id", identity.id},
                               {"object", "text_completion"},
                               {"created", identity.created},
                               {"model", identity.model},
                               {"choices", nlohmann::json::array({std::move(choice)})}};
            if (response.usage.reported()) {
                out["usage"] = usage_json(response.usage);
            }
            return json_response(200, out);
        }

        HttpResponse out;
        out.status = 200;
        out.content_type = "text/event-stream";
        out.headers["Cache-Control"] = "no-cache";
        if (meter != nullptr) {
            if (const std::optional<harness::GateRefusal> refused =
                    meter->admit(backend, snap.engine->generation_is_metered(backend), nullptr);
                refused.has_value()) {
                throw allowance_error(refused->message, refused->backend,
                                      refused->retry_after_seconds, refused->resets_on);
            }
        }
        out.stream = [held, chat_request, identity, activity, backend, prompt,
                      meter](const WriteFn& write) {
            const ServedSnapshot& streamed = *held;
            const harness::CancellationToken cancellation = harness::CancellationToken::create();
            SseWriter writer{write, cancellation};
            try {
                const harness::CallerScope caller{"request:" + identity.id};
                const harness::CallGateScope gated{meter};
                harness::StreamOptions stream_options;
                stream_options.cancellation = cancellation;
                stream_options.on_token = [&](std::string_view chunk) {
                    // Empty pieces are skipped, never treated as the end: the
                    // stream ends when the provider returns.
                    if (!chunk.empty()) {
                        (void)writer.send(completion_chunk(identity, chunk, std::nullopt));
                    }
                };
                const harness::ChatResponse response =
                    streamed.engine->stream_chat(chat_request, stream_options);
                if (activity != nullptr) {
                    activity->turn(backend,
                                   completion_tokens(response.usage, prompt,
                                                     response.message.content.plain_text()));
                }
                (void)writer.send(completion_chunk(
                    identity, "", std::string{openai_finish_reason(response.finish_reason)}));
            } catch (const harness::ServerBusyError& e) {
                ended(activity, false);
                (void)writer.send(error_body(e.what(), kServerBusy));
            } catch (const harness::AllowanceExhaustedError& e) {
                ended(activity, false);
                (void)writer.send(error_json(allowance_error(
                    e.what(), e.backend(), e.retry_after_seconds(), e.resets_on())));
            } catch (const harness::CancelledError&) {
                ended(activity, true);
                logger::log(logger::Level::Info, "serve",
                            "client disconnected mid-completion; turn cancelled");
            } catch (const harness::NoAvailableBackendError& e) {
                ended(activity, false);
                (void)writer.send(error_body(e.what(), kInvalidRequestError));
            } catch (const harness::HarnessError& e) {
                ended(activity, false);
                (void)writer.send(error_body(e.what(), kBackendError));
            } catch (const std::exception& e) {
                ended(activity, false);
                (void)writer.send(error_body(e.what(), kServerError));
            }
            writer.done();
        };
        return out;
    } catch (const HttpError& e) {
        return to_response(e);
    }
}

// ---------------------------------------------------------------------------
// GET /v1/models, /v1/model/status, /health
// ---------------------------------------------------------------------------

HttpResponse Handler::list_models(const HttpRequest& request) {
    const std::shared_ptr<const ServedSnapshot> held = holder_->current();
    const ServedSnapshot& snap = *held;
    const secrets::AppScope* scope = app_scope_of(request.caller);
    nlohmann::json data = nlohmann::json::array();
    for (const harness::ModelInfo& info : snap.engine->list_all_models()) {
        if (std::ranges::find(snap.options.served, info.backend) == snap.options.served.end()) {
            continue;
        }
        // An app lists its scope's backends alone (59f).
        if (scope != nullptr && !scope::has_backend(*scope, info.backend)) {
            continue;
        }
        data.push_back(nlohmann::json{{"id", info.id},
                                      {"object", "model"},
                                      {"created", 0},
                                      {"owned_by", info.provider},
                                      {"apogee_backend", info.backend},
                                      // An extension: which model answers when
                                      // a request names none.
                                      {"default", info.backend == snap.options.default_backend}});
    }
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", std::move(data)}});
}

void Handler::add_lane_load(const ServedSnapshot& snap, nlohmann::json& entry,
                            const std::string& backend) const {
    // What its lane runs and holds waiting (59c): new fields, so a client
    // that reads the old ones reads them unchanged.
    if (const std::optional<harness::LaneLoad> load = snap.engine->lane_load(backend)) {
        entry["running"] = load->running;
        entry["waiting"] = load->waiting;
    }
}

HttpResponse Handler::model_status(const HttpRequest& request) {
    const std::shared_ptr<const ServedSnapshot> held = holder_->current();
    const ServedSnapshot& snap = *held;
    const secrets::AppScope* scope = app_scope_of(request.caller);
    if (request.has_query("backend")) {
        const std::string name = request.query_value("backend");
        if (scope != nullptr && !scope::has_backend(*scope, name)) {
            return to_response(
                scope_error(*request.caller, "backend '" + name + "'", "backend:" + name));
        }
        const std::optional<harness::StatusEvent> status = snap.engine->model_status(name);
        if (!status.has_value()) {
            return error_response(
                kNotFound, "backend '" + name + "' is not served or does not report a load state",
                kNotFoundError);
        }
        nlohmann::json out = status_event_json(*status);
        out["backend"] = name;
        add_lane_load(snap, out, name);
        return json_response(200, out);
    }
    nlohmann::json backends = nlohmann::json::object();
    for (const std::string& name : snap.options.served) {
        if (scope != nullptr && !scope::has_backend(*scope, name)) {
            continue;
        }
        if (const std::optional<harness::StatusEvent> status = snap.engine->model_status(name)) {
            backends[name] = status_event_json(*status);
            add_lane_load(snap, backends[name], name);
        }
    }
    return json_response(200, nlohmann::json{{"backends", std::move(backends)}});
}

HttpResponse Handler::health(const HttpRequest& /*request*/) {
    return json_response(200, nlohmann::json{{"status", "ok"}});
}

// ---------------------------------------------------------------------------
// The session plane
// ---------------------------------------------------------------------------

HttpResponse Handler::list_sessions(const HttpRequest& request) {
    nlohmann::json data = nlohmann::json::array();
    for (const SessionSummary& summary : sessions_.list()) {
        // Each caller lists what it may see (59f).
        if (!may_see(summary.owner, summary.person, request.caller)) {
            continue;
        }
        nlohmann::json entry{{"session_id", summary.id},
                             {"model", summary.backend},
                             {"turn_count", summary.turns},
                             {"last_active", format_utc(summary.last_active)}};
        // A turn paused on the app's own calls (60c), said only then.
        if (std::vector<std::string> waiting = waiting_on(summary.id); !waiting.empty()) {
            entry["waiting_on_client_tools"] = std::move(waiting);
        }
        data.push_back(std::move(entry));
    }
    return json_response(200, nlohmann::json{{"object", "list"}, {"data", std::move(data)}});
}

HttpResponse Handler::get_session(const HttpRequest& request, std::string_view id) {
    const std::optional<logger::Session> session = sessions_.get(id);
    if (!session.has_value() ||
        !may_see(sessions_.owner(id), sessions_.person(id), request.caller)) {
        return to_response(session_not_found(id));
    }
    nlohmann::json body{{"session_id", session->chat_id},
                        {"model", session->backend},
                        {"turn_count", session->turns},
                        {"compactions", session->compactions},
                        {"messages", session->messages}};
    if (std::vector<std::string> waiting = waiting_on(session->chat_id); !waiting.empty()) {
        body["waiting_on_client_tools"] = std::move(waiting);
    }
    return json_response(200, body);
}

std::optional<std::vector<harness::ChatMessage>> Handler::take_paused(const std::string& id) {
    const std::lock_guard lock{paused_mutex_};
    const auto found = paused_.find(id);
    if (found == paused_.end()) {
        return std::nullopt;
    }
    std::vector<harness::ChatMessage> out = std::move(found->second);
    paused_.erase(found);
    return out;
}

void Handler::pause(const std::string& id, std::vector<harness::ChatMessage> history) {
    const std::lock_guard lock{paused_mutex_};
    // A session that ended -- evicted or deleted -- drops its paused turn.
    std::erase_if(paused_, [this, &id](const auto& entry) {
        return entry.first != id && !sessions_.get(entry.first).has_value();
    });
    paused_[id] = std::move(history);
}

std::vector<std::string> Handler::waiting_on(const std::string& id) {
    const std::lock_guard lock{paused_mutex_};
    const auto found = paused_.find(id);
    return found == paused_.end() ? std::vector<std::string>{} : unanswered_calls(found->second);
}

/// Whether `caller` may end -- never read -- a session of `person`'s (63b):
/// the owner's devices may end a member's live session, which drops it from
/// the server's memory and leaves the transcript the member's.
[[nodiscard]] bool may_end(const std::string& owner, const std::string& person,
                           const Caller& caller) {
    if (may_see(owner, person, caller)) {
        return true;
    }
    return caller.has_value() && !caller->is_app() && caller->person.empty() &&
           members_record(person);
}

HttpResponse Handler::delete_session(const HttpRequest& request, std::string_view id) {
    if (!may_end(sessions_.owner(id), sessions_.person(id), request.caller) ||
        !sessions_.erase(id)) {
        return to_response(session_not_found(id));
    }
    // A turn it paused goes with it (60c).
    (void)take_paused(std::string{id});
    HttpResponse out;
    out.status = 204;
    out.content_type.clear();
    return out;
}

}  // namespace apogee::httpserver
