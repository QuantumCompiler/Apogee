#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

#include "agent/tool.h"
#include "mcp/types.h"

/// The server side of the same four methods, over a process's own stdin and
/// stdout -- so Apogee hosts an MCP server with nothing to install: `command:
/// apogee, args: ["mcp", "serve"]` (54a; the hidden `__mcp-tools` its alias).
///
/// **stdout carries JSON-RPC and nothing else.** Anything a served tool
/// wants to say goes to stderr. Malformed frames are skipped, a notification
/// gets no reply, and an unknown method with an id gets `-32601`.
namespace apogee::mcp {

/// A served tool is a tool definition (60a): `tools/list` writes its name,
/// description and schema, its `title` when it has one, and MCP's
/// `readOnlyHint`, `destructiveHint` and `openWorldHint` from its hints.
using ServedTool = agent::ToolDefinition;

/// A definition for a read or call served beside a registry's tools, from
/// what its declaration says: its name, its description and its arguments'
/// schema (`{"type":"object"}` when that is not an object). `with_reads` and
/// `with_calls` give it the rest -- origin `served`, its class and hints.
[[nodiscard]] agent::ToolDefinition served_definition(std::string name, std::string description,
                                                      const nlohmann::json& input_schema);

using Dispatch = std::function<ToolCallResult(std::string_view name, const nlohmann::json& args)>;

/// Serves until `in` hits EOF. Returns 0 on a clean EOF.
///
/// `instructions` (58a) is what `initialize` tells a host the server is for,
/// MCP's `instructions` field -- a host such as Claude Code puts it in its
/// model's system prompt. Empty leaves the field out, so the reply is the one
/// an older server gave (ADR 0006: a new field, never a changed one); text
/// that is not UTF-8 is mended where it enters, never ending the server.
int serve_stdio(std::istream& in, std::ostream& out, std::string_view server_name,
                std::string_view version, const std::vector<ServedTool>& tools,
                const Dispatch& dispatch, std::string_view instructions = {});

/// The read-only tools of a registry, as served tools; the dispatch that
/// runs them. What `apogee mcp serve` serves first: a writing tool is
/// withheld because the permission gate lives in the loop, not in a server.
/// `websites` decides a website a served tool reaches while it runs -- the
/// git review fetch's host (57x) -- with nobody to ask, so only what it
/// allows is reached; with none, no website is.
[[nodiscard]] std::vector<ServedTool> read_only_tools(const agent::ToolRegistry& registry);
[[nodiscard]] Dispatch dispatch_through(const agent::ToolRegistry& registry,
                                        agent::PermissionChecker websites = {});

/// A read served beside a registry's tools (54a): listed as a tool marked
/// read-only, and answered by its own function -- the document the CLI
/// prints for the same question, or an error result saying why not. How
/// `apogee mcp serve` serves Apogee's status reads with no rendering of its
/// own: each `answer` calls the function its command prints from.
struct ServedRead {
    /// What it is, declared once (`served_definition`).
    agent::ToolDefinition definition;
    std::function<ToolCallResult(const nlohmann::json& args)> answer;
};

/// What a server lists and how it answers.
struct ServedSet {
    std::vector<ServedTool> tools;
    Dispatch dispatch;
};

/// `tools` and `dispatch`, grown by `reads` (54a): each read listed after the
/// tools, in order, defined as a read (60a: origin `served`, class `read`,
/// kind `read`, read-only, neither destructive nor open-world), and called
/// by its own name -- its text
/// mended to UTF-8 where it enters, and an exception it throws said as an
/// error result, never the server's end. Every other name goes to `dispatch`.
/// Tools are only ever added, never shadowed: a read named like a served
/// tool, or like another read, throws `std::invalid_argument`.
[[nodiscard]] ServedSet with_reads(std::vector<ServedTool> tools, Dispatch dispatch,
                                   std::vector<ServedRead> reads);

/// A call served beside the reads (54b): the same shape as a read -- listed,
/// and answered by its own function -- but one that makes a model call, so
/// listed with `readOnlyHint` false. What the person's config lists, and
/// nothing a host can ask for.
using ServedCall = ServedRead;

/// `set` grown by `calls` (54b) as `with_reads` grows a set: each call listed
/// after what `set` lists, in order, defined as a listed call (60a: origin
/// `served`, class `listed`, kind `other`, and `read_only: false,
/// destructive: false, open_world: false` -- a bounded local model call or a
/// rebuild of the person's own material, never a destructive one), called by its
/// own name, its text mended to UTF-8 and an exception said as an error
/// result. A call named like anything `set` lists, or like another call,
/// throws `std::invalid_argument`.
[[nodiscard]] ServedSet with_calls(ServedSet set, std::vector<ServedCall> calls);

}  // namespace apogee::mcp
