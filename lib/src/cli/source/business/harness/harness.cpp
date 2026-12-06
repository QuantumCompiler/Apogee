#include "harness/harness.h"

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

#include "contracts/errors.h"
#include "contracts/suggested_command.h"
#include "contracts/utf8.h"
#include "harness/context_windows.h"
#include "harness/roles.h"

namespace apogee::harness {
namespace {

/// Makes `text` UTF-8 in place. Whether it had to.
bool repair(std::string& text) {
    if (is_valid_utf8(text)) {
        return false;
    }
    text = valid_utf8(text);
    return true;
}

/// Whether everything `message` says is UTF-8 already.
[[nodiscard]] bool is_text(const ChatMessage& message) {
    const std::vector<ContentPart>& parts = message.content.parts();
    const bool content =
        parts.empty() ? is_valid_utf8(message.content.plain_text())
                      : std::ranges::all_of(parts, [](const ContentPart& part) {
                            return part.kind != ContentPart::Kind::Text || is_valid_utf8(part.text);
                        });
    return content && is_valid_utf8(message.tool_call_id) && is_valid_utf8(message.name) &&
           std::ranges::all_of(message.tool_calls, [](const ToolCall& call) {
               return is_valid_utf8(call.id) && is_valid_utf8(call.name) &&
                      is_valid_utf8(call.arguments);
           });
}

/// Makes everything `message` says UTF-8: its text, each text part of a
/// multi-part one, its tool calls. Nothing is rebuilt that did not need
/// mending, so a well-formed message is left exactly as it was.
void mend(ChatMessage& message) {
    if (message.content.parts().empty()) {
        if (std::string text = message.content.plain_text(); repair(text)) {
            message.content = std::move(text);
        }
    } else {
        std::vector<ContentPart> parts = message.content.parts();
        bool mended = false;
        for (ContentPart& part : parts) {
            if (part.kind == ContentPart::Kind::Text) {
                mended = repair(part.text) || mended;
            }
        }
        if (mended) {
            message.content = MessageContent::from_parts(std::move(parts));
        }
    }
    (void)repair(message.tool_call_id);
    (void)repair(message.name);
    for (ToolCall& call : message.tool_calls) {
        (void)repair(call.id);
        (void)repair(call.name);
        (void)repair(call.arguments);
    }
}

/// `request` mended, when any of its messages holds anything that is not
/// UTF-8; nothing -- and nothing copied -- in the ordinary case, when every
/// one already is. Every backend serializes a request with a strict dump, and
/// its text comes from everywhere: the user, a file, an attachment,
/// retrieved excerpts.
[[nodiscard]] std::optional<ChatRequest> mended(const ChatRequest& request) {
    if (std::ranges::all_of(request.messages, is_text)) {
        return std::nullopt;
    }
    ChatRequest copy = request;
    for (ChatMessage& message : copy.messages) {
        mend(message);
    }
    return copy;
}

/// `response` with everything the model wrote in it UTF-8.
[[nodiscard]] ChatResponse as_text(ChatResponse response) {
    mend(response.message);
    return response;
}

/// Characters per token for an estimate (63c): the same crude rule as
/// `agentloop::estimate_tokens` and the served token-count frame, which the
/// Harness cannot link -- about four characters to a token, rounded up.
constexpr std::size_t kCharactersPerToken = 4;

[[nodiscard]] std::int64_t estimated_tokens(std::size_t characters) {
    return static_cast<std::int64_t>((characters + kCharactersPerToken - 1) / kCharactersPerToken);
}

/// What a call cost when its provider reported nothing (63c): the prompt and
/// the answer estimated, so a metered call is never counted as free.
[[nodiscard]] Usage estimate_usage(const ChatRequest& request, const ChatResponse& response) {
    std::size_t prompt = 0;
    for (const ChatMessage& message : request.messages) {
        prompt += message.content.plain_text().size() + 1;
    }
    return Usage{
        .prompt_tokens = estimated_tokens(prompt),
        .completion_tokens = estimated_tokens(response.message.content.plain_text().size())};
}

/// Asks `gate` before a call; a refusal becomes the typed error every door
/// maps (`429 allowance_exhausted`, a task's `allowance` halt).
void admit_or_throw(CallGate& gate, const std::string& backend, bool metered,
                    ChatRequest* request) {
    if (const std::optional<GateRefusal> refusal = gate.admit(backend, metered, request);
        refusal.has_value()) {
        throw AllowanceExhaustedError(refusal->backend.empty() ? backend : refusal->backend,
                                      refusal->message, refusal->retry_after_seconds,
                                      refusal->resets_on);
    }
}

/// Tells `gate` what a returned call used, estimated when unreported.
void record_call(CallGate& gate, const std::string& backend, bool metered,
                 const ChatRequest& request, const ChatResponse& response) noexcept {
    try {
        if (response.usage.reported()) {
            gate.record(backend, metered, response.usage, false);
        } else {
            gate.record(backend, metered, estimate_usage(request, response), true);
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch): a count is never worth a turn
    }
}

std::string join_names(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name;
    }
    return out;
}

/// Inserts without overwriting: the FIRST registration of a key wins.
///
/// Matters for the model index. Two entries may declare the same `model:`, and
/// silently letting the later one win makes routing depend on map iteration
/// order — a bug that reproduces on one machine and not another.
void index_first_wins(std::map<std::string, LLMProvider*, std::less<>>& index,
                      const std::string& key, LLMProvider* provider) {
    if (key.empty()) {
        return;
    }
    index.emplace(key, provider);
}

/// `reason` without the `<name>: ` a provider's error opens with: the refusal
/// names the backend itself, so the factory's words follow it once.
[[nodiscard]] std::string without_name(const std::string& reason, std::string_view name) {
    const std::string prefix = std::string{name} + ": ";
    return reason.starts_with(prefix) ? reason.substr(prefix.size()) : reason;
}

}  // namespace

std::string normalize_route_key(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const char c : value) {
        if (c == '.' || c == ':') {
            out.push_back('-');
            continue;
        }
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// ---------------------------------------------------------------------------
// SimpleRouter
// ---------------------------------------------------------------------------

SimpleRouter::SimpleRouter(const Config& config,
                           const std::map<std::string, std::shared_ptr<LLMProvider>>& providers,
                           const SkippedBackends& skipped)
    : default_model_{config.models.default_backend} {
    for (const auto& [backend_name, backend_config] : config.backends) {
        const auto registered = providers.find(backend_name);
        if (registered == providers.end() || registered->second == nullptr) {
            // A config may name backends this process did not construct.
            continue;
        }
        LLMProvider* provider = registered->second.get();
        known_names_.push_back(backend_name);

        index_first_wins(by_key_, backend_name, provider);
        index_first_wins(by_normalized_key_, normalize_route_key(backend_name), provider);
        index_first_wins(by_model_, backend_config.model, provider);
        index_first_wins(by_normalized_model_, normalize_route_key(backend_config.model), provider);
    }

    // Providers registered without a matching config entry are still routable
    // by their key. Tests register a mock with no config entry, and refusing
    // to route it would make every downstream item's tests need a config file.
    for (const auto& [name, provider] : providers) {
        if (provider == nullptr || by_key_.contains(name)) {
            continue;
        }
        known_names_.push_back(name);
        index_first_wins(by_key_, name, provider.get());
        index_first_wins(by_normalized_key_, normalize_route_key(name), provider.get());
    }

    std::ranges::sort(known_names_);
    known_names_.erase(std::ranges::unique(known_names_).begin(), known_names_.end());

    // The configured backends that did not start (M26), in config order.
    for (const auto& [backend_name, backend_config] : config.backends) {
        const auto reason = skipped.find(backend_name);
        if (reason == skipped.end() || by_key_.contains(backend_name)) {
            continue;
        }
        unstarted_.push_back({.name = backend_name,
                              .model = backend_config.model,
                              .reason = without_name(reason->second, backend_name)});
    }
}

const SimpleRouter::Unstarted* SimpleRouter::unstarted(std::string_view key) const {
    if (key.empty()) {
        return nullptr;
    }
    const auto first = [this](const auto& names) -> const Unstarted* {
        const auto found = std::ranges::find_if(unstarted_, names);
        return found == unstarted_.end() ? nullptr : &*found;
    };
    const std::string normalized = normalize_route_key(key);
    // `lookup`'s rungs, in its order: the key, then the entry's `model:`,
    // each literal then normalized.
    if (const Unstarted* found = first([key](const Unstarted& entry) { return entry.name == key; });
        found != nullptr) {
        return found;
    }
    if (const Unstarted* found = first([&normalized](const Unstarted& entry) {
            return normalize_route_key(entry.name) == normalized;
        });
        found != nullptr) {
        return found;
    }
    if (const Unstarted* found = first(
            [key](const Unstarted& entry) { return !entry.model.empty() && entry.model == key; });
        found != nullptr) {
        return found;
    }
    return first([&normalized](const Unstarted& entry) {
        return !entry.model.empty() && normalize_route_key(entry.model) == normalized;
    });
}

LLMProvider* SimpleRouter::lookup(std::string_view key) const {
    if (key.empty()) {
        return nullptr;
    }
    // Rung 1: the backend key, literal then normalized.
    if (const auto it = by_key_.find(key); it != by_key_.end()) {
        return it->second;
    }
    if (const auto it = by_normalized_key_.find(normalize_route_key(key));
        it != by_normalized_key_.end()) {
        return it->second;
    }
    // Rung 2: a backend entry's `model:` field, literal then normalized.
    if (const auto it = by_model_.find(key); it != by_model_.end()) {
        return it->second;
    }
    if (const auto it = by_normalized_model_.find(normalize_route_key(key));
        it != by_normalized_model_.end()) {
        return it->second;
    }
    return nullptr;
}

LLMProvider& SimpleRouter::route(std::string_view model) const {
    if (!model.empty()) {
        if (LLMProvider* found = lookup(model); found != nullptr) {
            return *found;
        }
    }

    // Rung 3: the configured default.
    if (LLMProvider* found = lookup(default_model_); found != nullptr) {
        return *found;
    }

    const std::string requested{model.empty() ? std::string_view{"<default>"} : model};

    // What the refusal is about (M26): the backend asked for, or else the
    // default the request fell to, when it is configured but did not start.
    // Only that one -- `check` is where every skipped entry is listed.
    const Unstarted* fallen = unstarted(default_model_);
    const Unstarted* asked = model.empty() ? fallen : unstarted(model);
    const Unstarted* about = asked != nullptr ? asked : fallen;

    std::string message;
    if (about == nullptr) {
        message = "no backend serves '" + requested + "'";
    } else {
        if (about != asked) {
            message = "no backend serves '" + requested + "', and ";
        }
        message += (about == fallen ? "the default backend '" : "backend '") + about->name + "'";
        if (about == asked && !model.empty() && model != about->name) {
            message += " (for '" + requested + "')";
        }
        message += " is configured but could not be started: " + about->reason;
    }
    if (!known_names_.empty()) {
        // What started -- never called the configuration, which it is not
        // while any entry was skipped.
        message += " (started backends: " + join_names(known_names_) + ")";
        if (about == nullptr && default_model_.empty()) {
            message += "; no models.default is set -- '" + harness::printed_program() +
                       " config set-default <name>'";
        }
    } else if (!unstarted_.empty()) {
        message += " (no backend started; '" + harness::printed_program() + " check' says why)";
    } else {
        message += " -- no backends are configured; add one with '" + harness::printed_program() +
                   " config add-backend'";
    }
    if (about == nullptr) {
        throw NoAvailableBackendError(requested, message);
    }
    throw NoAvailableBackendError(requested, message, about->name, about->reason);
}

// ---------------------------------------------------------------------------
// Harness
// ---------------------------------------------------------------------------

/// An embedder behind its backend's lane (59c): what `embedder_for` hands
/// out while lanes are set, so an embedding waits its turn as a chat does.
class Harness::LanedEmbedder final : public EmbeddingCapable {
public:
    LanedEmbedder(const Harness& harness, LLMProvider& provider, EmbeddingCapable& inner)
        : harness_{harness}, provider_{provider}, inner_{inner} {}

    [[nodiscard]] std::vector<std::vector<float>> embed(
        const std::vector<std::string>& inputs, const CancellationToken& cancellation) override {
        // An embedding is a model call too (63c): asked of the gate in force
        // before it is made, and counted -- its inputs estimated, since no
        // embedder reports tokens -- after it returns.
        const std::shared_ptr<CallGate> gate = harness_.active_gate();
        const std::string backend = gate != nullptr ? harness_.registered_name(provider_) : "";
        const bool metered = gate != nullptr && inner_.embedding_is_metered();
        if (gate != nullptr) {
            admit_or_throw(*gate, backend, metered, nullptr);
        }
        std::vector<std::vector<float>> vectors;
        {
            const Lanes::Ticket ticket = harness_.take_lane(provider_, {}, cancellation);
            vectors = inner_.embed(inputs, cancellation);
        }
        if (gate != nullptr) {
            std::size_t characters = 0;
            for (const std::string& input : inputs) {
                characters += input.size();
            }
            gate->record(backend, metered, Usage{.prompt_tokens = estimated_tokens(characters)},
                         true);
        }
        return vectors;
    }

    [[nodiscard]] std::size_t embedding_dimensions() const noexcept override {
        return inner_.embedding_dimensions();
    }

    [[nodiscard]] std::string embedding_model_name() const override {
        return inner_.embedding_model_name();
    }

    [[nodiscard]] bool embedding_is_metered() const noexcept override {
        return inner_.embedding_is_metered();
    }

private:
    const Harness& harness_;
    LLMProvider& provider_;
    EmbeddingCapable& inner_;
};

/// The server's models as the memory check sees them (59c).
class Harness::Residents final : public AdmissionHost {
public:
    explicit Residents(const Harness& harness) : harness_{harness} {}

    [[nodiscard]] std::vector<ResidentModel> resident_models(
        std::string_view except) const override {
        std::vector<ResidentModel> out;
        for (const auto& [name, provider] : harness_.providers_) {
            if (provider == nullptr || name == except || harness_.resident(name) != true) {
                continue;
            }
            ResidentModel model{.backend = name};
            const auto* holding = dynamic_cast<const ResidencyHolding*>(provider.get());
            model.held =
                harness_.hold_every_model_ || (holding != nullptr && holding->held_resident());
            const LaneLoad load = harness_.lanes_->load(harness_.lane_for(name).key);
            model.busy = load.running > 0 || load.waiting > 0;
            {
                const std::lock_guard lock{*harness_.state_};
                if (const auto used = harness_.last_used_.find(name);
                    used != harness_.last_used_.end()) {
                    model.last_used = used->second;
                }
            }
            out.push_back(std::move(model));
        }
        return out;
    }

    bool release(std::string_view backend) override {
        const auto found = harness_.providers_.find(std::string{backend});
        if (found == harness_.providers_.end() || found->second == nullptr) {
            return false;
        }
        auto* holding = dynamic_cast<ResidencyHolding*>(found->second.get());
        if (holding == nullptr) {
            return false;
        }
        bool released = false;
        const bool idle = harness_.lanes_->run_if_idle(harness_.lane_for(backend).key,
                                                       [&] { released = holding->release_now(); });
        return idle && released;
    }

private:
    const Harness& harness_;
};

Harness::Harness(Config config) : config_{std::move(config)} {}

Harness::~Harness() = default;
Harness::Harness(Harness&&) noexcept = default;
Harness& Harness::operator=(Harness&&) noexcept = default;

void Harness::register_provider(std::string name, std::shared_ptr<LLMProvider> provider) {
    if (provider != nullptr) {
        // A rebuilt backend keeps the session's hold and its listener (27e).
        attach_residency(name, *provider);
        // And one that did not start before has now (M26).
        skipped_.erase(name);
    }
    providers_[std::move(name)] = std::move(provider);
}

void Harness::note_skipped(std::string name, std::string reason) {
    if (const auto registered = providers_.find(name);
        registered != providers_.end() && registered->second != nullptr) {
        // A rebuild that failed keeps the provider it had: it still runs.
        return;
    }
    skipped_.insert_or_assign(std::move(name), std::move(reason));
}

void Harness::attach_residency(const std::string& name, LLMProvider& provider) const {
    if (auto* holding = dynamic_cast<ResidencyHolding*>(&provider); holding != nullptr) {
        const std::lock_guard lock{*state_};
        holding->hold_resident(held_.contains(name));
    }
    if (auto* reporting = dynamic_cast<StatusReporting*>(&provider); reporting != nullptr) {
        if (load_listener_) {
            // The name shared, not copied: a listener is copied wherever a
            // provider keeps it.
            reporting->set_load_listener(
                [listener = load_listener_, backend = std::make_shared<const std::string>(name)](
                    const StatusEvent& event) { listener(*backend, event); });
        } else {
            reporting->set_load_listener({});
        }
    }
}

void Harness::use_default_router() {
    router_ = std::make_unique<SimpleRouter>(config_, providers_, skipped_);
}

void Harness::set_router(std::unique_ptr<ModelRouter> router) {
    router_ = std::move(router);
}

std::vector<std::string> Harness::provider_names() const {
    std::vector<std::string> names;
    names.reserve(providers_.size());
    for (const auto& [name, unused] : providers_) {
        names.push_back(name);
    }
    return names;
}

std::shared_ptr<LLMProvider> Harness::shared_provider(std::string_view name) const {
    const auto it = providers_.find(std::string{name});
    return it == providers_.end() ? nullptr : it->second;
}

LLMProvider& Harness::provider(std::string_view name) const {
    const auto it = providers_.find(std::string{name});
    if (it == providers_.end() || it->second == nullptr) {
        throw ProviderNotRegisteredError(std::string{name});
    }
    return *it->second;
}

LLMProvider& Harness::route(std::string_view model) const {
    if (router_ == nullptr) {
        throw NoAvailableBackendError(
            std::string{model},
            "the harness has no router -- call use_default_router() after registering providers");
    }
    return router_->route(model);
}

const std::string& Harness::default_model() const noexcept {
    return config_.models.default_backend;
}

void Harness::set_active_suite(std::string suite) {
    config_.models.default_suite = std::move(suite);
    if (holding_suite_) {
        hold_suite_members();
    }
}

bool Harness::pin_model(std::string_view name, std::string model) {
    const auto entry = config_.backends.find(name);
    if (entry == config_.backends.end()) {
        return false;
    }
    const auto saved = unpinned_.find(entry->first);
    if (model.empty()) {
        if (saved != unpinned_.end()) {
            entry->second.model = saved->second;
            unpinned_.erase(saved);
        }
        return true;
    }
    if (saved == unpinned_.end()) {
        unpinned_.emplace(entry->first, entry->second.model);
    }
    entry->second.model = std::move(model);
    return true;
}

void Harness::observe_turns(TurnObserver observer) {
    turn_observer_ = std::move(observer);
}

void Harness::heard(const LLMProvider& provider) const noexcept {
    if (!turn_observer_) {
        return;
    }
    try {
        const std::lock_guard lock{*state_};
        for (const auto& [name, registered] : providers_) {
            if (registered.get() == &provider) {
                turn_observer_(name);
                return;
            }
        }
    } catch (...) {
        // An observer's failure costs its record, never the turn.
    }
}

void Harness::set_call_gate(std::shared_ptr<CallGate> gate) {
    call_gate_ = std::move(gate);
}

std::shared_ptr<CallGate> Harness::active_gate() const {
    // A thread's scope (a served request's) wins; then this Harness's own;
    // then the process's (a member's child). None: nothing is asked.
    std::shared_ptr<CallGate> scoped = scoped_call_gate();
    return scoped != nullptr ? scoped : call_gate_;
}

Harness::Gated Harness::gate_call(const LLMProvider& provider, const ChatRequest& request,
                                  std::optional<ChatRequest>& sent) const {
    Gated gated;
    gated.gate = active_gate();
    if (gated.gate == nullptr) {
        return gated;  // byte for byte as before: no copy, no question
    }
    if (!sent.has_value()) {
        sent = request;
    }
    gated.backend = registered_name(provider);
    gated.metered = provider.generation_is_metered();
    admit_or_throw(*gated.gate, gated.backend, gated.metered, &*sent);
    return gated;
}

ChatResponse Harness::chat(const ChatRequest& request,
                           const CancellationToken& cancellation) const {
    std::optional<ChatRequest> sent = mended(request);
    LLMProvider& provider = route(request.model);
    const Gated gated = gate_call(provider, request, sent);
    const Lanes::Ticket lane = take_lane(provider, {}, cancellation);
    ChatResponse response =
        as_text(provider.chat(sent.has_value() ? *sent : request, cancellation));
    if (gated.gate != nullptr) {
        record_call(*gated.gate, gated.backend, gated.metered, *sent, response);
    }
    heard(provider);
    return response;
}

ChatResponse Harness::stream_chat(const ChatRequest& request, const StreamOptions& options) const {
    // One stream each for the answer and the reasoning, so each sink is
    // handed whole characters. A sink the caller left unset stays unset: a
    // provider may stream only when asked to.
    Utf8Stream answer;
    Utf8Stream thinking;
    const auto say = [](const auto& sink, const std::string& text) {
        if (!text.empty()) {
            sink(text);
        }
    };
    StreamOptions whole = options;
    if (options.on_thinking) {
        whole.on_thinking = [&](std::string_view piece) {
            say(options.on_thinking, thinking.feed(piece));
        };
    }
    if (options.on_token) {
        whole.on_token = [&](std::string_view piece) {
            // The answer begun, the reasoning is over: its unfinished
            // character is said now, so a surface still shows reasoning
            // before answer. An empty piece begins nothing.
            if (!piece.empty() && options.on_thinking) {
                say(options.on_thinking, thinking.flush());
            }
            say(options.on_token, answer.feed(piece));
        };
    }
    std::optional<ChatRequest> sent = mended(request);
    LLMProvider& provider = route(request.model);
    const Gated gated = gate_call(provider, request, sent);
    const Lanes::Ticket lane = take_lane(provider, options.on_status, options.cancellation);
    ChatResponse response = provider.stream_chat(sent.has_value() ? *sent : request, whole);
    // A stream that ended inside a character ends in U+FFFD, said as its
    // last piece -- the same text the response and history keep.
    if (options.on_thinking) {
        say(options.on_thinking, thinking.flush());
    }
    if (options.on_token) {
        say(options.on_token, answer.flush());
    }
    if (gated.gate != nullptr) {
        record_call(*gated.gate, gated.backend, gated.metered, *sent, response);
    }
    heard(provider);
    return as_text(std::move(response));
}

ChatResponse Harness::complete(const ChatRequest& request,
                               const CancellationToken& cancellation) const {
    std::optional<ChatRequest> sent = mended(request);
    LLMProvider& provider = route(request.model);
    const Gated gated = gate_call(provider, request, sent);
    const Lanes::Ticket lane = take_lane(provider, {}, cancellation);
    ChatResponse response =
        as_text(provider.complete(sent.has_value() ? *sent : request, cancellation));
    if (gated.gate != nullptr) {
        record_call(*gated.gate, gated.backend, gated.metered, *sent, response);
    }
    heard(provider);
    return response;
}

std::vector<ModelInfo> Harness::list_all_models(const CancellationToken& cancellation) const {
    std::vector<ModelInfo> all;
    for (const auto& [name, provider] : providers_) {
        if (provider == nullptr) {
            continue;
        }
        try {
            std::vector<ModelInfo> models = provider->list_models(cancellation);
            all.insert(all.end(), models.begin(), models.end());
        } catch (const HarnessError&) {
            // One unreachable backend must not empty the list. A user running
            // `apogee models` with a bad API key still needs to see the rest.
            continue;
        }
    }
    return all;
}

bool Harness::can_embed(std::string_view model) const noexcept {
    return embedder_for(model) != nullptr;
}

EmbeddingCapable* Harness::embedder_for(std::string_view model) const noexcept {
    try {
        // The one place a capability cast lives. Callers ask can_embed() /
        // embedder_for() and never learn that a cast was involved.
        LLMProvider& provider = route(model);
        auto* embedder = dynamic_cast<EmbeddingCapable*>(&provider);
        if (embedder == nullptr || (lanes_ == nullptr && active_gate() == nullptr)) {
            return embedder;
        }
        // Served: the same embedder behind its lane (59c), one per backend,
        // and asked of the call gate in force at each embedding (63c).
        const std::string name = registered_name(provider);
        const std::lock_guard lock{*state_};
        std::unique_ptr<LanedEmbedder>& laned = laned_embedders_[name];
        if (laned == nullptr) {
            laned = std::make_unique<LanedEmbedder>(*this, provider, *embedder);
        }
        return laned.get();
    } catch (const HarnessError&) {
        return nullptr;
    } catch (const std::exception&) {
        return nullptr;
    }
}

bool Harness::can_list_catalog(std::string_view model) const noexcept {
    return catalog_for(model) != nullptr;
}

CatalogListing* Harness::catalog_for(std::string_view model) const noexcept {
    try {
        return dynamic_cast<CatalogListing*>(&route(model));
    } catch (const HarnessError&) {
        return nullptr;
    }
}

bool Harness::uses_in_text_tool_calls(std::string_view model) const noexcept {
    try {
        const auto* caller = dynamic_cast<const InTextToolCalling*>(&route(model));
        return caller != nullptr && caller->uses_in_text_tool_calls();
    } catch (const HarnessError&) {
        return false;
    }
}

std::optional<std::int64_t> Harness::count_prompt_tokens(
    std::string_view model, const ChatRequest& request) const noexcept {
    try {
        LLMProvider& provider = route(model);
        auto* counter = dynamic_cast<TokenCounting*>(&provider);
        if (counter == nullptr) {
            return std::nullopt;
        }
        // A count reads the model too: it takes the lane (59c). Turned away
        // or cancelled, the caller estimates, as it does for any "not now".
        const Lanes::Ticket lane = take_lane(provider, {}, {});
        const std::int64_t tokens = counter->count_prompt_tokens(request);
        // A provider signals "not right now" with a negative count rather than
        // by throwing: an unloaded model is an ordinary state, not an error,
        // and the caller's fallback is an estimate either way.
        if (tokens < 0) {
            return std::nullopt;
        }
        return tokens;
    } catch (const HarnessError&) {
        return std::nullopt;
    } catch (const std::exception&) {
        // Counting is a measurement, never the point of the call. A tokenizer
        // that throws must not take down the turn it was measuring.
        return std::nullopt;
    }
}

bool Harness::generation_is_metered(std::string_view model) const noexcept {
    try {
        return route(model).generation_is_metered();
    } catch (const HarnessError&) {
        return true;
    }
}

bool Harness::accepts_images(std::string_view model) const noexcept {
    try {
        const auto* vision = dynamic_cast<const VisionCapable*>(&route(model));
        // Not declaring the capability means "yes" -- see the header.
        return vision == nullptr || vision->accepts_images();
    } catch (const HarnessError&) {
        return true;
    }
}

void Harness::resume_conversation(std::string_view model,
                                  std::string_view conversation_id) const noexcept {
    try {
        if (auto* caching = dynamic_cast<ConversationCaching*>(&route(model)); caching != nullptr) {
            caching->resume_conversation(conversation_id);
        }
    } catch (const std::exception&) {
        // A conversation not restored is read again: never worth a failure.
        return;
    }
}

void Harness::save_conversation(std::string_view model, std::string_view conversation_id,
                                const StatusSink& on_status) const noexcept {
    try {
        if (auto* caching = dynamic_cast<ConversationCaching*>(&route(model)); caching != nullptr) {
            caching->save_conversation(conversation_id, on_status);
        }
    } catch (const std::exception&) {
        // The same: a state not saved is read again next time.
        return;
    }
}

bool Harness::accepts_audio(std::string_view model) const noexcept {
    try {
        const auto* audio = dynamic_cast<const AudioCapable*>(&route(model));
        // Not declaring it means "no" -- see AudioCapable.
        return audio != nullptr && audio->accepts_audio();
    } catch (const HarnessError&) {
        return false;
    }
}

std::string_view to_string(Medium medium) noexcept {
    switch (medium) {
        case Medium::Image:
            return "an image";
        case Medium::Audio:
            return "audio";
        case Medium::Video:
            return "a video";
    }
    return "media";
}

bool Harness::accepts_video(std::string_view model) const noexcept {
    try {
        const auto* video = dynamic_cast<const VideoCapable*>(&route(model));
        // Not declaring it means "no" -- see VideoCapable.
        return video != nullptr && video->accepts_video();
    } catch (const HarnessError&) {
        return false;
    }
}

bool Harness::can_read(std::string_view model, Medium medium) const noexcept {
    switch (medium) {
        case Medium::Image:
            return accepts_images(model);
        case Medium::Audio:
            return accepts_audio(model);
        case Medium::Video:
            return accepts_video(model);
    }
    return false;
}

int Harness::audio_sample_rate(std::string_view model) const noexcept {
    try {
        const auto* audio = dynamic_cast<const AudioCapable*>(&route(model));
        return audio != nullptr && audio->accepts_audio() ? audio->audio_sample_rate() : 0;
    } catch (const HarnessError&) {
        return 0;
    }
}

ModelBehavior Harness::model_behavior_for(std::string_view model) const {
    try {
        const auto* reporter = dynamic_cast<const ModelBehaviorReporting*>(&route(model));
        // The zero value means unknown, and unknown means permissive. Returning
        // it for an unroutable model is deliberate: a caller asking about
        // behavior should not have to handle a routing failure as well.
        return reporter == nullptr ? ModelBehavior{} : reporter->model_behavior();
    } catch (const HarnessError&) {
        return ModelBehavior{};
    }
}

std::optional<StatusEvent> Harness::model_status(std::string_view backend_name) const {
    const auto it = providers_.find(std::string{backend_name});
    if (it == providers_.end() || it->second == nullptr) {
        return std::nullopt;
    }
    const auto* reporter = dynamic_cast<const StatusReporting*>(it->second.get());
    if (reporter == nullptr) {
        return std::nullopt;
    }
    return reporter->model_status();
}

bool Harness::preload_model(std::string_view backend_name, const StatusSink& on_status) const {
    const auto it = providers_.find(std::string{backend_name});
    if (it == providers_.end() || it->second == nullptr) {
        return false;
    }
    auto* reporter = dynamic_cast<StatusReporting*>(it->second.get());
    if (reporter == nullptr) {
        return false;
    }
    reporter->preload(on_status);
    return true;
}

void Harness::hold_in_use(const std::vector<std::string>& backends) {
    const std::lock_guard lock{*state_};
    held_.clear();
    for (const std::string& name : backends) {
        // A provider is registered under the config's key, which a member
        // names as backend names are matched: case aside.
        const auto entry = config_.backends.find(name);
        held_.insert(entry != config_.backends.end() ? entry->first : name);
    }
    for (const auto& [name, provider] : providers_) {
        if (auto* holding = dynamic_cast<ResidencyHolding*>(provider.get()); holding != nullptr) {
            holding->hold_resident(held_.contains(name));
        }
    }
}

std::vector<std::string> Harness::held() const {
    const std::lock_guard lock{*state_};
    return {held_.begin(), held_.end()};
}

void Harness::hold_active_suite(bool on) {
    if (!on) {
        release_holds();
        return;
    }
    holding_suite_ = true;
    hold_suite_members();
}

void Harness::release_holds() noexcept {
    const std::lock_guard lock{*state_};
    holding_suite_ = false;
    held_.clear();
    for (const auto& [name, provider] : providers_) {
        if (auto* holding = dynamic_cast<ResidencyHolding*>(provider.get()); holding != nullptr) {
            holding->hold_resident(false);
        }
    }
}

void Harness::hold_suite_members() {
    std::vector<std::string> backends;
    if (const SuiteConfig* suite = active_suite(config_); suite != nullptr) {
        for (const SuiteBackend& member : suite_backends(*suite)) {
            backends.push_back(member.backend);
        }
    }
    hold_in_use(backends);
}

void Harness::listen_for_loads(LoadListener listener) {
    load_listener_ = std::move(listener);
    for (const auto& [name, provider] : providers_) {
        if (provider != nullptr) {
            attach_residency(name, *provider);
        }
    }
}

std::optional<bool> Harness::resident(std::string_view backend) const {
    const auto it = providers_.find(std::string{backend});
    if (it == providers_.end() || it->second == nullptr) {
        return std::nullopt;
    }
    // Only a model this process holds has a residency to report: a vendor
    // CLI says "ready" with nothing of its own in memory.
    if (dynamic_cast<const ResidencyHolding*>(it->second.get()) == nullptr) {
        return std::nullopt;
    }
    const auto* reporter = dynamic_cast<const StatusReporting*>(it->second.get());
    if (reporter == nullptr) {
        return std::nullopt;
    }
    return reporter->model_status().type == StatusEvent::Type::ModelReady;
}

WarmResult Harness::warm(const std::vector<std::string>& backends,
                         const WarmProgress& progress) const {
    WarmResult result;
    std::vector<std::string> to_load;
    for (const std::string& name : backends) {
        const std::optional<bool> loaded = resident(name);
        if (!loaded.has_value()) {
            continue;  // nothing of its own to load: never a request to warm it
        }
        if (*loaded) {
            result.resident.push_back(name);
        } else {
            to_load.push_back(name);
        }
    }
    for (std::size_t i = 0; i < to_load.size(); ++i) {
        const std::string& name = to_load[i];
        if (progress) {
            progress(name, i + 1, to_load.size());
        }
        try {
            (void)preload_model(name, {});
            result.loaded.push_back(name);
        } catch (const std::exception& e) {
            result.failed.emplace_back(name, e.what());
        }
    }
    return result;
}

std::int64_t Harness::context_window_for_model(std::string_view model) const {
    const std::string resolved = resolve_chat_backend(config_, model);
    const std::string_view name{resolved};
    const BackendConfig* backend = config_.find_backend(name);

    // An explicit context_size on the backend entry always wins: the user
    // knows something we do not, such as a model served with a deliberately
    // shortened window. The active suite's pin is that entry's, while the
    // suite is active (27d) -- the window the factory built the backend at.
    const std::int64_t configured =
        backend != nullptr ? backend_as_run(config_, name).context_size.value_or(0) : 0;
    if (configured > 0) {
        return configured;
    }

    // Then a backend that sizes its own window: a local model's is fitted to
    // the model and the machine at load (26a), which no table of names knows.
    if (const auto it = providers_.find(resolved);
        it != providers_.end() && it->second != nullptr) {
        if (const auto* reporter = dynamic_cast<const ContextWindowReporting*>(it->second.get());
            reporter != nullptr) {
            try {
                if (const std::int64_t window = reporter->context_window(); window > 0) {
                    return window;
                }
            } catch (const std::exception&) {
                // Unknown, as the table below says for a model it lacks.
            }
        }
    }

    // Fall back on the entry's model name, not the routing key -- the table
    // is keyed by model family, and the backend key is often a nickname.
    const std::string_view model_name =
        backend != nullptr && !backend->model.empty() ? std::string_view{backend->model} : name;
    return resolve_context_window(configured, model_name);
}

// ---------------------------------------------------------------------------
// Lanes (59c)
// ---------------------------------------------------------------------------

void Harness::set_lanes(Lanes* lanes) noexcept {
    lanes_ = lanes;
}

void Harness::set_admission(const Admission* admission, bool hold_every_model) noexcept {
    admission_ = admission;
    hold_every_model_ = hold_every_model;
}

std::string Harness::registered_name(const LLMProvider& provider) const {
    for (const auto& [name, registered] : providers_) {
        if (registered.get() == &provider) {
            return name;
        }
    }
    return std::string{provider.backend_name()};
}

Lane Harness::lane_for(std::string_view backend) const {
    const auto found = providers_.find(std::string{backend});
    if (found != providers_.end() && found->second != nullptr) {
        if (const auto* concurrent = dynamic_cast<const ConcurrentCalls*>(found->second.get());
            concurrent != nullptr) {
            Lane lane = concurrent->lane();
            if (!lane.key.empty()) {
                return lane;
            }
        }
    }
    // The safe default: its own entry's lane, one call at a time.
    return Lane{.key = "backend:" + std::string{backend}, .width = 1, .cloud = false};
}

std::optional<LaneLoad> Harness::lane_load(std::string_view backend) const {
    if (lanes_ == nullptr || !providers_.contains(std::string{backend})) {
        return std::nullopt;
    }
    return lanes_->load(lane_for(backend).key);
}

std::string Harness::lane_refusal(std::string_view model) const noexcept {
    if (lanes_ == nullptr) {
        return {};
    }
    try {
        const std::string name = registered_name(route(model));
        if (!lanes_->full(lane_for(name))) {
            return {};
        }
        return name + ": " + std::to_string(lanes_->options().queue_limit) +
               " calls are waiting (the queue limit) -- try again";
    } catch (const std::exception&) {
        return {};
    }
}

Lanes::Ticket Harness::take_lane(const LLMProvider& provider, const StatusSink& on_status,
                                 const CancellationToken& cancellation) const {
    if (lanes_ == nullptr) {
        return {};
    }
    const std::string name = registered_name(provider);
    const StatusSink& said = on_status ? on_status : current_status_sink();
    Lanes::Ticket ticket =
        lanes_->acquire(lane_for(name), name, current_caller(), said, cancellation);
    if (admission_ != nullptr && ticket.held() && resident(name) == false) {
        Residents residents{*this};
        admission_->admit(residents, name, said, cancellation);
    }
    {
        const std::lock_guard lock{*state_};
        last_used_[name] = std::chrono::steady_clock::now();
    }
    return ticket;
}

// ---------------------------------------------------------------------------
// SessionHold
// ---------------------------------------------------------------------------

SessionHold::SessionHold(Harness& harness) : harness_{harness} {
    harness_.hold_active_suite(true);
}

SessionHold::~SessionHold() {
    harness_.release_holds();
}

}  // namespace apogee::harness
