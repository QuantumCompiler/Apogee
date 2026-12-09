#include "tools/toolsets.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "agent/tool.h"
#include "contracts/config.h"
#include "support/env_guard.h"

/// The words a suite's `toolset:` pins (27d), held to the toolsets that
/// exist: every native toolset is one, and every registered tool files under
/// one -- read off the registration itself, so a tool added to a set is pinned
/// with it.
namespace {

using apogee::tools::toolset_of;

}  // namespace

TEST_CASE("every native toolset is a word a suite can pin", "[tools][toolsets][suites]") {
    const auto words = apogee::harness::suite_toolset_names();
    for (const std::string_view toolset : apogee::tools::toolset_names()) {
        INFO(toolset);
        CHECK(std::ranges::find(words, toolset) != words.end());
    }
}

TEST_CASE("each toolset's name is one constant, and the list is those constants in order",
          "[tools][toolsets][58c]") {
    // 58c: `mcp serve`'s profiles name toolsets by these constants, so a
    // profile table cannot spell one its own way.
    const std::vector<std::string_view> names{apogee::tools::toolset_names().begin(),
                                              apogee::tools::toolset_names().end()};
    CHECK(names ==
          std::vector<std::string_view>{apogee::tools::kFsToolset, apogee::tools::kShellToolset,
                                        apogee::tools::kGitToolset, apogee::tools::kNotesToolset,
                                        apogee::tools::kRagToolset, apogee::tools::kGraphToolset});
    CHECK(names == std::vector<std::string_view>{"fs", "shell", "git", "notes", "rag", "graph"});
    // Each switches off the set it names, as `tools.disabled` does.
    apogee::tools::ToolsetOptions options;
    options.child_processes = true;
    options.disabled = {std::string{apogee::tools::kFsToolset},
                        std::string{apogee::tools::kGitToolset}};
    for (const std::string& name : apogee::tools::native_tool_names(options)) {
        INFO(name);
        CHECK(toolset_of(name) != apogee::tools::kFsToolset);
        CHECK(toolset_of(name) != apogee::tools::kGitToolset);
    }
}

TEST_CASE("each registered tool files under its toolset", "[tools][toolsets][suites]") {
    const auto words = apogee::harness::suite_toolset_names();
    for (const std::string_view toolset : apogee::tools::toolset_names()) {
        apogee::tools::ToolsetOptions options;
        options.child_processes = true;  // every set, on any host (57k)
        for (const std::string_view other : apogee::tools::toolset_names()) {
            if (other != toolset) {
                options.disabled.emplace_back(other);
            }
        }
        const std::vector<std::string> names = apogee::tools::native_tool_names(options);
        REQUIRE_FALSE(names.empty());
        for (const std::string& name : names) {
            INFO(name);
            CHECK(toolset_of(name) == toolset);
        }
    }
    CHECK(toolset_of("read_file") == "fs");
    CHECK(toolset_of("run_command") == "shell");
    CHECK(toolset_of("git_diff") == "git");
    CHECK(toolset_of("fetch_url") == "web");
    CHECK(toolset_of("web_search") == "web");
    CHECK(toolset_of("mcp__tickets__create_ticket") == "mcp");
    // A tool no word names is in no toolset: a pin never offers it.
    CHECK(toolset_of("ask_user").empty());
    CHECK(toolset_of("no_such_tool").empty());
    for (const std::string_view word : {"web", "mcp"}) {
        CHECK(std::ranges::find(words, word) != words.end());
    }
}

TEST_CASE("the git tools are bounded by the file tools' root", "[tools][toolsets][git][57o]") {
    // 57o: the registration handed git the working folder alone, so a
    // `repo` anywhere on the machine was read. It now hands the effective
    // fs_root too, and a repository named outside it is refused in the
    // sandbox's words -- before any git starts, so on any host.
    const apogee::testing::TempDir temp{"toolsets-git-" + std::to_string(std::random_device{}())};
    std::filesystem::create_directories(temp.path() / "root" / "sub");
    apogee::agent::ToolRegistry registry;
    apogee::tools::ToolsetOptions options;
    options.fs_root = temp.path() / "root";
    options.working_directory = temp.path() / "root" / "sub";
    options.disabled = {"rag", "graph"};
    options.child_processes = true;
    apogee::tools::register_native_toolsets(registry, options);
    const apogee::agent::Tool* show = registry.find("git_show");
    REQUIRE(show != nullptr);
    const apogee::agent::ToolOutcome outside =
        show->run(R"({"repo":")" + (temp.path() / "elsewhere").generic_string() + R"("})");
    CHECK(outside.is_error);
    CHECK(outside.content.find("outside the allowed root") != std::string::npos);
    // A relative `repo` is read against the root, as a file tool's path is.
    CHECK(registry.find("git_status")
              ->run(R"({"repo":".."})")
              .content.find("outside the allowed root") != std::string::npos);
}

TEST_CASE("every native tool is defined once: its kind, its class and where it runs",
          "[tools][toolsets][tool_definition][60a]") {
    // The one table (60a), over every native tool -- the shell and git ones
    // whatever this host can run, and the loop's own (fetch_url, web_search,
    // todo_write, consult, delegate). A new tool with no kind fails here, as
    // a missing ACP row once did.
    const std::vector<apogee::agent::ToolDefinition> definitions =
        apogee::tools::native_tool_definitions();
    // ACP's kinds as the retired KindRow table drew them (56a), unchanged.
    const std::vector<std::tuple<std::string_view, std::string_view, bool>> expected{
        {"read_file", "read", true},           {"write_file", "edit", true},
        {"edit_file", "edit", true},           {"delete_file", "delete", true},
        {"list_directory", "read", true},      {"search_files", "search", false},
        {"grep_files", "search", false},       {"run_command", "execute", false},
        {"git_status", "read", false},         {"git_log", "read", false},
        {"git_diff", "read", false},           {"git_show", "read", false},
        {"read_note", "read", false},          {"list_notes", "read", false},
        {"write_note", "edit", false},         {"delete_note", "delete", false},
        {"search_documents", "search", false}, {"list_collections", "read", false},
        {"collection_info", "read", false},    {"graph_query", "search", false},
        {"graph_path", "search", false},       {"graph_explain", "read", false},
        {"graph_neighbors", "read", false},    {"todo_write", "think", false},
        {"fetch_url", "fetch", false},         {"web_search", "fetch", false},
        {"consult", "think", false},           {"delegate", "other", false},
    };
    CHECK(definitions.size() == expected.size());
    for (const auto& [name, kind, path] : expected) {
        INFO(name);
        const auto found =
            std::ranges::find(definitions, name, &apogee::agent::ToolDefinition::name);
        REQUIRE(found != definitions.end());
        CHECK(found->kind == kind);
        CHECK(found->target_is_path == path);
    }
    // Each validates, runs in the harness, is native, and its class is the
    // gate's own reading of the flags the tool sets.
    apogee::agent::ToolRegistry registry;
    apogee::tools::register_every_native_tool(registry);
    for (const apogee::agent::ToolDefinition& definition : definitions) {
        INFO(definition.name);
        CHECK(apogee::agent::validate(definition).empty());
        CHECK(definition.runs == apogee::agent::ToolRuns::Harness);
        CHECK(definition.origin.kind == apogee::agent::ToolOriginKind::Native);
        const apogee::agent::Tool* tool = registry.find(definition.name);
        REQUIRE(tool != nullptr);
        CHECK(apogee::agent::gated(*tool) ==
              (definition.permission != apogee::agent::ToolPermission::Read));
        CHECK((definition.permission == apogee::agent::ToolPermission::Edit) == tool->edits);
        CHECK((definition.permission == apogee::agent::ToolPermission::Outbound) == tool->outbound);
        CHECK(definition.hints.read_only == !tool->writes);
        CHECK(definition.hints.destructive == tool->writes);
        CHECK(definition.hints.open_world == (tool->outbound || tool->reaches_hosts));
    }
    // check's permissions rows, read off the same definitions: the six
    // writers, in the order they are made.
    const auto destructive = apogee::tools::destructive_tool_names();
    CHECK(std::vector<std::string_view>(destructive.begin(), destructive.end()) ==
          std::vector<std::string_view>{"write_file", "edit_file", "delete_file", "run_command",
                                        "write_note", "delete_note"});
}
