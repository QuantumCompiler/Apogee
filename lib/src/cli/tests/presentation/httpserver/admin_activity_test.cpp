#include "httpserver/admin_activity.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "backends/mock.h"
#include "contracts/config.h"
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

/// `GET /v1/admin/activity` and the events' `caller` (62e), through the
/// listener-free mux: a row per credential with its sessions and counts, a
/// gate's refusals counted against the peer, `caller` on every event a
/// request causes with the existing fields unchanged, `usage` on
/// `agent.run.completed`, a stream in flight until its body ends, a revoked
/// credential's row kept, and the route itself behind the token and left out
/// of the counts.
namespace {

using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::ToolCall;
using apogee::httpserver::HttpRequest;
using apogee::httpserver::HttpResponse;
using apogee::httpserver::Mux;
using Clock = std::chrono::system_clock;

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
)";
constexpr std::string_view kAdminToken = "activity-admin-token-0123456789";
constexpr std::string_view kApp =
    "apa_aaaa1111000000000000000000000000000000000000000000000000000000aa";
constexpr std::string_view kPhone =
    "apd_cccc1111000000000000000000000000000000000000000000000000000000cc";

MockTurn says(std::string text) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, {}};
}

struct Fixture {
    apogee::testing::TempDir home{"admin-activity-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    Clock::time_point now = Clock::now();
    apogee::httpserver::ActivityTable activity{apogee::httpserver::ActivityOptions{
        .clock = [this] { return now; }, .window = std::chrono::minutes{5}}};
    std::unique_ptr<apogee::harness::Harness> harness;
    ToolRegistry tools;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;

    explicit Fixture(std::vector<MockTurn> turns = {says("mock response")}, bool mounted = true) {
        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = std::move(turns);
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
        handler->sessions().on_ended([this](const std::string& id) { activity.end_session(id); });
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

        apogee::secrets::AppScope only_mock;
        only_mock.backends = {"mock"};
        (void)registry.add("phone", "phone", kPhone);
        (void)registry.add_app("portfolio", "this machine", only_mock, kApp);
    }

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
            body["messages"] =
                nlohmann::json::array({nlohmann::json{{"role", "user"}, {"content", "hi"}}});
        }
        return send("POST", "/v1/chat/completions", bearer, body, std::move(address));
    }

    [[nodiscard]] nlohmann::json document() const {
        const HttpResponse response = send("GET", "/v1/admin/activity", kAdminToken);
        INFO(response.body);
        REQUIRE(response.status == 200);
        return nlohmann::json::parse(response.body);
    }
};

const nlohmann::json* row_of(const nlohmann::json& document, std::string_view key) {
    for (const nlohmann::json& row : document.at("rows")) {
        if (row.at("key") == key) {
            return &row;
        }
    }
    return nullptr;
}

/// Every event `bus` holds now, drained with a short deadline each.
std::vector<apogee::events::Event> drain(apogee::events::Subscriber& subscriber) {
    std::vector<apogee::events::Event> out;
    while (std::optional<apogee::events::Event> event =
               subscriber.wait_for(std::chrono::milliseconds{50})) {
        out.push_back(std::move(*event));
    }
    return out;
}

}  // namespace

TEST_CASE("a row per credential: device, app, admin and each anonymous address",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    const HttpResponse minted = fixture.chat(kPhone, {{"session_id", "new"}});
    REQUIRE(minted.status == 200);
    const std::string session = nlohmann::json::parse(minted.body).at("session_id");
    REQUIRE(fixture.chat(kPhone, {{"session_id", session}}).status == 200);
    REQUIRE(fixture.chat(kApp, nlohmann::json::object()).status == 200);
    // An anonymous ask for a backend that is not served: a 400, refused.
    CHECK(fixture.chat("", {{"model", "nope"}}, "10.0.0.9").status == 400);
    // An unknown Apogee bearer: the gate's 401, counted against its peer.
    CHECK(fixture.chat("apd_0000", nlohmann::json::object(), "10.0.0.8").status == 401);
    // A stock client with a dummy key: anonymous, served.
    REQUIRE(fixture.chat("sk-dummy", nlohmann::json::object(), "10.0.0.9").status == 200);

    const nlohmann::json document = fixture.document();
    CHECK(document.at("object") == "activity");
    CHECK(document.at("window_seconds") == 300);
    std::vector<std::string> keys;
    for (const nlohmann::json& row : document.at("rows")) {
        keys.push_back(row.at("key"));
    }
    CHECK(keys == std::vector<std::string>{"admin", "anonymous:10.0.0.8", "anonymous:10.0.0.9",
                                           "app:portfolio", "device:phone"});

    const nlohmann::json& phone = *row_of(document, "device:phone");
    CHECK(phone.at("kind") == "device");
    CHECK(phone.at("name") == "phone");
    CHECK(phone.at("revoked") == false);
    CHECK(phone.at("addresses") == nlohmann::json::array({"127.0.0.1"}));
    CHECK(phone.at("connected") == true);
    CHECK(phone.at("connected_since").is_string());
    CHECK(phone.at("last_seen").is_string());
    CHECK(phone.at("in_flight").empty());
    REQUIRE(phone.at("sessions").size() == 1);
    CHECK(phone.at("sessions").at(0).at("session_id") == session);
    CHECK(phone.at("sessions").at(0).at("backend") == "mock");
    CHECK(phone.at("sessions").at(0).at("turns") == 2);
    CHECK(phone.at("sessions").at(0).at("state") == "idle");
    CHECK(phone.at("requests") ==
          nlohmann::json{{"ok", 2}, {"refused", 0}, {"failed", 0}, {"cancelled", 0}});
    REQUIRE(phone.at("backends").size() == 1);
    const nlohmann::json& mock = phone.at("backends").at(0);
    CHECK(mock.at("name") == "mock");
    CHECK(mock.at("requests") == 2);
    // The mock reports no usage: the tokens are estimated, and said so.
    CHECK(mock.at("prompt_tokens") == 0);
    CHECK(mock.at("completion_tokens") == 0);
    CHECK(mock.at("estimated").at("prompt_tokens").get<std::int64_t>() > 0);
    CHECK(mock.at("estimated").at("completion_tokens").get<std::int64_t>() > 0);
    CHECK(mock.at("last_used").is_string());

    const nlohmann::json& app = *row_of(document, "app:portfolio");
    CHECK(app.at("kind") == "app");
    CHECK(app.at("requests").at("ok") == 1);
    CHECK(app.at("sessions").empty());

    CHECK(row_of(document, "anonymous:10.0.0.9")->at("requests") ==
          nlohmann::json{{"ok", 1}, {"refused", 1}, {"failed", 0}, {"cancelled", 0}});
    CHECK(row_of(document, "anonymous:10.0.0.9")->at("name").is_null());
    CHECK(row_of(document, "anonymous:10.0.0.8")->at("requests").at("refused") == 1);

    // The admin row is there for the read itself, which it never counts.
    const nlohmann::json& admin = *row_of(document, "admin");
    CHECK(admin.at("requests") ==
          nlohmann::json{{"ok", 0}, {"refused", 0}, {"failed", 0}, {"cancelled", 0}});
    CHECK(admin.at("last_seen").is_string());
}

TEST_CASE("the route is behind the admin token, and an unauthenticated read is refused",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    CHECK(fixture.send("GET", "/v1/admin/activity", "").status == 401);
    CHECK(fixture.send("GET", "/v1/admin/activity", kPhone).status == 401);
    const nlohmann::json document = fixture.document();
    // The two refused reads are the peer's, anonymous.
    CHECK(row_of(document, "anonymous:127.0.0.1")->at("requests").at("refused") == 2);
}

TEST_CASE("two reads on a still clock are the same document, byte for byte",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    REQUIRE(fixture.chat(kPhone, nlohmann::json::object()).status == 200);
    const std::string first = fixture.send("GET", "/v1/admin/activity", kAdminToken).body;
    const std::string second = fixture.send("GET", "/v1/admin/activity", kAdminToken).body;
    CHECK(first == second);
    // And 62a's status read leaves it so too.
    CHECK(fixture.send("GET", "/v1/admin/status", kAdminToken).status == 200);
    CHECK(fixture.send("GET", "/v1/admin/activity", kAdminToken).body == first);
}

TEST_CASE("a plane with no table answers 501", "[httpserver][admin][activity][62e]") {
    const apogee::httpserver::SessionStore sessions;
    CHECK(apogee::httpserver::admin_activity(nullptr, nullptr, sessions).status == 501);
}

TEST_CASE("events a request causes carry its caller; agent.run.completed carries usage",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    REQUIRE(fixture.chat(kPhone, {{"session_id", "new"}}, "192.168.1.20").status == 200);
    const std::vector<apogee::events::Event> events = drain(subscription.subscriber());
    // Since 63a the caller names its person: the owner's, for a row with none.
    const nlohmann::json phone{{"kind", "device"},
                               {"name", "phone"},
                               {"address", "192.168.1.20"},
                               {"person", {{"id", "owner"}, {"name", "Owner"}}}};
    std::vector<std::string> seen;
    for (const apogee::events::Event& event : events) {
        seen.push_back(event.type);
        if (event.type == "session.created") {
            CHECK(event.data.at("caller") == phone);
            CHECK(event.data.at("model") == "mock");
            CHECK(event.data.at("session_id").is_string());
            CHECK(event.data.size() == 3);
        } else if (event.type == "agent.run.started") {
            CHECK(event.data.at("caller") == phone);
            for (const char* key : {"model", "session_id", "stream", "tools"}) {
                CHECK(event.data.contains(key));
            }
            CHECK(event.data.size() == 5);
        } else if (event.type == "agent.run.completed") {
            CHECK(event.data.at("caller") == phone);
            CHECK(event.data.at("model") == "mock");
            CHECK(event.data.at("ok") == true);
            const nlohmann::json& usage = event.data.at("usage");
            CHECK(usage.at("estimated") == true);
            CHECK(usage.at("prompt_tokens").get<std::int64_t>() > 0);
            CHECK(usage.at("completion_tokens").get<std::int64_t>() > 0);
            CHECK(event.data.size() == 4);
        }
    }
    CHECK(std::ranges::find(seen, "session.created") != seen.end());
    CHECK(std::ranges::find(seen, "agent.run.started") != seen.end());
    CHECK(std::ranges::find(seen, "agent.run.completed") != seen.end());
}

TEST_CASE("a reported usage is counted as reported, never as an estimate",
          "[httpserver][admin][activity][62e]") {
    MockTurn turn = says("counted");
    turn.usage = apogee::harness::Usage{.prompt_tokens = 11, .completion_tokens = 5};
    const Fixture fixture{{turn}};
    REQUIRE(fixture.chat(kPhone, nlohmann::json::object()).status == 200);
    const nlohmann::json document = fixture.document();
    const nlohmann::json& mock = row_of(document, "device:phone")->at("backends").at(0);
    CHECK(mock.at("prompt_tokens") == 11);
    CHECK(mock.at("completion_tokens") == 5);
    CHECK(mock.at("estimated") == nlohmann::json{{"prompt_tokens", 0}, {"completion_tokens", 0}});
}

TEST_CASE("a row's tools are counted by name", "[httpserver][admin][activity][62e]") {
    const Fixture fixture{{MockTurn{"",
                                    {ToolCall{"c1", "read_file", R"({"path":"notes.txt"})"}},
                                    apogee::harness::FinishReason::ToolCalls,
                                    {}},
                           says("done")}};
    REQUIRE(fixture.chat(kPhone, nlohmann::json::object()).status == 200);
    const nlohmann::json document = fixture.document();
    CHECK(row_of(document, "device:phone")->at("tools") == nlohmann::json{{"read_file", 1}});
}

TEST_CASE("a streamed chat is in flight until its body ends",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    const HttpResponse minted = fixture.chat(kPhone, {{"session_id", "new"}});
    const std::string session = nlohmann::json::parse(minted.body).at("session_id");
    HttpResponse streamed = fixture.chat(kPhone, {{"session_id", session}, {"stream", true}});
    REQUIRE(streamed.streamed());
    {
        const nlohmann::json document = fixture.document();
        const nlohmann::json& phone = *row_of(document, "device:phone");
        REQUIRE(phone.at("in_flight").size() == 1);
        const nlohmann::json& entry = phone.at("in_flight").at(0);
        CHECK(entry.at("method") == "POST");
        CHECK(entry.at("route") == "/v1/chat/completions");
        CHECK(entry.at("backend") == "mock");
        CHECK(entry.at("session_id") == session);
        CHECK(entry.at("state") == "running");
        CHECK(phone.at("sessions").at(0).at("state") == "running");
        CHECK(phone.at("requests").at("ok") == 1);
    }
    std::string body;
    streamed.stream([&body](std::string_view piece) {
        body += piece;
        return true;
    });
    streamed.stream = nullptr;
    const nlohmann::json document = fixture.document();
    const nlohmann::json& phone = *row_of(document, "device:phone");
    CHECK(phone.at("in_flight").empty());
    CHECK(phone.at("requests").at("ok") == 2);
    CHECK(phone.at("sessions").at(0).at("turns") == 2);
}

TEST_CASE("a session read names its id as its own field, and a deleted session leaves the row",
          "[httpserver][admin][activity][62e]") {
    const Fixture fixture;
    const HttpResponse minted = fixture.chat(kPhone, {{"session_id", "new"}});
    const std::string session = nlohmann::json::parse(minted.body).at("session_id");
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    CHECK(fixture.send("DELETE", "/v1/sessions/" + session, kPhone).status < 300);
    const std::vector<apogee::events::Event> events = drain(subscription.subscriber());
    REQUIRE(events.size() == 1);
    CHECK(events.front().type == "session.evicted");
    CHECK(events.front().data.at("reason") == "deleted");
    CHECK(events.front().data.at("caller") ==
          nlohmann::json{{"kind", "device"},
                         {"name", "phone"},
                         {"address", "127.0.0.1"},
                         {"person", {{"id", "owner"}, {"name", "Owner"}}}});
    const nlohmann::json document = fixture.document();
    CHECK(row_of(document, "device:phone")->at("sessions").empty());
    CHECK(apogee::httpserver::route_pattern("GET", "/v1/sessions/abc") == "/v1/sessions/{id}");
    CHECK(apogee::httpserver::route_pattern("GET", "/what/ever?x") == "(no route)");
}

TEST_CASE("a revoked credential's row stays, marked, with its counts; its next call is anonymous",
          "[httpserver][admin][activity][62e]") {
    Fixture fixture;
    REQUIRE(fixture.chat(kApp, nlohmann::json::object()).status == 200);
    REQUIRE(fixture.registry.revoke("portfolio"));
    CHECK(fixture.chat(kApp, nlohmann::json::object()).status == 401);
    const nlohmann::json document = fixture.document();
    const nlohmann::json& app = *row_of(document, "app:portfolio");
    CHECK(app.at("revoked") == true);
    CHECK(app.at("requests").at("ok") == 1);
    CHECK(row_of(document, "anonymous:127.0.0.1")->at("requests").at("refused") == 1);
}

TEST_CASE("an idle row is no longer connected once the window passes, and keeps its counts",
          "[httpserver][admin][activity][62e]") {
    Fixture fixture;
    REQUIRE(fixture.chat(kPhone, nlohmann::json::object()).status == 200);
    CHECK(row_of(fixture.document(), "device:phone")->at("connected") == true);
    fixture.now += std::chrono::minutes{5} + std::chrono::seconds{1};
    const nlohmann::json document = fixture.document();
    CHECK(row_of(document, "device:phone")->at("connected") == false);
    CHECK(row_of(document, "device:phone")->at("requests").at("ok") == 1);
}

TEST_CASE("a job's events carry who started it", "[httpserver][admin][activity][62e]") {
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::events::Subscription subscription = apogee::events::subscribe(bus);
    const nlohmann::json caller =
        apogee::httpserver::caller_json(apogee::httpserver::admin_caller("127.0.0.1"));
    const auto started = jobs.start("graph.build", nlohmann::json{{"graph", "work"}}, caller);
    jobs.finish(started.id, nlohmann::json::object());
    const std::vector<apogee::events::Event> events = drain(subscription.subscriber());
    REQUIRE(events.size() == 2);
    for (const apogee::events::Event& event : events) {
        CHECK(event.data.at("caller") == caller);
    }
    CHECK(events.front().data.at("graph") == "work");
    // The job's own view is unchanged.
    CHECK_FALSE(apogee::httpserver::job_json(*jobs.get(started.id)).contains("caller"));
}

TEST_CASE("a session's eviction carries its minter, a TTL one included",
          "[httpserver][admin][activity][62e]") {
    const apogee::testing::TempDir home{"activity-evict-" + std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    Clock::time_point now = Clock::now();
    apogee::events::Bus bus;
    apogee::httpserver::SessionStore store{[&now] { return now; }, &bus};
    std::vector<std::string> ended;
    store.on_ended([&ended](const std::string& id) { ended.push_back(id); });
    apogee::events::Subscription subscription = apogee::events::subscribe(bus);
    const apogee::httpserver::CallerView minter{
        .kind = "app", .name = "portfolio", .address = "10.1.1.1"};
    const std::string id = store.create("mock", {}, "app:portfolio", minter);
    now += std::chrono::minutes{61};
    CHECK(store.evict_idle(std::chrono::minutes{60}) == 1);
    const std::vector<apogee::events::Event> events = drain(subscription.subscriber());
    REQUIRE(events.size() == 2);
    CHECK(events.at(1).type == "session.evicted");
    CHECK(events.at(1).data.at("reason") == "ttl");
    CHECK(events.at(1).data.at("caller") == apogee::httpserver::caller_json(minter));
    CHECK(ended == std::vector<std::string>{id});
}

TEST_CASE("a stock client's answers and the session listing are unchanged by the table",
          "[httpserver][admin][activity][62e]") {
    const Fixture with;
    const Fixture without{{says("mock response")}, /*mounted=*/false};
    // Populate the first table before comparing.
    REQUIRE(with.chat(kPhone, {{"session_id", "new"}}).status == 200);
    REQUIRE(without.chat(kPhone, {{"session_id", "new"}}).status == 200);
    for (const char* path : {"/v1/models", "/health", "/v1/model/status"}) {
        INFO(path);
        CHECK(with.send("GET", path, "sk-dummy").body ==
              without.send("GET", path, "sk-dummy").body);
    }
    const auto shape = [](const HttpResponse& response) {
        nlohmann::json body = nlohmann::json::parse(response.body);
        for (const char* volatile_key : {"id", "created", "session_id"}) {
            body.erase(volatile_key);
        }
        return std::pair{response.status, body};
    };
    CHECK(shape(with.chat("sk-dummy", nlohmann::json::object())) ==
          shape(without.chat("sk-dummy", nlohmann::json::object())));
    CHECK(shape(with.chat("", {{"model", "nope"}})) ==
          shape(without.chat("", {{"model", "nope"}})));
    const auto keys = [](const HttpResponse& response) {
        std::vector<std::string> out;
        for (const nlohmann::json& row : nlohmann::json::parse(response.body).at("data")) {
            for (const auto& [key, value] : row.items()) {
                out.push_back(key);
            }
        }
        return out;
    };
    CHECK(keys(with.send("GET", "/v1/sessions", kPhone)) ==
          keys(without.send("GET", "/v1/sessions", kPhone)));
}
