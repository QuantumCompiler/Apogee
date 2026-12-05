#!/usr/bin/env bash
# A paired app held to its scope (59f): the real binary, `serve --tls on
# --devices-only` on loopback, two mock backends, curl.
#
# The unit suite drives the gate, the narrowing and every door with no port.
# What only a process can show: that `apps pair --print-token` says the
# scope in plain words and the token once; that over the wire the app lists
# and reaches its own backend and is refused the other -- by name, and by
# `?rerank=` -- while an anonymous request is `401`; that `apps scope`
# widening it, then narrowing it, is seen at the next request; that the
# command door holds it to its families and its child to its backends; that
# `apps revoke` makes the next request `401`; and that `-v`'s log never
# carries the token. POSIX only, like the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: apps_scope.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: apps_scope.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "apps_scope: $tool not found; skipping"
        exit 0
    fi
done

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR"
export APOGEE_HOME="$WORK_DIR"
export APOGEE_NO_UPDATE_CHECK=1
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY
SERVER=""
cleanup() {
    if [ -n "$SERVER" ] && kill -0 "$SERVER" 2>/dev/null; then
        kill -KILL "$SERVER" 2>/dev/null
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "apps_scope: $*" >&2; exit 1; }

"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend mock"
"$APOGEE_BIN" config add-backend other --type mock --model mock-2 >/dev/null </dev/null || fail "add-backend other"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"

# --- pairing: the scope in plain words, the token once ------------------------
"$APOGEE_BIN" apps pair --name portfolio --on "this machine" --print-token --json \
    >"$WORK_DIR/pair.json" 2>"$WORK_DIR/pair.err" </dev/null \
    || fail "apps pair: $(cat "$WORK_DIR/pair.err")"
read -r TOKEN < <(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["token"])' "$WORK_DIR/pair.json") \
    || fail "the pairing is not JSON: $(cat "$WORK_DIR/pair.json")"
case "$TOKEN" in apa_*) ;; *) fail "the token is not an app's: $TOKEN" ;; esac
grep -q "may use backend 'mock' for completions" "$WORK_DIR/pair.json" \
    || fail "the scope was not said in plain words: $(cat "$WORK_DIR/pair.json")"
"$APOGEE_BIN" apps list >"$WORK_DIR/apps.out" 2>&1 </dev/null || fail "apps list"
grep -q "portfolio" "$WORK_DIR/apps.out" || fail "apps list does not show the app"
"$APOGEE_BIN" devices list >"$WORK_DIR/devices.out" 2>&1 </dev/null || fail "devices list"
grep -q "portfolio.*app" "$WORK_DIR/devices.out" || fail "devices list does not show the app with its kind"
grep -q "$TOKEN" "$WORK_DIR/apps.out" "$WORK_DIR/devices.out" "$WORK_DIR/config/devices.json" \
    && fail "a listing or the registry holds the token"

# --- serve, gated --------------------------------------------------------------
"$APOGEE_BIN" serve --port 0 --tls on --devices-only --all-backends -v \
    >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" </dev/null &
SERVER=$!
PORT=""
for _ in $(seq 1 100); do
    PORT="$(grep -o 'listening on https://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited before listening: $(cat "$WORK_DIR/serve.err")"
    sleep 0.1
done
[ -n "$PORT" ] || fail "serve never reported an https port: $(cat "$WORK_DIR/serve.err")"
grep -q "1 paired app" "$WORK_DIR/serve.err" || fail "the start note does not count the app"
BASE="https://127.0.0.1:$PORT"
CURL=(curl -sS -k --max-time 20)
AUTH=(-H "Authorization: Bearer $TOKEN")

chat() {  # chat <model> [query] -> status, body in $WORK_DIR/chat.json
    "${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/chat.json" -w '%{http_code}' \
        -H 'Content-Type: application/json' \
        -d "{\"model\":\"$1\",\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"tool_mode\":\"all\"}" \
        "$BASE/v1/chat/completions${2:-}"
}

STATUS="$("${CURL[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/models")"
[ "$STATUS" = "401" ] || fail "an anonymous request answered $STATUS under --devices-only"
"${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/models.json" "$BASE/v1/models" || fail "GET /v1/models"
python3 - "$WORK_DIR/models.json" <<'PY' || fail "the app's model list is not its backend alone: $(cat "$WORK_DIR/models.json")"
import json, sys
backends = sorted(m["apogee_backend"] for m in json.load(open(sys.argv[1]))["data"])
sys.exit(0 if backends == ["mock"] else 1)
PY
[ "$(chat mock)" = "200" ] || fail "a chat on mock was refused: $(cat "$WORK_DIR/chat.json")"
[ "$(chat other)" = "403" ] || fail "a chat on other was not refused: $(cat "$WORK_DIR/chat.json")"
grep -q '"scope_refused"' "$WORK_DIR/chat.json" || fail "the refusal is not scope_refused"
grep -q 'apps scope portfolio --allow backend:other' "$WORK_DIR/chat.json" \
    || fail "the refusal does not name the apps scope line: $(cat "$WORK_DIR/chat.json")"
[ "$(chat mock '?rerank=other')" = "403" ] || fail "?rerank=other was not refused"

# --- widened, then narrowed, at the next request --------------------------------
"$APOGEE_BIN" apps scope portfolio --allow backend:other --allow tools:read >/dev/null </dev/null \
    || fail "apps scope --allow"
[ "$(chat other)" = "200" ] || fail "a widened scope did not reach other: $(cat "$WORK_DIR/chat.json")"
"$APOGEE_BIN" apps scope portfolio --deny backend:other >/dev/null </dev/null || fail "apps scope --deny"
[ "$(chat other)" = "403" ] || fail "a narrowed scope still reached other"

# --- the command door: its families alone, its child its backends ---------------
STATUS="$("${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/run.json" -w '%{http_code}' \
    -H 'Content-Type: application/json' -d '{"argv":["models","list","--output-format","json"]}' \
    "$BASE/v1/harness/run")"
[ "$STATUS" = "403" ] || fail "a command outside the app's families answered $STATUS"
"$APOGEE_BIN" apps scope portfolio --allow "command:models list" >/dev/null </dev/null \
    || fail "apps scope --allow command"
STATUS="$("${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/run.json" -w '%{http_code}' \
    -H 'Content-Type: application/json' -d '{"argv":["models","list","--output-format","json"]}' \
    "$BASE/v1/harness/run")"
if grep -q "the command door at /v1/harness/run" "$WORK_DIR/serve.err"; then  # where children start
    [ "$STATUS" = "200" ] || fail "models list through the door answered $STATUS: $(cat "$WORK_DIR/run.json")"
    python3 - "$WORK_DIR/run.json" <<'PY' || fail "the door child listed beyond the app's backends: $(cat "$WORK_DIR/run.json")"
import json, sys
run = json.load(open(sys.argv[1]))
listed = json.loads(run["stdout"])
backends = sorted({row["backend"] for row in listed["data"]})
sys.exit(0 if run["exit"] == 0 and backends == ["mock"] else 1)
PY
fi

# --- revoked: 401 at the next request -------------------------------------------
"$APOGEE_BIN" apps revoke portfolio >/dev/null </dev/null || fail "apps revoke"
STATUS="$("${CURL[@]}" "${AUTH[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/models")"
[ "$STATUS" = "401" ] || fail "a revoked app answered $STATUS"

grep -q "$TOKEN" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" && fail "serve's log holds the token"
echo "apps_scope: ok"
