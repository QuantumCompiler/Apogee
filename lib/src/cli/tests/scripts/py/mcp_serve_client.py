#!/usr/bin/env python3
"""An external MCP client for `apogee mcp serve` (54a), over stdio.

Spawns the binary's MCP server under each spelling it answers to -- the
public `mcp serve` and the hidden alias `__mcp-tools` -- speaks JSON-RPC to it
line by line as any MCP host would, and checks that:

- stdout carries JSON-RPC frames and nothing else;
- every spelling lists the same tools, every one marked read-only, no writer
  among them, the status reads last and in order -- 54a's five, then 58b's
  graph and knowledge reads;
- each status read answers with the document `apogee <verb>
  --output-format json` printed for the same question, byte for byte (58b's
  `graph_report` with the Markdown `apogee graph report` printed).

With `--callables=<name,...>` (54b), the calls the config lists follow the
status reads, each marked not read-only, and a call's expected text is what
the command it serves printed -- `apogee complete -m <backend> ...` for the
served `complete`.

And (58a) `initialize` carries `instructions`: a string, not empty, within
the 2,000-character bound, the same under both spellings. With
`--instructions-out=<path>` it is written there, for the caller to hold to
what the setup holds.

58c: `mcp serve --profile all` is a third spelling of the same server, its
list and introduction the other two's exactly. With `--profile=knowledge`
the client instead holds `mcp serve --profile knowledge` to the full set
`mcp serve` lists: the same tools, each entry as the full set lists it and in
its place, less the file and git tools a coding host has -- none of which is
listed or named in its introduction -- and every call answering as it does in
the full set. `--instructions-out` then writes the profile's introduction.

usage: mcp_serve_client.py <apogee-binary> <calls.json> [--callables=<name,...>]
                           [--instructions-out=<path>] [--profile=knowledge]

60a: every entry's annotations carry `destructiveHint` (false for every
served tool, the calls included) and `openWorldHint` (true only for the git
tools whose review fetch reaches a host).

`calls.json` is a list of {"tool": ..., "arguments": {...}, "expect": <path
of the CLI's JSON output>}. Exit 0 on success; a failure names what differed.
The server's lifetime is bounded by its stdin: every request is written, the
pipe closed, and the server exits at EOF.
"""

import json
import subprocess
import sys

STATUS_READS = ["models_list", "models_status", "train_status", "train_versions", "check",
                # 58b: the graphs and the knowledge records, after 54a's five.
                "list_graphs", "graph_stats", "graph_report", "knowledge_list",
                "knowledge_info", "knowledge_query"]
WRITERS = ("write_file", "edit_file", "write_note", "run_command")
# The served tools that reach a host while they run (57x): git's review fetch.
OPEN_WORLD = ("git_log", "git_diff")
# 58c: `--profile all` is the full set by another spelling.
SPELLINGS = (["mcp", "serve"], ["__mcp-tools"], ["mcp", "serve", "--profile", "all"])
# 58c: what the knowledge profile leaves out -- a coding host's own file and
# git reads (the git four only where the build serves them).
HOST_DUPLICATES = ("read_file", "list_directory", "search_files", "grep_files",
                   "git_status", "git_log", "git_diff", "git_show")
# 58a: the most the introduction may run to.
INSTRUCTIONS_BOUND = 2000


def fail(message):
    print("mcp_serve_client: " + message, file=sys.stderr)
    sys.exit(1)


def converse(binary, spelling, calls):
    requests = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize",
         "params": {"protocolVersion": "2025-03-26", "capabilities": {},
                    "clientInfo": {"name": "mcp-serve-client", "version": "1"}}},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
    ]
    for index, call in enumerate(calls):
        requests.append({"jsonrpc": "2.0", "id": 10 + index, "method": "tools/call",
                         "params": {"name": call["tool"], "arguments": call["arguments"]}})
    stdin = "".join(json.dumps(request) + "\n" for request in requests)
    completed = subprocess.run([binary] + spelling, input=stdin, capture_output=True,
                               text=True, timeout=120, check=False)
    words = " ".join(spelling)
    if completed.returncode != 0:
        fail("%s exited %d: %s" % (words, completed.returncode, completed.stderr))
    replies = {}
    for line in completed.stdout.splitlines():
        try:
            frame = json.loads(line)
        except ValueError:
            fail("%s: stdout carried a line that is not JSON-RPC: %r" % (words, line))
        replies[frame.get("id")] = frame
    return replies


def main():
    if len(sys.argv) < 3:
        fail("usage: mcp_serve_client.py <apogee-binary> <calls.json> [--callables=<name,...>]"
             " [--instructions-out=<path>] [--profile=knowledge]")
    binary, calls_path = sys.argv[1], sys.argv[2]
    callables = []
    instructions_out = None
    profile = None
    for argument in sys.argv[3:]:
        if argument.startswith("--callables="):
            callables = [name for name in argument[len("--callables="):].split(",") if name]
        elif argument.startswith("--instructions-out="):
            instructions_out = argument[len("--instructions-out="):]
        elif argument == "--profile=knowledge":
            profile = "knowledge"
        else:
            fail("unknown argument: " + argument)
    # The full set first, then the profile held to it (58c).
    spellings = SPELLINGS if profile is None else (["mcp", "serve"],
                                                  ["mcp", "serve", "--profile", profile])
    tail = STATUS_READS + callables
    with open(calls_path, encoding="utf-8") as handle:
        calls = json.load(handle)

    listings = []
    introductions = []
    for spelling in spellings:
        words = " ".join(spelling)
        replies = converse(binary, spelling, calls)
        initialized = replies.get(1, {}).get("result", {})
        if "tools" not in initialized.get("capabilities", {}):
            fail("%s: initialize did not offer tools: %r" % (words, replies.get(1)))
        instructions = initialized.get("instructions")
        if not isinstance(instructions, str) or not instructions:
            fail("%s: initialize carried no instructions: %r" % (words, replies.get(1)))
        if len(instructions.encode("utf-8")) > INSTRUCTIONS_BOUND:
            fail("%s: the instructions pass the bound: %d bytes"
                 % (words, len(instructions.encode("utf-8"))))
        introductions.append(instructions)
        tools = replies.get(2, {}).get("result", {}).get("tools", [])
        names = [tool["name"] for tool in tools]
        if names[-len(tail):] != tail:
            fail("%s: the status reads and calls are not listed last, in order: %s"
                 % (words, names))
        for tool in tools:
            annotations = tool.get("annotations", {})
            read_only = annotations.get("readOnlyHint")
            if tool["name"] in callables:
                if read_only is not False:
                    fail("%s: the call %s is not marked as one" % (words, tool["name"]))
            elif read_only is not True:
                fail("%s: %s is not marked read-only" % (words, tool["name"]))
            # 60a: every hint is written, since a host reads MCP's default for
            # one left out (a missing destructiveHint is true). Nothing served
            # destroys anything; only the git tools' review fetch reaches out.
            if annotations.get("destructiveHint") is not False:
                fail("%s: %s is not marked non-destructive: %r"
                     % (words, tool["name"], annotations))
            open_world = annotations.get("openWorldHint")
            if open_world is not (tool["name"] in OPEN_WORLD):
                fail("%s: %s has openWorldHint %r" % (words, tool["name"], open_world))
            if tool.get("inputSchema", {}).get("type") != "object":
                fail("%s: %s has no object input schema" % (words, tool["name"]))
        for writer in WRITERS:
            if writer in names:
                fail("%s: a writing tool was listed: %s" % (words, writer))
        listings.append(tools)

        for index, call in enumerate(calls):
            reply = replies.get(10 + index)
            if reply is None:
                fail("%s: no reply to %s" % (words, call["tool"]))
            result = reply.get("result", {})
            if result.get("isError"):
                fail("%s: %s answered an error: %r" % (words, call["tool"], result))
            text = result.get("content", [{}])[0].get("text", "")
            with open(call["expect"], encoding="utf-8") as handle:
                expected = handle.read()
            if expected.endswith("\n"):
                expected = expected[:-1]
            if text != expected:
                fail("%s: %s differs from the CLI's JSON:\n  tool: %s\n  cli:  %s"
                     % (words, call["tool"], text, expected))
            print("%s: %s is the CLI's document, byte for byte" % (words, call["tool"]))

    if profile is not None:
        # A profile only drops whole toolsets: what it keeps is the full
        # set's own entries, in their places, and nothing else.
        kept = [tool for tool in listings[0] if tool["name"] not in HOST_DUPLICATES]
        if listings[1] != kept:
            fail("mcp serve --profile %s is not the full set less the host's tools:\n  full: %s"
                 "\n  profile: %s" % (profile, [t["name"] for t in listings[0]],
                                      [t["name"] for t in listings[1]]))
        if len(kept) == len(listings[0]):
            fail("the full set held none of the host's tools, so nothing was dropped")
        for dropped in HOST_DUPLICATES:
            if dropped in introductions[1]:
                fail("mcp serve --profile %s's introduction names %s, which it does not serve"
                     % (profile, dropped))
        if instructions_out is not None:
            with open(instructions_out, "w", encoding="utf-8") as handle:
                handle.write(introductions[1])
        print("mcp_serve_client: OK (%d tools in the full set, %d under --profile %s)"
              % (len(listings[0]), len(listings[1]), profile))
        return
    for index in range(1, len(spellings)):
        words = " ".join(spellings[index])
        if listings[index] != listings[0]:
            fail("mcp serve and %s list different tools" % words)
        if introductions[index] != introductions[0]:
            fail("mcp serve and %s introduce themselves differently" % words)
    if instructions_out is not None:
        with open(instructions_out, "w", encoding="utf-8") as handle:
            handle.write(introductions[0])
    print("mcp_serve_client: OK (%d tools under every spelling)" % len(listings[0]))


if __name__ == "__main__":
    main()
