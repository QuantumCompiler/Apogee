#include "cli/serve_build.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "contracts/config.h"
#include "httpserver/served.h"
#include "support/env_guard.h"
#include "support/fake_mcp_server.h"

/// The one builder of what `serve` serves (62b): startup's refusals, the
/// served set and default, the flags that hold a field, and what a reload
/// carries over -- a provider whose entry did not change, and an MCP
/// connection whose entry did not.
namespace {

using apogee::commands::build_served;
using apogee::commands::ServeBuildInput;
using apogee::commands::ServedBuild;
using apogee::harness::Config;
using apogee::harness::parse_config;

constexpr std::string_view kBase = R"({
  "backends": {"mock": {"type": "mock", "model": "mock-1", "idle_unload_seconds": 60},
               "other": {"type": "mock", "model": "mock-2"}},
  "models": {"default": "mock"},
  "mcp_servers": {"files": {"command": "well"}, "notes": {"command": "well"}}
})";

struct Fixture {
    apogee::testing::TempDir home{"serve-build-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::vector<std::shared_ptr<apogee::testing::FakeMcpTransport>> dialled;
    ServeBuildInput input;

    Fixture() {
        input.config_path = home.path() / "config.json";
        std::ofstream{input.config_path} << kBase;
        input.mcp_spawn = apogee::testing::fake_fleet(&dialled);
    }
};

Config base() {
    return parse_config(std::string{kBase}, "<test>");
}

std::shared_ptr<const ServedBuild> rebuild(const Fixture& fixture, const Config& file,
                                           const std::shared_ptr<const ServedBuild>& previous) {
    return build_served(fixture.input, file, previous);
}

}  // namespace

TEST_CASE("the builder serves the default alone, unless told otherwise", "[62b][serve_build]") {
    Fixture fixture;
    const auto served = build_served(fixture.input, base(), nullptr);
    CHECK(served->options.served == std::vector<std::string>{"mock"});
    CHECK(served->options.default_backend == "mock");
    CHECK(served->channel_backends == std::vector<std::string>{"mock", "other"});
    CHECK(served->tools == nullptr);  // no --tools, no tool
    CHECK(served->id.size() == 16);
    CHECK(served->engine.get() == served->harness.get());

    fixture.input.all_backends = true;
    fixture.input.model = "other";
    const auto all = build_served(fixture.input, base(), nullptr);
    CHECK(all->options.served == std::vector<std::string>{"mock", "other"});
    CHECK(all->options.default_backend == "other");
}

TEST_CASE("a file that would not start the server is refused in startup's words",
          "[62b][serve_build]") {
    Fixture fixture;
    SECTION("-m names a backend the file removed") {
        fixture.input.model = "other";
        Config file = base();
        file.backends.erase("other");
        try {
            (void)build_served(fixture.input, file, nullptr);
            FAIL("not refused");
        } catch (const apogee::httpserver::ReloadRefused& e) {
            CHECK(std::string{e.what()}.find("no backend named 'other'") != std::string::npos);
        }
    }
    SECTION("nothing is servable") {
        Config file = base();
        file.models.default_backend.clear();
        file.backends.clear();
        CHECK_THROWS_AS(build_served(fixture.input, file, nullptr),
                        apogee::httpserver::ReloadRefused);
    }
    SECTION("--rerank names a backend the file removed") {
        fixture.input.rerank = "other";
        Config file = base();
        file.backends.erase("other");
        CHECK_THROWS_AS(build_served(fixture.input, file, nullptr),
                        apogee::httpserver::ReloadRefused);
    }
}

TEST_CASE("the -m flag holds the default against the file, and --ignore-timeout the idle unload",
          "[62b][serve_build]") {
    Fixture fixture;
    fixture.input.model = "mock";
    fixture.input.ignore_timeout = true;
    Config file = base();
    file.models.default_backend = "other";
    const auto served = build_served(fixture.input, file, nullptr);
    CHECK(served->options.default_backend == "mock");
    // The file as it was read, and the config served from it.
    CHECK(served->file.backends.at("mock").idle_unload_seconds.has_value());
    CHECK_FALSE(served->config.backends.at("mock").idle_unload_seconds.has_value());

    const apogee::httpserver::HeldFlags held = apogee::commands::held_flags(fixture.input, false);
    CHECK(held.model);
    CHECK(held.ignore_timeout);
    CHECK_FALSE(held.rag);
    CHECK_FALSE(held.tls_files);
}

TEST_CASE("a reload keeps the provider of a backend whose entry did not change",
          "[62b][serve_build]") {
    Fixture fixture;
    fixture.input.all_backends = true;
    const auto first = build_served(fixture.input, base(), nullptr);
    Config file = base();
    file.backends["other"].model = "mock-2b";
    const auto second = rebuild(fixture, file, first);
    CHECK(second->harness != first->harness);
    CHECK(second->harness->shared_provider("mock") == first->harness->shared_provider("mock"));
    CHECK(second->harness->shared_provider("other") != first->harness->shared_provider("other"));
    // The earlier set still answers on what it had.
    CHECK(first->harness->config().backends.at("other").model == "mock-2");
}

TEST_CASE("a reload keeps the connection of an MCP server whose entry did not change",
          "[62b][serve_build][mcp]") {
    Fixture fixture;
    fixture.input.tools = true;
    const auto first = build_served(fixture.input, base(), nullptr);
    REQUIRE(fixture.dialled.size() == 2);
    REQUIRE(first->mcp.size() == 2);
    CHECK(first->mcp.at(0).connected);

    Config file = base();
    file.mcp_servers["notes"].args = {"--root", "/tmp"};
    const auto second = rebuild(fixture, file, first);
    CHECK(fixture.dialled.size() == 3);  // notes again, files kept
    REQUIRE(second->mcp.size() == 2);
    CHECK(second->registry->find("mcp__files__echo") != nullptr);
    CHECK(second->registry->find("mcp__notes__echo") != nullptr);
    CHECK(second->options.permission);
}

TEST_CASE("the reload line names fields, never a value", "[62b][serve_build]") {
    using apogee::httpserver::FieldStanding;
    using apogee::httpserver::FieldState;
    apogee::httpserver::ReloadReport report;
    report.trigger = "signal";
    report.reloaded = true;
    CHECK(apogee::commands::reload_line(report) == "reloaded (signal): nothing changed");

    report.fields = {
        FieldState{.change = {.field = "models.default", .from = "mock", .to = "secretish"},
                   .standing = FieldStanding::HeldByFlag,
                   .flag = "-m"},
        FieldState{.change = {.field = "permissions.run_command", .from = {}, .to = "allow"}},
        FieldState{.change = {.field = "serve.tls_cert"},
                   .standing = FieldStanding::Restart,
                   .why = "the listener's TLS identity is read once"}};
    const std::string line = apogee::commands::reload_line(report);
    CHECK(line ==
          "reloaded (signal): applied permissions.run_command; needs a restart: serve.tls_cert "
          "(the listener's TLS identity is read once); held by flags: models.default (-m)");
    CHECK(line.find("secretish") == std::string::npos);

    report.refused = "models.default names no backend";
    CHECK(apogee::commands::reload_line(report) ==
          "reload (signal) refused, still serving the old set: models.default names no backend");
}

TEST_CASE("a serve key changed under a running server needs a restart, or a flag holds it",
          "[62c][serve_build]") {
    // How clients connect is read once, as serve starts (62c): the listener's
    // keys say so, the rest that serve reads them when it starts, and a key
    // a flag set for this run is held by that flag.
    using apogee::httpserver::FieldStanding;
    Fixture fixture;
    Config file = base();
    file.serve.port = 0;
    file.serve.session_ttl = 5;
    file.serve.tools = true;
    const std::vector<apogee::harness::FieldChange> changes =
        apogee::harness::diff_configs(base(), file);
    const auto held =
        apogee::commands::held_flags(fixture.input, false, {{"serve.tools", "--no-tools"}});
    const std::vector<apogee::httpserver::FieldState> states =
        apogee::httpserver::classify(changes, held);
    REQUIRE(states.size() == 3);
    for (const apogee::httpserver::FieldState& state : states) {
        INFO(state.change.field);
        if (state.change.field == "serve.tools") {
            CHECK(state.standing == FieldStanding::HeldByFlag);
            CHECK(state.flag == "--no-tools");
        } else {
            CHECK(state.standing == FieldStanding::Restart);
            CHECK(state.why.find(state.change.field == "serve.port"
                                     ? "listener"
                                     : "when it starts") != std::string::npos);
        }
    }
}
