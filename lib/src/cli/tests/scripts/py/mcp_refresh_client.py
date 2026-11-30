#!/usr/bin/env python3
"""An external MCP client for `apogee mcp serve`'s graph_update (58d), over stdio.

Spawns `apogee mcp serve` as any MCP host would and holds the served refresh
of a code graph the config lists `update` under:

- stdout carries JSON-RPC frames and nothing else;
- graph_update is listed last, marked as not read-only, its one argument the
  graph -- the listed names its enum, no other property, no other argument
  taken -- and the introduction says it is the server's write and names it;
- a call re-parses the graph's recorded source trees (one file changed since
  the build, so `1 parsed`), and a following graph_query finds the function
  the change added;
- a path is refused by name, and the call is narrated on stderr.

With `--absent`, the listing has been taken back: graph_update is not
listed, and a call to it is no tool.

usage: mcp_refresh_client.py <apogee-binary> <graph> <new-function> [--absent]
Exit 0 on success; a failure names what differed.
"""

import json
import subprocess
import sys


def fail(message):
    print("mcp_refresh_client: " + message, file=sys.stderr)
    sys.exit(1)


def main():
    if len(sys.argv) < 4:
        fail("usage: mcp_refresh_client.py <apogee-binary> <graph> <new-function> [--absent]")
    binary, graph, function = sys.argv[1], sys.argv[2], sys.argv[3]
    absent = "--absent" in sys.argv[4:]
    requests = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize",
         "params": {"protocolVersion": "2025-03-26", "capabilities": {},
                    "clientInfo": {"name": "mcp-refresh-client", "version": "1"}}},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call",
         "params": {"name": "graph_update", "arguments": {"graph": graph}}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call",
         "params": {"name": "graph_query", "arguments": {"graph": graph, "question": function}}},
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call",
         "params": {"name": "graph_update", "arguments": {"graph": graph, "path": "/etc"}}},
    ]
    stdin = "".join(json.dumps(request) + "\n" for request in requests)
    completed = subprocess.run([binary, "mcp", "serve"], input=stdin, capture_output=True,
                               text=True, timeout=120, check=False)
    if completed.returncode != 0:
        fail("mcp serve exited %d: %s" % (completed.returncode, completed.stderr))
    replies = {}
    for line in completed.stdout.splitlines():
        try:
            frame = json.loads(line)
        except ValueError:
            fail("stdout carried a line that is not JSON-RPC: %r" % line)
        replies[frame.get("id")] = frame

    def text_of(reply_id):
        result = replies.get(reply_id, {}).get("result", {})
        return result.get("isError"), result.get("content", [{}])[0].get("text", "")

    tools = replies.get(2, {}).get("result", {}).get("tools", [])
    names = [tool["name"] for tool in tools]
    instructions = replies.get(1, {}).get("result", {}).get("instructions", "")
    if absent:
        if "graph_update" in names:
            fail("graph_update is listed though its listing was taken back")
        is_error, text = text_of(10)
        if not is_error or text != "Error: no such tool 'graph_update'":
            fail("graph_update answered though not listed: %r" % text)
        if "graph_update" in instructions or "read-only face" not in instructions:
            fail("the introduction does not say the read-only face: %r" % instructions)
        print("mcp_refresh_client: OK (graph_update absent)")
        return

    if not names or names[-1] != "graph_update":
        fail("graph_update is not listed last: %s" % names)
    update = tools[-1]
    if update.get("annotations", {}).get("readOnlyHint") is not False:
        fail("graph_update is not marked as a call")
    schema = update.get("inputSchema", {})
    if sorted(schema.get("properties", {})) != ["graph"]:
        fail("graph_update takes more than the graph: %r" % schema)
    if schema["properties"]["graph"].get("enum") != [graph]:
        fail("graph_update's enum is not the listed graph: %r" % schema)
    if schema.get("additionalProperties") is not False or schema.get("required") != ["graph"]:
        fail("graph_update's schema leaves room for another argument: %r" % schema)
    if "read-only face" in instructions or "graph_update" not in instructions:
        fail("the introduction does not say what the server writes: %r" % instructions)

    is_error, text = text_of(10)
    if is_error or "1 parsed" not in text or not text.startswith("Updating the code of"):
        fail("graph_update did not re-parse the changed file: %r" % text)
    is_error, text = text_of(11)
    if is_error or function not in text:
        fail("graph_query does not see %s after the update: %r" % (function, text))
    is_error, text = text_of(12)
    if not is_error or "'path' is not an argument graph_update takes" not in text:
        fail("a path given to graph_update was not refused by name: %r" % text)
    if "apogee mcp serve: update on '%s': 1 file(s) re-parsed" % graph not in completed.stderr:
        fail("the update was not narrated on stderr: %r" % completed.stderr)
    print("mcp_refresh_client: OK (graph_update re-parsed %s, graph_query sees %s)"
          % (graph, function))


if __name__ == "__main__":
    main()
