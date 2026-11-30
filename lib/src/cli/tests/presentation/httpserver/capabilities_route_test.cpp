#include "httpserver/capabilities_route.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "embedstore/store.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/command_door.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "machine/protocol.h"
#include "operations/collections.h"
#include "secrets/devices.h"
#include "support/env_guard.h"
#include "support/schema_subset.h"

/// `GET /v1/harness/capabilities` (59g) through the listener-free mux: the
/// device gate before routing, an app's document narrowed to its scope at
/// each request, and the OpenAI door's model list held to the same backends.
namespace {

using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::backends::MockProvider;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;
using apogee::secrets::AppScope;

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
  mock2:
    type: mock
    model: mock-2
embeddings:
  resumes: {}
)";
constexpr std::string_view kApp =
    "apa_aaaa0000000000000000000000000000000000000000000000000000000000aa";
constexpr std::string_view kPhone =
    "apd_cccc0000000000000000000000000000000000000000000000000000000000cc";

struct Fixture {
    apogee::testing::TempDir home{"capabilities-route-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.json";
    apogee::harness::Config config = apogee::harness::parse_config(kConfig, "<test>");
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config_path)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    std::unique_ptr<apogee::harness::Harness> harness;
    ToolRegistry tools;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<apogee::httpserver::CommandDoor> door;
    std::unique_ptr<apogee::httpserver::CapabilityRoute> route;
    std::unique_ptr<Mux> mux;

    Fixture() {
        harness = std::make_unique<apogee::harness::Harness>(config);
        for (const char* name : {"mock", "mock2"}) {
            MockProvider::Options options;
            options.backend_name = name;
            harness->register_provider(name, std::make_shared<MockProvider>(std::move(options)));
        }
        harness->use_default_router();
        Tool read;
        read.name = "read_file";
        read.description = "Reads a file";
        read.parameters_schema = R"({"type":"object","properties":{"path":{"type":"string"}}})";
        read.run = [](std::string_view) { return ToolOutcome{"contents", false}; };
        tools.add(read);
        Tool write;
        write.name = "write_file";
        write.writes = true;
        write.run = [](std::string_view) { return ToolOutcome{"written", false}; };
        tools.add(write);
        for (const char* name : {"resumes", "letters"}) {
            apogee::embedstore::Store store{apogee::commands::collection_path(name)};
            store.replace_source("a.md", {"one"});
        }

        apogee::httpserver::HandlerOptions options;
        options.served = {"mock", "mock2"};
        options.default_backend = "mock";
        handler = std::make_unique<apogee::httpserver::Handler>(*harness, options, &tools);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config_path;
        admin_options.devices = &registry;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        apogee::httpserver::CommandDoorOptions door_options;
        door_options.commands = nlohmann::json::parse(R"([
            {"words": "models list", "door": "command"},
            {"words": "embed list", "door": "command"},
            {"words": "chat", "door": "session", "reason": "/v1/harness/machine"},
            {"words": "serve", "door": "refused", "reason": "the server itself"},
            {"words": "__machine-schema", "door": "command"}])");
        door = std::make_unique<apogee::httpserver::CommandDoor>(std::move(door_options));
        route = std::make_unique<apogee::httpserver::CapabilityRoute>(
            apogee::httpserver::CapabilityRouteOptions{.config = &config,
                                                       .harness = harness.get(),
                                                       .served = options.served,
                                                       .default_backend = "mock",
                                                       .tools = &tools,
                                                       .door = door.get(),
                                                       .version = "9.9.9"});
        mux = std::make_unique<Mux>(*handler, *admin, "admin-token-0123456789");
        mux->mount_harness(gate);
        mux->mount_door(*door);
        mux->mount_capabilities(*route);

        AppScope scope;
        scope.backends = {"mock"};
        scope.collections = {"resumes"};
        scope.commands = {"models list"};
        (void)registry.add("phone", "phone", kPhone);
        (void)registry.add_app("portfolio", "this machine", scope, kApp);
    }

    [[nodiscard]] HttpResponse get(std::string path, std::string_view bearer = {}) const {
        HttpRequest out;
        out.method = "GET";
        out.path = std::move(path);
        out.remote_address = "127.0.0.1";
        out.headers["host"] = "127.0.0.1:8080";
        if (!bearer.empty()) {
            out.headers["authorization"] = "Bearer " + std::string{bearer};
        }
        return mux->dispatch(out);
    }
};

nlohmann::json parsed(const HttpResponse& response) {
    nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

std::vector<std::string> names(const nlohmann::json& list, const char* key = "name") {
    std::vector<std::string> out;
    for (const nlohmann::json& entry : list) {
        out.push_back(entry.at(key).get<std::string>());
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

TEST_CASE("the capability route sits behind the device gate, before routing",
          "[httpserver][capabilities][59g]") {
    const Fixture fixture;
    CHECK(fixture.get("/v1/harness/capabilities").status == 401);
    CHECK(fixture.get("/v1/harness/capabilities", "apa_" + std::string(64, '0')).status == 401);
    bool listed = false;
    for (const apogee::httpserver::RouteSpec& spec : Mux::routes()) {
        if (spec.method == "GET" && spec.pattern == "/v1/harness/capabilities") {
            listed = true;
            CHECK(spec.harness);
        }
    }
    CHECK(listed);
}

TEST_CASE("a device reads the whole document; an app reads its scope's alone",
          "[httpserver][capabilities][59g]") {
    Fixture fixture;
    const HttpResponse device = fixture.get("/v1/harness/capabilities", kPhone);
    REQUIRE(device.status == 200);
    const nlohmann::json whole = parsed(device);
    CHECK(whole.at("caller") == nlohmann::json{{"kind", "device"}, {"name", "phone"}});
    CHECK(names(whole.at("backends")) == std::vector<std::string>{"mock", "mock2"});
    CHECK(names(whole.at("collections")) == std::vector<std::string>{"letters", "resumes"});
    CHECK(names(whole.at("tools")) == std::vector<std::string>{"read_file", "write_file"});
    // The door's rows a device may run, hidden plumbing and refusals aside.
    CHECK(names(whole.at("commands"), "family") ==
          std::vector<std::string>{"chat", "embed", "models"});
    CHECK(apogee::testing::schema_violations(apogee::commands::machine_schema(),
                                             "capability_document", whole)
              .empty());

    const HttpResponse app = fixture.get("/v1/harness/capabilities", kApp);
    REQUIRE(app.status == 200);
    const nlohmann::json doc = parsed(app);
    CHECK(doc.at("caller") == nlohmann::json{{"kind", "app"}, {"name", "portfolio"}});
    CHECK(names(doc.at("backends")) == std::vector<std::string>{"mock"});
    CHECK(doc.at("backends")[0].at("openai") == true);
    CHECK(doc.at("backends")[0].at("default") == true);
    CHECK(names(doc.at("collections")) == std::vector<std::string>{"resumes"});
    CHECK(doc.at("tools").empty());
    CHECK(names(doc.at("commands"), "family") == std::vector<std::string>{"chat", "models"});
    const std::string text = app.body;
    for (const char* absent : {"mock2", "letters", "write_file", "read_file", "embed list"}) {
        INFO(absent);
        CHECK(text.find(absent) == std::string::npos);
    }
    CHECK(apogee::testing::schema_violations(apogee::commands::machine_schema(),
                                             "capability_document", doc)
              .empty());

    // The OpenAI door lists exactly the document's openai backends (59f's
    // filter, one narrowing).
    std::vector<std::string> openai;
    for (const nlohmann::json& backend : doc.at("backends")) {
        if (backend.at("openai") == true) {
            openai.push_back(backend.at("name").get<std::string>());
        }
    }
    std::vector<std::string> listed;
    const nlohmann::json models = parsed(fixture.get("/v1/models", kApp));
    for (const nlohmann::json& model : models.at("data")) {
        listed.push_back(model.at("apogee_backend").get<std::string>());
    }
    CHECK(listed == openai);
}

TEST_CASE("a narrowed or widened scope shows at the next request, and a revoke is 401",
          "[httpserver][capabilities][59g]") {
    Fixture fixture;
    AppScope wider;
    wider.backends = {"mock", "mock2"};
    wider.collections = {"resumes", "letters"};
    wider.tools = {"read"};
    REQUIRE(fixture.registry.set_scope("portfolio", wider));
    nlohmann::json doc = parsed(fixture.get("/v1/harness/capabilities", kApp));
    CHECK(names(doc.at("backends")) == std::vector<std::string>{"mock", "mock2"});
    CHECK(names(doc.at("tools")) == std::vector<std::string>{"read_file"});
    CHECK(doc.at("tools")[0].at("read_only") == true);
    CHECK(doc.at("tools")[0].at("input_schema").at("properties").contains("path"));
    // No command family granted: none but the session the scope's backends open.
    CHECK(names(doc.at("commands"), "family") == std::vector<std::string>{"chat"});

    AppScope narrower;
    narrower.backends = {"mock2"};
    REQUIRE(fixture.registry.set_scope("portfolio", narrower));
    doc = parsed(fixture.get("/v1/harness/capabilities", kApp));
    CHECK(names(doc.at("backends")) == std::vector<std::string>{"mock2"});
    CHECK(doc.at("collections").empty());
    CHECK(doc.at("tools").empty());

    REQUIRE(fixture.registry.revoke_named("portfolio").removed);
    CHECK(fixture.get("/v1/harness/capabilities", kApp).status == 401);
}

TEST_CASE("a stock client's model list is byte-identical to a server with no harness plane",
          "[httpserver][capabilities][59g]") {
    const Fixture fixture;
    const Mux bare{*fixture.handler};
    HttpRequest request;
    request.method = "GET";
    request.path = "/v1/models";
    request.remote_address = "127.0.0.1";
    request.headers["host"] = "127.0.0.1:8080";
    const HttpResponse before = bare.dispatch(request);
    const HttpResponse after = fixture.get("/v1/models");
    CHECK(after.status == before.status);
    CHECK(after.body == before.body);
}

TEST_CASE("a mux without the capability route says it is not served",
          "[httpserver][capabilities][59g]") {
    Fixture fixture;
    Mux unmounted{*fixture.handler, *fixture.admin, "admin-token-0123456789"};
    unmounted.mount_harness(fixture.gate);
    HttpRequest request;
    request.method = "GET";
    request.path = "/v1/harness/capabilities";
    request.remote_address = "127.0.0.1";
    request.headers["host"] = "127.0.0.1:8080";
    request.headers["authorization"] = "Bearer " + std::string{kPhone};
    const HttpResponse response = unmounted.dispatch(request);
    CHECK(response.status == 404);
    CHECK(response.body.find("capability document") != std::string::npos);
}
