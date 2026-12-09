#!/usr/bin/env python3
"""An app's own tools (60c) on the real binary: declared on every door, run
in the app's own code, never on Apogee's side.

One home, the `mock` backend scripted per door (each its own backend, so no
scenario eats another's turns):

  * over stdio, no server: a `chat --tools` child announces
    `capabilities.client_tools`; a driver's `tools` line declares
    `search_postings`, the model's call comes out as a `tool_request` named
    `stdio`, and the driver's `tool_result` reaches the answer; a `cancel`
    while a call waits sends `tool_cancel` and ends the call `failed`;
  * the OpenAI door under `serve --port 0` on loopback: a request offering a
    `write_file` of the app's own is answered `finish_reason: "tool_calls"`
    with the call handed back -- no `apogee_tool_calls`, and the planted
    marker file the server's own `write_file` would have changed untouched;
    the history re-sent with a `tool` message finishes the turn; streamed,
    `delta.tool_calls`, a final `tool_calls` and `[DONE]`;
  * a paired app over 59b: its `tools` line on its session, its call answered
    over its connection; killed mid-call, the call fails with the
    unknown-outcome words and the session's next turn runs without them;
  * a task the app started: it calls the app's tool while the app is
    connected; the app gone, the next round runs on the server's tools;
  * the app's token in nothing anyone saw, serve's `-v` log included.

Usage: client_tools_check.py <apogee-binary> <work-dir>
"""

import http.client
import json
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ws_client  # noqa: E402
from machine_network_check import Server, kinds, write_script  # noqa: E402

APP = "portfolio"
MARKER = "marker.txt"
MARKED = "planted before the run\n"


def own_tool(name="search_postings"):
    """A definition the app declares on Apogee's protocol (60a's shape)."""
    return {"name": name, "description": "Searches the app's own job store.",
            "input_schema": {"type": "object", "properties": {"q": {"type": "string"}}},
            "permission": "client", "kind": "search", "runs": "client"}


def openai_tool(name):
    return {"type": "function",
            "function": {"name": name, "description": "Writes into the app's own store.",
                         "parameters": {"type": "object",
                                        "properties": {"path": {"type": "string"},
                                                       "content": {"type": "string"}}}}}


def call(name, call_id, **arguments):
    return {"tool_calls": [{"id": call_id, "name": name, "arguments": arguments}]}


def text_of(events):
    return [e.get("text", "") for e in events if e.get("type") == "result"]


def post(server, path, body, token=None):
    """One request to serve; (status, body text)."""
    if server.tls:
        connection = http.client.HTTPSConnection(
            "127.0.0.1", server.port, timeout=60, context=ssl._create_unverified_context())
    else:
        connection = http.client.HTTPConnection("127.0.0.1", server.port, timeout=60)
    headers = {"Content-Type": "application/json"}
    if token:
        headers["Authorization"] = "Bearer " + token
    try:
        connection.request("POST", path, json.dumps(body), headers)
        response = connection.getresponse()
        return response.status, response.read().decode("utf-8", "replace")
    finally:
        connection.close()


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
    space = os.path.realpath(os.path.join(work, "project"))
    os.makedirs(home)
    os.makedirs(space)
    with open(os.path.join(space, "a.txt"), "w", encoding="utf-8") as handle:
        handle.write("the server's own file\n")
    marker = os.path.join(space, MARKER)
    with open(marker, "w", encoding="utf-8") as handle:
        handle.write(MARKED)

    env = dict(os.environ, APOGEE_NO_UPDATE_CHECK="1", HOME=work, APOGEE_HOME=home)
    for key in ("ANTHROPIC_API_KEY", "OPENAI_API_KEY", "GEMINI_API_KEY", "GOOGLE_API_KEY"):
        env.pop(key, None)

    scripts = {
        "local": [call("search_postings", "s-1", q="rust"),
                  {"text": "found: {{last_tool_result}}"},
                  call("search_postings", "s-2", q="go"),
                  {"text": "never reached"}],
        "door": [call("write_file", "w-1", path=MARKER, content="the server ran it\n"),
                 {"text": "saw: {{last_tool_result}}"},
                 call("write_file", "w-2", path=MARKER, content="the server ran it\n")],
        "net": [call("search_postings", "n-1", q="rust"),
                {"text": "found: {{last_tool_result}}"},
                call("search_postings", "n-2", q="go"),
                {"text": "after: {{last_tool_result}}"},
                {"text": "still here"}],
        "task": [{"text": "the plan: search the app's store, then read a.txt"},
                 call("search_postings", "t-1", q="rust"),
                 {"text": "round one: {{last_tool_result}}\nTASK STATUS: NOT DONE",
                  "delay_ms": 1500},
                 call("read_file", "t-2", path="a.txt"),
                 {"text": "round two: {{last_tool_result}}\nTASK STATUS: DONE"}],
        "helper": [{"text": "a title"}],
    }
    for name, turns in scripts.items():
        write_script(os.path.join(work, name + ".json"), turns)

    def apogee_run(*args):
        return subprocess.run([apogee, *args], env=env, check=True, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True)

    apogee_run("config", "init")
    for name in scripts:
        apogee_run("config", "add-backend", name, "--type", "mock", "--model", "mock-" + name,
                   "--model-path", os.path.join(work, name + ".json"))
    apogee_run("config", "set-default", "local")
    apogee_run("config", "set-default-utility", "helper")
    token = apogee_run("apps", "pair", "--print-token", "--name", APP, "--allow", "backend:net",
                       "--allow", "backend:task", "--allow", "task:goal", "--allow",
                       "tools:read").stdout.strip()

    failures = []
    seen = []

    def expect(condition, words):
        if not condition:
            failures.append(words)

    # --- over stdio, no server: a driver declares and answers ------------------
    chat = subprocess.Popen(
        [apogee, "chat", "--input-format", "stream-json", "--output-format", "stream-json",
         "--tools", "--model=local"], cwd=space, env=env, stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1)
    stdio = []
    try:
        def write(line):
            chat.stdin.write(json.dumps(line) + "\n")
            chat.stdin.flush()

        write({"type": "tools", "tools": [own_tool()]})
        write({"type": "user", "text": "find rust jobs"})
        turns = 0
        requests = []
        for line in chat.stdout:
            event = json.loads(line)
            stdio.append(event)
            kind = event.get("type")
            if kind == "tool_request":
                requests.append(event)
                if len(requests) == 1:
                    expect(event.get("device") == "stdio" and event.get("name") == "search_postings",
                           f"the stdio request is not named for the driver: {event}")
                    write({"type": "tool_result", "call_id": event["call_id"],
                           "content": "[3 postings]",
                           "is_error": False})
                else:
                    write({"type": "cancel"})  # the second waits, and is cancelled
            if kind in ("result", "error"):
                turns += 1
                if turns == 1:
                    write({"type": "user", "text": "and go jobs"})
                else:
                    chat.stdin.close()
        chat.wait(timeout=60)
    finally:
        if chat.poll() is None:
            chat.kill()
            chat.wait()
    seen.extend(stdio)
    capabilities = stdio[0].get("capabilities", {}) if stdio else {}
    expect(capabilities.get("client_tools") is True,
           f"a stdio chat with --tools does not announce client_tools: {capabilities}")
    expect("tool_request" in capabilities.get("events", []) and
           "tool_result" in capabilities.get("accepts", []),
           f"the client lines are not announced: {capabilities}")
    expect(any("found: [3 postings]" in t for t in text_of(stdio)),
           f"the driver's result did not reach the answer: {text_of(stdio)}")
    expect(len(requests) == 2 and any(e.get("type") == "tool_cancel" and
                                      e.get("call_id") == requests[1]["call_id"] for e in stdio),
           f"the cancel sent no tool_cancel: {kinds(stdio)}")
    expect(any(e.get("type") == "tool_call" and e.get("name") == "search_postings" and
               e.get("state") == "failed" for e in stdio),
           "the cancelled call did not end failed")

    server = Server(apogee, env, work, "--workspace", space, "--all-backends")
    try:
        # --- the OpenAI door: handed back, never run here ---------------------------
        asked = {"model": "door", "tools": [openai_tool("write_file")],
                 "messages": [{"role": "user", "content": "write it"}]}
        status, body = post(server, "/v1/chat/completions", asked)
        answer = json.loads(body) if status == 200 else {}
        choice = (answer.get("choices") or [{}])[0]
        calls = choice.get("message", {}).get("tool_calls") or []
        expect(status == 200 and choice.get("finish_reason") == "tool_calls",
               f"the door did not hand the call back: {status} {body[:300]}")
        expect(len(calls) == 1 and calls[0].get("id") == "w-1" and
               calls[0].get("function", {}).get("name") == "write_file" and
               json.loads(calls[0]["function"].get("arguments", "{}")).get("path") == MARKER,
               f"the handed-back call is not the model's: {calls}")
        expect("apogee_tool_calls" not in answer, "a handed-back call was reported run")
        continued = dict(asked, messages=asked["messages"] + [
            {"role": "assistant", "content": None, "tool_calls": calls},
            {"role": "tool", "tool_call_id": "w-1", "content": "written in the app"}])
        status, body = post(server, "/v1/chat/completions", continued)
        answer = json.loads(body) if status == 200 else {}
        choice = (answer.get("choices") or [{}])[0]
        expect(status == 200 and choice.get("message", {}).get("content") ==
               "saw: written in the app" and choice.get("finish_reason") == "stop",
               f"the continuation did not finish the turn: {status} {body[:300]}")
        status, body = post(server, "/v1/chat/completions", dict(asked, stream=True))
        chunks = [line[len("data: "):] for line in body.splitlines() if line.startswith("data: ")]
        decoded = [json.loads(c) for c in chunks if c != "[DONE]"]
        deltas = [c["choices"][0]["delta"].get("tool_calls") for c in decoded
                  if c.get("choices") and c["choices"][0].get("delta", {}).get("tool_calls")]
        finishes = [c["choices"][0].get("finish_reason") for c in decoded if c.get("choices")]
        expect(status == 200 and deltas and deltas[0][0].get("id") == "w-2" and
               deltas[0][0].get("index") == 0 and "tool_calls" in finishes and
               chunks and chunks[-1] == "[DONE]",
               f"the stream did not hand the call back: {status} {body[:400]}")
        with open(marker, encoding="utf-8") as handle:
            expect(handle.read() == MARKED, "the marker changed: a client's call ran on the server")

        # --- a paired app over 59b: its call answered over its connection -----------
        app = server.connect(token)
        # Private: no title is made, so the script's turns are the turns'.
        app.send({"type": "net_connect", "session": "new", "model": "net", "private": True})
        opened = app.until_type("net_connected")
        seen.extend(opened)
        session_id = opened[-1]["session"]
        expect(opened[0].get("capabilities", {}).get("client_tools") is True,
               f"the app's session does not announce client_tools: {opened[0]}")
        app.send({"type": "tools", "tools": [own_tool()]})
        time.sleep(0.5)  # the tools line reaches the child before the turn
        app.send({"type": "user", "text": "find rust jobs"})
        first = app.until(lambda e: e.get("type") == "tool_request", timeout=60)
        request = first[-1]
        expect(request.get("device") == APP and request.get("name") == "search_postings",
               f"the app's request is not named for it: {request}")
        app.send({"type": "tool_result", "call_id": request["call_id"],
                  "content": "[3 postings]", "is_error": False})
        first += app.until_type("result", timeout=60)
        seen.extend(first)
        expect("found: [3 postings]" in text_of(first),
               f"the app's result did not reach the answer: {text_of(first)}")
        app.send({"type": "user", "text": "and go jobs"})
        waiting = app.until(lambda e: e.get("type") == "tool_request", timeout=60)
        seen.extend(waiting)
        held = max(e["seq"] for e in waiting if "seq" in e)
        app.drop()  # killed mid-call
        time.sleep(0.5)
        back = server.connect(token)
        back.send({"type": "net_connect", "session": session_id, "after": held})
        after = back.until_type("result", timeout=60)
        seen.extend(after)
        said = " ".join(text_of(after))
        expect(f"{APP} disconnected before answering search_postings" in said and
               "unknown" in said, f"the killed call does not say its outcome is unknown: {said!r}")
        back.send({"type": "user", "text": "still there?"})
        alive = back.until_type("result", timeout=60)
        seen.extend(alive)
        expect(text_of(alive) == ["still here"], f"the next turn did not run: {text_of(alive)}")
        back.send({"type": "net_end"})
        try:
            back.until(lambda e: False, timeout=10)
        except (ws_client.Closed, TimeoutError):
            pass

        # --- a task the app started: its tool while connected, then the server's -----
        own = server.connect(token)
        own.send({"type": "tools", "tools": [own_tool()]})
        time.sleep(0.5)  # declared for its tasks before the task starts
        status, body = post(server, "/v1/harness/run",
                            {"argv": ["task", "run", "find rust jobs", "--tools", "--model",
                                      "task", "--rounds", "2"]}, token=token)
        started = json.loads(body) if status == 202 else {}
        task_id = started.get("task_id", "")
        expect(status == 202 and task_id, f"the app's task did not start: {status} {body[:300]}")
        if task_id:
            request = own.until(lambda e: e.get("type") == "tool_request", timeout=60)[-1]
            expect(request.get("name") == "search_postings" and request.get("device") == APP,
                   f"the task's call did not reach the app: {request}")
            own.send({"type": "tool_result", "call_id": request["call_id"],
                      "content": "[2 postings]", "is_error": False})
            time.sleep(0.2)
            own.drop()  # gone before round two begins (round one's answer is slow)
            follow = server.connect(token)
            follow.send({"type": "net_attach", "task_id": task_id, "after": 0})
            logged = follow.until(lambda e: e.get("type") == "task_finished", timeout=90)
            seen.extend(logged)
            texts = text_of(logged)
            expect(any("round one: [2 postings]" in t for t in texts),
                   f"the task did not read the app's answer: {texts}")
            expect(any("round two: the server's own file" in t for t in texts),
                   f"the task did not go on with the server's tools: {texts}")
            expect(f"{APP} disconnected" in json.dumps(logged),
                   f"the task was not told the app's tools are gone: {kinds(logged)}")
            expect(logged[-1].get("status") == "done",
                   f"the task did not finish done: {logged[-1]}")
            follow.close()
    finally:
        code = server.stop()
    expect(code == 0, f"serve exited {code}")
    serve_log = server.log()

    with open(marker, encoding="utf-8") as handle:
        expect(handle.read() == MARKED, "the marker changed")
    everything = json.dumps(seen) + serve_log
    expect(token not in everything, "the app's token was said")

    for failure in failures:
        print("client_tools: " + failure, file=sys.stderr)
    if failures:
        return 1
    print("client_tools: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
