#!/usr/bin/env bash
# refresh-server-fixtures.sh -- refresh the documents the Apogee Server window
# reads (GUI 10b) from a real `apogee` binary, deliberately.
#
#   refresh-server-fixtures.sh <apogee-binary>
#
# Writes tests/business/server/Fixtures/: every read the window makes, as the
# binary prints it over the pipes -- `serve status` before any server, while
# one runs, with a change the file holds that it does not serve, and after it
# died without removing its record; `config get serve` with the defaults and
# with a key set; `serve reload`; `serve service status` with no service;
# and the verbs `__complete serve ""` answers. 10d and 10e add their reads
# here. The admin-mode spike's probe, kept as the regression fixture.
#
# The binary is a required argument (never an installed one by default). It
# runs in a throwaway HOME and APOGEE_HOME under $TMPDIR on the CLI's mock
# backend; the server it starts (`serve --bind 127.0.0.1 --port 0`) listens on
# loopback alone and is killed before the script ends. It never runs
# `launchctl`: `serve service status` reads a stub the CLI's own
# `APOGEE_LAUNCHCTL` names, inside the sandbox, which answers that no service
# is loaded; and it never runs a service verb that installs or starts
# anything. The service-installed documents stay hand-made (`-handmade`).
# The sandbox's paths are written as /Users/someone, so a refresh changes a
# fixture only when the binary does. Nothing of ~/.apogee is touched, and
# nothing outlives the run.
set -euo pipefail

binary="${1:-}"
[[ -n "$binary" && -x "$binary" ]] || { echo "refresh-server-fixtures.sh: give the apogee binary to record (an executable path)" >&2; exit 1; }
binary="$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"
app_dir="$(cd "$(dirname "$0")/.." && pwd)"
out="${app_dir}/tests/business/server/Fixtures"
sandbox="$(mktemp -d "${TMPDIR:-/tmp}/apogee-server-fixtures.XXXXXX")"
sandbox="$(cd "$sandbox" && pwd -P)"
server_pid=""
cleanup() {
  if [[ -n "$server_pid" ]]; then
    kill -9 "$server_pid" 2>/dev/null || true
    wait "$server_pid" 2>/dev/null || true
  fi
  rm -rf "$sandbox"
}
trap cleanup EXIT
mkdir -p "$sandbox/home" "$sandbox/apogee" "$sandbox/work" "$sandbox/bin" "$out"
export HOME="$sandbox/home" APOGEE_HOME="$sandbox/apogee" APOGEE_NO_UPDATE_CHECK=1

# launchd, as a stub inside the sandbox: nothing is loaded, nothing disabled.
cat >"$sandbox/bin/launchctl" <<'STUB'
#!/bin/sh
echo "$*" >>"$(dirname "$0")/launchctl.calls"
case "$1" in
  print-disabled) printf 'disabled services = {\n}\n'; exit 0 ;;
  print) echo "Could not find service in domain for port" >&2; exit 113 ;;
  *) echo "the fixture stub runs no $1" >&2; exit 1 ;;
esac
STUB
chmod +x "$sandbox/bin/launchctl"
export APOGEE_LAUNCHCTL="$sandbox/bin/launchctl"

# One document, its sandbox paths written as a person's, pretty and sorted.
record() {
  local name="$1"
  shift
  "$binary" "$@" </dev/null 2>"$sandbox/err" | python3 -I -c '
import json, sys
sandbox, binary, path = sys.argv[1], sys.argv[2], sys.argv[3]
text = sys.stdin.read()
for real, shown in ((binary, "/Users/someone/.local/bin/apogee"), (sandbox + "/apogee", "/Users/someone/.apogee"), (sandbox + "/home", "/Users/someone"), (sandbox, "/Users/someone")):
    text = text.replace(real, shown)
document = json.loads(text)
with open(path, "w") as file:
    json.dump(document, file, indent=2, sort_keys=True)
    file.write("\n")
' "$sandbox" "$binary" "$out/$name"
}

printf '{"turns":[{"text":"ok"}]}\n' >"$sandbox/apogee/actor.json"
"$binary" config init </dev/null >/dev/null
"$binary" config add-backend actor --type mock --model-path "$sandbox/apogee/actor.json" </dev/null >/dev/null
"$binary" config set-default actor </dev/null >/dev/null

"$binary" __complete serve "" </dev/null | grep -v '^-' | LC_ALL=C sort >"$out/complete-serve.txt"
record serve-status-none.json serve status --output-format json
record config-get-serve-defaults.json config get serve --output-format json
record serve-service-absent.json serve service status --output-format json

(cd "$sandbox/work" && exec "$binary" serve --bind 127.0.0.1 --port 0 </dev/null >"$sandbox/serve.out" 2>"$sandbox/serve.err") &
server_pid=$!
deadline=$((SECONDS + 20))
until compgen -G "$sandbox/apogee/config/servers/*.json" >/dev/null; do
  if ((SECONDS > deadline)); then
    echo "refresh-server-fixtures.sh: the server wrote no record: $(cat "$sandbox/serve.err")" >&2
    exit 1
  fi
  sleep 0.2
done
sleep 0.5
record serve-status-running.json serve status --output-format json
record serve-reload.json serve reload --output-format json

# A change the file holds that the server does not serve: a restart's.
"$binary" config set serve.session_ttl 5 </dev/null >/dev/null 2>"$sandbox/set.err"
record config-get-serve-set.json config get serve --output-format json
record serve-status-drift.json serve status --output-format json

# The server dies without removing its record: what a stopped Mac reads.
kill -9 "$server_pid"
wait "$server_pid" 2>/dev/null || true
server_pid=""
record serve-status-stale.json serve status --output-format json

[[ ! -e "$sandbox/home/Library/LaunchAgents" ]] || { echo "refresh-server-fixtures.sh: something wrote a LaunchAgent" >&2; exit 1; }
echo "wrote $(ls "$out" | wc -l | tr -d ' ') fixtures from $("$binary" version </dev/null | head -1) to ${out#"${app_dir}/"}"
