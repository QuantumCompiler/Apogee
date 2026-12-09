#!/usr/bin/env python3
"""Device tools (60b) on the real binary: a connected device offers its own
files and shell to the session it drives.

Two homes -- the server's and the device's -- each with its own config. The
server runs `apogee serve --port 0`; the device is a paired name (`devices
pair --print-token --name laptop`) whose bridge, written here as GUI 7b will
write it, carries `apogee __device-tools --grant <folder>` over a stdlib
WebSocket client (`ws_client.py`). A phone drives the session:

  * the device's `tools` line is named for its connection by the relay, and
    the session announces `device_tools` and its lines;
  * a scripted `device__laptop__read_file` reads the device's file, not the
    server's file of the same name;
  * `device__laptop__write_file` changes the device's folder and never the
    server's; the device's own person is asked (its bridge sees the
    question), the server's never is; `always` lands in the device's config
    and the next write asks nobody, the server's config untouched;
  * the device killed mid-call (a `run_command` of `sleep`): the call fails
    with the device named and the outcome said unknown, the session and its
    next turn alive;
  * over stdio, a driver playing the device for a local `chat --tools`;
  * the device token and a key planted in the device's environment in
    nothing the phone, the bridge or serve's `-v` log saw.

Usage: device_tools_check.py <apogee-binary> <work-dir>
"""

import json
import os
import queue
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ws_client  # noqa: E402
from machine_network_check import Server, kinds, write_script  # noqa: E402

# A key in the device's environment that nothing the device sends may carry.
KEY = "sk-ant-device-probe-60b"
TOOL = "device__laptop__"


class Host:
    """`apogee __device-tools --grant` in the device's home, its lines read on
    a thread. Its own process group, so a kill takes its shell's children."""

    def __init__(self, apogee, env, grant, *extra):
        self.process = subprocess.Popen(
            [apogee, "__device-tools", "--grant", grant, *extra], env=env,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
            bufsize=1, start_new_session=True)
        self.lines = queue.Queue()
        self.said = []
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for line in self.process.stdout:
            event = json.loads(line)
            self.said.append(event)
            self.lines.put(event)
        self.lines.put(None)

    def next(self, timeout=20):
        return self.lines.get(timeout=timeout)

    def write(self, line):
        try:
            self.process.stdin.write(json.dumps(line) + "\n")
            self.process.stdin.flush()
            return True
        except (BrokenPipeError, OSError, ValueError):
            return False

    def kill(self):
        if self.process.poll() is None:
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        self.process.wait(timeout=30)

    def stop(self):
        if self.process.poll() is None:
            try:
                self.process.stdin.close()
            except OSError:
                pass
            try:
                self.process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.kill()


class Bridge:
    """The device's side of the connection: the host's lines out, the
    server's `tool_request`/`tool_cancel` in, and the device's own questions
    answered from `answers` (recorded in `asked`)."""

    def __init__(self, host, connection, answers):
        self.host = host
        self.connection = connection
        self.answers = list(answers)
        self.asked = []
        self.requests = []
        self.received = []
        self.started = threading.Event()
        self.out = threading.Thread(target=self._host_to_server, daemon=True)
        self.inbound = threading.Thread(target=self._server_to_host, daemon=True)
        self.out.start()
        self.inbound.start()

    def _host_to_server(self):
        while True:
            try:
                event = self.host.next(timeout=3600)
            except queue.Empty:
                return
            if event is None:
                return
            if event.get("type") == "question":
                self.asked.append(event)
                answer = self.answers.pop(0) if self.answers else "yes"
                self.host.write({"type": "answer", "text": answer})
            elif event.get("type") in ("tools", "tool_progress", "tool_result"):
                try:
                    self.connection.send(event)
                except OSError:
                    return

    def _server_to_host(self):
        while True:
            try:
                event = self.connection.recv(timeout=3600)
            except (ws_client.Closed, OSError, TimeoutError, ValueError):
                return
            self.received.append(event)
            if event.get("type") in ("tool_request", "tool_cancel"):
                if event.get("type") == "tool_request":
                    self.requests.append(event)
                    self.started.set()
                self.host.write(event)


def text_of(events):
    return [e.get("text", "") for e in events if e.get("type") == "result"]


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
    server_home = os.path.join(work, "server-home")
    device_home = os.path.join(work, "device", "home")
    server_space = os.path.realpath(os.path.join(work, "server-project"))
    device_space = os.path.realpath(os.path.join(work, "device-project"))
    for folder in (server_home, device_home, server_space, device_space):
        os.makedirs(folder)
    with open(os.path.join(server_space, "a.txt"), "w", encoding="utf-8") as handle:
        handle.write("the server's own file\n")
    with open(os.path.join(device_space, "a.txt"), "w", encoding="utf-8") as handle:
        handle.write("the device's own file\n")

    base = dict(os.environ, APOGEE_NO_UPDATE_CHECK="1", HOME=work)
    for key in ("ANTHROPIC_API_KEY", "OPENAI_API_KEY", "GEMINI_API_KEY", "GOOGLE_API_KEY"):
        base.pop(key, None)
    server_env = dict(base, APOGEE_HOME=server_home)
    device_env = dict(base, APOGEE_HOME=device_home, ANTHROPIC_API_KEY=KEY)

    def call(name, call_id, **arguments):
        return {"tool_calls": [{"id": call_id, "name": TOOL + name, "arguments": arguments}]}

    write_script(os.path.join(work, "device.json"), [
        call("read_file", "r-1", path="a.txt"), {"text": "read: {{last_tool_result}}"},
        call("write_file", "w-1", path="b.txt", content="written on the device\n"),
        {"text": "wrote: {{last_tool_result}}"},
        call("write_file", "w-2", path="c.txt", content="and again\n"),
        {"text": "again: {{last_tool_result}}"},
        call("run_command", "s-1", command="sleep 30"),
        {"text": "slept: {{last_tool_result}}"},
        {"text": "still here"},
    ])
    write_script(os.path.join(work, "local.json"), [
        {"tool_calls": [{"id": "l-1", "name": "device__local__read_file",
                         "arguments": {"path": "a.txt"}}]},
        {"text": "local: {{last_tool_result}}"},
    ])

    write_script(os.path.join(work, "helper.json"), [{"text": "a title"}])

    def apogee_run(env, *args):
        return subprocess.run([apogee, *args], env=env, check=True, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True)

    for args in (["config", "init"],
                 ["config", "add-backend", "device", "--type", "mock", "--model", "mock-d",
                  "--model-path", os.path.join(work, "device.json")],
                 ["config", "add-backend", "local", "--type", "mock", "--model", "mock-l",
                  "--model-path", os.path.join(work, "local.json")],
                 ["config", "add-backend", "helper", "--type", "mock", "--model", "mock-h",
                  "--model-path", os.path.join(work, "helper.json")],
                 ["config", "set-default", "device"],
                 ["config", "set-default-utility", "helper"]):
        apogee_run(server_env, *args)
    apogee_run(device_env, "config", "init")
    tokens = {name: apogee_run(server_env, "devices", "pair", "--print-token", "--name",
                               name).stdout.strip() for name in ("phone", "laptop")}

    failures = []
    seen = []

    def expect(condition, words):
        if not condition:
            failures.append(words)

    # --- a grant that holds the device's secrets is refused ---------------------
    refused = subprocess.run([apogee, "__device-tools", "--grant", os.path.join(work, "device")], env=device_env,
                             stdin=subprocess.DEVNULL, capture_output=True, text=True)
    expect(refused.returncode != 0 and "Apogee root" in refused.stderr and not refused.stdout,
           f"a grant holding the Apogee root was not refused: {refused.stderr!r}")

    server = Server(apogee, server_env, work, "--workspace", server_space)
    host = None
    try:
        phone = server.connect(tokens["phone"])
        phone.send({"type": "net_connect", "session": "new"})
        opened = phone.until_type("net_connected")
        seen.extend(opened)
        chat_id = opened[-1]["session"]
        capabilities = opened[0].get("capabilities", {})
        expect(capabilities.get("device_tools") is True,
               f"the served session does not announce device_tools: {capabilities}")
        expect("tool_request" in capabilities.get("events", []) and
               "tool_result" in capabilities.get("accepts", []),
               f"the device lines are not announced: {capabilities}")

        laptop = server.connect(tokens["laptop"])
        laptop.send({"type": "net_connect", "session": chat_id})
        laptop.until_type("net_connected")
        host = Host(apogee, device_env, device_space)
        bridge = Bridge(host, laptop, ["yes", "always"])
        time.sleep(0.5)  # the tools line reaches the child before the turn

        def turn(text):
            phone.send({"type": "user", "text": text})
            events = phone.until_type("result", timeout=60)
            seen.extend(events)
            return events

        # --- a read: the device's file, not the server's ------------------------
        first = turn("read it")
        expect(any("the device's own file" in t for t in text_of(first)),
               f"the read was not the device's file: {text_of(first)}")
        expect(not any("the server's own file" in t for t in text_of(first)),
               "the read reached the server's file")
        calls = [e for e in first if e.get("type") == "tool_call"]
        expect(calls and calls[0].get("device") == "laptop" and
               calls[0].get("name") == TOOL + "read_file",
               f"the tool_call does not name the device: {calls}")
        expect(not bridge.asked, "the device asked for a read")

        # --- a write: the device's folder changes, its person is asked ----------
        second = turn("write it")
        expect(os.path.exists(os.path.join(device_space, "b.txt")),
               "the write did not reach the device's folder")
        expect(not os.path.exists(os.path.join(server_space, "b.txt")),
               "the write reached the server's folder")
        expect(not any(e.get("type") == "question" for e in second),
               "the server's driver was asked about a device's write")
        expect(len(bridge.asked) == 1, f"the device was asked {len(bridge.asked)} times, not 1")
        third = turn("write again")
        expect(os.path.exists(os.path.join(device_space, "c.txt")),
               f"the second write did not land: {text_of(third)}")
        expect(len(bridge.asked) == 2, f"the device was asked {len(bridge.asked)} times, not 2")
        fourth_asked = len(bridge.asked)

        def allowed(home):
            # permissions.write_file = allow, in whichever format the file is
            with open(os.path.join(home, "config", "config.json"), encoding="utf-8") as handle:
                text = handle.read()
            return re.search(r"write_file[\"']?\s*:\s*[\"']?allow", text) is not None

        expect(allowed(device_home), "`always` did not land in the device's config")
        expect(not allowed(server_home), "`always` reached the server's config")

        # --- the device killed mid-call: the outcome said unknown ---------------
        phone.send({"type": "user", "text": "sleep"})
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            started = any(r.get("name") == "run_command" for r in bridge.requests)
            if started and len(bridge.asked) > fourth_asked:
                break
            time.sleep(0.05)
        time.sleep(0.5)  # the command is running
        host.kill()
        laptop.drop()
        sleeping = phone.until_type("result", timeout=60)
        seen.extend(sleeping)
        finished = [e for e in sleeping if e.get("type") == "tool_call" and
                    e.get("name") == TOOL + "run_command" and e.get("state") == "failed"]
        expect(finished and finished[-1].get("device") == "laptop",
               "the killed call did not end failed, on the laptop")
        said = " ".join(text_of(sleeping))
        expect("laptop disconnected before answering" in said and "unknown" in said,
               f"the killed call does not say its outcome is unknown: {said!r}")
        alive = turn("still there?")
        expect(text_of(alive) == ["still here"], f"the next turn did not run: {text_of(alive)}")
        expect("laptop disconnected: its tools are gone" in json.dumps(alive),
               f"the next turn was not told the device's tools are gone: {kinds(alive)}")
        phone.send({"type": "net_end"})
        try:
            phone.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass
    finally:
        if host is not None:
            host.kill()
        code = server.stop()
    expect(code == 0, f"serve exited {code}")
    serve_log = server.log()

    # --- over stdio, a driver plays the device ------------------------------------
    local = Host(apogee, device_env, device_space)
    declared = local.next()
    expect(declared.get("type") == "tools" and "device" not in declared,
           f"the host's declaration is not a nameless tools line: {declared}")
    chat = subprocess.Popen(
        [apogee, "chat", "--input-format", "stream-json", "--output-format", "stream-json",
         "--tools", "--model=local"], cwd=server_space, env=server_env, stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    try:
        chat.stdin.write(json.dumps(declared) + "\n")
        chat.stdin.write(json.dumps({"type": "user", "text": "read it here"}) + "\n")
        chat.stdin.flush()
        stdio = []
        for line in chat.stdout:
            event = json.loads(line)
            stdio.append(event)
            if event.get("type") == "tool_request":
                local.write(event)
                answer = local.next()
                while answer.get("type") != "tool_result":
                    answer = local.next()
                chat.stdin.write(json.dumps(answer) + "\n")
                chat.stdin.flush()
            if event.get("type") in ("result", "error"):
                chat.stdin.close()
        chat.wait(timeout=60)
    finally:
        if chat.poll() is None:
            chat.kill()
        local.stop()
    expect(not stdio or "device_tools" not in stdio[0].get("capabilities", {}),
           "a stdio chat without --device-tools announced device_tools")
    expect(any("local: the device's own file" in t for t in text_of(stdio)),
           f"the stdio driver's device was not read: {text_of(stdio)}")
    seen.extend(stdio)

    # --- nothing carries the token or the device's key ------------------------------
    everything = json.dumps(seen) + serve_log + json.dumps(local.said)
    if host is not None:
        everything += json.dumps(host.said)
    for secret in (tokens["laptop"], tokens["phone"], KEY):
        expect(secret not in everything, "a token or the device's key was said")

    for failure in failures:
        print("device_tools: " + failure, file=sys.stderr)
    if failures:
        return 1
    print("device_tools: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
