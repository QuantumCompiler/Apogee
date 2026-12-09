#!/usr/bin/env bash
# `apogee serve`, driven the way a remote client meets it: the real binary, a
# real socket, curl.
#
# The unit suite drives every route through the listener-free mux. What only a
# process can show is the other half of the listening-socket boundary -- that
# serve DOES hold a port (the sibling check proves `complete` does not), that
# the bind policy fails closed on the real command line, that the streamed
# body reaches a real client whole and ends with [DONE], that a session minted
# over HTTP is resumable from the terminal, that a task the CLI ran is read
# over the admin plane as the CLI prints it while no task control answers
# (27j), and that SIGTERM stops the server cleanly. POSIX only, like the
# other shell checks (CLAUDE.md -> Platforms).

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_e2e.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_e2e.sh <apogee-binary> <work-dir>}"

if ! command -v curl >/dev/null 2>&1; then
    echo "serve_e2e: curl not found; skipping"
    exit 0
fi

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR"
export APOGEE_HOME="$WORK_DIR"
# A developer's own keys stay out of the suite (the resolver reads the environment).
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY
SERVER=""
PROXIED=""
cleanup() {
    if [ -n "$SERVER" ] && kill -0 "$SERVER" 2>/dev/null; then
        kill -KILL "$SERVER" 2>/dev/null
    fi
    if [ -n "$PROXIED" ] && kill -0 "$PROXIED" 2>/dev/null; then
        kill -KILL "$PROXIED" 2>/dev/null
    fi
    if [ -n "${STORED:-}" ] && kill -0 "$STORED" 2>/dev/null; then
        kill -KILL "$STORED" 2>/dev/null
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_e2e: $*" >&2; exit 1; }

# The mode of a path as three octal digits, on either stat flavour: GNU stat
# has no -f mode format (its -f is file-system status, which prints), BSD stat
# has no -c.
mode_of() {
    if stat --version >/dev/null 2>&1; then stat -c '%a' "$1"; else stat -f '%Lp' "$1"; fi
}

"$APOGEE_BIN" config init >/dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null || fail "set-default"
# A vendor-CLI entry beside it: refused by type, whether or not it builds.
"$APOGEE_BIN" config add-backend claude-sub --type claude-cli >/dev/null || fail "add-backend claude-sub"
# Structured output's scripted entries (59h): prose then JSON, prose twice, and
# one that echoes the schema and the system prompt its request carried.
printf '%s' '{"turns":[{"text":"Let me see."},{"text":"{\"name\": \"Ada\"}"}]}' >"$WORK_DIR/so-late.json"
printf '%s' '{"turns":[{"text":"Ada, I think."},{"text":"Still Ada."}]}' >"$WORK_DIR/so-never.json"
printf '%s' '{"turns":[{"text":"{\"schema\": {{response_schema:json}}, \"system\": {{system:json}}}"}]}' \
    >"$WORK_DIR/so-echo.json"
printf '%s' '{"turns":[{"text":"Let me see."},{"text":"{\"name\": \"Ada\"}"}]}' >"$WORK_DIR/so-sdk.json"
for entry in so-late so-never so-echo so-sdk; do
    "$APOGEE_BIN" config add-backend "$entry" --type mock --model-path "$WORK_DIR/$entry.json" \
        >/dev/null || fail "add-backend $entry"
done

# The policy the two JSON reads hold to their routes (62h): one tool set, the
# rest at their defaults (write_file reads `ask`), and one allowed host.
"$APOGEE_BIN" config set-permission run_shell deny >/dev/null || fail "set-permission"
"$APOGEE_BIN" config add-allowed-host docs.python.org >/dev/null || fail "add-allowed-host"

# --- fail-closed: a non-loopback bind needs --allow-remote ------------------
if "$APOGEE_BIN" serve --bind 0.0.0.0 --port 0 >"$WORK_DIR/closed.out" 2>"$WORK_DIR/closed.err" </dev/null; then
    fail "a non-loopback bind without --allow-remote was accepted"
fi
grep -q -- "--allow-remote" "$WORK_DIR/closed.err" || fail "the refusal did not name --allow-remote: $(cat "$WORK_DIR/closed.err")"

# --- start on a free port ----------------------------------------------------
"$APOGEE_BIN" serve --port 0 --all-backends --session-ttl 5 \
    >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" </dev/null &
SERVER=$!

PORT=""
for _ in $(seq 1 100); do
    PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited before listening: $(cat "$WORK_DIR/serve.err")"
    sleep 0.1
done
[ -n "$PORT" ] || fail "serve never reported a port: $(cat "$WORK_DIR/serve.err")"
BASE="http://127.0.0.1:$PORT"

grep -q "skipping claude-sub" "$WORK_DIR/serve.err" || fail "the vendor-CLI entry was not announced as skipped"
grep -q -- "-- tools: none" "$WORK_DIR/serve.err" || fail "serve without --tools did not say it offers none: $(cat "$WORK_DIR/serve.err")"

# --- the positive half of the listening-socket boundary ---------------------
if command -v lsof >/dev/null 2>&1; then
    HIT="$(lsof -a -p "$SERVER" -i -sTCP:LISTEN -Fn 2>/dev/null)"
    [ -n "$HIT" ] || fail "serve holds no listening socket, but it answered on $PORT"
else
    echo "serve_e2e: lsof not found; the socket assertion is skipped"
fi

# --- health ------------------------------------------------------------------
curl -s "$BASE/health" | grep '"status":"ok"' >/dev/null || fail "/health did not answer ok"

# --- the request gate (57n): a forged request from a page runs nothing ------
# The sweep's probes: a cross-site text/plain POST (a page's `no-cors` fetch),
# the same after a DNS rebinding (the attacker's own name in Host), and a
# rebinding page reading the session list. Each POST asks for a new session,
# so a turn that ran would leave one behind -- and a served turn writes one
# `chat mock` line to the operational log.
served_turns() {
    cat "$WORK_DIR"/logs/apogee-*.log 2>/dev/null | grep -c 'chat mock' || true
}
TURNS_BEFORE="$(served_turns)"
SESSIONS_BEFORE="$(curl -s "$BASE/v1/sessions")"
FORGED='{"messages":[{"role":"user","content":"forged"}],"session_id":"new"}'
CODE="$(curl -s -o "$WORK_DIR/forged-host.json" -w '%{http_code}' -H "Host: attacker.example:$PORT" \
    -H 'Content-Type: application/json' -d "$FORGED" "$BASE/v1/chat/completions")"
[ "$CODE" = "403" ] || fail "a foreign Host was not refused (got $CODE): $(cat "$WORK_DIR/forged-host.json")"
grep -q '"type":"forbidden"' "$WORK_DIR/forged-host.json" || fail "the 403 was not in the error shape: $(cat "$WORK_DIR/forged-host.json")"
grep -q "Host attacker.example:$PORT" "$WORK_DIR/forged-host.json" || fail "the 403 did not name the Host it refused"
CODE="$(curl -s -o "$WORK_DIR/forged-origin.json" -w '%{http_code}' -H 'Origin: http://attacker.example' \
    -H 'Content-Type: text/plain;charset=UTF-8' -d "$FORGED" "$BASE/v1/chat/completions")"
[ "$CODE" = "403" ] || fail "a cross-site text/plain POST was not refused (got $CODE): $(cat "$WORK_DIR/forged-origin.json")"
grep -q 'Origin http://attacker.example' "$WORK_DIR/forged-origin.json" || fail "the 403 did not name the Origin it refused"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H 'Origin: http://attacker.example' \
    -H "Host: attacker.example:$PORT" -H 'Content-Type: text/plain;charset=UTF-8' -d "$FORGED" \
    "$BASE/v1/chat/completions")"
[ "$CODE" = "403" ] || fail "the rebinding POST was not refused (got $CODE)"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H "Host: attacker.example:$PORT" "$BASE/v1/sessions")"
[ "$CODE" = "403" ] || fail "a foreign Host read the session list (got $CODE)"
[ "$(curl -s "$BASE/v1/sessions")" = "$SESSIONS_BEFORE" ] || fail "a refused request left a session behind"
[ "$(served_turns)" = "$TURNS_BEFORE" ] || fail "a refused request reached the backend"
# A page served from this machine passes, at any port.
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H 'Origin: http://localhost:3000' "$BASE/health")"
[ "$CODE" = "200" ] || fail "a loopback Origin was refused (got $CODE)"

# --- a session over HTTP, continued, then resumed from the terminal ----------
curl -s -D "$WORK_DIR/headers.txt" -o "$WORK_DIR/turn1.json" \
    -H 'Content-Type: application/json' \
    -d '{"messages":[{"role":"user","content":"one"}],"session_id":"new"}' \
    "$BASE/v1/chat/completions" || fail "turn 1 failed"
grep -q '"content":"mock response"' "$WORK_DIR/turn1.json" || fail "turn 1 carried no answer: $(cat "$WORK_DIR/turn1.json")"
# The gate's "reached the backend" check above reads a line a served turn
# does write: it cannot pass by reading nothing.
[ "$(served_turns)" -gt "$TURNS_BEFORE" ] || fail "a served turn wrote no 'chat mock' line to the operational log"
SID="$(grep -i '^X-Apogee-Session-Id:' "$WORK_DIR/headers.txt" | tr -d '\r' | awk '{print $2}')"
[ -n "$SID" ] || fail "no X-Apogee-Session-Id header: $(cat "$WORK_DIR/headers.txt")"

curl -s -o "$WORK_DIR/turn2.json" -H 'Content-Type: application/json' \
    -d "{\"messages\":[{\"role\":\"user\",\"content\":\"two\"}],\"session_id\":\"$SID\"}" \
    "$BASE/v1/chat/completions" || fail "turn 2 failed"
grep -q "\"session_id\":\"$SID\"" "$WORK_DIR/turn2.json" || fail "turn 2 did not echo the session id"

curl -s "$BASE/v1/sessions/$SID" | grep '"turn_count":2' >/dev/null || fail "the session did not record two turns"

# The same conversation, continued from the terminal: a served session is a
# chat session. Three user turns end up on disk.
printf 'three\n' | "$APOGEE_BIN" chat --resume "$SID" >"$WORK_DIR/resume.out" 2>"$WORK_DIR/resume.err" \
    || fail "chat --resume failed: $(cat "$WORK_DIR/resume.err")"
grep -q "mock response" "$WORK_DIR/resume.out" || fail "the resumed chat produced no answer"
USER_TURNS="$(grep -o '"role": *"user"' "$WORK_DIR/sessions/$SID.json" | wc -l | tr -d ' ')"
[ "$USER_TURNS" = "3" ] || fail "expected 3 user turns on disk after the resume, found $USER_TURNS"

# --- streaming reaches a real client whole and ends with [DONE] ------------
curl -s -N -H 'Content-Type: application/json' \
    -d '{"messages":[{"role":"user","content":"hello"}],"stream":true,"apogee_events":true}' \
    "$BASE/v1/chat/completions" >"$WORK_DIR/stream.txt" || fail "the streamed request failed"
grep -q '"content":"mock res"' "$WORK_DIR/stream.txt" || fail "no content chunk in the stream"
grep -q '"meta":{' "$WORK_DIR/stream.txt" || fail "no meta-frame with apogee_events on"
LAST="$(grep -v '^$' "$WORK_DIR/stream.txt" | tail -1)"
[ "$LAST" = "data: [DONE]" ] || fail "the stream did not end with [DONE]: $LAST"

# --- refusals take the error shape ------------------------------------------
CODE="$(curl -s -o "$WORK_DIR/cli.json" -w '%{http_code}' -H 'Content-Type: application/json' \
    -d '{"model":"claude-sub","messages":[{"role":"user","content":"x"}]}' "$BASE/v1/chat/completions")"
[ "$CODE" = "400" ] || fail "a vendor-CLI backend was not refused (got $CODE)"
grep -q "vendor CLI" "$WORK_DIR/cli.json" || fail "the refusal did not say why: $(cat "$WORK_DIR/cli.json")"

CODE="$(curl -s -o "$WORK_DIR/404.json" -w '%{http_code}' "$BASE/nope")"
[ "$CODE" = "404" ] || fail "an unknown route was not a 404 (got $CODE)"
grep -q '"error":{' "$WORK_DIR/404.json" || fail "the 404 was not in the error shape"

# --- response_format (59h): honored, or refused out loud, never ignored ------
PERSON='{"type":"json_schema","json_schema":{"name":"person","strict":true,"schema":{"type":"object","properties":{"name":{"type":"string"}},"required":["name"]}}}'
so_post() {  # <model> <response_format> <out> [extra json fields] -> the status
    curl -s -o "$3" -w '%{http_code}' -H 'Content-Type: application/json' \
        -d "{\"model\":\"$1\",\"messages\":[{\"role\":\"user\",\"content\":\"who?\"}],\"response_format\":$2${4:-}}" \
        "$BASE/v1/chat/completions"
}
CODE="$(so_post so-late "$PERSON" "$WORK_DIR/so-late.out")"
[ "$CODE" = "200" ] || fail "a json_schema request answered $CODE: $(cat "$WORK_DIR/so-late.out")"
grep -q '"content":"{\\"name\\":\\"Ada\\"}"' "$WORK_DIR/so-late.out" \
    || fail "not the conforming JSON after one correction: $(cat "$WORK_DIR/so-late.out")"
CODE="$(so_post so-never '{"type":"json_object"}' "$WORK_DIR/so-never.out")"
[ "$CODE" = "502" ] || fail "an answer that never conformed answered $CODE: $(cat "$WORK_DIR/so-never.out")"
grep -q '"apogee_raw":"Still Ada."' "$WORK_DIR/so-never.out" || fail "the 502 carried no raw answer"
CODE="$(so_post so-never '{"type":"json_object"}' "$WORK_DIR/so-stream.out" ',"stream":true')"
[ "$CODE" = "200" ] || fail "the streamed miss answered $CODE"
grep -q 'Ada, I think' "$WORK_DIR/so-stream.out" && fail "a discarded attempt was streamed"
grep -q '"type":"backend_error"' "$WORK_DIR/so-stream.out" || fail "the streamed miss carried no error frame"
for refused in '{"type":"nonsense"}' '{"type":"json_schema","json_schema":{"name":"x","schema":{"type":7}}}'; do
    CODE="$(so_post mock "$refused" "$WORK_DIR/so-400.out")"
    [ "$CODE" = "400" ] || fail "response_format $refused answered $CODE, not 400"
done
CODE="$(curl -s -o "$WORK_DIR/so-legacy.out" -w '%{http_code}' -H 'Content-Type: application/json' \
    -d '{"prompt":"x","response_format":{"type":"json_object"}}' "$BASE/v1/completions")"
[ "$CODE" = "400" ] || fail "response_format on /v1/completions answered $CODE, not 400"
CODE="$(so_post so-echo '{"type":"json_schema","json_schema":{"name":"e","schema":{"type":"object","properties":{"schema":{"type":"string"},"system":{"type":"string"}}}}}' "$WORK_DIR/so-echo.out")"
[ "$CODE" = "200" ] || fail "the echoing request answered $CODE: $(cat "$WORK_DIR/so-echo.out")"
python3 - "$WORK_DIR/so-echo.out" <<'PY' || fail "the schema did not reach the backend: $(cat "$WORK_DIR/so-echo.out")"
import json, sys
seen = json.loads(json.load(open(sys.argv[1]))["choices"][0]["message"]["content"])
assert seen["schema"] == '{"type":"object","properties":{"schema":{"type":"string"},"system":{"type":"string"}}}', seen
assert "OUTPUT FORMAT" in seen["system"], seen
PY
# A stock OpenAI client library, unmodified: its own structured-output call.
SDK_PYTHON=""
for candidate in python3 python3.14 python3.13 python3.12 python3.11 python3.10; do
    if command -v "$candidate" >/dev/null 2>&1 && "$candidate" -c 'import openai, pydantic' 2>/dev/null; then
        SDK_PYTHON="$candidate"
        break
    fi
done
if [ -n "$SDK_PYTHON" ]; then
    "$SDK_PYTHON" "$(dirname "$0")/../py/openai_structured_client.py" "$BASE" so-sdk \
        >"$WORK_DIR/so-sdk.out" 2>&1 || fail "the openai library's structured call: $(cat "$WORK_DIR/so-sdk.out")"
else
    echo "serve_e2e: no python here has the openai and pydantic packages; the stock-client case is skipped"
fi

# --- the control plane: gated, and byte-identical to the CLI -----------------
TOKEN="$("$APOGEE_BIN" serve --print-admin-token </dev/null 2>/dev/null)"
[ -n "$TOKEN" ] || fail "--print-admin-token printed nothing"
[ "$(mode_of "$WORK_DIR/config/admin-token")" = "600" ] \
    || fail "the admin token is not 0600"

# The policy reads (62h): `config get … --output-format json` prints the very
# body the running server's route serves over the same home, plus a newline.
for pair in "permissions:/v1/admin/permissions" "tools.allowed_hosts:/v1/admin/allowed-hosts"; do
    key="${pair%%:*}"
    route="${pair#*:}"
    CODE="$(curl -s -o "$WORK_DIR/policy-route.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE$route")"
    [ "$CODE" = "200" ] || fail "GET $route failed (got $CODE): $(cat "$WORK_DIR/policy-route.json")"
    printf '\n' >>"$WORK_DIR/policy-route.json"
    "$APOGEE_BIN" config get "$key" --output-format json >"$WORK_DIR/policy-cli.json" </dev/null \
        || fail "config get $key --output-format json failed"
    cmp -s "$WORK_DIR/policy-route.json" "$WORK_DIR/policy-cli.json" \
        || fail "config get $key's JSON is not $route's body: $(cat "$WORK_DIR/policy-cli.json") vs $(cat "$WORK_DIR/policy-route.json")"
done

CODE="$(curl -s -o "$WORK_DIR/noauth.json" -w '%{http_code}' "$BASE/v1/admin/backends")"
[ "$CODE" = "401" ] || fail "an unauthenticated admin request was not a 401 (got $CODE)"
grep -q '"authentication_error"' "$WORK_DIR/noauth.json" || fail "the 401 was not in the error shape"
CODE="$(curl -s -o /dev/null -w '%{http_code}' "$BASE/v1/admin/backends?token=$TOKEN")"
[ "$CODE" = "401" ] || fail "a query-string token was accepted (got $CODE)"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H "Authorization: Bearer wrong" "$BASE/v1/admin/backends")"
[ "$CODE" = "401" ] || fail "a wrong bearer was accepted (got $CODE)"

CODE="$(curl -s -o "$WORK_DIR/admin-list.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/backends")"
[ "$CODE" = "200" ] || fail "the bearer was refused (got $CODE): $(cat "$WORK_DIR/admin-list.json")"
grep -q '"name":"mock"' "$WORK_DIR/admin-list.json" || fail "the backend list did not name mock"
grep -q 'api_key' "$WORK_DIR/admin-list.json" && ! grep -q '"api_key":' "$WORK_DIR/admin-list.json" \
    || fail "the backend view carried a key field: $(cat "$WORK_DIR/admin-list.json")"

# An HTTP add-backend the CLI then reads back -- and the file it wrote is the
# one the CLI would have written.
cp "$WORK_DIR/config/config.json" "$WORK_DIR/before.json"
CODE="$(curl -s -o "$WORK_DIR/added.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" \
    -H 'Content-Type: application/json' \
    -d '{"name":"second","type":"mock","model":"mock-2"}' "$BASE/v1/admin/backends")"
[ "$CODE" = "201" ] || fail "add-backend over HTTP failed (got $CODE): $(cat "$WORK_DIR/added.json")"
# Since 62b the write reloads the server: the new entry is applied, and
# nothing waits on a restart.
grep -q '"restart_required":false' "$WORK_DIR/added.json" || fail "a new backend reported a restart: $(cat "$WORK_DIR/added.json")"
grep -q '"field":"backends.second"' "$WORK_DIR/added.json" || fail "a new backend was not reported applied: $(cat "$WORK_DIR/added.json")"
[ "$("$APOGEE_BIN" config get backends.second.type </dev/null)" = "mock" ] || fail "the CLI does not see the backend added over HTTP"
cp "$WORK_DIR/config/config.json" "$WORK_DIR/http.json"
cp "$WORK_DIR/before.json" "$WORK_DIR/config/config.json"
"$APOGEE_BIN" config add-backend second --type mock --model mock-2 >/dev/null </dev/null || fail "CLI add-backend"
cmp -s "$WORK_DIR/config/config.json" "$WORK_DIR/http.json" || fail "the HTTP edit and the CLI edit produced different bytes"

# The lifecycle stream: a session minted over the public plane shows up on it.
curl -s -N --max-time 3 -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/events" >"$WORK_DIR/events.txt" 2>/dev/null &
EVENTS=$!
sleep 0.3
curl -s -o /dev/null -H 'Content-Type: application/json' \
    -d '{"messages":[{"role":"user","content":"ping"}],"session_id":"new"}' "$BASE/v1/chat/completions"
wait $EVENTS 2>/dev/null
grep -q '^event: session.created' "$WORK_DIR/events.txt" || fail "the events stream did not carry session.created: $(cat "$WORK_DIR/events.txt")"
grep -q '^event: agent.run.completed' "$WORK_DIR/events.txt" || fail "the events stream did not carry agent.run.completed"
grep -q "$TOKEN" "$WORK_DIR/events.txt" && fail "the token appeared in the event stream"

# --- the credential store: private, keyed by type, never echoed anywhere -----
SECRET="sk-e2e-LEAKPROBE-$$-$(date +%s)"
printf '%s\n' "$SECRET" | "$APOGEE_BIN" auth add openai --stdin >"$WORK_DIR/auth-add.txt" 2>&1 || fail "auth add openai --stdin: $(cat "$WORK_DIR/auth-add.txt")"
[ "$(mode_of "$WORK_DIR/config/credentials.json")" = "600" ] \
    || fail "the credential store is not 0600"
"$APOGEE_BIN" auth list </dev/null >"$WORK_DIR/auth-list.txt" 2>&1 || fail "auth list: $(cat "$WORK_DIR/auth-list.txt")"
grep -q 'openai' "$WORK_DIR/auth-list.txt" || fail "auth list did not show the openai slot: $(cat "$WORK_DIR/auth-list.txt")"
# A keyless cloud entry now resolves from the store, and the doctor says so.
"$APOGEE_BIN" config add-backend gpt --type openai --model gpt-e2e >/dev/null </dev/null || fail "add-backend gpt"
# (The throwaway home has no models/ or cache/ and umask-mode directories, so
# the doctor fails rows this test is not about; its exit status is not asserted.)
"$APOGEE_BIN" check </dev/null >"$WORK_DIR/check.txt" 2>&1 || true
grep -q 'from the credential store' "$WORK_DIR/check.txt" || fail "check did not attribute the key to the store: $(cat "$WORK_DIR/check.txt")"
# The same over HTTP: metadata only, a PUT from loopback, a DELETE.
CODE="$(curl -s -o "$WORK_DIR/auth-get.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/auth")"
[ "$CODE" = "200" ] || fail "GET /v1/admin/auth failed (got $CODE): $(cat "$WORK_DIR/auth-get.json")"
grep -q '"provider":"openai"' "$WORK_DIR/auth-get.json" || fail "the credential listing did not name the openai slot: $(cat "$WORK_DIR/auth-get.json")"
grep -q '"stored_at"' "$WORK_DIR/auth-get.json" || fail "the credential listing carried no stored_at"
# The CLI's read is that body, byte for byte (37g), and carries no key either.
"$APOGEE_BIN" auth list --output-format json </dev/null >"$WORK_DIR/auth-list.json" 2>/dev/null \
    || fail "auth list --output-format json failed"
python3 -c 'import json,sys
assert json.load(open(sys.argv[1])) == json.load(open(sys.argv[2]))' "$WORK_DIR/auth-list.json" "$WORK_DIR/auth-get.json" \
    || fail "auth list --output-format json is not the control plane body: $(cat "$WORK_DIR/auth-list.json")"
grep -q "$SECRET" "$WORK_DIR/auth-list.json" && fail "the key appeared in auth list's document"
CODE="$(curl -s -o /dev/null -w '%{http_code}' "$BASE/v1/admin/auth")"
[ "$CODE" = "401" ] || fail "an unauthenticated credential listing was not a 401 (got $CODE)"
CODE="$(curl -s -o "$WORK_DIR/auth-put.json" -w '%{http_code}' -X PUT -H "Authorization: Bearer $TOKEN" \
    -H 'Content-Type: application/json' -d "{\"key\":\"$SECRET-anthropic\"}" "$BASE/v1/admin/auth/anthropic")"
[ "$CODE" = "200" ] || fail "PUT /v1/admin/auth/anthropic from loopback failed (got $CODE): $(cat "$WORK_DIR/auth-put.json")"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -X PUT -H "Authorization: Bearer $TOKEN" \
    -H 'Content-Type: application/json' -d '{"key":"x"}' "$BASE/v1/admin/auth/claude-cli")"
[ "$CODE" = "400" ] || fail "a vendor-CLI credential slot was accepted (got $CODE)"
CODE="$(curl -s -o "$WORK_DIR/auth-del.json" -w '%{http_code}' -X DELETE -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/auth/anthropic")"
[ "$CODE" = "200" ] || fail "DELETE /v1/admin/auth/anthropic failed (got $CODE): $(cat "$WORK_DIR/auth-del.json")"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/auth/anthropic")"
[ "$CODE" = "404" ] || fail "clearing an empty slot was not a 404 (got $CODE)"
# The secret is in exactly one file. Nothing else that was written mentions it.
grep -q "$SECRET" "$WORK_DIR/config/credentials.json" || fail "the store does not hold the key"
for f in "$WORK_DIR"/*.txt "$WORK_DIR"/*.json "$WORK_DIR"/serve.err "$WORK_DIR"/config/config.json "$WORK_DIR"/config/admin-token; do
    case "$f" in */credentials.json) continue ;; esac
    [ -f "$f" ] || continue
    grep -q "LEAKPROBE" "$f" && fail "the secret leaked into $f"
done
if [ -d "$WORK_DIR/logs" ]; then
    grep -rq "LEAKPROBE" "$WORK_DIR/logs" && fail "the secret leaked into the operational log"
fi
"$APOGEE_BIN" auth clear openai </dev/null >/dev/null || fail "auth clear openai"
# A vendor CLI has no slot -- refused with the principle -- and a key is never
# taken on the command line.
if printf 'x\n' | "$APOGEE_BIN" auth add claude-cli --stdin >"$WORK_DIR/auth-cli.txt" 2>&1; then
    fail "auth add accepted a vendor-CLI type"
fi
grep -qi 'vendor CLI' "$WORK_DIR/auth-cli.txt" || fail "the vendor-CLI refusal did not name the principle: $(cat "$WORK_DIR/auth-cli.txt")"
if "$APOGEE_BIN" auth add openai sk-on-the-command-line </dev/null >/dev/null 2>&1; then
    fail "auth add accepted a key as a command-line argument"
fi
grep -q "LEAKPROBE" "$WORK_DIR/config/credentials.json" && fail "auth clear left the key in the store"

# --- the task reads (27j): served as the CLI prints them; control has no route ---
mkdir -p "$WORK_DIR/project"
( cd "$WORK_DIR/project" && "$APOGEE_BIN" task run "Say hello" -m mock --rounds 1 \
    </dev/null >"$WORK_DIR/task-run.txt" 2>&1 )
"$APOGEE_BIN" task list --output-format json </dev/null >"$WORK_DIR/task-list-cli.json" 2>/dev/null \
    || fail "task list --output-format json"
CODE="$(curl -s -o "$WORK_DIR/task-list.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/tasks")"
[ "$CODE" = "200" ] || fail "GET /v1/admin/tasks failed (got $CODE): $(cat "$WORK_DIR/task-list.json")"
[ "$(cat "$WORK_DIR/task-list.json")" = "$(cat "$WORK_DIR/task-list-cli.json")" ] \
    || fail "the served task list is not the CLI's document: $(cat "$WORK_DIR/task-list.json")"
TASK_ID="$(grep -o '"id":"task-[0-9-]*"' "$WORK_DIR/task-list.json" | head -n 1 | cut -d'"' -f4)"
[ -n "$TASK_ID" ] || fail "no task listed after task run: $(cat "$WORK_DIR/task-run.txt")"
"$APOGEE_BIN" task status "$TASK_ID" --output-format json </dev/null >"$WORK_DIR/task-cli.json" 2>/dev/null \
    || fail "task status --output-format json"
CODE="$(curl -s -o "$WORK_DIR/task.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/admin/tasks/$TASK_ID")"
[ "$CODE" = "200" ] || fail "GET /v1/admin/tasks/$TASK_ID failed (got $CODE)"
[ "$(cat "$WORK_DIR/task.json")" = "$(cat "$WORK_DIR/task-cli.json")" ] \
    || fail "the served task is not the CLI's document: $(cat "$WORK_DIR/task.json")"
CODE="$(curl -s -o /dev/null -w '%{http_code}' "$BASE/v1/admin/tasks/$TASK_ID")"
[ "$CODE" = "401" ] || fail "an unauthenticated task read was not 401 (got $CODE)"
for path in "/v1/admin/tasks" "/v1/admin/tasks/$TASK_ID" "/v1/admin/tasks/$TASK_ID/resume" \
    "/v1/admin/tasks/$TASK_ID/halt" "/v1/admin/tasks/$TASK_ID/cancel" "/v1/admin/tasks/run"; do
    for method in POST PUT DELETE; do
        CODE="$(curl -s -o /dev/null -w '%{http_code}' -X "$method" -H "Authorization: Bearer $TOKEN" "$BASE$path")"
        case "$CODE" in 2*) fail "task control answered over HTTP: $method $path ($CODE)" ;; esac
    done
done

# --- what --tools offers is what the startup line says (57n) ----------------
# A second server, briefly: the registry chat builds, counted and named, with
# what runs unasked -- never `fetch_url` alone.
mkdir -p "$WORK_DIR/tools-root"
( cd "$WORK_DIR/tools-root" && exec "$APOGEE_BIN" serve --tools --port 0 \
    >"$WORK_DIR/tools.out" 2>"$WORK_DIR/tools.err" </dev/null ) &
TOOLS_SERVER=$!
for _ in $(seq 1 100); do
    grep -q 'listening on' "$WORK_DIR/tools.err" 2>/dev/null && break
    kill -0 "$TOOLS_SERVER" 2>/dev/null || break
    sleep 0.1
done
kill -TERM "$TOOLS_SERVER" 2>/dev/null
wait "$TOOLS_SERVER" 2>/dev/null
TOOLS_LINE="$(grep 'apogee serve: serving' "$WORK_DIR/tools.err")"
echo "$TOOLS_LINE" | grep -Eq -- '-- tools: [0-9]+ \(files under .*tools-root' \
    || fail "the --tools startup line did not count and name the tools: $(cat "$WORK_DIR/tools.err")"
echo "$TOOLS_LINE" | grep -q 'fetch_url to listed hosts' || fail "the --tools startup line did not name fetch_url's reach: $TOOLS_LINE"
echo "$TOOLS_LINE" | grep -q -- '-- runs unasked: none' || fail "the --tools startup line did not say what runs unasked: $TOOLS_LINE"
echo "$TOOLS_LINE" | grep -q -- '-- tools: fetch_url' && fail "the --tools startup line still says fetch_url alone: $TOOLS_LINE"

# --- behind a reverse proxy (57n): --allow-remote hands it the Host ---------
# A proxy on this host forwards the client's Host (Caddy, Traefik and HAProxy
# by default; nginx with `proxy_set_header Host $host`). Under --allow-remote a
# loopback-bound server answers it, and a page on that same site, but still
# no page from another site. The loopback server above refused that Host.
"$APOGEE_BIN" serve --allow-remote --port 0 \
    >"$WORK_DIR/proxied.out" 2>"$WORK_DIR/proxied.err" </dev/null &
PROXIED=$!
PROXIED_PORT=""
for _ in $(seq 1 100); do
    PROXIED_PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/proxied.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PROXIED_PORT" ] && break
    kill -0 "$PROXIED" 2>/dev/null || fail "serve --allow-remote exited before listening: $(cat "$WORK_DIR/proxied.err")"
    sleep 0.1
done
[ -n "$PROXIED_PORT" ] || fail "serve --allow-remote never reported a port: $(cat "$WORK_DIR/proxied.err")"
PROXIED_BASE="http://127.0.0.1:$PROXIED_PORT"
CODE="$(curl -s -o "$WORK_DIR/proxied-host.json" -w '%{http_code}' -H 'Host: api.example.com' "$PROXIED_BASE/health")"
[ "$CODE" = "200" ] || fail "--allow-remote on loopback refused a proxy's Host (got $CODE): $(cat "$WORK_DIR/proxied-host.json")"
CODE="$(curl -s -o /dev/null -w '%{http_code}' -H 'Host: api.example.com' -H 'Origin: https://api.example.com' "$PROXIED_BASE/health")"
[ "$CODE" = "200" ] || fail "--allow-remote refused a page on the proxy's own site (got $CODE)"
CODE="$(curl -s -o "$WORK_DIR/proxied-origin.json" -w '%{http_code}' -H 'Host: api.example.com' -H 'Origin: http://attacker.example' "$PROXIED_BASE/health")"
[ "$CODE" = "403" ] || fail "--allow-remote answered a page on another site (got $CODE): $(cat "$WORK_DIR/proxied-origin.json")"
kill -TERM "$PROXIED" 2>/dev/null
wait "$PROXIED" 2>/dev/null
PROXIED=""

# --- many sessions at once (59c): W3's probe ----------------------------------
# Two mock backends whose script pauses 400 ms per chunk: two requests at once,
# one to each, both finish near one turn's time -- no server-wide lock -- and
# seventeen across the two take about half of seventeen turns; a mock as wide
# as --cloud-parallel, about a quarter. A lane at its bound is a 503
# server_busy in the OpenAI envelope.
if command -v python3 >/dev/null 2>&1; then
    printf '{"turns": [{"text": "sixteen chars..", "delay_ms": 400}]}' >"$WORK_DIR/slow.json"
    printf '{"parallel": 4, "turns": [{"text": "sixteen chars..", "delay_ms": 400}]}' \
        >"$WORK_DIR/wide.json"
    for name in slowa slowb; do
        "$APOGEE_BIN" config add-backend "$name" --type mock --model "$name" \
            --model-path "$WORK_DIR/slow.json" >/dev/null || fail "add-backend $name"
    done
    "$APOGEE_BIN" config add-backend wide --type mock --model wide \
        --model-path "$WORK_DIR/wide.json" >/dev/null || fail "add-backend wide"
    "$APOGEE_BIN" serve --port 0 --all-backends --cloud-parallel 4 --queue-limit 16 \
        >"$WORK_DIR/lanes.out" 2>"$WORK_DIR/lanes.err" </dev/null &
    LANES=$!
    LANES_PORT=""
    for _ in $(seq 1 100); do
        LANES_PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/lanes.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
        [ -n "$LANES_PORT" ] && break
        kill -0 "$LANES" 2>/dev/null || fail "the lanes server exited: $(cat "$WORK_DIR/lanes.err")"
        sleep 0.1
    done
    [ -n "$LANES_PORT" ] || fail "the lanes server never reported a port"
    grep -q 'lanes: a local model runs one call at a time' "$WORK_DIR/lanes.err" \
        || fail "the start notes do not name the lanes: $(cat "$WORK_DIR/lanes.err")"
    if ! python3 - "http://127.0.0.1:$LANES_PORT" <<'PY'
import json, sys, threading, time, urllib.error, urllib.request

base = sys.argv[1]

def ask(model):
    body = json.dumps({"model": model, "messages": [{"role": "user", "content": "hi"}]})
    request = urllib.request.Request(base + "/v1/chat/completions", body.encode(),
                                     {"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(request, timeout=60) as reply:
            return reply.status, json.loads(reply.read())
    except urllib.error.HTTPError as error:
        return error.code, json.loads(error.read())

def at_once(models):
    finished = []
    def one(model):
        start = time.monotonic()
        status, body = ask(model)
        finished.append((time.monotonic() - start, status, body))
    threads = [threading.Thread(target=one, args=(m,)) for m in models]
    start = time.monotonic()
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    return time.monotonic() - start, finished

single, _ = at_once(["slowa"])
both, finished = at_once(["slowa", "slowb"])
problems = []
if any(status != 200 for _, status, _ in finished):
    problems.append(f"a request failed: {finished}")
if both > 1.2 * single:
    problems.append(f"two at once on two backends took {both:.2f}s, one alone {single:.2f}s")
seventeen, finished = at_once(["slowa", "slowb"] * 8 + ["slowa"])
if seventeen > 0.65 * 17 * single:
    problems.append(f"seventeen across two took {seventeen:.2f}s (one {single:.2f}s)")
wide, finished = at_once(["wide"] * 17)
if wide > 0.4 * 17 * single:
    problems.append(f"seventeen on a 4-wide mock took {wide:.2f}s (one {single:.2f}s)")
if any(status != 200 for _, status, _ in finished):
    problems.append("a call on the wide mock failed")
print(f"lanes: one {single:.2f}s, two {both:.2f}s, seventeen {seventeen:.2f}s, wide {wide:.2f}s")
if problems:
    print("\n".join(problems), file=sys.stderr)
    sys.exit(1)
PY
    then
        kill -KILL "$LANES" 2>/dev/null
        fail "the lanes did not let backends answer side by side"
    fi
    kill -TERM "$LANES" 2>/dev/null
    wait "$LANES" 2>/dev/null
fi

# --- SIGTERM stops it cleanly ------------------------------------------------
kill -TERM "$SERVER"
for _ in $(seq 1 100); do
    kill -0 "$SERVER" 2>/dev/null || break
    sleep 0.1
done
if kill -0 "$SERVER" 2>/dev/null; then
    fail "serve did not stop within 10s of SIGTERM"
fi
wait "$SERVER"
STATUS=$?
SERVER=""
[ "$STATUS" -eq 0 ] || fail "serve exited $STATUS after SIGTERM: $(cat "$WORK_DIR/serve.err")"
grep -q "stopped" "$WORK_DIR/serve.err" || fail "serve did not announce that it stopped"

# --- how clients connect, kept in the config (62c) ---------------------------
# The stored settings are serve's defaults, every flag still wins for one run,
# and the start note names what the file supplied.
STORED=""
start_stored() {  # <name> [flags...] -> waits for its listening line
    local name="$1"
    shift
    "$APOGEE_BIN" serve "$@" >"$WORK_DIR/$name.out" 2>"$WORK_DIR/$name.err" </dev/null &
    STORED=$!
    for _ in $(seq 1 100); do
        grep -q 'listening on' "$WORK_DIR/$name.err" 2>/dev/null && return 0
        kill -0 "$STORED" 2>/dev/null || fail "serve ($name) exited before listening: $(cat "$WORK_DIR/$name.err")"
        sleep 0.1
    done
    fail "serve ($name) never listened: $(cat "$WORK_DIR/$name.err")"
}
stop_stored() {
    kill -TERM "$STORED" 2>/dev/null
    wait "$STORED" 2>/dev/null
    STORED=""
}
stored_set() {  # <key> <value>: lands, and reads back from the config
    local key="$1" value="$2" field="${1#serve.}"
    "$APOGEE_BIN" config set "$key" "$value" >/dev/null 2>"$WORK_DIR/set.err" || fail "config set $key $value: $(cat "$WORK_DIR/set.err")"
    "$APOGEE_BIN" config get serve --output-format json >"$WORK_DIR/get.json" || fail "config get serve --output-format json"
    grep -q "\"$field\":\"config\"" "$WORK_DIR/get.json" || fail "config get serve did not say $field came from the config: $(cat "$WORK_DIR/get.json")"
}
stored_set serve.port 0
stored_set serve.tools true
stored_set serve.session_ttl 5
start_stored stored
STORED_ERR="$WORK_DIR/stored.err"
grep -Eq -- '-- tools: [0-9]+ \(' "$STORED_ERR" || fail "serve did not take serve.tools from the config: $(cat "$STORED_ERR")"
grep -q 'sessions idle out after 5 min' "$STORED_ERR" || fail "serve did not take serve.session_ttl: $(cat "$STORED_ERR")"
grep -q 'from config.json: port 0, tools, session_ttl 5' "$STORED_ERR" || fail "the start note did not name the stored values: $(cat "$STORED_ERR")"
grep -Eq 'listening on http://127.0.0.1:[1-9][0-9]*' "$STORED_ERR" || fail "serve.port 0 did not pick a free loopback port"
stop_stored

STORED_CONFIG="$(find "$WORK_DIR" -maxdepth 2 -name config.json | head -n 1)"
[ -n "$STORED_CONFIG" ] || fail "no config.json under the sandbox"
cp "$STORED_CONFIG" "$WORK_DIR/stored-before.json"
start_stored flagged --session-ttl 30 --no-tools
grep -q -- '-- tools: none' "$WORK_DIR/flagged.err" || fail "--no-tools did not beat serve.tools: $(cat "$WORK_DIR/flagged.err")"
grep -q 'sessions idle out after 30 min' "$WORK_DIR/flagged.err" || fail "--session-ttl did not beat serve.session_ttl"
grep -q 'from config.json: port 0$' "$WORK_DIR/flagged.err" || fail "the start note named a value a flag replaced: $(cat "$WORK_DIR/flagged.err")"
stop_stored
cmp -s "$WORK_DIR/stored-before.json" "$STORED_CONFIG" || fail "a run with flags changed the config file"

stored_set serve.openai_door false
start_stored doorless
DOOR_PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/doorless.err" | grep -o '[0-9]*$')"
CODE="$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$DOOR_PORT/v1/models")"
[ "$CODE" = "404" ] || fail "serve.openai_door false left /v1/models answering $CODE"
CODE="$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:$DOOR_PORT/health")"
[ "$CODE" = "200" ] || fail "serve.openai_door false took /health too ($CODE)"
grep -q 'the OpenAI door is off' "$WORK_DIR/doorless.err" || fail "serve did not say the OpenAI door is off"
stop_stored
stored_set serve.openai_door true

# A stored non-loopback bind fails closed as the flag does, naming the key.
# Refused before anything binds: no non-loopback socket is ever opened here.
stored_set serve.bind 0.0.0.0
if "$APOGEE_BIN" serve >"$WORK_DIR/stored-closed.out" 2>"$WORK_DIR/stored-closed.err" </dev/null; then
    fail "a stored non-loopback bind without serve.allow_remote was accepted"
fi
grep -q 'serve.allow_remote' "$WORK_DIR/stored-closed.err" || fail "the refusal did not name serve.allow_remote: $(cat "$WORK_DIR/stored-closed.err")"
grep -q 'listening on' "$WORK_DIR/stored-closed.err" && fail "a refused bind listened"
stored_set serve.bind 127.0.0.1

echo "apogee serve end-to-end: OK"
