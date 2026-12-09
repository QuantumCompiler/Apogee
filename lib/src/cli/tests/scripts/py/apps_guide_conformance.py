#!/usr/bin/env python3
"""The app builders' guide (60d), `reference/cli/apps.md`, run against the
binary: every example it marks is run and its output compared with the
expected block beside it, so the guide cannot teach an app something the
binary no longer does.

The guide marks its examples with HTML comments, each on its own line before
a fenced block:

  * `<!-- apps-check: NAME -->` -- the block runs. Its language says how:
    `sh` in a sandbox shell with `apogee` on `PATH` (stdout and stderr
    together, as a terminal shows them); `http` as a raw request to the
    sandbox's `serve`; `jsonl` as lines written to a machine-mode child.
  * `<!-- apps-expect: NAME -->` -- what NAME gives back, after normalization
    (ids, times, ports, the token, the version line, the sandbox's paths). A
    block that is one JSON document, or JSON lines, is compared as JSON: each
    expected object a subset of what came back (an app ignores what it does
    not know), lists the same length, and JSON lines matched in order as a
    subsequence. Anything else is compared line for line. A last line
    `[exit N]` expects that exit status; without it, 0.
  * `<!-- apps-spawn: NAME -->` -- the `apogee ...` line a `jsonl` check's
    child is started with.
  * `<!-- apps-serve -->` -- the `apogee serve ...` line the remote examples
    run against: started here on `127.0.0.1 --port 0` alone, killed after.
  * `<!-- apps-quote: PATH -->` -- the block equals the repository file PATH
    byte for byte.

Names starting `remote-` run in a home that pairs an app and serves; every
other example runs in a home with no device registry and no TLS identity --
then again with both present and unreadable -- so a local example never
needs a server, a pairing or a network. Names starting `setup-` run first, in
both homes. The check fails when it finds no examples, when a chapter that
must have one has none, when the guide holds a token-shaped string other than
the placeholder `apa_PLACEHOLDER`, or when `serve` outlives it. It never
prints a minted token.

Usage: apps_guide_conformance.py <apogee-binary> <work-dir> <apps.md>
"""

import http.client
import json
import os
import queue
import re
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import time

# The chapters, in order; the ones that must hold a checked example, and the
# one checked by quoting.
CHAPTERS = [
    "Which door",
    "Local first",
    "Pairing an app and its scope",
    "What may I use",
    "Structured output",
    "An app's own tools",
    "Retrieval",
    "Tasks",
    "The Swift package",
    "Local against remote",
    "Errors",
    "The compatibility promise",
]
MUST_CHECK = {2, 3, 4, 5, 6, 7, 8, 11}
MUST_QUOTE = {9}

PLACEHOLDER = "apa_PLACEHOLDER"
TOKEN_SHAPE = re.compile(r"ap[ad]_[0-9a-f]{16,}")
MINTED = re.compile(r"\b(ap[ad])_[0-9a-f]{64}\b")
MARKER = re.compile(r"^<!-- apps-(check|expect|spawn|serve|quote)(?::\s*(\S+))?\s*-->$")
CHAPTER = re.compile(r"^## (\d+)\. (.+)$")
EXIT_LINE = re.compile(r"^\[exit (\d+)\]$")
DEADLINE = 60


class GuideError(Exception):
    pass


# --- reading the guide ---------------------------------------------------------


def read_guide(text):
    """The guide's chapters and its marked blocks, in document order."""
    lines = text.split("\n")
    chapters = []
    items = []
    pending = None
    i = 0
    while i < len(lines):
        line = lines[i]
        heading = CHAPTER.match(line)
        if heading:
            chapters.append((int(heading.group(1)), heading.group(2).strip()))
        marker = MARKER.match(line.strip())
        if marker:
            if pending:
                raise GuideError(f"line {pending['line']}: apps-{pending['kind']} is not followed by a fenced block")
            pending = {"kind": marker.group(1), "name": marker.group(2) or "", "line": i + 1,
                       "chapter": chapters[-1][0] if chapters else 0}
            if pending["kind"] != "serve" and not pending["name"]:
                raise GuideError(f"line {i + 1}: apps-{pending['kind']} names nothing")
        elif line.startswith("```") and pending:
            language = line[3:].strip().split(" ")[0]
            body = []
            i += 1
            while i < len(lines) and lines[i] != "```":
                body.append(lines[i])
                i += 1
            if i == len(lines):
                raise GuideError(f"line {pending['line']}: its fenced block never closes")
            pending["language"] = language
            pending["body"] = "\n".join(body) + "\n"
            items.append(pending)
            pending = None
        elif pending and line.strip():
            raise GuideError(f"line {pending['line']}: apps-{pending['kind']} is not followed by a fenced block")
        i += 1
    if pending:
        raise GuideError(f"line {pending['line']}: apps-{pending['kind']} is not followed by a fenced block")
    return chapters, items


def plan(chapters, items):
    """The checks with their expectations and spawn lines, or what is wrong."""
    numbers = [n for n, _ in chapters]
    titles = [t for _, t in chapters]
    if numbers != list(range(1, len(CHAPTERS) + 1)) or titles != CHAPTERS:
        raise GuideError("the chapters are not the twelve, in order: " + "; ".join(
            f"{n}. {t}" for n, t in chapters))
    checks = {}
    expects = {}
    spawns = {}
    order = []
    serve = None
    for item in items:
        kind, name = item["kind"], item["name"]
        if kind == "check":
            if name in checks:
                raise GuideError(f"two checks are named {name}")
            if item["language"] not in ("sh", "http", "jsonl"):
                raise GuideError(f"check {name} is a {item['language'] or 'bare'} block: sh, http or jsonl")
            checks[name] = item
            order.append(item)
        elif kind == "expect":
            if name in expects:
                raise GuideError(f"two expectations are named {name}")
            expects[name] = item
        elif kind == "spawn":
            spawns[name] = item
        elif kind == "serve":
            if serve:
                raise GuideError("the guide starts serve twice")
            serve = item
            order.append(item)
    if not checks:
        raise GuideError("the guide marks no checked example")
    for name in checks:
        if name not in expects:
            raise GuideError(f"check {name} has no apps-expect block")
        if checks[name]["language"] == "jsonl" and name not in spawns:
            raise GuideError(f"check {name} is jsonl and has no apps-spawn line")
    for name in list(expects) + list(spawns):
        if name not in checks:
            raise GuideError(f"{name} expects or spawns for no check")
    for number in sorted(MUST_CHECK):
        if not any(c["chapter"] == number for c in checks.values()):
            raise GuideError(f"chapter {number}, {CHAPTERS[number - 1]}, has no checked example")
    for number in sorted(MUST_QUOTE):
        if not any(i["kind"] == "quote" and i["chapter"] == number for i in items):
            raise GuideError(f"chapter {number}, {CHAPTERS[number - 1]}, quotes no file")
    remote = [c for c in checks.values() if c["name"].startswith("remote-")]
    if any(c["language"] == "http" for c in checks.values() if not c["name"].startswith("remote-")):
        raise GuideError("an http check is not a remote- one: a local example never reaches a port")
    if remote and not serve:
        raise GuideError("remote examples, and no apps-serve line")
    return order, expects, spawns, [i for i in items if i["kind"] == "quote"]


# --- normalizing and comparing ------------------------------------------------------


class Normalizer:
    def __init__(self):
        self.paths = []  # (path, placeholder), longest first
        self.server = None

    def add_path(self, path, placeholder):
        for form in {path, os.path.realpath(path)}:
            self.paths.append((form, placeholder))
        self.paths.sort(key=lambda p: -len(p[0]))

    def __call__(self, text):
        for path, placeholder in self.paths:
            text = text.replace(path, placeholder)
        if self.server:
            text = text.replace(self.server, "$APOGEE_SERVER")
        text = MINTED.sub(lambda m: m.group(1) + "_PLACEHOLDER", text)
        text = re.sub(r"apogee \d+\.\d+\.\d+ \([0-9a-f]+, \d{4}-\d\d-\d\d, [\w-]+\)", "apogee <version>", text)
        text = re.sub(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(\.\d+)?Z", "<time>", text)
        text = re.sub(r"task-\d{8}-\d{6}(-\d+)?", "task-<id>", text)
        text = re.sub(r"\b\d{8}-\d{6}-[0-9a-f]{4}\b", "<chat>", text)
        text = re.sub(r"127\.0\.0\.1:\d+", "127.0.0.1:<port>", text)
        return text


def subset(expected, actual, where="$"):
    """Where `expected` is not contained in `actual`, or None."""
    if isinstance(expected, dict):
        if not isinstance(actual, dict):
            return f"{where}: expected an object, got {json.dumps(actual)[:200]}"
        for key, value in expected.items():
            if key not in actual:
                return f"{where}.{key}: missing"
            found = subset(value, actual[key], f"{where}.{key}")
            if found:
                return found
        return None
    if isinstance(expected, list):
        if not isinstance(actual, list) or len(actual) != len(expected):
            return f"{where}: expected {json.dumps(expected)[:200]}, got {json.dumps(actual)[:200]}"
        for index, (e, a) in enumerate(zip(expected, actual)):
            found = subset(e, a, f"{where}[{index}]")
            if found:
                return found
        return None
    if expected != actual:
        return f"{where}: expected {json.dumps(expected)[:200]}, got {json.dumps(actual)[:200]}"
    return None


def json_lines(text):
    found = []
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("{") or line.startswith("["):
            try:
                found.append(json.loads(line))
            except ValueError:
                pass
    return found


def compare(expected, actual):
    """Why `actual` is not what `expected` says, or None. An HTTP answer's
    status line is compared as text and its body by the rules below."""
    if expected.startswith("HTTP/") and actual.startswith("HTTP/"):
        want_status, _, want_body = expected.partition("\n\n")
        got_status, _, got_body = actual.partition("\n\n")
        if want_status.strip() != got_status.strip():
            return f"expected {want_status.strip()}, got {got_status.strip()}:\n{got_body}"
        return compare(want_body, got_body)
    try:
        whole = json.loads(expected)
    except ValueError:
        whole = None
    if whole is not None and isinstance(whole, (dict, list)):
        try:
            got = json.loads(actual)
        except ValueError:
            return f"expected one JSON document, got:\n{actual}"
        return subset(whole, got)
    lines = [line for line in expected.splitlines() if line.strip()]
    if lines and all(line.lstrip().startswith(("{", "[")) for line in lines):
        wanted = [json.loads(line) for line in lines]
        got = json_lines(actual)
        at = 0
        for index, want in enumerate(wanted):
            while at < len(got) and subset(want, got[at]) is not None:
                at += 1
            if at == len(got):
                return (f"expected line {index + 1} ({json.dumps(want)[:300]}) in order, "
                        f"not found; what came back:\n" + "\n".join(json.dumps(g)[:300] for g in got))
            at += 1
        return None
    if expected.rstrip("\n").split("\n") != actual.rstrip("\n").split("\n"):
        return f"expected:\n{expected.rstrip()}\ngot:\n{actual.rstrip()}"
    return None


def split_exit(expected):
    lines = expected.rstrip("\n").split("\n")
    found = EXIT_LINE.match(lines[-1]) if lines else None
    if found:
        return "\n".join(lines[:-1]) + "\n", int(found.group(1))
    return expected, 0


# --- running ---------------------------------------------------------------------------


class Sandbox:
    """One home, one folder, one environment; `serve` when its examples need it."""

    def __init__(self, apogee, root, name, normalize):
        self.root = os.path.join(root, name)
        self.home = os.path.join(self.root, "home")
        self.files = os.path.join(self.root, "files")
        self.bin = os.path.join(self.root, "bin")
        tmp = os.path.join(self.root, "tmp")
        for folder in (self.home, self.files, self.bin, tmp):
            os.makedirs(folder)
        os.symlink(apogee, os.path.join(self.bin, "apogee"))
        self.apogee = apogee
        self.env = {
            "PATH": self.bin + os.pathsep + "/usr/bin:/bin:/usr/local/bin:/opt/homebrew/bin",
            "HOME": self.root,
            "APOGEE_HOME": self.home,
            "APOGEE_NO_UPDATE_CHECK": "1",
            "TMPDIR": tmp,
            "LC_ALL": "C.UTF-8" if sys.platform.startswith("linux") else "en_US.UTF-8",
        }
        self.normalize = normalize
        normalize.add_path(self.home, "$APOGEE_HOME")
        normalize.add_path(self.files, "$PWD")
        normalize.add_path(self.root, "$HOME")
        self.server = None
        self.server_log = None

    def run_sh(self, body):
        done = subprocess.run(["/bin/sh", "-c", body], cwd=self.files, env=self.env,
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=DEADLINE)
        raw = done.stdout.decode("utf-8", "replace")
        minted = MINTED.search(raw)
        if minted:
            self.env["APOGEE_TOKEN"] = minted.group(0)
        return raw, done.returncode

    def run_http(self, body):
        if not self.server:
            raise GuideError("an http check before serve started")
        head, _, payload = body.partition("\n\n")
        lines = head.split("\n")
        method, path = lines[0].split(" ")[:2]
        headers = {}
        for line in lines[1:]:
            if not line.strip():
                continue
            name, _, value = line.partition(":")
            headers[name.strip()] = value.strip().replace(PLACEHOLDER, self.env.get("APOGEE_TOKEN", PLACEHOLDER))
        data = payload.strip().encode("utf-8") if payload.strip() else None
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=DEADLINE)
        try:
            connection.request(method, path, data, headers)
            response = connection.getresponse()
            text = response.read().decode("utf-8", "replace")
            return f"HTTP/1.1 {response.status} {response.reason}\n\n{text}", 0
        finally:
            connection.close()

    def run_jsonl(self, spawn, body):
        words = shlex.split(spawn.strip())
        if not words or words[0] != "apogee":
            raise GuideError(f"a spawn line is not an apogee command: {spawn.strip()}")
        child = subprocess.Popen([self.apogee] + words[1:], cwd=self.files, env=self.env,
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=subprocess.DEVNULL, text=True, bufsize=1)
        lines = queue.Queue()

        def pump():
            for line in child.stdout:
                lines.put(line)
            lines.put(None)

        threading.Thread(target=pump, daemon=True).start()
        events = []
        ended = False

        def until(stops):
            nonlocal ended
            deadline = time.monotonic() + DEADLINE
            while not ended:
                try:
                    line = lines.get(timeout=max(0.1, deadline - time.monotonic()))
                except queue.Empty:
                    raise GuideError("the child said nothing more within its deadline")
                if line is None:
                    ended = True
                    return
                event = json.loads(line)
                events.append(event)
                if event.get("type") in stops:
                    return

        try:
            for line in body.strip().split("\n"):
                sent = json.loads(line)
                child.stdin.write(json.dumps(sent) + "\n")
                child.stdin.flush()
                if sent.get("type") in ("user", "tool_result"):
                    until({"result", "error", "tool_request"})
            child.stdin.close()
            until(set())
            child.wait(timeout=DEADLINE)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
        return "\n".join(json.dumps(e) for e in events) + "\n", child.returncode

    def start_serve(self, line):
        words = shlex.split(line.strip())
        if words[:2] != ["apogee", "serve"]:
            raise GuideError(f"the serve line is not apogee serve: {line.strip()}")
        for word in words:
            if word.split("=")[0] in ("--bind", "--port", "--allow-remote", "--tls"):
                raise GuideError(f"the serve line names {word}: the check serves loopback alone")
        self.server_log = open(os.path.join(self.root, "serve.err"), "w", encoding="utf-8")
        self.server = subprocess.Popen(
            [self.apogee] + words[1:] + ["--bind", "127.0.0.1", "--port", "0", "-v"],
            cwd=self.files, env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=self.server_log)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            if self.server.poll() is not None:
                raise GuideError("serve exited before listening: " + self.normalize(self.log()))
            found = re.search(r"listening on http://127\.0\.0\.1:(\d+)", self.log())
            if found:
                self.port = int(found.group(1))
                url = f"http://127.0.0.1:{self.port}"
                self.env["APOGEE_SERVER"] = url
                self.normalize.server = url
                return
            time.sleep(0.05)
        raise GuideError("serve never listened on loopback: " + self.normalize(self.log()))

    def log(self):
        if self.server_log and not self.server_log.closed:
            self.server_log.flush()
        try:
            with open(os.path.join(self.root, "serve.err"), encoding="utf-8", errors="replace") as handle:
                return handle.read()
        except OSError:
            return ""

    def stop(self):
        """Stops serve; whether it is gone."""
        if not self.server:
            return True
        if self.server.poll() is None:
            self.server.send_signal(signal.SIGTERM)
            try:
                self.server.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.server.kill()
                self.server.wait()
        self.server_log.close()
        return self.server.poll() is not None


def run_pass(apogee, root, name, order, expects, spawns, locked=False):
    """Every example of one home; the failures, each naming its example."""
    normalize = Normalizer()
    box = Sandbox(apogee, root, name, normalize)
    remote = name == "remote"
    config = os.path.join(box.home, "config")
    if locked:
        os.makedirs(os.path.join(config, "tls"))
        with open(os.path.join(config, "devices.json"), "w", encoding="utf-8") as handle:
            handle.write('{"devices":[]}\n')
        os.chmod(os.path.join(config, "devices.json"), 0)
        os.chmod(os.path.join(config, "tls"), 0)
    chosen = [i for i in order if i["kind"] == "check" and i["name"].startswith("setup-")]
    chosen += [i for i in order if (i["kind"] == "serve" and remote) or (
        i["kind"] == "check" and not i["name"].startswith("setup-") and
        i["name"].startswith("remote-") == remote)]
    failures = []
    try:
        for item in chosen:
            if item["kind"] == "serve":
                box.start_serve(item["body"])
                continue
            check = item["name"]
            try:
                if item["language"] == "sh":
                    raw, code = box.run_sh(item["body"])
                elif item["language"] == "http":
                    raw, code = box.run_http(item["body"])
                else:
                    raw, code = box.run_jsonl(spawns[check]["body"], item["body"])
            except (GuideError, subprocess.TimeoutExpired, OSError, ValueError) as error:
                failures.append(f"[{name}] {check}: {normalize(str(error))}")
                continue
            want, status = split_exit(expects[check]["body"])
            got = normalize(raw)
            if code != status:
                failures.append(f"[{name}] {check}: exited {code}, the guide says {status}:\n{got}")
                continue
            why = compare(want, got)
            if why:
                failures.append(f"[{name}] {check}: {why}")
    finally:
        gone = box.stop()
        if locked:
            os.chmod(os.path.join(config, "devices.json"), stat.S_IRUSR | stat.S_IWUSR)
            os.chmod(os.path.join(config, "tls"), stat.S_IRWXU)
    if not gone:
        failures.append(f"[{name}] serve outlived the check")
    if remote and box.server and box.env.get("APOGEE_TOKEN", "") and box.env["APOGEE_TOKEN"] in box.log():
        failures.append(f"[{name}] serve's log holds the app's token")
    if name == "local":
        for left in ("devices.json", "tls"):
            if os.path.exists(os.path.join(config, left)):
                failures.append(f"[{name}] a local example made {left}: it needed a pairing or a server")
    return failures


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    apogee, work, guide = os.path.abspath(sys.argv[1]), sys.argv[2], os.path.abspath(sys.argv[3])
    if not shutil.which("curl"):
        print("apps_guide: curl not found; skipping (the guide's remote examples are curl lines)")
        return 0
    with open(guide, encoding="utf-8") as handle:
        text = handle.read()
    failures = []
    for shaped in sorted(set(TOKEN_SHAPE.findall(text))):
        failures.append(f"the guide holds a token-shaped string ({shaped[:8]}...): use {PLACEHOLDER}")
    try:
        order, expects, spawns, quotes = plan(*read_guide(text))
    except GuideError as error:
        print(f"apps_guide: {error}", file=sys.stderr)
        return 1
    # lib/documentation/reference/cli/apps.md: the repository is five up.
    root = guide
    for _ in range(5):
        root = os.path.dirname(root)
    for quote in quotes:
        path = os.path.join(root, quote["name"])
        try:
            with open(path, encoding="utf-8", newline="") as handle:
                kept = handle.read()
        except OSError:
            failures.append(f"quote {quote['name']}: no such file")
            continue
        if kept != quote["body"]:
            failures.append(f"quote {quote['name']}: the guide's copy is not the file byte for byte")
    os.makedirs(os.path.dirname(os.path.abspath(work)), exist_ok=True)
    work = tempfile.mkdtemp(prefix=os.path.basename(work) + ".", dir=os.path.dirname(os.path.abspath(work)))
    try:
        failures += run_pass(apogee, work, "local", order, expects, spawns)
        failures += run_pass(apogee, work, "remote", order, expects, spawns)
        failures += run_pass(apogee, work, "local-locked", order, expects, spawns, locked=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    for failure in failures:
        print("apps_guide: " + failure, file=sys.stderr)
    if failures:
        return 1
    checks = sum(1 for i in order if i["kind"] == "check")
    print(f"apps_guide: ok ({checks} examples, {len(quotes)} quoted)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
