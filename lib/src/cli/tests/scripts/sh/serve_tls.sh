#!/usr/bin/env bash
# `apogee serve` over TLS, and the harness plane a paired device reaches
# (59a): the real binary, a real socket on loopback, curl.
#
# The unit suite drives the gate, the exchange and the identity with no port.
# What only a process can show: that `--tls on` speaks TLS with the
# certificate `devices pair` pinned -- `curl --pinnedpubkey` with that pin and
# no other trust gets through, a wrong pin and plain http:// do not -- that a
# device pairs by proof over the wire and reaches `/v1/harness/device` with
# its token, that a revoke shuts it out at its next request, that the
# inference plane answers a stock client the same over TLS as over plain
# HTTP, that `-v`'s request log carries no token or code, and that `chat` and
# `complete` -- standalone Apogee -- never need the registry or the identity,
# absent or unreadable. POSIX only, like the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: serve_tls.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: serve_tls.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "serve_tls: $tool not found; skipping"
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
    chmod -R u+rwx "$WORK_DIR" 2>/dev/null
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "serve_tls: $*" >&2; exit 1; }

mode_of() {
    if stat --version >/dev/null 2>&1; then stat -c '%a' "$1"; else stat -f '%Lp' "$1"; fi
}

"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
CONFIG_DIR="$WORK_DIR/config"
REGISTRY="$CONFIG_DIR/devices.json"
TLS_DIR="$CONFIG_DIR/tls"

# --- the anti-goal: standalone Apogee never needs either ---------------------
standalone() {
    "$APOGEE_BIN" complete -m mock "hello" >"$WORK_DIR/complete.out" 2>"$WORK_DIR/complete.err" </dev/null \
        || fail "complete failed $1: $(cat "$WORK_DIR/complete.err")"
    grep -q "mock response" "$WORK_DIR/complete.out" || fail "complete did not answer $1"
    printf 'hi\n' | "$APOGEE_BIN" chat -m mock >"$WORK_DIR/chat.out" 2>"$WORK_DIR/chat.err" \
        || fail "chat failed $1: $(cat "$WORK_DIR/chat.err")"
    grep -q "mock response" "$WORK_DIR/chat.out" || fail "chat did not answer $1"
}
standalone "with no registry and no TLS identity"
[ -e "$REGISTRY" ] && fail "chat or complete made the device registry"
[ -e "$TLS_DIR" ] && fail "chat or complete made the TLS identity"
"$APOGEE_BIN" check >"$WORK_DIR/check.out" 2>&1 </dev/null
grep -q "Device registry.*not generated yet" "$WORK_DIR/check.out" || fail "check did not say the registry is not generated yet"

# --- pairing begins on the server's terminal, with no server running ----------
"$APOGEE_BIN" devices pair --name phone --address 127.0.0.1 --json >"$WORK_DIR/pair.json" 2>"$WORK_DIR/pair.err" </dev/null \
    || fail "devices pair: $(cat "$WORK_DIR/pair.err")"
read -r CODE PIN < <(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d["code"], d["pin"])' "$WORK_DIR/pair.json") \
    || fail "the pairing offer is not JSON: $(cat "$WORK_DIR/pair.json")"
case "$PIN" in sha256//*) ;; *) fail "the pin is not curl's form: $PIN" ;; esac
[ "$(mode_of "$REGISTRY")" = "600" ] || fail "devices.json is $(mode_of "$REGISTRY"), not 600"
[ "$(mode_of "$TLS_DIR/identity-key.pem")" = "600" ] || fail "the TLS key is not 600"
grep -q "$CODE" "$REGISTRY" && fail "the registry holds the code itself"

# The anti-goal again, with both present and unreadable.
chmod 000 "$REGISTRY" "$TLS_DIR"
standalone "with the registry and the TLS directory unreadable"
chmod 600 "$REGISTRY"
chmod 700 "$TLS_DIR"

# --- serve over TLS on loopback ------------------------------------------------
"$APOGEE_BIN" serve --port 0 --tls on -v >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" </dev/null &
SERVER=$!
PORT=""
for _ in $(seq 1 100); do
    PORT="$(grep -o 'listening on https://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited before listening: $(cat "$WORK_DIR/serve.err")"
    sleep 0.1
done
[ -n "$PORT" ] || fail "serve never reported an https port: $(cat "$WORK_DIR/serve.err")"
grep -q "TLS pin $PIN" "$WORK_DIR/serve.err" || fail "serve did not print the pin devices pair offered"
grep -q "devices pair --port $PORT" "$WORK_DIR/serve.err" || fail "serve did not print the pairing line"
BASE="https://127.0.0.1:$PORT"
# The pin alone is the trust: -k skips the chain, --pinnedpubkey checks the key.
CURL=(curl -sS -k --pinnedpubkey "$PIN" --max-time 10)

STATUS="$("${CURL[@]}" -o "$WORK_DIR/models.json" -w '%{http_code}' "$BASE/v1/models")" || fail "the pinned request failed"
[ "$STATUS" = "200" ] || fail "GET /v1/models over TLS answered $STATUS"
if curl -sS -k --pinnedpubkey "sha256//AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=" --max-time 10 \
    -o /dev/null "$BASE/v1/models" 2>/dev/null; then
    fail "a wrong pin was accepted"
fi
if curl -sS --max-time 5 -o /dev/null "http://127.0.0.1:$PORT/v1/models" 2>/dev/null; then
    fail "plain http:// was answered on a TLS listener"
fi

# The harness plane, before pairing: 401, with or without a guess.
STATUS="$("${CURL[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/harness/device")"
[ "$STATUS" = "401" ] || fail "an unpaired GET /v1/harness/device answered $STATUS"

# --- the exchange: the code's proof, bound to the pin --------------------------
PROOF="$(python3 -c '
import hashlib, hmac, sys
code = "".join(c for c in sys.argv[1].upper() if c not in "- ")
code = code.replace("O", "0").replace("I", "1").replace("L", "1")
verifier = hashlib.sha256(code.encode()).hexdigest()
print(hmac.new(verifier.encode(), sys.argv[2].encode(), hashlib.sha256).hexdigest())
' "$CODE" "$PIN")"
"${CURL[@]}" -o "$WORK_DIR/paired.json" -H 'Content-Type: application/json' \
    -d "{\"proof\":\"$PROOF\",\"kind\":\"phone\"}" "$BASE/v1/pair" || fail "POST /v1/pair failed"
TOKEN="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["token"])' "$WORK_DIR/paired.json")" \
    || fail "the exchange gave no token: $(cat "$WORK_DIR/paired.json")"
case "$TOKEN" in apd_*) ;; *) fail "the token is not apd_: $TOKEN" ;; esac
STATUS="$("${CURL[@]}" -o "$WORK_DIR/again.json" -w '%{http_code}' -H 'Content-Type: application/json' \
    -d "{\"proof\":\"$PROOF\"}" "$BASE/v1/pair")"
[ "$STATUS" = "401" ] || fail "the same proof a second time answered $STATUS"

STATUS="$("${CURL[@]}" -o "$WORK_DIR/device.json" -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/harness/device")"
[ "$STATUS" = "200" ] || fail "the paired device's GET /v1/harness/device answered $STATUS"
grep -q '"name":"phone"' "$WORK_DIR/device.json" || fail "the device's own view is not phone's: $(cat "$WORK_DIR/device.json")"
STATUS="$("${CURL[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/harness/device?token=$TOKEN")"
[ "$STATUS" = "401" ] || fail "a query-string token answered $STATUS"

# The admin plane lists it, views only; the CLI lists it too.
ADMIN="$("$APOGEE_BIN" serve --print-admin-token </dev/null)"
"${CURL[@]}" -o "$WORK_DIR/admin-devices.json" -H "Authorization: Bearer $ADMIN" "$BASE/v1/admin/devices"
grep -q '"name":"phone"' "$WORK_DIR/admin-devices.json" || fail "GET /v1/admin/devices does not list phone"
grep -q "$TOKEN" "$WORK_DIR/admin-devices.json" && fail "the admin listing carries the token"
"$APOGEE_BIN" devices list >"$WORK_DIR/list.out" 2>&1 </dev/null || fail "devices list"
grep -q "phone" "$WORK_DIR/list.out" || fail "devices list does not show phone"

# Revoked from the terminal, the next request is refused.
"$APOGEE_BIN" devices revoke phone >/dev/null 2>&1 </dev/null || fail "devices revoke"
STATUS="$("${CURL[@]}" -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $TOKEN" "$BASE/v1/harness/device")"
[ "$STATUS" = "401" ] || fail "a revoked token answered $STATUS"

kill -TERM "$SERVER"
wait "$SERVER" 2>/dev/null
SERVER=""

# Nothing secret reached the request log or stdout.
for secret in "$TOKEN" "$CODE" "$PROOF"; do
    grep -qF "$secret" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" && fail "a secret reached serve's log"
done
grep -q "GET /v1/harness/device -> 401" "$WORK_DIR/serve.err" || fail "-v logged no request lines"

# --- the inference plane is the same over plain HTTP ---------------------------
"$APOGEE_BIN" serve --port 0 >"$WORK_DIR/plain.out" 2>"$WORK_DIR/plain.err" </dev/null &
SERVER=$!
PORT=""
for _ in $(seq 1 100); do
    PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/plain.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "plain serve exited: $(cat "$WORK_DIR/plain.err")"
    sleep 0.1
done
[ -n "$PORT" ] || fail "plain serve never reported a port"
curl -sS --max-time 10 -o "$WORK_DIR/models-plain.json" "http://127.0.0.1:$PORT/v1/models" || fail "plain GET /v1/models"
cmp -s "$WORK_DIR/models.json" "$WORK_DIR/models-plain.json" \
    || fail "GET /v1/models differs between TLS and plain HTTP"
kill -TERM "$SERVER"
wait "$SERVER" 2>/dev/null
SERVER=""

# --- --tls off on a remote bind: plain HTTP, the harness plane not mounted ----
# Refused before it binds: --devices-only needs the gate it would not mount.
if "$APOGEE_BIN" serve --bind 0.0.0.0 --allow-remote --tls off --devices-only --port 0 \
    >/dev/null 2>"$WORK_DIR/off.err" </dev/null; then
    fail "--tls off --devices-only on a remote bind was accepted"
fi
grep -q "devices-only needs the device gate" "$WORK_DIR/off.err" || fail "the refusal did not say why: $(cat "$WORK_DIR/off.err")"

# A group-readable supplied key is refused, naming chmod 600.
cp "$TLS_DIR/identity-cert.pem" "$WORK_DIR/cert.pem"
cp "$TLS_DIR/identity-key.pem" "$WORK_DIR/key.pem"
chmod 640 "$WORK_DIR/key.pem"
if "$APOGEE_BIN" serve --port 0 --tls on --tls-cert "$WORK_DIR/cert.pem" --tls-key "$WORK_DIR/key.pem" \
    >/dev/null 2>"$WORK_DIR/loose.err" </dev/null; then
    fail "a group-readable key was served"
fi
grep -q "chmod 600" "$WORK_DIR/loose.err" || fail "the refusal did not name chmod 600: $(cat "$WORK_DIR/loose.err")"

# check --fix tightens a loosened registry and key.
chmod 644 "$REGISTRY" "$TLS_DIR/identity-key.pem"
"$APOGEE_BIN" check --fix >/dev/null 2>&1 </dev/null
[ "$(mode_of "$REGISTRY")" = "600" ] || fail "check --fix left devices.json at $(mode_of "$REGISTRY")"
[ "$(mode_of "$TLS_DIR/identity-key.pem")" = "600" ] || fail "check --fix left the TLS key loose"

echo "serve_tls: ok"
