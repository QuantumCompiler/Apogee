#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "backends/mock.h"
#include "cli/serve_activity.h"
#include "contracts/config.h"
#include "events/bus.h"
#include "harness/harness.h"
#include "httpserver/activity.h"
#include "httpserver/admin.h"
#include "httpserver/device_auth.h"
#include "httpserver/handler.h"
#include "httpserver/jobs.h"
#include "httpserver/mux.h"
#include "logger/operational.h"
#include "secrets/devices.h"
#include "support/env_guard.h"

/// The owner sees metadata, never contents (62e) -- the user's call, held by
/// a test as the secrets rule is held by `leak_test`. A prompt, an answer, a
/// chat's own name and title, a tool's argument and a question's target are
/// planted, each distinctive; the activity document, every bus event, every
/// log line and `serve activity`'s text and JSON are searched for each, and
/// must hold none.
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

constexpr std::string_view kPrompt = "planted-prompt-violet-otter-4417";
constexpr std::string_view kAnswer = "planted-answer-amber-heron-9023";
constexpr std::string_view kName = "planted-name-cobalt-lynx-3361";
constexpr std::string_view kTitle = "planted-title-scarlet-moth-7702";
constexpr std::string_view kArgument = "planted-argument-jade-finch-5148";
constexpr std::string_view kTarget = "planted-target-ochre-newt-2290";
constexpr std::array kPlanted{kPrompt, kAnswer, kName, kTitle, kArgument, kTarget};

constexpr std::string_view kConfig = R"(
models:
  default: mock
backends:
  mock:
    type: mock
    model: mock-1
)";
constexpr std::string_view kAdminToken = "contents-admin-token-0123456789";
constexpr std::string_view kPhone =
    "apd_dddd2222000000000000000000000000000000000000000000000000000000dd";

void expect_clean(const std::string& surface, const std::string& text) {
    INFO(surface << ":\n" << text);
    for (const std::string_view planted : kPlanted) {
        CHECK(text.find(planted) == std::string::npos);
    }
}

std::string logs_under(const std::filesystem::path& dir) {
    std::string all;
    std::error_code code;
    for (const auto& entry : std::filesystem::directory_iterator{dir, code}) {
        std::ifstream in{entry.path()};
        std::ostringstream out;
        out << in.rdbuf();
        all += out.str();
    }
    return all;
}

struct LoggingOn {
    LoggingOn() {
        apogee::logger::set_enabled(true);
    }

    ~LoggingOn() {
        apogee::logger::set_enabled(false);
    }

    LoggingOn(const LoggingOn&) = delete;
    LoggingOn& operator=(const LoggingOn&) = delete;
    LoggingOn(LoggingOn&&) = delete;
    LoggingOn& operator=(LoggingOn&&) = delete;
};

}  // namespace

TEST_CASE(
    "no prompt, answer, chat name, title, tool argument or question target reaches the "
    "activity, an event, a log line or serve activity",
    "[httpserver][activity][contents][62e]") {
    const apogee::testing::TempDir home{"activity-contents-" +
                                        std::to_string(std::random_device{}())};
    const apogee::testing::EnvGuard guard{"APOGEE_HOME", home.path().string()};
    const std::filesystem::path config = home.path() / "config" / "config.json";
    apogee::secrets::DeviceRegistry registry{apogee::secrets::devices_path(config)};
    const apogee::httpserver::DeviceGate gate{registry, "sha256//pin"};
    (void)registry.add("phone", "phone", kPhone);

    // The model asks to read a file with the planted argument, then to write
    // one whose target is planted (asked, so denied on a served turn), then
    // answers with the planted answer.
    MockProvider::Options options;
    options.backend_name = "mock";
    options.turns = {
        MockTurn{"",
                 {ToolCall{"c1", "read_file", nlohmann::json{{"path", kArgument}}.dump()}},
                 apogee::harness::FinishReason::ToolCalls,
                 {}},
        MockTurn{"",
                 {ToolCall{"c2", "write_file", nlohmann::json{{"path", kTarget}}.dump()}},
                 apogee::harness::FinishReason::ToolCalls,
                 {}},
        MockTurn{std::string{kAnswer}, {}, apogee::harness::FinishReason::Stop, {}}};
    apogee::harness::Harness harness{apogee::harness::parse_config(kConfig, "<test>")};
    harness.register_provider("mock", std::make_shared<MockProvider>(std::move(options)));
    harness.use_default_router();
    ToolRegistry tools;
    Tool read;
    read.name = "read_file";
    read.run = [](std::string_view) { return ToolOutcome{"file body", false}; };
    tools.add(read);
    Tool write;
    write.name = "write_file";
    write.writes = true;
    write.describe_target = [](std::string_view) { return std::string{kTarget}; };
    write.run = [](std::string_view) { return ToolOutcome{"written", false}; };
    tools.add(write);

    apogee::httpserver::HandlerOptions served;
    served.served = {"mock"};
    served.default_backend = "mock";
    served.permission = [](const apogee::agent::GateRequest&) { return Permission::Ask; };
    apogee::httpserver::Handler handler{harness, std::move(served), &tools};
    apogee::httpserver::ActivityTable activity;
    handler.sessions().on_ended([&activity](const std::string& id) { activity.end_session(id); });
    apogee::events::Bus bus;
    apogee::httpserver::JobRegistry jobs{bus};
    apogee::httpserver::AdminOptions admin_options;
    admin_options.config_path = config;
    admin_options.devices = &registry;
    admin_options.activity = &activity;
    apogee::httpserver::AdminHandler admin{admin_options, jobs, bus};
    apogee::httpserver::Mux mux{handler, admin, std::string{kAdminToken}};
    mux.mount_harness(gate);
    mux.mount_activity(activity);

    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    const LoggingOn logging;

    const auto send = [&mux](std::string method, std::string path, std::string_view bearer,
                             const nlohmann::json& body) {
        HttpRequest request;
        request.method = std::move(method);
        request.path = std::move(path);
        request.remote_address = "127.0.0.1";
        if (!bearer.empty()) {
            request.headers["authorization"] = "Bearer " + std::string{bearer};
        }
        if (!body.is_null()) {
            request.body = body.dump();
        }
        return mux.dispatch(request);
    };
    const nlohmann::json ask{{"session_id", "new"},
                             {"messages", {{{"role", "user"}, {"content", kPrompt}}}},
                             {"system", kPrompt}};
    const HttpResponse minted = send("POST", "/v1/chat/completions", kPhone, ask);
    INFO(minted.body);
    REQUIRE(minted.status == 200);
    // The answer came back to the client: the plant is real.
    REQUIRE(minted.body.find(kAnswer) != std::string::npos);
    const std::string session = nlohmann::json::parse(minted.body).at("session_id");

    // The person names the chat, and a model titles it.
    std::optional<apogee::logger::Session> live = handler.sessions().get(session);
    REQUIRE(live.has_value());
    live->custom_name = kName;
    live->title = kTitle;
    handler.sessions().commit(*live);

    // A streamed turn on the same session, held open while the table is read.
    HttpResponse streamed = send("POST", "/v1/chat/completions", kPhone,
                                 {{"session_id", session},
                                  {"stream", true},
                                  {"messages", {{{"role", "user"}, {"content", kPrompt}}}}});
    REQUIRE(streamed.streamed());
    const HttpResponse during = send("GET", "/v1/admin/activity", kAdminToken, nullptr);
    REQUIRE(during.status == 200);
    expect_clean("the activity document, a stream in flight", during.body);
    std::string sse;
    streamed.stream([&sse](std::string_view piece) {
        sse += piece;
        return true;
    });
    streamed.stream = nullptr;

    const HttpResponse after = send("GET", "/v1/admin/activity", kAdminToken, nullptr);
    REQUIRE(after.status == 200);
    const nlohmann::json document = nlohmann::json::parse(after.body);
    // The table did see the turn -- the search is over a real record.
    REQUIRE(document.dump().find("read_file") != std::string::npos);
    expect_clean("the activity document", after.body);

    std::string events;
    while (const auto event = subscription.subscriber().wait_for(std::chrono::milliseconds{20})) {
        events += event->type + " " + event->data.dump() + "\n";
    }
    REQUIRE(events.find("agent.run.completed") != std::string::npos);
    expect_clean("the bus", events);

    const std::string logs = logs_under(apogee::logger::logs_dir());
    REQUIRE_FALSE(logs.empty());
    expect_clean("the log", logs);

    expect_clean("serve activity's text", apogee::commands::render_activity(document));
    const std::optional<nlohmann::json> narrowed =
        apogee::commands::narrow_activity(document, "phone");
    REQUIRE(narrowed.has_value());
    expect_clean("serve activity phone --output-format json", narrowed->dump());
}
