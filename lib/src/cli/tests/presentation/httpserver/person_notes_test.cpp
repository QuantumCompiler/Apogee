#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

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
#include "backends/mock.h"
#include "contracts/config.h"
#include "contracts/layout.h"
#include "embedstore/store.h"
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
#include "tools/toolsets.h"

/// Notes, files and collections per person (63f), through the listener-free
/// mux: one served registry, every member's request bound to their own
/// folders -- a note written under alice's request lands in her root and
/// bob's model cannot read it; a file tool under bob's request reads his
/// own `files/`, never the launch folder; and retrieval reaches a shared
/// collection handed out to him, never one withheld, never alice's own.
namespace {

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
)";
constexpr std::string_view kAdminToken = "admin-token-0123456789";
constexpr std::string_view kOwnerPhone =
    "apd_0000000000000000000000000000000000000000000000000000000000000000";
constexpr std::string_view kAlicePhone =
    "apd_a11c000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kBobPhone =
    "apd_b0b0000000000000000000000000000000000000000000000000000000000001";
constexpr std::string_view kGuestPhone =
    "apd_9e57000000000000000000000000000000000000000000000000000000000001";

bool has(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

MockTurn calls(std::string name, nlohmann::json arguments) {
    ToolCall call;
    call.id = "call-" + name;
    call.name = std::move(name);
    call.arguments = arguments.dump();
    return MockTurn{"", {call}, apogee::harness::FinishReason::ToolCalls, {}};
}

/// The answer that proves what the tool said.
MockTurn echoes() {
    return MockTurn{"RESULT: {{last_tool_result}}", {}, apogee::harness::FinishReason::Stop, {}};
}

std::string read_text(const std::filesystem::path& path) {
    std::ostringstream text;
    text << std::ifstream{path}.rdbuf();
    return text.str();
}

void store_with(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    apogee::embedstore::Store store{path};
    store.replace_source("doc.md", {std::string{text}});
}

struct Fixture {
    apogee::testing::TempDir home{"person-notes-" + std::to_string(std::random_device{}())};
    apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    std::filesystem::path config = home.path() / "config" / "config.json";
    std::filesystem::path launch = home.path() / "launch";
    apogee::harness::Config parsed_config = apogee::harness::parse_config(kConfig, "<test>");
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    apogee::secrets::PeopleRegistry people{apogee::secrets::people_path(config)};
    apogee::httpserver::DeviceGate gate{registry, "sha256//pin", &people};
    std::shared_ptr<MockProvider> mock;
    std::unique_ptr<apogee::harness::Harness> harness;
    apogee::agent::ToolRegistry tools;
    std::unique_ptr<apogee::httpserver::Handler> handler;
    apogee::events::Bus bus;
    std::unique_ptr<apogee::httpserver::JobRegistry> jobs;
    std::unique_ptr<apogee::httpserver::AdminHandler> admin;
    std::unique_ptr<Mux> mux;
    apogee::secrets::Person alice;
    apogee::secrets::Person bob;
    apogee::secrets::Person guest;

    explicit Fixture(std::vector<MockTurn> turns) {
        std::filesystem::create_directories(config.parent_path());
        std::filesystem::create_directories(launch);
        std::ofstream{config} << kConfig;
        MockProvider::Options options;
        options.backend_name = "mock";
        options.turns = std::move(turns);
        mock = std::make_shared<MockProvider>(std::move(options));
        harness = std::make_unique<apogee::harness::Harness>(parsed_config);
        harness->register_provider("mock", mock);
        harness->use_default_router();

        // One served registry, as `serve` builds it: the launch folder its
        // file root, the install's notes.
        apogee::tools::ToolsetOptions toolsets;
        toolsets.fs_root = launch;
        toolsets.working_directory = launch;
        toolsets.config = &parsed_config;
        toolsets.child_processes = false;
        apogee::tools::register_native_toolsets(tools, toolsets);

        apogee::httpserver::HandlerOptions served;
        served.served = {"mock"};
        served.default_backend = "mock";
        served.permission = [](const apogee::agent::GateRequest&) {
            return apogee::agent::Permission::Allow;
        };
        handler =
            std::make_unique<apogee::httpserver::Handler>(*harness, std::move(served), &tools);
        jobs = std::make_unique<apogee::httpserver::JobRegistry>(bus);
        apogee::httpserver::AdminOptions admin_options;
        admin_options.config_path = config;
        admin_options.devices = &registry;
        admin_options.people = &people;
        admin = std::make_unique<apogee::httpserver::AdminHandler>(admin_options, *jobs, bus);
        mux = std::make_unique<Mux>(*handler, *admin, std::string{kAdminToken});
        mux->mount_harness(gate);

        const AppScope access{
            .backends = {"mock"}, .collections = {"handbook"}, .tools = {"read", "edit"}};
        alice = people.add("Alice", "full", access, true);
        bob = people.add("Bob", "full", access, true);
        guest = people.add("Guest", "limited", access, false);
        (void)registry.add("Owner's phone", "phone", kOwnerPhone);
        (void)registry.add("Alice's phone", "phone", kAlicePhone, alice.id);
        (void)registry.add("Bob's phone", "phone", kBobPhone, bob.id);
        (void)registry.add("Guest's phone", "phone", kGuestPhone, guest.id);
    }

    /// One stateless turn as `bearer`, its answer's text.
    std::string ask(std::string_view bearer) {
        HttpRequest out;
        out.method = "POST";
        out.path = "/v1/chat/completions";
        out.remote_address = "127.0.0.1";
        out.headers["host"] = "127.0.0.1:8080";
        out.headers["authorization"] = "Bearer " + std::string{bearer};
        out.body =
            nlohmann::json{{"model", "mock"}, {"messages", {{{"role", "user"}, {"content", "go"}}}}}
                .dump();
        const HttpResponse response = mux->dispatch(out);
        INFO(response.body);
        REQUIRE(response.status == 200);
        const nlohmann::json body = nlohmann::json::parse(response.body);
        return body["choices"][0]["message"]["content"].get<std::string>();
    }
};

}  // namespace

TEST_CASE("a member's note lands in their own root, and another member cannot read it",
          "[httpserver][people][63f]") {
    Fixture fixture{{calls("write_note", {{"key", "plan"}, {"content", "ALICE-NOTE-63F"}}),
                     echoes(), calls("read_note", {{"key", "plan"}}), echoes(),
                     calls("read_note", {{"key", "plan"}}), echoes()}};
    CHECK(has(fixture.ask(kAlicePhone), "saved"));
    const std::filesystem::path hers =
        fixture.home.path() / "people" / fixture.alice.id / "notes" / "plan.txt";
    REQUIRE(std::filesystem::exists(hers));
    CHECK(read_text(hers) == "ALICE-NOTE-63F");
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "notes" / "plan.txt"));

    const std::string bobs = fixture.ask(kBobPhone);
    CHECK_FALSE(has(bobs, "ALICE-NOTE-63F"));
    // The owner's own notes are the install's, as before: not hers either.
    const std::string owners = fixture.ask(kOwnerPhone);
    CHECK_FALSE(has(owners, "ALICE-NOTE-63F"));
}

TEST_CASE("a member's file tools work in their own files folder, never the launch folder",
          "[httpserver][people][63f]") {
    Fixture fixture{{calls("read_file", {{"path", "hello.txt"}}), echoes(),
                     calls("read_file", {{"path", "hello.txt"}}), echoes(),
                     calls("read_file", {{"path", "hello.txt"}}), echoes()}};
    std::ofstream{fixture.launch / "hello.txt"} << "LAUNCH-FOLDER";
    const std::filesystem::path bobs = fixture.home.path() / "people" / fixture.bob.id / "files";
    std::filesystem::create_directories(bobs);
    std::ofstream{bobs / "hello.txt"} << "BOBS-OWN-FILE";
    const std::filesystem::path alices =
        fixture.home.path() / "people" / fixture.alice.id / "files";
    std::filesystem::create_directories(alices);
    std::ofstream{alices / "hello.txt"} << "ALICES-OWN-FILE";

    const std::string bob = fixture.ask(kBobPhone);
    CHECK(has(bob, "BOBS-OWN-FILE"));
    CHECK_FALSE(has(bob, "LAUNCH-FOLDER"));
    CHECK_FALSE(has(bob, "ALICES-OWN-FILE"));
    const std::string alice = fixture.ask(kAlicePhone);
    CHECK(has(alice, "ALICES-OWN-FILE"));
    // The owner's requests keep the launch folder (`tools.fs_root`), as before.
    CHECK(has(fixture.ask(kOwnerPhone), "LAUNCH-FOLDER"));
}

TEST_CASE("a guest keeps nothing: no note and no file tool is offered",
          "[httpserver][people][63f]") {
    Fixture fixture{{calls("write_note", {{"key", "plan"}, {"content", "GUEST"}}), echoes()}};
    const std::string answer = fixture.ask(kGuestPhone);
    CHECK_FALSE(has(answer, "saved"));
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "people" / fixture.guest.id));
    CHECK_FALSE(std::filesystem::exists(fixture.home.path() / "notes" / "plan.txt"));
}

TEST_CASE("retrieval reaches a shared collection handed out, never one withheld or another's own",
          "[httpserver][people][63f]") {
    Fixture fixture{
        {calls("search_documents", {{"query", "salary"}, {"collection", "handbook"}}), echoes(),
         calls("search_documents", {{"query", "salary"}, {"collection", "payroll"}}), echoes(),
         calls("search_documents", {{"query", "salary"}, {"collection", "diary"}}), echoes(),
         calls("list_collections", nlohmann::json::object()), echoes(),
         calls("search_documents", {{"query", "salary"}, {"collection", "diary"}}), echoes()}};
    store_with(fixture.home.path() / "embeddings" / "handbook.db", "HANDBOOK salary policy");
    store_with(fixture.home.path() / "embeddings" / "payroll.db", "PAYROLL salary table");
    store_with(fixture.home.path() / "people" / fixture.alice.id / "embeddings" / "diary.db",
               "ALICE-DIARY salary worries");

    CHECK(has(fixture.ask(kBobPhone), "HANDBOOK"));
    const std::string withheld = fixture.ask(kBobPhone);
    CHECK_FALSE(has(withheld, "PAYROLL"));
    const std::string hers = fixture.ask(kBobPhone);
    CHECK_FALSE(has(hers, "ALICE-DIARY"));
    const std::string listed = fixture.ask(kBobPhone);
    CHECK(has(listed, "handbook"));
    CHECK_FALSE(has(listed, "payroll"));
    CHECK_FALSE(has(listed, "diary"));
    // Nor the owner: a member's own collection is never retrieved for them.
    CHECK_FALSE(has(fixture.ask(kOwnerPhone), "ALICE-DIARY"));
}
