#!/usr/bin/env bash
# capture-server-fixture.sh -- refresh the recorded server command list (GUI
# 7c) from a real `apogee` binary's own server, deliberately.
#
#   capture-server-fixture.sh <apogee-binary>
#
# Writes tests/presentation/shell/Fixtures/server-commands.json: the command
# door's classification (`GET /v1/harness/commands`, the CLI's 59d and 62g) as
# a paired device reads it -- every leaf's words and its door (`command`, `job`,
# `session`, `task`, `administer` or `refused`), with no reasons, so a reworded
# refusal never churns it. ParityTests holds the parity table's remote column
# to it: a command the app says runs on a server has a door there, and a command
# whose every leaf the server refuses is said not to run there.
#
# The binary is a required argument (never an installed one by default). It
# serves on loopback alone, in a throwaway HOME and APOGEE_HOME on the CLI's
# mock backend; this script pairs one device with the code `devices pair
# --json` mints, reads the list with that device's token, and stops the
# server. Nothing of ~/.apogee is touched, and nothing outlives the run.
set -euo pipefail

binary="${1:-}"
[[ -n "$binary" && -x "$binary" ]] || { echo "capture-server-fixture.sh: give the apogee binary to record (an executable path)" >&2; exit 1; }
binary="$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"
app_dir="$(cd "$(dirname "$0")/.." && pwd)"
fixture="${app_dir}/tests/presentation/shell/Fixtures/server-commands.json"
sandbox="$(mktemp -d "${TMPDIR:-/tmp}/apogee-server-fixture.XXXXXX")"
server_pid=""
cleanup() {
  [[ -n "$server_pid" ]] && kill "$server_pid" 2>/dev/null && wait "$server_pid" 2>/dev/null
  rm -rf "$sandbox"
}
trap cleanup EXIT
mkdir -p "$sandbox/home" "$sandbox/apogee" "$sandbox/work"
export HOME="$sandbox/home" APOGEE_HOME="$sandbox/apogee" APOGEE_NO_UPDATE_CHECK=1

printf '{"turns":[{"text":"ok"}]}\n' >"$sandbox/apogee/actor.json"
"$binary" config init </dev/null >/dev/null
"$binary" config add-backend actor --type mock --model-path "$sandbox/apogee/actor.json" </dev/null >/dev/null
"$binary" config set-default actor </dev/null >/dev/null

# The code first: it makes the server's TLS identity, which serve then presents.
offer="$("$binary" devices pair --name fixture --json </dev/null 2>/dev/null)"
port="$(python3 -I -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')"
(cd "$sandbox/work" && exec "$binary" serve --bind 127.0.0.1 --port "$port" --tls on </dev/null >"$sandbox/serve.out" 2>"$sandbox/serve.err") &
server_pid=$!

python3 -I - "$port" "$offer" "$fixture" "$sandbox/serve.err" <<'PY'
import hashlib, hmac, json, ssl, sys, time, urllib.request

port, offer, fixture, serve_err = sys.argv[1], json.loads(sys.argv[2]), sys.argv[3], sys.argv[4]
context = ssl.create_default_context()
context.check_hostname = False
context.verify_mode = ssl.CERT_NONE  # loopback, the server's own self-signed identity
base = "https://127.0.0.1:%s" % port

def ask(method, path, body=None, token=None):
    request = urllib.request.Request(base + path, method=method,
                                     data=None if body is None else json.dumps(body).encode())
    request.add_header("Content-Type", "application/json")
    if token:
        request.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(request, context=context, timeout=10) as answer:
        return json.loads(answer.read())

deadline = time.time() + 20
while True:
    try:
        ask("GET", "/health")
        break
    except Exception:
        if time.time() > deadline:
            sys.exit("the server did not answer: " + open(serve_err).read().strip())
        time.sleep(0.2)

secret = offer.get("secret") or offer.get("code")
if secret is None:
    sys.exit("devices pair --json named no secret or code: %s" % sorted(offer))
if "secret" not in offer:
    secret = secret.upper().replace("-", "").replace(" ", "").replace("O", "0").replace("I", "1").replace("L", "1")
verifier = hashlib.sha256(secret.encode()).hexdigest()
proof = hmac.new(verifier.encode(), offer["pin"].encode(), hashlib.sha256).hexdigest()
token = ask("POST", "/v1/pair", {"proof": proof, "name": "fixture", "kind": "mac"})["token"]
rows = ask("GET", "/v1/harness/commands", token=token)["data"]
kept = [{key: row[key] for key in ("words", "door", "flag") if key in row} for row in rows]
kept.sort(key=lambda row: (row["words"], row.get("flag", "")))
with open(fixture, "w") as out:
    # The server's document, its rows trimmed to what the law reads: one a line.
    out.write('{"data": [\n' + ",\n".join(json.dumps(row, sort_keys=True) for row in kept) + "\n]}\n")
print("wrote %s (%d rows)" % (fixture, len(kept)))
PY
