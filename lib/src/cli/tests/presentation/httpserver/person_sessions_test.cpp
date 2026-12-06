#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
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
#include "tasks/ledger.h"
#include "tasks/task.h"

/// Sessions carry their person (63b), through the listener-free mux: the
/// two-bearer probe -- a member's session listed, read, continued and
/// deleted by its person alone, every other caller's answer the 404 of an id
/// that does not exist -- the file in the person's own folder, `0600`, with
/// its `person`; the owner ending a member's live session; the anonymous
/// bucket in the owner's folder; and an app's sessions under its person.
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

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

MockTurn says(std::string text) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, {}};
}

struct Fixture {
    apogee::testing::TempDir home{"person-sessions-" + std::to_string(std::random_device{}())};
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

nlohmann::json parsed(const HttpResponse& response) {
    const nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    REQUIRE_FALSE(body.is_discarded());
    return body;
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

namespace {

constexpr std::string_view kAlicePhone =
    "apd_a11c000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kAliceApp =
    "apa_a11c000000000000000000000000000000000000000000000000000000000002";

[[nodiscard]] bool private_file(const std::filesystem::path& path) {
    const std::filesystem::perms mode =
        std::filesystem::status(path).permissions() & std::filesystem::perms::mask;
    return (mode & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
           std::filesystem::perms::none;
}

nlohmann::json says_to(std::string_view text, std::string_view session) {
    return nlohmann::json{{"model", "mock"},
                          {"session_id", std::string{session}},
                          {"messages", {{{"role", "user"}, {"content", std::string{text}}}}}};
}

/// The 404 an id that does not exist gets, with the id taken out: what any
/// caller but the session's person is answered.
nlohmann::json not_found_shape(const HttpResponse& response, std::string_view id) {
    std::string body = response.body;
    for (std::size_t at = body.find(id); at != std::string::npos; at = body.find(id)) {
        body.replace(at, id.size(), "<id>");
    }
    return nlohmann::json::parse(body);
}

}  // namespace

TEST_CASE("the two-bearer probe: a member's session is theirs alone, every other answer 404",
          "[httpserver][people][63b]") {
    Fixture fixture{{says("one"), says("two"), says("three"), says("four"), says("five")}};
    const apogee::secrets::Person alice =
        fixture.people.add("Alice", "family", AppScope{.backends = {"mock"}}, true);
    (void)fixture.registry.add("Alice's phone", "phone", kAlicePhone, alice.id);

    const HttpResponse minted = fixture.send("POST", "/v1/chat/completions", kAlicePhone,
                                             says_to("ALICE-PRIVATE-63B", "new"));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();

    // On disk: in her own folder, with her person, private.
    const std::filesystem::path file =
        fixture.home.path() / "people" / alice.id / "sessions" / (id + ".json");
    REQUIRE(std::filesystem::exists(file));
    CHECK(nlohmann::json::parse(std::ifstream{file}).value("person", "") == alice.id);
#if !defined(_WIN32)
    CHECK(private_file(file));
    CHECK(private_file(fixture.home.path() / "people" / alice.id));
#endif
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "sessions" / (id + ".json")));
    const std::string before = [&] {
        std::ostringstream text;
        text << std::ifstream{file}.rdbuf();
        return text.str();
    }();

    // Bob: listed nothing, and each of get, continue and delete the same 404
    // an id that does not exist gets.
    const std::string absent = "20261206-000000-ffff";
    const nlohmann::json nothing =
        not_found_shape(fixture.send("GET", "/v1/sessions/" + absent, kBobPhone), absent);
    CHECK(session_ids(fixture, kBobPhone).empty());
    const HttpResponse get = fixture.send("GET", "/v1/sessions/" + id, kBobPhone);
    CHECK(get.status == 404);
    CHECK(not_found_shape(get, id) == nothing);
    const HttpResponse turn =
        fixture.send("POST", "/v1/chat/completions", kBobPhone, says_to("bob: injected", id));
    CHECK(turn.status == 404);
    CHECK(not_found_shape(turn, id) ==
          not_found_shape(fixture.send("POST", "/v1/chat/completions", kBobPhone,
                                       says_to("bob: injected", absent)),
                          absent));
    const HttpResponse gone = fixture.send("DELETE", "/v1/sessions/" + id, kBobPhone);
    CHECK(gone.status == 404);
    CHECK(not_found_shape(gone, id) ==
          not_found_shape(fixture.send("DELETE", "/v1/sessions/" + absent, kBobPhone), absent));

    // Alice's transcript is as she left it, and still hers.
    std::ostringstream after;
    after << std::ifstream{file}.rdbuf();
    CHECK(after.str() == before);
    const HttpResponse hers = fixture.send("GET", "/v1/sessions/" + id, kAlicePhone);
    REQUIRE(hers.status == 200);
    CHECK(has(hers.body, "ALICE-PRIVATE-63B"));
    CHECK_FALSE(has(hers.body, "bob: injected"));
    CHECK(session_ids(fixture, kAlicePhone) == std::vector<std::string>{id});
    REQUIRE(
        fixture.send("POST", "/v1/chat/completions", kAlicePhone, says_to("again", id)).status ==
        200);
    REQUIRE(fixture.send("DELETE", "/v1/sessions/" + id, kAlicePhone).status == 204);
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kAlicePhone).status == 404);
    // Ending it never deletes her transcript.
    CHECK(std::filesystem::exists(file));
}

TEST_CASE("the owner may end a member's live session, and still never reads it",
          "[httpserver][people][63b]") {
    Fixture fixture{{says("one")}};
    const apogee::secrets::Person alice =
        fixture.people.add("Alice", "family", AppScope{.backends = {"mock"}}, true);
    (void)fixture.registry.add("Alice's phone", "phone", kAlicePhone, alice.id);
    const HttpResponse minted = fixture.send("POST", "/v1/chat/completions", kAlicePhone,
                                             says_to("ALICE-PRIVATE-63B", "new"));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();

    CHECK(session_ids(fixture, kOwnerPhone).empty());
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kOwnerPhone).status == 404);
    const HttpResponse ended = fixture.send("DELETE", "/v1/sessions/" + id, kOwnerPhone);
    CHECK(ended.status == 204);
    CHECK(ended.body.empty());
    CHECK(fixture.send("GET", "/v1/sessions/" + id, kAlicePhone).status == 404);
    CHECK(std::filesystem::exists(fixture.home.path() / "people" / alice.id / "sessions" /
                                  (id + ".json")));
    // Bob may not, though: another member's is not there for him.
    const HttpResponse again =
        fixture.send("POST", "/v1/chat/completions", kAlicePhone, says_to("new one", "new"));
    REQUIRE(again.status == 200);
    const std::string second = parsed(again)["session_id"].get<std::string>();
    CHECK(fixture.send("DELETE", "/v1/sessions/" + second, kBobPhone).status == 404);
}

TEST_CASE(
    "an anonymous caller's sessions stay in the owner's folder with no person, and an "
    "app's are its person's",
    "[httpserver][people][63b]") {
    Fixture fixture{{says("one"), says("two")}};
    const HttpResponse anonymous =
        fixture.send("POST", "/v1/chat/completions", {}, says_to("open plane", "new"));
    REQUIRE(anonymous.status == 200);
    const std::string open_id = parsed(anonymous)["session_id"].get<std::string>();
    const std::filesystem::path open_file = fixture.home.path() / "sessions" / (open_id + ".json");
    REQUIRE(std::filesystem::exists(open_file));
    CHECK_FALSE(nlohmann::json::parse(std::ifstream{open_file}).contains("person"));
    CHECK(session_ids(fixture, kBobPhone).empty());
    CHECK(fixture.send("GET", "/v1/sessions/" + open_id, kBobPhone).status == 404);

    const apogee::secrets::Person alice =
        fixture.people.add("Alice", "family", AppScope{.backends = {"mock"}}, true);
    (void)fixture.registry.add("Alice's phone", "phone", kAlicePhone, alice.id);
    (void)fixture.registry.add_app("tasker", "Alice's phone", AppScope{.backends = {"mock"}},
                                   kAliceApp, alice.id);
    const HttpResponse app =
        fixture.send("POST", "/v1/chat/completions", kAliceApp, says_to("from the app", "new"));
    REQUIRE(app.status == 200);
    const std::string app_id = parsed(app)["session_id"].get<std::string>();
    CHECK(std::filesystem::exists(fixture.home.path() / "people" / alice.id / "sessions" /
                                  (app_id + ".json")));
}

TEST_CASE(
    "with no members, a served session is written exactly as before, and no people folder "
    "appears",
    "[httpserver][people][63b]") {
    Fixture fixture{{says("one")}};
    const HttpResponse minted =
        fixture.send("POST", "/v1/chat/completions", kOwnerPhone, says_to("mine", "new"));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();
    const std::filesystem::path file = fixture.home.path() / "sessions" / (id + ".json");
    REQUIRE(std::filesystem::exists(file));
    CHECK_FALSE(nlohmann::json::parse(std::ifstream{file}).contains("person"));
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "people"));
}

TEST_CASE("the admin plane answers a member's tasks as metadata, never their goal",
          "[httpserver][people][63b]") {
    Fixture fixture;
    const apogee::secrets::Person alice =
        fixture.people.add("Alice", "family", AppScope{.backends = {"mock"}}, true);
    apogee::tasks::Task mine;
    mine.id = "task-20261206-090000";
    mine.goal = "OWNER-GOAL";
    mine.created_at = mine.updated_at = "2026-12-06T09:00:00Z";
    REQUIRE(apogee::tasks::save_task(apogee::harness::tasks_dir(), mine).empty());
    apogee::tasks::Task hers;
    hers.id = "task-20261206-100000";
    hers.goal = "ALICE-GOAL-63B";
    hers.plan = "ALICE-PLAN-63B";
    hers.policy.started_by = alice.id;
    hers.created_at = hers.updated_at = "2026-12-06T10:00:00Z";
    REQUIRE(apogee::harness::seed_person(alice.id).ok());
    REQUIRE(apogee::tasks::save_task(apogee::harness::tasks_dir_of(alice.id), hers).empty());

    const HttpResponse listed = fixture.send("GET", "/v1/admin/tasks", kAdminToken);
    REQUIRE(listed.status == 200);
    const nlohmann::json body = parsed(listed);
    REQUIRE(body["data"].size() == 1);
    CHECK(body["data"][0]["goal"] == "OWNER-GOAL");
    REQUIRE(body["members"].size() == 1);
    CHECK(body["members"][0]["object"] == "task.meta");
    CHECK(body["members"][0]["id"] == hers.id);
    CHECK(body["members"][0]["person"] == alice.id);
    CHECK(body["members"][0]["person_name"] == "Alice");
    CHECK_FALSE(has(listed.body, "ALICE-GOAL-63B"));
    CHECK_FALSE(has(listed.body, "ALICE-PLAN-63B"));

    const HttpResponse one = fixture.send("GET", "/v1/admin/tasks/" + hers.id, kAdminToken);
    REQUIRE(one.status == 200);
    CHECK(parsed(one)["object"] == "task.meta");
    CHECK_FALSE(has(one.body, "ALICE-GOAL-63B"));
    CHECK(fixture.send("GET", "/v1/admin/tasks/task-20261206-110000", kAdminToken).status == 404);
}
