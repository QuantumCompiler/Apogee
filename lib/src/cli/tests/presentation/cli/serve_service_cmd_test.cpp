#include "cli/serve_service_cmd.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "cli/command.h"
#include "operations/serve_service.h"
#include "platform/launchd.h"
#include "support/env_guard.h"
#include "support/fake_launchd.h"

/// `serve service`'s verbs (62d) as the command says them: each verb's one
/// line and its JSON document, a refusal in the house voice with exit 1, the
/// key warnings on stderr, and the refusal off macOS -- all through a fake
/// launchd and a temporary LaunchAgents folder.
namespace {

using apogee::commands::ReadFormat;
using apogee::commands::run_service_command;
using apogee::operations::ServiceContext;
using apogee::operations::ServiceVerb;
using Catch::Matchers::ContainsSubstring;

struct Fixture {
    apogee::testing::TempDir dir{"serve-service-cmd-" + std::to_string(std::random_device{}())};
    std::filesystem::path root = dir.path() / "home";
    std::filesystem::path config = root / "config" / "config.json";
    std::filesystem::path agents = dir.path() / "Library" / "LaunchAgents";
    apogee::testing::FakeLaunchd launchd;

    Fixture() {
        std::filesystem::create_directories(config.parent_path());
        std::ofstream{config} << R"({"backends": {"mock": {"type": "mock"}},
                                     "models": {"default": "mock"}})";
        std::filesystem::create_directories(dir.path() / "bin");
        std::ofstream{dir.path() / "bin" / "apogee"} << "#!/bin/sh\n";
    }

    ServiceContext context() {
        ServiceContext out;
        out.plan = apogee::operations::plan_service(
            apogee::operations::ServiceInputs{.channel = apogee::harness::Channel::Dev,
                                              .config_path = config,
                                              .executable = dir.path() / "bin" / "apogee",
                                              .path = "/usr/bin:/bin",
                                              .apogee_home = {},
                                              .agents_dir = agents});
        out.control = &launchd;
        out.supported = true;
        out.version = "0.2.4";
        out.running = [](long) { return false; };
        return out;
    }
};

}  // namespace

TEST_CASE("serve service: each verb says one line, exit 0, and the status text reads",
          "[cli][serve_service]") {
    Fixture fixture;
    ServiceContext service = fixture.context();
    std::ostringstream out;
    std::ostringstream err;
    CHECK(run_service_command(ServiceVerb::Install, service, false, ReadFormat::Text, out, err) ==
          0);
    CHECK_THAT(out.str(), ContainsSubstring("installed com.quantumcompiler.apogee-dev.serve"));
    CHECK(err.str().empty());

    out.str("");
    CHECK(run_service_command(ServiceVerb::Status, service, false, ReadFormat::Text, out, err) ==
          0);
    CHECK_THAT(out.str(), ContainsSubstring("com.quantumcompiler.apogee-dev.serve (dev channel)"));
    CHECK_THAT(out.str(), ContainsSubstring("running, pid 1000"));
    CHECK_THAT(out.str(), ContainsSubstring("at login, not at boot"));

    for (const ServiceVerb verb :
         {ServiceVerb::Stop, ServiceVerb::Stop, ServiceVerb::Start, ServiceVerb::Restart,
          ServiceVerb::Uninstall, ServiceVerb::Uninstall}) {
        out.str("");
        CHECK(run_service_command(verb, service, false, ReadFormat::Text, out, err) == 0);
        CHECK(out.str().find('\n') == out.str().size() - 1);  // one line
    }
    CHECK_THAT(out.str(), ContainsSubstring("not installed"));
}

TEST_CASE("serve service --output-format json: the serve.service document after the act",
          "[cli][serve_service]") {
    Fixture fixture;
    ServiceContext service = fixture.context();
    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(run_service_command(ServiceVerb::Install, service, false, ReadFormat::Json, out, err) ==
            0);
    const nlohmann::json document = nlohmann::json::parse(out.str());
    CHECK(document.at("object") == "serve.service");
    CHECK(document.at("installed") == true);
    CHECK(document.at("running") == true);
    CHECK(document.at("act").at("verb") == "install");
    CHECK(document.at("act").at("changed") == true);

    out.str("");
    REQUIRE(run_service_command(ServiceVerb::Status, service, false, ReadFormat::Json, out, err) ==
            0);
    const nlohmann::json status = nlohmann::json::parse(out.str());
    CHECK(status.at("label") == "com.quantumcompiler.apogee-dev.serve");
    CHECK_FALSE(status.contains("act"));
}

TEST_CASE("serve service: a refusal is said on stderr in the house voice, exit 1",
          "[cli][serve_service]") {
    Fixture fixture;
    std::filesystem::remove(fixture.config);
    ServiceContext service = fixture.context();
    std::ostringstream out;
    std::ostringstream err;
    CHECK(run_service_command(ServiceVerb::Install, service, false, ReadFormat::Text, out, err) ==
          1);
    CHECK(out.str().empty());
    CHECK_THAT(err.str(), ContainsSubstring("apogee serve service install: "));
    CHECK_THAT(err.str(), ContainsSubstring("cannot open config file"));
    CHECK(fixture.launchd.calls.empty());
}

TEST_CASE("serve service off macOS: every verb, status too, exits 1 naming macOS",
          "[cli][serve_service]") {
    Fixture fixture;
    ServiceContext service = fixture.context();
    service.supported = apogee::platform::launchd_supported();
    if (service.supported) {
        // This host has launchd: stand in for one that does not.
        service.supported = false;
    }
    for (const ServiceVerb verb :
         {ServiceVerb::Install, ServiceVerb::Start, ServiceVerb::Stop, ServiceVerb::Restart,
          ServiceVerb::Status, ServiceVerb::Uninstall}) {
        std::ostringstream out;
        std::ostringstream err;
        CHECK(run_service_command(verb, service, false, ReadFormat::Text, out, err) == 1);
        CHECK_THAT(err.str(), ContainsSubstring("macOS"));
        CHECK_THAT(err.str(), ContainsSubstring("your own service manager"));
    }
    CHECK(fixture.launchd.calls.empty());
}

TEST_CASE(
    "the real context builds its plan from this run: the baked channel's label, "
    "LaunchAgents under HOME",
    "[cli][serve_service]") {
    // Never acted through: the control here is a fake, and nothing runs.
    Fixture fixture;
    const apogee::testing::EnvGuard home{"HOME", fixture.dir.path().string()};
    // Windows reads the user's home from USERPROFILE before HOME.
    const apogee::testing::EnvGuard profile{"USERPROFILE", fixture.dir.path().string()};
    const apogee::testing::EnvGuard root{"APOGEE_HOME", fixture.root.string()};
    apogee::commands::RootContext context;
    const ServiceContext service = apogee::commands::service_context(context, fixture.launchd);
    INFO(service.plan.error);
    REQUIRE(service.plan.error.empty());
    CHECK(service.plan.plist.parent_path() == fixture.dir.path() / "Library" / "LaunchAgents");
    CHECK(service.plan.label ==
          apogee::operations::service_label(apogee::harness::baked_channel()));
    CHECK(fixture.launchd.calls.empty());
}
