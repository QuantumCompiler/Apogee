#include "httpserver/device_auth.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>

#include "backends/mock.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/machine_sessions.h"
#include "httpserver/mux.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The harness plane's gate (59a), as a matrix over `HttpRequest`s with no
/// socket: `401` on every harness path before routing, a device token
/// header-only and exact, a revoked token shut out at its next request, and
/// the admin token no device's.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::httpserver::DeviceGate;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
)";
constexpr std::string_view kAdminToken = "admin-token-0123456789";

struct Fixture {
    apogee::testing::TempDir home{"device-gate-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    DeviceGate gate{registry, "sha256//pin"};
    std::shared_ptr<MockProvider> provider;
    std::unique_ptr<apogee::harness::Harness> harness;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;
    std::string token = apogee::httpserver::mint_device_token();

    Fixture() {
        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = {MockTurn{"mock response", {}, apogee::harness::FinishReason::Stop, {}}};
        provider = std::make_shared<MockProvider>(std::move(options));
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(kConfig, "<test>"));
        harness->register_provider("mock", provider);
        harness->use_default_router();
        apogee::httpserver::HandlerOptions served;
        served.served = {"mock"};
        served.default_backend = "mock";
        handler =
            std::make_unique<apogee::httpserver::Handler>(*harness, std::move(served), nullptr);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config;
        admin_options.devices = &registry;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        mux = std::make_unique<Mux>(*handler, *admin, std::string{kAdminToken});
        mux->mount_harness(gate);
        (void)registry.add("phone", "phone", token);
    }
};

HttpRequest request(std::string method, std::string path, std::string bearer = {}) {
    HttpRequest out;
    out.method = std::move(method);
    out.path = std::move(path);
    out.remote_address = "127.0.0.1";
    out.headers["host"] = "127.0.0.1:8080";
    if (!bearer.empty()) {
        out.headers["authorization"] = "Bearer " + bearer;
    }
    return out;
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

}  // namespace

TEST_CASE("the calling device gets its own view, and nothing without its token",
          "[httpserver][devices][gate]") {
    Fixture fixture;
    const HttpResponse own =
        fixture.mux->dispatch(request("GET", "/v1/harness/device", fixture.token));
    REQUIRE(own.status == 200);
    const nlohmann::json body = parsed(own);
    CHECK(body["object"] == "device");
    CHECK(body["name"] == "phone");
    CHECK(body["kind"] == "phone");
    CHECK_FALSE(body.contains("token"));
    CHECK(own.body.find(fixture.token) == std::string::npos);
}

TEST_CASE("every harness path is 401 before routing without a device",
          "[httpserver][devices][gate]") {
    Fixture fixture;
    for (const auto& [method, path] :
         {std::pair{"GET", "/v1/harness/device"}, std::pair{"GET", "/v1/harness"},
          std::pair{"GET", "/v1/harness/"}, std::pair{"POST", "/v1/harness/device"},
          std::pair{"GET", "/v1/harness/does-not-exist"},
          std::pair{"DELETE", "/v1/harness/sessions/abc"}}) {
        CAPTURE(method, path);
        const HttpResponse response = fixture.mux->dispatch(request(method, path));
        CHECK(response.status == 401);
        CHECK(parsed(response)["error"]["type"] == "authentication_error");
        CHECK(response.headers.at("WWW-Authenticate").find("apogee-harness") != std::string::npos);
    }
    // With a device, a missing route is an ordinary 404 and a wrong method 405.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/nope", fixture.token)).status == 404);
    CHECK(fixture.mux->dispatch(request("POST", "/v1/harness/device", fixture.token)).status ==
          405);
}

TEST_CASE("a one-byte-off, query-string, revoked or admin token opens nothing",
          "[httpserver][devices][gate]") {
    Fixture fixture;
    std::string almost = fixture.token;
    almost.back() = almost.back() == '0' ? '1' : '0';
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/device", almost)).status == 401);

    // The right token in the query string is refused: a query lands in logs.
    HttpRequest query = request("GET", "/v1/harness/device");
    query.query["token"] = fixture.token;
    query.query["access_token"] = fixture.token;
    CHECK(fixture.mux->dispatch(query).status == 401);

    // The admin token is the control plane's, never a device's.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/device", std::string{kAdminToken}))
              .status == 401);
    // And a device token opens no admin route.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/admin/backends", fixture.token)).status == 401);

    // Revoked, its next request is refused.
    REQUIRE(fixture.mux->dispatch(request("GET", "/v1/harness/device", fixture.token)).status ==
            200);
    REQUIRE(fixture.registry.revoke("phone"));
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/device", fixture.token)).status == 401);
}

TEST_CASE("a mux without the harness plane says so, and the inference plane is untouched",
          "[httpserver][devices][gate]") {
    Fixture fixture;
    const Mux bare{*fixture.handler};
    const HttpResponse response =
        bare.dispatch(request("GET", "/v1/harness/device", fixture.token));
    CHECK(response.status == 404);
    CHECK(parsed(response)["error"]["message"] ==
          "the harness plane is not mounted on this server");
    CHECK(bare.dispatch(request("POST", "/v1/pair")).status == 404);
    // The inference plane answers a stock client with no header at all.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models")).status == 200);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models")).body ==
          bare.dispatch(request("GET", "/v1/models")).body);
}

TEST_CASE("serve --devices-only puts the inference plane behind the same gate",
          "[httpserver][devices][gate]") {
    Fixture fixture;
    fixture.mux->set_devices_only(true);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models")).status == 401);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", fixture.token)).status == 200);
    CHECK(fixture.mux->dispatch(request("GET", "/health")).status == 401);
    // The admin plane keeps its own bearer, and the exchange stays open.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/admin/devices", std::string{kAdminToken}))
              .status == 200);
    CHECK(fixture.mux->dispatch(request("POST", "/v1/pair")).status == 400);
}

TEST_CASE("the route table names the harness rows", "[httpserver][devices][gate]") {
    bool device = false;
    bool pair = false;
    for (const apogee::httpserver::RouteSpec& route : Mux::routes()) {
        if (route.pattern == "/v1/harness/device") {
            device = route.harness && route.method == "GET";
        }
        if (route.pattern == "/v1/pair") {
            pair = !route.harness && route.method == "POST";
        }
    }
    CHECK(device);
    CHECK(pair);
}

TEST_CASE("the machine routes sit on the harness plane, gated before routing and the upgrade",
          "[httpserver][devices][gate][machine_network][59b]") {
    Fixture fixture;
    apogee::httpserver::MachineSessionsOptions options;
    options.workspaces = {fixture.home.path()};
    options.start_child = [](const apogee::platform::ChildCommand&, std::string& error) {
        error = "no child in this test";
        return std::unique_ptr<apogee::platform::ChildProcess>{};
    };
    apogee::httpserver::MachineSessions sessions{std::move(options)};

    HttpRequest upgrade = request("GET", "/v1/harness/machine");
    upgrade.headers["upgrade"] = "websocket";
    upgrade.headers["connection"] = "Upgrade";

    // Not mounted yet: the plane says so, before and after a device.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/machine/sessions", fixture.token))
              .status == 404);
    std::optional<HttpResponse> refused = fixture.mux->upgrade_refusal(upgrade);
    REQUIRE(refused);
    CHECK(refused->status == 401);

    fixture.mux->mount_machine(sessions);
    // Unpaired: 401 for the listing and the upgrade alike -- no upgrade.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/machine/sessions")).status == 401);
    refused = fixture.mux->upgrade_refusal(upgrade);
    REQUIRE(refused);
    CHECK(refused->status == 401);
    CHECK(refused->headers.at("WWW-Authenticate").find("apogee-harness") != std::string::npos);
    upgrade.headers["authorization"] = "Bearer " + fixture.token + "x";
    CHECK(fixture.mux->upgrade_refusal(upgrade)->status == 401);
    // A page's forged upgrade is the request gate's 403, as any request is.
    HttpRequest forged = upgrade;
    forged.headers["origin"] = "https://evil.example";
    CHECK(fixture.mux->upgrade_refusal(forged)->status == 403);

    // Paired: the upgrade may go on, and the listing answers.
    upgrade.headers["authorization"] = "Bearer " + fixture.token;
    CHECK_FALSE(fixture.mux->upgrade_refusal(upgrade).has_value());
    const HttpResponse listing =
        fixture.mux->dispatch(request("GET", "/v1/harness/machine/sessions", fixture.token));
    REQUIRE(listing.status == 200);
    CHECK(parsed(listing)["sessions"].empty());
    CHECK(listing.body.find(fixture.token) == std::string::npos);
    // The route without an upgrade is no WebSocket: 426, saying so.
    const HttpResponse plain =
        fixture.mux->dispatch(request("GET", "/v1/harness/machine", fixture.token));
    CHECK(plain.status == 426);
    CHECK(plain.headers.at("Upgrade") == "websocket");
    // An upgrade to any other path is no machine session.
    HttpRequest elsewhere = upgrade;
    elsewhere.path = "/v1/harness/device";
    CHECK(fixture.mux->upgrade_refusal(elsewhere)->status == 404);
    // Never listed on the public plane.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/sessions")).body.find("machine") ==
          std::string::npos);

    bool machine = false;
    bool listed = false;
    for (const apogee::httpserver::RouteSpec& route : Mux::routes()) {
        machine = machine || (route.pattern == "/v1/harness/machine" && route.harness);
        listed = listed || (route.pattern == "/v1/harness/machine/sessions" && route.harness);
    }
    CHECK(machine);
    CHECK(listed);
}
