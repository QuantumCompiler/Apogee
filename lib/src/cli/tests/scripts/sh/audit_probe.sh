#!/usr/bin/env bash
# The audit log (62f) on the real binary: seven config edits made through
# the CLI, then a `serve --bind 127.0.0.1 --port 0` on the mock backend that
# takes two chats from a paired device (one a 400), two refused admin
# requests (no token, a one-byte-off token), one admin read and two admin
# writes. `audit list --output-format json` must hold each act once -- the
# CLI's as `local` by the command's words, the admin writes as `admin` at
# 127.0.0.1 with their config change absorbed, the refusals as `unknown` at
# the peer, the read not at all, the chats as the device with `mock` -- and
# be the route's document; the files must be 0600 in a 0700 directory; and
# the planted prompt, the tokens and the query string must be in no audit
# file. Every serve started is stopped. POSIX only, like the other shell
# checks. Skips (77) without curl or python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: audit_probe.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: audit_probe.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "audit_probe: $tool not found; skipping"
        exit 77
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
export APOGEE_HOME="$WORK_DIR/home"
export APOGEE_NO_UPDATE_CHECK=1
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY http_proxy https_proxy
SERVER=""
cleanup() {
    [ -n "$SERVER" ] && kill -KILL "$SERVER" 2>/dev/null
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "audit_probe: $*" >&2; exit 1; }

holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}

PLANTED="planted-prompt-heron-marmot-$$"
QUERY="query-token-wombat-$$"
AUDIT="$APOGEE_HOME/audit"

mkdir -p "$APOGEE_HOME"
"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
BEFORE="$(cat "$AUDIT"/*.jsonl 2>/dev/null | wc -l | tr -d ' ')"

# --- seven config edits ------------------------------------------------------
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend"
"$APOGEE_BIN" config set ui.markdown false >/dev/null </dev/null || fail "set ui.markdown"
"$APOGEE_BIN" config set audit.keep_days 30 >/dev/null </dev/null || fail "set audit.keep_days"
"$APOGEE_BIN" config set-permission write_file deny >/dev/null </dev/null || fail "set-permission"
# A change to what is already there is no act: not recorded.
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
"$APOGEE_BIN" config add-allowed-host example.com >/dev/null </dev/null || fail "add-allowed-host"
"$APOGEE_BIN" config set update.check false >/dev/null </dev/null || fail "set update.check"
"$APOGEE_BIN" config set memory.recall false >/dev/null </dev/null || fail "set memory.recall"
"$APOGEE_BIN" audit list --action config --output-format json >"$WORK_DIR/cli.json" 2>"$WORK_DIR/cli.err" </dev/null \
    || fail "audit list: $(cat "$WORK_DIR/cli.err")"
holds "len([e for e in d['entries'] if e['door'] == 'cli' and e['outcome'] == 'ok']) == 7 + $BEFORE" \
    <"$WORK_DIR/cli.json" || fail "the seven config edits are not seven entries: $(cat "$WORK_DIR/cli.json")"
holds "all(e['actor']['kind'] == 'local' and e['actor']['via'] == 'pipe' and e['actor'].get('user') for e in d['entries'])" \
    <"$WORK_DIR/cli.json" || fail "a config edit is not the local user's"
holds "any(e['action'] == 'config set' and e['target'] == ['audit.keep_days'] and e['detail'] == {'keep_days': '30'} for e in d['entries'])" \
    <"$WORK_DIR/cli.json" || fail "the keep_days edit is not named with its value"
holds "any(e['action'] == 'config add-allowed-host' and e['detail'].get('added') == 'example.com' for e in d['entries'])" \
    <"$WORK_DIR/cli.json" || fail "the added host is not named"
holds "d['keep_days'] == 30" <"$WORK_DIR/cli.json" || fail "keep_days is not the config's"

# --- serve ---------------------------------------------------------------------
PHONE="$("$APOGEE_BIN" devices pair --print-token --name phone </dev/null 2>"$WORK_DIR/pair.err")" \
    || fail "devices pair: $(cat "$WORK_DIR/pair.err")"
"$APOGEE_BIN" serve --bind 127.0.0.1 --port 0 >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" </dev/null &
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
ADMIN="$(cat "$APOGEE_HOME/config/admin-token")"
ALMOST="${ADMIN%?}x"
[ "$ALMOST" != "$ADMIN" ] || ALMOST="${ADMIN%?}y"

code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
[ "$(code -H 'Content-Type: application/json' -H "Authorization: Bearer $PHONE" \
    -d "{\"messages\":[{\"role\":\"user\",\"content\":\"$PLANTED\"}]}" "$BASE/v1/chat/completions?token=$QUERY")" = "200" ] \
    || fail "phone's chat failed"
[ "$(code -H 'Content-Type: application/json' -H "Authorization: Bearer $PHONE" \
    -d '{"model":"nope","messages":[{"role":"user","content":"hi"}]}' "$BASE/v1/chat/completions")" = "400" ] \
    || fail "the ask for nope was not a 400"
[ "$(code -X PUT -d '{"level":"allow"}' "$BASE/v1/admin/permissions/write_file")" = "401" ] \
    || fail "a tokenless admin write was not refused"
[ "$(code -X PUT -H "Authorization: Bearer $ALMOST" -d '{"level":"allow"}' "$BASE/v1/admin/permissions/write_file")" = "401" ] \
    || fail "a one-byte-off admin token was not refused"
[ "$(code -H "Authorization: Bearer $ADMIN" "$BASE/v1/admin/permissions")" = "200" ] || fail "the admin read failed"
[ "$(code -X PUT -H "Authorization: Bearer $ADMIN" -d '{"level":"allow"}' "$BASE/v1/admin/permissions/write_file")" = "200" ] \
    || fail "the first admin write failed"
[ "$(code -X PUT -H "Authorization: Bearer $ADMIN" -d '{"level":"deny"}' "$BASE/v1/admin/permissions/edit_file?token=$QUERY")" = "200" ] \
    || fail "the second admin write failed"

curl -s -H "Authorization: Bearer $ADMIN" "$BASE/v1/admin/audit" >"$WORK_DIR/route.json"
"$APOGEE_BIN" audit list --output-format json >"$WORK_DIR/again.json" 2>/dev/null </dev/null || fail "audit list again"
python3 -c 'import json,sys; sys.exit(0 if json.load(open(sys.argv[1])) == json.load(open(sys.argv[2])) else 1)' \
    "$WORK_DIR/route.json" "$WORK_DIR/again.json" \
    || fail "the route and the verb differ: $(cat "$WORK_DIR/route.json") / $(cat "$WORK_DIR/again.json")"

# --- stop ----------------------------------------------------------------------
kill -TERM "$SERVER" 2>/dev/null
for _ in $(seq 1 100); do
    kill -0 "$SERVER" 2>/dev/null || break
    sleep 0.1
done
kill -0 "$SERVER" 2>/dev/null && fail "serve did not stop on TERM"
SERVER=""

# --- what was recorded, the refusals' count said at the stop -----------------
"$APOGEE_BIN" audit list --output-format json >"$WORK_DIR/all.json" 2>"$WORK_DIR/all.err" </dev/null \
    || fail "audit list: $(cat "$WORK_DIR/all.err")"
python3 - "$WORK_DIR/all.json" <<'PY' || fail "the served acts are not recorded as they happened: $(cat "$WORK_DIR/all.json")"
import json, sys
d = json.load(open(sys.argv[1]))
served = [e for e in d["entries"] if e["door"] != "cli"]
inference = [e for e in served if e["door"] == "inference"]
assert len(inference) == 2, inference
assert all(e["actor"]["kind"] == "device" and e["actor"]["name"] == "phone" for e in inference)
assert sorted(e["outcome"] for e in inference) == ["error", "ok"], inference
ok = next(e for e in inference if e["outcome"] == "ok")
assert ok["backend"] == "mock" and ok["status"] == 200 and ok["action"] == "POST /v1/chat/completions", ok
admin = [e for e in served if e["door"] == "admin"]
refused = [e for e in admin if e["outcome"] == "refused"]
# Identical refusals within a minute are one line with their count, said
# when the window passes or the server stops.
assert sum(e.get("count", 1) for e in refused) == 2, admin
assert all(e["actor"] == {"kind": "unknown", "peer": "127.0.0.1"} for e in refused), refused
writes = [e for e in admin if e["outcome"] == "ok"]
assert len(writes) == 2, admin
assert all(e["actor"]["kind"] == "admin" and e["actor"]["peer"] == "127.0.0.1" for e in writes), writes
assert all(e["action"] == "PUT /v1/admin/permissions/{id}" for e in writes), writes
targets = sorted(t for e in writes for t in e["target"])
assert targets == ["edit_file", "permissions.edit_file", "permissions.write_file", "write_file"], targets
assert not any(e["action"].startswith("GET") for e in served), served
PY

"$APOGEE_BIN" audit list --door admin --outcome refused >"$WORK_DIR/refused.txt" 2>&1 </dev/null || fail "audit list text"
grep -q 'unknown @127.0.0.1  admin  PUT /v1/admin/permissions/{id}  write_file  refused 401 authentication_error' \
    "$WORK_DIR/refused.txt" || fail "the text does not show the refusal: $(cat "$WORK_DIR/refused.txt")"

# --- private, and never contents or a token ------------------------------------
mode() { stat -f '%Lp' "$1" 2>/dev/null || stat -c '%a' "$1"; }
[ "$(mode "$AUDIT")" = "700" ] || fail "audit/ is $(mode "$AUDIT"), not 700"
for file in "$AUDIT"/*.jsonl; do
    [ "$(mode "$file")" = "600" ] || fail "$file is $(mode "$file"), not 600"
done
for probe in "$PLANTED" "$PHONE" "$ADMIN" "$ALMOST" "$QUERY"; do
    grep -l -- "$probe" "$AUDIT"/* 2>/dev/null && fail "a planted prompt, a token or the query reached the audit"
done

echo "audit_probe: ok"
