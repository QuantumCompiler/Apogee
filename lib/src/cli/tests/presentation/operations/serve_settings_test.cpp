#include "operations/serve_settings.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

#include "contracts/config.h"

/// How clients connect to `serve`, resolved (62c): a flag, then the config's
/// `serve:`, then the built-in default -- field by field, from one function,
/// each value's source said.
namespace {

using apogee::harness::ServeConfig;
using apogee::harness::ServeProblem;
using apogee::operations::from_config;
using apogee::operations::resolve_serve_settings;
using apogee::operations::serve_exposure;
using apogee::operations::serve_sources_json;
using apogee::operations::serve_values_json;
using apogee::operations::ServeOverrides;
using apogee::operations::ServeSettings;
using apogee::operations::SettingSource;
using Catch::Matchers::ContainsSubstring;

const std::filesystem::path kFile{"/home/me/.apogee/config/config.json"};

ServeConfig stored_everything() {
    ServeConfig config;
    config.bind = "0.0.0.0";
    config.port = 9000;
    config.allow_remote = true;
    config.tls = "on";
    config.tls_cert = "/c.pem";
    config.tls_key = "/k.pem";
    config.devices_only = true;
    config.openai_door = false;
    config.tools = true;
    config.session_ttl = 5;
    return config;
}

}  // namespace

TEST_CASE("no section and no flag: every key its default, each source default",
          "[operations][serve-settings][62c]") {
    const ServeSettings settings = resolve_serve_settings(ServeConfig{}, {}, kFile);
    CHECK(serve_values_json(settings) == nlohmann::json{{"bind", "127.0.0.1"},
                                                        {"port", 8080},
                                                        {"allow_remote", false},
                                                        {"tls", "auto"},
                                                        {"tls_cert", nullptr},
                                                        {"tls_key", nullptr},
                                                        {"devices_only", false},
                                                        {"openai_door", true},
                                                        {"tools", false},
                                                        {"session_ttl", 60}});
    const nlohmann::json settings_sources = serve_sources_json(settings);
    for (const auto& [key, source] : settings_sources.items()) {
        INFO(key);
        CHECK(source == "default");
    }
    CHECK(from_config(settings).empty());
    CHECK(settings.refusals.empty());
    CHECK(settings.warnings.empty());
}

TEST_CASE("the config beats the default, and every flag beats the config",
          "[operations][serve-settings][62c]") {
    const ServeSettings stored = resolve_serve_settings(stored_everything(), {}, kFile);
    CHECK(serve_values_json(stored) == nlohmann::json{{"bind", "0.0.0.0"},
                                                      {"port", 9000},
                                                      {"allow_remote", true},
                                                      {"tls", "on"},
                                                      {"tls_cert", "/c.pem"},
                                                      {"tls_key", "/k.pem"},
                                                      {"devices_only", true},
                                                      {"openai_door", false},
                                                      {"tools", true},
                                                      {"session_ttl", 5}});
    const nlohmann::json stored_sources = serve_sources_json(stored);
    for (const auto& [key, source] : stored_sources.items()) {
        INFO(key);
        CHECK(source == "config");
    }
    CHECK(from_config(stored) ==
          std::vector<std::string>{"bind 0.0.0.0", "port 9000", "allow_remote", "tls on",
                                   "tls_cert /c.pem", "tls_key /k.pem", "devices_only",
                                   "no openai_door", "tools", "session_ttl 5"});

    // Every flag given: the `--no-` forms beat a config true, and a flag on
    // beats a config false.
    const ServeOverrides flags{.bind = "127.0.0.1",
                               .port = 0,
                               .allow_remote = false,
                               .tls = "auto",
                               .tls_cert = "/f.pem",
                               .tls_key = "/g.pem",
                               .devices_only = false,
                               .openai_door = true,
                               .tools = false,
                               .session_ttl = 30};
    const ServeSettings flagged = resolve_serve_settings(stored_everything(), flags, kFile);
    CHECK(serve_values_json(flagged) == nlohmann::json{{"bind", "127.0.0.1"},
                                                       {"port", 0},
                                                       {"allow_remote", false},
                                                       {"tls", "auto"},
                                                       {"tls_cert", "/f.pem"},
                                                       {"tls_key", "/g.pem"},
                                                       {"devices_only", false},
                                                       {"openai_door", true},
                                                       {"tools", false},
                                                       {"session_ttl", 30}});
    const nlohmann::json flagged_sources = serve_sources_json(flagged);
    for (const auto& [key, source] : flagged_sources.items()) {
        INFO(key);
        CHECK(source == "flag");
    }
    CHECK(from_config(flagged).empty());
}

TEST_CASE("each key on its own: flag over config over default, never across keys",
          "[operations][serve-settings][62c]") {
    ServeConfig config;
    config.session_ttl = 5;
    config.tools = true;
    const ServeSettings settings =
        resolve_serve_settings(config, ServeOverrides{.port = 0, .tools = false}, kFile);
    CHECK(settings.port.value == 0);
    CHECK(settings.port.source == SettingSource::Flag);
    CHECK_FALSE(settings.tools.value);
    CHECK(settings.tools.source == SettingSource::Flag);
    CHECK(settings.session_ttl.value == 5);
    CHECK(settings.session_ttl.source == SettingSource::Config);
    CHECK(settings.bind.value == "127.0.0.1");
    CHECK(settings.bind.source == SettingSource::Default);
    CHECK(from_config(settings) == std::vector<std::string>{"session_ttl 5"});
}

TEST_CASE("a bad stored value refuses serve naming the key and the file, unless a flag replaces it",
          "[operations][serve-settings][62c]") {
    ServeConfig config;
    config.problems = {
        ServeProblem{.key = "serve.port", .message = "expected a whole number, got 'abc'"},
        ServeProblem{.key = "serve.frobnicate", .message = "not a key of serve", .unknown = true}};
    const ServeSettings refused = resolve_serve_settings(config, {}, kFile);
    REQUIRE(refused.refusals.size() == 1);
    CHECK_THAT(refused.refusals.front(), ContainsSubstring("serve.port in " + kFile.string()));
    CHECK_THAT(refused.refusals.front(), ContainsSubstring("'abc'"));
    CHECK_THAT(refused.refusals.front(), ContainsSubstring("--port"));
    // An unknown key is warned about, never fatal.
    REQUIRE(refused.warnings.size() == 1);
    CHECK_THAT(refused.warnings.front(), ContainsSubstring("serve.frobnicate"));
    CHECK_THAT(refused.warnings.front(), ContainsSubstring("ignored"));

    const ServeSettings replaced = resolve_serve_settings(config, ServeOverrides{.port = 0}, kFile);
    CHECK(replaced.refusals.empty());
    CHECK(replaced.warnings.size() == 2);
    CHECK(replaced.port.value == 0);
}

TEST_CASE("what a serve write opens up: the widening writes named, the narrowing ones not",
          "[operations][serve-settings][62c]") {
    CHECK_FALSE(serve_exposure("serve.allow_remote", "true", false).empty());
    CHECK(serve_exposure("serve.allow_remote", "false", false).empty());
    CHECK_THAT(serve_exposure("serve.bind", "0.0.0.0", false), ContainsSubstring("0.0.0.0"));
    CHECK(serve_exposure("serve.bind", "127.0.0.1", true).empty());
    CHECK_FALSE(serve_exposure("serve.tls", "off", false).empty());
    CHECK(serve_exposure("serve.tls", "on", false).empty());
    CHECK_FALSE(serve_exposure("serve.devices_only", "false", false).empty());
    CHECK(serve_exposure("serve.devices_only", "true", false).empty());
    CHECK_FALSE(serve_exposure("serve.openai_door", "true", false).empty());
    CHECK(serve_exposure("serve.openai_door", "false", false).empty());
    for (const char* narrow : {"serve.port", "serve.session_ttl", "serve.tools"}) {
        INFO(narrow);
        CHECK(serve_exposure(narrow, "true", false).empty());
        CHECK(serve_exposure(narrow, "5", false).empty());
    }
}
