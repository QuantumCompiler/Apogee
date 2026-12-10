#!/usr/bin/env python3
"""The machine mode over the network (59b) on the real binary.

`apogee serve --port 0` with paired test devices (`devices pair --print-token
--name`), driven over `/v1/harness/machine` by a WebSocket client in the
standard library (`ws_client.py`), as GUI 7a will drive it:

  * a turn: the stdio stream's events, `session` first, `turn` on each, one
    `result`, each with a `seq` -- the same events a stdio driver reads;
  * a drop mid-turn under a `delay_ms` mock, and a reconnect with `after`:
    every missed event once, the `result` among them, and the saved chat
    holding the turn;
  * a permission card from a scripted `write_file`, answered `yes` then `no`,
    giving the tool results stdio gives;
  * an unattended question: the session `waiting`, listed with its tool and
    target, then answered from a device that attaches later;
  * two devices: the first answer taken, the other told `net_answered`;
  * an unpaired caller: 59a's `401`, no upgrade and no listing;
  * a device revoked while attached: `net_refused` (`device revoked`) and its
    socket closed, the session running on;
  * the device tokens never in an event, a listing or serve's `-v` log;
  * the same over `wss://` under `--tls on`;
  * since 59c, two sessions at once, each child on serve's model channel,
    its answer the server's mock, its argv and environment carrying no key.

Usage: machine_network_check.py <apogee-binary> <work-dir>
"""

import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ws_client  # noqa: E402


# A key in serve's environment that no session child may carry (59c).
KEY = "sk-ant-channel-probe-59c"


def write_script(path, turns):
    with open(path, "w", encoding="utf-8") as handle:
        json.dump({"turns": turns}, handle)


class Server:
    """`apogee serve` on a free port, its stderr kept."""

    def __init__(self, apogee, env, work, *flags):
        self.err_path = os.path.join(work, f"serve-{time.monotonic_ns()}.err")
        self.err = open(self.err_path, "w", encoding="utf-8")
        self.process = subprocess.Popen(
            [apogee, "serve", "--port", "0", "-v", *flags], env=env, stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL, stderr=self.err)
        self.port = None
        self.tls = False
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline and self.port is None:
            if self.process.poll() is not None:
                raise RuntimeError("serve exited: " + self.log())
            found = re.search(r"listening on (https?)://127\.0\.0\.1:(\d+)", self.log())
            if found:
                self.tls = found.group(1) == "https"
                self.port = int(found.group(2))
            time.sleep(0.05)
        if self.port is None:
            raise RuntimeError("serve never listened: " + self.log())

    def log(self):
        if not self.err.closed:
            self.err.flush()
        with open(self.err_path, encoding="utf-8", errors="replace") as handle:
            return handle.read()

    def connect(self, token, **kwargs):
        return ws_client.Connection("127.0.0.1", self.port, token=token, tls=self.tls, **kwargs)

    def get(self, path, token=None):
        return ws_client.http_get("127.0.0.1", self.port, path, token=token, tls=self.tls)

    def stop(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            try:
                self.process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.err.close()
        return self.process.returncode


def kinds(events):
    return [e.get("type") for e in events]


def shape(events):
    """The kinds with each run of answer_delta as one: the mock streams in
    fixed-size chunks, so an answer naming its own workspace's path takes a
    chunk more or less with the path's length (`workspace` over the network,
    `stdio` here), wherever the build tree sits. The text itself is compared
    through `results`, the folder put aside."""
    out = []
    for kind in kinds(events):
        if not (kind == "answer_delta" and out and out[-1] == kind):
            out.append(kind)
    return out


def drive_stdio(apogee, env, cwd, model, prompts, answers=()):
    """The same session over stdio, for the comparison: the events, in order."""
    child = subprocess.Popen(
        [apogee, "chat", "--input-format", "stream-json", "--output-format", "stream-json",
         "--tools", "--model=" + model], cwd=cwd, env=env, stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    events = []
    pending = list(prompts)
    answers = list(answers)
    child.stdin.write(json.dumps({"type": "user", "text": pending.pop(0)}) + "\n")
    child.stdin.flush()
    for line in child.stdout:
        event = json.loads(line)
        events.append(event)
        if event["type"] == "question":
            child.stdin.write(json.dumps({"type": "answer", "text": answers.pop(0)}) + "\n")
            child.stdin.flush()
        if event["type"] in ("result", "error"):
            if pending:
                child.stdin.write(json.dumps({"type": "user", "text": pending.pop(0)}) + "\n")
                child.stdin.flush()
            else:
                child.stdin.close()
    child.wait(timeout=60)
    return events


def results(events):
    return [e.get("text") for e in events if e.get("type") == "result"]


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
    stdio_space = os.path.realpath(os.path.join(work, "stdio"))
    for folder in (home, space, stdio_space):
        os.makedirs(folder)
    env = dict(os.environ, APOGEE_HOME=home, APOGEE_NO_UPDATE_CHECK="1", HOME=work)
    for key in ("ANTHROPIC_API_KEY", "OPENAI_API_KEY", "GEMINI_API_KEY", "GOOGLE_API_KEY"):
        env.pop(key, None)
    # serve's own environment holds a key (59c): none of it reaches a child.
    serve_env = dict(env, ANTHROPIC_API_KEY=KEY)

    write_script(os.path.join(work, "slow.json"),
                 [{"text": "a slow answer, streamed in small pieces " * 3, "delay_ms": 60}])
    write = {"name": "write_file", "arguments": {"path": "out.txt", "content": "new\n"}}
    writer = [
        {"tool_calls": [dict(write, id="w-1")]}, {"text": "1: {{last_tool_result}}"},
        {"tool_calls": [dict(write, id="w-2")]}, {"text": "2: {{last_tool_result}}"},
    ]
    write_script(os.path.join(work, "writer.json"), writer)
    write_script(os.path.join(work, "writer2.json"), writer)
    write_script(os.path.join(work, "helper.json"), [{"text": "the search query"}])

    def apogee_run(*args, check=True):
        return subprocess.run([apogee, *args], env=env, check=check, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True)

    for args in (["config", "init"],
                 ["config", "add-backend", "mock", "--type", "mock", "--model", "mock-1"],
                 ["config", "add-backend", "slow", "--type", "mock", "--model", "mock-s",
                  "--model-path", os.path.join(work, "slow.json")],
                 ["config", "add-backend", "writer", "--type", "mock", "--model", "mock-w",
                  "--model-path", os.path.join(work, "writer.json")],
                 ["config", "add-backend", "writer2", "--type", "mock", "--model", "mock-w",
                  "--model-path", os.path.join(work, "writer2.json")],
                 ["config", "add-backend", "helper", "--type", "mock", "--model", "mock-h",
                  "--model-path", os.path.join(work, "helper.json")],
                 ["config", "set-default", "mock"],
                 ["config", "set-default-utility", "helper"]):
        apogee_run(*args)
    tokens = {}
    for name in ("phone", "laptop", "tablet"):
        tokens[name] = apogee_run("devices", "pair", "--print-token", "--name",
                                  name).stdout.strip()
        if not tokens[name].startswith("apd_"):
            print(f"machine_network: no token for {name}", file=sys.stderr)
            return 1

    failures = []
    seen = []   # every message any device received, for the secrets search

    def record(events):
        seen.extend(events)
        return events

    server = Server(apogee, serve_env, work, "--workspace", space)
    try:
        # --- unpaired: 401 before routing, no upgrade, no listing -------------
        try:
            server.connect(None)
            failures.append("an unpaired upgrade was accepted")
        except ws_client.UpgradeRefused as refused:
            if refused.status != 401:
                failures.append(f"an unpaired upgrade got {refused.status}, not 401")
        try:
            server.connect(tokens["phone"] + "0")
            failures.append("a wrong token's upgrade was accepted")
        except ws_client.UpgradeRefused as refused:
            if refused.status != 401:
                failures.append(f"a wrong token's upgrade got {refused.status}, not 401")
        status, body = server.get("/v1/harness/machine/sessions")
        if status != 401:
            failures.append(f"an unpaired listing got {status}, not 401")
        status, body = server.get("/v1/harness/machine", tokens["phone"])
        if status != 426:
            failures.append(f"the route without an upgrade got {status}, not 426")

        # --- a turn ------------------------------------------------------------
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new"})
        opened = record(phone.until_type("net_connected"))
        if opened[0].get("type") != "session":
            failures.append(f"the first event is not session: {opened[0]}")
        chat_id = opened[-1].get("session")
        phone.send({"type": "user", "text": "what is 2+2?", "line_id": "u1"})
        turn = record(phone.until_type("result"))
        network_events = opened[:-1] + turn
        numbers = [e.get("seq") for e in network_events]
        if numbers != list(range(1, len(network_events) + 1)):
            failures.append(f"the seqs are not 1..n: {numbers}")
        for event in turn:
            if event.get("turn") != 1:
                failures.append(f"an event of the turn carries no turn 1: {event}")
        if kinds(turn).count("result") != 1:
            failures.append("the turn did not end in one result")
        stdio = drive_stdio(apogee, env, stdio_space, "mock", ["what is 2+2?"])
        if kinds(stdio) != kinds(network_events):
            failures.append(f"network and stdio events differ: {kinds(network_events)} vs "
                            f"{kinds(stdio)}")
        if results(stdio) != results(network_events):
            failures.append("network and stdio results differ")
        stdio_answer = results(stdio)[-1] if results(stdio) else None
        status, body = server.get("/v1/harness/machine/sessions", tokens["phone"])
        listed = json.loads(body)["sessions"] if status == 200 else []
        seen.append(body)
        if not listed or listed[0]["id"] != chat_id or listed[0]["devices"] != ["phone"] or \
                listed[0]["state"] != "idle":
            failures.append(f"the listing does not show the session: {status} {body}")
        # Unauthenticated public plane lists no machine session.
        status, body = server.get("/v1/sessions")
        if chat_id and chat_id in body:
            failures.append("the public /v1/sessions lists the machine session")
        phone.send({"type": "net_end"})
        try:
            phone.until(lambda e: False, timeout=10)
        except ws_client.Closed:
            pass
        except TimeoutError:
            failures.append("net_end did not end the session's connection")

        # --- many sessions at once, each on serve's models (59c) ----------------
        # Two devices, two new sessions, both live: 59b's one-session default
        # is lifted. Each child is serve's own, on the model channel: its argv
        # names --model-channel, and its environment and argv carry no key --
        # serve's own environment holds one, and the child holds none of it.
        phone = server.connect(tokens["phone"])
        laptop = server.connect(tokens["laptop"])
        phone.send({"type": "net_connect", "session": "new"})
        first = record(phone.until_type("net_connected"))
        laptop.send({"type": "net_connect", "session": "new"})
        second = record(laptop.until_type("net_connected"))
        if first[-1].get("session") == second[-1].get("session"):
            failures.append("two new sessions were one")
        announced = first[0].get("capabilities", {}).get("events", [])
        if "queued" not in announced:
            failures.append(f"a served session does not announce queued: {announced}")
        laptop.send({"type": "user", "text": "from the laptop"})
        answered = record(laptop.until_type("result"))
        if answered[-1].get("text") != stdio_answer:
            failures.append(f"the laptop's answer is not the server's mock: {answered[-1]}")
        status, body = server.get("/v1/harness/machine/sessions", tokens["phone"])
        seen.append(body)
        if status != 200 or len(json.loads(body)["sessions"]) != 2:
            failures.append(f"two live sessions are not listed: {status} {body}")
        children = subprocess.run(["pgrep", "-P", str(server.process.pid)], capture_output=True,
                                  text=True).stdout.split()
        if len(children) < 2:
            failures.append(f"serve has {len(children)} session children, not 2")
        for pid in children:
            shown = subprocess.run(["ps", "-E", "-ww", "-o", "command=", "-p", pid],
                                   capture_output=True, text=True).stdout
            if "--model-channel" not in shown:
                failures.append(f"a session child is not on the model channel: {shown}")
            if KEY in shown:
                failures.append("a session child's argv or environment carries serve's key")
        for device in (phone, laptop):
            device.send({"type": "net_end"})
            try:
                device.until(lambda e: False, timeout=10)
            except (ws_client.Closed, TimeoutError):
                pass

        # --- a drop mid-turn and a reconnect from the cursor --------------------
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new", "model": "slow"})
        opened = record(phone.until_type("net_connected"))
        slow_id = opened[-1]["session"]
        phone.send({"type": "user", "text": "take your time"})
        before = record(phone.until_type("answer_delta"))
        held = max(e["seq"] for e in opened[:-1] + before if "seq" in e)
        phone.drop()
        time.sleep(0.5)
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": slow_id, "after": held})
        after = record(phone.until(lambda e: e.get("type") == "result"))
        replayed = [e["seq"] for e in after if "seq" in e]
        if replayed[0] != held + 1 or replayed != list(range(held + 1, held + 1 + len(replayed))):
            failures.append(f"the replay after {held} is not every missed event once: {replayed}")
        if kinds(after).count("result") != 1:
            failures.append("the reconnect did not get the turn's result once")
        whole = "".join(e.get("text", "") for e in before + after if e["type"] == "answer_delta")
        final = [e for e in after if e["type"] == "result"][0]["text"]
        if whole.strip() != final.strip():
            failures.append(f"the deltas across the drop do not make the result: {whole!r} vs "
                            f"{final!r}")
        phone.send({"type": "net_end"})
        try:
            phone.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass
        shown = apogee_run("chats", "show", slow_id, "--output-format", "json", check=False)
        if shown.returncode != 0 or "take your time" not in shown.stdout:
            failures.append(f"the saved chat does not hold the dropped turn: {shown.stderr}")

        # --- a permission card answered yes, then no ----------------------------
        stdio = drive_stdio(apogee, env, stdio_space, "writer", ["write it", "again"],
                            ["yes", "no"])
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new", "model": "writer"})
        record(phone.until_type("net_connected"))
        network = []
        for answer, prompt in (("yes", "write it"), ("no", "again")):
            phone.send({"type": "user", "text": prompt})
            asked = record(phone.until_type("question"))
            question = asked[-1]
            if question.get("kind") != "permission" or question.get("tool") != "write_file":
                failures.append(f"no permission card for write_file: {question}")
            phone.send({"type": "answer", "text": answer})
            network += asked + record(phone.until_type("result"))
        relayed = [e for e in network if not e["type"].startswith("net_")]
        def here(texts, folder):
            return [t.replace(folder, "<folder>") for t in texts]
        if here(results(relayed), space) != here(results(stdio), stdio_space):
            failures.append(f"the tool results differ: {results(relayed)} vs {results(stdio)}")
        if shape(relayed) != [k for k in shape(stdio) if k != "session"]:
            failures.append(f"the card's events differ: {kinds(relayed)} vs {kinds(stdio)}")
        phone.send({"type": "net_end"})
        try:
            phone.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass

        # --- an unattended question, and two devices ----------------------------
        # A backend of its own: since 59c the mock is serve's, one provider
        # for every session, so a script's place is kept across sessions.
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new", "model": "writer2"})
        record(phone.until_type("net_connected"))
        phone.send({"type": "user", "text": "write it"})
        phone.send({"type": "net_leave"})
        waiting = None
        for _ in range(200):
            status, body = server.get("/v1/harness/machine/sessions", tokens["laptop"])
            seen.append(body)
            sessions = json.loads(body).get("sessions", []) if status == 200 else []
            if sessions and sessions[0]["state"] == "waiting":
                waiting = sessions[0]
                break
            time.sleep(0.05)
        if waiting is None:
            failures.append("the unattended question was never listed as waiting")
        else:
            if waiting["devices"] != [] or waiting["question"]["tool"] != "write_file" or \
                    waiting["question"]["target"] != "out.txt":
                failures.append(f"the waiting session is listed wrong: {waiting}")
        laptop = server.connect(tokens["laptop"])
        laptop.send({"type": "net_connect", "session": waiting["id"] if waiting else "x"})
        replay = record(laptop.until_type("net_connected"))
        if "question" not in kinds(replay):
            failures.append("a device attaching later did not see the waiting question")
        phone.send({"type": "net_connect", "session": waiting["id"] if waiting else "x",
                    "after": max(e["seq"] for e in replay if "seq" in e)})
        record(phone.until_type("net_connected"))
        laptop.send({"type": "answer", "text": "yes"})
        told = record(phone.until_type("net_answered"))[-1]
        if told.get("device") != "laptop":
            failures.append(f"net_answered names {told.get('device')}, not laptop")
        phone.send({"type": "answer", "text": "no"})
        # A later answer from the other device is not taken: it is told again.
        record(phone.until_type("net_answered"))
        finished = record(laptop.until_type("result"))
        if "1: " not in finished[-1].get("text", "") or "denied" in finished[-1].get("text", ""):
            failures.append(f"the first answer was not the one taken: {finished[-1]}")

        # --- a device revoked while attached ------------------------------------
        tablet = server.connect(tokens["tablet"])
        tablet.send({"type": "net_connect", "session": waiting["id"] if waiting else "x"})
        record(tablet.until_type("net_connected"))
        apogee_run("devices", "revoke", "tablet")
        time.sleep(1.1)   # the registry is re-read when its time moves
        laptop.send({"type": "user", "text": "again"})
        try:
            got = record(tablet.until_type("net_refused"))
            if got[-1].get("reason") != "device revoked":
                failures.append(f"the revoked device was refused for {got[-1]}")
            tablet.until(lambda e: False, timeout=10)
            failures.append("the revoked device's socket stayed open")
        except ws_client.Closed:
            pass
        except TimeoutError:
            failures.append("the revoked device was never refused, or never closed")
        laptop_rest = record(laptop.until(lambda e: e.get("type") in ("question", "result")))
        if not laptop_rest:
            failures.append("the session did not run on after the revoke")
        laptop.send({"type": "net_end"})
        for conn in (phone, laptop):
            try:
                conn.until(lambda e: False, timeout=10)
            except (ws_client.Closed, TimeoutError):
                pass
    except (ws_client.Closed, TimeoutError, ws_client.UpgradeRefused) as e:
        failures.append(f"a connection failed: {e!r}")
    finally:
        code = server.stop()
        log = server.log()
    if code not in (0, 143, -15):
        failures.append(f"serve exited {code}: {log[-2000:]}")

    # --- the same over TLS --------------------------------------------------------
    secure = Server(apogee, env, work, "--tls", "on", "--workspace", space)
    try:
        if not secure.tls:
            failures.append("--tls on did not listen on https")
        phone = secure.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new"})
        record(phone.until_type("net_connected"))
        phone.send({"type": "user", "text": "over tls"})
        if kinds(record(phone.until_type("result"))).count("result") != 1:
            failures.append("the turn over wss:// did not end in one result")
        phone.send({"type": "net_end"})
        try:
            phone.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass
    except (ws_client.Closed, TimeoutError, ws_client.UpgradeRefused) as e:
        failures.append(f"the wss:// connection failed: {e!r}")
    finally:
        secure.stop()
        log += secure.log()

    # --- secrets: no token in any event, listing or log line ------------------------
    everything = json.dumps(seen) + log
    for name, token in tokens.items():
        if token in everything or token[4:] in everything:
            failures.append(f"{name}'s device token appears in what the server said")
    if "attached" not in log and "started" not in log:
        failures.append("serve -v logged no device attaching")

    if failures:
        print("machine_network: the machine mode over the network is broken", file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1
    print("machine_network: a turn, a drop and resume, permission cards, an unattended "
          "question, two devices, an unpaired refusal, a revoke and wss:// - OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
