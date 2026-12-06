#!/usr/bin/env bash
# `apogee serve activity` and `GET /v1/admin/activity` (62e) on the real
# binary: the admin-mode spike's probe (wall A3) as a regression fixture.
#
# A device `phone` and an app `portfolio` are paired with --print-token; a
# `serve --bind 127.0.0.1 --port 0 -v` runs in a scratch home on the mock
# backend while an admin-token subscriber holds /v1/admin/events open.
# `phone` mints a session with a planted prompt and chats on it again,
# `portfolio` chats once, and an anonymous caller asks for "model":"nope".
# Then `serve activity --output-format json` must list device:phone,
# app:portfolio, admin and anonymous:127.0.0.1 -- phone's session on mock with
# 2 turns, 2 ok requests and estimated tokens, the anonymous row 1 refused --
# and be the route's document; every request-caused event must carry
# `caller`, agent.run.completed its `usage`; the planted prompt and the
# tokens must appear in no output, event or log; `apogee apps revoke` keeps
# portfolio's row, marked; and with no server running the verb exits 1 in
# 62a's words while chat and complete answer as before. Every serve started
# is killed. POSIX only, like the other shell checks. Skips (77) without curl
# or python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_activity.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_activity.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "serve_activity: $tool not found; skipping"
        exit 77
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
export APOGEE_HOME="$WORK_DIR/home"
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY http_proxy https_proxy
SERVER=""
EVENTS=""
cleanup() {
    [ -n "$EVENTS" ] && kill "$EVENTS" 2>/dev/null
    [ -n "$SERVER" ] && kill -KILL "$SERVER" 2>/dev/null
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_activity: $*" >&2; exit 1; }

holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}

PLANTED="planted-prompt-saffron-quokka-$$"

mkdir -p "$APOGEE_HOME"
"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
CONFIG_DIR="$APOGEE_HOME/config"

# --- no server: 62a's words, exit 1; chat and complete as before -------------
"$APOGEE_BIN" serve activity >"$WORK_DIR/none.out" 2>"$WORK_DIR/none.err" </dev/null
[ $? -eq 1 ] || fail "serve activity with no server did not exit 1"
grep -q "no server is running for this install" "$WORK_DIR/none.err" \
    || fail "serve activity with no server did not say so: $(cat "$WORK_DIR/none.err")"
[ -e "$CONFIG_DIR/servers" ] && fail "serve activity made config/servers/"
"$APOGEE_BIN" complete "hello" >"$WORK_DIR/complete.out" 2>&1 </dev/null || fail "complete failed"
grep -q "mock response" "$WORK_DIR/complete.out" || fail "complete did not answer"
printf 'hi\n' | "$APOGEE_BIN" chat -m mock >"$WORK_DIR/chat.out" 2>&1 || fail "chat failed"
grep -q "mock response" "$WORK_DIR/chat.out" || fail "chat did not answer"

# --- the credentials ---------------------------------------------------------
PHONE="$("$APOGEE_BIN" devices pair --print-token --name phone </dev/null 2>"$WORK_DIR/pair.err")" \
    || fail "devices pair: $(cat "$WORK_DIR/pair.err")"
case "$PHONE" in apd_*) ;; *) fail "the device token is not a device's: $PHONE" ;; esac
"$APOGEE_BIN" apps pair --name portfolio --on "this machine" --print-token --json \
    >"$WORK_DIR/app.json" 2>"$WORK_DIR/app.err" </dev/null || fail "apps pair: $(cat "$WORK_DIR/app.err")"
APP="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["token"])' "$WORK_DIR/app.json")"
case "$APP" in apa_*) ;; *) fail "the app token is not an app's: $APP" ;; esac

# --- serve -------------------------------------------------------------------
"$APOGEE_BIN" serve --bind 127.0.0.1 --port 0 -v >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" </dev/null &
SERVER=$!
PORT=""
for _ in $(seq 1 100); do
    PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited before listening: $(cat "$WORK_DIR/serve.err")"
    sleep 0.1
done
[ -n "$PORT" ] || fail "serve never reported a port"
BASE="http://127.0.0.1:$PORT"
ADMIN="$(cat "$CONFIG_DIR/admin-token")"

# The probe's 404, replaced.
[ "$(curl -s -o /dev/null -w '%{http_code}' "$BASE/v1/admin/activity")" = "401" ] \
    || fail "the activity route did not refuse a read without the token"

# An admin-token subscriber on the events.
curl -s -N --max-time 20 -H "Authorization: Bearer $ADMIN" "$BASE/v1/admin/events" >"$WORK_DIR/events.txt" 2>/dev/null &
EVENTS=$!
for _ in $(seq 1 50); do
    [ -s "$WORK_DIR/events.txt" ] && break
    sleep 0.1
done

chat() { # bearer body
    curl -s -w '\n%{http_code}' -H 'Content-Type: application/json' ${1:+-H "Authorization: Bearer $1"} \
        -d "$2" "$BASE/v1/chat/completions"
}
MINT="$(chat "$PHONE" "{\"session_id\":\"new\",\"messages\":[{\"role\":\"user\",\"content\":\"$PLANTED\"}]}")"
[ "$(printf '%s' "$MINT" | tail -n1)" = "200" ] || fail "phone's minting chat failed: $MINT"
SESSION="$(printf '%s' "$MINT" | sed '$d' | python3 -c 'import json,sys; print(json.load(sys.stdin)["session_id"])')"
AGAIN="$(chat "$PHONE" "{\"session_id\":\"$SESSION\",\"messages\":[{\"role\":\"user\",\"content\":\"$PLANTED\"}]}")"
[ "$(printf '%s' "$AGAIN" | tail -n1)" = "200" ] || fail "phone's second chat failed: $AGAIN"
APPS="$(chat "$APP" '{"messages":[{"role":"user","content":"hi"}]}')"
[ "$(printf '%s' "$APPS" | tail -n1)" = "200" ] || fail "portfolio's chat failed: $APPS"
NOPE="$(chat "" '{"model":"nope","messages":[{"role":"user","content":"hi"}]}')"
[ "$(printf '%s' "$NOPE" | tail -n1)" = "400" ] || fail "the anonymous ask for nope was not a 400: $NOPE"

"$APOGEE_BIN" serve activity --output-format json >"$WORK_DIR/activity.json" 2>"$WORK_DIR/activity.err" </dev/null \
    || fail "serve activity failed: $(cat "$WORK_DIR/activity.err")"
holds "sorted(r['key'] for r in d['rows']) == ['admin', 'anonymous:127.0.0.1', 'app:portfolio', 'device:phone']" \
    <"$WORK_DIR/activity.json" || fail "the rows are not the four credentials: $(cat "$WORK_DIR/activity.json")"
holds "(lambda p: p['addresses'] == ['127.0.0.1'] and p['connected'] and p['connected_since'] and p['last_seen']
        and len(p['sessions']) == 1 and p['sessions'][0]['session_id'] == '$SESSION'
        and p['sessions'][0]['backend'] == 'mock' and p['sessions'][0]['turns'] == 2
        and p['requests']['ok'] == 2 and p['requests']['refused'] == 0
        and p['backends'][0]['name'] == 'mock' and p['backends'][0]['estimated']['completion_tokens'] > 0
        and p['backends'][0]['completion_tokens'] == 0)(next(r for r in d['rows'] if r['key'] == 'device:phone'))" \
    <"$WORK_DIR/activity.json" || fail "phone's row is not its activity: $(cat "$WORK_DIR/activity.json")"
# Two refusals from the anonymous peer: the tokenless read above, and nope.
holds "next(r for r in d['rows'] if r['key'] == 'anonymous:127.0.0.1')['requests'] == {'ok': 0, 'refused': 2, 'failed': 0, 'cancelled': 0}" \
    <"$WORK_DIR/activity.json" || fail "the anonymous refusals were not counted: $(cat "$WORK_DIR/activity.json")"
holds "next(r for r in d['rows'] if r['key'] == 'app:portfolio')['requests']['ok'] == 1" \
    <"$WORK_DIR/activity.json" || fail "portfolio's chat was not counted"

# The twin: the route's document, the verb's print of it. The admin row's
# own read moves its last_seen, so the two are held equal without it.
curl -s -H "Authorization: Bearer $ADMIN" "$BASE/v1/admin/activity" >"$WORK_DIR/route.json"
python3 - "$WORK_DIR/activity.json" "$WORK_DIR/route.json" <<'PY' || fail "the verb and the route differ"
import json, sys
def without_admin(path):
    d = json.load(open(path))
    d["rows"] = [r for r in d["rows"] if r["key"] != "admin"]
    return d
sys.exit(0 if without_admin(sys.argv[1]) == without_admin(sys.argv[2]) else 1)
PY

"$APOGEE_BIN" serve activity >"$WORK_DIR/activity.txt" 2>&1 </dev/null || fail "serve activity text failed"
grep -q '^device:phone  connected since' "$WORK_DIR/activity.txt" || fail "the text has no phone line: $(cat "$WORK_DIR/activity.txt")"
"$APOGEE_BIN" serve activity phone >"$WORK_DIR/phone.txt" 2>&1 </dev/null || fail "serve activity phone failed"
grep -q 'app:portfolio' "$WORK_DIR/phone.txt" && fail "serve activity phone did not narrow to phone"
"$APOGEE_BIN" serve activity tablet >"$WORK_DIR/tablet.txt" 2>&1 </dev/null
[ $? -eq 1 ] || fail "an unknown name did not exit 1"
grep -q 'devices list' "$WORK_DIR/tablet.txt" || fail "an unknown name did not name devices list: $(cat "$WORK_DIR/tablet.txt")"

# A revoked app's row stays, marked, with its counts.
"$APOGEE_BIN" apps revoke portfolio >/dev/null 2>&1 </dev/null || fail "apps revoke"
"$APOGEE_BIN" serve activity --output-format json >"$WORK_DIR/revoked.json" 2>/dev/null </dev/null || fail "serve activity after revoke"
holds "(lambda a: a['revoked'] is True and a['requests']['ok'] == 1)(next(r for r in d['rows'] if r['key'] == 'app:portfolio'))" \
    <"$WORK_DIR/revoked.json" || fail "the revoked app's row was not kept, marked: $(cat "$WORK_DIR/revoked.json")"

# --- the events: caller on every request-caused one, usage on completed ------
kill "$EVENTS" 2>/dev/null
wait "$EVENTS" 2>/dev/null
EVENTS=""
python3 - "$WORK_DIR/events.txt" <<'PY' || fail "the events lack caller or usage: $(cat "$WORK_DIR/events.txt")"
import json, sys
kind = None
seen = {}
for line in open(sys.argv[1]):
    line = line.rstrip("\n")
    if line.startswith("event: "):
        kind = line[len("event: "):]
    elif line.startswith("data: ") and kind:
        data = json.loads(line[len("data: "):])
        data = data.get("data", data)
        seen.setdefault(kind, []).append(data)
for kind in ("session.created", "agent.run.started", "agent.run.completed"):
    if not seen.get(kind):
        sys.exit("no " + kind)
    for data in seen[kind]:
        caller = data.get("caller")
        if not caller or caller.get("address") != "127.0.0.1" or caller.get("kind") not in ("device", "app"):
            sys.exit(kind + " lacks its caller: " + json.dumps(data))
created = seen["session.created"][0]
if created["caller"] != {"kind": "device", "name": "phone", "address": "127.0.0.1",
                          "person": {"id": "owner", "name": "Owner"}} or created["model"] != "mock":
    sys.exit("session.created is not phone's: " + json.dumps(created))
for data in seen["agent.run.completed"]:
    if data.get("ok") and "usage" not in data:
        sys.exit("agent.run.completed lacks usage")
PY

# --- never contents, never a token ---------------------------------------------
kill -TERM "$SERVER" 2>/dev/null
for _ in $(seq 1 100); do
    kill -0 "$SERVER" 2>/dev/null || break
    sleep 0.1
done
kill -0 "$SERVER" 2>/dev/null && fail "serve did not stop on TERM"
SERVER=""
SURFACES=("$WORK_DIR/activity.json" "$WORK_DIR/route.json" "$WORK_DIR/activity.txt" "$WORK_DIR/phone.txt"
    "$WORK_DIR/revoked.json" "$WORK_DIR/events.txt" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out")
LOGS=("$APOGEE_HOME"/logs/*.log)
for probe in "$PLANTED" "$PHONE" "$APP" "$ADMIN"; do
    grep -l -- "$probe" "${SURFACES[@]}" "${LOGS[@]}" 2>/dev/null && fail "a planted prompt or a token reached a surface"
done

echo "serve_activity: ok"
