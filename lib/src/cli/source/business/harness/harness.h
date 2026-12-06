#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "contracts/behavior.h"
#include "contracts/config.h"
#include "contracts/provider.h"
#include "contracts/types.h"
#include "harness/admission.h"
#include "harness/lanes.h"

/// The registry and router: the harness proper.
///
/// Surfaces hold a Harness, not a provider. They name a model; the router
/// decides which backend serves it. That indirection is what makes
/// mid-conversation model switching a lookup rather than a reconstruction, and
/// what lets `apogee complete -m anything` work without the command knowing a
/// single backend type.
namespace apogee::harness {

/// Decides which provider serves a model name.
class ModelRouter {
public:
    ModelRouter() = default;
    virtual ~ModelRouter() = default;
    ModelRouter(const ModelRouter&) = delete;
    ModelRouter& operator=(const ModelRouter&) = delete;
    ModelRouter(ModelRouter&&) = delete;
    ModelRouter& operator=(ModelRouter&&) = delete;

    /// The provider for `model`, or throws NoAvailableBackendError.
    /// An empty name means "the configured default".
    [[nodiscard]] virtual LLMProvider& route(std::string_view model) const = 0;
};

/// Normalizes a routing key: lowercased, with `.` and `:` folded to `-`.
///
/// Exists because the same model gets written three ways across a config file
/// and a command line — `Qwen3.5`, `qwen3:5`, `qwen3-5` — and a user who typed
/// one should not get "no such backend" because the file spells it another.
[[nodiscard]] std::string normalize_route_key(std::string_view value);

/// The configured backends this process could not start, each with the
/// factory's reason, by entry name (M26).
using SkippedBackends = std::map<std::string, std::string, std::less<>>;

/// The three-rung router.
///
///   1. exact backend key         — `backends:` map key
///   2. a backend entry's `model:` field
///   3. the configured default    — `models.default`
///
/// Each rung tries the literal name first, then the normalized form, before
/// falling to the next. Rung order is the whole design: a backend KEY must beat
/// another entry's model field, or two entries pointing at the same model make
/// `-m <key>` ambiguous.
///
/// A fourth rung — "if exactly one backend is registered, use it" — is
/// deliberately absent (2026-08-25). It papers over an unset `models.default`
/// in a way that stops working the moment a second backend is added, which is
/// precisely when a user has the least idea why routing changed. A clear "set
/// models.default" is the better failure.
///
/// The refusal is said here once, for every surface (M26). When what it is
/// about -- the backend asked for, or else the default the request fell to --
/// is a configured backend that could not be started, it names that one
/// backend (`check` lists every skipped entry), says it is configured but
/// could not be started, and gives the factory's reason and remedy. Its list
/// is the backends that started, never the configuration.
class SimpleRouter final : public ModelRouter {
public:
    /// `providers` maps a backend key to its provider. Entries in `config`
    /// with no registered provider are not routed to: a config may name a
    /// backend this process did not construct. `skipped` names the ones the
    /// factory could not start, with why: never routed to either, but named,
    /// with that reason, by the refusal that is about one.
    SimpleRouter(const Config& config,
                 const std::map<std::string, std::shared_ptr<LLMProvider>>& providers,
                 const SkippedBackends& skipped = {});

    [[nodiscard]] LLMProvider& route(std::string_view model) const override;

private:
    /// A configured backend that could not be started, as a refusal says it.
    struct Unstarted {
        std::string name{};
        /// The entry's `model:`, so a name routed by it finds the entry.
        std::string model{};
        /// The factory's reason, without the entry's name it opens with.
        std::string reason{};
    };

    [[nodiscard]] LLMProvider* lookup(std::string_view key) const;

    /// The unstarted entry `key` names, through the rungs `lookup` walks, or
    /// nullptr.
    [[nodiscard]] const Unstarted* unstarted(std::string_view key) const;

    /// Both indexes are built once at construction: routing happens per turn,
    /// and rebuilding a map per turn to save a few hundred bytes is the wrong
    /// trade.
    std::map<std::string, LLMProvider*, std::less<>> by_key_;
    std::map<std::string, LLMProvider*, std::less<>> by_normalized_key_;
    std::map<std::string, LLMProvider*, std::less<>> by_model_;
    std::map<std::string, LLMProvider*, std::less<>> by_normalized_model_;
    std::string default_model_;
    /// Names of registered backends, for the error message. A routing failure
    /// that does not say what WOULD have worked just sends the user to the
    /// config file to guess.
    std::vector<std::string> known_names_;
    /// The configured backends that did not start, in config order (M26).
    std::vector<Unstarted> unstarted_;
};

/// What a model may be asked to read besides text (26e).
enum class Medium : std::uint8_t { Image, Audio, Video };

/// "an image", "audio", "a video".
[[nodiscard]] std::string_view to_string(Medium medium) noexcept;

/// Hears a load any registered provider makes (27e): the backend it is
/// registered under, and the event -- `ModelLoading` at the start, then
/// `ModelReady`, or `ModelLoading` with phase `Error`.
using LoadListener = std::function<void(std::string_view backend, const StatusEvent& event)>;

/// How far a warmup walk is (27e): the backend loading now, the item it is
/// of how many -- the shape a busy line's sink takes.
using WarmProgress =
    std::function<void(std::string_view backend, std::size_t done, std::size_t total)>;

/// What a warmup walk did (27e).
struct WarmResult {
    /// Loaded by the walk, in its order.
    std::vector<std::string> loaded;
    /// Already in memory: nothing to do.
    std::vector<std::string> resident;
    /// Could not be loaded -- the backend, and why. Its first use will fail
    /// the same way, so the walk goes on rather than stopping a session.
    std::vector<std::pair<std::string, std::string>> failed;
};

/// Owns the providers and routes requests to them.
class Harness : public ProviderRegistry {
public:
    explicit Harness(Config config);
    ~Harness() override;

    Harness(const Harness&) = delete;
    Harness& operator=(const Harness&) = delete;
    Harness(Harness&&) noexcept;
    Harness& operator=(Harness&&) noexcept;

    /// Registers `provider` under `name`. Replaces any existing registration —
    /// a caller rebuilding one backend should not have to tear down the rest.
    void register_provider(std::string name, std::shared_ptr<LLMProvider> provider) override;

    /// Builds a SimpleRouter over the currently registered providers and the
    /// backends noted as skipped. Call after registering; re-call after
    /// registering more.
    void use_default_router() override;

    /// Keeps `name` as a configured backend that could not be started, with
    /// why, for the next router's refusal (M26). Ignored while a provider is
    /// registered under `name` -- it runs -- and forgotten when one is.
    void note_skipped(std::string name, std::string reason) override;

    /// Installs the turn observer (28c): told the backend's name after each
    /// `chat`, `stream_chat` or `complete` that returns.
    void observe_turns(TurnObserver observer) override;

    /// Installs this Harness's call gate (63c): asked before every model call
    /// -- `chat`, `stream_chat`, `complete`, an embedding through
    /// `embedder_for` -- and told what each used after it returns, the
    /// unreported estimated. A thread's `CallGateScope` wins over it. With
    /// none in force, nothing changes. A refusal throws
    /// `AllowanceExhaustedError` before the call is made.
    void set_call_gate(std::shared_ptr<CallGate> gate);

    /// The gate a call made on this thread now asks, or null.
    [[nodiscard]] std::shared_ptr<CallGate> active_gate() const;

    void set_router(std::unique_ptr<ModelRouter> router);

    [[nodiscard]] const Config& config() const noexcept override {
        return config_;
    }

    /// Registered backend keys, sorted.
    [[nodiscard]] std::vector<std::string> provider_names() const;

    /// The provider registered under `name`.
    /// Throws ProviderNotRegisteredError when there is none.
    [[nodiscard]] LLMProvider& provider(std::string_view name) const;

    /// The provider registered under `name`, shared, or null when there is
    /// none (62b): what a reloaded server's next Harness carries over for an
    /// entry that did not change, so a loaded model stays loaded.
    [[nodiscard]] std::shared_ptr<LLMProvider> shared_provider(std::string_view name) const;

    /// The provider that serves `model`. Throws NoAvailableBackendError.
    [[nodiscard]] LLMProvider& route(std::string_view model) const;

    /// `models.default` from config.
    [[nodiscard]] const std::string& default_model() const noexcept;

    /// Makes `suite` the one every role resolves under, "" for none (27d):
    /// this harness's view of the config, as `--suite` and `/suite` set it --
    /// never the file. A backend the switch re-pins needs rebuilding to run
    /// at its new window; the caller, who can build providers, does that
    /// (`backends::rebuild_providers`). While a session holds its suite
    /// (`SessionHold`), the hold moves with it (27e).
    void set_active_suite(std::string suite);

    /// Runs backend `name` on `model` in place of the model its entry names
    /// (33): this harness's view of the config, as `-m` or `/model` pins a
    /// vendor roster's model on its owner's entry -- never the file. An empty
    /// `model` restores the entry's own. As after `set_active_suite`, the
    /// caller, who can build providers, rebuilds `name` for the pin to run
    /// (`backends::rebuild_providers`). False when no entry is named `name`.
    bool pin_model(std::string_view name, std::string model);

    // --- Request paths -----------------------------------------------------
    //
    // Thin: route, then delegate. They exist so a surface holds one object
    // rather than a provider plus a router, and so routing failures are
    // reported in one place.
    //
    // And text crosses them both ways as UTF-8, in the one place every model
    // call does (`contracts/utf8.h`). Out: a request whose messages hold
    // anything ill-formed -- a user's bytes, a file's, an excerpt's -- reaches
    // its provider mended, since every backend serializes it with a strict
    // JSON dump. Back: a streamed piece is handed on in whole characters --
    // one split across pieces arrives whole, and a stream that ends inside one
    // ends in U+FFFD, said as its last piece -- and the returned answer and
    // its tool calls are UTF-8, because a backend's bytes are cut wherever a
    // token or a pipe read ends and every surface's next step is a strict
    // dump too. Well-formed text crosses byte for byte, and is not copied.

    [[nodiscard]] ChatResponse chat(const ChatRequest& request,
                                    const CancellationToken& cancellation = {}) const;

    [[nodiscard]] ChatResponse stream_chat(const ChatRequest& request,
                                           const StreamOptions& options) const;

    [[nodiscard]] ChatResponse complete(const ChatRequest& request,
                                        const CancellationToken& cancellation = {}) const;

    /// Every model from every registered provider.
    ///
    /// A provider that fails to answer is SKIPPED, not fatal: one
    /// misconfigured backend must not stop `apogee models` from listing the
    /// others, which is exactly when a user needs the list most.
    [[nodiscard]] std::vector<ModelInfo> list_all_models(
        const CancellationToken& cancellation = {}) const;

    // --- Capability probes -------------------------------------------------
    //
    // The Harness performs the discovery so callers ask a plain typed question.
    // No `dynamic_cast` at a call site: an acceptance criterion of this item,
    // and what stops "can this embed?" from becoming a switch over backend
    // types.

    /// Whether the backend serving `model` can produce embeddings.
    /// False for an unroutable model — an unknown backend cannot embed either.
    [[nodiscard]] bool can_embed(std::string_view model) const noexcept;

    /// The embedding interface for `model`, or nullptr when it cannot embed.
    /// Non-owning; valid as long as the provider stays registered.
    [[nodiscard]] EmbeddingCapable* embedder_for(std::string_view model) const noexcept;

    /// Whether the backend serving `model` can list its vendor's live model
    /// catalogue (M13). False for an unroutable model.
    [[nodiscard]] bool can_list_catalog(std::string_view model) const noexcept;

    /// The catalogue interface for `model`, or nullptr when it cannot list.
    /// Non-owning; valid as long as the provider stays registered.
    [[nodiscard]] CatalogListing* catalog_for(std::string_view model) const noexcept;

    /// Whether the backend serving `model` puts tool calls in the text stream.
    [[nodiscard]] bool uses_in_text_tool_calls(std::string_view model) const noexcept;

    /// Exact prompt-token count for `request` on `model`, when the backend
    /// owns a tokenizer and can answer cheaply. `std::nullopt` means "use the
    /// estimate" -- an unroutable model, a backend with no tokenizer, or a
    /// provider that declined this particular request.
    [[nodiscard]] std::optional<std::int64_t> count_prompt_tokens(
        std::string_view model, const ChatRequest& request) const noexcept;

    /// Whether the backend serving `model` accepts image parts.
    ///
    /// **True for an unknown or unroutable model.** A provider that does not
    /// declare the capability is assumed capable: every cloud vendor accepts
    /// images, so pre-refusing an attachment on a backend we cannot ask would
    /// be the expensive direction of a wrong guess -- the provider itself will
    /// give a better error than we can invent.
    [[nodiscard]] bool accepts_images(std::string_view model) const noexcept;

    /// Tells the backend serving `model` which conversation follows, and
    /// asks it to save that conversation's state (26j) -- each a no-op on a
    /// backend that keeps none (`ConversationCaching`), and never a failure.
    void resume_conversation(std::string_view model,
                             std::string_view conversation_id) const noexcept;
    void save_conversation(std::string_view model, std::string_view conversation_id,
                           const StatusSink& on_status) const noexcept;

    /// Whether the backend serving `model` accepts audio (26b).
    ///
    /// **False for an unknown or unroutable model** -- the opposite of images,
    /// because nothing here sends audio to a backend that has not said it can
    /// read it.
    [[nodiscard]] bool accepts_audio(std::string_view model) const noexcept;

    /// Whether the backend serving `model` reads a video clip as its frames
    /// (26e). False for an unknown or unroutable model, as with audio.
    [[nodiscard]] bool accepts_video(std::string_view model) const noexcept;

    /// Whether the backend serving `model` reads `medium` natively: one typed
    /// question for the three (26e).
    [[nodiscard]] bool can_read(std::string_view model, Medium medium) const noexcept;

    /// The rate the backend serving `model` hears audio at, or 0 while it
    /// cannot say (see `AudioCapable::audio_sample_rate`).
    [[nodiscard]] int audio_sample_rate(std::string_view model) const noexcept;

    /// Whether generation on the backend serving `model` is billed per call.
    ///
    /// **True for an unroutable model**: unknown is metered, and a policy
    /// that spends on Apogee's initiative must never be unlocked by a name
    /// that resolves to nothing.
    [[nodiscard]] bool generation_is_metered(std::string_view model) const noexcept;

    /// The behavior profile for `model`, or the permissive zero value.
    [[nodiscard]] ModelBehavior model_behavior_for(std::string_view model) const;

    /// Status for one backend, when it reports any.
    [[nodiscard]] std::optional<StatusEvent> model_status(std::string_view backend_name) const;

    /// Loads `backend_name`'s model now, when the backend loads lazily.
    ///
    /// False when the backend reports no load state -- there is nothing to
    /// preload on a cloud entry, and asking is not an error. Only a backend
    /// that answers `model_status` is asked, so a paid provider is never sent
    /// a warm-up request in the name of preloading. Throws ProviderError when
    /// the load itself fails.
    bool preload_model(std::string_view backend_name, const StatusSink& on_status) const;

    // --- Residency (27e) ------------------------------------------------------
    //
    // Policy over what each backend already does: a provider owns its model's
    // residency and its idle clock; the harness only says which of them a
    // session is using, warms a set on request, and lets a surface hear the
    // loads. No second eviction engine, nothing in the background. A base
    // several local backends share (53d) is each one's share: held while any
    // of them is held, or has not idled out, and freed when the last lets go.

    /// Holds the models of `backends` against their idle-unload clocks, and
    /// lets go of every other: the held set is REPLACED, not added to. A
    /// provider registered later under a held name -- a rebuild at a new
    /// window -- is held as it is registered. A backend whose model this
    /// process does not hold (a cloud one) is remembered and has nothing to
    /// hold.
    void hold_in_use(const std::vector<std::string>& backends);

    /// The backends held now, sorted.
    [[nodiscard]] std::vector<std::string> held() const;

    /// While on, the backends of the active suite are the ones held, and the
    /// hold follows `set_active_suite` -- members that leave are let go, the
    /// new ones held. Off lets go of every hold. What `SessionHold` turns on
    /// for its life.
    void hold_active_suite(bool on);

    /// Lets go of every hold, and of following the suite: what
    /// `hold_active_suite(false)` does. Allocates nothing, so a session's end
    /// can call it from a destructor.
    void release_holds() noexcept;

    /// Every load a provider makes from now on -- whichever request caused
    /// it -- is said to `listener`, with the backend's name. Set it before
    /// the first request: a provider reads it on whatever thread loads.
    void listen_for_loads(LoadListener listener);

    /// Whether `backend`'s model is in this process's memory now: true once
    /// loaded, false while its first use (or a warmup) would load it.
    /// Nullopt for a backend whose model this process does not hold -- a
    /// cloud API, a vendor CLI -- or one not registered.
    [[nodiscard]] std::optional<bool> resident(std::string_view backend) const;

    /// Loads, now, the models of `backends` that this process holds and has
    /// not loaded -- the warmup walk behind `chat --warm` -- telling
    /// `progress` each one as it starts, numbered against how many need it.
    /// A backend that holds nothing here is skipped: a warmup never sends a
    /// paid provider a request. A load that fails is recorded and the walk
    /// goes on. A warmup is not a use: a member's idle clock starts at its
    /// first request, as `serve --preload`'s does.
    [[nodiscard]] WarmResult warm(const std::vector<std::string>& backends,
                                  const WarmProgress& progress) const;

    // --- Lanes (59c) -----------------------------------------------------------
    //
    // Only `serve` sets lanes. With them, every model call -- `chat`,
    // `stream_chat`, `complete`, an embedding through `embedder_for`, a
    // token count -- takes its backend's lane for that one call, for the
    // caller the thread's `CallerScope` names, and tells a call that waits
    // through its own status sink, else the scope's. With none, every call
    // runs as it always has: nothing is queued, priced or said.

    /// Schedules every model call through `lanes`; null takes none. Not
    /// owned; set before the first request. Call it before serving.
    void set_lanes(Lanes* lanes) noexcept;

    /// Prices a local model's load before it runs beside the others
    /// (`admission`); null prices none. `hold_every_model` treats every
    /// model as held (`serve --ignore-timeout`), so none is freed for another.
    void set_admission(const Admission* admission, bool hold_every_model = false) noexcept;

    /// Whether lanes are set.
    [[nodiscard]] bool has_lanes() const noexcept {
        return lanes_ != nullptr;
    }

    /// The lane `backend`'s calls take: what its provider says through
    /// `ConcurrentCalls`, else its own entry's, one call at a time.
    [[nodiscard]] Lane lane_for(std::string_view backend) const;

    /// What `backend`'s lane runs and holds waiting now; nullopt with no
    /// lanes or no such backend.
    [[nodiscard]] std::optional<LaneLoad> lane_load(std::string_view backend) const;

    /// Why one more call on the backend serving `model` would be turned away
    /// now -- the line at its bound, in the words a call that waits would be
    /// turned away in -- or empty. Empty with no lanes.
    [[nodiscard]] std::string lane_refusal(std::string_view model) const noexcept;

    /// The effective context window for `model`: the backend entry's
    /// `context_size` when set, else the window the backend reports sizing
    /// itself (`ContextWindowReporting`), else the compiled fallback table.
    /// 0 means unknown — never unlimited.
    [[nodiscard]] std::int64_t context_window_for_model(std::string_view model) const;

private:
    class LanedEmbedder;
    class Residents;

    /// The gate in force for one call, asked already.
    struct Gated {
        std::shared_ptr<CallGate> gate;
        std::string backend;
        bool metered = false;
    };

    /// Asks the gate in force before a generation on `provider`, `sent`
    /// filled with the request so the gate may lower its bound; throws
    /// `AllowanceExhaustedError` on a refusal. An empty `Gated` with none.
    [[nodiscard]] Gated gate_call(const LLMProvider& provider, const ChatRequest& request,
                                  std::optional<ChatRequest>& sent) const;

    /// The name `provider` is registered under, or its own.
    [[nodiscard]] std::string registered_name(const LLMProvider& provider) const;

    /// A place on `provider`'s lane for one call, and its load priced when
    /// it is a local model not in memory; an empty ticket with no lanes.
    [[nodiscard]] Lanes::Ticket take_lane(const LLMProvider& provider, const StatusSink& on_status,
                                          const CancellationToken& cancellation) const;

    /// Applies the hold and the load listener to one provider.
    void attach_residency(const std::string& name, LLMProvider& provider) const;

    /// Holds the active suite's backends while a session asks for it.
    void hold_suite_members();

    Config config_;
    /// The model each pinned entry names in the file, by its key (33), so a
    /// pin restores exactly what it replaced.
    std::map<std::string, std::string, std::less<>> unpinned_;
    /// The turn observer (28c), when one is installed.
    TurnObserver turn_observer_;
    /// This Harness's call gate (63c), when one is installed.
    std::shared_ptr<CallGate> call_gate_;
    /// Tells the observer `provider`'s turn succeeded, by its registered
    /// name. Never throws: a record is never worth a turn.
    void heard(const LLMProvider& provider) const noexcept;
    std::map<std::string, std::shared_ptr<LLMProvider>> providers_;
    /// The configured backends the factory could not start, with why (M26).
    SkippedBackends skipped_;
    std::unique_ptr<ModelRouter> router_;
    /// The backends a session holds (27e), as named to `hold_in_use`.
    std::set<std::string, std::less<>> held_;
    /// Whether a session holds the active suite (`hold_active_suite`).
    bool holding_suite_ = false;
    LoadListener load_listener_;
    /// Guards what a served call touches beside its provider (59c): the
    /// held set, the turn observer's record, each backend's last use and the
    /// laned embedders. The router and `providers_` are read-only once
    /// serving starts.
    std::unique_ptr<std::mutex> state_ = std::make_unique<std::mutex>();
    Lanes* lanes_ = nullptr;
    const Admission* admission_ = nullptr;
    bool hold_every_model_ = false;
    /// Each backend's last call, for the memory check's order.
    mutable std::map<std::string, std::chrono::steady_clock::time_point, std::less<>> last_used_;
    mutable std::map<std::string, std::unique_ptr<LanedEmbedder>, std::less<>> laned_embedders_;
};

/// A session's in-use hold on its suite's members (27e): while it lives, the
/// models of the active suite's backends are held against their idle clocks,
/// the hold following the suite as `--suite`/`/suite` move it
/// (`Harness::hold_active_suite`); on its end every hold goes, so the hold
/// dies with the session -- and with the process, which keeps nothing of it.
/// Only a model the session has used is affected: one never asked for has no
/// idle clock running, so untouched members stay as evictable as before.
class SessionHold {
public:
    explicit SessionHold(Harness& harness);
    ~SessionHold();

    SessionHold(const SessionHold&) = delete;
    SessionHold& operator=(const SessionHold&) = delete;
    SessionHold(SessionHold&&) = delete;
    SessionHold& operator=(SessionHold&&) = delete;

private:
    Harness& harness_;
};

}  // namespace apogee::harness
