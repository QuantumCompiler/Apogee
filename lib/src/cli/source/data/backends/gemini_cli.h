#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "contracts/cancellation.h"
#include "contracts/config.h"
#include "contracts/provider.h"
#include "platform/child_process.h"

/// Google's subscription path, through the official `gemini` CLI.
///
/// The fourth and last vendor-CLI backend, completing SPEC's dual-path claim:
/// every cloud vendor now works under both a subscription plan and an API
/// billing plan, chosen per backend entry — so one config can hold a `gem`
/// (API key, `backends/google.h`) and a `gem-sub` (this) at once.
///
/// Established by characterizing `gemini` 0.46.0 against a **Google login**,
/// not assumed from any sibling's shape. Where the family template and this
/// CLI disagree, the CLI wins and the divergence is recorded.
///
/// **Real streaming deltas.** `-o stream-json` emits assistant `message` events
/// with `delta:true`, and a twenty-line answer arrived in three of them —
/// splitting *inside* a two-digit number at one boundary. Better granularity
/// than codex (message-level) and far better than ollama (none at all).
///
/// **Apogee chooses the session id.** `--session-id <uuid>` starts a session
/// with an id this backend generates, and `--resume <uuid>` continues it with
/// history intact (verified). So there is no id to capture from the stream and
/// no session file to read — the cleanest continuity story in the family, and
/// the reason the credential rule costs nothing here.
///
/// **No persistent child.** The CLI takes one prompt per invocation via `-p`
/// and offers no stdin turn stream, so turn one spawns with `--session-id` and
/// every later turn spawns with `--resume`. A per-turn spawn is not a listening
/// socket, so the interactive-never-listens invariant stays satisfied by
/// construction.
///
/// **An id is kept only once the CLI has answered on it** (57b). A first turn
/// that fails -- a result error, a spawn failure, the deadline, a cancel --
/// forgets the id it minted, since the CLI may never have recorded that
/// session and would refuse every later `--resume`; the next turn starts
/// fresh with the whole history. A side request leaves the conversation's id
/// as it found it, on every exit.
///
/// ## ⚠ This CLI is an agent, and its safety pin was verified
///
/// `gemini` runs tools while answering. Its `--approval-mode` takes `default`,
/// `auto_edit`, `yolo`, and `plan` (read-only), and `-y/--yolo` approves
/// everything. **`plan` is pinned in the argv and is not configurable**, for
/// the same reason codex's sandbox is: a config key able to widen it would turn
/// an ordinary chat turn into arbitrary local modification.
///
/// The pin needed verifying rather than trusting, because this CLI was observed
/// **silently overriding `plan` back to `default`** in an untrusted folder. The
/// answer is that `--skip-trust` suppresses that override, and the pair was
/// tested against a canary: asked to write a file, the child refused and wrote
/// nothing. Both flags are therefore load-bearing together, which is why
/// `build_arguments` is public and asserted.
///
/// **`--skip-trust` is also mandatory for a different reason:** without it a
/// headless invocation in an untrusted directory refuses to run at all. Apogee
/// spawns this child in whatever directory the user's shell happens to be in,
/// which is usually untrusted, so omitting it would make the backend fail for
/// most users while working on the developer's machine.
///
/// **`--raw-output` is never passed.** It disables sanitisation of model output
/// and the CLI itself calls it a security risk; sanitised is the default and
/// the right one.
///
/// **It lists its models from 0.70.0** (M63). `gemini models list` came in
/// 0.67.0; this backend is a `CatalogListing` over it, asking the version
/// first so no older CLI is ever handed the words `models list`, which it
/// was never measured reading. The listing is not a turn: a fixed argv with
/// no prompt, session or pin. Its ids lead the `gemini-cli` roster, and the
/// CLI's own aliases stay beside them (`model_roster`'s `known_rosters`).
namespace apogee::backends {

/// How long the listing's `gemini --version` may run: the provider probe's
/// own bound (`provider_probe.h`'s `kVersionProbeDeadline`, generous for a
/// CLI the 2026-10-03 spike measured at 0.7-0.9 s), kept here because only
/// the explicit surfaces may include the prober (`cli.no_provider_probes`).
inline constexpr std::chrono::milliseconds kGeminiCliVersionDeadline{10'000};

/// The first Gemini CLI release whose model list Apogee reads (M63). The
/// command came in v0.67.0 (2026-11-04, PR #29880); v0.70.0 carries its two
/// fixes -- #30253, each known model's own output limit, and #30271, a
/// signed-in user's listing that no longer leaves a model out -- and was
/// Homebrew's stable when this was set, 2026-11-28. Before it, the CLI's
/// carried aliases are its whole list.
inline constexpr std::string_view kGeminiCliListsFrom{"0.70.0"};

class GeminiCliProvider final : public harness::LLMProvider,
                                public harness::StatusReporting,
                                public harness::CatalogListing,
                                public harness::ModelBehaviorReporting {
public:
    using Spawner = std::function<std::unique_ptr<platform::ChildProcess>(
        const platform::ChildCommand&, std::string&)>;

    /// Generates the session id for a fresh session. Injectable so a test can
    /// pin it; the real one is a UUID v4.
    using IdFactory = std::function<std::string()>;

    /// Which form a turn uses. They carry different flags, so the distinction
    /// is explicit rather than inferred.
    enum class Invocation : std::uint8_t {
        /// `gemini --session-id <uuid> …` — the first turn of a session.
        Fresh,
        /// `gemini --resume <uuid> …` — every later turn.
        Resume,
    };

    struct Options {
        std::string backend_name = "gemini-cli";
        std::string binary = "gemini";
        std::string model;
        std::chrono::milliseconds turn_timeout{600000};
        /// How long `gemini --version` may take before the listing asks
        /// anything else (M63).
        std::chrono::milliseconds version_timeout{kGeminiCliVersionDeadline};
        /// How long `gemini models list` may take to print its models, as
        /// Codex's catalog is bounded (34).
        std::chrono::milliseconds catalog_timeout{30000};
    };

    /// A Gemini CLI release, as `gemini --version` prints it (M63).
    struct Version {
        /// Major, minor and patch.
        std::array<int, 3> number{};
        /// A pre-release (`0.71.0-preview.1`, a nightly), which comes before
        /// the release it names.
        bool prerelease{};
    };

    GeminiCliProvider(Options options, Spawner spawner, IdFactory id_factory);

    GeminiCliProvider(const GeminiCliProvider&) = delete;
    GeminiCliProvider& operator=(const GeminiCliProvider&) = delete;
    GeminiCliProvider(GeminiCliProvider&&) = delete;
    GeminiCliProvider& operator=(GeminiCliProvider&&) = delete;
    ~GeminiCliProvider() override = default;

    /// Builds one over the real process seam.
    /// Throws harness::ProviderError when the platform cannot spawn children or
    /// the binary is missing.
    [[nodiscard]] static std::unique_ptr<GeminiCliProvider> from_config(
        const std::string& backend_name, const harness::BackendConfig& config);

    [[nodiscard]] std::string_view backend_name() const noexcept override;
    /// Its reasoning is the vendor's own summary (43): shown as it is.
    [[nodiscard]] harness::ModelBehavior model_behavior() const override;

    [[nodiscard]] harness::ChatResponse chat(
        const harness::ChatRequest& request,
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] harness::ChatResponse stream_chat(const harness::ChatRequest& request,
                                                    const harness::StreamOptions& options) override;

    [[nodiscard]] std::vector<harness::ModelInfo> list_models(
        const harness::CancellationToken& cancellation) override;

    [[nodiscard]] harness::StatusEvent model_status() const override;

    /// The argv for one turn.
    ///
    /// Public because three of its rules are load-bearing enough to deserve
    /// their own assertions: `--approval-mode plan` and `--skip-trust` are
    /// always both present, `--raw-output` is never present, and the resume
    /// form addresses the session by the id Apogee generated.
    [[nodiscard]] static std::vector<std::string> build_arguments(const Options& options,
                                                                  Invocation invocation,
                                                                  const std::string& session_id);

    /// The CLI's own model list (M63), asked only of a CLI that has one:
    /// `gemini --version` first, bounded by `version_timeout`, and at
    /// `kGeminiCliListsFrom` or later `catalog_arguments()`, bounded by
    /// `catalog_timeout` -- each over the spawner like a turn, stdin closed,
    /// an 8 KiB stderr tail kept for a failure and written nowhere -- read by
    /// `parse_catalog`. Run only when the user asks for rosters
    /// (`providers scan --register`, `--refresh`, `providers register`), since
    /// the listing refreshes the CLI's login and may reach the network.
    /// Throws harness::ProviderError when the CLI cannot be run, fails, hangs,
    /// says a version below the floor or none Apogee can read (the words say
    /// its aliases stand), or prints a list it cannot read: never a partial
    /// roster.
    [[nodiscard]] std::vector<harness::ModelInfo> list_catalog(
        const harness::CancellationToken& cancellation) override;

    /// `gemini --version`'s answer, read whole (M63): its first line, trimmed,
    /// is `major.minor.patch`, a `v` before it allowed, a `-<tag>`
    /// pre-release and a `+<build>` after it -- anything else is no version.
    [[nodiscard]] static std::optional<Version> parse_version(std::string_view output);

    /// Whether `version` has the listing Apogee reads: `kGeminiCliListsFrom`
    /// or later, a pre-release of the floor itself before it.
    [[nodiscard]] static bool lists_models(const Version& version);

    /// The listing's argv: `models list --output-format json`, the
    /// subcommand's own form. Fixed, and nothing a turn passes -- no prompt,
    /// no session, no approval pin, no model, never `--raw-output`.
    [[nodiscard]] static std::vector<std::string> catalog_arguments();

    /// What `gemini models list --output-format json` prints (PR #29880): an
    /// array of entries, each a `modelId`, `id`, `name`, `displayName`,
    /// `description` and `contextLimits`. Each as its `modelId`, verbatim --
    /// the id `--model` takes -- named by its `displayName`, else its
    /// `name`, else the id; `auto`, the CLI choosing for itself, is left out
    /// by either field. Any other shape is refused, naming the backend,
    /// rather than read in part.
    [[nodiscard]] static std::vector<harness::ModelInfo> parse_catalog(
        std::string_view backend_name, std::string_view document);

    /// The session id in use, if any. Generated by Apogee, never read off disk.
    [[nodiscard]] const std::string& session_id() const noexcept;

    /// How many children have been started. A per-turn spawn is expected here;
    /// counting makes that visible rather than assumed.
    [[nodiscard]] int spawn_count() const noexcept;

    /// Forgets the session, so the next turn starts a fresh one.
    void end_session();

private:
    struct Outcome {
        std::string answer;
        std::string model;
        std::int64_t input_tokens = 0;
        std::int64_t output_tokens = 0;
        bool is_error = false;
        std::string error_detail;
    };

    [[nodiscard]] Outcome run_turn(const std::string& prompt,
                                   const harness::StreamOptions& options);

    /// One bounded run of the CLI that is not a turn (M63): `arguments`,
    /// stdin closed, stdout returned whole once it closes; terminated and
    /// refused with `too_late` at `bound`, or on a cancel; a non-zero exit
    /// refused naming `command` with the stderr tail.
    [[nodiscard]] std::string run_bounded(std::vector<std::string> arguments,
                                          std::chrono::milliseconds bound, std::string_view command,
                                          std::string_view too_late,
                                          const harness::CancellationToken& cancellation);

    Options options_;
    Spawner spawner_;
    IdFactory id_factory_;
    std::string session_id_;
    int spawns_ = 0;
};

}  // namespace apogee::backends
