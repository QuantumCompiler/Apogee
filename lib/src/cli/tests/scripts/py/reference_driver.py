#!/usr/bin/env python3
"""The reference driver for Apogee's machine mode -- and its test-lock.

This file is deliberately two things at once. It is the **worked example** a
GUI author reads to see how little it takes to drive Apogee: spawn it once,
write one JSON object per line to its stdin, read one JSON object per line back.
And it is the **test** that the example stays true, by reconstructing the
conversation from the event stream and checking that reconstruction against
what the terminal renderer printed for the same prompt.

That check is the point. Machine mode earns its keep only if a driver sees
exactly what a terminal user sees. Three independent paths have to agree:

  1. the answer_delta chunks, concatenated
  2. the terminal result event's `text`
  3. what `apogee complete` printed in text mode

If they ever disagree, one surface has grown a behaviour the other lacks, which
is the failure the shared Reporter seam exists to prevent.

Two disciplines a real driver needs, both exercised here:

  * **Ignore unknown event types.** New types are added without a version bump,
    so a driver that treats an unfamiliar type as an error breaks on upgrade.
  * **Drop `thinking*` events.** Reasoning is distinctly typed precisely so a
    driver can discard it. Dropping every thinking event must leave exactly the
    answer.

And the launch, both ways (M29): a session under a suite names it on its
`session` event and says what it takes of the machine as a `notice` after it;
a launch the child refuses writes no `session` at all -- stdout closes empty,
the child exits 1, and stderr says why.

And since 59b, the other transport: `--transport network` drives the same
conversation over a paired device's WebSocket to `apogee serve`
(`/v1/harness/machine`) and requires the same events in the same order as
over stdio -- `seq`, the session's ids and the network's own `net_*` lines
aside. One protocol, two transports. Since 60c the same holds for an app's
own tool: declared by a `tools` line, called, answered by the driver's own
`tool_result` -- the exchange identical on both transports.

Usage: reference_driver.py [--transport stdio|network] <apogee-binary> <work-dir>
"""

import json
import os
import shutil
import subprocess
import tempfile
import sys


def drive(apogee, env, prompts, flags=()):
    """Run ONE apogee child through several turns, the way a GUI would.

    The child stays alive across turns -- that is the whole reason machine mode
    is a persistent stdio process rather than a subprocess per question. It
    keeps conversation history in one place, and it is why the transcript
    written at exit contains the whole conversation.
    """
    child = subprocess.Popen(
        # Both directions, explicitly. `--input-format` alone would be
        # refused: a driven session speaks the protocol both ways.
        [apogee, "chat",
         "--output-format", "stream-json",
         "--input-format", "stream-json", *flags],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
        text=True,
        bufsize=1,
    )

    for prompt in prompts:
        child.stdin.write(json.dumps({"type": "user", "text": prompt}) + "\n")
    child.stdin.close()

    turns = []           # one reconstructed answer per turn
    results = []         # the text each result event reported
    session = None
    answer = []
    dropped = []
    notices = []

    for line in child.stdout:
        line = line.strip()
        if not line:
            continue

        event = json.loads(line)          # every line is a JSON object
        kind = event.get("type")

        if kind == "session":
            session = event
        elif kind == "answer_start":
            answer = []
        elif kind == "answer_delta":
            answer.append(event["text"])
        elif kind == "answer_end":
            turns.append("".join(answer))
        elif kind == "result":
            results.append(event["text"])
        elif kind == "error":
            print(f"driver: apogee reported: {event['message']}", file=sys.stderr)
        elif kind == "notice":
            # Words for the user that are neither progress nor an error: shown
            # and kept, never fatal.
            notices.append(event["text"])
        else:
            # thinking, thinking_delta, tool_status, and anything a later build
            # introduces. Dropping them silently is REQUIRED of a driver, not a
            # shortcut taken here.
            dropped.append(kind)

    code = child.wait(timeout=60)
    return {"session": session, "turns": turns, "results": results, "dropped": dropped,
            "notices": notices, "stderr": child.stderr.read(), "code": code}


# An app's own tool (60c), declared the same way on both transports: the
# model's call comes back as a `tool_request`, and the driver -- the app --
# answers it with a `tool_result` the answer then carries.
OWN_TOOL = {"name": "search_postings", "description": "Searches the app's own job store.",
            "input_schema": {"type": "object", "properties": {"q": {"type": "string"}}},
            "permission": "client", "kind": "search", "runs": "client"}


def answer_request(event):
    """The driver's side of a client call: its own code runs it."""
    return {"type": "tool_result", "call_id": event["call_id"], "content": "[3 postings]",
            "is_error": False}


def drive_network(apogee, env, work, prompts, name="driver", connect=None, declare=False):
    """The same conversation over the network: one device, one session."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import re
    import signal
    import time
    import ws_client

    token = subprocess.run([apogee, "devices", "pair", "--print-token", "--name", name],
                           env=env, check=True, capture_output=True, text=True,
                           stdin=subprocess.DEVNULL).stdout.strip()
    space = os.path.join(work, "space")
    os.makedirs(space, exist_ok=True)
    err_path = os.path.join(work, "serve.err")
    with open(err_path, "w", encoding="utf-8") as err:
        server = subprocess.Popen([apogee, "serve", "--port", "0", "--workspace", space],
                                  env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                  stderr=err)
        try:
            port = None
            deadline = time.monotonic() + 30
            while port is None and time.monotonic() < deadline:
                with open(err_path, encoding="utf-8") as handle:
                    found = re.search(r"listening on http://127\.0\.0\.1:(\d+)", handle.read())
                if found:
                    port = int(found.group(1))
                elif server.poll() is not None:
                    break
                time.sleep(0.05)
            if port is None:
                raise RuntimeError("serve never listened")
            device = ws_client.Connection("127.0.0.1", port, token=token)
            device.send(dict({"type": "net_connect", "session": "new"}, **(connect or {})))
            events = device.until_type("net_connected")
            if declare:
                device.send({"type": "tools", "tools": [OWN_TOOL]})
                time.sleep(0.5)  # the tools line reaches the child before the turn
            for prompt in prompts:
                device.send({"type": "user", "text": prompt})
                while True:
                    events += device.until(
                        lambda e: e.get("type") in ("result", "error", "tool_request"))
                    if events[-1].get("type") != "tool_request":
                        break
                    device.send(answer_request(events[-1]))
            device.send({"type": "net_end"})
            try:
                events += device.until(lambda e: False, timeout=20)
            except (ws_client.Closed, TimeoutError):
                pass
        finally:
            server.send_signal(signal.SIGTERM)
            server.wait(timeout=30)
    return events


# The device-tools lines (60b) a served session announces and a stdio one
# started without --device-tools does not.
DEVICE_EVENTS = {"tool_request", "tool_cancel"}
DEVICE_ACCEPTS = {"tools", "tool_progress", "tool_result"}


def stripped(events):
    """What a stream says with the network's numbering and ids taken off --
    and, since 59c, what only a served session says: its `queued` events
    and their announcement in `capabilities.events`, its model calls being
    serve's own over the model channel -- and, since 60b, the device-tools
    lines its child announces."""
    out = []
    for event in events:
        if event.get("type", "").startswith("net_") or event.get("type") == "queued":
            continue
        kept = {k: v for k, v in event.items() if k not in ("seq", "chat_id")}
        announced = kept.get("capabilities", {}).get("events")
        if isinstance(announced, list) and "queued" in announced:
            kept["capabilities"] = dict(kept["capabilities"],
                                        events=[e for e in announced if e != "queued"])
        # Since 60b a served session offers a device's tools: its
        # `device_tools` flag, announced by it alone. Since 60c the lines
        # themselves are any session's with tools -- an app's own tools ride
        # them -- so a stdio session announces them too, with
        # `client_tools`.
        capabilities = kept.get("capabilities")
        if isinstance(capabilities, dict) and "device_tools" in capabilities:
            kept["capabilities"] = {k: v for k, v in capabilities.items() if k != "device_tools"}
        # Who answered a client call is named for its connection: the paired
        # device over the network, `stdio` locally.
        if kept.get("type") in ("tool_request", "tool_call") and "device" in kept:
            kept["device"] = "<driver>"
        if kept.get("type") == "notice":
            kept["text"] = kept.get("text", "").replace("scripted-driver", "<driver>").replace(
                "stdio", "<driver>")
        out.append(kept)
    return out


def drive_stdio(apogee, env, cwd, prompts, flags=(), declare=False):
    """stdio, driven turn by turn as the network was, so the two see the same
    conversation in the same order -- a client call answered as it comes."""
    child = subprocess.Popen([apogee, "chat", "--output-format", "stream-json",
                              "--input-format", "stream-json", "--tools", *flags],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, env=env, text=True, bufsize=1, cwd=cwd)

    def write(line):
        child.stdin.write(json.dumps(line) + "\n")
        child.stdin.flush()

    if declare:
        write({"type": "tools", "tools": [OWN_TOOL]})
    events = []
    pending = list(prompts)
    write({"type": "user", "text": pending.pop(0)})
    for line in child.stdout:
        event = json.loads(line)
        events.append(event)
        if event["type"] == "tool_request":
            write(answer_request(event))
        if event["type"] in ("result", "error"):
            if pending:
                write({"type": "user", "text": pending.pop(0)})
            else:
                child.stdin.close()
    child.wait(timeout=60)
    return events


def run_network(apogee, work):
    env = dict(os.environ, APOGEE_HOME=work, APOGEE_NO_UPDATE_CHECK="1")
    for args in (["config", "init"],
                 ["config", "add-backend", "mock", "--type", "mock", "--model", "mock-1"],
                 ["config", "set-default", "mock"]):
        subprocess.run([apogee, *args], env=env, check=True, stdout=subprocess.DEVNULL)
    prompts = ["what is 2+2?", "and 3+3?"]
    failures = []
    network = drive_network(apogee, env, work, prompts)
    seqs = [e["seq"] for e in network if "seq" in e]
    if seqs != list(range(1, len(seqs) + 1)):
        failures.append(f"the network's seqs are not 1..n: {seqs}")

    stdio = drive_stdio(apogee, env, os.path.join(work, "space"), prompts)

    if stripped(network) != stripped(stdio):
        failures.append("the two transports' streams differ:\n    network "
                        f"{[e.get('type') for e in stripped(network)]}\n    stdio   "
                        f"{[e.get('type') for e in stripped(stdio)]}")
    if not network or network[0].get("type") != "session":
        failures.append("the network stream does not begin with session")

    # An app's own tool (60c), the same exchange on both transports: declared,
    # called, answered by the driver, its result in the answer.
    script = os.path.join(work, "scripted.json")
    with open(script, "w", encoding="utf-8") as handle:
        json.dump({"turns": [{"tool_calls": [{"id": "c-1", "name": "search_postings",
                                              "arguments": {"q": "rust"}}]},
                             {"text": "found: {{last_tool_result}}"}]}, handle)
    subprocess.run([apogee, "config", "add-backend", "scripted", "--type", "mock", "--model",
                    "mock-s", "--model-path", script], env=env, check=True,
                   stdout=subprocess.DEVNULL)
    asked = ["find rust jobs"]
    network = drive_network(apogee, env, work, asked, name="scripted-driver",
                            connect={"model": "scripted", "private": True}, declare=True)
    stdio = drive_stdio(apogee, env, os.path.join(work, "space"), asked,
                        ("--model=scripted", "--private"), declare=True)
    for name, events in (("network", network), ("stdio", stdio)):
        if [e.get("text") for e in events if e.get("type") == "result"] != [
                "found: [3 postings]"]:
            failures.append(f"over {name}, the driver's answer to its own tool did not reach "
                            f"the answer: {[e.get('type') for e in events]}")
    if stripped(network) != stripped(stdio):
        failures.append("the two transports' client-tool streams differ:\n    network "
                        f"{[e.get('type') for e in stripped(network)]}\n    stdio   "
                        f"{[e.get('type') for e in stripped(stdio)]}")
    if failures:
        print("reference driver: the two transports disagree", file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1
    print(f"reference driver: {len(stripped(network))} events, the same over the network as "
          "over stdio - OK")
    return 0


def main():
    args = sys.argv[1:]
    transport = "stdio"
    if len(args) >= 2 and args[0] == "--transport":
        transport = args[1]
        args = args[2:]
    if len(args) != 2 or transport not in ("stdio", "network"):
        print(__doc__)
        return 2
    apogee, work = args[0], args[1]

    # A home of this run's own beside the path ctest gives, removed when the
    # run ends: two runs of the suite in one build tree once shared it (M17).
    os.makedirs(os.path.dirname(work), exist_ok=True)
    work = tempfile.mkdtemp(prefix=os.path.basename(work) + ".", dir=os.path.dirname(work))
    try:
        return run_network(apogee, work) if transport == "network" else run(apogee, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def run(apogee, work):
    env = dict(os.environ, APOGEE_HOME=work)

    for args in (["config", "init"],
                 ["config", "add-backend", "mock", "--type", "mock", "--model", "mock-1"],
                 ["config", "set-default", "mock"]):
        subprocess.run([apogee, *args], env=env, check=True,
                       stdout=subprocess.DEVNULL)

    prompts = ["what is 2+2?", "and 3+3?"]
    first = drive(apogee, env, prompts)
    session, turns, results, dropped, err = (first["session"], first["turns"], first["results"],
                                             first["dropped"], first["stderr"])

    failures = []

    if session is None:
        failures.append("no session event: a driver cannot know what it is talking to")
    else:
        if "protocol_version" not in session:
            failures.append("the session event carries no protocol_version")
        if not session.get("model"):
            failures.append("the session event names no model")

    if len(turns) != len(prompts):
        failures.append(f"expected {len(prompts)} reconstructed answers, got {len(turns)}")
    if len(results) != len(prompts):
        failures.append(f"expected {len(prompts)} result events, got {len(results)}")

    # (1) == (2): the deltas rebuild exactly what the result reports. A driver
    # rendering live and a driver reading only the result must not diverge.
    for index, (streamed, reported) in enumerate(zip(turns, results)):
        if streamed != reported:
            failures.append(
                f"turn {index}: streamed {streamed!r} but the result said {reported!r}")

    # (2) == (3): and both match what a terminal user was shown.
    rendered = subprocess.run(
        [apogee, "complete", prompts[0]], env=env, check=True,
        stdout=subprocess.PIPE, text=True).stdout.strip()
    if turns and turns[0] != rendered:
        failures.append(
            f"the driver reconstructed {turns[0]!r} but the terminal rendered {rendered!r}")

    # Dropping every thinking event must have cost the driver nothing.
    for turn in turns:
        if "thinking" in turn.lower() and "thinking" not in prompts[0].lower():
            failures.append(f"reasoning leaked into an answer: {turn!r}")

    if err.strip() and "error" in err.lower():
        failures.append(f"stderr reported an error: {err.strip()}")

    # Under a suite, the session names it, and what it takes of the machine is
    # a notice -- read from the stream, never from stderr (M29).
    subprocess.run([apogee, "config", "add-suite", "pair", "--chat", "mock"], env=env,
                   check=True, stdout=subprocess.DEVNULL)
    suited = drive(apogee, env, ["hello"], ("--suite", "pair"))
    if suited["session"] is None or suited["session"].get("suite") != "pair":
        failures.append(f"a session under a suite does not name it: {suited['session']}")
    if not any(note.startswith("suite pair") for note in suited["notices"]):
        failures.append(f"the suite's admission is no notice: {suited['notices']}")
    if "suite pair" in suited["stderr"]:
        failures.append(f"the suite's admission went to stderr: {suited['stderr'].strip()}")

    # A launch refused: no session event -- nothing at all on stdout -- exit
    # 1, and the reason on stderr, where a driver reads why it never began.
    refused = drive(apogee, env, ["hello"], ("--suite", "nope"))
    if refused["session"] is not None or refused["turns"] or refused["notices"]:
        failures.append("a refused launch wrote on stdout")
    if refused["code"] != 1:
        failures.append(f"a refused launch exited {refused['code']}, not 1")
    if "no suite named 'nope'" not in refused["stderr"]:
        failures.append(f"a refused launch did not say why on stderr: {refused['stderr'].strip()}")

    if failures:
        print("reference driver: the machine-mode contract is broken", file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1

    print(f"reference driver: {len(turns)} turns reconstructed from JSONL, "
          f"identical to the terminal rendering "
          f"(dropped {len(dropped)} non-answer events) - OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
