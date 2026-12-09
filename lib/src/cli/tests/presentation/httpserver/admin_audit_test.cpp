#include "httpserver/admin_audit.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "audit/audit.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/activity.h"
#include "httpserver/admin.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The served half of the audit (62f), through the listener-free mux: an
/// admin write is one entry with its absorbed config change, a gate's
/// refusal is `unknown` at its peer with no credential text, a read is not
/// an act, inference is recorded with its backend, session and status, and
/// `GET /v1/admin/audit` answers the one builder's document with its
/// filters.
namespace {

using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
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
constexpr std::string_view kAdminToken = "audit-admin-token-0123456789abcdef";
constexpr std::string_view kPhone =
    "apd_dddd1111000000000000000000000000000000000000000000000000000000dd";

MockTurn says(std::string text) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, {}};
}

struct Fixture {
    apogee::testing::TempDir home{"admin-audit-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    std::filesystem::path dir = home.path() / "audit";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    apogee::httpserver::ActivityTable activity{apogee::httpserver::ActivityOptions{}};
    std::unique_ptr<apogee::harness::Harness> harness;
    ToolRegistry tools;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;

    explicit Fixture(bool mounted = true) {
        std::filesystem::create_directories(config.parent_path());
        std::ofstream{config, std::ios::binary} << apogee::harness::config_template();
        apogee::audit::open(apogee::audit::RecorderOptions{.dir = dir});
        (void)apogee::harness::set_config_edit_observer(
            [](const apogee::harness::ConfigEditEvent& event) {
                apogee::audit::record_config_edit(event.before, event.after, event.landed,
                                                  event.reason);
            });

        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = {says("mock response"), says("mock response")};
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(kConfig, "<test>"));
        harness->register_provider("mock", std::make_shared<MockProvider>(std::move(options)));
        harness->use_default_router();
        Tool read;
        read.name = "read_file";
        read.run = [](std::string_view) { return ToolOutcome{"contents", false}; };
        tools.add(read);

        apogee::httpserver::HandlerOptions served;
        served.served = {"mock"};
        served.default_backend = "mock";
        handler =
            std::make_unique<apogee::httpserver::Handler>(*harness, std::move(served), &tools);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config;
        admin_options.devices = &registry;
        admin_options.activity = &activity;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        mux = std::make_unique<Mux>(*handler, *admin, std::string{kAdminToken});
        mux->mount_harness(gate);
        if (mounted) {
            mux->mount_activity(activity);
        }
        (void)registry.add("phone", "phone", kPhone);
    }

    ~Fixture() {
        (void)apogee::harness::set_config_edit_observer({});
        apogee::audit::close();
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    Fixture(Fixture&&) = delete;
    Fixture& operator=(Fixture&&) = delete;

    [[nodiscard]] HttpResponse send(std::string method, std::string path, std::string_view bearer,
                                    const nlohmann::json& body = nullptr,
                                    std::string address = "127.0.0.1") const {
        HttpRequest request;
        request.method = std::move(method);
        request.path = std::move(path);
        request.remote_address = std::move(address);
        if (!bearer.empty()) {
            request.headers["authorization"] = "Bearer " + std::string{bearer};
        }
        if (!body.is_null()) {
            request.body = body.dump();
        }
        return mux->dispatch(request);
    }

    [[nodiscard]] HttpResponse chat(std::string_view bearer, nlohmann::json body,
                                    std::string address = "127.0.0.1") const {
        if (!body.contains("messages")) {
            body["messages"] = nlohmann::json::array(
                {nlohmann::json{{"role", "user"}, {"content", "zebra-prompt-7781"}}});
        }
        return send("POST", "/v1/chat/completions", bearer, body, std::move(address));
    }

    /// Every line of every day file, as written.
    [[nodiscard]] std::string bytes() const {
        std::string out;
        std::error_code code;
        for (const auto& item : std::filesystem::directory_iterator(dir, code)) {
            std::ifstream in{item.path(), std::ios::binary};
            std::ostringstream text;
            text << in.rdbuf();
            out += text.str();
        }
        return out;
    }

    /// The entries, oldest first.
    [[nodiscard]] std::vector<nlohmann::json> entries() const {
        std::vector<nlohmann::json> out;
        std::istringstream lines{bytes()};
        for (std::string line; std::getline(lines, line);) {
            if (!line.empty()) {
                out.push_back(nlohmann::json::parse(line));
            }
        }
        return out;
    }
};

}  // namespace

TEST_CASE("an admin write is one entry: admin at its peer, its config change absorbed",
          "[httpserver][admin][audit][62f]") {
    const Fixture fixture;
    const HttpResponse put =
        fixture.send("PUT", "/v1/admin/permissions/write_file", kAdminToken, {{"level", "allow"}});
    INFO(put.body);
    REQUIRE(put.status == 200);
    const std::vector<nlohmann::json> entries = fixture.entries();
    INFO(fixture.bytes());
    REQUIRE(entries.size() == 1);
    const nlohmann::json& entry = entries.at(0);
    CHECK(entry.at("actor").at("kind") == "admin");
    CHECK(entry.at("actor").at("peer") == "127.0.0.1");
    CHECK(entry.at("door") == "admin");
    CHECK(entry.at("action") == "PUT /v1/admin/permissions/{id}");
    const nlohmann::json& target = entry.at("target");
    CHECK(std::find(target.begin(), target.end(), "write_file") != target.end());
    CHECK(std::find(target.begin(), target.end(), "permissions.write_file") != target.end());
    CHECK(entry.at("detail").at("level") == "allow");
    CHECK(entry.at("outcome") == "ok");
    CHECK(entry.at("status") == 200);
    CHECK(fixture.bytes().find(kAdminToken) == std::string::npos);
}

TEST_CASE("a refused credential is unknown at its peer, and names no token",
          "[httpserver][admin][audit][62f]") {
    const Fixture fixture;
    const std::string wrong = std::string{kAdminToken.substr(0, kAdminToken.size() - 1)} + "X";
    CHECK(fixture
              .send("PUT", "/v1/admin/permissions/write_file", wrong, {{"level", "allow"}},
                    "127.0.0.8")
              .status == 401);
    // A refused read is recorded too: the gate's refusal is the act. Since
    // 62g a peer that is not this machine is refused before any token is
    // read, recorded by its address alone.
    CHECK(fixture.send("GET", "/v1/admin/audit", kAdminToken, nullptr, "10.0.0.7").status == 403);
    const std::vector<nlohmann::json> entries = fixture.entries();
    REQUIRE(entries.size() == 2);
    CHECK(entries.at(0).at("actor") == nlohmann::json{{"kind", "unknown"}, {"peer", "127.0.0.8"}});
    CHECK(entries.at(0).at("outcome") == "refused");
    CHECK(entries.at(0).at("status") == 401);
    CHECK(entries.at(1).at("actor") == nlohmann::json{{"kind", "unknown"}, {"peer", "10.0.0.7"}});
    CHECK(entries.at(1).at("outcome") == "refused");
    CHECK(entries.at(1).at("status") == 403);
    CHECK(entries.at(1).at("reason") == "forbidden");
    const std::string bytes = fixture.bytes();
    CHECK(bytes.find(wrong) == std::string::npos);
    CHECK(bytes.find("audit-admin-token") == std::string::npos);
}

TEST_CASE("an admin read is not an act, and a query string is never recorded",
          "[httpserver][admin][audit][62f]") {
    const Fixture fixture;
    REQUIRE(fixture.send("GET", "/v1/admin/activity", kAdminToken).status == 200);
    REQUIRE(fixture.send("GET", "/v1/admin/audit", kAdminToken).status == 200);
    CHECK(fixture.entries().empty());

    HttpRequest request;
    request.method = "PUT";
    request.path = "/v1/admin/permissions/write_file";
    request.query["token"] = "query-secret-4417";
    request.remote_address = "127.0.0.1";
    request.headers["authorization"] = "Bearer " + std::string{kAdminToken};
    request.body = R"({"level":"deny"})";
    REQUIRE(fixture.mux->dispatch(request).status == 200);
    REQUIRE(fixture.entries().size() == 1);
    CHECK(fixture.bytes().find("query-secret-4417") == std::string::npos);
}

TEST_CASE("inference is recorded with its backend, session and status, never its prompt",
          "[httpserver][admin][audit][62f]") {
    for (const bool mounted : {true, false}) {
        INFO("activity table mounted: " << mounted);
        const Fixture fixture{mounted};
        const HttpResponse minted = fixture.chat(kPhone, {{"session_id", "new"}});
        REQUIRE(minted.status == 200);
        const std::string session = nlohmann::json::parse(minted.body).at("session_id");
        CHECK(fixture.chat(kPhone, {{"model", "nope"}}).status == 400);
        const std::vector<nlohmann::json> entries = fixture.entries();
        REQUIRE(entries.size() == 2);
        CHECK(entries.at(0).at("actor").at("kind") == "device");
        CHECK(entries.at(0).at("actor").at("name") == "phone");
        CHECK(entries.at(0).at("door") == "inference");
        CHECK(entries.at(0).at("action") == "POST /v1/chat/completions");
        // The backend and session reach the entry the way 62e's activity
        // entry hears them -- serve always mounts the table; without it the
        // act and its outcome are still recorded.
        if (mounted) {
            CHECK(entries.at(0).at("backend") == "mock");
            CHECK(entries.at(0).at("session") == session);
        }
        CHECK(entries.at(0).at("status") == 200);
        CHECK(entries.at(0).at("outcome") == "ok");
        CHECK(entries.at(1).at("outcome") == "error");
        CHECK(entries.at(1).at("status") == 400);
        CHECK_FALSE(entries.at(1).at("reason").get<std::string>().empty());
        const std::string bytes = fixture.bytes();
        CHECK(bytes.find("zebra-prompt-7781") == std::string::npos);
        CHECK(bytes.find("mock response") == std::string::npos);
        CHECK(bytes.find(kPhone) == std::string::npos);
    }
}

TEST_CASE("GET /v1/admin/audit: the one builder's document, its filters, a bad word a 400",
          "[httpserver][admin][audit][62f]") {
    const Fixture fixture;
    REQUIRE(
        fixture.send("PUT", "/v1/admin/permissions/write_file", kAdminToken, {{"level", "allow"}})
            .status == 200);
    CHECK(fixture
              .send("PUT", "/v1/admin/permissions/write_file", "", {{"level", "deny"}}, "127.0.0.8")
              .status == 401);

    const auto read = [&fixture](std::map<std::string, std::string> query) {
        HttpRequest request;
        request.method = "GET";
        request.path = "/v1/admin/audit";
        request.query = std::move(query);
        request.remote_address = "127.0.0.1";
        request.headers["authorization"] = "Bearer " + std::string{kAdminToken};
        return fixture.mux->dispatch(request);
    };
    const HttpResponse all = read({});
    REQUIRE(all.status == 200);
    const nlohmann::json document = nlohmann::json::parse(all.body);
    CHECK(document.at("object") == "audit");
    CHECK(document.at("keep_days") == 90);
    CHECK(document.at("skipped") == 0);
    CHECK(document.at("truncated") == false);
    REQUIRE(document.at("entries").size() == 2);
    // Newest first.
    CHECK(document.at("entries").at(0).at("outcome") == "refused");

    const nlohmann::json refused =
        nlohmann::json::parse(read({{"outcome", "refused"}, {"door", "admin"}}).body);
    REQUIRE(refused.at("entries").size() == 1);
    CHECK(refused.at("entries").at(0).at("actor").at("kind") == "unknown");
    CHECK(nlohmann::json::parse(read({{"actor", "admin"}}).body).at("entries").size() == 1);
    CHECK(nlohmann::json::parse(read({{"target", "permissions.write_file"}}).body)
              .at("entries")
              .size() == 1);
    CHECK(nlohmann::json::parse(read({{"limit", "1"}}).body).at("truncated") == true);

    const HttpResponse bad = read({{"outcome", "sometimes"}});
    CHECK(bad.status == 400);
    CHECK(bad.body.find("outcome") != std::string::npos);
    CHECK(read({{"limit", "0"}}).status == 400);

    // The verb's document is the same builder's, byte for byte.
    std::string error;
    const auto built = apogee::httpserver::audit_document(
        fixture.dir, 90, apogee::audit::FilterWords{}, std::chrono::system_clock::now(), error);
    REQUIRE(built.has_value());
    CHECK(built->dump() == nlohmann::json::parse(read({}).body).dump());
}
