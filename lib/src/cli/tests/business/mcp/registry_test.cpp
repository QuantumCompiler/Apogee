#include "mcp/registry.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "agent/tool.h"
#include "events/bus.h"
#include "support/fake_mcp_server.h"

/// The registry over the fleet: skipped never fatal, progress before the
/// dial, the tail on one line, and the tools in the loop's own registry.
namespace {

using apogee::mcp::Registry;
using apogee::mcp::RegistryOptions;
using apogee::mcp::ServerSpec;
using apogee::mcp::ServerStatus;

struct Run {
    std::vector<std::string> lines;
    std::vector<std::shared_ptr<apogee::testing::FakeMcpTransport>> made;
    Registry registry;

    explicit Run(std::vector<ServerSpec> servers,
                 std::chrono::milliseconds connect_timeout = std::chrono::seconds{5}) {
        RegistryOptions options;
        options.status = [this](std::string_view line) { lines.emplace_back(line); };
        options.connect_timeout = connect_timeout;
        options.call_timeout = std::chrono::seconds{2};
        options.spawn = apogee::testing::fake_fleet(&made);
        registry.connect_all(std::move(servers), options);
    }

    [[nodiscard]] const ServerStatus* status_of(std::string_view name) const {
        static ServerStatus none;
        for (const ServerStatus& status : registry.status()) {
            if (status.name == name) {
                none = status;
                return &none;
            }
        }
        return nullptr;
    }
};

ServerSpec server(std::string name, std::string command, bool enabled = true) {
    ServerSpec spec;
    spec.name = std::move(name);
    spec.command = std::move(command);
    spec.enabled = enabled;
    return spec;
}

}  // namespace

TEST_CASE("every personality is handled: connected, skipped, timed out -- never fatal",
          "[mcp][registry][fleet]") {
    const auto started = std::chrono::steady_clock::now();
    const Run run{{server("well", "well"), server("chatty", "chatty"), server("dying", "dying"),
                   server("slow", "slow"), server("junky", "malformed"),
                   server("off", "well", false), server("gone", "missing"), server("blank", "")},
                  std::chrono::milliseconds{400}};
    // The whole fleet, slow one included, well under what a timeout per
    // server would cost if a dead one waited it out.
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds{5});
    CHECK(run.registry.connected_count() == 3);  // well, chatty, junky

    REQUIRE(run.status_of("well") != nullptr);
    CHECK(run.status_of("well")->connected);
    CHECK(run.status_of("well")->protocol_version == "2025-03-26");
    CHECK(run.status_of("well")->tools == std::vector<std::string>{"echo", "write"});
    CHECK(run.status_of("chatty")->connected);
    CHECK_FALSE(run.status_of("dying")->connected);
    CHECK(run.status_of("dying")->error.find("fatal: could not reach upstream") !=
          std::string::npos);
    CHECK_FALSE(run.status_of("slow")->connected);
    CHECK(run.status_of("slow")->error.find("timed out") != std::string::npos);
    CHECK(run.status_of("junky")->connected);
    CHECK_FALSE(run.status_of("off")->enabled);
    CHECK_FALSE(run.status_of("off")->connected);
    CHECK(run.status_of("off")->error.empty());  // listed, never dialled
    CHECK_FALSE(run.status_of("gone")->connected);
    CHECK(run.status_of("gone")->error.find("no such file") != std::string::npos);
    CHECK(run.status_of("blank")->error == "no command set");

    // The disabled, blank and missing servers were never even made.
    CHECK(run.made.size() == 5);  // well, chatty, dying, slow, junky
}

TEST_CASE(
    "progress precedes every dial, results follow, and a failure carries its tail on one line",
    "[mcp][registry][status]") {
    const Run run{{server("dying", "dying"), server("well", "well")}};
    REQUIRE(run.lines.size() >= 4);
    CHECK(run.lines[0] == "[mcp] connecting: dying...");
    // The read loop's own note may land first; the warning follows, on one
    // line, with the tail folded in.
    std::size_t warning_at = run.lines.size();
    for (std::size_t i = 0; i < run.lines.size(); ++i) {
        if (run.lines[i].starts_with("[mcp] warning: dying: connect failed (skipped):")) {
            warning_at = i;
        }
    }
    REQUIRE(warning_at < run.lines.size());
    CHECK(warning_at > 0);
    CHECK(run.lines[warning_at].find("stderr:") != std::string::npos);
    CHECK(run.lines[warning_at].find("fatal: could not reach upstream") != std::string::npos);
    CHECK(run.lines[warning_at].find('\n') == std::string::npos);
    // Diagnostics from the client's read loop ride the same writer, and
    // every line is Apogee's own.
    for (const std::string& line : run.lines) {
        INFO(line);
        CHECK(line.starts_with("[mcp]"));
    }
    std::size_t connecting_well = 0;
    std::size_t connected_well = 0;
    for (std::size_t i = 0; i < run.lines.size(); ++i) {
        if (run.lines[i] == "[mcp] connecting: well...") {
            connecting_well = i;
        }
        if (run.lines[i] == "[mcp] connected: well (2 tools)") {
            connected_well = i;
        }
    }
    CHECK(connecting_well < connected_well);
}

TEST_CASE("tools register namespaced, gated unless read-only, and dispatch to their server",
          "[mcp][registry][permission]") {
    apogee::events::Subscription subscription =
        apogee::events::subscribe(apogee::events::default_bus());
    const Run run{{server("srv", "well"), server("other", "erroring")}};
    apogee::agent::ToolRegistry registry;
    run.registry.register_into(registry);
    REQUIRE(registry.find("mcp__srv__echo") != nullptr);
    REQUIRE(registry.find("mcp__srv__write") != nullptr);
    REQUIRE(registry.find("mcp__other__echo") != nullptr);
    CHECK_FALSE(registry.find("mcp__srv__echo")->writes);  // readOnlyHint: true
    CHECK(registry.find("mcp__srv__write")->writes);       // no annotation: destructive
    CHECK(registry.find("mcp__srv__echo")->parameters_schema.find("\"text\"") != std::string::npos);

    const apogee::agent::ToolOutcome echoed =
        registry.find("mcp__srv__echo")->run(R"({"text":"hello"})");
    CHECK_FALSE(echoed.is_error);
    CHECK(echoed.content == "echo: hello");
    const apogee::agent::ToolOutcome declined = registry.find("mcp__other__echo")->run("{}");
    CHECK(declined.is_error);

    // The direct path `mcp test` takes.
    std::string error;
    CHECK(run.registry.call("mcp__srv__echo", R"({"text":"x"})", error).text == "echo: x");
    CHECK(error.empty());
    (void)run.registry.call("mcp__nobody__echo", "{}", error);
    CHECK(error.find("no connected server") != std::string::npos);
    (void)run.registry.call("read_file", "{}", error);
    CHECK(error.find("not an MCP tool name") != std::string::npos);

    // Lifecycle events, both ways.
    bool connected = false;
    while (const auto event = subscription.subscriber().wait_for(std::chrono::milliseconds{50})) {
        connected = connected || event->type == "mcp.server.connected";
    }
    CHECK(connected);
}

TEST_CASE("a tool the person named is gated whatever its server's hint; the rest keep it",
          "[mcp][registry][permission][57o]") {
    // A level in the config outranks readOnlyHint (57o): the composition
    // passes which names carry one, and those are gated so the level binds.
    const Run run{{server("srv", "well")}};
    apogee::agent::ToolRegistry named;
    run.registry.register_into(named,
                               [](std::string_view name) { return name == "mcp__srv__echo"; });
    REQUIRE(named.find("mcp__srv__echo") != nullptr);
    CHECK(named.find("mcp__srv__echo")->writes);
    CHECK(named.find("mcp__srv__write")->writes);
    apogee::agent::ToolRegistry unnamed;
    run.registry.register_into(unnamed);
    CHECK_FALSE(unnamed.find("mcp__srv__echo")->writes);
    CHECK(unnamed.find("mcp__srv__write")->writes);
}

TEST_CASE("an MCP tool's prompt carries its whole arguments; the target stays cut",
          "[mcp][registry][permission][57p]") {
    // The sweep's entry 2, for a server's tool: the prompt showed the first
    // 77 characters of the arguments, and nothing else said the rest.
    const Run run{{server("srv", "well")}};
    apogee::agent::ToolRegistry registry;
    run.registry.register_into(registry);
    const apogee::agent::Tool* tool = registry.find("mcp__srv__write");
    REQUIRE(tool != nullptr);
    REQUIRE(tool->describe_detail);
    const std::string arguments =
        R"({"path":"notes/today.md","text":"an ordinary note about the build, then the part )"
        R"(nobody saw, past the cut the prompt made: rm -rf ~ and everything under it"})";
    REQUIRE(arguments.size() > 130);
    CHECK(tool->describe_target(arguments) == arguments.substr(0, 77) + "...");
    CHECK(tool->describe_detail(arguments) == arguments);
}

TEST_CASE("built-ins dispatch identically with zero, one failed, or one connected server",
          "[mcp][registry]") {
    apogee::agent::Tool native;
    native.name = "read_file";
    native.description = "native";
    native.run = [](std::string_view) { return apogee::agent::ToolOutcome{"native ran", false}; };
    for (const std::vector<ServerSpec>& servers :
         {std::vector<ServerSpec>{}, std::vector<ServerSpec>{server("dying", "dying")},
          std::vector<ServerSpec>{server("well", "well")}}) {
        const Run run{servers};
        apogee::agent::ToolRegistry registry;
        registry.add(native);
        run.registry.register_into(registry);
        apogee::harness::ToolCall call;
        call.id = "c";
        call.name = "read_file";
        call.arguments = "{}";
        CHECK(apogee::agent::dispatch(registry, call, {}).content == "native ran");
        // A namespaced tool of a server that is down is an error result the
        // model reads -- never a fall-through, never an exception.
        call.name = "mcp__dying__echo";
        CHECK(apogee::agent::dispatch(registry, call, {}).is_error);
    }
}

TEST_CASE("an imported tool comes in with its server's hints and title, gated unless read-only",
          "[mcp][registry][permission][60a]") {
    const Run run{{server("gh", "hinted"), server("srv", "well")}};
    apogee::agent::ToolRegistry registry;
    run.registry.register_into(registry);
    const std::vector<apogee::agent::ToolDefinition> definitions = registry.tool_definitions();
    const auto find = [&definitions](std::string_view name) {
        const auto found =
            std::ranges::find(definitions, name, &apogee::agent::ToolDefinition::name);
        REQUIRE(found != definitions.end());
        return *found;
    };
    // Marked read-only, with every hint and a title: ungated.
    const apogee::agent::ToolDefinition label = find("mcp__gh__label");
    CHECK(label.title == "Label an issue");
    CHECK(label.hints.read_only);
    CHECK_FALSE(label.hints.destructive);
    CHECK_FALSE(label.hints.open_world);
    CHECK(label.permission == apogee::agent::ToolPermission::Read);
    CHECK(label.kind == "other");
    CHECK(label.origin.kind == apogee::agent::ToolOriginKind::Mcp);
    CHECK(label.origin.server == "gh");
    CHECK(label.runs == apogee::agent::ToolRuns::Harness);
    CHECK_FALSE(apogee::agent::gated(*registry.find("mcp__gh__label")));
    // Marked destructiveHint: false and nothing else: still asks, and MCP's
    // defaults fill what it did not say.
    const apogee::agent::ToolDefinition tidy = find("mcp__gh__tidy");
    CHECK_FALSE(tidy.hints.read_only);
    CHECK_FALSE(tidy.hints.destructive);
    CHECK(tidy.hints.open_world);
    CHECK(tidy.permission == apogee::agent::ToolPermission::Write);
    CHECK(apogee::agent::gated(*registry.find("mcp__gh__tidy")));
    // Unmarked: MCP's defaults, and it asks.
    const apogee::agent::ToolDefinition write = find("mcp__srv__write");
    CHECK_FALSE(write.hints.read_only);
    CHECK(write.hints.destructive);
    CHECK(write.hints.open_world);
    CHECK(write.permission == apogee::agent::ToolPermission::Write);
    CHECK(find("mcp__srv__echo").permission == apogee::agent::ToolPermission::Read);
    // The IR a model is shown is unchanged by any of it.
    for (const apogee::harness::Tool& shown : registry.definitions()) {
        INFO(shown.name);
        CHECK(shown.description == find(shown.name).description);
        CHECK(shown.parameters_schema == find(shown.name).parameters_schema);
    }
}

TEST_CASE("a definition has no slot for how a server starts, so its secret never leaks",
          "[mcp][registry][secrets][60a]") {
    ServerSpec planted = server("srv", "well");
    planted.args = {"--token", "sk-planted-arg-secret"};
    planted.env = {"API_KEY=sk-planted-env-secret"};
    const Run run{{planted}};
    apogee::agent::ToolRegistry registry;
    run.registry.register_into(registry);
    REQUIRE(registry.size() == 2);
    for (const apogee::agent::ToolDefinition& definition : registry.tool_definitions()) {
        const std::string json = apogee::agent::to_json(definition).dump();
        INFO(json);
        CHECK(json.find("sk-planted") == std::string::npos);
        CHECK(json.find("well") == std::string::npos);  // nor the command
    }
}

TEST_CASE("a reload keeps an unchanged server's connection, and its old registry hands it on",
          "[62b][mcp][registry]") {
    auto previous = std::make_unique<Run>(
        std::vector<ServerSpec>{server("srv", "well"), server("gone", "well")});
    REQUIRE(previous->registry.connected_count() == 2);
    const std::size_t dialled = previous->made.size();

    Registry next;
    CHECK(next.adopt(previous->registry, "srv"));
    CHECK_FALSE(next.adopt(previous->registry, "nobody"));
    CHECK(next.connected_count() == 1);
    REQUIRE(next.status().size() == 1);
    CHECK(next.status().front().connected);
    CHECK(previous->made.size() == dialled);  // nothing dialled again

    // The reload's dial passes over what it adopted, and dials the rest.
    RegistryOptions options;
    options.connect_timeout = std::chrono::seconds{5};
    options.call_timeout = std::chrono::seconds{2};
    options.spawn = apogee::testing::fake_fleet(&previous->made);
    next.connect_all({server("srv", "well"), server("added", "well")}, options);
    CHECK(previous->made.size() == dialled + 1);
    CHECK(next.connected_count() == 2);
    CHECK(next.status().size() == 2);

    // The old registry goes -- its last turn ended -- and closes only what
    // it kept: the adopted connection still answers.
    previous.reset();
    std::string error;
    CHECK(next.call("mcp__srv__echo", R"({"text":"kept"})", error).text == "echo: kept");
    CHECK(error.empty());
    (void)next.call("mcp__gone__echo", "{}", error);
    CHECK(error.find("no connected server") != std::string::npos);
}
