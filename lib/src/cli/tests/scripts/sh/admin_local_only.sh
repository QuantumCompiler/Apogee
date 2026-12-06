#!/usr/bin/env bash
# Administering is local, plus the devices you mark (62g), on the real binary:
# the admin-mode spike's probe kept as the regression fixture. A `serve --bind
# 127.0.0.1 --port 0` on the mock backend, a device paired the way a script
# pairs (`devices pair --print-token`) and an app (`apps pair --print-token`).
#
# What only a process can show: the admin token's six writes answer from
# loopback as they always did; a paired, unmarked device's `config
# set-permission run_command allow` through the command door is `403
# refused_remotely` naming the line that marks it, `config.json` untouched;
# after `apogee devices admin dev on` the same request is `200` and the config
# carries it, `devices list --json` saying `"admin": true`; after `devices
# admin dev off` the next one is `403`; an app's `models list` runs and its
# `config set` and `config get` are refused; `check` says the remote
# administering in force; and the audit holds the marks and the decisions by
# device name, with no token anywhere. Every serve started is stopped. Loopback
# only. POSIX only, like the other shell checks. Skips (77) without curl or
# python3.

set -uo pipefail

APOGEE_BIN="${1:?usage: admin_local_only.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: admin_local_only.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "admin_local_only: $tool not found; skipping"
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
    if [ -n "$SERVER" ] && kill -0 "$SERVER" 2>/dev/null; then
        kill -KILL "$SERVER" 2>/dev/null
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "admin_local_only: $*" >&2; exit 1; }
holds() {
    python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if eval(sys.argv[1]) else 1)' "$1"
}

mkdir -p "$APOGEE_HOME" "$WORK_DIR/space"
"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
CONFIG="$APOGEE_HOME/config/config.json"

# --- check before any mark: local only, with no registry at all --------------
"$APOGEE_BIN" check </dev/null >"$WORK_DIR/check0.out" 2>&1
grep -q "Remote administering.*local only" "$WORK_DIR/check0.out" \
    || fail "check does not say local only: $(grep -i 'remote' "$WORK_DIR/check0.out")"

DEVICE="$("$APOGEE_BIN" devices pair --print-token --name dev </dev/null 2>"$WORK_DIR/pair.err")" \
    || fail "devices pair: $(cat "$WORK_DIR/pair.err")"
case "$DEVICE" in apd_*) ;; *) fail "devices pair --print-token gave no token" ;; esac
"$APOGEE_BIN" apps pair --name portfolio --on "this machine" --allow command:models \
    --allow command:config --print-token --json >"$WORK_DIR/app.json" 2>"$WORK_DIR/app.err" </dev/null
if [ ! -s "$WORK_DIR/app.json" ]; then
    # `command:config` is never an app's: the pairing refuses it, named.
    grep -q "never an app's" "$WORK_DIR/app.err" || fail "apps pair: $(cat "$WORK_DIR/app.err")"
    "$APOGEE_BIN" apps pair --name portfolio --on "this machine" --allow command:models \
        --print-token --json >"$WORK_DIR/app.json" 2>"$WORK_DIR/app.err" </dev/null \
        || fail "apps pair: $(cat "$WORK_DIR/app.err")"
fi
APP="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["token"])' "$WORK_DIR/app.json")" \
    || fail "the app's pairing is not JSON"

# --- serve on loopback ------------------------------------------------------------
( cd "$WORK_DIR/space" && exec "$APOGEE_BIN" serve --bind 127.0.0.1 --port 0 -v ) \
    </dev/null >"$WORK_DIR/serve.out" 2>"$WORK_DIR/serve.err" &
SERVER=$!
PORT=""
for _ in $(seq 1 200); do
    PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited: $(cat "$WORK_DIR/serve.err")"
    sleep 0.05
done
[ -n "$PORT" ] || fail "serve never listened: $(cat "$WORK_DIR/serve.err")"
grep -q "the command door at /v1/harness/run" "$WORK_DIR/serve.err" \
    || fail "serve did not open the command door: $(cat "$WORK_DIR/serve.err")"
BASE="http://127.0.0.1:$PORT"
ADMIN="$(cat "$APOGEE_HOME/config/admin-token")"

code() { curl -s -o "$WORK_DIR/last.body" -w '%{http_code}' "$@"; }
admin() { code -X "$1" -H "Authorization: Bearer $ADMIN" -H 'Content-Type: application/json' "${@:3}" "$BASE$2"; }
door() {
    # door <bearer> <argv json>: the status, the body in last.body
    code -X POST -H "Authorization: Bearer $1" -H 'Content-Type: application/json' \
        -d "{\"argv\":$2}" "$BASE/v1/harness/run"
}

# --- the admin token's six writes, from loopback, as before -------------------
[ "$(code -X PUT -d '{"level":"allow"}' "$BASE/v1/admin/permissions/run_command")" = "401" ] \
    || fail "a tokenless admin write was not 401"
[ "$(admin PUT /v1/admin/permissions/run_command -d '{"level":"allow"}')" = "200" ] || fail "PUT permissions"
[ "$(admin PUT /v1/admin/allowed-hosts/example.com)" = "200" ] || fail "PUT allowed-hosts: $(cat "$WORK_DIR/last.body")"
[ "$(admin POST /v1/admin/backends -d '{"name":"mock2","type":"mock","model":"mock-2"}')" = "201" ] \
    || fail "POST backends: $(cat "$WORK_DIR/last.body")"
[ "$(admin POST /v1/admin/backends/default -d '{"name":"mock2"}')" = "200" ] || fail "POST backends/default"
[ "$(admin PUT /v1/admin/auth/openai -d '{"key":"sk-admin-local-only-probe"}')" = "200" ] \
    || fail "PUT auth: $(cat "$WORK_DIR/last.body")"
[ "$(admin DELETE /v1/admin/auth/openai)" = "200" ] || fail "DELETE auth"
grep -q '"run_command": "allow"' "$CONFIG" || fail "the permission write did not land"
grep -q '"example.com"' "$CONFIG" || fail "the allowed host did not land"
grep -q '"default": "mock2"' "$CONFIG" || fail "the default did not land"
# Put the permission back, so the door's write below is a change.
[ "$(admin PUT /v1/admin/permissions/run_command -d '{"level":"ask"}')" = "200" ] || fail "PUT permissions back"

# --- an unmarked device: refused, the config untouched --------------------------
cp "$CONFIG" "$WORK_DIR/config.before"
[ "$(door "$DEVICE" '["config","set-permission","run_command","allow"]')" = "403" ] \
    || fail "an unmarked device's config write was not refused: $(cat "$WORK_DIR/last.body")"
holds 'd["error"]["type"] == "refused_remotely" and "devices admin dev on" in d["error"]["message"]' \
    <"$WORK_DIR/last.body" || fail "the refusal does not name the mark: $(cat "$WORK_DIR/last.body")"
cmp -s "$CONFIG" "$WORK_DIR/config.before" || fail "a refused write touched config.json"
# A read still answers.
[ "$(door "$DEVICE" '["models","list","--output-format","json"]')" = "200" ] || fail "models list through the door"

# --- marked: it runs, and the config carries it ----------------------------------
"$APOGEE_BIN" devices admin dev on </dev/null >"$WORK_DIR/mark.out" 2>&1 || fail "devices admin dev on: $(cat "$WORK_DIR/mark.out")"
grep -q "devices admin dev off' undoes it" "$WORK_DIR/mark.out" || fail "the mark does not say how to undo it"
"$APOGEE_BIN" devices list --json </dev/null >"$WORK_DIR/list.json" 2>/dev/null || fail "devices list --json"
holds '[r["admin"] for r in d["data"] if r["name"] == "dev"] == [True]' <"$WORK_DIR/list.json" \
    || fail "devices list does not show the mark: $(cat "$WORK_DIR/list.json")"
[ "$(door "$DEVICE" '["config","set-permission","run_command","allow"]')" = "200" ] \
    || fail "a marked device's config write was refused: $(cat "$WORK_DIR/last.body")"
holds 'd["exit"] == 0' <"$WORK_DIR/last.body" || fail "the write exited non-zero: $(cat "$WORK_DIR/last.body")"
grep -q '"run_command": "allow"' "$CONFIG" || fail "the config does not carry the marked device's write"
"$APOGEE_BIN" check </dev/null >"$WORK_DIR/check1.out" 2>&1
grep -q "Remote administering.*allowed from 1 device (dev)" "$WORK_DIR/check1.out" \
    || fail "check does not name the marked device: $(grep -i 'remote' "$WORK_DIR/check1.out")"

# --- unmarked again: the next request is refused ----------------------------------
"$APOGEE_BIN" devices admin dev off </dev/null >/dev/null 2>&1 || fail "devices admin dev off"
cp "$CONFIG" "$WORK_DIR/config.before"
[ "$(door "$DEVICE" '["config","set-permission","run_command","ask"]')" = "403" ] \
    || fail "the request after the unmark was not refused"
cmp -s "$CONFIG" "$WORK_DIR/config.before" || fail "a refused write touched config.json"

# --- an app: its scope's command runs, administering never ---------------------
[ "$(door "$APP" '["models","list","--output-format","json"]')" = "200" ] \
    || fail "the app's models list was refused: $(cat "$WORK_DIR/last.body")"
[ "$(door "$APP" '["config","set","ui.markdown","false"]')" = "403" ] || fail "the app's config set was not refused"
[ "$(door "$APP" '["config","get","ui"]')" = "403" ] || fail "the app's config get was not refused"
"$APOGEE_BIN" devices admin portfolio on </dev/null >"$WORK_DIR/app-mark.out" 2>&1 \
    && fail "an app was marked"
grep -q "an app is never admin-capable" "$WORK_DIR/app-mark.out" || fail "the app's refusal does not say why"

# --- stop ------------------------------------------------------------------------
kill -TERM "$SERVER" 2>/dev/null
for _ in $(seq 1 100); do
    kill -0 "$SERVER" 2>/dev/null || break
    sleep 0.1
done
kill -0 "$SERVER" 2>/dev/null && fail "serve did not stop on TERM"
SERVER=""

# --- the audit: the marks and the decisions by name, no token ----------------------
"$APOGEE_BIN" audit list --limit 1000 --output-format json </dev/null >"$WORK_DIR/audit.json" 2>"$WORK_DIR/audit.err" \
    || fail "audit list: $(cat "$WORK_DIR/audit.err")"
python3 - "$WORK_DIR/audit.json" <<'PY' || fail "the audit does not hold the marks and decisions: $(cat "$WORK_DIR/audit.json")"
import json, sys
entries = json.load(open(sys.argv[1]))["entries"]
def any_of(test):
    return any(test(e) for e in entries)
assert any_of(lambda e: e.get("detail", {}).get("registry") == "admin on" and e.get("target") == ["dev"]), "mark on"
assert any_of(lambda e: e.get("detail", {}).get("registry") == "admin off" and e.get("target") == ["dev"]), "mark off"
door = [e for e in entries if e["door"] == "command" and e.get("target") == ["config set-permission"]]
assert any(e["outcome"] == "refused" and e["actor"].get("name") == "dev" for e in door), "the refusal"
assert any(e["outcome"] == "ok" and e["actor"].get("name") == "dev" for e in door), "the allowed request"
assert any_of(lambda e: e["door"] == "command" and e["actor"].get("name") == "portfolio" and e["outcome"] == "refused"), "the app's refusal"
PY
for secret in "$ADMIN" "$DEVICE" "$APP" "sk-admin-local-only-probe"; do
    if grep -rqF "$secret" "$APOGEE_HOME/audit" "$WORK_DIR/serve.err" "$WORK_DIR/audit.json"; then
        fail "a token or key reached the audit or the log"
    fi
done
echo "admin_local_only: ok"
