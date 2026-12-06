#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "contracts/config.h"
#include "contracts/provider.h"
#include "secrets/resolve.h"

/// Construction of providers from config.
///
/// **Lives in `backends/`, not in a command.** Every surface needs it — the CLI
/// today, `apogee serve` and the admin plane later — and a factory that lived
/// in `commands/` would have to be duplicated the moment a second surface
/// appeared. Duplicating it is exactly how two surfaces come to disagree about
/// what a config entry means, which is the parity bug class this project is
/// built to avoid.
namespace apogee::backends {

class ChannelClient;

/// What happened to one backend entry during construction.
struct BackendStatus {
    std::string name;
    bool constructed = false;
    /// Why it was skipped, when it was. Empty on success.
    std::string reason{};
};

struct BuildResult {
    /// One entry per config backend, in config order, whether or not it built.
    std::vector<BackendStatus> statuses;

    [[nodiscard]] std::size_t constructed_count() const noexcept;
    /// Names that failed, with their reasons, joined for a message.
    [[nodiscard]] std::string skipped_summary() const;
};

/// Per-run overrides that shape construction.
///
/// These are flags, not config: `--search` applies to one invocation, so it
/// belongs here rather than as a `web_search:` key someone has to remember to
/// turn off again.
struct BuildOptions {
    /// Enables the provider's own server-side web search where it has one.
    /// Providers without one ignore it -- there is no local search tool, by
    /// decision (2026-08-26): scraping a search results page breaks silently.
    bool web_search = false;

    /// The config file's path, which locates the credential store beside it.
    /// Empty means no store is consulted -- the second rung of the key chain
    /// is skipped -- which is what a test building providers from an
    /// in-memory config wants.
    std::filesystem::path config_path;

    /// The environment the third rung reads. Null means the process-wide
    /// snapshot; a test passes its own so the developer's shell cannot leak
    /// a real key into a case that expects none.
    const secrets::EnvSnapshot* env = nullptr;

    /// The model channel this process was started with (59c, `--model-channel`):
    /// set, every backend the parent describes is built as a channel provider,
    /// answered by the server's own -- and no other, so no key is resolved and
    /// no model loaded here. A backend the parent does not describe is skipped,
    /// saying so.
    std::shared_ptr<ChannelClient> channel{};

    /// A provider already built for `name` to register instead of building
    /// one (62b): a reloaded server's previous provider for an entry equal
    /// in every field, so a loaded local model stays loaded and its lane
    /// keeps its line. Null, or a null answer, builds as ever.
    std::function<std::shared_ptr<harness::LLMProvider>(const std::string& name)> reuse{};
};

/// Constructs a provider for every backend in `config` and registers it on
/// `harness`, then installs the default router. `harness` is the Harness, seen
/// through the interface it implements (`contracts/provider.h`): this layer
/// fills it without including it (A1).
///
/// **A backend that cannot be built is skipped, not fatal.** A config with an
/// Anthropic entry whose key is unset and a working local entry must still let
/// the local one run — otherwise one unconfigured backend takes down every
/// other. The reason is recorded per entry so a caller can explain the gap
/// when the model the user actually asked for is the one that was skipped --
/// and handed to the registry with the entry (`note_skipped`, M26), so the
/// router's own refusal explains it, on every surface, without the caller.
[[nodiscard]] BuildResult build_providers(harness::ProviderRegistry& harness,
                                          const BuildOptions& options = {});

/// Constructs `names` again from the config as it is now and registers each
/// over the one before, then reinstalls the default router -- for a backend a
/// suite switch re-pinned (27d), which must be rebuilt to run at its new
/// window. A backend that cannot be built keeps the provider it had, and its
/// reason is in the result and handed to the registry, which keeps it only
/// for a backend that has no provider.
[[nodiscard]] BuildResult rebuild_providers(harness::ProviderRegistry& harness,
                                            const std::vector<std::string>& names,
                                            const BuildOptions& options = {});

/// Constructs one provider from a single entry, or nullptr with `reason` set.
/// Every llamacpp provider built here shares its base through one registry
/// (`backends/llama_bases.h`, 53d): entries on the same base serve from one
/// loaded model, each through its own adapters.
///
/// Adding a backend type is a case here plus a row in `kBackendTypeNames`
/// (`harness/config.cpp`). Nothing else changes.
[[nodiscard]] std::shared_ptr<harness::LLMProvider> make_provider(
    const std::string& name, const harness::BackendConfig& config, std::string& reason,
    const BuildOptions& options = {});

}  // namespace apogee::backends
