#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include "agentloop/reasoning_summary.h"
#include "audit/audit.h"
#include "backends/factory.h"
#include "backends/mock.h"
#include "cli/apps_cmd.h"
#include "cli/auth_cmd.h"
#include "cli/check.h"
#include "cli/devices_cmd.h"
#include "cli/models.h"
#include "cli/people_cmd.h"
#include "cli/registry.h"
#include "cli/remote_parity.h"
#include "cli/root.h"
#include "cli/serve_activity.h"
#include "cli/serve_build.h"
#include "cli/serve_cmd.h"
#include "cli/serve_reload.h"
#include "cli/serve_service_cmd.h"
#include "cli/serve_status.h"
#include "cli/served_notice.h"
#include "cli/tui_agents.h"
#include "cli/tui_doctor.h"
#include "cli/tui_knowledge.h"
#include "cli/tui_runner.h"
#include "cli/tui_symphonies.h"
#include "cli/tui_task.h"
#include "cli/tui_training.h"
#include "cli/tui_workbench.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "contracts/sha256.h"
#include "contracts/todo.h"
#include "embedstore/store.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/activity.h"
#include "httpserver/admin.h"
#include "httpserver/admin_auth.h"
#include "httpserver/admin_auth_routes.h"
#include "httpserver/admin_config.h"
#include "httpserver/admin_devices.h"
#include "httpserver/admin_people.h"
#include "httpserver/admin_tasks.h"
#include "httpserver/admin_training.h"
#include "httpserver/capabilities_route.h"
#include "httpserver/command_door.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "httpserver/scope_file.h"
#include "httpserver/served.h"
#include "knowledge/record.h"
#include "knowledge/store.h"
#include "logger/operational.h"
#include "logger/session.h"
#include "operations/capabilities.h"
#include "operations/collections.h"
#include "operations/read_views.h"
#include "operations/serve_service.h"
#include "operations/usage_view.h"
#include "runtime/serve_record.h"
#include "scope/meter.h"
#include "scope/scope.h"
#include "secrets/devices.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "secrets/resolve.h"
#include "secrets/store.h"
#include "support/cli_home.h"
#include "support/env_guard.h"
#include "support/fake_child.h"
#include "support/fake_launchd.h"
#include "support/fake_transport.h"
#include "tasks/ledger.h"
#include "tls/identity.h"
#include "training/session_export.h"
#include "tui/progress.h"
#include "tui/pump.h"
#include "tui/runner_view.h"
#include "usage/ledger.h"

/// The leak test: one distinctive key, stored every way a key can be stored,
/// then every surface that reports on keys is rendered and searched for it.
///
/// This is the acceptance criterion of the credential store stated as a
/// single assertion: a secret goes in, and nothing that renders, serializes,
/// logs or publishes ever carries it. The surfaces here are the complete set
/// -- the day a new one appears, it is added here.
namespace {

constexpr std::string_view kKey = "sk-LEAKPROBE-7f3a9c1e5b2d";
constexpr std::string_view kFragment = "LEAKPROBE";
/// A task's declared answer, distinctive enough to find anywhere (27i).
constexpr std::string_view kAnswerProbe = "ANSWERPROBE-4e9b1c7d";

struct World {
    apogee::testing::TempDir home{"secrets-leak-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard home_guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.yaml";
    apogee::secrets::CredentialStore store{apogee::secrets::credentials_path(config_path)};
    apogee::secrets::EnvSnapshot env;
    apogee::harness::Config config;

    World() {
        std::filesystem::create_directories(config_path.parent_path());
        std::filesystem::create_directories(home.path() / "logs");
        // Every rung at once: config, store and environment each hold the key.
        std::ofstream{config_path} << "backends:\n"
                                      "  cfg:\n"
                                      "    type: anthropic\n"
                                      "    api_key: \""
                                   << kKey
                                   << "\"\n"
                                      "  stored:\n"
                                      "    type: openai\n"
                                      "  ambient:\n"
                                      "    type: google\n"
                                      // An MCP server whose environment holds the
                                      // key: its view says only that it sets one.
                                      "mcp_servers:\n"
                                      "  probe:\n"
                                      "    command: /bin/true\n"
                                      "    enabled: false\n"
                                      "    env:\n"
                                      "      - \"TOKEN="
                                   << kKey << "\"\n";
        config = apogee::harness::load_config(config_path);
        store.put("openai", kKey);
        env = apogee::secrets::EnvSnapshot::capture([](std::string_view name) {
            return name == "GEMINI_API_KEY" ? std::string{kKey} : "";
        });
    }

    [[nodiscard]] apogee::httpserver::AdminAuthContext context() const {
        return apogee::httpserver::AdminAuthContext{.config_path = config_path, .env = &env};
    }
};

void expect_clean(const std::string& surface, const std::string& text) {
    INFO(surface << ":\n" << text);
    CHECK(text.find(kKey) == std::string::npos);
    CHECK(text.find(kFragment) == std::string::npos);
}

std::string drain(apogee::events::Subscription& subscription) {
    std::string all;
    while (const auto event = subscription.subscriber().wait_for(std::chrono::milliseconds{10})) {
        all += event->type + " " + event->data.dump() + "\n";
    }
    return all;
}

std::string logs_under(const std::filesystem::path& dir) {
    std::string all;
    for (const auto& entry : std::filesystem::directory_iterator{dir}) {
        std::ifstream in{entry.path()};
        std::ostringstream out;
        out << in.rdbuf();
        all += out.str();
    }
    return all;
}

}  // namespace

TEST_CASE("a stored key reaches no listing, report, response, event or log", "[secrets][leak]") {
    const World world;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    // The key IS resolvable from every rung -- otherwise the test proves
    // nothing about the surfaces.
    REQUIRE(
        apogee::secrets::resolve_api_key(world.config.backends.at("cfg"), &world.store, world.env)
            .key == kKey);
    REQUIRE(apogee::secrets::resolve_api_key(world.config.backends.at("stored"), &world.store,
                                             world.env)
                .key == kKey);
    REQUIRE(apogee::secrets::resolve_api_key(world.config.backends.at("ambient"), &world.store,
                                             world.env)
                .key == kKey);

    // The terminal listing.
    const apogee::commands::AuthListing listing =
        apogee::commands::gather_auth_listing(world.config, world.store, world.env);
    REQUIRE(listing.backends.size() == 3);
    expect_clean("auth list", apogee::commands::render_auth_listing(listing));

    // The doctor, both as rows and rendered.
    apogee::commands::CheckInputs inputs;
    inputs.home = world.home.path();
    inputs.config_path = world.config_path;
    inputs.config = world.config;
    inputs.env = [](std::string_view name) {
        return name == "GEMINI_API_KEY" ? std::string{kKey} : "";
    };
    const apogee::commands::CheckReport report = apogee::commands::run_checks(inputs);
    for (const apogee::commands::CheckRow& row : report.rows) {
        expect_clean("check row " + row.name, row.name + row.detail + row.remedy);
    }
    expect_clean("check report", apogee::commands::render_report(report, false));
    // The reads' machine faces (28h): the doctor's document, the model
    // listing's, the agents' and the MCP servers'.
    expect_clean("check --output-format json",
                 apogee::commands::render_report_document(report, std::nullopt).dump());
    expect_clean(
        "models list --output-format json",
        apogee::commands::render_model_document(
            apogee::commands::build_model_rows(world.config, {}, world.config_path, &world.env),
            true)
            .dump());
    expect_clean("agents list --output-format json",
                 apogee::operations::agents_document(world.config).dump());
    expect_clean("mcp list --output-format json",
                 apogee::operations::mcp_servers_document(world.config).dump());
    // The session todo's renders (41d): what the model wrote, and nothing of
    // the store or the environment beside it.
    const apogee::harness::TodoList todo{
        {.text = "Check the stored backend", .state = apogee::harness::TodoState::Active}};
    for (const std::string& line : apogee::harness::describe_todo(todo)) {
        expect_clean("todo line", line);
    }
    expect_clean("todo event", apogee::harness::todo_to_json(todo).dump());

    // Every admin response: the listing, a PUT's echo, a DELETE's, and the
    // backend view.
    expect_clean("GET /v1/admin/auth",
                 apogee::httpserver::admin_list_credentials(world.context()).body);
    apogee::httpserver::HttpRequest put;
    put.method = "PUT";
    put.remote_address = "127.0.0.1";
    put.body = nlohmann::json{{"key", std::string{kKey}}}.dump();
    expect_clean("PUT /v1/admin/auth/anthropic",
                 apogee::httpserver::admin_put_credential(world.context(), "anthropic", put).body);
    expect_clean("DELETE /v1/admin/auth/anthropic",
                 apogee::httpserver::admin_clear_credential(world.context(), "anthropic").body);
    for (const auto& [name, entry] : world.config.backends) {
        expect_clean("backend view " + name, apogee::httpserver::backend_view(name, entry).dump());
    }

    // A build's reasons, whether or not the provider came up.
    apogee::harness::Harness harness{world.config};
    apogee::backends::BuildOptions options;
    options.config_path = world.config_path;
    options.env = &world.env;
    const apogee::backends::BuildResult built = apogee::backends::build_providers(harness, options);
    expect_clean("build summary", built.skipped_summary());
    for (const auto& status : built.statuses) {
        expect_clean("build status", status.reason);
    }
    // The reasoning summary's route, as `/thinking-display` says it (43):
    // a backend's name and why, never its key -- with every entry the chat
    // model, and each the utility model too.
    for (const auto& [chat, unused] : world.config.backends) {
        for (const auto& [utility, also_unused] : world.config.backends) {
            const apogee::agentloop::SummaryRoute route =
                apogee::agentloop::route_summary(harness, chat, utility);
            expect_clean("summary route " + chat + " by " + utility, route.model + route.why_not);
        }
    }

    // Whatever any of that published or logged.
    expect_clean("event bus", drain(subscription));
    expect_clean("operational log", logs_under(world.home.path() / "logs"));

    // And the file itself is the only place it lives -- private.
    if (apogee::harness::supports_private_modes()) {
        CHECK((std::filesystem::status(world.store.path()).permissions() &
               std::filesystem::perms::mask) ==
              (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    }
}

/// The paired devices' secrets (59a): a device token, a pairing code and a
/// TLS private key, each made the way serve and `devices pair` make them,
/// then every listing, doctor row, admin response, harness answer, event and
/// log line searched for each. The token is said once, by the exchange that
/// mints it, and that response is the only place it may be.
TEST_CASE(
    "a device token, a pairing code and a TLS key reach no listing, report, response, "
    "event or log",
    "[secrets][leak][devices]") {
    const World world;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    const std::string code = "LEAKC-ODE77";
    const std::string secret = "QRLEAKSECRETQRLEAKSECRETQR";
    const apogee::tls::Identity identity =
        apogee::tls::load_or_create_self_signed(world.config_path, "leak-host");
    // The key's body, past its PEM header: what a leak would carry.
    const std::string key_body =
        identity.private_key_pem.substr(identity.private_key_pem.find('\n') + 1, 40);
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(world.config_path)};
    registry.begin_pairing(code, secret, "phone");
    const apogee::httpserver::DeviceGate gate{registry, identity.pin};
    apogee::httpserver::HttpRequest exchange;
    exchange.method = "POST";
    exchange.path = "/v1/pair";
    exchange.body =
        nlohmann::json{{"proof", apogee::httpserver::pairing_proof(code, identity.pin)}}.dump();
    const apogee::httpserver::HttpResponse paired = gate.pair(exchange);
    REQUIRE(paired.status == 200);
    const std::string token = nlohmann::json::parse(paired.body)["token"].get<std::string>();
    REQUIRE(registry.authenticate(token).has_value());

    const auto clean = [&](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(token) == std::string::npos);
        CHECK(text.find(token.substr(4, 16)) == std::string::npos);
        CHECK(text.find(code) == std::string::npos);
        CHECK(text.find(apogee::secrets::normalize_pairing_code(code)) == std::string::npos);
        CHECK(text.find(secret) == std::string::npos);
        CHECK(text.find(key_body) == std::string::npos);
        CHECK(text.find("PRIVATE KEY") == std::string::npos);
    };

    // The listings, both faces, and the completion menu's names.
    clean("devices list", apogee::commands::render_device_list(registry.list()));
    clean("devices list --json", apogee::operations::devices_document(registry).dump());
    clean("GET /v1/admin/devices", apogee::httpserver::admin_list_devices(registry).body);
    clean("GET /v1/harness/device",
          apogee::httpserver::DeviceGate::own_view(*registry.authenticate(token)).body);
    // A refused exchange says why and nothing else.
    clean("POST /v1/pair, refused", gate.pair(exchange).body);
    // The doctor.
    apogee::commands::CheckInputs inputs;
    inputs.home = world.home.path();
    inputs.config_path = world.config_path;
    inputs.config = world.config;
    const apogee::commands::CheckReport report = apogee::commands::run_checks(inputs);
    for (const apogee::commands::CheckRow& row : report.rows) {
        clean("check row " + row.name, row.name + row.detail + row.remedy);
    }
    clean("check report", apogee::commands::render_report(report, false));
    clean("check --output-format json",
          apogee::commands::render_report_document(report, std::nullopt).dump());
    // The registry file holds hashes only.
    std::ifstream in{registry.path()};
    std::ostringstream file;
    file << in.rdbuf();
    clean("devices.json", file.str());

    clean("event bus", drain(subscription));
    clean("operational log", logs_under(world.home.path() / "logs"));
}

/// A paired app's token (59f): minted by the exchange an app pairing waits
/// for, then every listing, scope edit, admin response, doctor row, scope
/// file, bus event and log line searched for it. The exchange's answer is the
/// only place it may be; a scope file names an app and its scope, never it.
TEST_CASE("an app token reaches no listing, scope, response, scope file, event or log",
          "[secrets][leak][devices][59f]") {
    const World world;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    const std::string code = "APPLE-AKC0D";
    const std::string secret = "APPQRSECRETAPPQRSECRETAPPQ";
    const apogee::tls::Identity identity =
        apogee::tls::load_or_create_self_signed(world.config_path, "leak-host");
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(world.config_path)};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    registry.begin_app_pairing(code, secret, "portfolio", "this machine", scope);
    const apogee::httpserver::DeviceGate gate{registry, identity.pin};
    apogee::httpserver::HttpRequest exchange;
    exchange.method = "POST";
    exchange.path = "/v1/pair";
    exchange.body = nlohmann::json{{"proof", apogee::httpserver::pairing_proof(code, identity.pin)},
                                   {"requested_scope", {{"backends", {"mock", "other"}}}}}
                        .dump();
    const apogee::httpserver::HttpResponse paired = gate.pair(exchange);
    REQUIRE(paired.status == 200);
    const std::string token = nlohmann::json::parse(paired.body)["token"].get<std::string>();
    REQUIRE(token.starts_with("apa_"));
    const auto app = registry.authenticate(token);
    REQUIRE(app.has_value());

    const auto clean = [&](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(token) == std::string::npos);
        CHECK(text.find(token.substr(4, 16)) == std::string::npos);
        CHECK(text.find(apogee::models::sha256_hex(token)) == std::string::npos);
        CHECK(text.find(code) == std::string::npos);
        CHECK(text.find(secret) == std::string::npos);
    };

    clean("apps list", apogee::commands::render_app_list({*app}, world.config));
    clean("apps list --json", apogee::operations::apps_document(registry).dump());
    clean("devices list", apogee::commands::render_device_list(registry.list()));
    clean("GET /v1/admin/apps", apogee::httpserver::admin_list_apps(registry).body);
    clean("GET /v1/admin/devices", apogee::httpserver::admin_list_devices(registry).body);
    clean("GET /v1/harness/device", apogee::httpserver::DeviceGate::own_view(*app).body);
    apogee::httpserver::HttpRequest widen;
    widen.method = "POST";
    widen.path = "/v1/admin/apps/scope";
    widen.body = nlohmann::json{{"name", "portfolio"}, {"grant_requested", true}}.dump();
    const apogee::scope::ApproveContext approve{.config = &world.config};
    clean("POST /v1/admin/apps/scope",
          apogee::httpserver::admin_scope_app(registry, approve, widen).body);
    clean("POST /v1/pair, refused", gate.pair(exchange).body);
    // The grant a child is handed.
    std::string error;
    const std::unique_ptr<apogee::httpserver::ScopeFile> file =
        apogee::httpserver::ScopeFile::write(apogee::httpserver::grant_of(*app), world.home.path(),
                                             error);
    REQUIRE(file != nullptr);
    {
        std::ifstream in{file->path()};
        std::ostringstream grant;
        grant << in.rdbuf();
        clean("scope file", grant.str());
        CHECK(grant.str().find("portfolio") != std::string::npos);
    }
    if (apogee::harness::supports_private_modes()) {
        CHECK(
            (std::filesystem::status(file->path()).permissions() & std::filesystem::perms::mask) ==
            (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    }
    // The doctor.
    apogee::commands::CheckInputs inputs;
    inputs.home = world.home.path();
    inputs.config_path = world.config_path;
    inputs.config = world.config;
    const apogee::commands::CheckReport report = apogee::commands::run_checks(inputs);
    for (const apogee::commands::CheckRow& row : report.rows) {
        clean("check row " + row.name, row.name + row.detail + row.remedy);
    }
    // The registry file holds the token's hash alone.
    std::ifstream in{registry.path()};
    std::ostringstream stored;
    stored << in.rdbuf();
    CHECK(stored.str().find(token) == std::string::npos);
    clean("event bus", drain(subscription));
    clean("operational log", logs_under(world.home.path() / "logs"));
}

/// The capability document (59g): names, kinds, counts and booleans -- a
/// planted key, model and projector path, system prompt, MCP env value,
/// collection path, source file name, recipe path and device and app token
/// in none of its renderings, the verb's stdout or the route's body.
TEST_CASE("the capability document carries no key, path, prompt or token",
          "[secrets][leak][capabilities][59g]") {
    constexpr std::string_view kPrompt = "PROMPTPROBE-system-prompt";
    constexpr std::string_view kEnvValue = "ENVPROBE-mcp-value";
    constexpr std::string_view kDevice =
        "apd_dddd0000000000000000000000000000000000000000000000000000000000dd";
    constexpr std::string_view kAppToken =
        "apa_eeee0000000000000000000000000000000000000000000000000000000000ee";
    const std::string config = std::string{"models:\n  default: mock\nbackends:\n"} +
                               "  mock:\n    type: mock\n    system_prompt: \"" +
                               std::string{kPrompt} + "\"\n" +
                               "  cloud:\n    type: anthropic\n    model: claude-x\n"
                               "    api_key: \"" +
                               std::string{kKey} + "\"\n" +
                               "  local:\n    type: llamacpp\n"
                               "    model_path: /planted/weights/MODELPROBE.gguf\n"
                               "    mmproj_path: /planted/weights/MMPROJPROBE.gguf\n"
                               "mcp_servers:\n  probe:\n    command: /bin/true\n    env:\n"
                               "      - \"TOKEN=" +
                               std::string{kEnvValue} + "\"\n";
    const apogee::testing::CliHome home{config};
    {
        apogee::embedstore::Store store{apogee::commands::collection_path("resumes")};
        store.replace_source((home.home() / "SOURCEPROBE.md").string(), {"one"});
    }
    std::filesystem::create_directories(apogee::harness::recipes_dir());
    std::ofstream{apogee::harness::recipes_dir() / "probe-recipe.yaml"}
        << "description: a planted recipe\ngoal: Say hi\n";

    const auto clean = [&](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        for (const std::string_view planted :
             {kKey, kFragment, kPrompt, kEnvValue, std::string_view{"MODELPROBE"},
              std::string_view{"MMPROJPROBE"}, std::string_view{"/planted/"},
              std::string_view{"SOURCEPROBE"}, std::string_view{"probe-recipe.yaml"}, kDevice,
              kAppToken}) {
            CHECK(text.find(planted) == std::string::npos);
        }
        CHECK(text.find(home.home().string()) == std::string::npos);
        CHECK(text.find(home.config_path().string()) == std::string::npos);
    };

    std::string out;
    std::string err;
    REQUIRE(home.run({"__capabilities"}, &out, &err) == 0);
    clean("apogee __capabilities", out);
    CHECK(out.find("probe-recipe") != std::string::npos);  // named, by its name alone
    CHECK(out.find("resumes") != std::string::npos);

    // The route, for a device and for an app over the same install.
    const apogee::harness::Config loaded = apogee::harness::load_config(home.config_path());
    apogee::harness::Harness harness{loaded};
    apogee::backends::BuildOptions build;
    build.config_path = home.config_path();
    (void)apogee::backends::build_providers(harness, build);
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    scope.collections = {"resumes"};
    scope.tasks = {"recipe:probe-recipe"};
    (void)registry.add("phone", "phone", kDevice);
    (void)registry.add_app("portfolio", "this machine", scope, kAppToken);
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::httpserver::Mux mux{handler};
    mux.mount_harness(gate);
    const apogee::httpserver::CapabilityRoute route{apogee::httpserver::CapabilityRouteOptions{
        .config = &loaded, .harness = &harness, .version = "0"}};
    mux.mount_capabilities(route);
    for (const std::string_view token : {kDevice, kAppToken}) {
        apogee::httpserver::HttpRequest request;
        request.method = "GET";
        request.path = "/v1/harness/capabilities";
        request.remote_address = "127.0.0.1";
        request.headers["authorization"] = "Bearer " + std::string{token};
        const apogee::httpserver::HttpResponse response = mux.dispatch(request);
        REQUIRE(response.status == 200);
        clean("GET /v1/harness/capabilities", response.body);
    }
}

/// The command door (59d): a device's token reaches no door child -- on argv,
/// in its environment, on stdin -- and neither it nor a stored key reaches a
/// door response the door writes itself, a job's events, its records, the
/// admin registry's bus events, or the door's log lines.
TEST_CASE("a device token and a stored key reach no door child, response, event or log",
          "[secrets][leak][devices][door]") {
    const World world;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(world.config_path)};
    const std::string token = apogee::httpserver::mint_device_token();
    (void)registry.add("phone", "phone", token);
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};

    std::vector<apogee::platform::ChildCommand> started;
    std::vector<apogee::httpserver::DoorRequest> ran;
    std::vector<std::string> logged;
    apogee::testing::FakeSpawner spawner;
    spawner.stdout_scripts = {"{\"type\":\"job\",\"verb\":\"models pull\"}\n"};
    spawner.stderr_script = "apogee models: pulled\n";
    apogee::httpserver::JobRegistry jobs{apogee::events::default_bus()};
    apogee::httpserver::CommandDoorOptions options;
    options.child.program = "/opt/apogee";
    options.child.extra_environment = {{"APOGEE_HOME", world.home.path().string()}};
    options.start_child = [&](const apogee::platform::ChildCommand& command, std::string& error) {
        started.push_back(command);
        return spawner(command, error);
    };
    options.run = [&](const apogee::httpserver::DoorRequest& request) {
        ran.push_back(request);
        return apogee::httpserver::DoorResult{.exit = 0, .stdout_text = "{\"data\":[]}\n"};
    };
    options.classify = [](const std::vector<std::string>& argv) {
        return apogee::commands::remote_door(argv);
    };
    options.commands = apogee::commands::remote_commands_json();
    options.registry = &jobs;
    options.on_log = [&logged](std::string_view line) { logged.emplace_back(line); };
    apogee::httpserver::CommandDoor door{std::move(options)};
    apogee::harness::Harness harness{world.config};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::httpserver::Mux mux{handler};
    mux.mount_harness(gate);
    mux.mount_door(door);

    const auto send = [&](std::string method, std::string path, std::string body,
                          std::string bearer) {
        apogee::httpserver::HttpRequest request;
        request.method = std::move(method);
        request.path = std::move(path);
        request.remote_address = "192.168.1.9";
        request.headers["authorization"] = "Bearer " + bearer;
        request.body = std::move(body);
        apogee::httpserver::HttpResponse response = mux.dispatch(request);
        std::string text = response.body;
        if (response.streamed()) {
            response.stream([&text](std::string_view bytes) {
                text += bytes;
                return true;
            });
        }
        return text;
    };
    const auto clean = [&](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(token) == std::string::npos);
        CHECK(text.find(token.substr(4, 16)) == std::string::npos);
        CHECK(text.find(kKey) == std::string::npos);
        CHECK(text.find(kFragment) == std::string::npos);
    };

    clean("POST /v1/harness/run",
          send("POST", "/v1/harness/run", R"({"argv":["models","list","--output-format","json"]})",
               token));
    clean("POST /v1/harness/run, refused",
          send("POST", "/v1/harness/run", R"({"argv":["auth","add","anthropic"]})", token));
    clean("POST /v1/harness/run, unpaired",
          send("POST", "/v1/harness/run", R"({"argv":["models","list"]})",
               "apd_" + std::string{kKey.substr(3)}));
    const std::string job =
        send("POST", "/v1/harness/jobs", R"({"argv":["models","pull","o/m"]})", token);
    clean("POST /v1/harness/jobs", job);
    const std::string id = nlohmann::json::parse(job).at("job_id").get<std::string>();
    clean("GET /v1/harness/jobs/{id}/events",
          send("GET", "/v1/harness/jobs/" + id + "/events", {}, token));
    clean("GET /v1/harness/jobs", send("GET", "/v1/harness/jobs", {}, token));
    clean("GET /v1/harness/jobs/{id}", send("GET", "/v1/harness/jobs/" + id, {}, token));
    clean("DELETE /v1/harness/jobs/{id}", send("DELETE", "/v1/harness/jobs/" + id, {}, token));
    clean("GET /v1/harness/commands", send("GET", "/v1/harness/commands", {}, token));
    door.stop_all();

    // What reached each child: never the token, on argv, in its environment
    // or on its stdin.
    REQUIRE(started.size() == 1);
    REQUIRE(ran.size() == 1);
    for (const apogee::platform::ChildCommand& command : started) {
        std::string all = command.program;
        for (const std::string& word : command.arguments) {
            all += " " + word;
        }
        for (const auto& [name, value] : command.extra_environment) {
            all += " " + name + "=" + value;
        }
        clean("a job's child", all);
    }
    for (const apogee::httpserver::DoorRequest& request : ran) {
        std::string all = request.stdin_bytes.value_or("");
        for (const std::string& word : request.argv) {
            all += " " + word;
        }
        clean("a command's child", all);
    }
    std::string log;
    for (const std::string& line : logged) {
        log += line + "\n";
    }
    REQUIRE_FALSE(logged.empty());
    clean("the door's log", log);
    clean("event bus", drain(subscription));
}

/// The ledger sweep (27i): a task's declared answer is stored in its ledger
/// like any other field -- the docs and `--help` say plainly that a
/// credential does not belong in one -- so this holds where it may travel.
/// It belongs in the ledger, in `task status` (which shows what the task was
/// handed), and in the conversation, as the tool result the model read; and
/// nowhere else: not the run's own lines, not `task list` or `chats list`,
/// not the operational log, not the event bus -- and, since 27j, none of the
/// surfaces a host or a remote client reads: `task status` and `task list`
/// as JSON, the admin plane's task routes, and machine mode's stream of a
/// task's run, each of which says an answer existed and never what it said.
/// Nor does any of those name the ledger's path.
TEST_CASE("the shell's workbench views draw no key, wherever it was stored",
          "[secrets][leak][tui]") {
    // The full-screen shell's views (32d) report on backends too: every row,
    // heading and detail each draws, searched for the key in every rung.
    const World world;
    apogee::commands::RootContext context;
    context.config_path = world.config_path.string();
    for (const apogee::tui::ListOptions& options :
         {apogee::commands::models_view_options(context, {}),
          apogee::commands::config_view_options(context),
          apogee::commands::suites_view_options(context, {}),
          apogee::commands::chats_view_options(context, {}),
          apogee::commands::check_view_options(context),
          apogee::commands::providers_view_options(context),
          apogee::commands::system_view_options(
              apogee::commands::SystemSeams{.wait = [](std::chrono::milliseconds) {}}),
          apogee::commands::knowledge_view_options(context),
          apogee::commands::collections_view_options(context),
          apogee::commands::graph_view_options(context),
          apogee::commands::symphonies_view_options(context, {}),
          apogee::commands::task_view_options(context, nullptr),
          apogee::commands::train_view_options(context, nullptr, {}),
          apogee::commands::datasets_view_options(context, nullptr, {}),
          apogee::commands::agents_view_options(context, {}),
          apogee::commands::mcp_view_options(context, {}),
          apogee::commands::auth_view_options(context)}) {
        const auto [heading, rows] = options.load();
        std::string drawn;
        for (const std::string& line : heading) {
            drawn += line + "\n";
        }
        for (const apogee::tui::ListRow& row : rows) {
            drawn += row.key + ":";
            for (const std::string& cell : row.cells) {
                drawn += " " + cell;
            }
            drawn += "\n";
            if (options.detail) {
                for (const std::string& line : options.detail(row)) {
                    drawn += "  " + line + "\n";
                }
            }
        }
        expect_clean("the shell's " + options.title + " view", drawn);
    }
}

TEST_CASE("the exec line's output region draws no key, wherever it was stored",
          "[secrets][leak][tui][child]") {
    // The runner (37h) shows a command's own output: the reads that report on
    // backends and servers, run as the shell's child in the world with the
    // key in every rung, searched whole.
    const std::filesystem::path binary{APOGEE_EXECUTABLE};
    std::error_code missing;
    if (!std::filesystem::is_regular_file(binary, missing)) {
        SKIP("this build made no apogee binary to run as the shell's child");
    }
    const World world;
    apogee::commands::RootContext context;
    context.config_path = world.config_path.string();
    apogee::tui::ManualPump pump;
    const auto output = std::make_shared<apogee::tui::Progress>(pump);
    const apogee::tui::ExecLineOptions options =
        apogee::commands::exec_line_options(context, output, binary);
    for (const char* line : {"models list", "config get backends.cfg", "auth list", "mcp list",
                             "check", "providers"}) {
        REQUIRE(options.run("", line).empty());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
        while (output->running()) {
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            (void)pump.drain();
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        std::string drawn = output->heading() + "\n";
        for (const std::string& said : output->lines()) {
            drawn += said + "\n";
        }
        expect_clean(std::string{"the exec line's output of "} + line, drawn);
    }
}

TEST_CASE("the completion menu's rows draw no key, wherever it was stored",
          "[secrets][leak][tui][menu]") {
    // 45b: a menu row's group and description come from the public reads --
    // a backend's type and model, a roster's name and date, a chat's title --
    // so with the key in every rung, none of the menus on its names says it.
    const World world;
    apogee::commands::RootContext context;
    context.config_path = world.config_path.string();
    for (const char* line : {"complete -m ", "complete -m c", "chat --resume ", "models info ",
                             "config delete-backend ", "auth remove "}) {
        std::string drawn;
        for (const apogee::tui::MenuItem& item :
             apogee::commands::exec_menu_items(context, "", line)) {
            drawn += item.group + " | " + item.text + " | " + item.label + " | " +
                     item.description + "\n";
        }
        expect_clean(std::string{"the exec line's menu for "} + line, drawn);
    }
}

TEST_CASE("a task's declared answer is found only where it belongs", "[tasks][leak][policy]") {
    apogee::testing::CliHome home{""};
    const std::filesystem::path script = home.home() / "script.json";
    std::ofstream{script} << R"({"turns": [{"text": "1. Ask."},
        {"text": "", "tool_calls": [{"name": "ask_user", "arguments": {"questions": [
          {"header": "Colour", "question": "Which colour?",
           "options": [{"label": "Red"}, {"label": "Green"}]}]}}]},
        {"text": "Settled.\nTASK STATUS: DONE"}]})";
    std::ofstream{home.config_path()}
        << "backends:\n  m:\n    type: mock\n    model_path: " << script.string()
        << "\nmodels:\n  default: m\nmemory:\n  recall: false\n";
    std::filesystem::create_directories(home.home() / "logs");

    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    std::string ran;
    REQUIRE(home.run({"task", "run", "Pick a colour", "--tools", "--on-question",
                      "answer:" + std::string{kAnswerProbe}},
                     &ran) == 0);
    const std::vector<apogee::tasks::Task> tasks = apogee::tasks::list_tasks(home.home() / "tasks");
    REQUIRE(tasks.size() == 1);
    const apogee::tasks::Task& task = tasks.front();

    // Where it belongs -- else the sweep proves nothing.
    const auto read = [](const std::filesystem::path& path) {
        std::ifstream in{path};
        std::ostringstream out;
        out << in.rdbuf();
        return out.str();
    };
    CHECK(read(apogee::tasks::ledger_path(home.home() / "tasks", task.id)).find(kAnswerProbe) !=
          std::string::npos);
    std::string status;
    REQUIRE(home.run({"task", "status", task.id}, &status) == 0);
    CHECK(status.find(kAnswerProbe) != std::string::npos);
    CHECK(read(home.home() / "sessions" / (task.session_id + ".json")).find(kAnswerProbe) !=
          std::string::npos);

    // And nowhere else.
    const auto clean = [](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(kAnswerProbe) == std::string::npos);
    };
    clean("the run's own output", ran);
    std::string listed;
    REQUIRE(home.run({"task", "list"}, &listed) == 0);
    clean("task list", listed);
    REQUIRE(home.run({"chats", "list"}, &listed) == 0);
    clean("chats list", listed);
    clean("event bus", drain(subscription));
    clean("operational log", logs_under(home.home() / "logs"));

    // The surfaces a host or a remote client reads (27j): the same task, and
    // a second run of it in machine mode. None carries the answer, nor the
    // private layout's path to the ledger.
    const std::string ledgers = (home.home() / "tasks").string();
    const auto served = [&clean, &ledgers](const std::string& surface, const std::string& text) {
        clean(surface, text);
        INFO(surface << ":\n" << text);
        CHECK(text.find(ledgers) == std::string::npos);
        CHECK(text.find("task.json") == std::string::npos);
    };
    std::string err;
    REQUIRE(home.run({"task", "status", task.id, "--output-format", "json"}, &listed, &err) == 0);
    CHECK(listed.find("\"on_question\":\"answer\"") != std::string::npos);  // it existed
    served("task status --output-format json", listed);
    REQUIRE(home.run({"task", "list", "--output-format", "json"}, &listed, &err) == 0);
    served("task list --output-format json", listed);
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home().string()};
        apogee::httpserver::HttpRequest request;
        request.method = "GET";
        request.path = "/v1/admin/tasks";
        served("GET /v1/admin/tasks", apogee::httpserver::admin_list_tasks(request).body);
        served("GET /v1/admin/tasks/{id}", apogee::httpserver::admin_get_task(task.id).body);
    }
    std::string stream;
    REQUIRE(home.run({"task", "run", "Pick a colour", "--tools", "--on-question",
                      "answer:" + std::string{kAnswerProbe}, "--output-format", "stream-json"},
                     &stream, &err) == 0);
    CHECK(stream.find("\"task_finished\"") != std::string::npos);
    served("task run --output-format stream-json (stdout)", stream);
    clean("task run --output-format stream-json (stderr)", err);
    clean("event bus, after the surfaces", drain(subscription));
}

TEST_CASE("a response_format's schema and its answer reach no log line or event (59h)",
          "[leak][structured][59h]") {
    // Request data, never secrets -- but never logged either: serve's log
    // stays method, path and status, and the turn's line names the backend.
    constexpr std::string_view kSchemaProbe = "SCHEMAPROBE-2b8e4f1a";
    constexpr std::string_view kAnswerText = "ANSWERTEXTPROBE-9c3d5e7f";
    const apogee::testing::TempDir home{"structured-leak-" +
                                        std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::create_directories(home.path() / "logs");
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    const std::string conforming = R"({"probe": ")" + std::string{kAnswerText} + R"("})";
    apogee::backends::MockProvider::Options options;
    options.backend_name = "mock";
    // Conforming; then twice prose, for the 502; then conforming, streamed.
    options.turns = {{conforming, {}, apogee::harness::FinishReason::Stop, {}},
                     {std::string{kAnswerText}, {}, apogee::harness::FinishReason::Stop, {}},
                     {std::string{kAnswerText}, {}, apogee::harness::FinishReason::Stop, {}},
                     {conforming, {}, apogee::harness::FinishReason::Stop, {}}};
    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n", "test")};
    harness.register_provider("mock",
                              std::make_shared<apogee::backends::MockProvider>(std::move(options)));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, served, nullptr};
    const apogee::httpserver::Mux mux{handler};

    nlohmann::json body = nlohmann::json::parse(
        R"({"messages": [{"role": "user", "content": "who?"}], "response_format": {"type":
        "json_schema", "json_schema": {"name": "probe", "schema": {"type": "object"}}}})");
    body["response_format"]["json_schema"]["schema"]["description"] = std::string{kSchemaProbe};
    apogee::httpserver::HttpRequest request;
    request.method = "POST";
    request.path = "/v1/chat/completions";
    request.body = body.dump();
    CHECK(mux.dispatch(request).status == 200);
    CHECK(mux.dispatch(request).status == 502);
    body["stream"] = true;
    request.body = body.dump();
    const apogee::httpserver::HttpResponse streamed = mux.dispatch(request);
    REQUIRE(streamed.streamed());
    std::string frames;
    streamed.stream([&frames](std::string_view piece) {
        frames += piece;
        return true;
    });
    CHECK(frames.find(kAnswerText) != std::string::npos);  // the client got it

    const std::string bus = drain(subscription);
    const std::string logs = logs_under(home.path() / "logs");
    INFO(logs);
    CHECK_FALSE(logs.empty());
    for (const std::string_view probe : {kSchemaProbe, kAnswerText}) {
        CHECK(logs.find(probe) == std::string::npos);
        CHECK(bus.find(probe) == std::string::npos);
    }
}

TEST_CASE("an app's own tools reach no log line or event, and no stored key reaches them (60c)",
          "[leak][tools][60c]") {
    // An app's declaration, the model's call and the app's result are
    // request data: the client gets them, serve's log never does -- it stays
    // method, path and status -- and nothing of the server's secrets rides
    // a handed-back call.
    constexpr std::string_view kDescriptionProbe = "DECLPROBE-4e1b7c2a";
    constexpr std::string_view kArgumentProbe = "ARGPROBE-8d2f6a3c";
    constexpr std::string_view kResultProbe = "RESULTPROBE-1a9e5b7d";
    const World world;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    apogee::harness::ToolCall call;
    call.id = "call_1";
    call.name = "search_postings";
    call.arguments = R"({"q":")" + std::string{kArgumentProbe} + R"("})";
    apogee::backends::MockProvider::Options options;
    options.backend_name = "mock";
    options.turns = {{"", {call}, apogee::harness::FinishReason::ToolCalls, {}},
                     {"saw it", {}, apogee::harness::FinishReason::Stop, {}},
                     {"", {call}, apogee::harness::FinishReason::ToolCalls, {}}};
    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n", "test")};
    harness.register_provider("mock",
                              std::make_shared<apogee::backends::MockProvider>(std::move(options)));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, served, nullptr};
    const apogee::httpserver::Mux mux{handler};

    nlohmann::json body{
        {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "find"}}})},
        {"tools", nlohmann::json::array({{{"type", "function"},
                                          {"function",
                                           {{"name", "search_postings"},
                                            {"description", std::string{kDescriptionProbe}},
                                            {"parameters", {{"type", "object"}}}}}}})}};
    apogee::httpserver::HttpRequest request;
    request.method = "POST";
    request.path = "/v1/chat/completions";
    request.body = body.dump();
    const apogee::httpserver::HttpResponse handed = mux.dispatch(request);
    REQUIRE(handed.status == 200);
    CHECK(handed.body.find(kArgumentProbe) != std::string::npos);  // the client got it
    CHECK(handed.body.find(kKey) == std::string::npos);
    const nlohmann::json message = nlohmann::json::parse(handed.body)["choices"][0]["message"];
    body["messages"].push_back(message);
    body["messages"].push_back(
        {{"role", "tool"}, {"tool_call_id", "call_1"}, {"content", std::string{kResultProbe}}});
    request.body = body.dump();
    const apogee::httpserver::HttpResponse answered = mux.dispatch(request);
    REQUIRE(answered.status == 200);
    CHECK(answered.body.find(kKey) == std::string::npos);
    body["stream"] = true;
    body["messages"] = nlohmann::json::array({{{"role", "user"}, {"content", "again"}}});
    request.body = body.dump();
    const apogee::httpserver::HttpResponse streamed = mux.dispatch(request);
    REQUIRE(streamed.streamed());
    std::string frames;
    streamed.stream([&frames](std::string_view piece) {
        frames += piece;
        return true;
    });
    CHECK(frames.find(kArgumentProbe) != std::string::npos);
    CHECK(frames.find(kKey) == std::string::npos);

    const std::string bus = drain(subscription);
    const std::string logs = logs_under(world.home.path() / "logs");
    INFO(logs);
    CHECK_FALSE(logs.empty());
    for (const std::string_view probe :
         {kDescriptionProbe, kArgumentProbe, kResultProbe, std::string_view{kKey}}) {
        CHECK(logs.find(probe) == std::string::npos);
        CHECK(bus.find(probe) == std::string::npos);
    }
}

TEST_CASE("the admin token reaches no runtime record, serve status or status route (62a)",
          "[leak][serve][62a]") {
    // A distinctive token in the file serve reads, then every surface 62a
    // adds searched for it: the record on disk, serve status's document and
    // text, and GET /v1/admin/status's body. It is sent once, in the
    // Authorization header of the loopback query, and nowhere else.
    constexpr std::string_view kTokenProbe = "ADMINPROBE-62a-0f1e2d3c4b5a6978";
    const apogee::testing::TempDir home{"leak-62a-" + std::to_string(std::random_device{}())};
    const std::filesystem::path config = home.path() / "config" / "config.json";
    std::filesystem::create_directories(config.parent_path());
    std::ofstream{apogee::httpserver::admin_token_path(config)} << kTokenProbe << "\n";

    apogee::runtime::ServeRecord record;
    record.pid = 4100;
    record.instance = "inst-leak";
    record.started = "2026-12-05T10:00:00Z";
    record.address.url = "http://127.0.0.1:50100";
    record.address.port = 50100;
    record.admin.url = record.address.url + "/v1/admin";
    record.admin.token_file = apogee::httpserver::admin_token_path(config).string();
    record.config = config.string();
    const std::filesystem::path file = apogee::runtime::write_record(config, record);
    std::ifstream in{file};
    const std::string on_disk{std::istreambuf_iterator<char>{in}, {}};
    CHECK(on_disk.find(kFragment) == std::string::npos);
    CHECK(on_disk.find("ADMINPROBE") == std::string::npos);

    // The route, through the mux, with the token.
    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n", "test")};
    apogee::httpserver::HandlerOptions options;
    options.served = {"mock"};
    options.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, options, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = config;
    admin_options.server.instance = "inst-leak";
    apogee::httpserver::AdminHandler admin{std::move(admin_options), jobs, bus};
    const apogee::httpserver::Mux mux{handler, admin, std::string{kTokenProbe}};
    apogee::httpserver::HttpRequest request;
    request.method = "GET";
    request.path = "/v1/admin/status";
    request.remote_address = "127.0.0.1";  // this machine (62g)
    request.headers["authorization"] = "Bearer " + std::string{kTokenProbe};
    const apogee::httpserver::HttpResponse route = mux.dispatch(request);
    REQUIRE(route.status == 200);
    CHECK(route.body.find("ADMINPROBE") == std::string::npos);

    // serve status, the route's body as its live answer.
    apogee::testing::FakeTransport transport{{{.body = route.body}}};
    const nlohmann::json document =
        apogee::commands::serve_status_document(apogee::commands::ServeStatusProbe{
            .config_path = config, .transport = &transport, .running = [](long pid) {
                return pid == 4100;
            }});
    REQUIRE(document.at("servers").at(0).at("state") == "running");
    CHECK(document.dump().find("ADMINPROBE") == std::string::npos);
    CHECK(apogee::commands::render_serve_status(document, config).find("ADMINPROBE") ==
          std::string::npos);
    // Sent in the header of each query -- the status, and since 62b the
    // served read -- and in nothing else of either request.
    REQUIRE(transport.attempts() == 2);
    for (const apogee::backends::HttpRequest& sent : transport.requests()) {
        CHECK(sent.url.find("ADMINPROBE") == std::string::npos);
        CHECK(sent.body.empty());
        REQUIRE(sent.headers.size() == 1);
        CHECK(sent.headers.front().value == "Bearer " + std::string{kTokenProbe});
    }
}

TEST_CASE("a backend key changed across a reload reaches no document, event, log or notice (62b)",
          "[leak][serve][62b]") {
    // A literal key in the file the server was built from, then a different
    // one: every surface 62b adds -- the reload document, the drift, the
    // served view, the event, the log line, serve's stderr line and the
    // config verb's notice -- searched for both.
    constexpr std::string_view kServedKey = "sk-KEYPROBE-62b-served-1a2b3c";
    constexpr std::string_view kDiskKey = "sk-KEYPROBE-62b-disk-4d5e6f";
    const apogee::testing::TempDir home{"leak-62b-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::create_directories(home.path() / "logs");
    const std::filesystem::path config = home.path() / "config.json";
    const auto write = [&config](std::string_view key) {
        std::ofstream{config, std::ios::trunc}
            << R"({"backends": {"mock": {"type": "mock", "model": "mock-1", "api_key": ")" << key
            << R"("}}, "models": {"default": "mock"}})";
    };
    write(kServedKey);
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    apogee::commands::ServeBuildInput input;
    input.config_path = config;
    apogee::httpserver::SnapshotHolder holder{
        apogee::commands::build_served(input, apogee::harness::load_config(config), nullptr),
        config,
        [&input](const apogee::harness::Config& file,
                 const std::shared_ptr<const apogee::httpserver::ServedSnapshot>& previous)
            -> std::shared_ptr<const apogee::httpserver::ServedSnapshot> {
            return apogee::commands::build_served(input, file, previous);
        },
        {}};
    write(kDiskKey);
    const std::string drift = apogee::httpserver::served_document(holder).dump();
    CHECK(drift.find("backends.mock.api_key") != std::string::npos);  // named, not said
    const apogee::httpserver::ReloadReport report = holder.reload("cli");
    REQUIRE(report.reloaded);
    const std::string document = apogee::httpserver::to_json(report).dump();
    const std::string after = apogee::httpserver::served_document(holder).dump();
    const std::string line = apogee::commands::reload_line(report);
    const std::string notice = apogee::commands::notice_line(
        {apogee::commands::ServerReload{.record = {}, .report = nlohmann::json::parse(document)}});
    const std::string text = apogee::commands::render_reload(nlohmann::json::parse(document));
    const std::string events = drain(subscription);
    const std::string logs = logs_under(home.path() / "logs");
    CHECK_FALSE(logs.empty());
    for (const std::string& surface : {drift, document, after, line, notice, text, events, logs}) {
        INFO(surface);
        CHECK(surface.find("KEYPROBE") == std::string::npos);
    }
}

TEST_CASE(
    "an environment key and a stored key reach no plist, service document, check row or "
    "log (62d)",
    "[leak][serve][serve_service]") {
    // A distinctive key in this process's environment, where the shell would
    // hold it, and another in the store: the service's every surface is
    // searched for both. The environment's is named as a variable alone.
    constexpr std::string_view kEnvProbe = "sk-ENVPROBE-62d-a1b2c3d4e5f6";
    constexpr std::string_view kStoreProbe = "sk-STOREPROBE-62d-0f9e8d7c";
    const apogee::testing::TempDir dir{"leak-62d-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard env_key{"OPENAI_API_KEY", std::string{kEnvProbe}};
    const std::filesystem::path root = dir.path() / "root";
    const std::filesystem::path config = root / "config" / "config.json";
    std::filesystem::create_directories(config.parent_path());
    std::ofstream{config} << R"({"backends": {"mock": {"type": "mock"},
                                              "openai": {"type": "openai", "model": "x"},
                                              "claude": {"type": "anthropic", "model": "y"}},
                                 "models": {"default": "mock"}})";
    apogee::secrets::CredentialStore store{apogee::secrets::credentials_path(config)};
    store.put("anthropic", kStoreProbe);
    std::filesystem::create_directories(dir.path() / "bin");
    std::ofstream{dir.path() / "bin" / "apogee"} << "#!/bin/sh\n";

    apogee::testing::FakeLaunchd launchd;
    apogee::operations::ServiceContext service;
    service.plan = apogee::operations::plan_service(
        apogee::operations::ServiceInputs{.channel = apogee::harness::Channel::Dev,
                                          .config_path = config,
                                          .executable = dir.path() / "bin" / "apogee",
                                          .path = "/usr/bin:/bin",
                                          .apogee_home = root.string(),
                                          .agents_dir = dir.path() / "LaunchAgents"});
    service.control = &launchd;
    service.supported = true;
    service.env = apogee::secrets::EnvSnapshot::capture([](std::string_view name) {
        const char* value = std::getenv(std::string{name}.c_str());
        return value == nullptr ? std::string{} : std::string{value};
    });
    service.running = [](long) { return false; };

    std::string said;
    for (const auto verb :
         {apogee::operations::ServiceVerb::Install, apogee::operations::ServiceVerb::Restart,
          apogee::operations::ServiceVerb::Status}) {
        for (const auto format :
             {apogee::commands::ReadFormat::Text, apogee::commands::ReadFormat::Json}) {
            std::ostringstream out;
            std::ostringstream err;
            CHECK(apogee::commands::run_service_command(verb, service, false, format, out, err) ==
                  0);
            said += out.str() + err.str();
        }
    }
    // Warned of by name.
    CHECK(said.find("OPENAI_API_KEY") != std::string::npos);
    std::ifstream plist_in{service.plan.plist};
    const std::string plist{std::istreambuf_iterator<char>{plist_in}, {}};
    std::ifstream log_in{service.plan.log};
    const std::string log{std::istreambuf_iterator<char>{log_in}, {}};
    const std::string row = apogee::operations::check_service(dir.path() / "LaunchAgents",
                                                              apogee::harness::Channel::Dev, config,
                                                              [](long) { return false; })
                                .detail;
    for (const std::string_view probe :
         {std::string_view{"ENVPROBE"}, std::string_view{"STOREPROBE"}}) {
        CHECK(said.find(probe) == std::string::npos);
        CHECK(plist.find(probe) == std::string::npos);
        CHECK(log.find(probe) == std::string::npos);
        CHECK(row.find(probe) == std::string::npos);
        for (const std::string& call : launchd.calls) {
            CHECK(call.find(probe) == std::string::npos);
        }
    }
}

TEST_CASE("no device, app or admin token reaches the activity, its events or serve activity (62e)",
          "[secrets][leak][62e]") {
    const apogee::testing::TempDir home{"leak-activity-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    const std::filesystem::path config = home.path() / "config" / "config.json";
    constexpr std::string_view kDevice =
        "apd_5eed0000111122223333444455556666777788889999aaaabbbbccccddddeeee";
    constexpr std::string_view kAppToken =
        "apa_5eed1111222233334444555566667777888899990000aaaabbbbccccddddffff";
    constexpr std::string_view kAdmin = "leak-activity-admin-token-5eed5eed5eed5eed";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    (void)registry.add("phone", "phone", kDevice);
    apogee::secrets::AppScope scope;
    scope.backends = {"mock"};
    (void)registry.add_app("portfolio", "this machine", scope, kAppToken);

    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n    model: m\n", "<t>")};
    harness.register_provider("mock", std::make_shared<apogee::backends::MockProvider>(
                                          apogee::backends::MockProvider::Options{}));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, std::move(served), nullptr};
    apogee::httpserver::ActivityTable activity;
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = config;
    admin_options.devices = &registry;
    admin_options.activity = &activity;
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    apogee::httpserver::Mux mux{handler, admin, std::string{kAdmin}};
    mux.mount_harness(gate);
    mux.mount_activity(activity);
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());

    const auto send = [&mux](std::string path, std::string_view bearer, std::string body) {
        apogee::httpserver::HttpRequest request;
        request.method = body.empty() ? "GET" : "POST";
        request.path = std::move(path);
        request.remote_address = "127.0.0.1";
        request.headers["authorization"] = "Bearer " + std::string{bearer};
        request.body = std::move(body);
        return mux.dispatch(request);
    };
    const std::string chat = R"({"session_id":"new","messages":[{"role":"user","content":"hi"}]})";
    REQUIRE(send("/v1/chat/completions", kDevice, chat).status == 200);
    REQUIRE(
        send("/v1/chat/completions", kAppToken, R"({"messages":[{"role":"user","content":"hi"}]})")
            .status == 200);
    // A one-byte-off device token: refused, and still never said.
    std::string almost{kDevice};
    almost.back() = 'f';
    CHECK(send("/v1/chat/completions", almost, chat).status == 401);
    CHECK(send("/v1/admin/activity", kDevice, "").status == 401);
    const apogee::httpserver::HttpResponse read = send("/v1/admin/activity", kAdmin, "");
    REQUIRE(read.status == 200);

    std::string surfaces = read.body + "\n";
    while (const auto event = subscription.subscriber().wait_for(std::chrono::milliseconds{10})) {
        surfaces += event->type + " " + event->data.dump() + "\n";
    }
    const nlohmann::json document = nlohmann::json::parse(read.body);
    surfaces += apogee::commands::render_activity(document);
    REQUIRE(surfaces.find("device:phone") != std::string::npos);
    REQUIRE(surfaces.find("app:portfolio") != std::string::npos);
    for (const std::string_view token : {kDevice, kAppToken, kAdmin, std::string_view{almost}}) {
        INFO(surfaces);
        CHECK(surfaces.find(token) == std::string::npos);
        CHECK(surfaces.find(apogee::models::sha256_hex(token)) == std::string::npos);
    }
}

namespace {

/// Every byte of every file under `dir`.
std::string every_byte(const std::filesystem::path& dir) {
    std::string out;
    std::error_code code;
    for (const auto& item : std::filesystem::recursive_directory_iterator(dir, code)) {
        if (item.is_regular_file()) {
            std::ifstream in{item.path(), std::ios::binary};
            out.append(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
        }
    }
    return out;
}

}  // namespace

TEST_CASE("no prompt, tool argument, path, key, token or pairing code reaches the audit (62f)",
          "[secrets][leak][audit][62f]") {
    // The CLI half: a provider key through `auth add --stdin`, a chat whose
    // prompt and tool argument are distinctive, both recorded by the root's
    // recorder in this home's audit/.
    constexpr std::string_view kProviderKey = "sk-ant-api03-leak5eedAUDIT0123456789abcdefXYZ";
    constexpr std::string_view kPrompt = "leak-prompt-zebra-5512 what is in the notes";
    constexpr std::string_view kPath = "leak-path-quokka-7781.md";
    const apogee::testing::CliHome home{"backends:\n  mock:\n    type: mock\n"};
    const std::filesystem::path script = home.home() / "script.json";
    std::ofstream{script, std::ios::binary}
        << nlohmann::json::array(
               {{{"tool_calls",
                  {{{"name", "read_file"}, {"arguments", {{"path", std::string{kPath}}}}}}}},
                {{"text", "done"}}})
               .dump();
    const std::filesystem::path work = home.home() / "work";
    std::filesystem::create_directories(work);
    std::ofstream{work / std::string{kPath}, std::ios::binary} << "file-body-pangolin-3301\n";
    std::ofstream{home.config_path(), std::ios::binary}
        << "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n    model_path: "
        << script.generic_string() << "\ntools:\n  fs_root: " << work.generic_string()
        << "\npermissions:\n  read_file: allow\n";
    const auto with_stdin = [&home](std::vector<std::string> args, std::string input) {
        std::istringstream in{std::move(input)};
        std::streambuf* old = std::cin.rdbuf(in.rdbuf());
        std::string out;
        std::string err;
        const int code = home.run(args, &out, &err);
        std::cin.rdbuf(old);
        std::cin.clear();
        INFO(err);
        return code;
    };
    REQUIRE(with_stdin({"auth", "add", "anthropic", "--stdin"}, std::string{kProviderKey} + "\n") ==
            0);
    REQUIRE(with_stdin({"chat", "--tools"}, std::string{kPrompt} + "\n") == 0);
    REQUIRE(with_stdin({"config", "set-permission", "write_file", "deny"}, "") == 0);

    // The served half: an admin token, a one-byte-off bearer, a query-string
    // token, a device token and a pairing code, through the mux with the
    // recorder and the observers open as `serve`'s root opens them.
    const std::filesystem::path served_home = home.home() / "served";
    const std::filesystem::path config = served_home / "config" / "config.json";
    std::filesystem::create_directories(config.parent_path());
    std::ofstream{config, std::ios::binary} << apogee::harness::config_template();
    const std::filesystem::path dir = served_home / "audit";
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    (void)apogee::harness::set_config_edit_observer(
        [](const apogee::harness::ConfigEditEvent& event) {
            apogee::audit::record_config_edit(event.before, event.after, event.landed,
                                              event.reason);
        });
    (void)apogee::secrets::set_registry_observer([](const apogee::secrets::RegistryChange& c) {
        apogee::audit::AuditEntry entry;
        entry.target = c.names;
        entry.detail["registry"] = c.act;
        if (!c.ok) {
            entry.outcome = std::string{apogee::audit::kRefused};
            entry.reason = c.reason;
        }
        apogee::audit::record_in_scope(std::move(entry));
    });
    constexpr std::string_view kDevice =
        "apd_aud17000111122223333444455556666777788889999aaaabbbbccccddddeeee";
    constexpr std::string_view kAdmin = "leak-audit-admin-token-5eed5eed5eed5eed";
    constexpr std::string_view kCode = "731904";
    constexpr std::string_view kQuery = "query-token-wombat-2209";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    registry.begin_pairing(kCode, "pairing-secret-heron-4410", "tablet");
    (void)registry.redeem([](std::string_view) { return false; }, "tablet", "tablet",
                          "apd_never000000000000000000000000000000000000000000000000000000000");
    (void)registry.add("phone", "phone", kDevice);
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    apogee::harness::Harness harness{apogee::harness::parse_config(
        "models:\n  default: mock\nbackends:\n  mock:\n    type: mock\n    model: m\n", "<t>")};
    harness.register_provider("mock", std::make_shared<apogee::backends::MockProvider>(
                                          apogee::backends::MockProvider::Options{}));
    harness.use_default_router();
    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    apogee::httpserver::Handler handler{harness, std::move(served), nullptr};
    apogee::httpserver::ActivityTable activity;
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = config;
    admin_options.devices = &registry;
    admin_options.activity = &activity;
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    apogee::httpserver::Mux mux{handler, admin, std::string{kAdmin}};
    mux.mount_harness(gate);
    mux.mount_activity(activity);
    const auto send = [&mux, kQuery](std::string method, std::string path, std::string_view bearer,
                                     std::string body, bool query = false) {
        apogee::httpserver::HttpRequest request;
        request.method = std::move(method);
        request.path = std::move(path);
        request.remote_address = "127.0.0.1";
        request.headers["authorization"] = "Bearer " + std::string{bearer};
        if (query) {
            request.query["token"] = std::string{kQuery};
            request.query["access_token"] = std::string{kQuery};
        }
        request.body = std::move(body);
        return mux.dispatch(request);
    };
    const std::string chat = std::string{R"({"messages":[{"role":"user","content":")"} +
                             std::string{kPrompt} + R"("}]})";
    REQUIRE(send("POST", "/v1/chat/completions", kDevice, chat, true).status == 200);
    std::string almost{kAdmin};
    almost.back() = 'f';
    CHECK(send("PUT", "/v1/admin/permissions/write_file", almost, R"({"level":"allow"})").status ==
          401);
    REQUIRE(send("PUT", "/v1/admin/permissions/write_file", kAdmin, R"({"level":"allow"})", true)
                .status == 200);
    (void)apogee::secrets::set_registry_observer({});
    (void)apogee::harness::set_config_edit_observer({});
    apogee::audit::close();

    const std::string cli_bytes = every_byte(home.home() / "audit");
    const std::string served_bytes = every_byte(dir);
    // Both halves recorded something: the leak search is over real entries.
    REQUIRE(cli_bytes.find("auth add") != std::string::npos);
    REQUIRE(cli_bytes.find("anthropic") != std::string::npos);
    REQUIRE(cli_bytes.find("config set-permission") != std::string::npos);
    REQUIRE(served_bytes.find("pairing minted") != std::string::npos);
    REQUIRE(served_bytes.find("pairing refused") != std::string::npos);
    REQUIRE(served_bytes.find("POST /v1/chat/completions") != std::string::npos);
    REQUIRE(served_bytes.find("\"kind\":\"unknown\"") != std::string::npos);
    const std::string everything = cli_bytes + served_bytes;
    for (const std::string_view secret :
         {kProviderKey, kPrompt, std::string_view{"leak-prompt-zebra"}, kPath,
          std::string_view{"file-body-pangolin"}, kDevice, kAdmin, std::string_view{almost}, kCode,
          std::string_view{"pairing-secret-heron"}, kQuery}) {
        INFO(secret);
        CHECK(everything.find(secret) == std::string::npos);
        CHECK(everything.find(apogee::models::sha256_hex(secret)) == std::string::npos);
    }
}

TEST_CASE(
    "no admin or device token reaches a 62g refusal, start note, check row, mark or audit "
    "record (62g)",
    "[secrets][leak][audit][62g]") {
    constexpr std::string_view kAdmin = "leak-62g-admin-token-ocelot-5eed5eed5eed5eed";
    constexpr std::string_view kDevice =
        "apd_62a5000111122223333444455556666777788889999aaaabbbbccccddddeeee";
    const apogee::testing::CliHome home{"backends:\n  mock:\n    type: mock\n"};
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    (void)registry.add("dev", "desktop", kDevice);
    // The CLI half, recorded by the root's own recorder in this home.
    std::string said;
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "admin", "dev", "on"}, &out, &err) == 0);
    said += out + err;
    REQUIRE(home.run({"devices", "admin", "dev", "on", "--json"}, &out, &err) == 0);
    said += out + err;
    REQUIRE(home.run({"check"}, &out, &err) >= 0);
    said += out + err;
    // The served half, recorded as serve's root records it.
    const std::filesystem::path dir = home.home() / "served-audit";
    apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
    (void)apogee::secrets::set_registry_observer([](const apogee::secrets::RegistryChange& c) {
        apogee::audit::AuditEntry entry;
        entry.target = c.names;
        entry.detail["registry"] = c.act;
        apogee::audit::record_in_scope(std::move(entry));
    });

    apogee::harness::Harness harness{apogee::harness::Config{}};
    apogee::httpserver::Handler handler{harness, {}, nullptr};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = home.config_path();
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    apogee::httpserver::Mux mux{handler, admin, std::string{kAdmin}};
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    apogee::httpserver::CommandDoorOptions door_options;
    door_options.run = [](const apogee::httpserver::DoorRequest&) {
        return apogee::httpserver::DoorResult{.exit = 0};
    };
    door_options.classify = [](const std::vector<std::string>& argv) {
        return apogee::commands::remote_door(argv);
    };
    door_options.commands = apogee::commands::remote_commands_json();
    apogee::httpserver::CommandDoor door{std::move(door_options)};
    mux.mount_harness(gate);
    mux.mount_door(door);
    const auto send = [&mux](std::string path, std::string_view bearer, std::string peer,
                             std::string body) {
        apogee::httpserver::HttpRequest request;
        request.method = "POST";
        request.path = std::move(path);
        request.remote_address = std::move(peer);
        request.headers["host"] = "127.0.0.1:8080";
        request.headers["authorization"] = "Bearer " + std::string{bearer};
        request.body = std::move(body);
        return mux.dispatch(request);
    };
    const std::string asked = R"({"argv":["config","set-default","mock"]})";
    const auto remote = send("/v1/admin/backends/default", kAdmin, "192.0.2.10", "{}");
    CHECK(remote.status == 403);
    said += remote.body;
    const auto allowed = send("/v1/harness/run", kDevice, "192.0.2.10", asked);
    CHECK(allowed.status == 200);
    said += apogee::commands::render_admin_mark(registry.set_admin("dev", false), false);
    const auto refused = send("/v1/harness/run", kDevice, "192.0.2.10", asked);
    CHECK(refused.status == 403);
    said += refused.body;
    said += apogee::commands::remote_admin_note(registry.list());
    (void)apogee::secrets::set_registry_observer({});
    apogee::audit::close();

    const std::string records = every_byte(dir) + every_byte(home.home() / "audit");
    REQUIRE(records.find("admin on") != std::string::npos);
    REQUIRE(records.find("admin off") != std::string::npos);
    REQUIRE(records.find("192.0.2.10") != std::string::npos);
    REQUIRE(records.find("config set-default") != std::string::npos);
    const std::string everything = said + records;
    for (const std::string_view secret : {kAdmin, kDevice}) {
        INFO(secret);
        CHECK(everything.find(secret) == std::string::npos);
        CHECK(everything.find(apogee::models::sha256_hex(secret)) == std::string::npos);
    }
}

TEST_CASE(
    "a pairing code and its QR secret reach only the minting pair's stdout, never a pending "
    "view, list, route, rename, cancel, audit record or log (62h)",
    "[secrets][leak][audit][62h]") {
    const apogee::testing::CliHome home{"backends:\n  mock:\n    type: mock\n"};
    std::string out;
    std::string err;
    REQUIRE(home.run({"devices", "pair", "--name", "phone", "--address", "10.0.0.5",
                      "--output-format", "json"},
                     &out, &err) == 0);
    const nlohmann::json offer = nlohmann::json::parse(out);
    const std::string code = offer["code"].get<std::string>();
    const std::string secret = offer["secret"].get<std::string>();
    REQUIRE(code.size() == 11);
    REQUIRE_FALSE(secret.empty());
    std::string said = err;

    // Every CLI face that reads or changes the waiting row.
    const auto run = [&](std::vector<std::string> argv, int want) {
        std::string o;
        std::string e;
        CHECK(home.run(argv, &o, &e) == want);
        said += o + e;
    };
    run({"devices", "pending"}, 0);
    run({"devices", "pending", "--output-format", "json"}, 0);
    run({"devices", "list"}, 0);
    run({"devices", "list", "--output-format", "json"}, 0);
    run({"apps", "list", "--output-format", "json"}, 0);

    // The served twins over the same registry.
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(home.config_path())};
    (void)registry.add("desk", "desktop", "apd_62h0000111122223333444455556666777788889999aaaa");
    said += apogee::httpserver::admin_list_pairings(registry).body;
    said += apogee::httpserver::admin_list_devices(registry).body;
    apogee::httpserver::HttpRequest rename;
    rename.method = "POST";
    rename.body = R"({"name":"desk","new_name":"study"})";
    said += apogee::httpserver::admin_rename_device(registry, rename).body;
    run({"devices", "rename", "study", "office", "--output-format", "json"}, 0);
    const std::string id = registry.pairings().at(0).id;
    run({"devices", "pending", "cancel", id}, 0);
    said += apogee::httpserver::admin_cancel_pairing(registry, id).body;
    run({"devices", "pending", "cancel", "--all", "--output-format", "json"}, 0);

    const std::string stored = every_byte(home.home());
    REQUIRE(stored.find("pairing cancelled") != std::string::npos);
    REQUIRE(stored.find("renamed") != std::string::npos);
    for (const std::string& planted : {code, secret}) {
        INFO(planted);
        CHECK(said.find(planted) == std::string::npos);
        CHECK(stored.find(planted) == std::string::npos);
    }
    CHECK(said.find(apogee::secrets::pairing_verifier(code)) == std::string::npos);
}

/// People on one server (63a): a member's view names their devices and apps
/// by name, never a token or its hash -- the listings, the admin routes, the
/// device's own view, the doctor's rows and the registry file itself.
TEST_CASE("no person view, people route, check row or people.json carries a token or a hash",
          "[secrets][leak][people][63a]") {
    const World world;
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(world.config_path)};
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(world.config_path)};
    const apogee::secrets::Person bob =
        people.add("bob", "family", apogee::secrets::AppScope{.backends = {"cfg"}}, true);
    const std::string token = apogee::httpserver::mint_device_token();
    (void)registry.add("Bob's phone", "phone", token, bob.id);
    const std::string app_token = apogee::httpserver::mint_app_token();
    (void)registry.add_app("helper", "Bob's phone", apogee::secrets::AppScope{.backends = {"cfg"}},
                           app_token, bob.id);

    const auto clean = [&](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        for (const std::string& secret : {token, app_token}) {
            CHECK(text.find(secret) == std::string::npos);
            CHECK(text.find(secret.substr(4, 16)) == std::string::npos);
            CHECK(text.find(apogee::models::sha256_hex(secret)) == std::string::npos);
        }
    };

    const apogee::httpserver::PeopleContext context =
        apogee::httpserver::people_context(world.config, {}, {});
    const apogee::httpserver::HttpResponse listed =
        apogee::httpserver::admin_list_people(people, registry, context);
    CHECK(listed.body.find("Bob's phone") != std::string::npos);
    clean("GET /v1/admin/people", listed.body);
    clean("people list", apogee::commands::render_people(nlohmann::json::parse(listed.body)));
    clean("devices list --json", apogee::operations::devices_document(registry, &people).dump());
    clean("apps list --json", apogee::operations::apps_document(registry, &people).dump());
    clean("GET /v1/harness/device",
          apogee::httpserver::DeviceGate::own_view(
              *apogee::httpserver::bind_person(*registry.authenticate(token), &people))
              .body);
    apogee::commands::CheckInputs inputs;
    inputs.home = world.home.path();
    inputs.config_path = world.config_path;
    inputs.config = world.config;
    const apogee::commands::CheckReport report = apogee::commands::run_checks(inputs);
    for (const apogee::commands::CheckRow& row : report.rows) {
        clean("check row " + row.name, row.name + row.detail + row.remedy);
    }
    std::ifstream in{people.path()};
    std::ostringstream stored;
    stored << in.rdbuf();
    clean("people.json", stored.str());
    CHECK(stored.str().find(bob.id) != std::string::npos);
}

/// Sessions and tasks carry their person (63b): a member's chat and task
/// goal, planted with one distinctive string, reach none of the owner's
/// listings, the metadata views, the admin routes, the doctor's rows, the
/// operational log or the bus -- the owner sees that they exist, never what
/// they say.
TEST_CASE(
    "a member's chat and task reach no owner listing, metadata view, admin route, check "
    "row, log or event",
    "[leak][people][63b]") {
    constexpr std::string_view kMine = "MEMBERPROBE-63b-5c1e";
    const apogee::testing::CliHome home{
        "models:\n  default: mock\nbackends:\n  mock:\n    type: "
        "mock\nmemory:\n  recall: false\n"};
    std::filesystem::create_directories(home.home() / "logs");
    std::string out;
    std::string err;
    REQUIRE(home.run({"people", "add", "Alice"}, &out, &err) == 0);
    const apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const apogee::secrets::Person alice = *people.by_name("Alice");

    const std::string chat = "20261206-110000-a11c";
    const std::string probe{kMine};
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home().string()};
        REQUIRE(apogee::harness::seed_person(alice.id).ok());
        apogee::logger::Session session;
        session.chat_id = chat;
        session.backend = "mock";
        session.person = alice.id;
        session.title = probe + "-title";
        session.custom_name = probe + "-name";
        session.turns = 1;
        session.messages = {apogee::harness::ChatMessage::user(probe + " my diary"),
                            apogee::harness::ChatMessage::assistant(probe + " noted")};
        REQUIRE(apogee::logger::save(session) == apogee::logger::Saved::Written);
        apogee::tasks::Task task;
        task.id = "task-20261206-110000";
        task.goal = probe + " goal";
        task.session_id = chat;
        task.policy.started_by = alice.id;
        task.created_at = task.updated_at = "2026-12-06T11:00:00Z";
        REQUIRE(apogee::tasks::save_task(apogee::harness::tasks_dir_of(alice.id), task).empty());
    }
    // Where it belongs -- else the sweep proves nothing.
    REQUIRE(every_byte(home.home() / "people" / alice.id).find(probe) != std::string::npos);

    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } const restore;

    const auto clean = [&probe](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(probe) == std::string::npos);
    };
    const auto cli = [&](std::vector<std::string> argv) {
        std::string o;
        std::string e;
        const int code = home.run(argv, &o, &e);
        std::string joined;
        for (const std::string& word : argv) {
            joined += word + " ";
        }
        INFO(joined << e);
        CHECK(code == 0);
        clean(joined + "(stdout)", o);
        clean(joined + "(stderr)", e);
        return o;
    };
    CHECK(cli({"chats", "list", "--person", "all"}).find(chat) != std::string::npos);
    cli({"chats", "list", "--person", "alice", "--output-format", "json"});
    cli({"chats", "list"});
    cli({"chats", "list", "--output-format", "json"});
    CHECK(cli({"task", "list", "--person", "all"}).find("task-20261206-110000") !=
          std::string::npos);
    cli({"task", "list", "--person", "alice", "--output-format", "json"});
    cli({"task", "list", "--output-format", "json"});
    cli({"people", "list", "--output-format", "json"});
    cli({"people", "list"});
    {
        std::string o;
        std::string e;
        (void)home.run({"check"}, &o, &e);  // the doctor may warn; it never quotes
        clean("check", o + e);
        (void)home.run({"check", "--output-format", "json"}, &o, &e);
        clean("check --output-format json", o + e);
    }
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home().string()};
        apogee::httpserver::HttpRequest request;
        request.method = "GET";
        request.path = "/v1/admin/tasks";
        const std::string listed = apogee::httpserver::admin_list_tasks(request, &people).body;
        CHECK(listed.find("task-20261206-110000") != std::string::npos);
        clean("GET /v1/admin/tasks", listed);
        clean("GET /v1/admin/tasks/{id}",
              apogee::httpserver::admin_get_task("task-20261206-110000", &people).body);
    }
    clean("event bus", drain(subscription));
    clean("operational log", logs_under(home.home() / "logs"));
    // Nothing of hers outside her folder.
    for (const auto& entry : std::filesystem::directory_iterator{home.home()}) {
        if (entry.path().filename() == "people") {
            continue;
        }
        std::string bytes = every_byte(entry.path());
        if (entry.is_regular_file()) {
            std::ifstream in{entry.path(), std::ios::binary};
            bytes.append(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
        }
        clean("stored " + entry.path().filename().string(), bytes);
    }
}

/// Notes, records and collections per person (63f): a member's note, own
/// record and own collection, planted with one distinctive string, reach
/// none of the owner's listings, the people view, the doctor's rows, the
/// operational log or the bus -- the owner sees counts and a size, never a
/// note's text, a record's fields or a collection's chunks.
TEST_CASE(
    "a member's note, record and own collection reach no owner listing, check row, log or event",
    "[leak][people][63f]") {
    constexpr std::string_view kMine = "MEMBERPROBE-63f-9d2a";
    const apogee::testing::CliHome home{
        "models:\n  default: mock\nbackends:\n  mock:\n    type: "
        "mock\nmemory:\n  recall: false\n"};
    std::filesystem::create_directories(home.home() / "logs");
    std::string out;
    std::string err;
    REQUIRE(home.run({"people", "add", "Alice"}, &out, &err) == 0);
    const apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(home.config_path())};
    const apogee::secrets::Person alice = *people.by_name("Alice");
    const std::string probe{kMine};
    {
        const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.home().string()};
        REQUIRE(apogee::harness::seed_person(alice.id).ok());
        std::ofstream{apogee::harness::notes_dir_of(alice.id) / (probe + ".txt")} << probe
                                                                                  << " my note";
        apogee::knowledge::Store records{
            apogee::harness::embeddings_dir_of(alice.id) / "knowledge.db",
            apogee::harness::person_home(alice.id) / "knowledge" / "raw"};
        apogee::knowledge::Record record;
        record.id = "kr-20261206T120000Z-a11ce0";
        record.intent = probe + " why";
        record.decision = probe + " what";
        record.timestamp = "2026-12-06T12:00:00Z";
        records.put(record, {}, probe + " the raw conversation");
        apogee::embedstore::Store own{apogee::harness::embeddings_dir_of(alice.id) /
                                      (probe + ".db")};
        own.replace_source(probe + ".md", {probe + " a chunk"});
    }
    REQUIRE(every_byte(home.home() / "people" / alice.id).find(probe) != std::string::npos);

    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } const restore;

    const auto clean = [&probe](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(probe) == std::string::npos);
    };
    const auto cli = [&](std::vector<std::string> argv) {
        std::string o;
        std::string e;
        (void)home.run(argv, &o, &e);  // a read of nothing may fail; it never quotes
        std::string joined;
        for (const std::string& word : argv) {
            joined += word + " ";
        }
        clean(joined + "(stdout)", o);
        clean(joined + "(stderr)", e);
        return o;
    };
    // The owner sees that she keeps something.
    const nlohmann::json listed =
        nlohmann::json::parse(cli({"people", "list", "--output-format", "json"}));
    CHECK(listed["data"][1]["kept"]["notes"] == 1);
    CHECK(listed["data"][1]["kept"]["collections"] == 2);
    cli({"people", "list"});
    cli({"embed", "list"});
    cli({"embed", "list", "--output-format", "json"});
    cli({"knowledge", "list"});
    cli({"knowledge", "list", "--output-format", "json"});
    cli({"knowledge", "info", "kr-20261206T120000Z-a11ce0"});
    cli({"knowledge", "query", "why"});
    cli({"graph", "list"});
    cli({"chats", "list", "--person", "all"});
    cli({"check"});
    cli({"check", "--output-format", "json"});
    clean("event bus", drain(subscription));
    clean("operational log", logs_under(home.home() / "logs"));
    // Nothing of hers outside her folder.
    for (const auto& entry : std::filesystem::directory_iterator{home.home()}) {
        if (entry.path().filename() == "people") {
            continue;
        }
        std::string bytes = every_byte(entry.path());
        if (entry.is_regular_file()) {
            std::ifstream in{entry.path(), std::ios::binary};
            bytes.append(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
        }
        clean("stored " + entry.path().filename().string(), bytes);
    }
}

TEST_CASE("a key reaches no allowance, refusal, usage ledger or usage document (63c)",
          "[secrets][leak][63c]") {
    // The household cloud key is whichever key each granted entry resolves:
    // granted, metered, refused and read back, it is never written or said.
    const World world;
    REQUIRE(
        apogee::secrets::resolve_api_key(world.config.backends.at("cfg"), &world.store, world.env)
            .key == kKey);
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(world.config_path)};
    const apogee::secrets::Person bob =
        people.add("bob", "family", apogee::secrets::AppScope{}, /*keeps=*/true);
    const apogee::secrets::Allowance grant{
        .cloud = {"cfg", "stored"},
        .limit = apogee::secrets::AllowanceLimit{.unit = "tokens", .amount = 10, .period = "day"},
        .files_root = {}};
    REQUIRE(people.set_allowance("bob", grant).outcome == apogee::secrets::PeopleOutcome::Done);
    expect_clean("allowance words",
                 apogee::scope::describe_allowance("bob", {}, grant, "/srv/bob", "/srv/n", "USD"));

    auto shared = std::make_shared<apogee::scope::MeterShared>();
    shared->ledger = std::make_shared<apogee::usage::Ledger>(apogee::harness::usage_dir());
    apogee::scope::PersonMeter meter{shared,
                                     apogee::scope::MeterCaller{.person = bob.id,
                                                                .person_name = "bob",
                                                                .credential = "bobphone",
                                                                .credential_kind = "device",
                                                                .allowance = grant,
                                                                .local_backends = {}},
                                     apogee::scope::prices_of(world.config)};
    apogee::harness::ChatRequest request;
    REQUIRE_FALSE(meter.admit("cfg", true, &request).has_value());
    apogee::harness::Usage spent;
    spent.prompt_tokens = 20;
    meter.record("cfg", true, spent, false);
    const auto refused = meter.admit("cfg", true, &request);
    REQUIRE(refused.has_value());
    expect_clean("allowance refusal", refused->message + refused->resets_on);
    const auto outside = meter.admit("ambient", true, &request);
    REQUIRE(outside.has_value());
    expect_clean("no-grant refusal", outside->message);

    std::string error;
    const nlohmann::json document = apogee::operations::usage_document(
        *shared->ledger, people, apogee::operations::UsageQuery{}, "USD", error);
    REQUIRE(error.empty());
    expect_clean("usage --output-format json", document.dump());
    expect_clean("usage", apogee::operations::render_usage(document, "credential"));
    expect_clean("people list --output-format json",
                 apogee::operations::person_json(*people.by_id(bob.id), {}).dump());
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator{apogee::harness::usage_dir()}) {
        if (entry.is_regular_file()) {
            std::ifstream in{entry.path()};
            expect_clean("ledger " + entry.path().filename().string(),
                         std::string{std::istreambuf_iterator<char>{in}, {}});
        }
    }
    std::ifstream people_file{people.path()};
    expect_clean("people.json", std::string{std::istreambuf_iterator<char>{people_file}, {}});
}

TEST_CASE("a member's website grant reaches no owner's listing, audit, event or log (63d)",
          "[people][leak][63d]") {
    constexpr std::string_view kSiteProbe = "sitepro-63d-9c2e.example.com";
    apogee::testing::CliHome home{
        "backends:\n  m:\n    type: mock\nmodels:\n  default: m\nmemory:\n  recall: false\n"};
    std::filesystem::create_directories(home.home() / "logs");
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    std::string added;
    REQUIRE(home.run({"people", "add", "Alice"}, &added) == 0);
    const apogee::secrets::Person alice =
        *apogee::secrets::PeopleRegistry{apogee::secrets::people_path(home.config_path())}.by_name(
            "Alice");
    const std::filesystem::path file = apogee::secrets::grants_path(home.config_path(), alice.id);
    {
        apogee::secrets::GrantsStore store{file};
        (void)store.add_tool("write_file");
        (void)store.add_host(kSiteProbe);
    }
    // Where it belongs -- else the sweep proves nothing.
    {
        std::ifstream in{file};
        CHECK(std::string{std::istreambuf_iterator<char>{in}, {}}.find(kSiteProbe) !=
              std::string::npos);
    }
    const auto clean = [&kSiteProbe](const std::string& surface, const std::string& text) {
        INFO(surface << ":\n" << text);
        CHECK(text.find(kSiteProbe) == std::string::npos);
    };
    for (const std::vector<std::string>& line :
         {std::vector<std::string>{"people", "grants", "Alice"},
          std::vector<std::string>{"people", "grants", "Alice", "--json"},
          std::vector<std::string>{"people", "list", "--output-format", "json"},
          std::vector<std::string>{"people", "grants", "Alice", "--forget", "write_file"},
          std::vector<std::string>{"people", "grants", "Alice", "--forget-all"},
          std::vector<std::string>{"audit", "list", "--output-format", "json"}}) {
        std::string out;
        std::string err;
        const int code = home.run(line, &out, &err);
        std::string said;
        for (const std::string& word : line) {
            said += word + " ";
        }
        INFO(said << out << err);
        CHECK(code == 0);
        clean(said + "(stdout)", out);
        clean(said + "(stderr)", err);
    }
    CHECK_FALSE(std::filesystem::exists(file));
    clean("event bus", drain(subscription));
    clean("operational log", logs_under(home.home() / "logs"));
}

TEST_CASE("a key in every rung and in a tool result reaches no staged file, dataset, output or log",
          "[secrets][leak][datasets][61a]") {
    // 61a: the person's own sessions exported as training data. The key the
    // config, the store and the environment hold -- and the admin token --
    // is placed in a call's arguments and its result; the export, the
    // review, the accept and `create --from sessions` carry it nowhere.
    using apogee::harness::ChatMessage;
    const World world;
    constexpr std::string_view kAdminProbe = "ADMINPROBE-0c4f2a9e71b3d58e";
    std::ofstream{apogee::httpserver::admin_token_path(world.config_path)} << kAdminProbe << "\n";
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    apogee::logger::Session session;
    session.chat_id = apogee::logger::new_chat_id();
    session.backend = "cfg";
    session.started_at = "2026-12-01T10:00:00Z";
    ChatMessage calling = ChatMessage::assistant("");
    calling.tool_calls.push_back(apogee::harness::ToolCall{
        "c1", "read_file",
        nlohmann::json{{"path", "notes.txt"}, {"note", std::string{kKey}}}.dump()});
    session.messages = {
        ChatMessage::user("my key is " + std::string{kKey} + " and the token " +
                          std::string{kAdminProbe}),
        calling,
        ChatMessage::from_tool_result(apogee::harness::ToolResult{
            "c1", "read_file", "found " + std::string{kKey} + " in the file", false}),
        ChatMessage::assistant("The key " + std::string{kKey} + " is there.")};
    session.record.definitions["h"] =
        R"({"name":"read_file","description":"r","input_schema":{"type":"object"},"permission":"read","runs":"harness"})";
    session.record.steps.emplace_back().message = 1;
    session.record.steps.back().offered = {"h"};
    session.record.steps.back().calls["c1"] = apogee::logger::RecordedCall{"ungated", false};
    session.record.steps.emplace_back().message = 3;
    session.record.steps.back().offered = {"h"};
    apogee::logger::save(session);

    std::string said;
    const auto run = [&world, &said](std::vector<std::string> args) {
        std::ostringstream out;
        std::ostringstream err;
        std::istringstream in{std::string{}};
        std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(in.rdbuf());
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        args.insert(args.begin(), {"--config", world.config_path.string()});
        std::vector<const char*> argv{"apogee"};
        for (const std::string& arg : args) {
            argv.push_back(arg.c_str());
        }
        const int code = root.run(static_cast<int>(argv.size()), argv.data());
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        said += out.str() + err.str();
        return code;
    };
    REQUIRE(run({"datasets", "export", "probe", "--chat", session.chat_id}) == 0);
    const std::filesystem::path staged = world.home.path() / "training" / "staged" / "probe";
    for (const auto& entry : std::filesystem::directory_iterator{staged}) {
        std::ifstream in{entry.path()};
        const std::string text{std::istreambuf_iterator<char>{in}, {}};
        expect_clean("staged " + entry.path().filename().string(), text);
        CHECK(text.find(kAdminProbe) == std::string::npos);
    }
    REQUIRE(run({"datasets", "review", "probe"}) == 0);
    REQUIRE(run({"datasets", "review", "probe", "--show", "1"}) == 0);
    REQUIRE(run({"datasets", "review", "probe", "--accept"}) == 0);
    REQUIRE(run({"datasets", "create", "mined", "--from", "sessions"}) == 0);
    const std::filesystem::path datasets = world.home.path() / "training" / "datasets";
    for (const auto& entry : std::filesystem::directory_iterator{datasets}) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::ifstream in{entry.path()};
        const std::string text{std::istreambuf_iterator<char>{in}, {}};
        expect_clean("dataset " + entry.path().filename().string(), text);
        CHECK(text.find(kAdminProbe) == std::string::npos);
    }
    expect_clean("datasets output", said);
    CHECK(said.find(kAdminProbe) == std::string::npos);
    expect_clean("operational log", logs_under(world.home.path() / "logs"));

    // The environment's rung alone, through the export core: a finder built
    // from nothing but the environment still finds it.
    const apogee::secrets::SecretFinder env_only =
        apogee::secrets::known_secrets(apogee::harness::Config{}, nullptr, world.env);
    REQUIRE(env_only.size() == 1);
    const std::vector<ChatMessage> messages = session.messages;
    apogee::training::SessionView view;
    view.chat_id = "env";
    view.messages = &messages;
    apogee::training::ExportSelection all;
    all.all = true;
    const apogee::training::ExportResult result = apogee::training::export_sessions(
        {view}, all, apogee::training::ExportShape::Both,
        [&env_only](std::string_view text) {
            std::vector<std::pair<std::size_t, std::size_t>> spans;
            for (const apogee::secrets::SecretSpan& span : env_only.find(text)) {
                spans.emplace_back(span.at, span.length);
            }
            return spans;
        },
        {});
    CHECK(result.scrub.secret >= 1);
    for (const std::string& line : result.steps) {
        expect_clean("env-only export", line);
    }
}

TEST_CASE(
    "a held-out session's text and a key reach no run manifest, regime output, log or admin read "
    "(61b)",
    "[secrets][leak][datasets][61b]") {
    // 61b: the held-out part of the person's own sessions is scored and
    // reported by reference -- session, turn, step -- never by its text; the
    // suite file of their own (0600) is the one place it lives.
    const World world;
    {
        std::ofstream config{world.config_path, std::ios::app};
        config << "training:\n  trainer: mock\n";
    }
    apogee::logger::set_enabled(true);

    struct Restore {
        Restore() = default;

        ~Restore() {
            apogee::logger::set_enabled(false);
        }

        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;

    REQUIRE(apogee::harness::seed_data_directory(world.home.path()).ok());  // the guards' kits
    constexpr std::string_view kPlanted = "HELDOUTPROBE-7d1e93c0a5b2";
    const std::filesystem::path training = world.home.path() / "training";
    const std::filesystem::path student =
        world.home.path() / "models" / "tiny" / "safetensors" / "aaaaaaaaaaaa";
    std::filesystem::create_directories(student);
    std::filesystem::create_directories(training / "datasets");
    std::ofstream{student / "config.json"}
        << R"({"architectures": ["LlamaForCausalLM"], "model_type": "llama"})";
    std::ofstream{student / "model.safetensors"} << "w";
    {
        const nlohmann::json tool = {{"type", "function"},
                                     {"function",
                                      {{"name", "read_file"},
                                       {"description", "r"},
                                       {"parameters",
                                        {{"type", "object"},
                                         {"properties", {{"path", {{"type", "string"}}}}},
                                         {"required", {"path"}}}}}}};
        std::ofstream out{training / "datasets" / "mine.jsonl"};
        for (int i = 0; i < 300; ++i) {
            const std::string text =
                std::string{kPlanted} + " " + std::string{kKey} + " " + std::to_string(i);
            out << nlohmann::json{{"messages",
                                   {{{"role", "user"}, {"content", text}},
                                    {{"role", "assistant"},
                                     {"content", ""},
                                     {"tool_calls",
                                      {{{"id", "c1"},
                                        {"type", "function"},
                                        {"function",
                                         {{"name", "read_file"},
                                          {"arguments", {{"path", text}}}}}}}}}}},
                                  {"tools", {tool}},
                                  {"apogee",
                                   {{"chat", "chat-" + std::to_string(i)},
                                    {"turn", 1},
                                    {"step", 1},
                                    {"permission_mode", "ask"},
                                    {"ask_offered", false},
                                    {"runs", nlohmann::json::array()}}}}
                       .dump()
                << "\n";
        }
    }

    std::string said;
    const auto run = [&world, &said](std::vector<std::string> args) {
        std::ostringstream out;
        std::ostringstream err;
        std::istringstream in{std::string{}};
        std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
        std::streambuf* old_in = std::cin.rdbuf(in.rdbuf());
        apogee::commands::RootCommand root{apogee::commands::default_registry()};
        args.insert(args.begin(), {"--config", world.config_path.string()});
        std::vector<const char*> argv{"apogee"};
        for (const std::string& arg : args) {
            argv.push_back(arg.c_str());
        }
        const int code = root.run(static_cast<int>(argv.size()), argv.data());
        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);
        std::cin.rdbuf(old_in);
        said += out.str() + err.str();
        return code;
    };
    REQUIRE(run({"datasets", "holdout", "mine"}) == 0);
    const int regime =
        run({"train", "regime", "run", "apogee", "--student", "tiny", "--no-promote"});
    INFO(said);
    REQUIRE(regime == 0);
    std::string run_id;
    for (const std::string_view dir : {"runs", "pipelines", "regime"}) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator{training / dir}) {
            if (!entry.is_regular_file()) {
                continue;
            }
            if (entry.path().filename() == "manifest.json" && dir == "runs") {
                run_id = entry.path().parent_path().filename().string();
            }
            std::ifstream in{entry.path()};
            const std::string text{std::istreambuf_iterator<char>{in}, {}};
            INFO(entry.path());
            CHECK(text.find(kPlanted) == std::string::npos);
            expect_clean(std::string{dir} + " " + entry.path().filename().string(), text);
        }
    }
    CHECK(said.find(kPlanted) == std::string::npos);
    expect_clean("holdout and regime output", said);
    const std::string logs = logs_under(world.home.path() / "logs");
    CHECK(logs.find(kPlanted) == std::string::npos);
    expect_clean("operational log", logs);
    REQUIRE_FALSE(run_id.empty());
    const apogee::httpserver::HttpResponse read = apogee::httpserver::admin_get_training_run(
        apogee::httpserver::AdminConfigContext{.config_path = world.config_path,
                                               .startup = &world.config},
        run_id);
    CHECK(read.status == 200);
    CHECK(read.body.find("\"protocol\"") != std::string::npos);
    CHECK(read.body.find(kPlanted) == std::string::npos);
    expect_clean("admin training run", read.body);
}
