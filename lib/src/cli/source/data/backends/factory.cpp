#include "backends/factory.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "backends/anthropic.h"
#include "backends/channel_provider.h"
#include "backends/claude_cli.h"
#include "backends/codex_cli.h"
#include "backends/gemini_cli.h"
#include "backends/google.h"
#include "backends/llama_bases.h"
#include "backends/llamacpp.h"
#include "backends/mlx_embed.h"
#include "backends/mlx_local.h"
#include "backends/mock.h"
#include "backends/ollama_cli.h"
#include "backends/openai.h"
#include "backends/provider_cache.h"
#include "backends/provider_table.h"
#include "contracts/errors.h"
#include "contracts/paths.h"
#include "secrets/resolve.h"
#include "secrets/store.h"

namespace apogee::backends {

std::size_t BuildResult::constructed_count() const noexcept {
    std::size_t count = 0;
    for (const BackendStatus& status : statuses) {
        if (status.constructed) {
            ++count;
        }
    }
    return count;
}

std::string BuildResult::skipped_summary() const {
    std::string summary;
    for (const BackendStatus& status : statuses) {
        if (status.constructed) {
            continue;
        }
        if (!summary.empty()) {
            summary += "; ";
        }
        summary += status.name + " (" + status.reason + ")";
    }
    return summary;
}

namespace {

/// The one place a cloud backend's key is decided. Runs the resolver, and
/// turns "nothing found" into the reason that names the entry's own variable,
/// `apogee auth add`, and the config field -- never a key.
[[nodiscard]] std::optional<std::string> resolve_key(const std::string& name,
                                                     const harness::BackendConfig& config,
                                                     const BuildOptions& options,
                                                     std::string& reason) {
    std::optional<secrets::CredentialStore> store;
    if (!options.config_path.empty()) {
        store.emplace(secrets::credentials_path(options.config_path));
    }
    const secrets::EnvSnapshot& env =
        options.env != nullptr ? *options.env : secrets::EnvSnapshot::process();
    const secrets::KeyResolution resolution =
        secrets::resolve_api_key(config, store.has_value() ? &*store : nullptr, env);
    if (!resolution.found()) {
        reason = secrets::no_key_message(name, config.type);
        return std::nullopt;
    }
    return resolution.key;
}

/// The process's shared-base registry (53d): every llamacpp provider the
/// factory builds -- at the start, or rebuilt when a suite re-pins it --
/// shares its base through this one, so entries on one base file serve from
/// one loaded model. Weak-held: it keeps nothing loaded, and the last
/// provider to let go of a base frees it.
[[nodiscard]] const std::shared_ptr<LlamaBases>& llama_bases() {
    static const std::shared_ptr<LlamaBases> bases = std::make_shared<LlamaBases>();
    return bases;
}

}  // namespace

std::shared_ptr<harness::LLMProvider> make_provider(const std::string& name,
                                                    const harness::BackendConfig& config,
                                                    std::string& reason,
                                                    const BuildOptions& options) {
    if (options.channel != nullptr) {
        // Over the model channel (59c): the server's provider or none.
        for (const channel::Described& described : options.channel->described()) {
            if (described.name == name) {
                return make_channel_provider(options.channel, described);
            }
        }
        reason = name + ": not served by the server this session runs on";
        return nullptr;
    }
    switch (config.type) {
        case harness::BackendType::Anthropic: {
            const std::optional<std::string> key = resolve_key(name, config, options, reason);
            if (!key.has_value()) {
                return nullptr;
            }
            try {
                std::unique_ptr<AnthropicProvider> provider =
                    AnthropicProvider::from_config(name, config, *key, options.web_search);
                return provider;
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::Mock: {
            if (!config.embedding_model.empty()) {
                // A mock that embeds, so the vector path can be driven end to
                // end with nothing installed -- the mock's stated purpose. The
                // embedding_model becomes the space its vectors are recorded
                // in, so two mock embedders with different names mismatch
                // exactly as two real models would.
                auto provider = std::make_shared<MockEmbeddingProvider>(name);
                provider->set_model_name(config.embedding_model);
                // A test seam (CLI-M58), the generator mock's below: a script
                // whose top level says `"metered": true` makes it a paid
                // embedder, so the spend rule's note can be driven with nothing
                // installed. A missing file reads as free.
                if (!config.model_path.empty()) {
                    try {
                        provider->set_metered(load_mock_script_metered(config.model_path));
                    } catch (const std::exception& e) {
                        reason = e.what();
                        return nullptr;
                    }
                }
                return provider;
            }
            MockProvider::Options mock_options;
            mock_options.backend_name = name;
            if (!config.model.empty()) {
                mock_options.model = config.model;
            }
            if (!config.model_path.empty()) {
                // A script file: canned turns, tool calls included. The
                // mock's stated purpose is driving the CLI with nothing
                // installed, and a tool-using run needs a model that calls
                // tools.
                try {
                    mock_options.turns = load_mock_script(config.model_path);
                    mock_options.metered = load_mock_script_metered(config.model_path);
                    mock_options.parallel = load_mock_script_parallel(config.model_path);
                    mock_options.behavior.base_model =
                        load_mock_script_base_model(config.model_path);
                } catch (const std::exception& e) {
                    reason = e.what();
                    return nullptr;
                }
            }
            return std::make_shared<MockProvider>(std::move(mock_options));
        }
        case harness::BackendType::OpenAI: {
            const std::optional<std::string> key = resolve_key(name, config, options, reason);
            if (!key.has_value()) {
                return nullptr;
            }
            try {
                return OpenAIProvider::from_config(name, config, *key, options.web_search);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::Google: {
            const std::optional<std::string> key = resolve_key(name, config, options, reason);
            if (!key.has_value()) {
                return nullptr;
            }
            try {
                return GoogleProvider::from_config(name, config, *key, options.web_search);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::ClaudeCli: {
            try {
                return ClaudeCliProvider::from_config(name, config);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::CodexCli: {
            try {
                return CodexCliProvider::from_config(name, config);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::GeminiCli: {
            try {
                return GeminiCliProvider::from_config(name, config);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::OllamaCli: {
            try {
                return OllamaCliProvider::from_config(name, config);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::LlamaCpp: {
            try {
                return LlamaCppProvider::from_config(name, config, llama_bases());
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
        case harness::BackendType::Mlx: {
            // Opt-in and loud (27a): the whole refusal ladder runs here, so an
            // entry that cannot run is skipped with its rung and its fix. An
            // entry over an embedding model mlx-embeddings built embeds, and
            // chats with nothing (53h).
            try {
                if (mlx_entry_embeds(config)) {
                    return MlxEmbedProvider::from_config(name, config);
                }
                return MlxLocalProvider::from_config(name, config);
            } catch (const harness::ProviderError& e) {
                reason = e.what();
                return nullptr;
            }
        }
    }
    reason = "unknown backend type";
    return nullptr;
}

namespace {

/// The verified record (28c): a provider backend's successful turn, kept in
/// the provider cache of the install the config belongs to -- and only when
/// the config sits in an install's `config/` directory, so a test's config
/// in a bare temp directory never writes a record anywhere, least of all in
/// the real home. Passive: the turn was the user's; nothing is spent to
/// earn it.
void observe_verified_turns(harness::ProviderRegistry& registry, const BuildOptions& options) {
    if (options.config_path.empty() || options.config_path.parent_path().filename() != "config") {
        return;
    }
    const std::filesystem::path cache =
        harness::home_for_config(options.config_path) / "cache" / "providers.json";
    std::map<std::string, harness::BackendType, std::less<>> types;
    for (const auto& [name, entry] : registry.config().backends) {
        if (provider_for_type(entry.type) != nullptr) {
            types.emplace(name, entry.type);
        }
    }
    if (types.empty()) {
        return;
    }
    registry.observe_turns([cache, types = std::move(types)](const std::string& backend) {
        const auto found = types.find(backend);
        if (found != types.end()) {
            record_verified_turn(cache, found->second, backend,
                                 cache_day(std::chrono::system_clock::now()));
        }
    });
}

}  // namespace

BuildResult build_providers(harness::ProviderRegistry& harness, const BuildOptions& options) {
    BuildResult result;

    for (const auto& [name, unused] : harness.config().backends) {
        BackendStatus status;
        status.name = name;

        // An unchanged entry's provider, carried over a reload (62b).
        if (options.reuse) {
            if (std::shared_ptr<harness::LLMProvider> kept = options.reuse(name)) {
                harness.register_provider(name, std::move(kept));
                status.constructed = true;
                result.statuses.push_back(std::move(status));
                continue;
            }
        }

        // The entry as the active suite runs it (27d): a member's window pin
        // is the window the backend is built at. With no suite active it is
        // the entry as written.
        std::string reason;
        std::shared_ptr<harness::LLMProvider> provider =
            make_provider(name, harness::backend_as_run(harness.config(), name), reason, options);
        if (provider == nullptr) {
            status.reason = reason.empty() ? "could not be constructed" : reason;
            // Said to the router installed below (M26): a refusal of this
            // backend says it is configured and why it did not start.
            harness.note_skipped(name, status.reason);
            result.statuses.push_back(std::move(status));
            continue;
        }

        harness.register_provider(name, std::move(provider));
        status.constructed = true;
        result.statuses.push_back(std::move(status));
    }

    harness.use_default_router();
    if (options.channel == nullptr) {
        // A session child's turns are the server's to record (59c).
        observe_verified_turns(harness, options);
    }
    return result;
}

BuildResult rebuild_providers(harness::ProviderRegistry& harness,
                              const std::vector<std::string>& names, const BuildOptions& options) {
    BuildResult result;
    for (const std::string& name : names) {
        BackendStatus status;
        status.name = name;
        if (harness.config().find_backend(name) == nullptr) {
            status.reason = "not configured";
            result.statuses.push_back(std::move(status));
            continue;
        }
        std::string reason;
        std::shared_ptr<harness::LLMProvider> provider =
            make_provider(name, harness::backend_as_run(harness.config(), name), reason, options);
        if (provider == nullptr) {
            // The provider already registered stays: a backend that built a
            // moment ago and cannot now is said, never dropped mid-session.
            // One that never built keeps being refused, now with this reason.
            status.reason = reason.empty() ? "could not be constructed" : reason;
            harness.note_skipped(name, status.reason);
            result.statuses.push_back(std::move(status));
            continue;
        }
        harness.register_provider(name, std::move(provider));
        status.constructed = true;
        result.statuses.push_back(std::move(status));
    }
    harness.use_default_router();
    return result;
}

}  // namespace apogee::backends
