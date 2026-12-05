#include "devicetools/remote.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <optional>
#include <string>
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
