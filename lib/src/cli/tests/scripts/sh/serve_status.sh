#!/usr/bin/env bash
# `apogee serve status` (62a) on the real binary: the admin-mode spike's probe
# (wall A2) as a regression fixture.
#
# A home that never served answers "not running" and is left byte-identical;
# a running serve keeps a 0600 runtime record in a 0700 directory and is
# reported running with its pid and the port its start line printed; a served
# session moves the live count; two servers on one install are both listed;
# SIGTERM removes the record; kill -9 leaves it stale, `check` warns and
# `check --fix` removes it, and the next serve sweeps one; a TLS serve is
# asked with its pin; chat and complete answer with config/servers absent and
# unreadable; and the admin token is in no output and no -v log. POSIX only,
# like the other shell checks. Skips (77) without curl or python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_status.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_status.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "serve_status: $tool not found; skipping"
        exit 77
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
export APOGEE_HOME="$WORK_DIR/home"
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY http_proxy https_proxy
SERVERS=()
cleanup() {
    for pid in "${SERVERS[@]:-}"; do
        [ -n "$pid" ] && kill -KILL "$pid" 2>/dev/null
    done
    chmod -R u+rwx "$WORK_DIR" 2>/dev/null
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_status: $*" >&2; exit 1; }

mode_of() {
    if stat --version >/dev/null 2>&1; then stat -c '%a' "$1"; else stat -f '%Lp' "$1"; fi
}

# A tree's names and contents, for "byte-identical".
tree_of() {
    (cd "$1" && find . -print | LC_ALL=C sort | while read -r path; do
        if [ -f "$path" ]; then echo "$path $(cksum <"$path")"; else echo "$path"; fi
    done)
}

# Reads `serve status --output-format json` from stdin and runs a Python
# expression over it as `d`; exits non-zero when it is false.
holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}

status_json() {
    "$APOGEE_BIN" serve status --output-format json 2>"$WORK_DIR/status.err" </dev/null \
        || fail "serve status failed: $(cat "$WORK_DIR/status.err")"
}

# Starts a serve with the given flags, waits for its start line, and sets
# PID and PORT.
start_serve() {
    local log="$1"
    shift
    "$APOGEE_BIN" serve --port 0 "$@" >"$log.out" 2>"$log" </dev/null &
    PID=$!
    SERVERS+=("$PID")
    PORT=""
    for _ in $(seq 1 100); do
        PORT="$(grep -o 'listening on https\{0,1\}://127.0.0.1:[0-9]*' "$log" 2>/dev/null | grep -o '[0-9]*$' || true)"
        [ -n "$PORT" ] && break
        kill -0 "$PID" 2>/dev/null || fail "serve exited before listening: $(cat "$log")"
        sleep 0.1
    done
    [ -n "$PORT" ] || fail "serve never reported a port: $(cat "$log")"
}

# Stops a serve with a signal and waits for it to go.
stop_serve() {
    kill "-$2" "$1" 2>/dev/null
    for _ in $(seq 1 100); do
        kill -0 "$1" 2>/dev/null || return 0
        sleep 0.1
    done
    fail "serve $1 did not stop on $2"
}

standalone() {
    "$APOGEE_BIN" complete "hello" >"$WORK_DIR/complete.out" 2>"$WORK_DIR/complete.err" </dev/null \
        || fail "complete failed $1: $(cat "$WORK_DIR/complete.err")"
    grep -q "mock response" "$WORK_DIR/complete.out" || fail "complete did not answer $1"
    printf 'hi\n' | "$APOGEE_BIN" chat -m mock >"$WORK_DIR/chat.out" 2>"$WORK_DIR/chat.err" \
        || fail "chat failed $1: $(cat "$WORK_DIR/chat.err")"
    grep -q "mock response" "$WORK_DIR/chat.out" || fail "chat did not answer $1"
}

# --- a home that never served: not running, nothing created -------------------
mkdir -p "$APOGEE_HOME"
"$APOGEE_BIN" serve status >"$WORK_DIR/fresh.out" 2>"$WORK_DIR/fresh.err" </dev/null \
    || fail "serve status on an empty home failed: $(cat "$WORK_DIR/fresh.err")"
grep -q "no server is running for this install" "$WORK_DIR/fresh.out" \
    || fail "an empty home was not said not running: $(cat "$WORK_DIR/fresh.out")"
[ -z "$(ls -A "$APOGEE_HOME")" ] || fail "serve status wrote into an empty home: $(ls -A "$APOGEE_HOME")"

"$APOGEE_BIN" config init >/dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null || fail "set-default"
CONFIG_DIR="$APOGEE_HOME/config"
RECORDS="$CONFIG_DIR/servers"
BEFORE="$(tree_of "$APOGEE_HOME")"
status_json | holds 'd["running"] is False and d["servers"] == []' || fail "a fresh install was not said not running"
"$APOGEE_BIN" serve status --output-format text >/dev/null 2>&1 </dev/null || fail "text form"
[ "$(tree_of "$APOGEE_HOME")" = "$BEFORE" ] || fail "serve status changed a home that never served"
[ -e "$RECORDS" ] && fail "serve status made config/servers/"
[ -e "$CONFIG_DIR/admin-token" ] && fail "serve status made an admin token"

# The anti-goal: with config/servers/ absent, chat and complete answer.
standalone "with config/servers/ absent"
[ -e "$RECORDS" ] && fail "chat or complete made config/servers/"

# --- a running server --------------------------------------------------------
start_serve "$WORK_DIR/one.err" --bind 127.0.0.1 -v
ONE=$PID
ONE_PORT=$PORT
TOKEN="$(cat "$CONFIG_DIR/admin-token")"
[ -n "$TOKEN" ] || fail "serve made no admin token"
[ -f "$RECORDS/$ONE.json" ] || fail "no runtime record at $RECORDS/$ONE.json"
[ "$(mode_of "$RECORDS")" = "700" ] || fail "config/servers is $(mode_of "$RECORDS"), not 700"
[ "$(mode_of "$RECORDS/$ONE.json")" = "600" ] || fail "the record is $(mode_of "$RECORDS/$ONE.json"), not 600"
grep -q "$TOKEN" "$RECORDS/$ONE.json" && fail "the runtime record holds the admin token"
grep -q "runtime record: $RECORDS/$ONE.json" "$WORK_DIR/one.err" || fail "-v did not name the record"

status_json >"$WORK_DIR/running.json"
holds "d['running'] is True and len(d['servers']) == 1 and d['servers'][0]['state'] == 'running'" \
    <"$WORK_DIR/running.json" || fail "a running server was not reported running: $(cat "$WORK_DIR/running.json")"
holds "(lambda s: s['record']['pid'] == $ONE and s['record']['address']['port'] == $ONE_PORT
        and s['record']['address']['scheme'] == 'http'
        and s['record']['admin']['url'] == 'http://127.0.0.1:$ONE_PORT/v1/admin'
        and s['record']['admin']['token_file'] == '$CONFIG_DIR/admin-token'
        and s['record']['flags']['bind'] == '127.0.0.1' and s['record']['flags']['port'] == $ONE_PORT
        and s['record']['backends'] == {'served': ['mock'], 'default': 'mock'}
        and s['live']['sessions']['live'] == 0 and s['live']['connections']['open'] >= 1
        and s['live']['uptime_seconds'] >= 0)(d['servers'][0])" <"$WORK_DIR/running.json" \
    || fail "the running document is not the server's: $(cat "$WORK_DIR/running.json")"
grep -q "$TOKEN" "$WORK_DIR/running.json" "$WORK_DIR/status.err" && fail "serve status printed the admin token"

# The route itself: 401 without the token, 200 with it, no path in it.
CODE="$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$ONE_PORT/v1/admin/status")"
[ "$CODE" = "401" ] || fail "GET /v1/admin/status without the token answered $CODE"
curl -s -H "Authorization: Bearer $TOKEN" "http://127.0.0.1:$ONE_PORT/v1/admin/status" >"$WORK_DIR/route.json"
grep -q "$APOGEE_HOME" "$WORK_DIR/route.json" && fail "the status route names a path"

# A served session moves the live count.
curl -s -H 'Content-Type: application/json' \
    -d '{"messages":[{"role":"user","content":"hi"}],"session_id":"new"}' \
    "http://127.0.0.1:$ONE_PORT/v1/chat/completions" >/dev/null || fail "the served chat failed"
status_json | holds "d['servers'][0]['live']['sessions']['live'] == 1" || fail "a served session was not counted"

"$APOGEE_BIN" serve status >"$WORK_DIR/running.txt" 2>&1 </dev/null || fail "serve status text"
grep -q "running  pid $ONE  http://127.0.0.1:$ONE_PORT (loopback)" "$WORK_DIR/running.txt" \
    || fail "the text form did not say it: $(cat "$WORK_DIR/running.txt")"
grep -q "$TOKEN" "$WORK_DIR/running.txt" && fail "the text form printed the admin token"

# check sees it from the record and its pid alone.
"$APOGEE_BIN" check --output-format json >"$WORK_DIR/check.json" 2>/dev/null </dev/null
holds "any(r['section'] == 'Server' and r['detail'].startswith('running, pid $ONE') for r in d['rows'])" \
    <"$WORK_DIR/check.json" || fail "check has no running Server row"

# --- two servers on one install ---------------------------------------------
start_serve "$WORK_DIR/two.err" --bind 127.0.0.1
TWO=$PID
status_json | holds "sorted(s['record']['pid'] for s in d['servers']) == sorted([$ONE, $TWO]) and all(s['state'] == 'running' for s in d['servers'])" \
    || fail "two servers were not both listed"
stop_serve "$TWO" TERM

# --- SIGTERM removes the record ----------------------------------------------
stop_serve "$ONE" TERM
[ -e "$RECORDS/$ONE.json" ] && fail "the record outlived a SIGTERM"
status_json | holds "d['running'] is False and d['servers'] == []" || fail "a stopped server was not said not running"
grep -q "$TOKEN" "$WORK_DIR/one.err" && fail "serve -v's log holds the admin token"

# --- kill -9 leaves it stale -------------------------------------------------
start_serve "$WORK_DIR/killed.err" --bind 127.0.0.1
KILLED=$PID
stop_serve "$KILLED" KILL
status_json | holds "len(d['servers']) == 1 and d['servers'][0]['state'] == 'stale' and d['servers'][0]['record']['pid'] == $KILLED" \
    || fail "a killed server's record was not said stale"
"$APOGEE_BIN" serve status </dev/null | grep -q "stale  pid $KILLED" || fail "the text form did not say stale"
"$APOGEE_BIN" check --output-format json >"$WORK_DIR/check-stale.json" 2>/dev/null </dev/null
holds "any(r['section'] == 'Server' and r['status'] == 'warn' and 'pid $KILLED is not running' in r['detail'] and r.get('remedy', '').endswith('check --fix') for r in d['rows'])" \
    <"$WORK_DIR/check-stale.json" || fail "check did not warn of the stale record"
"$APOGEE_BIN" check --fix >"$WORK_DIR/fix.out" 2>&1 </dev/null
[ -e "$RECORDS/$KILLED.json" ] && fail "check --fix left the stale record"
status_json | holds "d['servers'] == []" || fail "after --fix a record remains"

# The next serve sweeps a stale record before it writes its own.
start_serve "$WORK_DIR/killed2.err" --bind 127.0.0.1
stop_serve "$PID" KILL
STALE=$PID
start_serve "$WORK_DIR/sweeper.err" --bind 127.0.0.1
[ -e "$RECORDS/$STALE.json" ] && fail "a new serve did not sweep the stale record"
status_json | holds "[s['record']['pid'] for s in d['servers']] == [$PID]" || fail "the sweeping serve is not the only one listed"
stop_serve "$PID" TERM

# --- the anti-goal again: config/servers/ present and unreadable --------------
chmod 000 "$RECORDS"
standalone "with config/servers/ unreadable"
chmod 700 "$RECORDS"

# --- a TLS serve is asked with its pin ----------------------------------------
start_serve "$WORK_DIR/tls.err" --bind 127.0.0.1 --tls on
status_json | holds "d['servers'][0]['state'] == 'running' and d['servers'][0]['record']['address']['scheme'] == 'https' and d['servers'][0]['record']['address']['pin'].startswith('sha256//')" \
    || fail "a TLS serve was not asked with its pin: $(status_json)"
stop_serve "$PID" TERM

echo "serve_status: OK"
