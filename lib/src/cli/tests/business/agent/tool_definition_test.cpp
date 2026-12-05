#include "agent/tool_definition.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <optional>
#include <string>

#include "agent/tool.h"

using apogee::agent::definition_of;
using apogee::agent::from_json;
using apogee::agent::Tool;
using apogee::agent::ToolDefinition;
using apogee::agent::ToolOriginKind;
using apogee::agent::ToolPermission;
using apogee::agent::ToolRuns;
using apogee::agent::validate;

namespace {

[[nodiscard]] ToolDefinition planted() {
    ToolDefinition definition;
    definition.name = "list_issues";
    definition.title = "List issues";
    definition.description = "Lists the open issues.";
    definition.parameters_schema = R"({"type":"object","properties":{"repo":{"type":"string"}}})";
    definition.hints = {.read_only = true, .destructive = false, .open_world = true};
    definition.permission = ToolPermission::Read;
    definition.kind = "other";
    definition.origin = {.kind = ToolOriginKind::Mcp, .server = "github"};
    return definition;
}

[[nodiscard]] Tool flagged(bool writes, bool edits, bool outbound, bool reaches_hosts) {
    Tool tool;
    tool.name = "t";
    tool.kind = "other";
    tool.writes = writes;
    tool.edits = edits;
    tool.outbound = outbound;
    tool.reaches_hosts = reaches_hosts;
    return tool;
}

}  // namespace

TEST_CASE("a definition's JSON form is snake_case and reads back as itself",
          "[agent][tool_definition][60a]") {
    const ToolDefinition definition = planted();
    const nlohmann::json json = apogee::agent::to_json(definition);
    CHECK(json == nlohmann::json::parse(R"({
        "name": "list_issues", "title": "List issues", "description": "Lists the open issues.",
        "input_schema": {"type": "object", "properties": {"repo": {"type": "string"}}},
        "hints": {"read_only": true, "destructive": false, "open_world": true},
        "permission": "read", "kind": "other", "target_is_path": false, "runs": "harness",
        "origin": {"kind": "mcp", "server": "github"}})"));

    std::string error;
    const std::optional<ToolDefinition> back = from_json(json, error);
    REQUIRE(back.has_value());
    CHECK(error.empty());
    CHECK(apogee::agent::to_json(*back) == json);
    // The schema reads back as the same JSON (its keys in JSON's order).
    CHECK(nlohmann::json::parse(back->parameters_schema) ==
          nlohmann::json::parse(definition.parameters_schema));

    // No title and no server: the keys are left out, never written empty.
    ToolDefinition bare;
    bare.name = "read_file";
    bare.kind = "read";
    bare.target_is_path = true;
    const nlohmann::json plain = apogee::agent::to_json(bare);
    CHECK_FALSE(plain.contains("title"));
    CHECK(plain.at("origin") == nlohmann::json{{"kind", "native"}});
    CHECK(plain.at("runs") == "harness");

    // A later peer's field is ignored; a device's runs reads back.
    nlohmann::json later = json;
    later["from_a_later_build"] = 1;
    later["runs"] = "device";
    later["origin"] = {{"kind", "device"}, {"server", "studio-mac"}};
    const std::optional<ToolDefinition> device = from_json(later, error);
    REQUIRE(device.has_value());
    CHECK(device->runs == ToolRuns::Device);
    CHECK(device->origin.kind == ToolOriginKind::Device);
    CHECK(device->origin.server == "studio-mac");
}

TEST_CASE("a definition that cannot be read says why", "[agent][tool_definition][60a]") {
    std::string error;
    CHECK_FALSE(from_json(nlohmann::json::array(), error).has_value());
    CHECK(error == "a tool definition is a JSON object");
    CHECK_FALSE(from_json(nlohmann::json{{"input_schema", nlohmann::json::object()}}, error));
    CHECK(error == "a tool definition needs a string name");
    CHECK_FALSE(from_json(nlohmann::json{{"name", "x"}}, error));
    CHECK(error == "tool 'x' has no input_schema");
    nlohmann::json json = apogee::agent::to_json(planted());
    json["permission"] = "maybe";
    CHECK_FALSE(from_json(json, error));
    CHECK(error == "tool 'list_issues' has an unknown permission 'maybe'");
    json = apogee::agent::to_json(planted());
    json["runs"] = "server";
    CHECK_FALSE(from_json(json, error));
    CHECK(error == "tool 'list_issues' runs somewhere unknown: 'server'");
}

TEST_CASE("validate checks the name, the schema and the kind", "[agent][tool_definition][60a]") {
    CHECK(validate(planted()).empty());
    ToolDefinition definition = planted();
    definition.name = "";
    CHECK(validate(definition) == "a tool needs a name");
    definition.name = "has space";
    CHECK(validate(definition) ==
          "tool name 'has space' may hold only letters, digits, '_' and '-'");
    definition.name = std::string(65, 'a');
    CHECK(validate(definition).ends_with("is longer than 64 characters"));
    definition = planted();
    definition.parameters_schema = "[1]";
    CHECK(validate(definition) ==
          "tool 'list_issues' has an input schema that is not a JSON object");
    definition.parameters_schema = "{not json";
    CHECK_FALSE(validate(definition).empty());
    definition = planted();
    definition.kind = "";
    CHECK(validate(definition) == "tool 'list_issues' has no ACP kind");
    definition.kind = "teleport";
    CHECK(validate(definition) == "tool 'list_issues' has an unknown ACP kind 'teleport'");
    // A schema that does not parse rides the JSON form as its text.
    definition = planted();
    definition.parameters_schema = "{not json";
    CHECK(apogee::agent::to_json(definition).at("input_schema") == "{not json");
}

TEST_CASE("a native tool's class and hints are derived from its flags",
          "[agent][tool_definition][60a]") {
    struct Row {
        bool writes, edits, outbound, reaches_hosts;
        ToolPermission permission;
        bool read_only, destructive, open_world, gated;
    };

    // The derivation table (tools.md, "One definition for every tool").
    const Row rows[] = {
        {false, false, false, false, ToolPermission::Read, true, false, false, false},
        {true, true, false, false, ToolPermission::Edit, false, true, false, true},
        {true, false, false, false, ToolPermission::Write, false, true, false, true},
        {false, false, true, false, ToolPermission::Outbound, true, false, true, true},
        {false, false, false, true, ToolPermission::Read, true, false, true, false},
    };
    for (const Row& row : rows) {
        const Tool tool = flagged(row.writes, row.edits, row.outbound, row.reaches_hosts);
        INFO("writes " << row.writes << " edits " << row.edits << " outbound " << row.outbound
                       << " reaches_hosts " << row.reaches_hosts);
        const ToolDefinition definition = definition_of(tool);
        CHECK(definition.permission == row.permission);
        CHECK(apogee::agent::permission_class(tool) == row.permission);
        CHECK(apogee::agent::gated(tool) == row.gated);
        CHECK(definition.hints.read_only == row.read_only);
        CHECK(definition.hints.destructive == row.destructive);
        CHECK(definition.hints.open_world == row.open_world);
        CHECK(definition.runs == ToolRuns::Harness);
    }
    // An imported tool keeps its server's hints; its class still follows
    // the gate.
    Tool imported = flagged(true, false, false, false);
    imported.origin = {.kind = ToolOriginKind::Mcp, .server = "github"};
    imported.hints = {.read_only = false, .destructive = false, .open_world = true};
    const ToolDefinition definition = definition_of(imported);
    CHECK(definition.permission == ToolPermission::Write);
    CHECK_FALSE(definition.hints.destructive);
    CHECK(definition.hints.open_world);
}
