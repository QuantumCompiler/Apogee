#!/usr/bin/env bash
# What may I use (59g): the capability document on the real binary -- the
# local verb, and the harness route under `serve --tls on` on loopback, two
# mock backends and one ingested collection, curl.
#
# The unit suite builds the document, narrows it and holds it to the schema
# with no port. What only a process can show: that `apogee __capabilities`
# prints both backends and the collection on stdout alone; that over the
# wire an app scoped to `mock` and `resumes` reads exactly those, its
# `/v1/models` lists `mock` alone, and an unpaired read is `401`; that a
# narrowed scope shows at the next read and a revoke is `401`; that both
# renderings validate against `$defs/capability_document` (when Python has
# jsonschema); and that the reads start no child of serve. POSIX only, like
# the other shell checks.

set -uo pipefail

APOGEE_BIN="${1:?usage: capabilities.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: capabilities.sh <apogee-binary> <work-dir>}"

for tool in curl python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "capabilities: $tool not found; skipping"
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

fail() { echo "capabilities: $*" >&2; exit 1; }

# names <file> <list> -> the sorted names in the document's list, one line
names() {
    python3 - "$1" "$2" <<'PY'
import json, sys
doc = json.load(open(sys.argv[1]))
print(" ".join(sorted(entry["name"] for entry in doc[sys.argv[2]])))
PY
}

# valid <file> -> 0 when the document validates against the schema the
# binary prints (skipped, said, without jsonschema)
valid() {
    python3 - "$1" "$WORK_DIR/schema.json" <<'PY'
import json, sys
try:
    from jsonschema import Draft202012Validator
except ImportError:
    print("capabilities: no jsonschema module -- the document was NOT validated", file=sys.stderr)
    sys.exit(0)
schema = json.load(open(sys.argv[2]))
document = json.load(open(sys.argv[1]))
root = dict(schema)
root["$ref"] = "#/$defs/capability_document"
errors = list(Draft202012Validator(root).iter_errors(document))
for error in errors:
    print(error.message, file=sys.stderr)
sys.exit(1 if errors else 0)
PY
}

"$APOGEE_BIN" config init >/dev/null </dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 >/dev/null </dev/null || fail "add-backend mock"
"$APOGEE_BIN" config add-backend mock2 --type mock --model mock-2 >/dev/null </dev/null || fail "add-backend mock2"
"$APOGEE_BIN" config set-default mock >/dev/null </dev/null || fail "set-default"
mkdir -p "$WORK_DIR/docs" "$WORK_DIR/notes-docs"
echo "A resume, one page." >"$WORK_DIR/docs/a.md"
echo "Other notes." >"$WORK_DIR/notes-docs/n.md"
"$APOGEE_BIN" embed ingest resumes "$WORK_DIR/docs" >/dev/null 2>&1 </dev/null || fail "embed ingest resumes"
"$APOGEE_BIN" embed ingest private "$WORK_DIR/notes-docs" >/dev/null 2>&1 </dev/null || fail "embed ingest private"
"$APOGEE_BIN" __machine-schema >"$WORK_DIR/schema.json" </dev/null || fail "__machine-schema"

# --- the local verb: unscoped, stdout the document alone -------------------------
"$APOGEE_BIN" __capabilities >"$WORK_DIR/local.json" 2>"$WORK_DIR/local.err" </dev/null \
    || fail "__capabilities: $(cat "$WORK_DIR/local.err")"
[ "$(names "$WORK_DIR/local.json" backends)" = "mock mock2" ] \
    || fail "the local document does not list both backends: $(names "$WORK_DIR/local.json" backends)"
[ "$(names "$WORK_DIR/local.json" collections)" = "private resumes" ] \
    || fail "the local document does not list the collections"
python3 - "$WORK_DIR/local.json" <<'PY' || fail "the local document's caller or facts are wrong"
import json, sys
doc = json.load(open(sys.argv[1]))
mock = [b for b in doc["backends"] if b["name"] == "mock"][0]
ok = doc["caller"] == {"kind": "local"} and mock["generates"] and doc["commands"] and doc["recipes"]
sys.exit(0 if ok else 1)
PY
grep -q "$WORK_DIR" "$WORK_DIR/local.json" && fail "the local document holds a path into the home"
grep -q "a.md" "$WORK_DIR/local.json" && fail "the local document names a source file"
valid "$WORK_DIR/local.json" || fail "the local document does not validate against its definition"

# --- an app scoped to mock and resumes --------------------------------------------
"$APOGEE_BIN" apps pair --name portfolio --on "this machine" --allow collection:resumes \
    --print-token --json >"$WORK_DIR/pair.json" 2>"$WORK_DIR/pair.err" </dev/null \
    || fail "apps pair: $(cat "$WORK_DIR/pair.err")"
read -r TOKEN < <(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["token"])' "$WORK_DIR/pair.json") \
    || fail "the pairing is not JSON"

"$APOGEE_BIN" serve --port 0 --tls on --all-backends \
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
AUTH=(-H "Authorization: Bearer $TOKEN")

STATUS="$("${CURL[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/harness/capabilities")"
[ "$STATUS" = "401" ] || fail "an unpaired read answered $STATUS"
STATUS="$("${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/app.json" -w '%{http_code}' "$BASE/v1/harness/capabilities")"
[ "$STATUS" = "200" ] || fail "the app's read answered $STATUS: $(cat "$WORK_DIR/app.json")"
[ "$(names "$WORK_DIR/app.json" backends)" = "mock" ] \
    || fail "the app's document lists beyond its backend: $(names "$WORK_DIR/app.json" backends)"
[ "$(names "$WORK_DIR/app.json" collections)" = "resumes" ] \
    || fail "the app's document lists beyond its collection"
grep -q "mock2\|private" "$WORK_DIR/app.json" && fail "the app's document names what its scope does not"
valid "$WORK_DIR/app.json" || fail "the route's document does not validate against its definition"
"${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/models.json" "$BASE/v1/models" || fail "GET /v1/models"
python3 - "$WORK_DIR/models.json" "$WORK_DIR/app.json" <<'PY' || fail "/v1/models and the document disagree: $(cat "$WORK_DIR/models.json")"
import json, sys
listed = sorted(m["apogee_backend"] for m in json.load(open(sys.argv[1]))["data"])
served = sorted(b["name"] for b in json.load(open(sys.argv[2]))["backends"] if b["openai"])
sys.exit(0 if listed == served == ["mock"] else 1)
PY

# --- the reads start no child -------------------------------------------------------
for _ in $(seq 1 10); do
    "${CURL[@]}" "${AUTH[@]}" -o /dev/null "$BASE/v1/harness/capabilities" || fail "a read failed"
    CHILDREN="$(pgrep -P "$SERVER" || true)"
    [ -z "$CHILDREN" ] || fail "serve holds a child after a capability read: $CHILDREN"
done

# --- narrowed at the next read; revoked, 401 -----------------------------------------
"$APOGEE_BIN" apps scope portfolio --deny collection:resumes >/dev/null </dev/null || fail "apps scope --deny"
"${CURL[@]}" "${AUTH[@]}" -o "$WORK_DIR/app.json" "$BASE/v1/harness/capabilities" || fail "the read after narrowing"
[ -z "$(names "$WORK_DIR/app.json" collections)" ] || fail "a narrowed scope still lists resumes"
"$APOGEE_BIN" apps revoke portfolio >/dev/null </dev/null || fail "apps revoke"
STATUS="$("${CURL[@]}" "${AUTH[@]}" -o /dev/null -w '%{http_code}' "$BASE/v1/harness/capabilities")"
[ "$STATUS" = "401" ] || fail "a revoked app's read answered $STATUS"

grep -q "$TOKEN" "$WORK_DIR/serve.err" "$WORK_DIR/serve.out" && fail "serve's log holds the token"
echo "capabilities: ok"
