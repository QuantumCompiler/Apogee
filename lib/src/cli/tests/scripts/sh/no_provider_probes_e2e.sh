#!/usr/bin/env bash
# Provider probes never run on a startup path (28a), on the real binary.
#
# `cli.no_provider_probes` holds the prober's includes structurally; this is
# the same rule observed from outside: fake `claude`, `codex`, `gemini` and
# `ollama` on PATH, each logging that it ran, a `claude-cli` and a
# `gemini-cli` backend configured beside the default mock, and then the paths
# a person waits on -- complete, a piped chat, machine mode, `models list`
# and completions, `set-backend --mcp-serve`'s among them (CLI-M64: it builds
# the line's one provider, never runs it) -- run. Not one fake may have run:
# above all not the Gemini CLI's listing (M63), `gemini --version` then
# `gemini models list`, which only a roster fetch runs. A plain `providers
# scan` then runs the detector's own version probe (28a) and no listing.
#
# POSIX only.

set -uo pipefail

APOGEE_BIN="${1:?usage: no_provider_probes_e2e.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: no_provider_probes_e2e.sh <apogee-binary> <work-dir>}"

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR/bin" "$WORK_DIR/home"
export APOGEE_HOME="$WORK_DIR/apogee"
export HOME="$WORK_DIR/home"
trap 'rm -rf "$WORK_DIR"' EXIT

fail() { echo "no_provider_probes: $*" >&2; exit 1; }

LOG="$WORK_DIR/ran.log"
for tool in claude codex ollama; do
    cat >"$WORK_DIR/bin/$tool" <<SCRIPT
#!/bin/sh
echo "$tool \$*" >> "$LOG"
echo "$tool 9.9.9"
SCRIPT
    chmod +x "$WORK_DIR/bin/$tool"
done
# A Gemini CLI new enough to list its models (M63), so a listing run where
# none may would run whole.
cat >"$WORK_DIR/bin/gemini" <<SCRIPT
#!/bin/sh
echo "gemini \$*" >> "$LOG"
case "\$1" in
    --version) echo "0.71.1" ;;
    models) echo '[{"modelId": "gemini-2.5-pro", "displayName": "Gemini 2.5 Pro"}]' ;;
esac
SCRIPT
chmod +x "$WORK_DIR/bin/gemini"
export PATH="$WORK_DIR/bin:$PATH"

"$APOGEE_BIN" config init >/dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null || fail "add mock"
"$APOGEE_BIN" config add-backend claude --type claude-cli >/dev/null || fail "add claude-cli"
"$APOGEE_BIN" config add-backend gemini --type gemini-cli >/dev/null || fail "add gemini-cli"
"$APOGEE_BIN" config set-default mock >/dev/null || fail "set-default"
rm -f "$LOG"

"$APOGEE_BIN" complete "hello" </dev/null >"$WORK_DIR/out.txt" 2>&1 \
    || fail "complete failed: $(cat "$WORK_DIR/out.txt")"
printf 'hello\n' | "$APOGEE_BIN" chat >"$WORK_DIR/chat.txt" 2>&1 \
    || fail "chat failed: $(cat "$WORK_DIR/chat.txt")"
printf '%s\n' '{"type":"user","text":"hi"}' \
    | "$APOGEE_BIN" chat --output-format stream-json --input-format stream-json \
        >"$WORK_DIR/machine.jsonl" 2>"$WORK_DIR/machine-err.txt" \
    || fail "machine mode failed: $(cat "$WORK_DIR/machine-err.txt")"
"$APOGEE_BIN" complete --output-format stream-json "hi" </dev/null \
    >"$WORK_DIR/complete.jsonl" 2>&1 || fail "machine complete failed"
"$APOGEE_BIN" models list </dev/null >"$WORK_DIR/models.txt" 2>&1 \
    || fail "models list failed: $(cat "$WORK_DIR/models.txt")"
grep -q '^ *gemini:flash ' "$WORK_DIR/models.txt" \
    || fail "models list showed no Gemini alias: $(cat "$WORK_DIR/models.txt")"
"$APOGEE_BIN" __complete complete -m "" </dev/null >"$WORK_DIR/offered.txt" 2>&1 \
    || fail "completion failed: $(cat "$WORK_DIR/offered.txt")"
"$APOGEE_BIN" __complete complete -m "gemini:" </dev/null >>"$WORK_DIR/offered.txt" 2>&1 \
    || fail "completion after the colon failed: $(cat "$WORK_DIR/offered.txt")"
# `--mcp-serve`'s offer builds the one provider the line names to read its
# word on billing (CLI-M64): a vendor CLI's is built -- its binary found --
# and never run, so it offers nothing and starts nothing.
for backend in claude gemini; do
    "$APOGEE_BIN" __complete config set-backend "$backend" --mcp-serve "" </dev/null \
        >"$WORK_DIR/served.txt" 2>&1 \
        || fail "the --mcp-serve completion on $backend failed: $(cat "$WORK_DIR/served.txt")"
    [ -s "$WORK_DIR/served.txt" ] \
        && fail "--mcp-serve offered a vendor CLI's backend a call: $(cat "$WORK_DIR/served.txt")"
done

# The listing's two argv shapes, named (M63), then any run at all.
grep -q '^gemini --version' "$LOG" 2>/dev/null \
    && fail "a startup path asked the Gemini CLI its version: $(cat "$LOG")"
grep -q '^gemini models' "$LOG" 2>/dev/null \
    && fail "a startup path ran the Gemini CLI's listing: $(cat "$LOG")"
if [ -s "$LOG" ]; then
    fail "a startup path ran a provider binary: $(cat "$LOG")"
fi
[ -e "$APOGEE_HOME/cache/providers.json" ] \
    && fail "a startup path wrote the provider cache (it scanned)"

# A plain scan probes (28a) and fetches nothing: the detector's one version
# ask, and no listing -- that is `--refresh`'s or a registration's.
"$APOGEE_BIN" providers scan </dev/null >"$WORK_DIR/scan.txt" 2>&1 \
    || fail "providers scan failed: $(cat "$WORK_DIR/scan.txt")"
grep -q '^gemini models' "$LOG" && fail "a plain scan ran the Gemini CLI's listing: $(cat "$LOG")"
[ "$(grep -c '^gemini --version$' "$LOG")" = 1 ] \
    || fail "a plain scan asked the Gemini CLI its version other than once: $(cat "$LOG")"
[ -e "$APOGEE_HOME/cache/model-rosters.json" ] \
    && fail "a plain scan fetched a roster: $(cat "$APOGEE_HOME/cache/model-rosters.json")"

echo "no_provider_probes: complete, chat, machine mode, models list and completion ran no" \
    "provider binary, and a plain scan no listing - OK"
