#include "operations/serve_service.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "contracts/paths.h"
#include "platform/launchd.h"
#include "runtime/serve_record.h"
#include "secrets/resolve.h"
#include "support/env_guard.h"
#include "support/fake_launchd.h"

/// The background service's operation (62d): the plan per channel, the
/// fixed environment, preflight's refusals and warnings, each verb's calls
/// on a recording launchd, idempotence, `--replace` across roots, and the
/// status document -- all over a fake `LaunchControl` and a temporary
/// LaunchAgents folder, never the person's launchd.
namespace {

using apogee::harness::Channel;
using apogee::operations::plan_service;
using apogee::operations::run_service_verb;
using apogee::operations::service_label;
using apogee::operations::service_status;
using apogee::operations::ServiceContext;
using apogee::operations::ServiceInputs;
using apogee::operations::ServiceVerb;
using apogee::testing::FakeLaunchd;
using Catch::Matchers::ContainsSubstring;

constexpr std::string_view kSecret = "sk-service-test-0123456789-distinctive";

std::string read_all(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write_text(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << text;
}

constexpr std::string_view kMockConfig = R"({
  "backends": {"mock": {"type": "mock", "model": "mock-1"}},
  "models": {"default": "mock"}
})";

struct Fixture {
    apogee::testing::TempDir dir{"serve-service-" + std::to_string(std::random_device{}())};
    std::filesystem::path root = dir.path() / "home dir & co";
    std::filesystem::path config = root / "config" / "config.json";
    std::filesystem::path agents = dir.path() / "Library" / "LaunchAgents";
    std::filesystem::path binary = dir.path() / "bin" / "apogee";
    FakeLaunchd launchd;
    std::set<long> live;

    Fixture() {
        write_text(config, kMockConfig);
        write_text(binary, "#!/bin/sh\n");
    }

    [[nodiscard]] ServiceInputs inputs(Channel channel = Channel::Release) const {
        return ServiceInputs{.channel = channel,
                             .config_path = config,
                             .executable = binary,
                             .path = "/opt/homebrew/bin:/usr/bin:/bin",
                             .apogee_home = root.string(),
                             .agents_dir = agents};
    }

    [[nodiscard]] ServiceContext context(Channel channel = Channel::Release) {
        ServiceContext out;
        out.plan = plan_service(inputs(channel));
        out.control = &launchd;
        out.supported = true;
        out.version = "0.2.4";
        out.running = [this](long pid) { return live.contains(pid); };
        return out;
    }

    [[nodiscard]] apogee::runtime::ProcessProbe running_probe() const {
        return [this](long pid) { return live.contains(pid); };
    }

    /// A runtime record, as a running serve writes it.
    void record(long pid, const std::string& managed_by) {
        apogee::runtime::ServeRecord record;
        record.pid = pid;
        record.instance = "i" + std::to_string(pid);
        record.version = "0.2.4";
        record.channel = "release";
        record.started = "2026-12-05T10:00:00Z";
        record.address = {.scheme = "http",
                          .host = "127.0.0.1",
                          .port = 54321,
                          .url = "http://127.0.0.1:54321",
                          .loopback = true,
                          .pin = {}};
        record.config = config.string();
        record.managed_by = managed_by;
        (void)apogee::runtime::write_record(config, record);
        live.insert(pid);
    }
};

}  // namespace

TEST_CASE("one label per channel, from the baked channel alone", "[operations][serve_service]") {
    CHECK(service_label(Channel::Release) == "com.quantumcompiler.apogee.serve");
    CHECK(service_label(Channel::Dev) == "com.quantumcompiler.apogee-dev.serve");
    CHECK(service_label(Channel::Test) == "com.quantumcompiler.apogee-test.serve");

    const Fixture fixture;
    const auto release = plan_service(fixture.inputs(Channel::Release));
    const auto dev = plan_service(fixture.inputs(Channel::Dev));
    CHECK(release.plist == fixture.agents / "com.quantumcompiler.apogee.serve.plist");
    CHECK(dev.plist == fixture.agents / "com.quantumcompiler.apogee-dev.serve.plist");
    CHECK(dev.channel == "dev");
}

TEST_CASE("the plan: absolute binary, the root's config and serve, the fixed environment",
          "[operations][serve_service]") {
    const Fixture fixture;
    const auto plan = plan_service(fixture.inputs());
    REQUIRE(plan.error.empty());
    CHECK(apogee::harness::same_path(plan.root, fixture.root));
    CHECK(plan.root.is_absolute());
    CHECK(plan.log == plan.root / "logs" / "serve.log");
    REQUIRE(plan.agent.program_arguments.size() == 4);
    CHECK(plan.agent.program_arguments[0] == fixture.binary.string());
    CHECK(plan.agent.program_arguments[1] == "--custom");
    CHECK(plan.agent.program_arguments[2] == plan.config.string());
    CHECK(plan.agent.program_arguments[3] == "serve");
    CHECK(plan.agent.working_directory == plan.root);
    CHECK(plan.agent.associated_bundle == "com.quantumcompiler.apogee");

    // Exactly the fixed list, in order: PATH, APOGEE_HOME when set, the label.
    using Env = std::vector<std::pair<std::string, std::string>>;
    CHECK(plan.agent.environment == Env{{"PATH", "/opt/homebrew/bin:/usr/bin:/bin"},
                                        {"APOGEE_HOME", plan.root.string()},
                                        {"APOGEE_SERVICE", "com.quantumcompiler.apogee.serve"}});
    ServiceInputs bare = fixture.inputs();
    bare.apogee_home.clear();
    bare.path.clear();
    CHECK(plan_service(bare).agent.environment ==
          Env{{"APOGEE_SERVICE", "com.quantumcompiler.apogee.serve"}});
}

TEST_CASE("no plan without the binary's path, a home, or a config at <root>/config/<file>",
          "[operations][serve_service]") {
    const Fixture fixture;
    ServiceInputs no_binary = fixture.inputs();
    no_binary.executable.clear();
    CHECK_THAT(plan_service(no_binary).error, ContainsSubstring("binary"));
    ServiceInputs no_home = fixture.inputs();
    no_home.agents_dir.clear();
    CHECK_THAT(plan_service(no_home).error, ContainsSubstring("home directory"));
    ServiceInputs loose = fixture.inputs();
    loose.config_path = fixture.dir.path() / "elsewhere.json";
    CHECK_THAT(plan_service(loose).error, ContainsSubstring("config file"));
}

TEST_CASE("install writes the plist, bootstraps it, and the server it starts is reported",
          "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext context = fixture.context();
    const auto outcome = run_service_verb(ServiceVerb::Install, context);
    INFO(outcome.line);
    REQUIRE(outcome.exit == 0);
    CHECK(outcome.changed);
    const std::filesystem::path plist = fixture.agents / "com.quantumcompiler.apogee.serve.plist";
    REQUIRE(std::filesystem::exists(plist));
    CHECK(read_all(plist) == apogee::platform::render_plist(context.plan.agent));
    CHECK(fixture.launchd.acts() ==
          std::vector<std::string>{"enable gui/501/com.quantumcompiler.apogee.serve",
                                   "bootstrap gui/501 " + plist.string()});
    // serve.log is made 0600 before launchd opens it.
    const std::filesystem::path log = context.plan.log;
    REQUIRE(std::filesystem::exists(log));
#if !defined(_WIN32)
    CHECK((std::filesystem::status(log).permissions() & std::filesystem::perms::mask) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    CHECK((std::filesystem::status(plist).permissions() & std::filesystem::perms::mask) ==
          (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
           std::filesystem::perms::group_read | std::filesystem::perms::others_read));
#endif

    // The started server writes its record; status reads it.
    const long pid = fixture.launchd.loaded.at("com.quantumcompiler.apogee.serve");
    fixture.record(pid, "com.quantumcompiler.apogee.serve");
    const nlohmann::json document = service_status(context);
    CHECK(document.at("object") == "serve.service");
    CHECK(document.at("installed") == true);
    CHECK(document.at("enabled") == true);
    CHECK(document.at("running") == true);
    CHECK(document.at("pid") == pid);
    CHECK(document.at("address") == "http://127.0.0.1:54321");
    CHECK(document.at("started_by_service") == true);
    CHECK(document.at("problems").empty());

    // Again: already done, exit 0, nothing changed.
    const std::size_t before = fixture.launchd.acts().size();
    const auto again = run_service_verb(ServiceVerb::Install, context);
    CHECK(again.exit == 0);
    CHECK_FALSE(again.changed);
    CHECK_THAT(again.line, ContainsSubstring("already installed"));
    CHECK(fixture.launchd.acts().size() == before);
}

TEST_CASE("stop, start, restart and uninstall, each idempotent", "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext context = fixture.context();
    REQUIRE(run_service_verb(ServiceVerb::Install, context).exit == 0);
    const std::string label = "com.quantumcompiler.apogee.serve";
    const std::string target = "gui/501/" + label;

    fixture.launchd.calls.clear();
    auto stopped = run_service_verb(ServiceVerb::Stop, context);
    CHECK(stopped.exit == 0);
    CHECK(fixture.launchd.acts() ==
          std::vector<std::string>{"bootout " + target, "disable " + target});
    nlohmann::json document = service_status(context);
    CHECK(document.at("running") == false);
    CHECK(document.at("enabled") == false);
    CHECK(document.at("installed") == true);
    auto again = run_service_verb(ServiceVerb::Stop, context);
    CHECK(again.exit == 0);
    CHECK_THAT(again.line, ContainsSubstring("already stopped"));

    fixture.launchd.calls.clear();
    CHECK(run_service_verb(ServiceVerb::Start, context).exit == 0);
    CHECK(fixture.launchd.acts() ==
          std::vector<std::string>{"enable " + target,
                                   "bootstrap gui/501 " + context.plan.plist.string()});
    const long first = fixture.launchd.loaded.at(label);
    CHECK_THAT(run_service_verb(ServiceVerb::Start, context).line,
               ContainsSubstring("already running"));

    fixture.launchd.calls.clear();
    CHECK(run_service_verb(ServiceVerb::Restart, context).exit == 0);
    CHECK(fixture.launchd.acts() == std::vector<std::string>{"kickstart -k " + target});
    CHECK(fixture.launchd.loaded.at(label) != first);

    fixture.launchd.calls.clear();
    const auto removed = run_service_verb(ServiceVerb::Uninstall, context);
    CHECK(removed.exit == 0);
    CHECK(fixture.launchd.acts() ==
          std::vector<std::string>{"bootout " + target, "enable " + target});
    CHECK_FALSE(std::filesystem::exists(context.plan.plist));
    CHECK(service_status(context).at("installed") == false);
    const auto gone = run_service_verb(ServiceVerb::Uninstall, context);
    CHECK(gone.exit == 0);
    CHECK_THAT(gone.line, ContainsSubstring("not installed"));
    CHECK(run_service_verb(ServiceVerb::Stop, context).exit == 0);
    // start and restart need it installed.
    CHECK(run_service_verb(ServiceVerb::Start, context).exit == 1);
    CHECK(run_service_verb(ServiceVerb::Restart, context).exit == 1);
}

TEST_CASE("a dev build's service and the release one never touch each other",
          "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext release = fixture.context(Channel::Release);
    ServiceContext dev = fixture.context(Channel::Dev);
    REQUIRE(run_service_verb(ServiceVerb::Install, dev).exit == 0);
    CHECK(std::filesystem::exists(fixture.agents / "com.quantumcompiler.apogee-dev.serve.plist"));
    CHECK_FALSE(std::filesystem::exists(fixture.agents / "com.quantumcompiler.apogee.serve.plist"));
    for (const std::string& call : fixture.launchd.acts()) {
        CHECK(call.find("com.quantumcompiler.apogee.serve") == std::string::npos);
    }
    REQUIRE(run_service_verb(ServiceVerb::Install, release).exit == 0);
    REQUIRE(run_service_verb(ServiceVerb::Stop, dev).exit == 0);
    CHECK(fixture.launchd.loaded.contains("com.quantumcompiler.apogee.serve"));
    REQUIRE(run_service_verb(ServiceVerb::Uninstall, release).exit == 0);
    CHECK(std::filesystem::exists(fixture.agents / "com.quantumcompiler.apogee-dev.serve.plist"));
    CHECK(fixture.launchd.disabled.contains("com.quantumcompiler.apogee-dev.serve"));
}

TEST_CASE(
    "preflight refuses before launchd: no config, a refused bind, a bad serve key, no "
    "usable backend",
    "[operations][serve_service]") {
    Fixture fixture;
    const auto refused_without_calls = [&](std::string_view needle) {
        ServiceContext context = fixture.context();
        context.checks.bind = [](const std::string& host, int, bool allow_remote,
                                 const std::string&) {
            return host != "127.0.0.1" && !allow_remote
                       ? std::string{"refusing to bind " + host + " without allow_remote"}
                       : std::string{};
        };
        context.checks.served = [](const apogee::harness::Config& config,
                                   const std::filesystem::path&) {
            return config.backends.empty() ? std::string{"no usable backend"} : std::string{};
        };
        fixture.launchd.calls.clear();
        const auto outcome = run_service_verb(ServiceVerb::Install, context);
        CHECK(outcome.exit == 1);
        CHECK_THAT(outcome.line, ContainsSubstring(std::string{needle}));
        CHECK(fixture.launchd.calls.empty());
        CHECK_FALSE(std::filesystem::exists(context.plan.plist));
    };

    std::filesystem::remove(fixture.config);
    refused_without_calls("cannot open config file");

    write_text(fixture.config, R"({"backends": {"mock": {"type": "mock"}},
                                   "models": {"default": "mock"},
                                   "serve": {"bind": "0.0.0.0"}})");
    refused_without_calls("refusing to bind 0.0.0.0");

    write_text(fixture.config, R"({"backends": {"mock": {"type": "mock"}},
                                   "models": {"default": "mock"},
                                   "serve": {"tls": "sometimes"}})");
    refused_without_calls("serve.tls");

    write_text(fixture.config, "{}");
    refused_without_calls("no usable backend");
}

TEST_CASE("a key only the shell's environment holds is warned of by name, never copied",
          "[operations][serve_service]") {
    Fixture fixture;
    write_text(fixture.config, R"({
      "backends": {"mock": {"type": "mock"},
                   "openai": {"type": "openai", "model": "gpt-x"},
                   "ref": {"type": "anthropic", "api_key": "${MY_REF_KEY}"}},
      "models": {"default": "mock"}})");
    const apogee::testing::EnvGuard reference{"MY_REF_KEY", std::string{kSecret} + "-ref"};
    ServiceContext context = fixture.context();
    context.env = apogee::secrets::EnvSnapshot::capture([](std::string_view name) {
        return name == "OPENAI_API_KEY" ? std::string{kSecret} : std::string{};
    });
    const auto outcome = run_service_verb(ServiceVerb::Install, context);
    REQUIRE(outcome.exit == 0);
    REQUIRE(outcome.warnings.size() == 2);
    std::string all;
    for (const std::string& warning : outcome.warnings) {
        all += warning + "\n";
    }
    CHECK_THAT(all, ContainsSubstring("OPENAI_API_KEY"));
    CHECK_THAT(all, ContainsSubstring("MY_REF_KEY"));
    CHECK_THAT(all, ContainsSubstring("auth add openai"));
    CHECK_THAT(all, ContainsSubstring("a background service does not see it"));
    // The key's bytes: in no warning, no plist, no document.
    CHECK(all.find(kSecret) == std::string::npos);
    CHECK(read_all(context.plan.plist).find(kSecret) == std::string::npos);
    CHECK(service_status(context).dump().find(kSecret) == std::string::npos);
    // start and restart warn too.
    CHECK(run_service_verb(ServiceVerb::Restart, context).warnings.size() == 2);
    REQUIRE(run_service_verb(ServiceVerb::Stop, context).exit == 0);
    CHECK(run_service_verb(ServiceVerb::Start, context).warnings.size() == 2);
}

TEST_CASE("a hand-started serve on the root refuses install and start, naming its pid",
          "[operations][serve_service]") {
    Fixture fixture;
    fixture.record(4321, "");
    ServiceContext context = fixture.context();
    const auto outcome = run_service_verb(ServiceVerb::Install, context);
    CHECK(outcome.exit == 1);
    CHECK_THAT(outcome.line, ContainsSubstring("pid 4321"));
    CHECK_THAT(outcome.line, ContainsSubstring("http://127.0.0.1:54321"));
    CHECK(fixture.launchd.calls.empty());
    // Once it is gone, install goes ahead.
    fixture.live.erase(4321);
    CHECK(run_service_verb(ServiceVerb::Install, context).exit == 0);
}

TEST_CASE("install from another root refuses, naming both roots and --replace, which moves it",
          "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext first = fixture.context();
    REQUIRE(run_service_verb(ServiceVerb::Install, first).exit == 0);

    const std::filesystem::path other_root = fixture.dir.path() / "other";
    write_text(other_root / "config" / "config.json", kMockConfig);
    ServiceInputs moved = fixture.inputs();
    moved.config_path = other_root / "config" / "config.json";
    moved.apogee_home = other_root.string();
    ServiceContext second = fixture.context();
    second.plan = plan_service(moved);
    fixture.launchd.calls.clear();
    const auto refused = run_service_verb(ServiceVerb::Install, second);
    CHECK(refused.exit == 1);
    CHECK_THAT(refused.line, ContainsSubstring("another root"));
    CHECK_THAT(refused.line, ContainsSubstring(other_root.filename().string()));
    CHECK_THAT(refused.line, ContainsSubstring("--replace"));
    CHECK(fixture.launchd.acts().empty());

    const auto replaced = run_service_verb(ServiceVerb::Install, second, /*replace=*/true);
    CHECK(replaced.exit == 0);
    const auto agent = apogee::platform::read_plist(read_all(second.plan.plist));
    REQUIRE(agent.has_value());
    CHECK(apogee::harness::same_path(agent->working_directory, other_root));
    CHECK(fixture.launchd.acts().front() == "bootout gui/501/com.quantumcompiler.apogee.serve");
}

TEST_CASE(
    "status says what is wrong: a stale plist, a failing run with its log, a version "
    "behind",
    "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext context = fixture.context();
    REQUIRE(run_service_verb(ServiceVerb::Install, context).exit == 0);
    const std::string label = "com.quantumcompiler.apogee.serve";

    // Running an older build.
    fixture.record(fixture.launchd.loaded.at(label), label);
    context.version = "0.2.5";
    nlohmann::json document = service_status(context);
    CHECK(document.at("version_running") == "0.2.4");
    CHECK_THAT(document.at("problems").dump(), ContainsSubstring("running 0.2.4, installed 0.2.5"));

    // Failing at start: loaded, no pid, the last exit 1, the log's tail.
    fixture.launchd.loaded[label] = 0;
    fixture.launchd.last_exit = 1;
    write_text(context.plan.log, "one\ntwo\nthree\nfour\nfive\nsix\ncannot open config\n");
    document = service_status(context);
    CHECK(document.at("running") == false);
    CHECK(document.at("last_exit") == 1);
    CHECK_THAT(document.at("problems").dump(), ContainsSubstring("restarting after a failure"));
    REQUIRE(document.at("log_tail").size() == 5);
    CHECK(document.at("log_tail").back() == "cannot open config");
    CHECK_THAT(apogee::operations::render_service_status(document),
               ContainsSubstring("last exit 1"));

    // The binary it names is gone.
    std::filesystem::remove(fixture.binary);
    CHECK_THAT(service_status(context).at("problems").dump(),
               ContainsSubstring("binary that is gone"));
    const auto row = apogee::operations::check_service(fixture.agents, Channel::Release,
                                                       fixture.config, fixture.running_probe());
    CHECK(row.state == "stale");
}

TEST_CASE("off macOS every verb refuses, naming macOS and the person's own service manager",
          "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext context = fixture.context();
    context.supported = false;
    for (const ServiceVerb verb : {ServiceVerb::Install, ServiceVerb::Start, ServiceVerb::Stop,
                                   ServiceVerb::Restart, ServiceVerb::Uninstall}) {
        const auto outcome = run_service_verb(verb, context);
        CHECK(outcome.exit == 1);
        CHECK_THAT(outcome.line, ContainsSubstring("macOS"));
        CHECK_THAT(outcome.line, ContainsSubstring("service manager"));
    }
    CHECK(fixture.launchd.calls.empty());
}

TEST_CASE("check's row reads the plist and the records alone", "[operations][serve_service]") {
    Fixture fixture;
    CHECK(apogee::operations::check_service(fixture.agents, Channel::Release, fixture.config,
                                            fixture.running_probe())
              .state == "not installed");
    ServiceContext context = fixture.context();
    REQUIRE(run_service_verb(ServiceVerb::Install, context).exit == 0);
    fixture.launchd.calls.clear();
    CHECK(apogee::operations::check_service(fixture.agents, Channel::Release, fixture.config,
                                            fixture.running_probe())
              .state == "stopped");
    fixture.record(fixture.launchd.loaded.at("com.quantumcompiler.apogee.serve"),
                   "com.quantumcompiler.apogee.serve");
    const auto running = apogee::operations::check_service(fixture.agents, Channel::Release,
                                                           fixture.config, fixture.running_probe());
    CHECK(running.state == "running");
    CHECK(fixture.launchd.calls.empty());
}

TEST_CASE("serve.log rolls to serve.log.1 past 10 MiB at restart, and is made again 0600",
          "[operations][serve_service]") {
    Fixture fixture;
    ServiceContext context = fixture.context();
    REQUIRE(run_service_verb(ServiceVerb::Install, context).exit == 0);
    {
        std::ofstream big{context.plan.log, std::ios::binary | std::ios::trunc};
        const std::string chunk(1024 * 1024, 'x');
        for (int i = 0; i < 10; ++i) {
            big << chunk;
        }
        big << "last line\n";
    }
    REQUIRE(run_service_verb(ServiceVerb::Restart, context).exit == 0);
    std::filesystem::path rolled = context.plan.log;
    rolled += ".1";
    REQUIRE(std::filesystem::exists(rolled));
    CHECK(std::filesystem::file_size(rolled) > apogee::operations::kServeLogRollBytes);
    CHECK(std::filesystem::file_size(context.plan.log) == 0);
    // Under the limit, it stays.
    write_text(context.plan.log, "small\n");
    REQUIRE(run_service_verb(ServiceVerb::Restart, context).exit == 0);
    CHECK(read_all(context.plan.log) == "small\n");
}
