#!/usr/bin/env bash
# What each person may use (63c): the real binary, `serve --tls on
# --devices-only` on loopback, a free mock and a metered one (`household`,
# a mock script saying `"metered": true` and reporting 400 tokens a call).
#
# The unit suite drives the meter, the ledger and every door with no port.
# What only a process can show: that `people access` refuses a metered
# backend as plain access and a cloud grant with no limit; that a member's
# calls on the granted backend answer 200 until the period's recorded
# tokens pass the limit, then `429 allowance_exhausted` with Retry-After;
# that the free mock stays theirs and the owner is never refused; that
# `usage --output-format json`, `GET /v1/admin/usage` and the member's own
# `GET /v1/harness/usage` say the same; that the member's door refuses
# another person's usage; and that no log, ledger or registry holds a
# token. POSIX only, like the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: allowance_limits.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: allowance_limits.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "allowance_limits: $tool not found; skipping"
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

fail() { echo "allowance_limits: $*" >&2; exit 1; }

mkdir -p "$WORK_DIR/scripts"
printf '{"metered": true, "turns": [{"text": "PAID", "usage": {"prompt_tokens": 100, "completion_tokens": 300}}]}\n' \
    >"$WORK_DIR/scripts/household.json"
"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend mock"
"$APOGEE_BIN" config add-backend household --type mock \
    --model-path "$WORK_DIR/scripts/household.json" >/dev/null </dev/null || fail "add-backend household"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
"$APOGEE_BIN" people add bob >/dev/null 2>&1 </dev/null || fail "people add bob"

# --- what may not be granted ------------------------------------------------------
"$APOGEE_BIN" people access bob --allow backend:household >"$WORK_DIR/allow.out" 2>&1 </dev/null \
    && fail "a metered backend was granted as plain access"
grep -q -- "--cloud" "$WORK_DIR/allow.out" || fail "the refusal does not name --cloud: $(cat "$WORK_DIR/allow.out")"
"$APOGEE_BIN" people access bob --cloud household >"$WORK_DIR/nolimit.out" 2>&1 </dev/null \
    && fail "a cloud grant with no limit was written"
grep -q -- "--limit" "$WORK_DIR/nolimit.out" || fail "the refusal does not name --limit: $(cat "$WORK_DIR/nolimit.out")"
"$APOGEE_BIN" people access bob --cloud household --limit cost:5/month >"$WORK_DIR/cost.out" 2>&1 </dev/null \
    && fail "a cost limit was written with no price"
grep -q "no price" "$WORK_DIR/cost.out" || fail "the refusal does not say there is no price: $(cat "$WORK_DIR/cost.out")"

# --- the grant, in plain words ------------------------------------------------------
"$APOGEE_BIN" people access bob --cloud household --limit tokens:1000/day --output-format json \
    >"$WORK_DIR/grant.json" 2>"$WORK_DIR/grant.err" </dev/null || fail "the grant: $(cat "$WORK_DIR/grant.err")"
python3 - "$WORK_DIR/grant.json" <<'PY' || fail "the grant's document: $(cat "$WORK_DIR/grant.json")"
import json, sys
doc = json.load(open(sys.argv[1]))
words = doc["words"]
assert "bob may use backend 'household' up to 1,000 tokens a day" in words, words
assert "on the key that entry resolves" in words, words
assert "local models are unlimited" in words, words
assert doc["cloud"] == ["household"], doc["cloud"]
assert doc["limit"]["text"] == "tokens:1000/day", doc["limit"]
PY

# --- the anti-goal: no server, no meter -------------------------------------------
# Standalone Apogee on a metered backend is never metered, limited or
# recorded: chat, complete, execute and task run answer as ever, past any limit, and
# no usage/ folder is made.
for run in 1 2 3 4; do
    printf 'hi\n' | "$APOGEE_BIN" chat -m household >"$WORK_DIR/solo.out" 2>"$WORK_DIR/solo.err" \
        || fail "standalone chat $run: $(cat "$WORK_DIR/solo.err")"
    grep -q "PAID" "$WORK_DIR/solo.out" || fail "standalone chat $run did not answer: $(cat "$WORK_DIR/solo.out")"
done
"$APOGEE_BIN" complete -m household "hi" >"$WORK_DIR/solo.out" 2>"$WORK_DIR/solo.err" </dev/null \
    || fail "standalone complete: $(cat "$WORK_DIR/solo.err")"
grep -q "PAID" "$WORK_DIR/solo.out" || fail "standalone complete did not answer"
printf 'hi\n' | "$APOGEE_BIN" execute -m household >"$WORK_DIR/solo.out" 2>"$WORK_DIR/solo.err" \
    || fail "standalone execute: $(cat "$WORK_DIR/solo.err")"
grep -q "PAID" "$WORK_DIR/solo.out" || fail "standalone execute did not answer"
mkdir -p "$WORK_DIR/project"
( cd "$WORK_DIR/project" && "$APOGEE_BIN" task run "Say hello" -m household --rounds 1 \
    >"$WORK_DIR/solo.out" 2>"$WORK_DIR/solo.err" </dev/null ) || true
# The mock reports no checks, so the task ends unfinished: what matters is
# that it called the metered backend standalone.
grep -q "round 1" "$WORK_DIR/solo.err" || fail "standalone task run never ran: $(cat "$WORK_DIR/solo.err")"
[ -e "$WORK_DIR/usage" ] && fail "a standalone run wrote usage/"

token_of() {  # token_of <name> [--for PERSON] -> the token, printed once
    local name="$1"; shift
    "$APOGEE_BIN" devices pair --name "$name" "$@" --print-token \
        >"$WORK_DIR/pair.out" 2>"$WORK_DIR/pair.err" </dev/null \
        || fail "devices pair $name: $(cat "$WORK_DIR/pair.err")"
    tail -n 1 "$WORK_DIR/pair.out"
}
OWNER="$(token_of mac)"
BOB="$(token_of bobphone --for bob)"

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
grep -q "1 member with a cloud allowance" "$WORK_DIR/serve.err" \
    || fail "serve did not count the cloud allowance: $(cat "$WORK_DIR/serve.err")"
BASE="https://127.0.0.1:$PORT"
ADMIN="$(cat "$APOGEE_HOME/config/admin-token")"
CURL=(curl -sS -k --max-time 20)

chat() {  # chat <token> <model> -> status; body in chat.json, headers in chat.head
    "${CURL[@]}" -H "Authorization: Bearer $1" -o "$WORK_DIR/chat.json" -D "$WORK_DIR/chat.head" \
        -w '%{http_code}' -H 'Content-Type: application/json' \
        -d "{\"model\":\"$2\",\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}" \
        "$BASE/v1/chat/completions"
}

# --- the limit holds -------------------------------------------------------------
# 400 tokens a call: 0, 400 and 800 are under 1000, so three calls answer.
for call in 1 2 3; do
    [ "$(chat "$BOB" household)" = "200" ] || fail "bob's call $call on household: $(cat "$WORK_DIR/chat.json")"
done
[ "$(chat "$BOB" household)" = "429" ] || fail "bob's fourth call was not refused: $(cat "$WORK_DIR/chat.json")"
grep -q '"allowance_exhausted"' "$WORK_DIR/chat.json" || fail "the 429 is not allowance_exhausted: $(cat "$WORK_DIR/chat.json")"
grep -qi '^retry-after: [0-9]' "$WORK_DIR/chat.head" || fail "the 429 carries no Retry-After"
grep -q '"resets_on"' "$WORK_DIR/chat.json" || fail "the 429 does not say when it resets"
grep -q "mock" "$WORK_DIR/chat.json" || fail "the refusal does not name the local model still his"
[ "$(chat "$BOB" mock)" = "200" ] || fail "bob's local model was refused: $(cat "$WORK_DIR/chat.json")"
[ "$(chat "$OWNER" household)" = "200" ] || fail "the owner was refused: $(cat "$WORK_DIR/chat.json")"

# --- what was used, said alike -----------------------------------------------------
"$APOGEE_BIN" usage --person bob --period day --output-format json >"$WORK_DIR/usage.json" 2>"$WORK_DIR/usage.err" </dev/null \
    || fail "usage --person bob: $(cat "$WORK_DIR/usage.err")"
python3 - "$WORK_DIR/usage.json" <<'PY' || fail "bob's usage: $(cat "$WORK_DIR/usage.json")"
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["object"] == "usage", doc
[bob] = doc["people"]
assert bob["name"] == "bob", bob
assert bob["used"]["calls"] == 4, bob["used"]
assert bob["used"]["requests"] == 5, bob["used"]
assert bob["remaining"] == 0, bob
assert bob["over"] == 200, bob
assert bob["refusals"] == 1, bob
backends = {row["backend"]: row for row in bob["by_backend"]}
assert backends["household"]["metered"] and backends["household"]["calls"] == 3, backends
assert backends["household"]["prompt_tokens"] == 300, backends
assert backends["household"]["completion_tokens"] == 900, backends
assert backends["household"]["refusals"] == 1, backends
assert not backends["mock"]["metered"], backends
assert [row["credential"] for row in bob["by_credential"]] == ["bobphone"], bob["by_credential"]
PY
"${CURL[@]}" -H "Authorization: Bearer $ADMIN" -o "$WORK_DIR/admin.json" \
    "$BASE/v1/admin/usage?person=bob&period=day" || fail "GET /v1/admin/usage"
"${CURL[@]}" -H "Authorization: Bearer $BOB" -o "$WORK_DIR/own.json" \
    "$BASE/v1/harness/usage?period=day" || fail "GET /v1/harness/usage"
python3 - "$WORK_DIR/usage.json" "$WORK_DIR/admin.json" "$WORK_DIR/own.json" <<'PY' || fail "the documents differ"
import json, sys
cli, admin, own = (json.load(open(path)) for path in sys.argv[1:])
assert cli == admin, (cli, admin)
assert cli == own, (cli, own)
PY
[ "$("${CURL[@]}" -H "Authorization: Bearer $BOB" -o /dev/null -w '%{http_code}' \
    "$BASE/v1/harness/usage?person=owner")" = "403" ] || fail "bob read the owner's usage"

# --- no key, no token anywhere it is written ------------------------------------------
for token in "$OWNER" "$BOB" "$ADMIN"; do
    grep -rq "$token" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" "$WORK_DIR/usage" \
        "$WORK_DIR/config/people.json" && fail "a log, the ledger or people.json holds a token"
done
ls "$WORK_DIR/usage/"*.json >/dev/null 2>&1 || fail "serve wrote no usage month"
echo "allowance_limits: ok"
