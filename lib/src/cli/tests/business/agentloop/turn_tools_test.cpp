#include "agentloop/turn_tools.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "agent/tool.h"
#include "agentloop/loop.h"
#include "agentloop/reporter.h"
#include "agentloop/structured.h"
#include "backends/mock.h"
#include "contracts/config.h"
#include "harness/harness.h"

/// What one turn's tools did (APG-34): counted by the loop as it dispatches,
/// classified by the registry's own flags, said in one clause.
namespace {

using apogee::agent::Permission;
using apogee::agent::Tool;
using apogee::agent::ToolOutcome;
using apogee::agent::ToolRegistry;
using apogee::agentloop::TurnTools;
using apogee::backends::MockProvider;
using apogee::backends::MockTurn;
using apogee::harness::ChatMessage;
using apogee::harness::FinishReason;
using apogee::harness::ToolCall;

/// The argument `key` of a call's JSON arguments, crudely: the tests' own
/// arguments are flat strings.
[[nodiscard]] std::string argument(std::string_view arguments, std::string_view key) {
    const std::string marker = "\"" + std::string{key} + "\":\"";
    const std::size_t at = arguments.find(marker);
    if (at == std::string_view::npos) {
        return {};
    }
    const std::size_t from = at + marker.size();
    return std::string{arguments.substr(from, arguments.find('"', from) - from)};
}

/// A file writer, flagged as the built-in ones are: it edits, its target is a
/// path, its kind `edit`. A path named `bad.txt` fails as it writes.
[[nodiscard]] Tool writer(std::string name) {
    Tool tool;
    tool.name = std::move(name);
    tool.kind = "edit";
    tool.target_is_path = true;
    tool.writes = true;
    tool.edits = true;
    tool.describe_target = [](std::string_view arguments) { return argument(arguments, "path"); };
    tool.run = [](std::string_view arguments) {
        const bool bad = argument(arguments, "path") == "bad.txt";
        return ToolOutcome{bad ? "Error: disk full" : "wrote", bad};
    };
    return tool;
}

/// A shell, flagged as `run_command` is: it writes, its kind `execute`. The
/// command `false` exits non-zero, an error result.
[[nodiscard]] Tool shell() {
    Tool tool;
    tool.name = "shell";
    tool.kind = "execute";
    tool.writes = true;
    tool.describe_target = [](std::string_view arguments) {
        return argument(arguments, "command");
    };
    tool.run = [](std::string_view arguments) {
        const bool failed = argument(arguments, "command") == "false";
        return ToolOutcome{failed ? "exit 1" : "ok", failed};
    };
    return tool;
}

/// A reader that names a path: never a change.
[[nodiscard]] Tool reader() {
    Tool tool;
    tool.name = "reader";
    tool.kind = "read";
    tool.target_is_path = true;
    tool.describe_target = [](std::string_view arguments) { return argument(arguments, "path"); };
    tool.run = [](std::string_view) { return ToolOutcome{"text"}; };
    return tool;
}

/// A note writer: it edits, but a note, not a file -- its target is no path.
[[nodiscard]] Tool note_writer() {
    Tool tool;
    tool.name = "note";
    tool.kind = "edit";
    tool.writes = true;
    tool.edits = true;
    tool.describe_target = [](std::string_view arguments) { return argument(arguments, "key"); };
    tool.run = [](std::string_view) { return ToolOutcome{"noted"}; };
    return tool;
}

[[nodiscard]] ToolRegistry everything() {
    ToolRegistry registry;
    registry.add(writer("write"));
    registry.add(writer("edit"));
    registry.add(shell());
    registry.add(reader());
    registry.add(note_writer());
    return registry;
}

[[nodiscard]] ToolCall call(std::string id, std::string name, std::string arguments) {
    return ToolCall{
        .id = std::move(id), .name = std::move(name), .arguments = std::move(arguments)};
}

/// One mock chat model whose first step makes `calls` and whose second
/// answers.
struct Chat {
    apogee::harness::Harness harness{apogee::harness::Config{}};
    std::shared_ptr<MockProvider> chat;

    explicit Chat(std::vector<std::vector<ToolCall>> steps, std::string answer = "done") {
        MockProvider::Options options;
        options.backend_name = "chat";
        for (std::vector<ToolCall>& step : steps) {
            options.turns.push_back(MockTurn{"", std::move(step), FinishReason::ToolCalls, {}});
        }
        options.turns.push_back(MockTurn{.text = std::move(answer)});
        chat = std::make_shared<MockProvider>(std::move(options));
        harness.register_provider("chat", chat);
        harness.use_default_router();
    }
};

struct Quiet : apogee::agentloop::Reporter {};

[[nodiscard]] apogee::agentloop::RunResult run(Chat& chat, const ToolRegistry& registry) {
    std::vector<ChatMessage> history{ChatMessage::user("make it a real project")};
    apogee::agentloop::Options options;
    options.model = "chat";
    options.tools = &registry;
    // Everything allowed but `secret.txt`, which the gate refuses.
    options.permission = [](const apogee::agent::GateRequest& request) {
        return request.target == "secret.txt" ? Permission::Deny : Permission::Allow;
    };
    Quiet quiet;
    return apogee::agentloop::run(chat.harness, history, options, quiet);
}

}  // namespace

TEST_CASE("a turn's tools are counted by the registry's flags: files changed, commands run",
          "[agentloop][turn_tools][APG-34]") {
    const ToolRegistry registry = everything();
    Chat chat{
        {{call("1", "write", R"({"path":"App.swift"})"),
          call("2", "edit", R"({"path":"App.swift"})"),
          call("3", "write", R"({"path":"Package.swift"})"),
          call("4", "shell", R"({"command":"swift build"})"),
          call("5", "reader", R"({"path":"README.md"})"), call("6", "note", R"({"key":"plan"})")},
         {call("7", "shell", R"({"command":"false"})"), call("8", "write", R"({"path":"bad.txt"})"),
          call("9", "write", R"({"path":"secret.txt"})"), call("10", "ghost", R"({"path":"x"})")}}};
    const apogee::agentloop::RunResult result = run(chat, registry);
    // Eight reached their tool; the refused write and the tool that does not
    // exist never ran, and end failed with the two that returned errors.
    CHECK(result.tools.ran == 8);
    CHECK(result.tools.failed == 4);
    // A file edited twice is named once; a read, a note, a failed write and a
    // refused one change no file.
    CHECK(result.tools.files_changed == std::vector<std::string>{"App.swift", "Package.swift"});
    // A command that exited non-zero still ran.
    CHECK(result.tools.commands == std::vector<std::string>{"swift build", "false"});
    CHECK(apogee::agentloop::turn_tools_clause(result.tools) ==
          "8 tools ran (4 failed); changed App.swift, Package.swift; ran swift build, false");
}

TEST_CASE("a turn that called no tool says none ran and no files changed",
          "[agentloop][turn_tools][APG-34]") {
    const ToolRegistry registry = everything();
    Chat chat{{}, "I've updated the following files to make the project ready for Xcode."};
    const apogee::agentloop::RunResult result = run(chat, registry);
    CHECK(result.tools == TurnTools{});
    CHECK(apogee::agentloop::turn_tools_clause(result.tools) ==
          "no tools ran this turn; no files changed");
}

TEST_CASE("a schema's corrective attempt is the same turn: both attempts' tools are counted",
          "[agentloop][turn_tools][structured][APG-34]") {
    const ToolRegistry registry = everything();
    MockProvider::Options options;
    options.backend_name = "chat";
    options.turns = {
        MockTurn{"", {call("1", "write", R"({"path":"a.json"})")}, FinishReason::ToolCalls, {}},
        MockTurn{.text = "not json"},
        MockTurn{"", {call("2", "write", R"({"path":"b.json"})")}, FinishReason::ToolCalls, {}},
        MockTurn{.text = R"({"ok":true})"}};
    apogee::harness::Harness harness{apogee::harness::Config{}};
    harness.register_provider("chat", std::make_shared<MockProvider>(std::move(options)));
    harness.use_default_router();
    std::vector<ChatMessage> history{ChatMessage::user("write them")};
    apogee::agentloop::Options loop;
    loop.model = "chat";
    loop.tools = &registry;
    loop.permission = [](const apogee::agent::GateRequest&) { return Permission::Allow; };
    Quiet quiet;
    const apogee::agentloop::StructuredResult structured = apogee::agentloop::run_structured(
        harness, history, loop, quiet, std::string_view{R"({"type":"object"})"});
    CHECK(structured.attempts == 2);
    CHECK(structured.run.tools.ran == 2);
    CHECK(structured.run.tools.files_changed == std::vector<std::string>{"a.json", "b.json"});
}

TEST_CASE("the clause names three of each and counts the rest", "[agentloop][turn_tools][APG-34]") {
    TurnTools tools;
    tools.ran = 6;
    tools.files_changed = {"a", "b", "c", "d", "e"};
    tools.commands = {"make"};
    CHECK(apogee::agentloop::turn_tools_clause(tools) ==
          "6 tools ran; changed a, b, c and 2 more; ran make");
    tools = TurnTools{};
    tools.ran = 1;
    CHECK(apogee::agentloop::turn_tools_clause(tools) == "1 tool ran; no files changed");
    tools = TurnTools{};
    tools.failed = 1;
    CHECK(apogee::agentloop::turn_tools_clause(tools) ==
          "no tools ran this turn (1 call refused or failed); no files changed");
}

TEST_CASE("only a registry with a writer says what its turns' tools did",
          "[agentloop][turn_tools][APG-34]") {
    ToolRegistry readers;
    readers.add(reader());
    CHECK_FALSE(apogee::agentloop::offers_writers(readers));
    CHECK_FALSE(apogee::agentloop::offers_writers(ToolRegistry{}));
    CHECK(apogee::agentloop::offers_writers(everything()));
}

TEST_CASE("merging keeps a file once and every command", "[agentloop][turn_tools][APG-34]") {
    TurnTools first{.ran = 2, .failed = 0, .files_changed = {"a"}, .commands = {"make"}};
    const TurnTools second{
        .ran = 1, .failed = 1, .files_changed = {"a", "b"}, .commands = {"make"}};
    first.merge(second);
    CHECK(first.ran == 3);
    CHECK(first.failed == 1);
    CHECK(first.files_changed == std::vector<std::string>{"a", "b"});
    CHECK(first.commands == std::vector<std::string>{"make", "make"});
}
