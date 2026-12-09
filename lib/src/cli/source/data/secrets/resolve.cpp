#include "secrets/resolve.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>
#include <vector>

#include "contracts/sha256.h"
#include "contracts/suggested_command.h"

namespace apogee::secrets {
namespace {

constexpr std::array<std::string_view, 1> kAnthropicVariables{"ANTHROPIC_API_KEY"};
constexpr std::array<std::string_view, 1> kOpenAiVariables{"OPENAI_API_KEY"};
// The Gemini SDKs read GEMINI_API_KEY first; both are honoured, in this order.
constexpr std::array<std::string_view, 2> kGoogleVariables{"GEMINI_API_KEY", "GOOGLE_API_KEY"};
constexpr std::array<std::string_view, 4> kAllVariables{"ANTHROPIC_API_KEY", "OPENAI_API_KEY",
                                                        "GEMINI_API_KEY", "GOOGLE_API_KEY"};

}  // namespace

std::string_view to_string(KeySource source) noexcept {
    switch (source) {
        case KeySource::None:
            return "none";
        case KeySource::Config:
            return "config";
        case KeySource::Store:
            return "store";
        case KeySource::Environment:
            return "environment";
    }
    return "none";
}

bool takes_api_key(harness::BackendType type) noexcept {
    return !conventional_variables(type).empty();
}

std::span<const std::string_view> conventional_variables(harness::BackendType type) noexcept {
    switch (type) {
        case harness::BackendType::Anthropic:
            return kAnthropicVariables;
        case harness::BackendType::OpenAI:
            return kOpenAiVariables;
        case harness::BackendType::Google:
            return kGoogleVariables;
        case harness::BackendType::LlamaCpp:
        case harness::BackendType::Mlx:
        case harness::BackendType::ClaudeCli:
        case harness::BackendType::CodexCli:
        case harness::BackendType::GeminiCli:
        case harness::BackendType::OllamaCli:
        case harness::BackendType::Mock:
            return {};
    }
    return {};
}

std::optional<std::string> slot_name(harness::BackendType type) {
    if (!takes_api_key(type)) {
        return std::nullopt;
    }
    return std::string{harness::to_string(type)};
}

std::optional<harness::BackendType> slot_type(std::string_view name) noexcept {
    const std::optional<harness::BackendType> type = harness::backend_type_from_string(name);
    if (!type.has_value() || !takes_api_key(*type)) {
        return std::nullopt;
    }
    return type;
}

std::span<const std::string_view> slot_names() {
    // The backend types that take a key -- the same test `slot_type` makes.
    static const std::vector<std::string_view> names = [] {
        std::vector<std::string_view> out;
        for (const std::string_view name : harness::backend_type_names()) {
            if (slot_type(name).has_value()) {
                out.push_back(name);
            }
        }
        return out;
    }();
    return names;
}

EnvSnapshot EnvSnapshot::capture(const Lookup& lookup) {
    EnvSnapshot snapshot;
    for (const std::string_view name : kAllVariables) {
        const std::string value = lookup ? lookup(name) : std::string{};
        if (!value.empty()) {
            snapshot.values_[std::string{name}] = value;
        }
    }
    return snapshot;
}

const EnvSnapshot& EnvSnapshot::process() {
    // Function-local: captured the first time anything resolves, which is
    // before any turn runs, and never again for the life of the process.
    static const EnvSnapshot snapshot = capture([](std::string_view name) {
        const char* value = std::getenv(std::string{name}.c_str());
        return value == nullptr ? std::string{} : std::string{value};
    });
    return snapshot;
}

std::string EnvSnapshot::get(std::string_view name) const {
    const auto it = values_.find(name);
    return it == values_.end() ? std::string{} : it->second;
}

KeyResolution resolve_api_key(const harness::BackendConfig& entry, const CredentialStore* store,
                              const EnvSnapshot& env) {
    KeyResolution resolution;
    if (!takes_api_key(entry.type)) {
        return resolution;
    }
    // Rung 1: the entry itself. Already ${ENV}-expanded by the loader, so a
    // "${OPENAI_API_KEY}" reference that expanded to nothing is empty here
    // and falls through -- which is what a user who wrote it expects.
    if (!entry.api_key.empty()) {
        resolution.key = entry.api_key;
        resolution.source = KeySource::Config;
        return resolution;
    }
    // Rung 2: the stored slot for this provider type.
    if (store != nullptr) {
        if (const std::optional<std::string> slot = slot_name(entry.type)) {
            if (std::optional<std::string> stored = store->key_for(*slot);
                stored.has_value() && !stored->empty()) {
                resolution.key = std::move(*stored);
                resolution.source = KeySource::Store;
                return resolution;
            }
        }
    }
    // Rung 3: the conventional variable, from the snapshot.
    for (const std::string_view variable : conventional_variables(entry.type)) {
        if (std::string value = env.get(variable); !value.empty()) {
            resolution.key = std::move(value);
            resolution.source = KeySource::Environment;
            resolution.variable = std::string{variable};
            return resolution;
        }
    }
    return resolution;
}

std::string environment_key_variable(const harness::BackendConfig& entry,
                                     std::string_view reference, const CredentialStore* store,
                                     const EnvSnapshot& env) {
    const KeyResolution resolution = resolve_api_key(entry, store, env);
    switch (resolution.source) {
        case KeySource::Config:
            return std::string{reference};
        case KeySource::Environment:
            return resolution.variable;
        case KeySource::Store:
        case KeySource::None:
            break;
    }
    return {};
}

std::string no_key_message(std::string_view backend_name, harness::BackendType type) {
    const std::span<const std::string_view> variables = conventional_variables(type);
    const std::string variable =
        variables.empty() ? std::string{"<VAR>"} : std::string{variables.front()};
    const std::string slot = slot_name(type).value_or(std::string{harness::to_string(type)});
    return "no API key found for '" + std::string{backend_name} +
           "'. Either set api_key on "
           "this backend (a \"${" +
           variable + "}\" reference is expanded when the config is read), run '" +
           harness::render({.verbs = {"auth", "add"}, .parts = {harness::operand(slot)}}) +
           "', or export " + variable;
}

namespace {

/// The rolling fingerprint's base: a 64-bit FNV prime, arithmetic mod 2^64.
constexpr std::uint64_t kBase = 1099511628211ULL;

bool continuation(char c) noexcept {
    return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
}

std::uint64_t fingerprint_of(std::string_view bytes) noexcept {
    std::uint64_t hash = 0;
    for (const char c : bytes) {
        hash = (hash * kBase) + static_cast<unsigned char>(c);
    }
    return hash;
}

}  // namespace

void SecretFinder::hold(std::string_view secret) {
    if (secret.size() < kShortestKnownSecret) {
        return;
    }
    std::vector<Digest>& digests = by_length_[secret.size()];
    std::string sha = models::sha256_hex(secret);
    if (std::ranges::any_of(digests, [&sha](const Digest& held) { return held.sha256 == sha; })) {
        return;
    }
    digests.push_back(Digest{fingerprint_of(secret), std::move(sha)});
}

std::size_t SecretFinder::size() const noexcept {
    std::size_t count = 0;
    for (const auto& [length, digests] : by_length_) {
        count += digests.size();
    }
    return count;
}

std::vector<SecretSpan> SecretFinder::find(std::string_view text) const {
    std::vector<SecretSpan> found;
    for (const auto& [length, digests] : by_length_) {
        if (text.size() < length) {
            continue;
        }
        // B^(length-1): what the byte leaving the window weighed.
        std::uint64_t top = 1;
        for (std::size_t i = 1; i < length; ++i) {
            top *= kBase;
        }
        std::uint64_t hash = fingerprint_of(text.substr(0, length));
        for (std::size_t at = 0;; ++at) {
            const bool whole = !continuation(text[at]) &&
                               (at + length == text.size() || !continuation(text[at + length]));
            if (whole && std::ranges::any_of(digests, [hash](const Digest& held) {
                    return held.fingerprint == hash;
                })) {
                const std::string sha = models::sha256_hex(text.substr(at, length));
                if (std::ranges::any_of(
                        digests, [&sha](const Digest& held) { return held.sha256 == sha; })) {
                    found.push_back(SecretSpan{at, length});
                }
            }
            if (at + length >= text.size()) {
                break;
            }
            hash = ((hash - (top * static_cast<unsigned char>(text[at]))) * kBase) +
                   static_cast<unsigned char>(text[at + length]);
        }
    }
    std::ranges::sort(found, [](const SecretSpan& a, const SecretSpan& b) { return a.at < b.at; });
    std::vector<SecretSpan> merged;
    for (const SecretSpan& span : found) {
        if (!merged.empty() && span.at <= merged.back().at + merged.back().length) {
            const std::size_t end =
                std::max(merged.back().at + merged.back().length, span.at + span.length);
            merged.back().length = end - merged.back().at;
            continue;
        }
        merged.push_back(span);
    }
    return merged;
}

SecretFinder known_secrets(const harness::Config& config, const CredentialStore* store,
                           const EnvSnapshot& env, std::span<const std::string> also) {
    SecretFinder finder;
    // Rung 1: each entry's own key, whatever its type.
    for (const auto& [name, entry] : config.backends) {
        finder.hold(entry.api_key);
    }
    // Rung 2: every stored slot, whichever entry would read it.
    if (store != nullptr) {
        for (const std::string_view slot : slot_names()) {
            if (const std::optional<std::string> stored = store->key_for(slot);
                stored.has_value()) {
                finder.hold(*stored);
            }
        }
    }
    // Rung 3: every conventional variable the snapshot holds.
    for (const std::string_view variable : kAllVariables) {
        finder.hold(env.get(variable));
    }
    for (const std::string& secret : also) {
        finder.hold(secret);
    }
    return finder;
}

}  // namespace apogee::secrets
