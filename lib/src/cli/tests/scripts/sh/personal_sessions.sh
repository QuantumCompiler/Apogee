#!/usr/bin/env bash
# Sessions carry their person (63b): the real binary, `serve --tls on
# --devices-only` on loopback, a mock backend, curl.
#
# The unit suite drives the store, the folders and every listing with no
# port. What only a process can show: that a member's served chat is written
# to their own folder (people/<id>/sessions) at 0600 under a 0700 root and
# never to the owner's; that another member (list, read, continue, end) and
# the owner's device each 404 on it while its person reads it; that the owner sees it only as metadata
# (`chats list --person`), never a word of it, and their own listing never
# holds it; that a Limited member's chat leaves no file anywhere; that the
# owner's device may end a member's live session (204); and that serve's log
# never carries what the member said. POSIX only, like the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: personal_sessions.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: personal_sessions.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "personal_sessions: $tool not found; skipping"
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

fail() { echo "personal_sessions: $*" >&2; exit 1; }

mode_of() {  # mode_of <path> -> its permission bits, e.g. 600
    stat -f '%Lp' "$1" 2>/dev/null || stat -c '%a' "$1"
}

PROBE="ALICEPROBE-63b-9d2f"

"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend mock"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"

# --- people, and a device each ---------------------------------------------------
"$APOGEE_BIN" people add alice >/dev/null 2>&1 </dev/null || fail "people add alice"
"$APOGEE_BIN" people add bob >/dev/null 2>&1 </dev/null || fail "people add bob"
"$APOGEE_BIN" people add carol --preset limited >/dev/null 2>&1 </dev/null || fail "people add carol"
"$APOGEE_BIN" people list --output-format json >"$WORK_DIR/people.json.out" 2>/dev/null </dev/null \
    || fail "people list"
ALICE_ID="$(python3 - "$WORK_DIR/people.json.out" <<'PY'
import json, sys
body = json.load(open(sys.argv[1]))
rows = body.get("data", body.get("people", [])) if isinstance(body, dict) else body
for row in rows:
    if row.get("name") == "alice":
        print(row["id"])
PY
)"
case "$ALICE_ID" in p_*) ;; *) fail "no id for alice: $(cat "$WORK_DIR/people.json.out")" ;; esac

token_of() {  # token_of <name> [--for PERSON] -> the token, printed once
    local name="$1"; shift
    "$APOGEE_BIN" devices pair --name "$name" "$@" --print-token \
        >"$WORK_DIR/pair.out" 2>"$WORK_DIR/pair.err" </dev/null \
        || fail "devices pair $name: $(cat "$WORK_DIR/pair.err")"
    tail -n 1 "$WORK_DIR/pair.out"
}
OWNER="$(token_of mac)"
ALICE="$(token_of alicephone --for alice)"
BOB="$(token_of bobphone --for bob)"
CAROL="$(token_of carolphone --for carol)"
for token in "$OWNER" "$ALICE" "$BOB" "$CAROL"; do
    case "$token" in apd_*) ;; *) fail "not a device token: $token" ;; esac
done

# --- serve, gated --------------------------------------------------------------
"$APOGEE_BIN" serve --port 0 --tls on --devices-only -v \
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

chat() {  # chat <token> <text> -> status, body in $WORK_DIR/chat.json
    "${CURL[@]}" -H "Authorization: Bearer $1" -o "$WORK_DIR/chat.json" -w '%{http_code}' \
        -H 'Content-Type: application/json' \
        -d "{\"model\":\"mock\",\"messages\":[{\"role\":\"user\",\"content\":\"$2\"}],\"session_id\":\"new\"}" \
        "$BASE/v1/chat/completions"
}
status() {  # status <token> <method> <path>
    "${CURL[@]}" -H "Authorization: Bearer $1" -X "$2" -o /dev/null -w '%{http_code}' "$BASE$3"
}
cont() {  # cont <token> <session> -> status of a turn continuing it
    "${CURL[@]}" -H "Authorization: Bearer $1" -o "$WORK_DIR/cont.json" -w '%{http_code}' \
        -H 'Content-Type: application/json' \
        -d "{\"model\":\"mock\",\"messages\":[{\"role\":\"user\",\"content\":\"bob: injected\"}],\"session_id\":\"$2\"}" \
        "$BASE/v1/chat/completions"
}
session_of() {
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["session_id"])' "$WORK_DIR/chat.json"
}

# --- a member's chat is written to their own folder, privately ------------------
[ "$(chat "$ALICE" "$PROBE my diary")" = "200" ] || fail "alice's chat: $(cat "$WORK_DIR/chat.json")"
ALICE_SESSION="$(session_of)"
FILE="$WORK_DIR/people/$ALICE_ID/sessions/$ALICE_SESSION.json"
[ -f "$FILE" ] || fail "alice's session is not in her folder: $(find "$WORK_DIR" -name "$ALICE_SESSION*")"
grep -q "$PROBE" "$FILE" || fail "alice's session file does not hold her chat"
grep -q "\"person\"" "$FILE" || fail "alice's session file does not carry its person"
[ "$(mode_of "$FILE")" = "600" ] || fail "alice's session file is $(mode_of "$FILE"), not 600"
[ "$(mode_of "$WORK_DIR/people/$ALICE_ID")" = "700" ] || fail "alice's root is not 700"
[ -e "$WORK_DIR/sessions/$ALICE_SESSION.json" ] && fail "alice's session was written to the owner's folder"

# --- every other caller 404s; she reads her own -----------------------------------
[ "$(status "$ALICE" GET "/v1/sessions/$ALICE_SESSION")" = "200" ] || fail "alice cannot read her own session"
[ "$(status "$BOB" GET "/v1/sessions/$ALICE_SESSION")" = "404" ] || fail "bob read alice's session"
[ "$(status "$BOB" DELETE "/v1/sessions/$ALICE_SESSION")" = "404" ] || fail "bob ended alice's session"
BEFORE="$(cat "$FILE")"
[ "$(cont "$BOB" "$ALICE_SESSION")" = "404" ] || fail "bob continued alice's session: $(cat "$WORK_DIR/cont.json")"
[ "$(cat "$FILE")" = "$BEFORE" ] || fail "bob's refused turn changed alice's transcript"
[ "$(cont "$BOB" "20991231-000000-0000")" = "404" ] || fail "an id that does not exist is not 404 to bob"
[ "$(status "$OWNER" GET "/v1/sessions/$ALICE_SESSION")" = "404" ] || fail "the owner's device read alice's session"
"${CURL[@]}" -H "Authorization: Bearer $BOB" "$BASE/v1/sessions" | grep -q "$ALICE_SESSION" \
    && fail "bob's session list shows alice's session"
"${CURL[@]}" -H "Authorization: Bearer $OWNER" "$BASE/v1/sessions" | grep -q "$ALICE_SESSION" \
    && fail "the owner's session list shows alice's session"

# --- the owner sees it as metadata, never a word of it ------------------------------
"$APOGEE_BIN" chats list --person alice --output-format json >"$WORK_DIR/meta.out" 2>"$WORK_DIR/meta.err" </dev/null \
    || fail "chats list --person alice: $(cat "$WORK_DIR/meta.err")"
python3 - "$WORK_DIR/meta.out" "$ALICE_SESSION" "$ALICE_ID" <<'PY' || fail "chats list --person alice: $(cat "$WORK_DIR/meta.out")"
import json, sys
body = json.load(open(sys.argv[1]))
assert body["object"] == "chats.person_list", body
rows = [row for row in body["data"] if row["id"] == sys.argv[2]]
assert len(rows) == 1, body
assert rows[0]["object"] == "chat.meta" and rows[0]["person"] == sys.argv[3], rows
PY
"$APOGEE_BIN" chats list --person all >>"$WORK_DIR/meta.out" 2>>"$WORK_DIR/meta.err" </dev/null || fail "chats list --person all"
grep -q "$PROBE" "$WORK_DIR/meta.out" "$WORK_DIR/meta.err" && fail "the owner's metadata view carries what alice said"
"$APOGEE_BIN" chats list >"$WORK_DIR/own.out" 2>&1 </dev/null || fail "chats list"
grep -q "$ALICE_SESSION" "$WORK_DIR/own.out" && fail "the owner's own listing holds alice's chat"

# --- a Limited member keeps nothing -------------------------------------------------
[ "$(chat "$CAROL" "carol's words")" = "200" ] || fail "carol's chat: $(cat "$WORK_DIR/chat.json")"
CAROL_SESSION="$(session_of)"
[ -z "$(find "$WORK_DIR" -name "$CAROL_SESSION*" -print)" ] || fail "a Limited member's session was written"

# --- the owner's device may end a member's live session ----------------------------
[ "$(status "$OWNER" DELETE "/v1/sessions/$ALICE_SESSION")" = "204" ] || fail "the owner's device could not end alice's session"

# --- stopped, and nothing of hers in its log ----------------------------------------
kill -TERM "$SERVER" 2>/dev/null
for _ in $(seq 1 100); do
    kill -0 "$SERVER" 2>/dev/null || break
    sleep 0.1
done
kill -0 "$SERVER" 2>/dev/null && fail "serve did not stop"
SERVER=""
grep -q "$PROBE" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" && fail "serve's log carries what alice said"
[ -n "$(find "$WORK_DIR" -path "$WORK_DIR/people" -prune -o -type f -print0 | xargs -0 grep -l "$PROBE" 2>/dev/null)" ] \
    && fail "alice's words were found outside her folder"
echo "personal_sessions: ok"
