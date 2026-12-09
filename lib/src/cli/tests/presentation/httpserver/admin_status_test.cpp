#include "httpserver/admin_status.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <random>
#include <string>
#include <utility>

#include "backends/mock.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "httpserver/serve_counters.h"
#include "support/env_guard.h"

/// `GET /v1/admin/status` (62a): behind the bearer, before routing; the
/// documented fields; a session made over the inference plane counted; the
/// listener's counters read through; and no path, pid or config value.
namespace {

using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;

constexpr std::string_view kToken = "status-token-0123456789abcdef";
constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
  other:
    type: mock
    model: mock-2
)";

struct Fixture {
    apogee::testing::TempDir home{"admin-status-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config_path = home.path() / "config" / "config.json";
    apogee::harness::Harness harness{apogee::harness::parse_config(std::string{kConfig}, "<test>")};
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::ServeCounters counters;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<apogee::httpserver::Mux> mux;
    std::chrono::system_clock::time_point started =
        std::chrono::system_clock::now() - std::chrono::seconds{90};

    Fixture() {
        for (const char* name : {"mock", "other"}) {
            apogee::backends::MockProvider::Options options;
            options.backend_name = name;
            options.turns = {apogee::backends::MockTurn{.text = "hello there"}};
            harness.register_provider(name,
                                      std::make_shared<apogee::backends::MockProvider>(options));
        }
        harness.use_default_router();
        apogee::httpserver::HandlerOptions options;
        options.served = {"mock", "other"};
        options.default_backend = "mock";
        handler = std::make_unique<apogee::httpserver::Handler>(harness, options, nullptr);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config_path;
        admin_options.server = apogee::httpserver::ServerFacts{.instance = "inst-0f1e2d",
                                                               .started = started,
                                                               .version = "0.2.4",
                                                               .counters = &counters};
        admin =
            std::make_unique<apogee::httpserver::AdminHandler>(std::move(admin_options), jobs, bus);
        mux = std::make_unique<apogee::httpserver::Mux>(*handler, *admin, std::string{kToken});
    }

    [[nodiscard]] HttpResponse status(const std::string& bearer) const {
        HttpRequest request;
        request.remote_address = "127.0.0.1";  // this machine (62g)
        request.method = "GET";
        request.path = "/v1/admin/status";
        if (!bearer.empty()) {
            request.headers["authorization"] = "Bearer " + bearer;
        }
        return mux->dispatch(request);
    }
};

}  // namespace

TEST_CASE("the status route is gated: no token and a one-byte-off token are 401",
          "[httpserver][admin][status]") {
    const Fixture fixture;
    CHECK(fixture.status({}).status == 401);
    std::string almost{kToken};
    almost.back() = almost.back() == 'f' ? 'e' : 'f';
    CHECK(fixture.status(almost).status == 401);
    CHECK(fixture.status(std::string{kToken}).status == 200);
}

TEST_CASE("the status document carries the documented fields, counts and states",
          "[httpserver][admin][status]") {
    Fixture fixture;
    fixture.counters.open_connections = 3;
    fixture.counters.in_flight = 2;
    const HttpResponse response = fixture.status(std::string{kToken});
    REQUIRE(response.status == 200);
    const nlohmann::json body = nlohmann::json::parse(response.body);
    CHECK(body.at("instance") == "inst-0f1e2d");
    CHECK(body.at("version") == "0.2.4");
    CHECK(body.at("started").get<std::string>().ends_with("Z"));
    CHECK(body.at("uptime_seconds").get<std::int64_t>() >= 90);
    REQUIRE(body.at("backends").size() == 2);
    CHECK(body.at("backends").at(0) ==
          nlohmann::json{{"name", "mock"}, {"default", true}, {"state", "nothing_to_load"}});
    CHECK(body.at("backends").at(1).at("default") == false);
    CHECK(body.at("sessions").at("live") == 0);
    CHECK(body.at("connections").at("open") == 3);
    CHECK(body.at("connections").at("in_flight") == 2);
    CHECK(body.at("jobs").at("running") == 0);
    // Exactly these keys: nothing else rides along.
    std::vector<std::string> keys;
    for (const auto& [key, value] : body.items()) {
        keys.push_back(key);
    }
    CHECK(keys == std::vector<std::string>{"backends", "connections", "instance", "jobs",
                                           "sessions", "started", "uptime_seconds", "version"});
}

TEST_CASE("a session made over the inference plane is counted live",
          "[httpserver][admin][status]") {
    const Fixture fixture;
    HttpRequest chat;
    chat.remote_address = "127.0.0.1";  // this machine (62g)
    chat.method = "POST";
    chat.path = "/v1/chat/completions";
    nlohmann::json body_in;
    body_in["messages"] =
        nlohmann::json::array({nlohmann::json{{"role", "user"}, {"content", "hi"}}});
    body_in["session_id"] = "new";
    chat.body = body_in.dump();
    const HttpResponse made = fixture.mux->dispatch(chat);
    INFO(made.body);
    REQUIRE(made.status == 200);
    const nlohmann::json body = nlohmann::json::parse(fixture.status(std::string{kToken}).body);
    CHECK(body.at("sessions").at("live") == 1);
}

TEST_CASE("the status document holds no path, pid or config value",
          "[httpserver][admin][status][leak]") {
    const Fixture fixture;
    const std::string body = fixture.status(std::string{kToken}).body;
    CHECK(body.find(fixture.home.path().string()) == std::string::npos);
    CHECK(body.find("config") == std::string::npos);
    CHECK(body.find("pid") == std::string::npos);
    CHECK(body.find("mock-1") == std::string::npos);  // a config value
    CHECK(body.find(std::string{kToken}) == std::string::npos);
}

TEST_CASE("a backend's load state is said in the route's words", "[httpserver][admin][status]") {
    const Fixture fixture;
    CHECK(apogee::httpserver::backend_load_state(fixture.harness, "mock") == "nothing_to_load");
    CHECK(apogee::httpserver::backend_load_state(fixture.harness, "absent") == "nothing_to_load");
}
