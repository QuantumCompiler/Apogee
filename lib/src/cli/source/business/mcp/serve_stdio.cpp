#include "mcp/serve_stdio.h"

#include <exception>
#include <istream>
#include <memory>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

#include "contracts/utf8.h"

namespace apogee::mcp {
namespace {

void write_frame(std::ostream& out, const nlohmann::json& frame) {
    out << frame.dump() << '\n';
    out.flush();
}

/// One `tools/list` entry (60a): the definition at MCP's edge, its hints in
/// MCP's camelCase -- `title`, in the annotations as 2025-03-26 has it, only
/// when one is set.
[[nodiscard]] nlohmann::json listed(const ServedTool& tool) {
    nlohmann::json schema = nlohmann::json::parse(tool.parameters_schema, nullptr, false);
    if (schema.is_discarded() || !schema.is_object()) {
        schema = nlohmann::json{{"type", "object"}};
    }
    nlohmann::json annotations{{"readOnlyHint", tool.hints.read_only},
                               {"destructiveHint", tool.hints.destructive},
                               {"openWorldHint", tool.hints.open_world}};
    if (!tool.title.empty()) {
        annotations["title"] = harness::valid_utf8(tool.title);
    }
    return nlohmann::json{{"name", tool.name},
                          {"description", tool.description},
                          {"inputSchema", std::move(schema)},
                          {"annotations", std::move(annotations)}};
}

}  // namespace

int serve_stdio(std::istream& in, std::ostream& out, std::string_view server_name,
                std::string_view version, const std::vector<ServedTool>& tools,
                const Dispatch& dispatch, std::string_view instructions) {
    nlohmann::json initialized{
        {"protocolVersion", std::string{kProtocolVersion}},
        {"capabilities", {{"tools", nlohmann::json::object()}}},
        {"serverInfo", {{"name", std::string{server_name}}, {"version", std::string{version}}}}};
    if (!instructions.empty()) {
        // Text enters the server here, so it is mended here (58a): a reply
        // that is not UTF-8 would end the server at its dump.
        initialized["instructions"] = harness::valid_utf8(instructions);
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() > kMaxFrameBytes) {
            continue;
        }
        const nlohmann::json frame = nlohmann::json::parse(line, nullptr, false);
        if (frame.is_discarded() || !frame.is_object()) {
            continue;  // like the bundled servers: junk is skipped, never fatal
        }
        const std::string method = frame.value("method", std::string{});
        const bool has_id = frame.contains("id") && !frame["id"].is_null();
        const nlohmann::json id = has_id ? frame["id"] : nlohmann::json{};
        if (method == "initialize") {
            if (has_id) {
                write_frame(out, make_result(id, initialized));
            }
        } else if (method == "notifications/initialized") {
            // A notification: no reply.
        } else if (method == "tools/list") {
            nlohmann::json list = nlohmann::json::array();
            for (const ServedTool& tool : tools) {
                list.push_back(listed(tool));
            }
            if (has_id) {
                write_frame(out, make_result(id, {{"tools", std::move(list)}}));
            }
        } else if (method == "tools/call") {
            const nlohmann::json params = frame.contains("params") && frame["params"].is_object()
                                              ? frame["params"]
                                              : nlohmann::json::object();
            const std::string name = params.value("name", std::string{});
            const nlohmann::json args =
                params.contains("arguments") && params["arguments"].is_object()
                    ? params["arguments"]
                    : nlohmann::json::object();
            const ToolCallResult result = dispatch(name, args);
            if (has_id) {
                write_frame(
                    out,
                    make_result(id, {{"content", nlohmann::json::array(
                                                     {{{"type", "text"}, {"text", result.text}}})},
                                     {"isError", result.is_error}}));
            }
        } else if (has_id) {
            write_frame(out, make_error(id, kMethodNotFound, "method not found: " + method));
        }
        // An unknown notification is ignored.
    }
    return 0;
}

agent::ToolDefinition served_definition(std::string name, std::string description,
                                        const nlohmann::json& input_schema) {
    agent::ToolDefinition definition;
    definition.name = std::move(name);
    definition.description = std::move(description);
    definition.parameters_schema =
        input_schema.is_object() ? input_schema.dump() : std::string{R"({"type":"object"})"};
    definition.origin.kind = agent::ToolOriginKind::Served;
    return definition;
}

std::vector<ServedTool> read_only_tools(const agent::ToolRegistry& registry) {
    std::vector<ServedTool> out;
    for (const std::string& name : registry.names()) {
        const agent::Tool* tool = registry.find(name);
        if (tool == nullptr || tool->writes) {
            continue;
        }
        // The tool's own definition (60a): read-only, its open-world hint
        // from what it reaches.
        out.push_back(agent::definition_of(*tool));
    }
    return out;
}

Dispatch dispatch_through(const agent::ToolRegistry& registry, agent::PermissionChecker websites) {
    return [&registry, websites = std::move(websites)](std::string_view name,
                                                       const nlohmann::json& args) {
        const agent::Tool* tool = registry.find(name);
        ToolCallResult result;
        if (tool == nullptr || tool->writes) {
            result.is_error = true;
            result.text = "Error: no such tool '" + std::string{name} + "'";
            return result;
        }
        harness::ToolCall call;
        call.id = "stdio";
        call.name = std::string{name};
        call.arguments = args.dump();
        // Only read-only tools are served, and the gate never asks about
        // their own calls; a website one reaches while it runs (57x) is the
        // checker's to decide, with nobody to ask.
        agent::DispatchContext context;
        context.permission = websites;
        const agent::ToolOutcome outcome = agent::dispatch(registry, call, context);
        result.text = outcome.content;
        result.is_error = outcome.is_error;
        return result;
    };
}

namespace {

/// `tools` and `dispatch` grown by `answers`, each listed after them with
/// `read_only` as its hint -- the one body `with_reads` and `with_calls`
/// share.
[[nodiscard]] ServedSet grown(std::vector<ServedTool> tools, Dispatch dispatch,
                              std::vector<ServedRead> answers, bool read_only) {
    std::set<std::string> names;
    for (const ServedTool& tool : tools) {
        names.insert(tool.name);
    }
    for (ServedRead& answer : answers) {
        if (!names.insert(answer.definition.name).second) {
            throw std::invalid_argument("the " + std::string{read_only ? "read" : "call"} + " '" +
                                        answer.definition.name +
                                        "' would shadow a tool of the same name");
        }
        // The one place a served read or call is classified (60a): a read
        // never asks and changes nothing; a call is the config's to list,
        // never prompted, and destroys nothing.
        agent::ToolDefinition& definition = answer.definition;
        definition.origin.kind = agent::ToolOriginKind::Served;
        definition.runs = agent::ToolRuns::Harness;
        definition.hints =
            agent::ToolHints{.read_only = read_only, .destructive = false, .open_world = false};
        definition.permission =
            read_only ? agent::ToolPermission::Read : agent::ToolPermission::Listed;
        definition.kind = read_only ? "read" : "other";
        tools.push_back(definition);
    }
    auto shared = std::make_shared<const std::vector<ServedRead>>(std::move(answers));
    Dispatch dispatched = [shared, fallback = std::move(dispatch)](std::string_view name,
                                                                   const nlohmann::json& args) {
        for (const ServedRead& answer : *shared) {
            if (answer.definition.name != name) {
                continue;
            }
            ToolCallResult result;
            try {
                result = answer.answer(args);
            } catch (const std::exception& e) {
                result.text = std::string{"Error: "} + e.what();
                result.is_error = true;
            }
            // Text enters the server here, so it is mended here: a frame
            // that is not UTF-8 would end the server at the reply's dump.
            result.text = harness::valid_utf8(result.text);
            return result;
        }
        return fallback(name, args);
    };
    return ServedSet{std::move(tools), std::move(dispatched)};
}

}  // namespace

ServedSet with_reads(std::vector<ServedTool> tools, Dispatch dispatch,
                     std::vector<ServedRead> reads) {
    return grown(std::move(tools), std::move(dispatch), std::move(reads), /*read_only=*/true);
}

ServedSet with_calls(ServedSet set, std::vector<ServedCall> calls) {
    return grown(std::move(set.tools), std::move(set.dispatch), std::move(calls),
                 /*read_only=*/false);
}

}  // namespace apogee::mcp
