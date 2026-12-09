#!/usr/bin/env bash
# Reloading a running server (62b) on the real binary: the spike's probe as a
# regression fixture.
#
# A `serve --bind 127.0.0.1 --port 0 --tools` on the mock backend, then the
# probe's four config changes -- a backend added, the default moved to it, a
# permission set to allow, a website allowed -- each command's stderr ending
# with the notice that the running server applied it, and /v1/models, a chat
# naming mock2, GET /v1/admin/served and the reprinted start summary showing
# it with no drift. Then a hand edit: in `serve status`'s drift, applied by
# `serve reload --output-format json`, the drift empty after. A broken file:
# `serve reload` exits non-zero with the parse error, POST /v1/admin/reload
# answers 409, and the server keeps answering on its old set. A serve held by
# -m: set-default says models.default is held by -m and the default stays.
# On POSIX, a hand edit and kill -HUP reload a serve whose stderr is a file,
# and a serve on a pseudo-terminal still stops on SIGHUP (skipped, and said,
# on Windows or without `script`). With no server running, a config verb's
# stderr carries no notice. Skips (77) without curl or python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_reload.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_reload.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "serve_reload: $tool not found; skipping"
        exit 77
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
export APOGEE_HOME="$WORK_DIR/home"
export APOGEE_NO_UPDATE_CHECK=1
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY http_proxy https_proxy
STARTED=()
cleanup() {
    for pid in "${STARTED[@]:-}"; do
        [ -n "$pid" ] && kill -KILL "$pid" 2>/dev/null
    done
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_reload: $*" >&2; exit 1; }

holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}

CONFIG_DIR="$APOGEE_HOME/config"
CONFIG="$CONFIG_DIR/config.json"
RECORDS="$CONFIG_DIR/servers"

start_serve() {
    local log="$1"
    shift
    "$APOGEE_BIN" serve --bind 127.0.0.1 --port 0 "$@" >"$log.out" 2>"$log" </dev/null &
    PID=$!
    STARTED+=("$PID")
    PORT=""
    for _ in $(seq 1 100); do
        PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$log" 2>/dev/null | grep -o '[0-9]*$' || true)"
        [ -n "$PORT" ] && break
        kill -0 "$PID" 2>/dev/null || fail "serve exited before listening: $(cat "$log")"
        sleep 0.1
    done
    [ -n "$PORT" ] || fail "serve never reported a port: $(cat "$log")"
}

stop_serve() {
    kill "-$2" "$1" 2>/dev/null
    for _ in $(seq 1 100); do
        kill -0 "$1" 2>/dev/null || return 0
        sleep 0.1
    done
    fail "serve $1 did not stop on $2"
}

served() {
    curl -s -H "Authorization: Bearer $TOKEN" "http://127.0.0.1:$PORT/v1/admin/served"
}

default_listed() {
    curl -s "http://127.0.0.1:$PORT/v1/models" | python3 -c \
        'import json,sys; print([m["apogee_backend"] for m in json.load(sys.stdin)["data"] if m["default"]][0])'
}

# Runs a config verb and holds its stderr's last line to the notice.
verb_applied() {
    "$APOGEE_BIN" config "$@" >"$WORK_DIR/verb.out" 2>"$WORK_DIR/verb.err" </dev/null \
        || fail "config $* failed: $(cat "$WORK_DIR/verb.err")"
    [ "$(tail -n 1 "$WORK_DIR/verb.err")" = "apogee: the running server applied this" ] \
        || fail "config $* did not end with the notice: $(cat "$WORK_DIR/verb.err")"
    served | holds "d['matches_file'] is True and d['drift'] == []" \
        || fail "after config $* the server has drift: $(served)"
}

# --- setup, and a config verb with no server running --------------------------
# Plain JSON, so a hand edit here can be made with python's json.
mkdir -p "$CONFIG_DIR"
printf '{"backends": {}, "models": {}}\n' >"$CONFIG"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null 2>"$WORK_DIR/quiet.err" </dev/null \
    || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null 2>>"$WORK_DIR/quiet.err" </dev/null || fail "set-default"
grep -q "running server" "$WORK_DIR/quiet.err" && fail "a verb with no server running gave a notice"
[ -e "$RECORDS" ] && fail "a config verb made config/servers/"

# --- the probe's four changes, each applied on the spot -----------------------
start_serve "$WORK_DIR/one.err" --tools
ONE=$PID
TOKEN="$(cat "$CONFIG_DIR/admin-token")"
grep -q "runs unasked: none" "$WORK_DIR/one.err" || fail "the start summary did not say runs unasked: none"

verb_applied add-backend mock2 --type mock --model mock-2
verb_applied set-default mock2
[ "$(default_listed)" = "mock2" ] || fail "/v1/models does not list mock2 as the default"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H 'Content-Type: application/json' \
    -d '{"model":"mock2","messages":[{"role":"user","content":"hi"}]}' \
    "http://127.0.0.1:$PORT/v1/chat/completions")"
[ "$CODE" = "200" ] || fail "a chat naming mock2 answered $CODE"
verb_applied set-permission run_command allow
served | holds "d['served']['permissions'].get('run_command') == 'allow'" \
    || fail "the served view does not hold run_command: allow"
grep "runs unasked:" "$WORK_DIR/one.err" | tail -n 1 | grep -q "runs unasked: run_command" \
    || fail "the reprinted summary does not say runs unasked: run_command"
verb_applied add-allowed-host docs.python.org
served | holds "'docs.python.org' in d['served']['allowed_hosts']" || fail "the allowed host is not served"

# --- a hand edit: drift, then serve reload ------------------------------------
python3 - "$CONFIG" <<'EOF' || fail "the hand edit"
import json, sys
path = sys.argv[1]
config = json.load(open(path))
config.setdefault("permissions", {})["write_file"] = "deny"
json.dump(config, open(path, "w"), indent=2)
EOF
"$APOGEE_BIN" serve status --output-format json </dev/null 2>/dev/null \
    | holds "[e['field'] for e in d['servers'][0]['drift']] == ['permissions.write_file'] and d['servers'][0]['drift'][0]['status'] == 'unapplied'" \
    || fail "serve status does not show the hand edit in its drift"
"$APOGEE_BIN" serve reload --output-format json >"$WORK_DIR/reload.json" 2>"$WORK_DIR/reload.err" </dev/null \
    || fail "serve reload failed: $(cat "$WORK_DIR/reload.err")"
holds "[a['field'] for a in d['applied']] == ['permissions.write_file'] and d['trigger'] == 'verb' and d['refused'] is None" \
    <"$WORK_DIR/reload.json" || fail "serve reload did not apply the hand edit: $(cat "$WORK_DIR/reload.json")"
"$APOGEE_BIN" serve status --output-format json </dev/null 2>/dev/null \
    | holds "d['servers'][0]['drift'] == []" || fail "the drift is not empty after the reload"
grep -q "reloaded (verb): applied permissions.write_file" "$WORK_DIR/one.err" \
    || fail "serve did not say the reload on its stderr"

# --- a broken file is refused; the old set keeps answering --------------------
cp "$CONFIG" "$WORK_DIR/good.json"
printf '{ "backends": ' >"$CONFIG"
if "$APOGEE_BIN" serve reload >"$WORK_DIR/broken.out" 2>"$WORK_DIR/broken.err" </dev/null; then
    fail "serve reload accepted a broken file"
fi
grep -q "not valid JSON" "$WORK_DIR/broken.err" || fail "serve reload did not say the parse error: $(cat "$WORK_DIR/broken.err")"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $TOKEN" \
    "http://127.0.0.1:$PORT/v1/admin/reload")"
[ "$CODE" = "409" ] || fail "POST /v1/admin/reload on a broken file answered $CODE"
[ "$(default_listed)" = "mock2" ] || fail "the server stopped answering on its old set"
cp "$WORK_DIR/good.json" "$CONFIG"

# --- SIGHUP reloads a serve whose stderr is a file ----------------------------
case "$(uname -s)" in
    MINGW* | MSYS* | CYGWIN*) HUP=no ;;
    *) HUP=yes ;;
esac
if [ "$HUP" = yes ]; then
    holds "d['hangup_reloads'] is True" <"$RECORDS/$ONE.json" || fail "the record does not say SIGHUP reloads"
    python3 - "$CONFIG" <<'EOF' || fail "the second hand edit"
import json, sys
path = sys.argv[1]
config = json.load(open(path))
config["permissions"]["write_file"] = "ask"
json.dump(config, open(path, "w"), indent=2)
EOF
    kill -HUP "$ONE"
    for _ in $(seq 1 100); do
        served | holds "d['drift'] == [] and d['served']['permissions'].get('write_file') == 'ask'" && break
        sleep 0.1
    done
    served | holds "d['drift'] == []" || fail "SIGHUP did not reload: $(served)"
    kill -0 "$ONE" 2>/dev/null || fail "SIGHUP stopped a serve whose stderr is a file"
    grep -q "reloaded (signal)" "$WORK_DIR/one.err" || fail "serve did not say the signal's reload"
else
    echo "serve_reload: no SIGHUP on this platform; the signal phase is skipped"
fi
stop_serve "$ONE" TERM
[ -e "$RECORDS/$ONE.json" ] && fail "the record outlived a SIGTERM"

# --- a default -m holds -------------------------------------------------------
"$APOGEE_BIN" config set-default mock >/dev/null 2>&1 </dev/null || fail "set-default mock"
start_serve "$WORK_DIR/held.err" -m mock
HELD=$PID
TOKEN="$(cat "$CONFIG_DIR/admin-token")"
"$APOGEE_BIN" config set-default mock2 >/dev/null 2>"$WORK_DIR/held-verb.err" </dev/null || fail "set-default under -m"
tail -n 1 "$WORK_DIR/held-verb.err" | grep -q "held_by_flag: models.default (-m)" \
    || fail "set-default under -m did not say the flag holds it: $(cat "$WORK_DIR/held-verb.err")"
[ "$(default_listed)" = "mock" ] || fail "a serve held by -m moved its default"
stop_serve "$HELD" TERM

# --- a serve on a terminal stops on SIGHUP ------------------------------------
if [ "$HUP" = yes ] && command -v script >/dev/null 2>&1; then
    if script --version 2>/dev/null | grep -q util-linux; then
        # util-linux's script(1) may close the terminal at its input's end:
        # the input is a pipe this shell holds open until the phase ends.
        mkfifo "$WORK_DIR/tty.in" || fail "mkfifo"
        exec 9<>"$WORK_DIR/tty.in"
        script -qec "'$APOGEE_BIN' serve --bind 127.0.0.1 --port 0" /dev/null \
            <"$WORK_DIR/tty.in" >/dev/null 2>&1 &
    else
        # The BSD one needs its input to be no socket (a FIFO is one on
        # macOS), and keeps the terminal open past the input's end.
        exec 9>/dev/null
        script -q /dev/null "$APOGEE_BIN" serve --bind 127.0.0.1 --port 0 \
            </dev/null >/dev/null 2>&1 &
    fi
    STARTED+=("$!")
    TTY_PID=""
    for _ in $(seq 1 100); do
        for record in "$RECORDS"/*.json; do
            [ -f "$record" ] || continue
            TTY_PID="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["pid"])' "$record")"
        done
        [ -n "$TTY_PID" ] && break
        sleep 0.1
    done
    [ -n "$TTY_PID" ] || fail "the serve on a pseudo-terminal wrote no record"
    STARTED+=("$TTY_PID")
    holds "d['hangup_reloads'] is False" <"$RECORDS/$TTY_PID.json" \
        || fail "a serve on a terminal says SIGHUP reloads it"
    stop_serve "$TTY_PID" HUP
    [ -e "$RECORDS/$TTY_PID.json" ] && fail "the terminal serve's record outlived SIGHUP"
    exec 9>&-
else
    echo "serve_reload: no SIGHUP or no script(1); the terminal phase is skipped"
fi

echo "serve_reload: OK"
