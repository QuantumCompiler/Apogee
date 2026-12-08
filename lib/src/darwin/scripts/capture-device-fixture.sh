#!/usr/bin/env bash
# capture-device-fixture.sh -- refresh the recorded device-tools fixtures (GUI
# 7b) from a real `apogee` binary, deliberately.
#
#   capture-device-fixture.sh <apogee-binary>
#
# Writes two files under tests/data/protocol/Fixtures/:
#   device-child.jsonl    the device child's own stdout (`apogee __device-tools
#                         --grant <folder> --device laptop`, the CLI's 60b): its
#                         `tools` line, a read answered at once, a write asked
#                         and allowed, a command asked and denied.
#   device-session.jsonl  a session announcing device tools (`chat --tools
#                         --device-tools`, its device named `local` over stdio)
#                         whose model calls a device's read: the `session`
#                         event's `capabilities.device_tools`, the
#                         `tool_request` and the turn after the result.
# The decoder and the device relay are held to them, so a change of the wire in
# a new CLI shows up as a failing test the day this is run against that CLI.
#
# The binary is a required argument (never an installed one by default), and
# runs in a throwaway HOME, APOGEE_HOME and folder, on the CLI's scripted mock
# backend: no model, no network, nothing of ~/.apogee touched.
set -euo pipefail

binary="${1:-}"
[[ -n "$binary" && -x "$binary" ]] || { echo "capture-device-fixture.sh: give the apogee binary to record (an executable path)" >&2; exit 1; }
binary="$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"
app_dir="$(cd "$(dirname "$0")/.." && pwd)"
fixtures="${app_dir}/tests/data/protocol/Fixtures"
sandbox="$(mktemp -d "${TMPDIR:-/tmp}/apogee-device-fixture.XXXXXX")"
trap 'rm -rf "$sandbox"' EXIT
mkdir -p "$sandbox/home" "$sandbox/apogee" "$sandbox/project"
export HOME="$sandbox/home" APOGEE_HOME="$sandbox/apogee" APOGEE_NO_UPDATE_CHECK=1
printf -- '- buy milk\n' >"$sandbox/project/notes.md"

cat >"$sandbox/apogee/actor.json" <<'JSON'
{"turns":[
 {"text":"","tool_calls":[{"name":"device__local__read_file","arguments":{"path":"notes.md"}}]},
 {"text":"The notes say: buy milk.","delay_ms":5}
]}
JSON
"$binary" config init </dev/null >/dev/null
"$binary" config add-backend actor --type mock --model-path "$sandbox/apogee/actor.json" </dev/null >/dev/null
"$binary" config set-default actor </dev/null >/dev/null

cd "$sandbox/project"
python3 -I - "$binary" "$sandbox/project" "$fixtures" <<'PY'
import json, os, subprocess, sys

binary, project, fixtures = sys.argv[1], sys.argv[2], sys.argv[3]

def start(argv):
    return subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, bufsize=1)

def send(child, line):
    child.stdin.write(json.dumps(line) + "\n")
    child.stdin.flush()

def finish(child, what):
    child.stdin.close()
    child.wait(timeout=30)
    if child.returncode != 0:
        sys.exit("%s exited with status %d: %s" % (what, child.returncode, child.stderr.read().strip()))

# The device child: a read (asked by nobody), a write (asked, allowed), a
# command (asked, denied).
device = start([binary, "__device-tools", "--grant", project, "--device", "laptop"])
recorded = []
def read_device():
    line = device.stdout.readline()
    if not line:
        sys.exit("the device child ended early: " + device.stderr.read().strip())
    recorded.append(line)
    return json.loads(line)

def call(call_id, name, arguments, answer=None):
    send(device, {"type": "tool_request", "call_id": call_id, "device": "laptop", "name": name, "arguments": arguments})
    while True:
        event = read_device()
        if event["type"] == "question" and answer is not None:
            send(device, {"type": "answer", "text": answer})
        if event["type"] == "tool_result" and event.get("call_id") == call_id:
            return event

declaration = read_device()
assert declaration["type"] == "tools", declaration
call("dt-1", "read_file", {"path": "notes.md"})
call("dt-2", "write_file", {"path": "notes.md", "content": "- buy milk\n- call home\n"}, answer="yes")
call("dt-3", "run_command", {"command": "echo hi"}, answer="no")
finish(device, "__device-tools")
with open(os.path.join(fixtures, "device-child.jsonl"), "w") as out:
    out.writelines(line.replace(project, "/Users/me/project") for line in recorded)

# A session that announces device tools, its device the driver itself.
session = start([binary, "chat", "--output-format", "stream-json", "--input-format", "stream-json", "--tools",
                 "--device-tools"])
send(session, {"type": "hello", "client": {"name": "Apogee", "version": "fixture"}, "wants": ["tools"]})
tools = dict(declaration)
tools["grant"] = "project"
tools.pop("device", None)
send(session, tools)
send(session, {"type": "user", "text": "What do my notes say?"})
lines = []
for line in session.stdout:
    lines.append(line)
    event = json.loads(line)
    if event["type"] == "tool_request":
        send(session, {"type": "tool_result", "call_id": event["call_id"], "content": "- buy milk\n", "is_error": False})
    if event["type"] in ("result", "error"):
        break
finish(session, "chat --device-tools")
with open(os.path.join(fixtures, "device-session.jsonl"), "w") as out:
    out.writelines(line.replace(project, "/Users/me/project") for line in lines)
PY
echo "capture-device-fixture.sh: $(wc -l <"$fixtures/device-child.jsonl" | tr -d ' ') and $(wc -l <"$fixtures/device-session.jsonl" | tr -d ' ') lines from $("$binary" version </dev/null | head -n 1)"
