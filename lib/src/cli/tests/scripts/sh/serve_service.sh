#!/usr/bin/env bash
# `apogee serve service` (62d) on the real binary, through a FAKE launchd:
# the admin-mode spike's probe (wall A7) as a regression fixture.
#
# Never the real launchd. HOME is a directory of the run's own, so every
# LaunchAgents path resolves under it, and APOGEE_LAUNCHCTL names a fake this
# script writes into its sandbox -- a python3 program that records each call
# and does what launchd would with the plist: `bootstrap` starts its
# ProgramArguments with its EnvironmentVariables (plus HOME, as launchd sets
# it), in its WorkingDirectory, both streams appended to its log; `bootout`
# sends SIGTERM and waits; `kickstart -k` stops and starts it; `print`
# answers state and pid; `enable`/`disable` keep the overrides. The guard
# below refuses to run unless both point into the sandbox: never copy or edit
# this script to point at a real home or /bin/launchctl.
#
# On macOS: a root with no config refuses install with no launchctl call;
# install writes the plist (absolute binary, --custom <config>, serve; the
# environment exactly PATH, APOGEE_HOME, APOGEE_SERVICE) and the server it
# starts answers /health on the address 62a's record holds, status saying
# installed, enabled and running; a hand-started serve on the root is
# refused naming the service's pid and `serve service stop`; a second
# listener on its port from another root fails "address already in use";
# restart gives a new pid and warns of a key only the environment holds,
# whose bytes reach no plist, document or log; stop ends it with "stopped" in
# serve.log and the operational log, status saying stopped and disabled;
# start brings it back; uninstall removes the plist; every repeat exits 0;
# chat and complete answer throughout. Elsewhere: every verb exits 1 naming
# macOS. Skips (77) without curl or python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_service.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_service.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "serve_service: $tool not found; skipping"
        exit 77
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
REAL_HOME="$(cd ~ 2>/dev/null && pwd -P || true)"
export HOME="$WORK_DIR/user"
export APOGEE_HOME="$WORK_DIR/home"
export APOGEE_NO_UPDATE_CHECK=1
export FAKE_LAUNCHD_STATE="$WORK_DIR/launchd"
export APOGEE_LAUNCHCTL="$WORK_DIR/fake-launchctl"
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY http_proxy https_proxy
mkdir -p "$HOME" "$APOGEE_HOME" "$FAKE_LAUNCHD_STATE"

cleanup() {
    for file in "$FAKE_LAUNCHD_STATE"/*.pid "$WORK_DIR"/*.pid; do
        [ -f "$file" ] && kill -KILL "$(cat "$file")" 2>/dev/null
    done
    if [ -n "${KEEP_CALLS:-}" ] && [ -f "$FAKE_LAUNCHD_STATE/calls.log" ]; then
        cp "$FAKE_LAUNCHD_STATE/calls.log" "$KEEP_CALLS"
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_service: $*" >&2; exit 1; }

# --- the guard: never the real home, never the real launchctl ----------------
case "$HOME" in "$WORK_DIR"/*) ;; *) fail "HOME is not inside the sandbox: $HOME" ;; esac
[ -n "$REAL_HOME" ] && [ "$(cd "$HOME" && pwd -P)" = "$REAL_HOME" ] && fail "HOME is the real home"
case "$APOGEE_LAUNCHCTL" in "$WORK_DIR"/*) ;; *) fail "APOGEE_LAUNCHCTL is not the sandbox's fake" ;; esac
[ "$APOGEE_LAUNCHCTL" = /bin/launchctl ] && fail "APOGEE_LAUNCHCTL is the real launchctl"

if [ "$(uname -s)" != Darwin ]; then
    for verb in install start stop restart status uninstall; do
        "$APOGEE_BIN" serve service "$verb" >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null \
            && fail "serve service $verb succeeded off macOS"
        grep -q "macOS" "$WORK_DIR/err" || fail "serve service $verb did not name macOS: $(cat "$WORK_DIR/err")"
        grep -q "service manager" "$WORK_DIR/err" || fail "serve service $verb named no service manager"
    done
    echo "serve_service: off macOS, every verb refuses"
    exit 0
fi

# --- the fake launchd ---------------------------------------------------------
cat >"$APOGEE_LAUNCHCTL" <<'FAKE'
#!/usr/bin/env python3
import os, plistlib, signal, subprocess, sys, time
state = os.environ["FAKE_LAUNCHD_STATE"]
args = sys.argv[1:]
with open(os.path.join(state, "calls.log"), "a") as log:
    log.write(" ".join(args) + "\n")
def path(label, kind):
    return os.path.join(state, label + "." + kind)
def alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False
def pid_of(label):
    try:
        pid = int(open(path(label, "pid")).read())
    except (OSError, ValueError):
        return None
    return pid if alive(pid) else None
def start(label):
    with open(path(label, "plist"), "rb") as f:
        plist = plistlib.load(f)
    env = dict(plist.get("EnvironmentVariables", {}))
    env["HOME"] = os.environ["HOME"]
    logfile = open(plist["StandardErrorPath"], "ab")
    child = subprocess.Popen(plist["ProgramArguments"], env=env, cwd=plist["WorkingDirectory"],
                             stdin=subprocess.DEVNULL, stdout=logfile, stderr=logfile,
                             start_new_session=True)
    open(path(label, "pid"), "w").write(str(child.pid))
def stop(label):
    pid = pid_of(label)
    if pid is None:
        return
    os.kill(pid, signal.SIGTERM)
    for _ in range(100):
        if not alive(pid):
            break
        try:
            os.waitpid(pid, os.WNOHANG)
        except ChildProcessError:
            pass
        time.sleep(0.05)
    os.remove(path(label, "pid"))
verb = args[0]
if verb == "bootstrap":
    label = os.path.basename(args[2])[: -len(".plist")]
    if os.path.exists(path(label, "loaded")):
        sys.stderr.write("Bootstrap failed: 5: Input/output error\n"); sys.exit(5)
    if os.path.exists(path(label, "disabled")):
        sys.stderr.write("Bootstrap failed: 5: Input/output error (disabled)\n"); sys.exit(5)
    with open(args[2], "rb") as f:
        open(path(label, "plist"), "wb").write(f.read())
    open(path(label, "loaded"), "w").close()
    start(label)
elif verb == "bootout":
    label = args[1].rsplit("/", 1)[1]
    if not os.path.exists(path(label, "loaded")):
        sys.stderr.write("Boot-out failed: 3: No such process\n"); sys.exit(3)
    stop(label)
    os.remove(path(label, "loaded"))
elif verb == "enable":
    label = args[1].rsplit("/", 1)[1]
    if os.path.exists(path(label, "disabled")):
        os.remove(path(label, "disabled"))
elif verb == "disable":
    open(path(args[1].rsplit("/", 1)[1], "disabled"), "w").close()
elif verb == "kickstart":
    label = args[-1].rsplit("/", 1)[1]
    if not os.path.exists(path(label, "loaded")):
        sys.stderr.write("Could not find service\n"); sys.exit(113)
    if "-k" in args:
        stop(label)
    if pid_of(label) is None:
        start(label)
elif verb == "print":
    label = args[1].rsplit("/", 1)[1]
    if not os.path.exists(path(label, "loaded")):
        sys.stderr.write("Bad request.\nCould not find service \"%s\" in domain\n" % label)
        sys.exit(113)
    pid = pid_of(label)
    print(args[1] + " = {")
    print("\tstate = " + ("running" if pid else "not running"))
    if pid:
        print("\tpid = %d" % pid)
    print("\tlast exit code = (never exited)")
    print("}")
elif verb == "print-disabled":
    print("disabled services = {")
    for name in sorted(os.listdir(state)):
        if name.endswith(".disabled"):
            print('\t"%s" => disabled' % name[: -len(".disabled")])
    print("}")
else:
    sys.stderr.write("fake launchctl: unknown verb " + verb + "\n"); sys.exit(64)
FAKE
chmod +x "$APOGEE_LAUNCHCTL"

holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}
status_json() {
    "$APOGEE_BIN" serve service status --output-format json 2>"$WORK_DIR/status.err" </dev/null \
        || fail "serve service status failed: $(cat "$WORK_DIR/status.err")"
}
calls() { cat "$FAKE_LAUNCHD_STATE/calls.log" 2>/dev/null; }
acts() { calls | grep -v '^print' || true; }
wait_running() {
    for _ in $(seq 1 100); do
        if status_json | holds 'd["running"] and d["address"] is not None'; then return 0; fi
        sleep 0.1
    done
    fail "the service never reported running: $(status_json) -- $(cat "$LOG" 2>/dev/null)"
}
# Waits for pid $1 (a child) up to 10 seconds, killing it past that: a serve
# that was meant to be refused and started instead fails, never hangs.
wait_bounded() {
    for _ in $(seq 1 100); do
        kill -0 "$1" 2>/dev/null || { wait "$1"; return $?; }
        sleep 0.1
    done
    kill -KILL "$1" 2>/dev/null
    fail "pid $1 ($2) was still running after 10 seconds"
}
standalone() {
    "$APOGEE_BIN" complete "hello" >"$WORK_DIR/complete.out" 2>"$WORK_DIR/complete.err" </dev/null \
        || fail "complete failed $1: $(cat "$WORK_DIR/complete.err")"
    grep -q "mock response" "$WORK_DIR/complete.out" || fail "complete did not answer $1"
    printf 'hi\n' | "$APOGEE_BIN" chat -m mock >"$WORK_DIR/chat.out" 2>"$WORK_DIR/chat.err" \
        || fail "chat failed $1: $(cat "$WORK_DIR/chat.err")"
    grep -q "mock response" "$WORK_DIR/chat.out" || fail "chat did not answer $1"
}

# --- a root with no config: refused, launchd never called ----------------------
"$APOGEE_BIN" serve service install >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null
[ $? -eq 1 ] || fail "install on a root with no config did not exit 1"
grep -q "cannot open config file" "$WORK_DIR/err" || fail "the refusal named no cause: $(cat "$WORK_DIR/err")"
[ -z "$(calls)" ] || fail "a refused install called launchctl: $(calls)"

"$APOGEE_BIN" config init >/dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null || fail "set-default"
"$APOGEE_BIN" config set serve.port 0 >/dev/null 2>&1 || fail "config set serve.port 0"

# A refused bind, from the config: refused, launchd never called.
"$APOGEE_BIN" config set serve.bind 0.0.0.0 >/dev/null 2>&1 || fail "config set serve.bind"
"$APOGEE_BIN" serve service install >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null
[ $? -eq 1 ] || fail "install with a refused bind did not exit 1"
grep -q "0.0.0.0" "$WORK_DIR/err" || fail "the bind refusal named no host: $(cat "$WORK_DIR/err")"
[ -z "$(calls)" ] || fail "a refused install called launchctl: $(calls)"
"$APOGEE_BIN" config set serve.bind 127.0.0.1 >/dev/null 2>&1 || fail "config set serve.bind back"

standalone "with no service"
LABEL="$(status_json | python3 -c 'import json,sys; print(json.load(sys.stdin)["label"])')"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
LOG="$APOGEE_HOME/logs/serve.log"

# --- install ---------------------------------------------------------------------
"$APOGEE_BIN" serve service install >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null \
    || fail "install failed: $(cat "$WORK_DIR/err")"
[ -f "$PLIST" ] || fail "no plist at $PLIST"
python3 - "$PLIST" "$APOGEE_BIN" "$APOGEE_HOME" <<'PY' || fail "the plist is not as planned"
import os, plistlib, sys
p = plistlib.load(open(sys.argv[1], "rb"))
binary = os.path.realpath(sys.argv[2])
root = os.path.realpath(sys.argv[3])
args = p["ProgramArguments"]
assert os.path.isabs(args[0]) and os.path.realpath(args[0]) == binary, args
assert args[1] == "--custom" and os.path.realpath(args[2]).startswith(root), args
assert args[3:] == ["serve"], args
assert sorted(p["EnvironmentVariables"]) == ["APOGEE_HOME", "APOGEE_SERVICE", "PATH"], p["EnvironmentVariables"]
assert p["KeepAlive"] == {"SuccessfulExit": False} and p["RunAtLoad"] is True
PY
[ "$(stat -f '%Lp' "$LOG")" = 600 ] || fail "serve.log is not 0600"
wait_running
DOC="$(status_json)"
echo "$DOC" | holds 'd["installed"] and d["enabled"] and d["running"] and d["started_by_service"]' \
    || fail "status after install: $DOC"
PID="$(echo "$DOC" | python3 -c 'import json,sys; print(json.load(sys.stdin)["pid"])')"
URL="$(echo "$DOC" | python3 -c 'import json,sys; print(json.load(sys.stdin)["address"])')"
PORT="${URL##*:}"
[ "$(curl -s -o /dev/null -w '%{http_code}' --noproxy '*' "$URL/health")" = 200 ] || fail "no /health at $URL"
standalone "with the service running"
"$APOGEE_BIN" serve service install >"$WORK_DIR/out" 2>&1 </dev/null || fail "a second install failed"
grep -q "already installed" "$WORK_DIR/out" || fail "a second install did not say already installed"

# --- one server per root, one listener per port ------------------------------------
"$APOGEE_BIN" serve --port 0 >"$WORK_DIR/hand.out" 2>"$WORK_DIR/hand.err" </dev/null &
HAND=$!
echo "$HAND" >"$WORK_DIR/hand.pid"
wait_bounded "$HAND" "a hand-started serve"
[ $? -eq 1 ] || fail "a hand-started serve beside the service was not refused"
grep -q "pid $PID" "$WORK_DIR/hand.err" || fail "the refusal named no pid: $(cat "$WORK_DIR/hand.err")"
grep -q "serve service stop" "$WORK_DIR/hand.err" || fail "the refusal named no serve service stop"

OTHER="$WORK_DIR/other"
APOGEE_HOME="$OTHER" "$APOGEE_BIN" config init >/dev/null || fail "config init (other)"
APOGEE_HOME="$OTHER" "$APOGEE_BIN" config add-backend mock --type mock >/dev/null || fail "add-backend (other)"
APOGEE_HOME="$OTHER" "$APOGEE_BIN" config set-default mock >/dev/null || fail "set-default (other)"
APOGEE_HOME="$OTHER" "$APOGEE_BIN" serve --port "$PORT" >"$WORK_DIR/second.out" 2>"$WORK_DIR/second.err" </dev/null &
SECOND=$!
echo "$SECOND" >"$WORK_DIR/second.pid"
wait_bounded "$SECOND" "a second listener"
[ $? -ne 0 ] || fail "a second listener on the service's port started"
grep -q "address already in use" "$WORK_DIR/second.err" \
    || fail "a second listener did not fail address already in use: $(cat "$WORK_DIR/second.err")"
[ "$(curl -s -o /dev/null -w '%{http_code}' --noproxy '*' "$URL/health")" = 200 ] || fail "the service stopped answering"

# --- restart: a new pid, and the environment-only key warned of, never copied ------
"$APOGEE_BIN" config add-backend openai --type openai --model gpt-x >/dev/null 2>&1 || fail "add openai"
PROBE="sk-SERVICEPROBE-62d-9a8b7c6d5e4f"
OPENAI_API_KEY="$PROBE" "$APOGEE_BIN" serve service restart >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null \
    || fail "restart failed: $(cat "$WORK_DIR/err")"
grep -q "OPENAI_API_KEY in this shell; a background service does not see it" "$WORK_DIR/err" \
    || fail "restart did not warn of the environment's key: $(cat "$WORK_DIR/err")"
grep -q "auth add openai" "$WORK_DIR/err" || fail "the warning named no auth add"
wait_running
NEW="$(status_json | python3 -c 'import json,sys; print(json.load(sys.stdin)["pid"])')"
[ "$NEW" != "$PID" ] || fail "restart kept pid $PID"
for file in "$PLIST" "$LOG" "$WORK_DIR/out" "$WORK_DIR/err" "$FAKE_LAUNCHD_STATE/calls.log"; do
    grep -q "SERVICEPROBE" "$file" && fail "the key's bytes reached $file"
done
OPENAI_API_KEY="$PROBE" status_json | grep -q SERVICEPROBE && fail "the key reached the status document"
grep -rq "SERVICEPROBE" "$APOGEE_HOME/logs" && fail "the key reached a log"

# --- stop: exit 0, "stopped" in serve.log; stopped and disabled; repeat is done --------
"$APOGEE_BIN" serve service stop >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null || fail "stop failed: $(cat "$WORK_DIR/err")"
kill -0 "$NEW" 2>/dev/null && fail "stop left pid $NEW running"
grep -q "apogee serve: stopped" "$LOG" || fail "no stopped in serve.log: $(tail -5 "$LOG")"
grep -q "stopped" "$APOGEE_HOME"/logs/apogee-*.log || fail "no stopped in the operational log"
status_json | holds 'd["installed"] and not d["running"] and not d["enabled"]' || fail "status after stop: $(status_json)"
"$APOGEE_BIN" serve service stop >"$WORK_DIR/out" 2>&1 </dev/null || fail "a second stop failed"
grep -q "already stopped" "$WORK_DIR/out" || fail "a second stop did not say already stopped"
standalone "with the service stopped"

# --- start brings it back -----------------------------------------------------------
"$APOGEE_BIN" serve service start >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null || fail "start failed: $(cat "$WORK_DIR/err")"
wait_running
"$APOGEE_BIN" serve service start >"$WORK_DIR/out" 2>&1 </dev/null || fail "a second start failed"
grep -q "already running" "$WORK_DIR/out" || fail "a second start did not say already running"

# --- uninstall: the plist gone, not installed; repeat is done ---------------------------
"$APOGEE_BIN" serve service uninstall >"$WORK_DIR/out" 2>"$WORK_DIR/err" </dev/null || fail "uninstall failed: $(cat "$WORK_DIR/err")"
[ -e "$PLIST" ] && fail "uninstall left $PLIST"
status_json | holds 'not d["installed"] and not d["running"]' || fail "status after uninstall: $(status_json)"
"$APOGEE_BIN" serve service uninstall >"$WORK_DIR/out" 2>&1 </dev/null || fail "a second uninstall failed"
grep -q "not installed" "$WORK_DIR/out" || fail "a second uninstall did not say not installed"
[ -f "$LOG" ] || fail "uninstall removed serve.log"
standalone "after uninstall"

# Every call the binary made went to the fake.
acts | grep -q "^bootstrap gui/" || fail "no bootstrap was recorded"
echo "serve_service: ok ($(calls | wc -l | tr -d ' ') launchctl calls, all to the fake)"
