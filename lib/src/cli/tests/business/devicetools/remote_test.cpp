#include "devicetools/remote.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "contracts/cancellation.h"
#include "contracts/types.h"
#include "scope/scope.h"

/// Device tools, the server's side (60b): a device's declared tools named
/// for it, run over its connection, decided on the device -- never here.
namespace {

using apogee::agent::DispatchContext;
using apogee::agent::GateRequest;
using apogee::agent::Permission;
using apogee::agent::Tool;
using apogee::agent::ToolCallReport;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::devicetools::RemoteDevices;
using apogee::devicetools::RemoteOptions;
using nlohmann::json;

constexpr auto kDeadline = std::chrono::seconds{10};

/// The connection, scripted: every line the session sends, kept in order.
class ScriptedLink final : public apogee::devicetools::Link {
public:
    bool send(const json& line) override {
        const std::lock_guard lock{mutex_};
        sent_.push_back(line);
        changed_.notify_all();
        return true;
    }

    /// The first line of `type` sent, waited for with a deadline.
    std::optional<json> wait_for(const std::string& type) {
        std::unique_lock lock{mutex_};
        std::optional<json> found;
        changed_.wait_for(lock, kDeadline, [&] {
            for (const json& line : sent_) {
                if (line.value("type", "") == type) {
                    found = line;
                    return true;
                }
            }
            return false;
        });
        return found;
    }

    std::vector<json> sent() {
        const std::lock_guard lock{mutex_};
        return sent_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<json> sent_;
};

[[nodiscard]] json definition(const std::string& name, const std::string& permission,
                              const std::string& kind) {
    return json{
        {"name", name},
        {"description", "The device's " + name + "."},
        {"input_schema", {{"type", "object"}, {"properties", {{"path", {{"type", "string"}}}}}}},
        {"hints",
         {{"read_only", permission == "read"},
          {"destructive", permission != "read"},
          {"open_world", false}}},
        {"permission", permission},
        {"kind", kind},
        {"target_is_path", true},
        {"runs", "harness"},
        {"origin", {{"kind", "native"}}}};
}

[[nodiscard]] json declared(const std::string& device = "Taylor's Mac") {
    return json{{"type", "tools"},
                {"device", device},
                {"grant", "/work/project"},
                {"tools", json::array({definition("read_file", "read", "read"),
                                       definition("write_file", "edit", "edit"),
                                       definition("bad name!", "read", "read"),
                                       definition("odd_kind", "read", "nonsense")})}};
}

/// How often the server's own gate was asked -- by a dispatch on another
/// thread, so counted, never asserted there.
std::atomic<int> g_server_asked{0};

/// A gate that counts every ask: the device decides, so it stays at zero.
[[nodiscard]] DispatchContext never_asked(std::vector<std::string>* devices = nullptr) {
    DispatchContext context;
    context.permission = [](const GateRequest& /*request*/) {
        ++g_server_asked;
        return Permission::Deny;
    };
    context.confirm = [](const GateRequest& /*request*/) {
        ++g_server_asked;
        return false;
    };
    if (devices != nullptr) {
        context.on_call = [devices](const ToolCallReport& report) {
            devices->emplace_back(report.device);
        };
    }
    return context;
}

[[nodiscard]] std::future<ToolOutcome> call(const ToolRegistry& registry, const std::string& name,
                                            const std::string& arguments,
                                            const DispatchContext& context) {
    return std::async(std::launch::async, [&registry, name, arguments, context] {
        return apogee::agent::dispatch(
            registry, apogee::harness::ToolCall{"call-1", name, arguments}, context);
    });
}

}  // namespace

TEST_CASE("a device's tools are named for it, the way an MCP server's are", "[devicetools][60b]") {
    CHECK(apogee::devicetools::device_word("Taylor's Mac") == "Taylor-s-Mac");
    CHECK(apogee::devicetools::device_word("my_mac") == "my-mac");
    CHECK(apogee::devicetools::device_word("") == "device");
    CHECK(apogee::devicetools::device_tool_name("mac", "read_file") == "device__mac__read_file");
    CHECK(apogee::devicetools::is_device_tool("device__mac__read_file"));
    CHECK_FALSE(apogee::devicetools::is_device_tool("read_file"));
    CHECK(apogee::devicetools::call_target(R"({"path":"a.txt"})") == "a.txt");
    CHECK(apogee::devicetools::call_target(R"({"command":"ls"})") == "ls");
    CHECK(apogee::devicetools::call_target("not json").empty());
}

TEST_CASE("a declared definition 60a refuses is set aside with a notice; the rest are device-gated",
          "[devicetools][60b]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(declared());
    const RemoteDevices::Applied applied = devices.apply(registry);
    CHECK(applied.changed);
    REQUIRE(registry.size() == 2);
    std::string notes;
    for (const std::string& note : applied.notes) {
        notes += note + "\n";
    }
    CHECK(notes.find("'bad name!' set aside") != std::string::npos);
    CHECK(notes.find("'odd_kind' set aside") != std::string::npos);
    CHECK(notes.find("Taylor's Mac offers 2 tools in /work/project") != std::string::npos);

    const Tool* writer = registry.find("device__Taylor-s-Mac__write_file");
    REQUIRE(writer != nullptr);
    CHECK(writer->device_gated);
    CHECK_FALSE(apogee::agent::gated(*writer));
    // Kept as declared, so a narrowing that drops writers still drops it.
    CHECK(writer->writes);
    CHECK(writer->edits);
    CHECK(writer->runs == apogee::agent::ToolRuns::Device);
    CHECK(writer->origin.kind == apogee::agent::ToolOriginKind::Device);
    CHECK(writer->origin.server == "Taylor's Mac");
    const Tool* reader = registry.find("device__Taylor-s-Mac__read_file");
    REQUIRE(reader != nullptr);
    CHECK_FALSE(reader->writes);
    // Nothing more to apply until the next line.
    CHECK_FALSE(devices.apply(registry).changed);
}

TEST_CASE(
    "a device's call goes out and its result comes back, and the server's gate is never asked",
    "[devicetools][60b]") {
    ScriptedLink link;
    std::vector<std::string> progress;
    RemoteDevices devices{link, RemoteOptions{.on_progress = [&progress](std::string_view device,
                                                                         std::string_view text) {
                              progress.push_back(std::string{device} + ": " + std::string{text});
                          }}};
    ToolRegistry registry;
    devices.declare(declared("mac"));
    (void)devices.apply(registry);

    std::vector<std::string> reported;
    g_server_asked = 0;
    const DispatchContext context = never_asked(&reported);
    std::future<ToolOutcome> outcome = call(registry, "device__mac__write_file",
                                            R"({"path":"notes.txt","content":"hi"})", context);
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    CHECK(request->at("device") == "mac");
    CHECK(request->at("name") == "write_file");
    CHECK(request->at("arguments").at("path") == "notes.txt");
    const std::string id = request->at("call_id").get<std::string>();
    devices.deliver(json{{"type", "tool_progress"}, {"call_id", id}, {"text", "writing"}});
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", id},
                         {"device", "mac"},
                         {"content", "wrote notes.txt"},
                         {"is_error", false}});
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.content == "wrote notes.txt");
    CHECK_FALSE(got.is_error);
    REQUIRE_FALSE(reported.empty());
    for (const std::string& device : reported) {
        CHECK(device == "mac");
    }
    CHECK(progress == std::vector<std::string>{"mac: writing"});
    // A writer, in accept-nothing: the server's checker and prompt never
    // asked.
    CHECK(g_server_asked.load() == 0);
}

TEST_CASE("a device's result is bounded on arrival, and another device's answer is dropped",
          "[devicetools][60b]") {
    ScriptedLink link;
    std::vector<std::string> logged;
    RemoteDevices devices{
        link, RemoteOptions{.read_limit = 16, .on_log = [&logged](std::string_view line) {
                                logged.emplace_back(line);
                            }}};
    ToolRegistry registry;
    devices.declare(declared("mac"));
    (void)devices.apply(registry);
    std::future<ToolOutcome> outcome =
        call(registry, "device__mac__read_file", R"({"path":"big.txt"})", never_asked());
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    const std::string id = request->at("call_id").get<std::string>();
    // Another device cannot answer this one's call.
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", id},
                         {"device", "phone"},
                         {"content", "forged"},
                         {"is_error", false}});
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", id},
                         {"device", "mac"},
                         {"content", std::string(100, 'x')},
                         {"is_error", false}});
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.content.starts_with(std::string(16, 'x') + "\n[cut at 16 of 100 bytes"));
    REQUIRE(logged.size() == 1);
    CHECK(logged.front().find("from phone") != std::string::npos);
    CHECK(logged.front().find("forged") == std::string::npos);
}

TEST_CASE(
    "a device that disconnects mid-call fails it with its outcome unknown; a late result is "
    "dropped",
    "[devicetools][60b]") {
    ScriptedLink link;
    std::vector<std::string> logged;
    RemoteDevices devices{link, RemoteOptions{.on_log = [&logged](std::string_view line) {
                              logged.emplace_back(line);
                          }}};
    ToolRegistry registry;
    registry.set_environment([](const ToolRegistry&) { return std::string{"the server's note"}; });
    devices.declare(declared("mac"));
    (void)devices.apply(registry);
    CHECK(registry.environment().find("the device mac's own files and shell, in /work/project") !=
          std::string::npos);
    CHECK(registry.environment().starts_with("the server's note"));

    std::future<ToolOutcome> outcome =
        call(registry, "device__mac__write_file", R"({"path":"notes.txt"})", never_asked());
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    devices.declare(json{
        {"type", "tools"}, {"device", "mac"}, {"tools", json::array()}, {"disconnected", true}});
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.is_error);
    CHECK(got.unavailable);
    CHECK(got.content ==
          "Error: mac disconnected before answering write_file; whether notes.txt changed is "
          "unknown. Its tools are unavailable until it reconnects.");

    // The result arriving after its call failed: dropped and logged.
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", request->at("call_id")},
                         {"content", "late"},
                         {"is_error", false}});
    REQUIRE(logged.size() == 1);
    CHECK(logged.front().find("dropped") != std::string::npos);

    // The rest of the turn: unavailable, nothing sent.
    const std::size_t before = link.sent().size();
    const ToolOutcome again = apogee::agent::dispatch(
        registry, apogee::harness::ToolCall{"call-2", "device__mac__read_file", "{}"},
        never_asked());
    CHECK(again.unavailable);
    CHECK(link.sent().size() == before);

    // Before the next turn its tools leave, and a reconnect declares them again.
    const RemoteDevices::Applied applied = devices.apply(registry);
    CHECK(applied.changed);
    CHECK(registry.empty());
    REQUIRE(applied.notes.size() == 1);
    CHECK(applied.notes.front().starts_with("mac disconnected"));
    CHECK(registry.environment() == "the server's note");
    devices.declare(declared("mac"));
    (void)devices.apply(registry);
    CHECK(registry.size() == 2);
}

TEST_CASE("a turn cancelled while a device's call is out sends tool_cancel and ends the call",
          "[devicetools][60b]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(declared("mac"));
    (void)devices.apply(registry);
    const apogee::harness::CancellationToken turn = apogee::harness::CancellationToken::create();
    devices.set_turn(turn);
    std::future<ToolOutcome> outcome =
        call(registry, "device__mac__read_file", R"({"path":"a.txt"})", never_asked());
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    turn.cancel();
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.is_error);
    CHECK(got.content.find("cancelled before mac answered read_file") != std::string::npos);
    const std::optional<json> cancel = link.wait_for("tool_cancel");
    REQUIRE(cancel.has_value());
    CHECK(cancel->at("call_id") == request->at("call_id"));
    CHECK(cancel->at("device") == "mac");
}

TEST_CASE("two devices whose names make the same word: the second's tools are set aside by name",
          "[devicetools][60b]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(declared("my mac"));
    devices.declare(declared("my_mac"));
    const RemoteDevices::Applied applied = devices.apply(registry);
    CHECK(registry.size() == 2);
    bool taken = false;
    for (const std::string& note : applied.notes) {
        taken = taken || note.find("is taken") != std::string::npos;
    }
    CHECK(taken);
}

TEST_CASE(
    "the server may narrow a device's tools, never widen them: a read-only scope drops "
    "its writer",
    "[devicetools][60b]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(declared("mac"));
    (void)devices.apply(registry);
    apogee::scope::AppScope read_only;
    read_only.tools = {"read"};
    const ToolRegistry narrowed = apogee::scope::narrow_tools(registry, read_only);
    CHECK(narrowed.find("device__mac__read_file") != nullptr);
    CHECK(narrowed.find("device__mac__write_file") == nullptr);
    // Its class is the one it declared: an edit, as the device's own is.
    const Tool* writer = registry.find("device__mac__write_file");
    REQUIRE(writer != nullptr);
    CHECK(apogee::scope::tool_class(*writer) == "edit");
}

// ---------------------------------------------------------------------------
// A client app's own tools (60c)
// ---------------------------------------------------------------------------

namespace {

[[nodiscard]] json client_definition(const std::string& name) {
    return json{
        {"name", name},
        {"description", "Searches the app's own job store."},
        {"input_schema", {{"type", "object"}, {"properties", {{"q", {{"type", "string"}}}}}}},
        {"permission", "client"},
        {"kind", "search"},
        {"runs", "client"},
        {"origin", {{"kind", "client"}}}};
}

[[nodiscard]] json client_line(json tools, const std::string& app = {}) {
    json line{{"type", "tools"}, {"tools", std::move(tools)}};
    if (!app.empty()) {
        line["device"] = app;
    }
    return line;
}

}  // namespace

TEST_CASE("a client's tools keep its own names, run on it, and ask no gate here",
          "[devicetools][60c]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(client_line(json::array({client_definition("search_postings")})));
    const RemoteDevices::Applied applied = devices.apply(registry);
    const Tool* tool = registry.find("search_postings");
    REQUIRE(tool != nullptr);
    CHECK(tool->runs == apogee::agent::ToolRuns::Client);
    CHECK(tool->origin.kind == apogee::agent::ToolOriginKind::Client);
    // A local driver that names none is `stdio`; there is no grant and no
    // device prefix.
    CHECK(tool->origin.server == "stdio");
    CHECK(tool->description == "Searches the app's own job store.");
    CHECK_FALSE(apogee::agent::gated(*tool));
    CHECK(apogee::agent::permission_class(*tool) == apogee::agent::ToolPermission::Client);
    REQUIRE_FALSE(applied.notes.empty());
    CHECK(applied.notes.back().find("Apogee never runs them") != std::string::npos);
    CHECK(registry.environment().find("search_postings are stdio's own") != std::string::npos);

    g_server_asked = 0;
    std::future<ToolOutcome> outcome =
        call(registry, "search_postings", R"({"q":"rust"})", never_asked());
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    CHECK(request->at("name") == "search_postings");
    CHECK(request->at("device") == "stdio");
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", request->at("call_id")},
                         {"content", "[3 postings]"},
                         {"is_error", false}});
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    CHECK(outcome.get().content == "[3 postings]");
    CHECK(g_server_asked.load() == 0);
}

TEST_CASE("a client's declaration refuses reserved names, device definitions and its bounds",
          "[devicetools][60c]") {
    json tools = json::array({client_definition("ask_user"), client_definition("find_tools"),
                              client_definition("mcp__x__y"), client_definition("device__a__b"),
                              client_definition("app__mine"), client_definition("ok_tool")});
    tools.push_back(definition("read_file", "read", "read"));  // runs: harness
    json big = client_definition("big_tool");
    big["description"] = std::string(apogee::agent::kMostClientDefinitionBytes, 'x');
    tools.push_back(big);
    const apogee::devicetools::Declaration declaration =
        apogee::devicetools::parse_declaration(client_line(tools, "jobs-app"));
    CHECK(declaration.client);
    CHECK(declaration.device == "jobs-app");
    REQUIRE(declaration.tools.size() == 1);
    CHECK(declaration.tools.front().name == "ok_tool");
    CHECK(declaration.refused.size() == 7);
    const auto refused_for = [&declaration](const std::string& name) {
        for (const std::string& line : declaration.refused) {
            if (line.find("'" + name + "'") != std::string::npos) {
                return line;
            }
        }
        return std::string{};
    };
    CHECK(refused_for("ask_user").find("reserved") != std::string::npos);
    CHECK(refused_for("app__mine").find("app__") != std::string::npos);
    CHECK(refused_for("read_file").find("runs: client") != std::string::npos);
    CHECK(refused_for("big_tool").find("64 KB") != std::string::npos);

    json many = json::array();
    for (std::size_t index = 0; index <= apogee::agent::kMostClientTools; ++index) {
        many.push_back(client_definition("t" + std::to_string(index)));
    }
    const apogee::devicetools::Declaration past =
        apogee::devicetools::parse_declaration(client_line(many));
    CHECK(past.tools.size() == apogee::agent::kMostClientTools);
    REQUIRE(past.refused.size() == 1);
    CHECK(past.refused.front().find("128") != std::string::npos);
}

TEST_CASE("a client name the session already offers is set aside with a notice",
          "[devicetools][60c]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    Tool server;
    server.name = "read_file";
    server.description = "the server's own";
    server.run = [](std::string_view) { return ToolOutcome{"server", false}; };
    registry.add(std::move(server));
    devices.declare(client_line(
        json::array({client_definition("read_file"), client_definition("search_postings")})));
    const RemoteDevices::Applied applied = devices.apply(registry);
    CHECK(registry.find("read_file")->runs == apogee::agent::ToolRuns::Harness);
    CHECK(registry.find("search_postings") != nullptr);
    CHECK(std::ranges::any_of(applied.notes, [](const std::string& note) {
        return note.find("'read_file' set aside") != std::string::npos;
    }));
}

TEST_CASE("a client that disconnects mid-call fails it with the unknown-outcome words",
          "[devicetools][60c]") {
    ScriptedLink link;
    std::vector<std::string> logged;
    RemoteDevices devices{link, RemoteOptions{.on_log = [&logged](std::string_view line) {
                              logged.emplace_back(line);
                          }}};
    ToolRegistry registry;
    devices.declare(client_line(json::array({client_definition("search_postings")}), "jobs-app"));
    (void)devices.apply(registry);
    std::future<ToolOutcome> outcome = call(registry, "search_postings", "{}", never_asked());
    const std::optional<json> request = link.wait_for("tool_request");
    REQUIRE(request.has_value());
    devices.declare(json{{"type", "tools"},
                         {"device", "jobs-app"},
                         {"tools", json::array()},
                         {"disconnected", true}});
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.unavailable);
    CHECK(got.content ==
          "Error: jobs-app disconnected before answering search_postings; whether its call took "
          "effect is unknown. Its tools are unavailable until it reconnects.");
    // A late result is dropped; the next turn runs without the app's tools.
    devices.deliver(json{{"type", "tool_result"},
                         {"call_id", request->at("call_id")},
                         {"content", "late"},
                         {"is_error", false}});
    CHECK(logged.size() == 1);
    (void)devices.apply(registry);
    CHECK(registry.find("search_postings") == nullptr);
}

TEST_CASE("a cancel while a client's call waits sends tool_cancel and fails the call",
          "[devicetools][60c]") {
    ScriptedLink link;
    RemoteDevices devices{link};
    ToolRegistry registry;
    devices.declare(client_line(json::array({client_definition("search_postings")})));
    (void)devices.apply(registry);
    const apogee::harness::CancellationToken turn = apogee::harness::CancellationToken::create();
    devices.set_turn(turn);
    std::future<ToolOutcome> outcome = call(registry, "search_postings", "{}", never_asked());
    REQUIRE(link.wait_for("tool_request").has_value());
    turn.cancel();
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.is_error);
    CHECK(got.content.find("whether its call took effect is unknown") != std::string::npos);
    CHECK(link.wait_for("tool_cancel").has_value());
}

// ---------------------------------------------------------------------------
// An app's own tools for the tasks it started (60c): the hub
// ---------------------------------------------------------------------------

namespace {

/// An app's connection, scripted: each line the hub sends it, kept.
struct AppConnection {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<json> sent;

    [[nodiscard]] apogee::devicetools::AppToolHub::Send sender() {
        return [this](std::string_view line) {
            const std::lock_guard lock{mutex};
            sent.push_back(json::parse(line));
            changed.notify_all();
            return true;
        };
    }

    std::optional<json> wait_for(const std::string& type) {
        std::unique_lock lock{mutex};
        std::optional<json> found;
        changed.wait_for(lock, kDeadline, [&] {
            for (const json& line : sent) {
                if (line.value("type", "") == type) {
                    found = line;
                    return true;
                }
            }
            return false;
        });
        return found;
    }
};

}  // namespace

TEST_CASE("a task follows its app's declaration and its calls' results come back to it alone",
          "[devicetools][60c]") {
    apogee::devicetools::AppToolHub hub;
    AppConnection connection;
    const int key = 0;
    // Declared before the task follows: the standing declaration is replayed.
    hub.declare("jobs-app", &key, connection.sender(),
                client_line(json::array({client_definition("search_postings")}), "jobs-app"));

    const std::shared_ptr<RemoteDevices> devices = hub.follow("jobs-app");
    ToolRegistry registry;
    (void)devices->apply(registry);
    REQUIRE(registry.find("search_postings") != nullptr);

    g_server_asked = 0;
    std::future<ToolOutcome> outcome = call(registry, "search_postings", "{}", never_asked());
    const std::optional<json> request = connection.wait_for("tool_request");
    REQUIRE(request.has_value());
    CHECK(request->at("device") == "jobs-app");
    // The call goes out under the hub's own id: a session's call of the same
    // id -- every RemoteDevices counts from dt-1 -- is never taken for it.
    CHECK(request->at("call_id") != "dt-1");
    CHECK_FALSE(hub.deliver("jobs-app", json{{"type", "tool_result"},
                                             {"call_id", "dt-1"},
                                             {"content", "the session's"},
                                             {"is_error", false}}));
    CHECK_FALSE(hub.deliver("other-app", json{{"type", "tool_result"},
                                              {"call_id", request->at("call_id")},
                                              {"content", "theirs"},
                                              {"is_error", false}}));
    CHECK(hub.deliver("jobs-app", json{{"type", "tool_result"},
                                       {"call_id", request->at("call_id")},
                                       {"content", "[3 postings]"},
                                       {"is_error", false}}));
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    CHECK(outcome.get().content == "[3 postings]");
    CHECK(g_server_asked.load() == 0);
}

TEST_CASE("the app's connection dropped fails a task's call, and its tools leave by the next round",
          "[devicetools][60c]") {
    apogee::devicetools::AppToolHub hub;
    AppConnection connection;
    const int key = 0;
    const int other_key = 0;
    const std::shared_ptr<RemoteDevices> devices = hub.follow("jobs-app");
    // Followed before any declaration: the declaration reaches the task.
    hub.declare("jobs-app", &key, connection.sender(),
                client_line(json::array({client_definition("search_postings")}), "jobs-app"));
    ToolRegistry registry;
    (void)devices->apply(registry);
    REQUIRE(registry.find("search_postings") != nullptr);

    std::future<ToolOutcome> outcome = call(registry, "search_postings", "{}", never_asked());
    REQUIRE(connection.wait_for("tool_request").has_value());
    hub.drop(&other_key);  // another connection closing changes nothing
    CHECK(outcome.wait_for(std::chrono::milliseconds{50}) == std::future_status::timeout);
    hub.drop(&key);
    REQUIRE(outcome.wait_for(kDeadline) == std::future_status::ready);
    const ToolOutcome got = outcome.get();
    CHECK(got.unavailable);
    CHECK(got.content.find("jobs-app disconnected before answering search_postings") !=
          std::string::npos);
    const RemoteDevices::Applied applied = devices->apply(registry);
    CHECK(registry.find("search_postings") == nullptr);
    CHECK(applied.changed);
    // Declared again on a new connection, the tools are back by the next
    // round; let go, the task is told nothing more.
    hub.declare("jobs-app", &other_key, connection.sender(),
                client_line(json::array({client_definition("search_postings")}), "jobs-app"));
    (void)devices->apply(registry);
    CHECK(registry.find("search_postings") != nullptr);
}
