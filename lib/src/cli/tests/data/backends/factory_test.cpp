#include "backends/factory.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "backends/provider_status.h"
#include "backends/provider_table.h"
#include "contracts/config.h"
#include "contracts/provider.h"
#include "platform/child_process.h"
#include "secrets/store.h"
#include "support/env_guard.h"

using apogee::backends::build_providers;
using apogee::backends::make_provider;
using apogee::harness::BackendConfig;
using apogee::harness::BackendType;

namespace {

/// No environment: the developer's own ANTHROPIC_API_KEY must not turn a
/// "no key" case into a built provider.
apogee::backends::BuildOptions no_env() {
    static const apogee::secrets::EnvSnapshot empty;
    apogee::backends::BuildOptions options;
    options.env = &empty;
    return options;
}

}  // namespace

TEST_CASE("a mock entry builds", "[backends][factory]") {
    BackendConfig config;
    config.type = BackendType::Mock;
    config.model = "mock-9";

    std::string reason;
    const auto provider = make_provider("m", config, reason);
    REQUIRE(provider != nullptr);
    CHECK(provider->backend_name() == "m");
    CHECK(reason.empty());
}

TEST_CASE("an Anthropic entry with no key is skipped with a reason", "[backends][factory]") {
    BackendConfig config;
    config.type = BackendType::Anthropic;

    std::string reason;
    CHECK(make_provider("claude", config, reason, no_env()) == nullptr);
    CHECK(reason.find("api_key") != std::string::npos);
    CHECK(reason.find("apogee auth add anthropic") != std::string::npos);
}

TEST_CASE("an unimplemented backend type names itself in the reason", "[backends][factory]") {
    // The message a user sees when they configure a backend that has not
    // landed. "could not be constructed" would send them to check their key.
    // Every backend type in v0.1.0 has now landed, so nothing reaches this
    // message any more -- it survives for the NEXT unimplemented type, and this
    // case pins that the phrase is not accidentally reachable today.
    for (const auto type : {BackendType::Mock, BackendType::Anthropic, BackendType::OpenAI,
                            BackendType::Google, BackendType::LlamaCpp}) {
        BackendConfig config;
        config.type = type;
        std::string reason;
        (void)make_provider("x", config, reason);
        CHECK(reason.find("has not landed yet") == std::string::npos);
    }
}

TEST_CASE("a local backend with no model_path says which key to set", "[backends][factory]") {
    // The llamacpp equivalent of the missing-key message: name the setting, not
    // the failure. "could not be constructed" sends the user nowhere.
    BackendConfig config;
    config.type = BackendType::LlamaCpp;

    std::string reason;
    CHECK(make_provider("local", config, reason) == nullptr);
    CHECK(reason.find("model_path") != std::string::npos);
}

TEST_CASE("every cloud type builds when it has a key", "[backends][factory]") {
    // The three API-billing backends are ordinary config types with no special
    // casing anywhere -- the payoff of the LLMProvider seam.
    struct Case {
        BackendType type;
        const char* name;
    };

    for (const Case& c :
         {Case{BackendType::Anthropic, "anthropic"}, Case{BackendType::OpenAI, "openai"},
          Case{BackendType::Google, "google"}}) {
        INFO(c.name);
        BackendConfig config;
        config.type = c.type;
        config.api_key = "a-key";

        std::string reason;
        const auto provider = make_provider(c.name, config, reason);
        REQUIRE(provider != nullptr);
        CHECK(provider->backend_name() == c.name);
        CHECK(reason.empty());
    }
}

TEST_CASE("a cloud type with no key names ITS OWN environment variable", "[backends][factory]") {
    // Telling an OpenAI user to set ANTHROPIC_API_KEY would be worse than
    // saying nothing at all.
    struct Case {
        BackendType type;
        const char* expected;
    };

    for (const Case& c : {Case{BackendType::Anthropic, "ANTHROPIC_API_KEY"},
                          Case{BackendType::OpenAI, "OPENAI_API_KEY"},
                          Case{BackendType::Google, "GEMINI_API_KEY"}}) {
        INFO(c.expected);
        BackendConfig config;
        config.type = c.type;

        std::string reason;
        CHECK(make_provider("x", config, reason, no_env()) == nullptr);
        CHECK(reason.find(c.expected) != std::string::npos);
    }
}

TEST_CASE("the factory resolves through the store and the environment, config first",
          "[backends][factory][secrets]") {
    // The one chain, seen from the factory: a keyless entry builds from the
    // store beside the config, or from the snapshot it was handed, and a
    // config key wins over both. The provider never knows which rung answered.
    const apogee::testing::TempDir home{"factory-secrets-" +
                                        std::to_string(std::random_device{}())};
    const std::filesystem::path config_path = home.path() / "config.yaml";
    apogee::secrets::CredentialStore store{apogee::secrets::credentials_path(config_path)};
    const apogee::secrets::EnvSnapshot env = apogee::secrets::EnvSnapshot::capture(
        [](std::string_view name) { return name == "OPENAI_API_KEY" ? "env-key" : ""; });

    BackendConfig config;
    config.type = BackendType::OpenAI;
    std::string reason;

    // Store only.
    store.put("openai", "store-key");
    apogee::backends::BuildOptions from_store = no_env();
    from_store.config_path = config_path;
    CHECK(make_provider("gpt", config, reason, from_store) != nullptr);
    CHECK(reason.empty());
    // No store path: the store is not consulted, and an empty snapshot has
    // nothing -- so this is the "no key" case again.
    CHECK(make_provider("gpt", config, reason, no_env()) == nullptr);
    CHECK(reason.find("OPENAI_API_KEY") != std::string::npos);
    // Environment only.
    apogee::backends::BuildOptions from_env;
    from_env.env = &env;
    reason.clear();
    CHECK(make_provider("gpt", config, reason, from_env) != nullptr);
    CHECK(reason.empty());
    // A different vendor's slot answers nothing for this one.
    BackendConfig other;
    other.type = BackendType::Anthropic;
    CHECK(make_provider("claude", other, reason, from_store) == nullptr);
}

// ---------------------------------------------------------------------------
// The skipped backends' reasons, handed to the router (M26)
// ---------------------------------------------------------------------------

namespace {

/// What the factory hands the registry it fills, kept: the providers it
/// registered, the backends it skipped with why, and those skips as they
/// stood when each router was installed -- the Harness seen from below, as
/// the factory sees it.
class RecordingRegistry final : public apogee::harness::ProviderRegistry {
public:
    explicit RecordingRegistry(apogee::harness::Config config) : config_{std::move(config)} {}

    [[nodiscard]] const apogee::harness::Config& config() const noexcept override {
        return config_;
    }

    void register_provider(std::string name,
                           std::shared_ptr<apogee::harness::LLMProvider> provider) override {
        if (provider != nullptr) {
            providers[name] = provider;
            registered.push_back(std::move(name));
        }
    }

    void use_default_router() override {
        routers.push_back(skipped);
    }

    void note_skipped(std::string name, std::string reason) override {
        skipped[std::move(name)] = std::move(reason);
    }

    std::vector<std::string> registered{};
    std::map<std::string, std::shared_ptr<apogee::harness::LLMProvider>> providers{};
    std::map<std::string, std::string> skipped{};
    std::vector<std::map<std::string, std::string>> routers{};

private:
    apogee::harness::Config config_;
};

/// The user's run (2026-10-22): a claude-cli default that cannot start --
/// its `binary` a path that does not exist, so no host's own `claude` is ever
/// found -- beside a local backend that can.
constexpr std::string_view kUsersRun = R"(
models:
  default: claude
backends:
  claude:
    type: claude-cli
    binary: /nonexistent/apogee-test/claude
  Local-Mock:
    type: mock
)";

}  // namespace

TEST_CASE("a backend that could not be built is handed with its reason to the router installed",
          "[backends][factory][skipped]") {
    RecordingRegistry registry{apogee::harness::parse_config(kUsersRun, "<test>")};
    const apogee::backends::BuildResult built = build_providers(registry, no_env());

    // Still non-fatal: the mock runs.
    REQUIRE(built.constructed_count() == 1);
    CHECK(registry.registered == std::vector<std::string>{"Local-Mock"});

    // The reason is the factory's own, the one the result records, handed
    // before the router is installed -- so that router has it.
    const auto skipped = std::ranges::find_if(
        built.statuses, [](const apogee::backends::BackendStatus& s) { return !s.constructed; });
    REQUIRE(skipped != built.statuses.end());
    CHECK(skipped->name == "claude");
    const std::map<std::string, std::string> expected{{"claude", skipped->reason}};
    CHECK(registry.skipped == expected);
    REQUIRE(registry.routers.size() == 1);
    CHECK(registry.routers.front() == expected);

    // And it is the doctor's sentence and remedy (28c), where a vendor CLI
    // can be built at all.
    if (apogee::platform::supports_child_processes()) {
        CHECK(
            skipped->reason.find(
                apogee::backends::not_on_path("/nonexistent/apogee-test/claude") + ". " +
                std::string{apogee::backends::provider_for_type(BackendType::ClaudeCli)->remedy}) !=
            std::string::npos);
    }
}

TEST_CASE("a rebuild hands on what it could not build, and nothing for a name not configured",
          "[backends][factory][skipped]") {
    RecordingRegistry registry{apogee::harness::parse_config(kUsersRun, "<test>")};
    (void)build_providers(registry, no_env());
    registry.skipped.clear();

    const apogee::backends::BuildResult rebuilt =
        apogee::backends::rebuild_providers(registry, {"claude", "ghost", "Local-Mock"}, no_env());
    REQUIRE(rebuilt.statuses.size() == 3);
    CHECK(registry.skipped.size() == 1);
    CHECK(registry.skipped.at("claude") == rebuilt.statuses.front().reason);
    REQUIRE(registry.routers.size() == 2);
    CHECK(registry.routers.back() == registry.skipped);
}

TEST_CASE("a provider handed for reuse is registered as it is, and the rest are built",
          "[62b][backends][factory]") {
    RecordingRegistry first{apogee::harness::parse_config(kUsersRun, "<test>")};
    (void)build_providers(first, no_env());
    const std::shared_ptr<apogee::harness::LLMProvider> loaded = first.providers.at("Local-Mock");

    RecordingRegistry second{apogee::harness::parse_config(kUsersRun, "<test>")};
    apogee::backends::BuildOptions options = no_env();
    std::vector<std::string> asked;
    options.reuse = [&](const std::string& name) {
        asked.push_back(name);
        return name == "Local-Mock" ? loaded : nullptr;
    };
    const apogee::backends::BuildResult built = build_providers(second, options);
    CHECK(built.constructed_count() == 1);
    CHECK(second.providers.at("Local-Mock") == loaded);  // the same object
    CHECK(asked.size() == 2);                            // every entry asked
    CHECK(second.skipped.contains("claude"));            // and the rest built as ever
}
