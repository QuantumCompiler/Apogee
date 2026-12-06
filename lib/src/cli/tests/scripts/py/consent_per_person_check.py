#!/usr/bin/env python3
"""Consent goes to the session's person (63d) on the real binary.

`apogee serve --port 0` with a member, Alice, and her paired test device,
driven over `/v1/harness/machine` by the standard-library WebSocket client:

  * her session's permission card offers `always` "for you on this server";
  * her `always` lands in her own grants (`people/<her id>/grants.json`,
    `0600` in her `0700` folder) and says so in a `notice`; the shared config is byte for
    byte as it was;
  * her next call of the same tool is answered by that grant, unasked;
  * the owner's listing of her session names no tool and no target;
  * at the server's prompt, `people grants Alice --json` shows the tool and a
    website count, `--forget-all` clears them, and the audit holds the
    answer and the clearing with no target.

Usage: consent_per_person_check.py <apogee-binary> <work-dir>
"""

import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ws_client  # noqa: E402
from machine_network_check import Server, write_script  # noqa: E402


def mode(path):
    return stat.S_IMODE(os.stat(path).st_mode)


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    apogee, work = sys.argv[1], sys.argv[2]
    os.makedirs(os.path.dirname(work), exist_ok=True)
    work = tempfile.mkdtemp(prefix=os.path.basename(work) + ".", dir=os.path.dirname(work))
    try:
        return run(apogee, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def run(apogee, work):
    home = os.path.join(work, "home")
    space = os.path.realpath(os.path.join(work, "workspace"))
    for folder in (home, space):
        os.makedirs(folder)
    env = dict(os.environ, APOGEE_HOME=home, APOGEE_NO_UPDATE_CHECK="1", HOME=work)
    for key in ("ANTHROPIC_API_KEY", "OPENAI_API_KEY", "GEMINI_API_KEY", "GOOGLE_API_KEY"):
        env.pop(key, None)

    write = {"name": "write_file", "arguments": {"path": "out.txt", "content": "new\n"}}
    write_script(os.path.join(work, "writer.json"), [
        {"tool_calls": [dict(write, id="w-1")]}, {"text": "1: {{last_tool_result}}"},
        {"tool_calls": [dict(write, id="w-2")]}, {"text": "2: {{last_tool_result}}"},
    ])

    def apogee_run(*args, check=True):
        return subprocess.run([apogee, *args], env=env, check=check, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True)

    for args in (["config", "init"],
                 ["config", "add-backend", "mock", "--type", "mock", "--model", "mock-1"],
                 ["config", "add-backend", "writer", "--type", "mock", "--model", "mock-w",
                  "--model-path", os.path.join(work, "writer.json")],
                 ["config", "set-default", "mock"],
                 ["people", "add", "Alice", "--allow", "tools:edit"]):
        apogee_run(*args)
    alice_token = apogee_run("devices", "pair", "--print-token", "--name", "alice-phone",
                             "--for", "Alice").stdout.strip()
    owner_token = apogee_run("devices", "pair", "--print-token", "--name",
                             "phone").stdout.strip()
    if not alice_token.startswith("apd_") or not owner_token.startswith("apd_"):
        print("consent_per_person: no device token", file=sys.stderr)
        return 1
    people = json.loads(apogee_run("people", "list", "--output-format", "json").stdout)
    alice_id = next(p["id"] for p in people["data"] if p["name"] == "Alice")
    config_dir = os.path.join(home, "config")
    config_file = os.path.join(config_dir, "config.json")
    with open(config_file, "rb") as handle:
        config_before = handle.read()
    grants_file = os.path.join(home, "people", alice_id, "grants.json")

    failures = []
    seen = []

    def record(events):
        seen.extend(events)
        return events

    server = Server(apogee, env, work, "--workspace", space)
    try:
        alice = server.connect(alice_token)
        alice.send({"type": "net_connect", "session": "new", "model": "writer"})
        record(alice.until_type("net_connected"))
        alice.send({"type": "user", "text": "write it"})
        asked = record(alice.until_type("question"))[-1]
        options = asked.get("questions", [{}])[0].get("options", [])
        if not any("for you on this server" in o.get("description", "") for o in options):
            failures.append(f"her card does not offer always for her: {options}")
        # The owner's listing while she is asked: no tool, no target.
        status, body = server.get("/v1/harness/machine/sessions", owner_token)
        seen.append(body)
        if status != 200:
            failures.append(f"the owner's listing got {status}")
        elif "out.txt" in body or "write_file" in body:
            failures.append(f"the owner's listing names her question: {body}")
        alice.send({"type": "answer", "text": "always"})
        first = record(alice.until_type("result"))
        notices = [e.get("text", "") for e in first if e.get("type") == "notice"]
        if not any("always allowed for you on this server" in n for n in notices):
            failures.append(f"no notice of where her always landed: {notices}")
        # The next call of the tool: answered by her grant, unasked.
        alice.send({"type": "user", "text": "again"})
        second = record(alice.until_type("result"))
        if "question" in [e.get("type") for e in second]:
            failures.append("her grant did not answer her next call")
        if "denied" in second[-1].get("text", ""):
            failures.append(f"her next call was denied: {second[-1]}")
        alice.send({"type": "net_end"})
        try:
            alice.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass
    except (ws_client.Closed, TimeoutError, ws_client.UpgradeRefused) as e:
        failures.append(f"a connection failed: {e!r}")
    finally:
        code = server.stop()
        log = server.log()
    if code not in (0, 143, -15):
        failures.append(f"serve exited {code}: {log[-2000:]}")

    # Her grants: hers, private; the shared config untouched.
    with open(config_file, "rb") as handle:
        if handle.read() != config_before:
            failures.append("her always changed the shared config")
    if not os.path.exists(grants_file):
        failures.append("her always was not kept in her grants")
    else:
        if os.name == "posix" and mode(grants_file) & 0o077:
            failures.append(f"her grants file is {oct(mode(grants_file))}, not private")
        if os.name == "posix" and mode(os.path.dirname(grants_file)) & 0o077:
            failures.append("her folder is not private")

    # The owner at the server's prompt: her tools and a website count.
    shown = json.loads(apogee_run("people", "grants", "Alice", "--json").stdout)
    if [t["name"] for t in shown.get("tools", [])] != ["write_file"] or \
            shown.get("websites") != 0 or "hosts" in shown:
        failures.append(f"people grants Alice shows {shown}")
    apogee_run("people", "grants", "Alice", "--forget-all")
    if os.path.exists(grants_file):
        failures.append("--forget-all left her grants")
    audit = apogee_run("audit", "list", "--output-format", "json").stdout
    if "permission answer" not in audit:
        failures.append("her answer is not in the audit")
    if "people grants forget-all" not in audit:
        failures.append("the clearing is not in the audit")
    if "out.txt" in audit:
        failures.append("the audit holds her call's target")
    everything = json.dumps(seen) + log
    for token in (alice_token, owner_token):
        if token in everything:
            failures.append("a device token appears in what the server said")

    if failures:
        print("consent_per_person: consent does not go to its person", file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1
    print("consent_per_person: her card, her always in her grants, answered unasked after, "
          "the owner's view and clearing, the audit - OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
