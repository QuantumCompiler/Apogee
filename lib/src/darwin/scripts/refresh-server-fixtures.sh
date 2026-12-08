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
# and the verbs `__complete serve ""` answers. Since 10d, the Devices and
# Apps reads: `devices list`, `apps list` and `devices pending`, empty and
# with paired devices, apps, a marked device and a waiting pairing; the
# offer `devices pair` prints; and the verbs `__complete devices ""` and
# `__complete apps ""` answer. Since 10e, Activity and Audit: `serve
# activity` with no server (its refusal, `.err`) and while one runs, after a
# paired device asked it twice for an answer and a caller with no token was
# refused, both over loopback with curl; and `audit list`, every entry and
# only the devices'. The admin-mode spike's probe, kept as the regression
# fixture.
#
# The one rewrite (10d): the pairing offer's code and its QR payload's
# secret are live credentials, so each is written as the one marked
# placeholder of the same shape (PLACEHOLDER_CODE, PLACEHOLDER_SECRET below,
# as Fixtures/README.md says), and the offer's addresses -- the recording
# Mac's own -- as documentation addresses (192.0.2.x).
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

# The one marked placeholder for a minted code and a QR secret (10d): the
# shapes the CLI mints, never a live one.
PLACEHOLDER_CODE="FIXTR-PLACE"
PLACEHOLDER_SECRET="FIXTUREPLACEHOLDERSECRET00"

# One document, its sandbox paths written as a person's, a minted code and
# secret as the placeholder and an offer's addresses as documentation ones,
# pretty and sorted.
record() {
  local name="$1"
  shift
  "$binary" "$@" </dev/null 2>"$sandbox/err" | python3 -I -c '
import json, sys
sandbox, binary, path, code, secret = sys.argv[1:6]
text = sys.stdin.read()
for real, shown in ((binary, "/Users/someone/.local/bin/apogee"), (sandbox + "/apogee", "/Users/someone/.apogee"), (sandbox + "/home", "/Users/someone"), (sandbox, "/Users/someone")):
    text = text.replace(real, shown)
offer = json.loads(text)
if isinstance(offer, dict) and str(offer.get("object", "")).endswith("pairing_offer"):
    if offer.get("code"):
        text = text.replace(offer["code"], code)
    if offer.get("secret"):
        text = text.replace(offer["secret"], secret)
    for index, address in enumerate(offer.get("addresses") or []):
        text = text.replace(chr(34) + address + chr(34), chr(34) + "192.0.2.%d" % (10 + index) + chr(34))
        text = text.replace(chr(92) + chr(34) + address + chr(92) + chr(34), chr(92) + chr(34) + "192.0.2.%d" % (10 + index) + chr(92) + chr(34))
document = json.loads(text)
if isinstance(document, dict) and document.get("object") == "audit":
    for entry in document.get("entries") or []:
        actor = entry.get("actor") or {}
        if actor.get("user"):
            actor["user"] = "someone"
with open(path, "w") as file:
    json.dump(document, file, indent=2, sort_keys=True)
    file.write("\n")
' "$sandbox" "$binary" "$out/$name" "$PLACEHOLDER_CODE" "$PLACEHOLDER_SECRET"
}

printf '{"turns":[{"text":"ok"}]}\n' >"$sandbox/apogee/actor.json"
"$binary" config init </dev/null >/dev/null
"$binary" config add-backend actor --type mock --model-path "$sandbox/apogee/actor.json" </dev/null >/dev/null
"$binary" config set-default actor </dev/null >/dev/null

"$binary" __complete serve "" </dev/null | grep -v '^-' | LC_ALL=C sort >"$out/complete-serve.txt"
record serve-status-none.json serve status --output-format json
record config-get-serve-defaults.json config get serve --output-format json
record serve-service-absent.json serve service status --output-format json
# Activity with no server (10e): exit 1 and 62a's words, the sandbox's path a person's.
if "$binary" serve activity --output-format json </dev/null >/dev/null 2>"$sandbox/activity.err"; then
  echo "refresh-server-fixtures.sh: serve activity answered with no server running" >&2
  exit 1
fi
sed -e "s#${sandbox}/apogee#/Users/someone/.apogee#g" "$sandbox/activity.err" >"$out/serve-activity-none.err"

# Devices and Apps (10d): what each verb family offers, the empty lists, then
# two devices and an app paired by token on this terminal (no code minted),
# one device marked, and a pairing waiting -- its offer the one rewrite.
"$binary" __complete devices "" </dev/null | grep -v '^-' >"$out/complete-devices.txt"
"$binary" __complete apps "" </dev/null | grep -v '^-' >"$out/complete-apps.txt"
record devices-list-empty.json devices list --output-format json
record apps-list-empty.json apps list --output-format json
phone_token="$("$binary" devices pair --print-token --name "Sam's iPhone" </dev/null 2>/dev/null)"
"$binary" devices pair --print-token --name "iPad" </dev/null >/dev/null 2>&1
"$binary" apps pair --print-token --name "Shortcuts" --on "Sam's iPhone" --allow tools:read </dev/null >/dev/null 2>&1
"$binary" apps pair --print-token --name "Notes" --allow collection:notes --allow task:goal </dev/null >/dev/null 2>&1
"$binary" devices admin iPad on </dev/null >/dev/null
record devices-pair.json devices pair --name "Work Mac" --output-format json
record devices-list.json devices list --output-format json
record devices-pending.json devices pending --output-format json
record apps-list.json apps list --output-format json
# An app's pairing waits too: a new code cancels the device's waiting one.
"$binary" apps pair --name "Raycast" --allow tools:edit --output-format json </dev/null >/dev/null 2>&1
record apps-list-waiting.json apps list --output-format json
record devices-pending-ended.json devices pending --output-format json
"$binary" devices pending cancel --all </dev/null >/dev/null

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

# Activity (10e): the paired phone asks twice for an answer, a caller with no
# token is refused once -- each over loopback -- and the server is asked.
base="$(python3 -I -c 'import glob, json, sys; print(json.load(open(sorted(glob.glob(sys.argv[1] + "/apogee/config/servers/*.json"))[0]))["address"]["url"])' "$sandbox")"
for _ in 1 2; do
  curl -s -o /dev/null --max-time 20 -H 'Content-Type: application/json' -H "Authorization: Bearer ${phone_token}" \
    -d '{"model":"actor","messages":[{"role":"user","content":"hello"}]}' "$base/v1/chat/completions"
done
curl -s -o /dev/null --max-time 20 "$base/v1/admin/activity"
phone_token=""
record serve-activity.json serve activity --output-format json

# A change the file holds that the server does not serve: a restart's.
"$binary" config set serve.session_ttl 5 </dev/null >/dev/null 2>"$sandbox/set.err"
record config-get-serve-set.json config get serve --output-format json
record serve-status-drift.json serve status --output-format json

# The server dies without removing its record: what a stopped Mac reads.
kill -9 "$server_pid"
wait "$server_pid" 2>/dev/null || true
server_pid=""
record serve-status-stale.json serve status --output-format json

# Audit (10e): everything this run recorded -- the config edits at this
# terminal, the pairings, the mark, the served requests and the refusal --
# and the devices' alone, as the window's filter asks.
record audit-list.json audit list --output-format json
record audit-list-devices.json audit list --actor device --output-format json

# People (10c), after everything above is recorded, so no earlier document
# names a person: the owner alone; what `people` offers; then a metered mock
# (`household`, scripted to report 400 tokens a call) and an `openai` entry
# never called, a dummy key stored for it on standard input (never a real
# one); a Family member previewed (63h's dry run) and added, a Limited guest,
# a Family member edited, a plain Family member; the two refusals in the
# CLI's words; an access change previewed; a phone and an app paired for
# bob, then his access narrowed so the app's scope reaches beyond it; the
# household key granted to bob with a token limit.
"$binary" __complete people "" </dev/null | grep -v '^-' >"$out/complete-people.txt"
record people-list-owner.json people list --output-format json
printf '{"metered": true, "turns": [{"text": "PAID", "usage": {"prompt_tokens": 100, "completion_tokens": 300}}]}\n' >"$sandbox/apogee/household.json"
"$binary" config add-backend household --type mock --model-path "$sandbox/apogee/household.json" </dev/null >/dev/null
"$binary" config add-backend cloud --type openai --model gpt-4o </dev/null >/dev/null
printf 'not-a-real-key\n' | "$binary" auth add openai --stdin >/dev/null
record people-add-family-dry-run.json people add bob --dry-run --output-format json
record people-add-family.json people add bob --output-format json
"$binary" people add carol --preset limited --output-format json </dev/null >/dev/null
"$binary" people add dave --deny tools:outbound --output-format json </dev/null >/dev/null
"$binary" people add erin --output-format json </dev/null >/dev/null
# A refusal: its stderr, the sandbox's paths a person's.
refusal() {
  local name="$1"
  shift
  if "$binary" "$@" </dev/null >/dev/null 2>"$sandbox/refusal.err"; then
    echo "refresh-server-fixtures.sh: $* was not refused" >&2
    exit 1
  fi
  sed -e "s#${sandbox}/apogee#/Users/someone/.apogee#g" -e "s#${sandbox}#/Users/someone#g" "$sandbox/refusal.err" >"$out/$name"
}
refusal people-access-refused-metered.err people access bob --allow backend:household
refusal people-access-refused-family.err people access bob --allow command:config
refusal people-access-refused-cost.err people access bob --cloud household --limit cost:5/month
record people-access-dry-run.json people access dave --allow tools:edit --dry-run --output-format json
bob_token="$("$binary" devices pair --print-token --name "Bob's phone" --for bob </dev/null 2>/dev/null)"
"$binary" apps pair --print-token --name "Bob's Shortcuts" --on "Bob's phone" --allow tools:read </dev/null >/dev/null 2>&1
"$binary" people access bob --deny tools:read </dev/null >/dev/null
"$binary" people access bob --cloud household --limit tokens:1000/month </dev/null >/dev/null
record apps-list-beyond.json apps list --output-format json
record devices-list-people.json devices list --output-format json
record auth-list.json auth list --output-format json
record people-grants.json people grants bob --output-format json
# A tool the config allows for everyone (63d says so beside a member's grant).
"$binary" config set-permission edit_file allow </dev/null >/dev/null
record config-get-permissions.json config get permissions --output-format json
for key in owner_slots member_slots per_member queue_per_member; do
  "$binary" config get "tasks.$key" </dev/null >"$out/config-get-tasks-$key.txt"
done
# An older apogee's refusal of the word: CLI11's, recorded for a word this
# binary lacks and written for `people` (the one rewrite here).
if "$binary" peoplex list --output-format json </dev/null >/dev/null 2>"$sandbox/older.err"; then
  echo "refresh-server-fixtures.sh: an unknown word was not refused" >&2
  exit 1
fi
head -2 "$sandbox/older.err" | sed -e 's/peoplex/people/g' >"$out/people-older.err"

# Usage (63c): bob's phone calls the household backend twice over loopback
# (800 of his 1,000 tokens) and the local one once, then once more (at his
# limit), each read as the window reads it.
(cd "$sandbox/work" && exec "$binary" serve --bind 127.0.0.1 --port 0 --all-backends </dev/null >"$sandbox/serve.out" 2>"$sandbox/serve.err") &
server_pid=$!
deadline=$((SECONDS + 20))
until compgen -G "$sandbox/apogee/config/servers/*.json" >/dev/null; do
  if ((SECONDS > deadline)); then
    echo "refresh-server-fixtures.sh: the second server wrote no record: $(cat "$sandbox/serve.err")" >&2
    exit 1
  fi
  sleep 0.2
done
sleep 0.5
base="$(python3 -I -c 'import glob, json, sys; print(json.load(open(sorted(glob.glob(sys.argv[1] + "/apogee/config/servers/*.json"))[0]))["address"]["url"])' "$sandbox")"
ask() {
  curl -s -o /dev/null --max-time 20 -H 'Content-Type: application/json' -H "Authorization: Bearer ${bob_token}" \
    -d "{\"model\":\"$1\",\"messages\":[{\"role\":\"user\",\"content\":\"hello\"}]}" "$base/v1/chat/completions"
}
ask household
ask household
ask actor
record usage-bob.json usage --person bob --period month --by backend --output-format json
record usage-all.json usage --output-format json
ask household
record usage-bob-at-limit.json usage --person bob --period month --by backend --output-format json
bob_token=""
kill -9 "$server_pid"
wait "$server_pid" 2>/dev/null || true
server_pid=""
"$binary" devices pair --print-token --name "Dave's iPad" --for dave </dev/null >/dev/null 2>&1
record people-list.json people list --output-format json
"$binary" people remove dave --yes </dev/null >"$out/people-remove.txt" 2>/dev/null

[[ ! -e "$sandbox/home/Library/LaunchAgents" ]] || { echo "refresh-server-fixtures.sh: something wrote a LaunchAgent" >&2; exit 1; }
echo "wrote $(ls "$out" | wc -l | tr -d ' ') fixtures from $("$binary" version </dev/null | head -1) to ${out#"${app_dir}/"}"
