#!/bin/sh
# The run on the real binary with the mock trainer -- no Python at all: a
# template dataset created, `train run` writing a manifest with the status
# line seen, a GGUF and a backend name refused naming --safetensors, `train
# eval --suite` with substring items passing against the mock's echo (a
# judge-less item skipping loudly), `promote --as` registering the entry
# byte-exactly (exactly the new lines added, nothing else changed) and
# writing v1.gguf that the header reader parses, a second promote to v2
# repointing the same entry in place, `rollback` to v1 deleting nothing,
# retention pruning under retain_versions, `versions`, `status`, and
# `check` green throughout. Then the pipelines item: a two-stage pipeline
# whose second stage regresses the first's suite aborting under the
# cumulative gate and resuming to complete after the fix, a regime over two
# kits with the mock backend as the teacher, and the cycle from a queue
# directory -- skipped, passing and promoting with the anchor set, failing
# on a regression and tripping the breaker at k=1, refused while halted,
# resumed. Between them (53b), `promote --adapter`: the fuse skipped, a
# small GGUF LoRA registered on an entry's adapters over its untouched base,
# repointed in place, retained, and an mlx run's adapter refused on a
# llamacpp entry naming both formats. Then (55h), the pipeline and the cycle
# as streams and their reads as documents; last (M30), the named specs' reads,
# a pass halted while held on its lock, and a failed pass's stderr. And
# (57g) one process owning a run: a held pass's pipeline not resumable under
# it, SIGTERM unwinding a pass, two pipeline runs at once kept apart, and
# two promotions into one backend keeping both versions. Last (65c), a long
# text run followed live by a second process's `train pipeline attach`.
# Beside the regimes (61b), the apogee regime over a `datasets holdout`
# split: a flat candidate refused by the protocol gate, a tuned one promoted.
#
# POSIX only, like the other shell checks.
set -eu

APOGEE_BIN="${1:?usage: train_e2e.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: train_e2e.sh <apogee-binary> <work-dir>}"

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR/home"
export APOGEE_HOME="$WORK_DIR/home"
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY
trap 'rm -rf "$WORK_DIR"' EXIT

fail() { echo "train_e2e: $*" >&2; exit 1; }

"$APOGEE_BIN" config init >/dev/null || fail "config init"
"$APOGEE_BIN" check --fix >/dev/null 2>&1 || fail "check --fix"
CONFIG="$APOGEE_HOME/config/config.json"

# The JSONC config (28i) gains a member first, under its opening brace: $1,
# the member's text, on lines of its own with the comma after it.
config_first() {
    python3 - "$CONFIG" "$1" <<'PY' || fail "could not edit the config"
import sys
path, member = sys.argv[1:3]
text = open(path).read()
at = text.index("\n{\n") + 3
open(path, "w").write(text[:at] + member + ",\n" + text[at:])
PY
}

# Exits 0 when $2 is $1 with one run of bytes inserted and nothing else
# changed, printing the run without the whitespace around it (where an
# insertion between two indented lines begins is a matter of taste): the
# editor's byte-exact contract.
inserted() {
    python3 - "$1" "$2" <<'PY'
import sys
before, after = (open(path).read() for path in sys.argv[1:3])
prefix = 0
while prefix < len(before) and before[prefix] == after[prefix]:
    prefix += 1
if len(after) <= len(before) or not after.endswith(before[prefix:]):
    sys.exit(1)
print(after[prefix:len(after) - (len(before) - prefix)].strip())
PY
}
TRAINING="$APOGEE_HOME/training"

# A student: a SafeTensors set where the model store keeps one --
# models/<model>/safetensors/<id>/ -- with config.json and a shard.
STUDENT="$APOGEE_HOME/models/tiny/safetensors/aaaaaaaaaaaa"
mkdir -p "$STUDENT"
printf '{"architectures": ["LlamaForCausalLM"], "model_type": "llama"}\n' > "$STUDENT/config.json"
printf 'weights' > "$STUDENT/model.safetensors"
# The file a backend serves, read back through the product itself.
served() { "$APOGEE_BIN" config get "backends.$1.model_path"; }
"$APOGEE_BIN" datasets create starter >/dev/null || fail "datasets create"

# --- the run -----------------------------------------------------------------
"$APOGEE_BIN" train run tiny --dataset starter --trainer mock --iters 5 </dev/null >"$WORK_DIR/run.out" 2>"$WORK_DIR/run.err" || fail "train run: $(cat "$WORK_DIR/run.err")"
grep -q "iter 5/5" "$WORK_DIR/run.err" || fail "the status line was not seen: $(cat "$WORK_DIR/run.err")"
RUN=$(ls "$TRAINING/runs" | head -1)
[ -n "$RUN" ] || fail "no run directory"
[ -f "$TRAINING/runs/$RUN/manifest.json" ] || fail "no manifest"
grep -q '"status": "complete"' "$TRAINING/runs/$RUN/manifest.json" || fail "manifest status: $(cat "$TRAINING/runs/$RUN/manifest.json")"
grep -q '"trainer": "mock"' "$TRAINING/runs/$RUN/manifest.json" || fail "manifest trainer"
[ -f "$TRAINING/runs/$RUN/adapters/adapters.safetensors" ] || fail "no adapter"
grep -q "run $RUN complete" "$WORK_DIR/run.out" || fail "run summary: $(cat "$WORK_DIR/run.out")"

# --- a crashed driver is a failed run, never a silent success -----------------
printf '{"mock": {"error": "GPU on fire"}}\n' > "$TRAINING/datasets/broken.jsonl"
if "$APOGEE_BIN" train run tiny --dataset broken --trainer mock --iters 3 </dev/null >/dev/null 2>"$WORK_DIR/broken.err"; then
    fail "a failing driver was a successful run"
fi
grep -q "GPU on fire" "$WORK_DIR/broken.err" || fail "the failure was not named: $(cat "$WORK_DIR/broken.err")"
BROKEN=$(ls -t "$TRAINING/runs" | head -1)
grep -q '"status": "failed"' "$TRAINING/runs/$BROKEN/manifest.json" || fail "the failed run is not recorded as failed"
"$APOGEE_BIN" train status | grep -q "failed" || fail "status hides the failed run"

# --- refusals ----------------------------------------------------------------
if "$APOGEE_BIN" train run "$APOGEE_HOME/models/tiny.gguf" --dataset starter --trainer mock </dev/null >/dev/null 2>"$WORK_DIR/gguf.err"; then
    fail "a GGUF was accepted as a student"
fi
grep -q -- "--safetensors" "$WORK_DIR/gguf.err" || fail "GGUF refusal wording: $(cat "$WORK_DIR/gguf.err")"
"$APOGEE_BIN" config add-backend local --type llamacpp --model-path /nowhere.gguf >/dev/null || fail "add-backend local"
if "$APOGEE_BIN" train run local --dataset starter --trainer mock </dev/null >/dev/null 2>"$WORK_DIR/backend.err"; then
    fail "a backend name was accepted as a student"
fi
grep -q -- "--safetensors" "$WORK_DIR/backend.err" || fail "backend refusal wording: $(cat "$WORK_DIR/backend.err")"
"$APOGEE_BIN" config delete-backend local >/dev/null || fail "delete-backend local"
if "$APOGEE_BIN" train promote "$RUN" --as tuned </dev/null >/dev/null 2>"$WORK_DIR/gate.err"; then
    fail "promote ran without an eval"
fi
grep -q "no eval results" "$WORK_DIR/gate.err" || fail "gate wording: $(cat "$WORK_DIR/gate.err")"
[ ! -d "$TRAINING/versions" ] || fail "a refused promote wrote a version"

# --- eval --------------------------------------------------------------------
printf '{"prompt": "say hello", "expected": "hello"}\n{"prompt": "count to three"}\n' > "$WORK_DIR/suite.jsonl"
"$APOGEE_BIN" train eval "$RUN" --suite "$WORK_DIR/suite.jsonl" </dev/null >"$WORK_DIR/eval.out" 2>&1 || fail "train eval: $(cat "$WORK_DIR/eval.out")"
grep -q "eval PASSED -- 100% (2/2)" "$WORK_DIR/eval.out" || fail "eval summary: $(cat "$WORK_DIR/eval.out")"
grep -q "1 item(s) with no .expected. skipped" "$WORK_DIR/eval.out" || fail "the skip was silent: $(cat "$WORK_DIR/eval.out")"
grep -q '"check_type": "contains"' "$TRAINING/runs/$RUN/manifest.json" || fail "eval not recorded"
"$APOGEE_BIN" train eval "$RUN" --suite "$WORK_DIR/suite.jsonl" </dev/null | grep -q "already ran" || fail "a second eval re-ran"
# A kit's inline suite by name resolves too.
"$APOGEE_BIN" train eval "$RUN" --suite reasoning --force </dev/null >"$WORK_DIR/kit.out" 2>&1 || fail "eval by kit: $(cat "$WORK_DIR/kit.out")"
grep -q "suite kit:reasoning" "$WORK_DIR/kit.out" || fail "kit suite label: $(cat "$WORK_DIR/kit.out")"
"$APOGEE_BIN" train eval "$RUN" --suite "$WORK_DIR/suite.jsonl" --force </dev/null >/dev/null 2>&1 || fail "eval --force"

# --- promote: byte-exact registration ------------------------------------------
cp "$CONFIG" "$WORK_DIR/before.json"
"$APOGEE_BIN" train promote "$RUN" --as tuned </dev/null >"$WORK_DIR/promote.out" 2>&1 || fail "train promote: $(cat "$WORK_DIR/promote.out")"
V1=$(served tuned)
[ -f "$V1" ] || fail "no v1 GGUF at '$V1'"
# In the model store, beside the model it was trained from, under its own id.
case "$V1" in
    "$APOGEE_HOME/models/tiny/gguf/"*/tuned-v1.gguf) ;;
    *) fail "v1 is not in the model store: $V1" ;;
esac
[ -f "${V1%.gguf}.json" ] || fail "the promoted GGUF has no record beside it"
[ -f "$TRAINING/versions/tuned.json" ] || fail "no ledger"
grep -q "promoted to new backend tuned -> v1" "$WORK_DIR/promote.out" || fail "promote summary: $(cat "$WORK_DIR/promote.out")"
[ ! -d "$TRAINING/runs/$RUN/fused" ] || fail "the fused checkpoint was kept without --keep-fused"
# Byte-exact: the previous bytes plus exactly the entry, at the end of the
# backends section, and not one byte removed.
inserted "$WORK_DIR/before.json" "$CONFIG" > "$WORK_DIR/added.txt" || fail "promote changed more than it added: $(diff "$WORK_DIR/before.json" "$CONFIG")"
printf '"tuned": {\n      "type": "llamacpp",\n      "model_path": "%s"\n    }\n' "$V1" > "$WORK_DIR/expected-added.txt"
cmp "$WORK_DIR/expected-added.txt" "$WORK_DIR/added.txt" || fail "the config is not the previous bytes plus the entry: $(cat "$WORK_DIR/added.txt")"
[ "$("$APOGEE_BIN" config get backends.tuned.model_path)" = "$V1" ] || fail "config get model_path"
"$APOGEE_BIN" models info tuned >/dev/null 2>&1 || fail "the promoted GGUF does not inspect"

# --- a second promote repoints the same entry in place ---------------------------
"$APOGEE_BIN" train run tiny --dataset starter --trainer mock --iters 3 </dev/null >/dev/null 2>&1 || fail "second run"
RUN2=$(ls -t "$TRAINING/runs" | head -1)
[ "$RUN2" != "$RUN" ] || fail "second run id collides"
"$APOGEE_BIN" train eval "$RUN2" --suite "$WORK_DIR/suite.jsonl" </dev/null >/dev/null 2>&1 || fail "second eval"
cp "$CONFIG" "$WORK_DIR/before2.json"
"$APOGEE_BIN" train promote "$RUN2" --as tuned </dev/null >"$WORK_DIR/promote2.out" 2>&1 || fail "second promote: $(cat "$WORK_DIR/promote2.out")"
V2=$(served tuned)
[ -f "$V2" ] || fail "no v2 GGUF at '$V2'"
[ "$V2" != "$V1" ] || fail "a second run's weights landed on the first's file"
grep -q "updated backend tuned -> v2" "$WORK_DIR/promote2.out" || fail "second promote summary: $(cat "$WORK_DIR/promote2.out")"
sed "s|$V1|$V2|" "$WORK_DIR/before2.json" > "$WORK_DIR/expected2.json"
cmp "$WORK_DIR/expected2.json" "$CONFIG" || fail "the repoint changed more than the path: $(diff "$WORK_DIR/expected2.json" "$CONFIG")"
"$APOGEE_BIN" train versions tuned >"$WORK_DIR/versions.out" || fail "train versions"
grep -q "v2 .*<- active" "$WORK_DIR/versions.out" || fail "v2 not active: $(cat "$WORK_DIR/versions.out")"
grep -q "^  v1 " "$WORK_DIR/versions.out" || fail "v1 not listed"

# --- rollback deletes nothing ---------------------------------------------------
"$APOGEE_BIN" train rollback tuned >"$WORK_DIR/rollback.out" || fail "rollback: $(cat "$WORK_DIR/rollback.out")"
grep -q "v2 -> v1" "$WORK_DIR/rollback.out" || fail "rollback summary: $(cat "$WORK_DIR/rollback.out")"
[ "$("$APOGEE_BIN" config get backends.tuned.model_path)" = "$V1" ] || fail "rollback did not repoint"
[ -f "$V2" ] || fail "rollback deleted v2"
cmp "$WORK_DIR/before2.json" "$CONFIG" || fail "rollback is not the exact inverse of the repoint"
if "$APOGEE_BIN" train rollback tuned >/dev/null 2>"$WORK_DIR/rollback2.err"; then
    fail "a second rollback found somewhere to go"
fi
grep -q "nothing below it to roll back to" "$WORK_DIR/rollback2.err" || fail "rollback refusal wording: $(cat "$WORK_DIR/rollback2.err")"

# --- retention: retain_versions 1 prunes the inactive one, never the active ------
config_first '  "training": {"retain_versions": 1}'
"$APOGEE_BIN" train promote "$RUN2" --as tuned --force </dev/null >"$WORK_DIR/promote3.out" 2>&1 || fail "third promote: $(cat "$WORK_DIR/promote3.out")"
V3=$(served tuned)
grep -q "tuned -> v3" "$WORK_DIR/promote3.out" || fail "numbers must be max + 1, never the count: $(cat "$WORK_DIR/promote3.out")"
grep -q "pruned:" "$WORK_DIR/promote3.out" || fail "nothing pruned: $(cat "$WORK_DIR/promote3.out")"
[ ! -f "$V1" ] || fail "v1 survived retain_versions 1"
# v3 is RUN2 promoted again: the same weights as v2, so one stored file --
# which v2's pruning must not take from v3.
[ "$V3" = "$V2" ] || fail "identical weights were stored twice: $V2 and $V3"
[ -f "$V3" ] || fail "pruning v2 removed the file v3 serves"
"$APOGEE_BIN" train versions tuned | grep -q "v1 .*(pruned)" || fail "the pruned entry is not shown as history"
if "$APOGEE_BIN" train rollback tuned >/dev/null 2>"$WORK_DIR/rollback3.err"; then
    fail "rollback reached a pruned version"
fi
grep -q "pruned" "$WORK_DIR/rollback3.err" || fail "pruned rollback wording: $(cat "$WORK_DIR/rollback3.err")"

# --- status and the doctor ----------------------------------------------------------
"$APOGEE_BIN" train status >"$WORK_DIR/status.out" || fail "train status"
grep -q "Runs: 3 (0 running)" "$WORK_DIR/status.out" || fail "status runs: $(cat "$WORK_DIR/status.out")"
grep -q "tuned .*active v3" "$WORK_DIR/status.out" || fail "status versions: $(cat "$WORK_DIR/status.out")"
# The reads as documents (37f): the admin plane's bodies, the same facts.
"$APOGEE_BIN" train status --output-format json >"$WORK_DIR/status.json" 2>/dev/null \
    || fail "train status --output-format json failed"
"$APOGEE_BIN" train versions tuned --output-format json >"$WORK_DIR/versions.json" 2>/dev/null \
    || fail "train versions --output-format json failed"
python3 -c 'import json,sys
status, ledger = (json.load(open(path)) for path in sys.argv[1:3])
assert status["runs"] == 3 and status["running"] == [], status
assert len(status["recent_runs"]) == 3, status
assert [v["backend"] for v in status["versions"]] == ["tuned"], status
assert status["versions"][0]["active_version"] == 3, status
assert ledger["backend_name"] == "tuned" and ledger["active_version"] == 3, ledger
assert [v["version"] for v in ledger["versions"]] == [1, 2, 3], ledger
assert "pruned_at" in ledger["versions"][0], ledger' "$WORK_DIR/status.json" "$WORK_DIR/versions.json" \
    || fail "a training read's document was wrong: $(cat "$WORK_DIR/status.json")"
"$APOGEE_BIN" check >"$WORK_DIR/check.out" 2>&1 || fail "check: $(cat "$WORK_DIR/check.out")"
grep -q "ok   versions: tuned" "$WORK_DIR/check.out" || fail "check ledger row: $(grep 'versions' "$WORK_DIR/check.out")"
grep -q "ok   converter" "$WORK_DIR/check.out" || fail "check converter row: $(grep converter "$WORK_DIR/check.out")"

# --- adapter promote (53b): the fuse skipped, the adapter itself the version ------
# An entry over a stand-in base -- v3's GGUF, which parses; a real run's own
# base in use -- and the two runs promoted onto it as adapters: each a small
# GGUF LoRA under training/versions/based/, registered on the entry's adapters
# through the one editor and pinned to the base's sha256, the base untouched.
BASE="$V3"
BASE_SHA=$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$BASE")
cp "$BASE" "$WORK_DIR/base.before"
"$APOGEE_BIN" config add-backend based --type llamacpp --model-path "$BASE" >/dev/null || fail "add-backend based"
cp "$CONFIG" "$WORK_DIR/before-adapter.json"
"$APOGEE_BIN" train promote "$RUN" --as based --adapter </dev/null >"$WORK_DIR/adapter.out" 2>&1 || fail "adapter promote: $(cat "$WORK_DIR/adapter.out")"
grep -q "updated backend based -> v1 (adapter)" "$WORK_DIR/adapter.out" || fail "adapter promote summary: $(cat "$WORK_DIR/adapter.out")"
A1="$TRAINING/versions/based/v1.lora.gguf"
[ -f "$A1" ] || fail "no adapter version at $A1"
[ "$(wc -c < "$A1")" -lt 4096 ] || fail "the adapter version is not small: $(wc -c < "$A1") bytes"
[ "$(served based)" = "$BASE" ] || fail "the adapter promote repointed model_path: $(served based)"
cmp "$WORK_DIR/base.before" "$BASE" || fail "the adapter promote touched the base"
[ ! -d "$TRAINING/runs/$RUN/fused" ] || fail "an adapter promote fused"
inserted "$WORK_DIR/before-adapter.json" "$CONFIG" > "$WORK_DIR/adapter-added.txt" || fail "the adapter promote changed more than it added: $(diff "$WORK_DIR/before-adapter.json" "$CONFIG")"
grep -q "\"adapters\"" "$WORK_DIR/adapter-added.txt" || fail "no adapters member: $(cat "$WORK_DIR/adapter-added.txt")"
grep -q "$A1" "$WORK_DIR/adapter-added.txt" || fail "the adapter is not registered: $(cat "$WORK_DIR/adapter-added.txt")"
grep -q "$BASE_SHA" "$WORK_DIR/adapter-added.txt" || fail "the adapter is not pinned to the base: $(cat "$WORK_DIR/adapter-added.txt")"
python3 -c 'import json,sys
ledger = json.load(open(sys.argv[1]))
v = ledger["versions"][0]
assert ledger["active_version"] == 1 and v["adapter_path"] == sys.argv[2], ledger
assert v["base_sha256"] == sys.argv[3] and "gguf_path" not in v, ledger' \
    "$TRAINING/versions/based.json" "$A1" "$BASE_SHA" || fail "the adapter ledger: $(cat "$TRAINING/versions/based.json")"
# A second version takes the first's place; retain_versions 1 prunes the
# first's kilobytes, and a rollback to it is refused by name.
cp "$CONFIG" "$WORK_DIR/at-adapter-v1.json"
"$APOGEE_BIN" train promote "$RUN2" --as based --adapter </dev/null >"$WORK_DIR/adapter2.out" 2>&1 || fail "second adapter promote: $(cat "$WORK_DIR/adapter2.out")"
A2="$TRAINING/versions/based/v2.lora.gguf"
grep -q "updated backend based -> v2 (adapter)" "$WORK_DIR/adapter2.out" || fail "second adapter summary: $(cat "$WORK_DIR/adapter2.out")"
grep -q "pruned:" "$WORK_DIR/adapter2.out" || fail "retention skipped the adapters: $(cat "$WORK_DIR/adapter2.out")"
[ ! -f "$A1" ] || fail "v1's adapter survived retain_versions 1"
[ -f "$A2" ] || fail "no v2 adapter"
sed "s|$A1|$A2|" "$WORK_DIR/at-adapter-v1.json" > "$WORK_DIR/expected-adapter2.json"
cmp "$WORK_DIR/expected-adapter2.json" "$CONFIG" || fail "the second adapter changed more than the path: $(diff "$WORK_DIR/expected-adapter2.json" "$CONFIG")"
cmp "$WORK_DIR/base.before" "$BASE" || fail "the second adapter promote touched the base"
if "$APOGEE_BIN" train rollback based >/dev/null 2>"$WORK_DIR/adapter-rollback.err"; then
    fail "rollback reached a pruned adapter"
fi
grep -q "its adapter is gone" "$WORK_DIR/adapter-rollback.err" || fail "adapter rollback wording: $(cat "$WORK_DIR/adapter-rollback.err")"
"$APOGEE_BIN" train versions based | grep -q "v2.lora.gguf  <- active" || fail "train versions: $("$APOGEE_BIN" train versions based)"
"$APOGEE_BIN" check >"$WORK_DIR/check-adapter.out" 2>&1 || fail "check with an adapter version: $(cat "$WORK_DIR/check-adapter.out")"
grep -q "ok   versions: based" "$WORK_DIR/check-adapter.out" || fail "check adapter ledger row: $(grep 'versions' "$WORK_DIR/check-adapter.out")"
# Formats never cross: an mlx run's adapter onto a llamacpp entry is refused
# naming both, and nothing is written.
python3 -c 'import json,sys
path = sys.argv[1]
manifest = json.load(open(path))
manifest["trainer"] = "mlx"
json.dump(manifest, open(path, "w"), indent=2)' "$TRAINING/runs/$RUN/manifest.json"
cp "$CONFIG" "$WORK_DIR/before-cross.json"
if "$APOGEE_BIN" train promote "$RUN" --as based --adapter </dev/null >/dev/null 2>"$WORK_DIR/cross.err"; then
    fail "an mlx run's adapter was registered on a llamacpp entry"
fi
grep -q "mlx-lm adapter (trainer mlx)" "$WORK_DIR/cross.err" || fail "cross-format wording: $(cat "$WORK_DIR/cross.err")"
grep -q "GGUF LoRA" "$WORK_DIR/cross.err" || fail "cross-format wording: $(cat "$WORK_DIR/cross.err")"
cmp "$WORK_DIR/before-cross.json" "$CONFIG" || fail "a refused adapter promote edited the config"
[ ! -e "$TRAINING/versions/based/v3.lora.gguf" ] || fail "a refused adapter promote wrote a version"

# --- the pipelines item ---------------------------------------------------------
# The training block is rewritten once for the rest: the mock trainer, a
# named pipeline, and the cycle over a queue directory with the breaker at 1.
grep -v '^  "training": ' "$CONFIG" > "$WORK_DIR/config.trim" && cp "$WORK_DIR/config.trim" "$CONFIG"
mkdir -p "$TRAINING/suites"
printf '{"prompt": "say hello", "expected": "hello"}\n' > "$TRAINING/suites/hello.jsonl"
printf '{"prompt": "say nope", "expected": "nope"}\n' > "$TRAINING/suites/nope.jsonl"
config_first "  \"training\": {
    \"trainer\": \"mock\",
    \"retain_versions\": 0,
    \"pipelines\": {
      \"nightly\": {
        \"student\": \"tiny\",
        \"stages\": [
          {\"name\": \"base\", \"dataset\": \"starter\", \"eval_suite\": \"hello\", \"iters\": 2}
        ]
      }
    },
    \"cycle\": {
      \"pipeline\": \"nightly\",
      \"backend\": \"nightly-model\",
      \"circuit_breaker_k\": 1,
      \"sources\": [{\"type\": \"directory\", \"dir\": \"$WORK_DIR/queue\"}]
    }
  }"
"$APOGEE_BIN" check >"$WORK_DIR/check2.out" 2>&1 || fail "check with the cycle configured: $(cat "$WORK_DIR/check2.out")"
grep -q "ok   cycle " "$WORK_DIR/check2.out" || fail "check cycle row: $(grep cycle "$WORK_DIR/check2.out")"
grep -q "ok   pipeline: nightly" "$WORK_DIR/check2.out" || fail "check pipeline row: $(grep pipeline "$WORK_DIR/check2.out")"

# A two-stage pipeline whose second stage regresses the first's suite: the
# cumulative gate aborts the run with stage 1 passed and stage 2 failed;
# after the data is fixed, resume runs only stage 2 and completes; the last
# stage's run promotes like any other.
printf '{"mock": {"answer": "nope"}}\n' > "$TRAINING/datasets/regress.jsonl"
cat > "$WORK_DIR/pipe.yaml" <<EOF2
name: two
student: tiny
stages:
  - name: a
    dataset: starter
    eval_suite: hello
    iters: 2
  - name: b
    dataset: regress
    eval_suite: nope
    iters: 2
EOF2
if "$APOGEE_BIN" train pipeline run --pipeline "$WORK_DIR/pipe.yaml" </dev/null >"$WORK_DIR/pipe.out" 2>"$WORK_DIR/pipe.err"; then
    fail "a regressing stage passed the cumulative gate"
fi
grep -q "cumulative eval gate" "$WORK_DIR/pipe.err" || fail "gate wording: $(cat "$WORK_DIR/pipe.err")"
grep -q "pipeline aborted" "$WORK_DIR/pipe.out" || fail "pipeline summary: $(cat "$WORK_DIR/pipe.out")"
PIPE=$(ls "$TRAINING/pipelines" | head -1)
[ -n "$PIPE" ] || fail "no pipeline directory"
grep -q '"status": "aborted"' "$TRAINING/pipelines/$PIPE/manifest.json" || fail "pipeline manifest status"
[ -d "$TRAINING/runs/$PIPE-s0/fused" ] || fail "stage 0 was not fused for stage 1"
[ ! -d "$TRAINING/runs/$PIPE-s1/fused" ] || fail "the last stage was fused"
grep -q "\"parent_run\": \"$PIPE-s0\"" "$TRAINING/runs/$PIPE-s1/manifest.json" || fail "stage 1 lacks its parent"
"$APOGEE_BIN" train pipeline status "$PIPE" >"$WORK_DIR/pstatus.out" || fail "pipeline status"
grep -q "status:  aborted" "$WORK_DIR/pstatus.out" || fail "pipeline status table: $(cat "$WORK_DIR/pstatus.out")"
grep -q "Resume from stage 2" "$WORK_DIR/pstatus.out" || fail "pipeline status resume hint"
cp "$TRAINING/datasets/starter.jsonl" "$TRAINING/datasets/regress.jsonl"
"$APOGEE_BIN" train pipeline resume "$PIPE" --pipeline "$WORK_DIR/pipe.yaml" </dev/null >"$WORK_DIR/resume.out" 2>&1 || fail "pipeline resume: $(cat "$WORK_DIR/resume.out")"
grep -q "pipeline complete" "$WORK_DIR/resume.out" || fail "resume summary: $(cat "$WORK_DIR/resume.out")"
grep -q '"status": "complete"' "$TRAINING/pipelines/$PIPE/manifest.json" || fail "resumed manifest status"
"$APOGEE_BIN" train promote "$PIPE-s1" --as staged </dev/null >/dev/null 2>&1 || fail "promote of a stage run"
[ -f "$(served staged)" ] || fail "no staged v1 GGUF"
if "$APOGEE_BIN" train pipeline resume "$PIPE" --pipeline "$WORK_DIR/pipe.yaml" </dev/null >/dev/null 2>"$WORK_DIR/resume2.err"; then
    fail "a complete pipeline resumed"
fi
grep -q "already complete" "$WORK_DIR/resume2.err" || fail "resume refusal wording"

# A regime over two kits with the mock backend as the teacher and --no-promote:
# a dataset and a suite per kit, one gated pipeline, the promote command named.
cat > "$WORK_DIR/teacher.json" <<'EOF2'
{"turns": [{"text": "[{\"prompt\": \"say hello\", \"completion\": \"hello\"}, {\"prompt\": \"say hi\", \"completion\": \"hi\"}]"}]}
EOF2
"$APOGEE_BIN" config add-backend teacher --type mock --model-path "$WORK_DIR/teacher.json" >/dev/null || fail "add-backend teacher"
for KIT in alpha beta; do
    cat > "$TRAINING/kits/$KIT.yaml" <<EOF2
name: $KIT
description: a test kit
synth:
  system: |
    Make examples.
  seeds:
    - greetings
  count: 4
  per_seed: 2
train:
  iters: 2
eval:
  - prompt: please say hello
    expected: hello
EOF2
done
LEDGERS_BEFORE=$(ls "$TRAINING/versions" | grep -c '\.json$')
"$APOGEE_BIN" train regime run --teacher teacher --student tiny --kit alpha --kit beta --count 2 --no-promote </dev/null >"$WORK_DIR/regime.out" 2>"$WORK_DIR/regime.err" || fail "regime run: $(cat "$WORK_DIR/regime.err")"
grep -q "kit alpha: 2 example(s)" "$WORK_DIR/regime.out" || fail "regime synth summary: $(cat "$WORK_DIR/regime.out")"
grep -q "pipeline complete" "$WORK_DIR/regime.out" || fail "regime pipeline: $(cat "$WORK_DIR/regime.out")"
grep -q "Promote when ready" "$WORK_DIR/regime.out" || fail "regime promote hint"
REGIME=$(ls "$TRAINING/regime" | head -1)
[ -f "$TRAINING/regime/$REGIME/alpha.jsonl" ] || fail "no synthesised dataset"
[ -f "$TRAINING/regime/$REGIME/beta.eval.jsonl" ] || fail "no materialised suite"
[ -f "$TRAINING/pipelines/$REGIME-pipe/manifest.json" ] || fail "no regime pipeline"
[ "$(ls "$TRAINING/versions" | grep -c '\.json$')" = "$LEDGERS_BEFORE" ] || fail "--no-promote promoted"

# The shipped regimes (42a, 42b), seeded by check --fix: listed, and one shown
# whole with its kits in order -- the teacher and the student left yours.
"$APOGEE_BIN" train regime list </dev/null >"$WORK_DIR/regimes.out" 2>&1 || fail "regime list: $(cat "$WORK_DIR/regimes.out")"
for NAME in foundation harness-helpers knowledge; do
    grep -q "^$NAME  *seeded " "$WORK_DIR/regimes.out" || fail "regime $NAME not listed seeded: $(cat "$WORK_DIR/regimes.out")"
done
"$APOGEE_BIN" train regime show harness-helpers </dev/null >"$WORK_DIR/regime-show.out" 2>&1 || fail "regime show: $(cat "$WORK_DIR/regime-show.out")"
grep -q "1. utility-chores" "$WORK_DIR/regime-show.out" || fail "regime show kits: $(cat "$WORK_DIR/regime-show.out")"
grep -q "3. tool-calling" "$WORK_DIR/regime-show.out" || fail "regime show order: $(cat "$WORK_DIR/regime-show.out")"
grep -q "teacher:     yours" "$WORK_DIR/regime-show.out" || fail "a shipped regime named a teacher"

# The apogee regime (61b): an accepted export split by `datasets holdout`
# into a training part and a held-out protocol suite (0600), one stage on
# the training part with no teacher, gated by the protocol gate against the
# untuned base -- a flat candidate refused, a tuned one promoted. No admin
# route is added: the plane's census (parity_test) holds holdout refused.
python3 - "$TRAINING/datasets" <<'PY' || fail "could not write the step datasets"
import json, sys
tool = {"type": "function", "function": {"name": "read_file", "description": "r",
        "parameters": {"type": "object", "properties": {"path": {"type": "string"}}, "required": ["path"]}}}
def write(name, mock=None):
    with open(f"{sys.argv[1]}/{name}.jsonl", "w") as out:
        if mock:
            out.write(json.dumps({"mock": mock}) + "\n")
        for i in range(300):
            user = {"role": "user", "content": f"SESSIONPROBE read f{i}.txt"}
            call = {"role": "assistant", "content": "", "tool_calls": [{"id": "c1", "type": "function",
                    "function": {"name": "read_file", "arguments": {"path": f"f{i}.txt"}}}]}
            meta = {"chat": f"chat-{i}", "turn": 1, "step": 1, "permission_mode": "ask",
                    "ask_offered": False, "runs": []}
            out.write(json.dumps({"messages": [user, call], "tools": [tool], "apogee": meta}) + "\n")
            meta = dict(meta, step=2)
            done = [user, call, {"role": "tool", "tool_call_id": "c1", "content": "hello"},
                    {"role": "assistant", "content": "It says hello."}]
            out.write(json.dumps({"messages": done, "tools": [tool], "apogee": meta}) + "\n")
write("mine")
write("flat", {"answer": "I would rather not."})
PY
"$APOGEE_BIN" datasets holdout mine </dev/null >"$WORK_DIR/holdout.out" 2>"$WORK_DIR/holdout.err" || fail "datasets holdout: $(cat "$WORK_DIR/holdout.err")"
grep -q "^split 'mine': " "$WORK_DIR/holdout.out" || fail "holdout summary: $(cat "$WORK_DIR/holdout.out")"
[ -f "$TRAINING/datasets/mine-train.jsonl" ] || fail "no training part"
[ -f "$TRAINING/suites/mine.protocol.jsonl" ] || fail "no held-out suite"
[ "$(ls -l "$TRAINING/suites/mine.protocol.jsonl" | cut -c1-10)" = "-rw-------" ] || fail "the held-out suite is not 0600"
"$APOGEE_BIN" datasets holdout flat </dev/null >/dev/null 2>&1 || fail "datasets holdout flat"
cp "$CONFIG" "$WORK_DIR/before-flat.json"
if "$APOGEE_BIN" train regime run apogee --student tiny --trainer mock --dataset flat --as protocol-model </dev/null >"$WORK_DIR/flat.out" 2>"$WORK_DIR/flat.err"; then
    fail "a flat candidate passed the protocol gate"
fi
grep -q "it must beat the base by 5 points" "$WORK_DIR/flat.err" || fail "the flat refusal: $(cat "$WORK_DIR/flat.err")"
[ ! -f "$TRAINING/versions/protocol-model.json" ] || fail "a refused candidate was promoted"
cmp -s "$CONFIG" "$WORK_DIR/before-flat.json" || fail "a refused candidate changed the config"
"$APOGEE_BIN" train regime run apogee --student tiny --trainer mock --dataset mine --as protocol-model </dev/null >"$WORK_DIR/apogee.out" 2>"$WORK_DIR/apogee.err" || fail "the apogee regime: $(cat "$WORK_DIR/apogee.err")"
grep -q "the protocol gate over apogee-protocol + mine.protocol" "$WORK_DIR/apogee.err" || fail "the gate's suites: $(cat "$WORK_DIR/apogee.err")"
grep -q "PASSED the protocol gate" "$WORK_DIR/apogee.err" || fail "the gate: $(cat "$WORK_DIR/apogee.err")"
grep -q "protocol-model is now v1" "$WORK_DIR/apogee.out" || fail "the promotion: $(cat "$WORK_DIR/apogee.out")"
grep -rq SESSIONPROBE "$TRAINING/runs" "$TRAINING/pipelines" "$WORK_DIR/apogee.out" "$WORK_DIR/apogee.err" && fail "held-out session text reached a run's record"

# The cycle from a queue directory: nothing queued is skipped; a file gates,
# promotes into training.cycle.backend and sets the anchor; a regressing
# file fails, trips the breaker at k=1 and halts; resume clears it.
"$APOGEE_BIN" train cycle run </dev/null >"$WORK_DIR/cycle0.out" 2>&1 || fail "cycle run (empty): $(cat "$WORK_DIR/cycle0.out")"
grep -q "cycle skipped" "$WORK_DIR/cycle0.out" || fail "empty cycle: $(cat "$WORK_DIR/cycle0.out")"
cp "$TRAINING/datasets/starter.jsonl" "$WORK_DIR/queue/day1.jsonl"
cp "$CONFIG" "$WORK_DIR/before-cycle.json"
"$APOGEE_BIN" train cycle run </dev/null >"$WORK_DIR/cycle1.out" 2>&1 || fail "cycle run: $(cat "$WORK_DIR/cycle1.out")"
grep -q "cycle PASSED -- nightly-model promoted to v1" "$WORK_DIR/cycle1.out" || fail "cycle pass: $(cat "$WORK_DIR/cycle1.out")"
grep -q "anchor set to v1" "$WORK_DIR/cycle1.out" || fail "anchor not set"
[ -f "$(served nightly-model)" ] || fail "no nightly v1 GGUF"
[ -f "$WORK_DIR/queue/consumed/day1.jsonl" ] || fail "the queue file was not consumed"
inserted "$WORK_DIR/before-cycle.json" "$CONFIG" >/dev/null || fail "the cycle's promote changed more than it added"
served nightly-model | grep -q "/gguf/.*/nightly-model-v1.gguf" || fail "cycle backend not registered"
"$APOGEE_BIN" train cycle status >"$WORK_DIR/cstatus.out" || fail "cycle status"
grep -q "anchor:            v1" "$WORK_DIR/cstatus.out" || fail "cycle status anchor: $(cat "$WORK_DIR/cstatus.out")"
grep -q "pass" "$WORK_DIR/cstatus.out" || fail "cycle status rows"
printf '{"mock": {"answer": "nope"}}\n' > "$WORK_DIR/queue/day2.jsonl"
if "$APOGEE_BIN" train cycle run </dev/null >"$WORK_DIR/cycle2.out" 2>&1; then
    fail "a regressing candidate passed the cycle"
fi
grep -q "cycle FAILED" "$WORK_DIR/cycle2.out" || fail "cycle fail: $(cat "$WORK_DIR/cycle2.out")"
grep -q "nothing reached inference" "$WORK_DIR/cycle2.out" || fail "cycle discard wording"
grep -q "the loop is halted" "$WORK_DIR/cycle2.out" || fail "breaker not tripped at k=1"
if ls "$APOGEE_HOME"/models/*/gguf/*/nightly-model-v2.gguf >/dev/null 2>&1; then
    fail "a failed cycle promoted"
fi
[ -f "$WORK_DIR/queue/day2.jsonl" ] || fail "a failed cycle consumed its file"
if "$APOGEE_BIN" train cycle run </dev/null >/dev/null 2>"$WORK_DIR/cycle3.err"; then
    fail "a halted cycle ran"
fi
grep -q "cycle resume" "$WORK_DIR/cycle3.err" || fail "halt wording: $(cat "$WORK_DIR/cycle3.err")"
"$APOGEE_BIN" check >"$WORK_DIR/check3.out" 2>&1 || fail "check while halted: $(cat "$WORK_DIR/check3.out")"
grep -q "warn  cycle history" "$WORK_DIR/check3.out" || fail "check halted row: $(grep 'cycle' "$WORK_DIR/check3.out")"
"$APOGEE_BIN" train cycle resume >"$WORK_DIR/resume3.out" || fail "cycle resume"
grep -q "cycle resumed" "$WORK_DIR/resume3.out" || fail "cycle resume wording"
rm "$WORK_DIR/queue/day2.jsonl"
"$APOGEE_BIN" train cycle run </dev/null | grep -q "cycle skipped" || fail "the resumed cycle did not run"
[ ! -f "$TRAINING/cycle/cycle.lock" ] || fail "the lock was left behind"
"$APOGEE_BIN" train status >"$WORK_DIR/status2.out" || fail "train status"
grep -q "Cycle: idle; backend nightly-model" "$WORK_DIR/status2.out" || fail "status cycle line: $(cat "$WORK_DIR/status2.out")"
grep -q "Pipeline: none in progress" "$WORK_DIR/status2.out" || fail "status pipeline line: $(cat "$WORK_DIR/status2.out")"
"$APOGEE_BIN" check >"$WORK_DIR/check4.out" 2>&1 || fail "final check: $(cat "$WORK_DIR/check4.out")"
grep -q "ok   cycle history" "$WORK_DIR/check4.out" || fail "check cycle history row: $(grep 'cycle' "$WORK_DIR/check4.out")"

# --- 55h: the pipeline and the cycle speak JSON ----------------------------------
# On the real binary, after the text runs above: a pipeline run and a cycle
# pass as streams -- every stdout line JSON and valid against the schema this
# binary prints, stderr quiet, the stages as the manifest moved them, the
# pass's narration with its states -- each stream's document its read's own.
# (The reads' byte equality with the admin routes is the unit suite's.)
"$APOGEE_BIN" __machine-schema </dev/null >"$WORK_DIR/machine-schema.json" || fail "__machine-schema"
"$APOGEE_BIN" train pipeline status --output-format json </dev/null >"$WORK_DIR/pipelines.json" 2>"$WORK_DIR/pipelines.err" \
    || fail "pipeline status --output-format json: $(cat "$WORK_DIR/pipelines.err")"
"$APOGEE_BIN" train pipeline run --pipeline nightly --output-format stream-json </dev/null \
    >"$WORK_DIR/pipe-stream.jsonl" 2>"$WORK_DIR/pipe-stream.err" \
    || fail "pipeline run as a stream: $(cat "$WORK_DIR/pipe-stream.err")"
[ ! -s "$WORK_DIR/pipe-stream.err" ] || fail "a streamed pipeline wrote to stderr: $(cat "$WORK_DIR/pipe-stream.err")"
STREAMED=$(python3 -c 'import json,sys; print(json.loads(open(sys.argv[1]).read().splitlines()[-1])["document"]["pipeline"]["pipeline_run_id"])' \
    "$WORK_DIR/pipe-stream.jsonl") || fail "the pipeline stream ended without its document: $(tail -1 "$WORK_DIR/pipe-stream.jsonl")"
"$APOGEE_BIN" train pipeline status "$STREAMED" --output-format json </dev/null >"$WORK_DIR/pipe-read.json" \
    || fail "pipeline status $STREAMED --output-format json"
cp "$TRAINING/datasets/starter.jsonl" "$WORK_DIR/queue/day3.jsonl"
"$APOGEE_BIN" train cycle run --output-format stream-json </dev/null \
    >"$WORK_DIR/cycle-stream.jsonl" 2>"$WORK_DIR/cycle-stream.err" \
    || fail "cycle run as a stream: $(cat "$WORK_DIR/cycle-stream.err")"
[ ! -s "$WORK_DIR/cycle-stream.err" ] || fail "a streamed pass wrote to stderr: $(cat "$WORK_DIR/cycle-stream.err")"
"$APOGEE_BIN" train cycle status --output-format json </dev/null >"$WORK_DIR/cycle-read.json" \
    || fail "cycle status --output-format json"
python3 - "$WORK_DIR" <<'PY' || fail "the training streams or reads are wrong"
import json, os, sys
work = sys.argv[1]
def read(name):
    return json.load(open(os.path.join(work, name)))
def stream(name):
    return [json.loads(line) for line in open(os.path.join(work, name))]
pipe, cycle = stream("pipe-stream.jsonl"), stream("cycle-stream.jsonl")
assert pipe[0]["type"] == "job" and pipe[0]["verb"] == "train pipeline run", pipe[0]
stages = [e["state"] for e in pipe if e["type"] == "stage"]
assert stages == ["pending", "training", "evaluating", "passed"], stages
assert [e["stage"] for e in pipe if e["type"] == "iteration"] == [1, 1], pipe
assert pipe[-1]["type"] == "document" and pipe[-1]["document"] == read("pipe-read.json"), pipe[-1]
assert pipe[-1]["document"]["pipeline"]["status"] == "complete", pipe[-1]
listing = read("pipelines.json")
assert listing["object"] == "list" and listing["data"], listing
assert all(row["kind"] == "pipeline" for row in listing["data"]), listing
assert cycle[0]["type"] == "job" and cycle[0]["verb"] == "train cycle run", cycle[0]
passes = [e["state"] for e in cycle if e["type"] == "pass"]
assert passes == ["collecting", "merging", "training", "gating", "promoting", "passed"], passes
assert cycle[-1]["type"] == "document" and cycle[-1]["document"] == read("cycle-read.json"), cycle[-1]
assert cycle[-1]["document"]["runs"][-1]["promoted_version"] == 2, cycle[-1]
assert not [e for e in pipe + cycle if e["type"] == "error"], "a stream that ended well said an error"
try:
    from jsonschema import Draft202012Validator
except ImportError:
    print("train_e2e: no jsonschema module -- the training streams were NOT validated",
          file=sys.stderr)
    sys.exit(0)
valid = Draft202012Validator(read("machine-schema.json"))
for event in pipe + cycle:
    errors = list(valid.iter_errors(event))
    assert not errors, f"{json.dumps(event)[:200]} -- {errors[0].message}"
PY

# --- M30: the pipelines and the cycle tell the truth ----------------------------
# The named specs read as text and as a document. Then a pass held on its
# lock -- its stream into a FIFO nobody reads yet, so it blocks mid-training
# -- halted from another process: the pass finishes, says the halt is kept,
# its document halted, and the next run is refused. Last, a failed pass
# under stream-json says so on stderr too.
"$APOGEE_BIN" train pipeline list </dev/null >"$WORK_DIR/specs.out" 2>&1 || fail "pipeline list: $(cat "$WORK_DIR/specs.out")"
grep -qx "nightly  1       tiny" "$WORK_DIR/specs.out" || fail "pipeline list: $(cat "$WORK_DIR/specs.out")"
"$APOGEE_BIN" train pipeline show nightly </dev/null >"$WORK_DIR/spec.out" 2>&1 || fail "pipeline show: $(cat "$WORK_DIR/spec.out")"
grep -qx "1  base   starter  hello" "$WORK_DIR/spec.out" || fail "pipeline show: $(cat "$WORK_DIR/spec.out")"
"$APOGEE_BIN" train pipeline show nightly --output-format json </dev/null >"$WORK_DIR/spec.json" || fail "pipeline show --output-format json"
python3 - "$WORK_DIR/spec.json" <<'PY2' || fail "pipeline show's document: $(cat "$WORK_DIR/spec.json")"
import json, sys
spec = json.load(open(sys.argv[1]))
assert spec["object"] == "training.pipeline" and spec["name"] == "nightly", spec
assert spec["path"] is None and spec["student"] == "tiny", spec
assert [(s["name"], s["gate"]) for s in spec["stages"]] == [("base", ["hello"])], spec
PY2

# The held pass: nightly's stage takes the queued data's iteration count, so
# the stream outgrows the pipe and the pass blocks there, lock held.
python3 - "$CONFIG" <<'PY2' || fail "could not drop nightly's iters"
import sys
path = sys.argv[1]
text = open(path).read()
old = '"eval_suite": "hello", "iters": 2}'
assert text.count(old) == 1, text
open(path, "w").write(text.replace(old, '"eval_suite": "hello"}'))
PY2
printf '{"mock": {"iters": 2000}}\n' > "$WORK_DIR/queue/day4.jsonl"
mkfifo "$WORK_DIR/pass.fifo"
# The FIFO's reader that reads nothing; off ctest's pipe, so nothing left
# behind holds the run open.
( exec 3<"$WORK_DIR/pass.fifo"; exec sleep 60 ) </dev/null >/dev/null 2>&1 &
HOLDER=$!
"$APOGEE_BIN" train cycle run --output-format stream-json </dev/null >"$WORK_DIR/pass.fifo" 2>"$WORK_DIR/held.err" &
PASS=$!
trap 'kill "$PASS" "$HOLDER" 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
for _ in $(seq 1 100); do
    [ -f "$TRAINING/cycle/cycle.lock" ] && break
    sleep 0.1
done
sleep 1
[ -f "$TRAINING/cycle/cycle.lock" ] || fail "the pass never held its lock"
kill -0 "$PASS" 2>/dev/null || fail "the pass was not held: $(cat "$WORK_DIR/held.err")"
"$APOGEE_BIN" train cycle halt </dev/null >"$WORK_DIR/halt.out" 2>&1 || fail "halt during a pass: $(cat "$WORK_DIR/halt.out")"
grep -q "the pass running now finishes, and keeps the halt" "$WORK_DIR/halt.out" || fail "halt wording: $(cat "$WORK_DIR/halt.out")"
cat "$WORK_DIR/pass.fifo" >"$WORK_DIR/held.jsonl"
wait "$PASS" || fail "the held pass failed: $(cat "$WORK_DIR/held.err")"
kill "$HOLDER" 2>/dev/null || true
wait "$HOLDER" 2>/dev/null || true
[ ! -s "$WORK_DIR/held.err" ] || fail "the held pass wrote to stderr: $(cat "$WORK_DIR/held.err")"
if "$APOGEE_BIN" train cycle run </dev/null >/dev/null 2>"$WORK_DIR/after-halt.err"; then
    fail "the pass after a halt taken during the last one ran"
fi
grep -q "the cycle is halted: halted by 'apogee train cycle halt'" "$WORK_DIR/after-halt.err" || fail "after-halt refusal: $(cat "$WORK_DIR/after-halt.err")"
"$APOGEE_BIN" train cycle status --output-format json </dev/null >"$WORK_DIR/held-read.json" || fail "cycle status after the held pass"

# A failed pass under stream-json: the error in the stream and on stderr.
"$APOGEE_BIN" train cycle resume </dev/null >/dev/null || fail "resume after the held pass"
printf '{"mock": {"answer": "nope"}}\n' > "$WORK_DIR/queue/day5.jsonl"
if "$APOGEE_BIN" train cycle run --output-format stream-json </dev/null >"$WORK_DIR/failed.jsonl" 2>"$WORK_DIR/failed.err"; then
    fail "a regressing pass passed"
fi
python3 - "$WORK_DIR" <<'PY2' || fail "the held or the failed pass is wrong"
import json, os, sys
work = sys.argv[1]
def stream(name):
    return [json.loads(line) for line in open(os.path.join(work, name))]
held, failed = stream("held.jsonl"), stream("failed.jsonl")
passes = [e["state"] for e in held if e["type"] == "pass"]
assert passes[-1] == "passed" and "halted" not in passes, passes
assert held[-2] == {"type": "notice", "text": "[cycle] halted while this pass ran (halted by "
                    "'apogee train cycle halt') -- the halt is kept: 'apogee train cycle run' "
                    "refuses until 'apogee train cycle resume'"}, held[-2]
assert held[-1]["type"] == "document" and held[-1]["document"]["halted"] is True, held[-1]
assert held[-1]["document"] == json.load(open(os.path.join(work, "held-read.json"))), held[-1]
error = failed[-1]
assert error["type"] == "error" and error["message"].startswith("cycle FAILED -- "), error
said = open(os.path.join(work, "failed.err")).read()
assert said == "apogee train: " + error["message"] + "\n", said
try:
    from jsonschema import Draft202012Validator
except ImportError:
    sys.exit(0)
valid = Draft202012Validator(json.load(open(os.path.join(work, "machine-schema.json"))))
for event in held + failed:
    errors = list(valid.iter_errors(event))
    assert not errors, f"{json.dumps(event)[:200]} -- {errors[0].message}"
PY2

# --- 57g: one process owns a run --------------------------------------------------
# A pass held on its stream FIFO, as above. Its pipeline is that process's:
# `pipeline status` says it runs and offers no resume, and a resume is
# refused naming the process, the manifest untouched (probe pC). Then
# SIGTERM, launchd's stop: the pass unwinds -- exit 143, no cycle.lock, its
# manifest no longer `running` -- and the next pass is not refused (pJ).
"$APOGEE_BIN" train cycle resume </dev/null >/dev/null || fail "resume after the failed pass"
rm -f "$WORK_DIR/queue/day5.jsonl"
printf '{"mock": {"iters": 2000}}\n' > "$WORK_DIR/queue/day6.jsonl"
mkfifo "$WORK_DIR/term.fifo"
( exec 3<"$WORK_DIR/term.fifo"; exec sleep 60 ) </dev/null >/dev/null 2>&1 &
HOLDER=$!
"$APOGEE_BIN" train cycle run --output-format stream-json </dev/null >"$WORK_DIR/term.fifo" 2>"$WORK_DIR/term.err" &
PASS=$!
trap 'kill "$PASS" "$HOLDER" 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
HELD=""
for _ in $(seq 1 100); do
    HELD=$(ls "$TRAINING"/pipelines/*/pipeline.lock 2>/dev/null | head -1)
    [ -n "$HELD" ] && break
    sleep 0.1
done
sleep 1
[ -n "$HELD" ] || fail "the held pass never took its pipeline's lock: $(cat "$WORK_DIR/term.err")"
[ -f "$TRAINING/cycle/cycle.lock" ] || fail "the held pass never took the cycle's lock"
kill -0 "$PASS" 2>/dev/null || fail "the pass was not held: $(cat "$WORK_DIR/term.err")"
HELD_ID=$(basename "$(dirname "$HELD")")
case "$HELD_ID" in cycle-*) ;; *) fail "the held pipeline is not the pass's: $HELD_ID" ;; esac
"$APOGEE_BIN" train pipeline status "$HELD_ID" </dev/null >"$WORK_DIR/held-status.out" 2>&1 || fail "pipeline status of a held pass: $(cat "$WORK_DIR/held-status.out")"
grep -q "This pipeline is running now (process " "$WORK_DIR/held-status.out" || fail "held pipeline status: $(cat "$WORK_DIR/held-status.out")"
if grep -q "Resume from stage" "$WORK_DIR/held-status.out"; then
    fail "a live pass's pipeline offered a resume: $(cat "$WORK_DIR/held-status.out")"
fi
if "$APOGEE_BIN" train pipeline resume "$HELD_ID" </dev/null >/dev/null 2>"$WORK_DIR/held-resume.err"; then
    fail "a live pass's pipeline was resumed under it"
fi
grep -q "pipeline $HELD_ID is running now (process " "$WORK_DIR/held-resume.err" || fail "held resume refusal: $(cat "$WORK_DIR/held-resume.err")"
grep -q '"status": "running"' "$TRAINING/pipelines/$HELD_ID/manifest.json" || fail "the refused resume moved the manifest"
"$APOGEE_BIN" train status </dev/null >"$WORK_DIR/held-train-status.out" 2>&1 || fail "train status while held"
grep -q "Cycle: running now" "$WORK_DIR/held-train-status.out" || fail "held status cycle line: $(cat "$WORK_DIR/held-train-status.out")"
grep -q "Pipeline: $HELD_ID RUNNING" "$WORK_DIR/held-train-status.out" || fail "held status pipeline line: $(cat "$WORK_DIR/held-train-status.out")"
kill -TERM "$PASS"
cat "$WORK_DIR/term.fifo" >"$WORK_DIR/term.jsonl"
TERM_CODE=0
wait "$PASS" || TERM_CODE=$?
kill "$HOLDER" 2>/dev/null || true
wait "$HOLDER" 2>/dev/null || true
[ "$TERM_CODE" = 143 ] || fail "a pass stopped by SIGTERM exited $TERM_CODE: $(cat "$WORK_DIR/term.err")"
[ ! -f "$TRAINING/cycle/cycle.lock" ] || fail "SIGTERM left the cycle locked"
[ ! -f "$HELD" ] || fail "SIGTERM left the pipeline locked"
grep -q '"status": "aborted"' "$TRAINING/pipelines/$HELD_ID/manifest.json" || fail "SIGTERM left the manifest: $(grep '"status"' "$TRAINING/pipelines/$HELD_ID/manifest.json")"
"$APOGEE_BIN" train status </dev/null >"$WORK_DIR/term-status.out" 2>&1 || fail "train status after SIGTERM"
grep -q "Cycle: idle" "$WORK_DIR/term-status.out" || fail "status after SIGTERM: $(cat "$WORK_DIR/term-status.out")"
rm -f "$WORK_DIR/queue/day6.jsonl"
"$APOGEE_BIN" train cycle run </dev/null >"$WORK_DIR/after-term.out" 2>&1 || fail "the pass after a SIGTERM was refused: $(cat "$WORK_DIR/after-term.out")"
grep -q "cycle skipped" "$WORK_DIR/after-term.out" || fail "the pass after a SIGTERM: $(cat "$WORK_DIR/after-term.out")"

# Two pipeline runs started together (probe pI): two ids, two directories,
# each its own record.
"$APOGEE_BIN" train pipeline run --pipeline nightly </dev/null >"$WORK_DIR/pi1.out" 2>"$WORK_DIR/pi1.err" &
PI1=$!
"$APOGEE_BIN" train pipeline run --pipeline nightly </dev/null >"$WORK_DIR/pi2.out" 2>"$WORK_DIR/pi2.err" &
PI2=$!
wait "$PI1" || fail "the first of two pipeline runs: $(cat "$WORK_DIR/pi1.err")"
wait "$PI2" || fail "the second of two pipeline runs: $(cat "$WORK_DIR/pi2.err")"
ID1=$(sed -n 's/^\[pipeline\] nightly as \(pipe-[0-9-]*\):.*/\1/p' "$WORK_DIR/pi1.err")
ID2=$(sed -n 's/^\[pipeline\] nightly as \(pipe-[0-9-]*\):.*/\1/p' "$WORK_DIR/pi2.err")
[ -n "$ID1" ] && [ -n "$ID2" ] || fail "the two runs did not name their ids: $(cat "$WORK_DIR/pi1.err" "$WORK_DIR/pi2.err")"
[ "$ID1" != "$ID2" ] || fail "two pipeline runs shared the id $ID1"
for id in "$ID1" "$ID2"; do
    grep -q "\"pipeline_run_id\": \"$id\"" "$TRAINING/pipelines/$id/manifest.json" || fail "$id's record is not its own"
    grep -q '"status": "complete"' "$TRAINING/pipelines/$id/manifest.json" || fail "$id did not complete"
done

# Two promotions into one backend while a third process holds its promotion
# lock: each waits and says so, then promotes after the other -- both
# versions in the ledger, the config at the later one, every GGUF tracked.
"$APOGEE_BIN" train run tiny --dataset starter --trainer mock --iters 2 </dev/null >/dev/null 2>"$WORK_DIR/pair-run.err" || fail "the pair's run: $(cat "$WORK_DIR/pair-run.err")"
PAIR_RUN=$(sed -n 's/^\[train\] run \([0-9-]*\): .*/\1/p' "$WORK_DIR/pair-run.err" | head -1)
[ -n "$PAIR_RUN" ] || fail "the pair's run named no id: $(cat "$WORK_DIR/pair-run.err")"
"$APOGEE_BIN" train eval "$PAIR_RUN" --suite "$WORK_DIR/suite.jsonl" --force </dev/null >/dev/null 2>&1 || fail "the pair's eval"
mkdir -p "$TRAINING/versions"
P1=""
P2=""
python3 - "$TRAINING/versions/pair.promote.lock" "$WORK_DIR/pair.held" "$WORK_DIR/pair.release" <<'PY' &
import fcntl, os, sys, time
lock = open(sys.argv[1], "a+")
fcntl.flock(lock, fcntl.LOCK_EX)
open(sys.argv[2], "w").close()
deadline = time.time() + 60
while not os.path.exists(sys.argv[3]) and time.time() < deadline:
    time.sleep(0.05)
PY
LOCKER=$!
trap 'kill "$LOCKER" $P1 $P2 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
for _ in $(seq 1 100); do
    [ -f "$WORK_DIR/pair.held" ] && break
    sleep 0.1
done
[ -f "$WORK_DIR/pair.held" ] || fail "the promotion lock's holder never held it"
"$APOGEE_BIN" train promote "$PAIR_RUN" --as pair </dev/null >"$WORK_DIR/p1.out" 2>"$WORK_DIR/p1.err" &
P1=$!
"$APOGEE_BIN" train promote "$PAIR_RUN" --as pair </dev/null >"$WORK_DIR/p2.out" 2>"$WORK_DIR/p2.err" &
P2=$!
for _ in $(seq 1 200); do
    if grep -q "waiting for another promotion into pair" "$WORK_DIR/p1.err" 2>/dev/null &&
        grep -q "waiting for another promotion into pair" "$WORK_DIR/p2.err" 2>/dev/null; then
        break
    fi
    sleep 0.1
done
for p in p1 p2; do
    grep -q "^\[promote\] waiting for another promotion into pair$" "$WORK_DIR/$p.err" || fail "$p did not say it waited: $(cat "$WORK_DIR/$p.err")"
done
touch "$WORK_DIR/pair.release"
wait "$LOCKER" || true
wait "$P1" || fail "the first waiting promotion: $(cat "$WORK_DIR/p1.err")"
wait "$P2" || fail "the second waiting promotion: $(cat "$WORK_DIR/p2.err")"
"$APOGEE_BIN" train versions pair --output-format json </dev/null >"$WORK_DIR/pair.json" || fail "train versions pair"
PAIR_SERVED=$(served pair) || fail "pair is not registered"
python3 - "$WORK_DIR/pair.json" "$PAIR_SERVED" <<'PY' || fail "two promotions into one backend lost a version: $(cat "$WORK_DIR/pair.json")"
import json, os, sys
ledger = json.load(open(sys.argv[1]))
versions = [v["version"] for v in ledger["versions"]]
assert versions == [1, 2], versions
assert ledger["active_version"] == 2, ledger
assert all(os.path.isfile(v["gguf_path"]) for v in ledger["versions"]), ledger
assert ledger["versions"][1]["gguf_path"] == sys.argv[2], (ledger, sys.argv[2])
PY

# --- 65c: a pipeline's events, followed from a second process ------------------
# A run started in text in the background, long enough to be watched: a
# second process's attach replays its log, follows it live -- iteration
# lines before the run ends -- and ends on the run's document; every line it
# sends is the log's, its seq added last.
printf '{"mock": {"iters": 40000}}\n' > "$TRAINING/datasets/long.jsonl"
cat > "$WORK_DIR/long.yaml" <<EOF2
name: long
student: tiny
stages:
  - name: a
    dataset: long
    eval_suite: hello
EOF2
"$APOGEE_BIN" train pipeline run --pipeline "$WORK_DIR/long.yaml" </dev/null >"$WORK_DIR/long.out" 2>"$WORK_DIR/long.err" &
LONG=$!
LONG_ID=""
for _ in $(seq 1 200); do
    LONG_ID=$(sed -n 's/^\[pipeline\] long as \(pipe-[0-9-]*\):.*/\1/p' "$WORK_DIR/long.err")
    [ -n "$LONG_ID" ] && [ -s "$TRAINING/pipelines/$LONG_ID/events.jsonl" ] && break
    sleep 0.05
done
[ -n "$LONG_ID" ] || fail "the long run named no id: $(cat "$WORK_DIR/long.err")"
"$APOGEE_BIN" train pipeline attach "$LONG_ID" --output-format stream-json </dev/null >"$WORK_DIR/attach.jsonl" 2>"$WORK_DIR/attach.err" || fail "attach: $(cat "$WORK_DIR/attach.err")"
wait "$LONG" || fail "the long run: $(cat "$WORK_DIR/long.err")"
[ ! -s "$WORK_DIR/attach.err" ] || fail "attach wrote to stderr: $(cat "$WORK_DIR/attach.err")"
python3 - "$WORK_DIR/attach.jsonl" "$TRAINING/pipelines/$LONG_ID/events.jsonl" "$LONG_ID" <<'PY' || fail "the attached stream is wrong"
import json, sys
served = open(sys.argv[1], encoding="utf-8").read().splitlines()
logged = open(sys.argv[2], encoding="utf-8").read().splitlines()
first = json.loads(served[0])
assert first["type"] == "pipeline_attached" and first["pipeline_id"] == sys.argv[3], first
assert first["live"] is True, f"the run had ended before attach began: {first}"
# Every logged line, in order, each its seq added last: the replay and
# then the live follow, to the run's last line.
assert len(served) - 1 == len(logged), (len(served), len(logged))
for seq, (line, log) in enumerate(zip(served[1:], logged), start=1):
    assert line == log[:-1] + ',"seq":' + str(seq) + "}", (seq, line[:120], log[:120])
events = [json.loads(line) for line in served[1:]]
ticks = [e for e in events if e["type"] == "iteration"]
assert ticks and ticks[-1]["iteration"] == 40000, len(ticks)
# Some of them sent while the run was still going: past the replay's end.
assert first["last_seq"] < len(logged), (first["last_seq"], len(logged))
assert events[0]["type"] == "job" and events[0]["verb"] == "train pipeline run", events[0]
assert events[-1]["type"] == "document", events[-1]
assert events[-1]["document"]["pipeline"]["status"] == "complete", events[-1]
PY

echo "apogee train end-to-end: OK"
