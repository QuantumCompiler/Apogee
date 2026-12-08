#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "backends/mock.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "contracts/paths.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/admin.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "secrets/devices.h"
#include "secrets/people.h"
#include "support/env_guard.h"

/// People on one server (63a), through the listener-free mux: a member's
/// device held to their access, a member's app to its scope within it, the
/// sessions their person's alone, an unknown person refused on every door,
/// and the admin plane's people routes -- the owner's credentials unchanged
/// beside them.
namespace {

using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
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
  other:
    type: mock
    model: mock-2
)";
constexpr std::string_view kAdminToken = "admin-token-0123456789";
constexpr std::string_view kOwnerPhone =
    "apd_0000000000000000000000000000000000000000000000000000000000000000";
constexpr std::string_view kBobPhone =
    "apd_b0b0000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kBobLaptop =
    "apd_b0b0000000000000000000000000000000000000000000000000000000000002";
constexpr std::string_view kCarolPhone =
    "apd_ca10000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kBobApp =
    "apa_b0b0000000000000000000000000000000000000000000000000000000000003";
constexpr std::string_view kDanaPhone =
    "apd_da1a000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kStray =
    "apd_ffff000000000000000000000000000000000000000000000000000000000001";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

MockTurn says(std::string text) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, {}};
}

struct Fixture {
    apogee::testing::TempDir home{"person-access-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin", &people};
    std::shared_ptr<MockProvider> mock;
    std::shared_ptr<MockProvider> other;
    std::unique_ptr<apogee::harness::Harness> harness;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;
    apogee::secrets::Person bob;
    apogee::secrets::Person carol;

    explicit Fixture(std::vector<MockTurn> turns = {says("mock response")}) {
        std::filesystem::create_directories(config.parent_path());
        std::ofstream{config} << kConfig;
        const auto provider = [&](const char* name) {
            MockProvider::Options options;
            options.backend_name = name;
            options.turns = turns;
            return std::make_shared<MockProvider>(std::move(options));
        };
        mock = provider("mock");
        other = provider("other");
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(kConfig, "<test>"));
        harness->register_provider("mock", mock);
        harness->register_provider("other", other);
        harness->use_default_router();

        apogee::httpserver::HandlerOptions served;
        served.served = {"mock", "other"};
        served.default_backend = "mock";
        handler =
            std::make_unique<apogee::httpserver::Handler>(*harness, std::move(served), nullptr);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config;
        admin_options.devices = &registry;
        admin_options.people = &people;
        // Both mock backends cost nothing: a member may be given either.
        admin_options.metered = [](const apogee::harness::Config&, std::string_view) {
            return apogee::commands::MeteredAnswer{.metered = false};
        };
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        mux = std::make_unique<Mux>(*handler, *admin, std::string{kAdminToken});
        mux->mount_harness(gate);

        bob = people.add("Bob", "family", AppScope{.backends = {"mock"}}, true);
        carol = people.add("Carol", "family", AppScope{.backends = {"mock", "other"}}, true);
        (void)registry.add("Owner's phone", "phone", kOwnerPhone);
        (void)registry.add("Bob's phone", "phone", kBobPhone, bob.id);
        (void)registry.add("Bob's laptop", "desktop", kBobLaptop, bob.id);
        (void)registry.add("Carol's phone", "phone", kCarolPhone, carol.id);
    }

    HttpResponse send(std::string method, std::string path, std::string_view bearer = {},
                      const nlohmann::json& body = nullptr) {
        HttpRequest out;
        out.method = std::move(method);
        out.path = std::move(path);
        out.remote_address = "127.0.0.1";
        out.headers["host"] = "127.0.0.1:8080";
        if (!bearer.empty()) {
            out.headers["authorization"] = "Bearer " + std::string{bearer};
        }
        if (!body.is_null()) {
            out.body = body.dump();
        }
        return mux->dispatch(out);
    }
};

nlohmann::json chat(std::string_view model, std::string_view session = {}) {
    nlohmann::json body{{"messages", {{{"role", "user"}, {"content", "hello"}}}}};
    if (!model.empty()) {
        body["model"] = std::string{model};
    }
    if (!session.empty()) {
        body["session_id"] = std::string{session};
    }
    return body;
}

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
}

std::vector<std::string> model_backends(const HttpResponse& response) {
    std::vector<std::string> out;
    const nlohmann::json body = parsed(response);
    for (const nlohmann::json& entry : body["data"]) {
        out.push_back(entry["apogee_backend"].get<std::string>());
    }
    return out;
}

std::vector<std::string> session_ids(Fixture& fixture, std::string_view bearer) {
    std::vector<std::string> out;
    const nlohmann::json listed = parsed(fixture.send("GET", "/v1/sessions", bearer));
    for (const nlohmann::json& entry : listed["data"]) {
        out.push_back(entry["session_id"].get<std::string>());
    }
    return out;
}

}  // namespace

TEST_CASE("a member's device is held to their access, and the refusal names the owner's line",
          "[httpserver][people][63a]") {
    Fixture fixture;
    CHECK(model_backends(fixture.send("GET", "/v1/models", kBobPhone)) ==
          std::vector<std::string>{"mock"});
    CHECK(fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("mock")).status == 200);
    const HttpResponse refused =
        fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("other"));
    CHECK(refused.status == 403);
    const nlohmann::json error = parsed(refused)["error"];
    CHECK(error["type"] == "scope_refused");
    const std::string message = error["message"].get<std::string>();
    CHECK(has(message, "Bob's access"));
    CHECK(has(message, "people access Bob --allow backend:other"));
    CHECK(fixture.other->requests().empty());

    // The owner's credentials keep the whole server, as before.
    CHECK(model_backends(fixture.send("GET", "/v1/models", kOwnerPhone)) ==
          std::vector<std::string>{"mock", "other"});
    CHECK(fixture.send("POST", "/v1/chat/completions", kOwnerPhone, chat("other")).status == 200);

    // A change to the access applies at the next request: read by mtime.
    REQUIRE(
        fixture.people.set_access("Bob", "", AppScope{.backends = {"mock", "other"}}, true, true)
            .outcome == apogee::secrets::PeopleOutcome::Done);
    CHECK(fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("other")).status == 200);
}

TEST_CASE("a member's app is its scope within its person's access, restored when it widens",
          "[httpserver][people][63a]") {
    Fixture fixture;
    REQUIRE(
        fixture.people.set_access("Bob", "", AppScope{.backends = {"mock", "other"}}, true, true)
            .outcome == apogee::secrets::PeopleOutcome::Done);
    (void)fixture.registry.add_app("helper", "Bob's phone", AppScope{.backends = {"mock", "other"}},
                                   kBobApp, fixture.bob.id);
    CHECK(fixture.send("POST", "/v1/chat/completions", kBobApp, chat("other")).status == 200);

    // Narrowed: the app's stored scope stands, and reaches nothing past it.
    REQUIRE(
        fixture.people.set_access("Bob", "", AppScope{.backends = {"mock"}}, true, true).outcome ==
        apogee::secrets::PeopleOutcome::Done);
    const HttpResponse refused =
        fixture.send("POST", "/v1/chat/completions", kBobApp, chat("other"));
    CHECK(refused.status == 403);
    CHECK(parsed(refused)["error"]["type"] == "scope_refused");
    CHECK(model_backends(fixture.send("GET", "/v1/models", kBobApp)) ==
          std::vector<std::string>{"mock"});
    const auto app = fixture.registry.list();
    const auto stored =
        std::find_if(app.begin(), app.end(), [](const auto& row) { return row.name == "helper"; });
    REQUIRE(stored != app.end());
    CHECK(stored->scope->backends == std::vector<std::string>{"mock", "other"});

    // Widened again: back without approving the app again.
    REQUIRE(
        fixture.people.set_access("Bob", "", AppScope{.backends = {"mock", "other"}}, true, true)
            .outcome == apogee::secrets::PeopleOutcome::Done);
    CHECK(fixture.send("POST", "/v1/chat/completions", kBobApp, chat("other")).status == 200);
}

TEST_CASE("a row naming a person the registry does not hold fails closed on every door",
          "[httpserver][people][63a]") {
    Fixture fixture;
    (void)fixture.registry.add("stray", "phone", kStray, "p_0123456789abcdef");
    CHECK(fixture.send("GET", "/v1/models", kStray).status == 401);
    CHECK(fixture.send("POST", "/v1/chat/completions", kStray, chat("mock")).status == 401);
    CHECK(fixture.send("GET", "/v1/harness/device", kStray).status == 401);
    CHECK(fixture.send("GET", "/v1/sessions", kStray).status == 401);
    CHECK(fixture.mock->requests().empty());

    // A removed person's credentials go with them; a token kept is refused.
    (void)fixture.people.remove("Carol", [&](const apogee::secrets::Person& person) {
        (void)fixture.registry.revoke_person(person.id);
    });
    CHECK(fixture.send("GET", "/v1/models", kCarolPhone).status == 401);
    CHECK(fixture.send("GET", "/v1/harness/device", kCarolPhone).status == 401);
}

TEST_CASE("sessions are their person's: one person's devices share them, no one else sees them",
          "[httpserver][people][63a]") {
    Fixture fixture{{says("one"), says("two"), says("three"), says("four")}};
    const HttpResponse minted =
        fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("mock", "new"));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();

    CHECK(session_ids(fixture, kBobPhone) == std::vector<std::string>{id});
    CHECK(session_ids(fixture, kBobLaptop) == std::vector<std::string>{id});
    CHECK(session_ids(fixture, kCarolPhone).empty());
    // The owner never sees a member's chats through any door.
    CHECK(session_ids(fixture, kOwnerPhone).empty());
    CHECK(session_ids(fixture, {}).empty());
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kOwnerPhone).status == 404);
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kCarolPhone).status == 404);
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kBobLaptop).status == 200);
    CHECK(fixture.send("POST", "/v1/chat/completions", kOwnerPhone, chat("mock", id)).status ==
          404);
}

TEST_CASE("a device's own view names its person and their access", "[httpserver][people][63a]") {
    Fixture fixture;
    const nlohmann::json bob = parsed(fixture.send("GET", "/v1/harness/device", kBobPhone));
    CHECK(bob["person"]["id"] == fixture.bob.id);
    CHECK(bob["person"]["name"] == "Bob");
    CHECK(bob["person"]["owner"] == false);
    CHECK(bob["access"]["backends"] == nlohmann::json::array({"mock"}));
    CHECK(bob["keeps"] == true);

    const nlohmann::json owner = parsed(fixture.send("GET", "/v1/harness/device", kOwnerPhone));
    CHECK(owner["person"]["owner"] == true);
    CHECK(owner["person"]["id"].is_null());
    CHECK_FALSE(owner.contains("access"));
}

TEST_CASE("a member's device is never marked to administer the server",
          "[httpserver][people][63a]") {
    Fixture fixture;
    const apogee::secrets::AdminMark mark = fixture.registry.set_admin("Bob's phone", true);
    CHECK(mark.found);
    CHECK(mark.member);
    CHECK_FALSE(fixture.registry.list()[1].admin);
    // The owner's device still may be.
    CHECK(fixture.registry.set_admin("Owner's phone", true).found);
}

TEST_CASE("the admin plane adds, lists, changes and removes people, and mints nothing",
          "[httpserver][admin][people][63a]") {
    Fixture fixture;
    // A device's token, a member's included, opens no admin route.
    CHECK(fixture.send("GET", "/v1/admin/people", kBobPhone).status == 401);
    CHECK(fixture.send("GET", "/v1/admin/people", kOwnerPhone).status == 401);

    const HttpResponse added = fixture.send("POST", "/v1/admin/people", kAdminToken,
                                            {{"name", "Dana"}, {"preset", "limited"}});
    REQUIRE(added.status == 200);
    const nlohmann::json dana = parsed(added);
    CHECK(dana["name"] == "Dana");
    CHECK(dana["preset"] == "limited");
    CHECK(dana["keeps"] == false);
    CHECK_FALSE(dana.contains("token"));
    CHECK(has(dana["words"].get<std::string>(), "Dana"));
    CHECK(fixture.send("POST", "/v1/admin/people", kAdminToken, {{"name", "dana"}}).status == 409);
    CHECK(fixture.send("POST", "/v1/admin/people", kAdminToken, {{"name", "owner"}}).status == 400);
    CHECK(
        fixture
            .send("POST", "/v1/admin/people", kAdminToken, {{"name", "Eve"}, {"preset", "admins"}})
            .status == 400);

    const nlohmann::json listed = parsed(fixture.send("GET", "/v1/admin/people", kAdminToken));
    REQUIRE(listed["data"].size() == 4);
    CHECK(listed["data"][0]["owner"] == true);
    CHECK(listed["data"][1]["name"] == "Bob");
    CHECK(listed["data"][1]["devices"].size() == 2);

    const HttpResponse patched =
        fixture.send("PATCH", "/v1/admin/people/Bob", kAdminToken,
                     {{"name", "Robert"}, {"allow", nlohmann::json::array({"backend:other"})}});
    REQUIRE(patched.status == 200);
    CHECK(fixture.people.by_id(fixture.bob.id)->name == "Robert");
    CHECK(fixture.people.by_id(fixture.bob.id)->edited);
    // The rename kept the id: Bob's phone is Robert's, and reaches `other`.
    CHECK(fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("other")).status == 200);
    // An access past what a member may hold is refused, naming why.
    const HttpResponse never =
        fixture.send("PATCH", "/v1/admin/people/Robert", kAdminToken,
                     {{"allow", nlohmann::json::array({"command:devices list"})}});
    CHECK(never.status == 400);

    const HttpResponse removed = fixture.send("DELETE", "/v1/admin/people/Robert", kAdminToken);
    REQUIRE(removed.status == 200);
    const nlohmann::json gone = parsed(removed);
    CHECK(gone["revoked"] == nlohmann::json::array({"Bob's phone", "Bob's laptop"}));
    CHECK(fixture.send("GET", "/v1/models", kBobPhone).status == 401);
    CHECK(fixture.send("DELETE", "/v1/admin/people/Robert", kAdminToken).status == 404);
    CHECK(fixture.send("DELETE", "/v1/admin/people/owner", kAdminToken).status == 400);
}

TEST_CASE("a Limited member's session is never written, and a kept one is",
          "[httpserver][people][63a]") {
    Fixture fixture{{says("one"), says("two")}};
    const apogee::secrets::Person dana =
        fixture.people.add("Dana", "limited", AppScope{.backends = {"mock"}}, false);
    (void)fixture.registry.add("Dana's phone", "phone", kDanaPhone, dana.id);
    const auto files = [] {
        std::size_t count = 0;
        std::error_code code;
        // Every person's sessions folder (63b: a member's are in their own).
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator(apogee::harness::apogee_home(), code)) {
            count += entry.is_regular_file() && entry.path().parent_path().filename() == "sessions"
                         ? 1U
                         : 0U;
        }
        return count;
    };
    REQUIRE(fixture.send("POST", "/v1/chat/completions", kDanaPhone, chat("mock", "new")).status ==
            200);
    CHECK(files() == 0);
    REQUIRE(fixture.send("POST", "/v1/chat/completions", kBobPhone, chat("mock", "new")).status ==
            200);
    CHECK(files() >= 1);
}

TEST_CASE("the admin plane previews an add and an access change with dry_run, writing nothing",
          "[httpserver][admin][people][63h]") {
    Fixture fixture;
    const auto listed = [&] { return fixture.send("GET", "/v1/admin/people", kAdminToken).body; };
    const std::string before = listed();

    const HttpResponse previewed =
        fixture.send("POST", "/v1/admin/people", kAdminToken,
                     {{"name", "Dana"}, {"preset", "limited"}, {"dry_run", true}});
    REQUIRE(previewed.status == 200);
    const nlohmann::json dana = parsed(previewed);
    CHECK(dana["dry_run"] == true);
    CHECK(dana["name"] == "Dana");
    CHECK(dana["keeps"] == false);
    CHECK(dana["id"].is_null());
    CHECK(has(dana["words"].get<std::string>(), "Dana"));
    CHECK(has(dana["disk"].get<std::string>(), "Dana"));
    CHECK_FALSE(fixture.people.by_name("Dana").has_value());
    // Refused as the write is.
    CHECK(
        fixture.send("POST", "/v1/admin/people", kAdminToken, {{"name", "bob"}, {"dry_run", true}})
            .status == 409);
    CHECK(
        fixture.send("POST", "/v1/admin/people", kAdminToken, {{"name", "Eve"}, {"dry_run", "yes"}})
            .status == 400);

    const HttpResponse changed =
        fixture.send("PATCH", "/v1/admin/people/Bob", kAdminToken,
                     {{"allow", nlohmann::json::array({"backend:other"})}, {"dry_run", true}});
    REQUIRE(changed.status == 200);
    const nlohmann::json bob = parsed(changed);
    CHECK(bob["dry_run"] == true);
    CHECK(bob["changed"] == true);
    CHECK_FALSE(fixture.people.by_id(fixture.bob.id)->edited);
    // A preview is of access alone: a rename with it is refused.
    CHECK(fixture
              .send("PATCH", "/v1/admin/people/Bob", kAdminToken,
                    {{"name", "Robert"}, {"dry_run", true}})
              .status == 400);
    CHECK(fixture.people.by_id(fixture.bob.id)->name == "Bob");
    CHECK(listed() == before);
}
