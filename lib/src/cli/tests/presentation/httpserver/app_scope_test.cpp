#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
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
#include "httpserver/admin.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "secrets/devices.h"
#include "secrets/grants.h"
#include "secrets/people.h"
#include "support/env_guard.h"

/// An app held to its scope on the inference plane (59f), through the
/// listener-free mux: the backends it may name, the tools it is offered, the
/// retrieval withheld from it, the sessions it may see -- and a stock client
/// unchanged beside it.
namespace {

using apogee::agent::Permission;
using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::ToolCall;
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
constexpr std::string_view kAppA =
    "apa_aaaa0000000000000000000000000000000000000000000000000000000000aa";
constexpr std::string_view kAppB =
    "apa_bbbb0000000000000000000000000000000000000000000000000000000000bb";
constexpr std::string_view kPhone =
    "apd_cccc0000000000000000000000000000000000000000000000000000000000cc";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

MockTurn says(std::string text) {
    return MockTurn{std::move(text), {}, apogee::harness::FinishReason::Stop, {}};
}

struct Fixture {
    apogee::testing::TempDir home{"app-scope-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    // No one in it until a test adds them (63d): the gate reads as before.
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin", &people};
    std::shared_ptr<MockProvider> mock;
    std::shared_ptr<MockProvider> other;
    std::unique_ptr<apogee::harness::Harness> harness;
    ToolRegistry tools;
    std::vector<std::string> wrote;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;

    explicit Fixture(std::vector<MockTurn> turns = {says("mock response")},
                     apogee::httpserver::HandlerOptions served = {},
                     Permission write_level = Permission::Ask) {
        const auto provider = [&](const char* name, std::vector<MockTurn> script) {
            MockProvider::Options options;
            options.backend_name = name;
            options.turns = std::move(script);
            return std::make_shared<MockProvider>(std::move(options));
        };
        mock = provider("mock", turns);
        other = provider("other", turns);
        harness = std::make_unique<apogee::harness::Harness>(
            apogee::harness::parse_config(kConfig, "<test>"));
        harness->register_provider("mock", mock);
        harness->register_provider("other", other);
        harness->use_default_router();

        Tool read;
        read.name = "read_file";
        read.run = [](std::string_view) { return ToolOutcome{"contents", false}; };
        tools.add(read);
        Tool write;
        write.name = "write_file";
        write.writes = true;
        write.describe_target = [](std::string_view) { return std::string{"out.txt"}; };
        write.run = [this](std::string_view arguments) {
            wrote.emplace_back(arguments);
            return ToolOutcome{"written", false};
        };
        tools.add(write);

        served.served = {"mock", "other"};
        served.default_backend = "mock";
        served.permission = [write_level](const apogee::agent::GateRequest& request) {
            return request.tool == "write_file" ? write_level : Permission::Ask;
        };
        handler =
            std::make_unique<apogee::httpserver::Handler>(*harness, std::move(served), &tools);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config;
        admin_options.devices = &registry;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        mux = std::make_unique<Mux>(*handler, *admin, std::string{kAdminToken});
        mux->mount_harness(gate);

        AppScope only_mock;
        only_mock.backends = {"mock"};
        (void)registry.add("phone", "phone", kPhone);
        (void)registry.add_app("portfolio", "this machine", only_mock, kAppA);
        (void)registry.add_app("notes", "this machine", only_mock, kAppB);
    }

    void widen(const std::vector<std::string>& backends, const std::vector<std::string>& classes) {
        AppScope scope;
        scope.backends = backends;
        scope.tools = classes;
        REQUIRE(registry.set_scope("portfolio", scope));
    }
};

HttpRequest request(std::string method, std::string path, std::string_view bearer = {},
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
    return out;
}

nlohmann::json chat(std::string_view model, std::string_view text = "hello") {
    nlohmann::json body{{"messages", {{{"role", "user"}, {"content", std::string{text}}}}}};
    if (!model.empty()) {
        body["model"] = std::string{model};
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

std::string answer(const HttpResponse& response) {
    return parsed(response)["choices"][0]["message"]["content"].get<std::string>();
}

}  // namespace

TEST_CASE("an app lists and reaches its own backends, and is refused the rest by name",
          "[httpserver][app_scope][59f]") {
    Fixture fixture;
    CHECK(model_backends(fixture.mux->dispatch(request("GET", "/v1/models", kAppA))) ==
          std::vector<std::string>{"mock"});
    CHECK(model_backends(fixture.mux->dispatch(request("GET", "/v1/models"))) ==
          std::vector<std::string>{"mock", "other"});

    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("mock")))
              .status == 200);
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat(""))).status ==
          200);
    const HttpResponse refused =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("other")));
    CHECK(refused.status == 403);
    const nlohmann::json error = parsed(refused)["error"];
    CHECK(error["type"] == "scope_refused");
    const std::string message = error["message"].get<std::string>();
    CHECK(has(message, "'other'"));
    CHECK(has(message, "portfolio"));
    CHECK(has(message, "apps scope portfolio --allow backend:other"));
    // The same words whether or not the backend exists.
    const nlohmann::json absent = parsed(fixture.mux->dispatch(
        request("POST", "/v1/chat/completions", kAppA, chat("nowhere"))))["error"];
    CHECK(absent["type"] == "scope_refused");

    HttpRequest rerank = request("POST", "/v1/chat/completions", kAppA, chat("mock"));
    rerank.query["rerank"] = "other";
    CHECK(fixture.mux->dispatch(rerank).status == 403);
    CHECK(fixture.mux
              ->dispatch(
                  request("POST", "/v1/completions", kAppA, {{"model", "other"}, {"prompt", "x"}}))
              .status == 403);
    CHECK(fixture.other->requests().empty());

    // A stock client is unchanged: no bearer, or a dummy key.
    CHECK(
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", {}, chat("other"))).status ==
        200);
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", "sk-dummy", chat("other")))
              .status == 200);
}

TEST_CASE("a scope change applies at the next request", "[httpserver][app_scope][59f]") {
    Fixture fixture;
    REQUIRE(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("other")))
                .status == 403);
    fixture.widen({"mock", "other"}, {});
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("other")))
              .status == 200);
    fixture.widen({"mock"}, {});
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("other")))
              .status == 403);
}

TEST_CASE("an app is offered its classes' tools alone, and a granted class runs unasked",
          "[httpserver][app_scope][59f]") {
    Fixture none{{says("{{tool_names}}")}};
    CHECK(answer(none.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("mock"))))
              .empty());
    // A device, the person's, keeps every tool.
    CHECK(answer(none.mux->dispatch(request("POST", "/v1/chat/completions", kPhone,
                                            chat("mock")))) == "read_file,write_file");

    Fixture read{{says("{{tool_names}}")}};
    read.widen({"mock"}, {"read"});
    CHECK(answer(read.mux->dispatch(
              request("POST", "/v1/chat/completions", kAppA, chat("mock")))) == "read_file");

    const auto write_call = [] {
        return MockTurn{"",
                        {ToolCall{"c1", "write_file", R"({"path":"out.txt"})"}},
                        apogee::harness::FinishReason::ToolCalls,
                        {}};
    };
    // Where the config says ask, a granted write runs without asking.
    Fixture asks{{write_call(), says("{{last_tool_result}}")}};
    asks.widen({"mock"}, {"write"});
    CHECK(answer(asks.mux->dispatch(
              request("POST", "/v1/chat/completions", kAppA, chat("mock")))) == "written");
    CHECK(asks.wrote.size() == 1);
    // Where it says deny, deny wins.
    Fixture denies{{write_call(), says("{{last_tool_result}}")}, {}, Permission::Deny};
    denies.widen({"mock"}, {"write"});
    const std::string refused =
        answer(denies.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("mock"))));
    CHECK(refused != "written");
    CHECK(denies.wrote.empty());
}

TEST_CASE("a server-wide collection outside the scope is withheld, and said",
          "[httpserver][app_scope][59f]") {
    apogee::httpserver::HandlerOptions options;
    options.rag_collection = "notes";
    options.rag_source = apogee::commands::RagSource::Flag;
    Fixture fixture{{says("mock response")}, options};
    const HttpResponse withheld =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, chat("mock")));
    REQUIRE(withheld.status == 200);
    CHECK(withheld.headers.at("Apogee-Scope-Withheld") == "rag:notes");
    // A stock client has no scope to withhold anything by.
    const HttpResponse stock =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", {}, chat("mock")));
    CHECK_FALSE(stock.headers.contains("Apogee-Scope-Withheld"));
}

TEST_CASE("a session belongs to whoever minted it", "[httpserver][app_scope][59f]") {
    Fixture fixture{{says("one"), says("two"), says("three")}};
    nlohmann::json body = chat("mock", "my resume text");
    body["session_id"] = "new";
    const HttpResponse minted =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, body));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();

    const auto ids = [&](std::string_view bearer) {
        std::vector<std::string> out;
        const nlohmann::json listed =
            parsed(fixture.mux->dispatch(request("GET", "/v1/sessions", bearer)));
        for (const nlohmann::json& entry : listed["data"]) {
            out.push_back(entry["session_id"].get<std::string>());
        }
        return out;
    };
    CHECK(ids(kAppA) == std::vector<std::string>{id});
    CHECK(ids(kAppB).empty());
    CHECK(ids({}).empty());
    CHECK(ids(kPhone) == std::vector<std::string>{id});

    const HttpResponse other = fixture.mux->dispatch(request("GET", "/v1/sessions/" + id, kAppB));
    CHECK(other.status == 404);
    CHECK(parsed(other)["error"]["type"] == "session_not_found");
    CHECK(fixture.mux->dispatch(request("GET", "/v1/sessions/" + id)).status == 404);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/sessions/" + id, kAppA)).status == 200);
    nlohmann::json next = chat("mock", "more");
    next["session_id"] = id;
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppB, next)).status ==
          404);
    CHECK(fixture.mux->dispatch(request("DELETE", "/v1/sessions/" + id, kAppB)).status == 404);
    CHECK(fixture.mux->dispatch(request("DELETE", "/v1/sessions/" + id, kAppA)).status == 204);
}

TEST_CASE("an Apogee bearer is resolved on every plane; any other stays anonymous",
          "[httpserver][app_scope][59f]") {
    Fixture fixture;
    // Under --devices-only both kinds are admitted, anonymous is not.
    fixture.mux->set_devices_only(true);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", kAppA)).status == 200);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", kPhone)).status == 200);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models")).status == 401);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", "sk-dummy")).status == 401);
    // An app is admitted to the harness plane as a device is.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/harness/device", kAppA)).status == 200);

    // On an open plane a revoked app is 401, never quietly anonymous.
    fixture.mux->set_devices_only(false);
    REQUIRE(fixture.registry.revoke("portfolio"));
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", kAppA)).status == 401);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", "apd_unknown")).status == 401);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/models", "sk-dummy")).status == 200);
    // A token in the query string is never read.
    HttpRequest query = request("GET", "/v1/models");
    query.query["token"] = std::string{kAppB};
    CHECK(model_backends(fixture.mux->dispatch(query)) ==
          std::vector<std::string>{"mock", "other"});
}

TEST_CASE("a stock client gets the same answers with apps paired as without",
          "[httpserver][app_scope][conformance][59f]") {
    Fixture paired;
    Fixture none;
    REQUIRE(none.registry.revoke("portfolio"));
    REQUIRE(none.registry.revoke("notes"));
    REQUIRE(none.registry.revoke("phone"));
    for (const std::string_view bearer : {std::string_view{}, std::string_view{"sk-dummy"}}) {
        for (const char* path : {"/v1/models", "/v1/model/status", "/health", "/v1/sessions"}) {
            const HttpResponse with = paired.mux->dispatch(request("GET", path, bearer));
            const HttpResponse without = none.mux->dispatch(request("GET", path, bearer));
            INFO(path);
            CHECK(with.status == without.status);
            CHECK(with.body == without.body);
            CHECK(with.headers == without.headers);
        }
        const auto strip = [](nlohmann::json body) {
            body.erase("id");
            body.erase("created");
            return body;
        };
        const HttpResponse with =
            paired.mux->dispatch(request("POST", "/v1/chat/completions", bearer, chat("other")));
        const HttpResponse without =
            none.mux->dispatch(request("POST", "/v1/chat/completions", bearer, chat("other")));
        CHECK(with.status == without.status);
        CHECK(strip(parsed(with)) == strip(parsed(without)));
        CHECK(with.headers == without.headers);
        const HttpResponse bad =
            paired.mux->dispatch(request("POST", "/v1/chat/completions", bearer, chat("nowhere")));
        const HttpResponse bad_without =
            none.mux->dispatch(request("POST", "/v1/chat/completions", bearer, chat("nowhere")));
        CHECK(bad.status == bad_without.status);
        CHECK(bad.body == bad_without.body);
    }
}

TEST_CASE("an app offers its own tools only where its scope grants tools:client",
          "[httpserver][app_scope][60c]") {
    const MockTurn search{"",
                          {ToolCall{"call_1", "search_postings", "{}"}},
                          apogee::harness::FinishReason::ToolCalls,
                          {}};
    const auto with_tools = [](nlohmann::json body) {
        body["tools"] = nlohmann::json::array(
            {{{"type", "function"}, {"function", {{"name", "search_postings"}}}}});
        return body;
    };
    // Withheld (`--deny tools:client`): the declaration refused on this door.
    Fixture withheld{{search}};
    const HttpResponse refused = withheld.mux->dispatch(
        request("POST", "/v1/chat/completions", kAppA, with_tools(chat("mock"))));
    CHECK(refused.status == 403);
    CHECK(parsed(refused)["error"]["type"] == "scope_refused");
    CHECK(has(parsed(refused)["error"]["message"].get<std::string>(), "tools:client"));
    CHECK(withheld.mock->turn_count() == 0);

    // Granted: handed back, with the app named as the tools' origin.
    Fixture granted{{search}};
    granted.widen({"mock"}, {"client"});
    const HttpResponse handed = granted.mux->dispatch(
        request("POST", "/v1/chat/completions", kAppA, with_tools(chat("mock"))));
    REQUIRE(handed.status == 200);
    CHECK(parsed(handed)["choices"][0]["finish_reason"] == "tool_calls");
    // The open plane, with no credential, may send tools too: nothing runs.
    Fixture open{{search}};
    CHECK(open.mux->dispatch(request("POST", "/v1/chat/completions", {}, with_tools(chat("mock"))))
              .status == 200);
}

TEST_CASE("one app's paused session is another app's 404", "[httpserver][app_scope][60c]") {
    const MockTurn search{"",
                          {ToolCall{"call_1", "search_postings", "{}"}},
                          apogee::harness::FinishReason::ToolCalls,
                          {}};
    Fixture fixture{{search, says("done")}};
    fixture.widen({"mock"}, {"client"});
    nlohmann::json body = chat("mock");
    body["session_id"] = "new";
    body["tools"] = nlohmann::json::array(
        {{{"type", "function"}, {"function", {{"name", "search_postings"}}}}});
    const HttpResponse paused =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, body));
    REQUIRE(paused.status == 200);
    const std::string id = parsed(paused)["session_id"].get<std::string>();
    nlohmann::json answer_it{
        {"session_id", id},
        {"messages", {{{"role", "tool"}, {"tool_call_id", "call_1"}, {"content", "x"}}}}};
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppB, answer_it)).status ==
          404);
    const nlohmann::json listed =
        parsed(fixture.mux->dispatch(request("GET", "/v1/sessions", kAppB)));
    CHECK(listed["data"].empty());
    CHECK(fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, answer_it)).status ==
          200);
}

TEST_CASE("a session stays its app's through a rename", "[httpserver][app_scope][62h]") {
    Fixture fixture{{says("one"), says("two")}};
    nlohmann::json body = chat("mock", "my resume text");
    body["session_id"] = "new";
    const HttpResponse minted =
        fixture.mux->dispatch(request("POST", "/v1/chat/completions", kAppA, body));
    REQUIRE(minted.status == 200);
    const std::string id = parsed(minted)["session_id"].get<std::string>();
    REQUIRE(fixture.registry.rename("portfolio", "job-hunter", "app").outcome ==
            apogee::secrets::RenameOutcome::Renamed);
    // The token still works, and the session is still its own alone.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/sessions/" + id, kAppA)).status == 200);
    CHECK(fixture.mux->dispatch(request("GET", "/v1/sessions/" + id, kAppB)).status == 404);
    // A new app given the old name is not the old app: the name is held.
    CHECK(fixture.registry.rename("notes", "portfolio", "app").outcome ==
          apogee::secrets::RenameOutcome::Taken);
}

TEST_CASE("the pairings and rename routes answer through the mux, and no route mints a code",
          "[httpserver][admin][devices][62h]") {
    Fixture fixture;
    const auto minted = fixture.registry.begin_pairing("ABCDE-FGHJK", "SECRETSECRETSECRET", "");
    const HttpResponse listed =
        fixture.mux->dispatch(request("GET", "/v1/admin/pairings", kAdminToken));
    REQUIRE(listed.status == 200);
    CHECK(parsed(listed)["data"][0]["id"] == minted.id);
    CHECK(listed.body.find("ABCDE") == std::string::npos);
    // A device's token opens no admin route.
    CHECK(fixture.mux->dispatch(request("GET", "/v1/admin/pairings", kPhone)).status == 401);
    const HttpResponse renamed =
        fixture.mux->dispatch(request("POST", "/v1/admin/apps/rename", kAdminToken,
                                      {{"name", "notes"}, {"new_name", "journal"}}));
    REQUIRE(renamed.status == 200);
    CHECK(parsed(renamed)["name"] == "journal");
    CHECK(fixture.mux
              ->dispatch(request("POST", "/v1/admin/devices/rename", kAdminToken,
                                 {{"name", "phone"}, {"new_name", "iPhone"}}))
              .status == 200);
    const HttpResponse cancelled =
        fixture.mux->dispatch(request("DELETE", "/v1/admin/pairings/" + minted.id, kAdminToken));
    REQUIRE(cancelled.status == 200);
    CHECK(parsed(cancelled)["state"] == "cancelled");
    CHECK(fixture.mux->dispatch(request("DELETE", "/v1/admin/pairings", kAdminToken)).status ==
          200);
    // Nothing mints a code over HTTP, under any path a client might try.
    const auto before = fixture.registry.pairings().size();
    for (const auto& [method, path] :
         std::vector<std::pair<std::string, std::string>>{{"POST", "/v1/admin/pairings"},
                                                          {"PUT", "/v1/admin/pairings"},
                                                          {"POST", "/v1/admin/devices/pair"},
                                                          {"POST", "/v1/admin/apps/pair"},
                                                          {"POST", "/v1/admin/pairings/new"}}) {
        INFO(method << " " << path);
        const HttpResponse tried = fixture.mux->dispatch(request(method, path, kAdminToken));
        CHECK((tried.status == 404 || tried.status == 405));
    }
    CHECK(fixture.registry.pairings().size() == before);
}

TEST_CASE("a device's person's own always answers an ask, and never a deny",
          "[httpserver][app_scope][63d]") {
    const auto write_call = [] {
        return MockTurn{"",
                        {ToolCall{"c1", "write_file", R"({"path":"out.txt"})"}},
                        apogee::harness::FinishReason::ToolCalls,
                        {}};
    };
    const auto served = [&](Fixture& fixture, std::string_view bearer) {
        fixture.handler->set_grants_config(fixture.config);
        return answer(
            fixture.mux->dispatch(request("POST", "/v1/chat/completions", bearer, chat("mock"))));
    };
    // The owner's phone, nobody to ask: denied, as before.
    Fixture asks{{write_call(), says("{{last_tool_result}}")}};
    CHECK(served(asks, kPhone) != "written");
    CHECK(asks.wrote.empty());
    // With the owner's own `always` for it, given on another device: runs.
    Fixture owners{{write_call(), says("{{last_tool_result}}")}};
    {
        apogee::secrets::GrantsStore mine{apogee::secrets::grants_path(owners.config, "owner")};
        (void)mine.add_tool("write_file");
    }
    CHECK(served(owners, kPhone) == "written");
    CHECK(owners.wrote.size() == 1);

    // A member whose access offers writing: offered, never consented -- and
    // their own grant answers it; another member's never does.
    constexpr std::string_view kBobPhone =
        "apd_b0b0000000000000000000000000000000000000000000000000000000063d1";
    const auto with_bob = [&](Fixture& fixture) {
        const apogee::secrets::Person bob = fixture.people.add(
            "Bob", "family", AppScope{.backends = {"mock"}, .tools = {"write"}}, true);
        const apogee::secrets::Person carol = fixture.people.add(
            "Carol", "family", AppScope{.backends = {"mock"}, .tools = {"write"}}, true);
        (void)fixture.registry.add("Bob's phone", "phone", kBobPhone, bob.id);
        apogee::secrets::GrantsStore hers{apogee::secrets::grants_path(fixture.config, carol.id)};
        (void)hers.add_tool("write_file");
        return bob;
    };
    Fixture member{{write_call(), says("{{last_tool_result}}")}};
    (void)with_bob(member);
    const std::string refused = served(member, kBobPhone);
    CHECK(has(refused, "denied"));
    CHECK(member.wrote.empty());
    Fixture granted{{write_call(), says("{{last_tool_result}}")}};
    const apogee::secrets::Person bob = with_bob(granted);
    {
        apogee::secrets::GrantsStore his{apogee::secrets::grants_path(granted.config, bob.id)};
        (void)his.add_tool("write_file");
    }
    // A member's file tools are their own, working in their own folder (63f).
    const std::string ran = served(granted, kBobPhone);
    CHECK_FALSE(has(ran, "denied"));
    CHECK(has(ran, "content is required"));  // reached the tool itself

    // The config's deny stands over any grant.
    Fixture denies{{write_call(), says("{{last_tool_result}}")}, {}, Permission::Deny};
    {
        apogee::secrets::GrantsStore mine{apogee::secrets::grants_path(denies.config, "owner")};
        (void)mine.add_tool("write_file");
    }
    CHECK(served(denies, kPhone) != "written");
    CHECK(denies.wrote.empty());
}
