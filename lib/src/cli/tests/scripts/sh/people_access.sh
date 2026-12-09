#!/usr/bin/env bash
# People on one server (63a): the real binary, `serve --tls on
# --devices-only` on loopback, two mock backends, curl.
#
# The unit suite drives the registry, the composition and every door with no
# port. What only a process can show: that a member's device, paired with
# `devices pair --for`, is held over the wire to the person's access and
# refused past it naming the `people access` line; that a change to the
# access applies at the next request with no restart; that a session belongs
# to its person (the owner's device and a member's each 404 on the other's);
# that a Limited member's session leaves no file; that a row naming a person
# the registry does not hold is 401 and `check` names it; that `people
# remove` makes the next request 401; and that serve's log never carries a
# token. POSIX only, like the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: people_access.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: people_access.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "people_access: $tool not found; skipping"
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

fail() { echo "people_access: $*" >&2; exit 1; }

"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend mock"
"$APOGEE_BIN" config add-backend other --type mock --model mock-2 >/dev/null </dev/null || fail "add-backend other"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"

# --- people, and a device each ---------------------------------------------------
"$APOGEE_BIN" people add bob >"$WORK_DIR/add.out" 2>&1 </dev/null || fail "people add bob: $(cat "$WORK_DIR/add.out")"
grep -q "Apogee never shows you bob's chats" "$WORK_DIR/add.out" || fail "people add did not say the disk sentence"
"$APOGEE_BIN" people add carol --preset limited >/dev/null 2>&1 </dev/null || fail "people add carol"
"$APOGEE_BIN" people access bob --deny backend:other >/dev/null 2>&1 </dev/null || fail "people access bob --deny"

token_of() {  # token_of <name> [--for PERSON] -> the token, printed once
    local name="$1"; shift
    "$APOGEE_BIN" devices pair --name "$name" "$@" --print-token \
        >"$WORK_DIR/pair.out" 2>"$WORK_DIR/pair.err" </dev/null \
        || fail "devices pair $name: $(cat "$WORK_DIR/pair.err")"
    tail -n 1 "$WORK_DIR/pair.out"
}
OWNER="$(token_of mac)"
BOB="$(token_of bobphone --for bob)"
CAROL="$(token_of carolphone --for carol)"
for token in "$OWNER" "$BOB" "$CAROL"; do
    case "$token" in apd_*) ;; *) fail "not a device token: $token" ;; esac
done
"$APOGEE_BIN" devices list >"$WORK_DIR/devices.out" 2>&1 </dev/null || fail "devices list"
grep -q "bobphone.*bob" "$WORK_DIR/devices.out" || fail "devices list does not show bob's device as his"
grep -q "mac.*Owner" "$WORK_DIR/devices.out" || fail "devices list does not show the owner's device"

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
BASE="https://127.0.0.1:$PORT"
CURL=(curl -sS -k --max-time 20)

chat() {  # chat <token> <model> [session] -> status, body in $WORK_DIR/chat.json
    local session=""
    [ -n "${3:-}" ] && session=",\"session_id\":\"$3\""
    "${CURL[@]}" -H "Authorization: Bearer $1" -o "$WORK_DIR/chat.json" -w '%{http_code}' \
        -H 'Content-Type: application/json' \
        -d "{\"model\":\"$2\",\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]$session}" \
        "$BASE/v1/chat/completions"
}
status() {  # status <token> <method> <path>
    "${CURL[@]}" -H "Authorization: Bearer $1" -X "$2" -o /dev/null -w '%{http_code}' "$BASE$3"
}
session_of() {
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["session_id"])' "$WORK_DIR/chat.json"
}

# --- a member held to their access, a change seen at the next request -----------
[ "$(chat "$BOB" mock)" = "200" ] || fail "bob's chat on mock was refused: $(cat "$WORK_DIR/chat.json")"
[ "$(chat "$BOB" other)" = "403" ] || fail "bob's chat on other was not refused: $(cat "$WORK_DIR/chat.json")"
grep -q 'people access bob --allow backend:other' "$WORK_DIR/chat.json" \
    || fail "the refusal does not name the people access line: $(cat "$WORK_DIR/chat.json")"
[ "$(chat "$OWNER" other)" = "200" ] || fail "the owner's device was held: $(cat "$WORK_DIR/chat.json")"
"$APOGEE_BIN" people access bob --allow backend:other >/dev/null 2>&1 </dev/null || fail "people access --allow"
[ "$(chat "$BOB" other)" = "200" ] || fail "a widened access did not reach other: $(cat "$WORK_DIR/chat.json")"

# --- sessions are their person's ------------------------------------------------
[ "$(chat "$OWNER" mock new)" = "200" ] || fail "the owner's session"
OWNER_SESSION="$(session_of)"
[ "$(status "$BOB" GET "/v1/sessions/$OWNER_SESSION")" = "404" ] || fail "bob read the owner's session"
[ "$(status "$BOB" DELETE "/v1/sessions/$OWNER_SESSION")" = "404" ] || fail "bob deleted the owner's session"
"${CURL[@]}" -H "Authorization: Bearer $BOB" "$BASE/v1/sessions" | grep -q "$OWNER_SESSION" \
    && fail "bob's session list shows the owner's session"
[ "$(chat "$BOB" mock new)" = "200" ] || fail "bob's session"
BOB_SESSION="$(session_of)"
[ "$(status "$OWNER" GET "/v1/sessions/$BOB_SESSION")" = "404" ] || fail "the owner's device read bob's session"
[ "$(status "$BOB" GET "/v1/sessions/$BOB_SESSION")" = "200" ] || fail "bob cannot read his own session"

# --- a Limited member's session leaves no file ------------------------------------
[ "$(chat "$CAROL" mock new)" = "200" ] || fail "carol's chat: $(cat "$WORK_DIR/chat.json")"
CAROL_SESSION="$(session_of)"
if grep -rlq "$CAROL_SESSION" "$WORK_DIR/sessions" 2>/dev/null; then
    fail "a Limited member's session was written"
fi
ls "$WORK_DIR/sessions" 2>/dev/null | grep -q "$CAROL_SESSION" && fail "a Limited member's session file exists"

# --- an unknown person fails closed, and check names it ---------------------------
python3 - "$WORK_DIR/config/devices.json" <<'PY' || fail "could not edit the scratch registry"
import json, sys
path = sys.argv[1]
data = json.load(open(path))
rows = data["devices"] if isinstance(data, dict) and "devices" in data else data
for row in rows:
    if row.get("name") == "carolphone":
        row["person"] = "p_0000000000000000"
json.dump(data, open(path, "w"))
PY
[ "$(status "$CAROL" GET /v1/models)" = "401" ] || fail "a row naming an unknown person was admitted"
"$APOGEE_BIN" check >"$WORK_DIR/check.out" 2>&1 </dev/null
grep -q "Unknown person.*carolphone" "$WORK_DIR/check.out" || fail "check does not name the unknown person's row: $(grep -i person "$WORK_DIR/check.out")"

# --- removed: every credential of theirs 401 at the next request --------------------
"$APOGEE_BIN" people remove bob --yes >"$WORK_DIR/remove.out" 2>&1 </dev/null || fail "people remove: $(cat "$WORK_DIR/remove.out")"
grep -q "bobphone" "$WORK_DIR/remove.out" || fail "people remove did not name what it revoked"
[ "$(status "$BOB" GET /v1/models)" = "401" ] || fail "a removed person's device was admitted"
[ "$(status "$OWNER" GET /v1/models)" = "200" ] || fail "the owner's device was refused after a removal"

for token in "$OWNER" "$BOB" "$CAROL"; do
    grep -q "$token" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" "$WORK_DIR/config/people.json" \
        && fail "a log or people.json holds a token"
done
echo "people_access: ok"
