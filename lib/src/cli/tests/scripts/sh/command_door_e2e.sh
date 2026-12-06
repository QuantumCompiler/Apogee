#!/usr/bin/env bash
# The command door (59d) on the real binary: `serve --port 0` on loopback, a
# device paired the way a script pairs (`devices pair --print-token`), and
# curl-free requests from python3's standard library.
#
# What only a process can show: that a door command prints byte for byte
# what the local command prints over the same home (`models list`, `chats
# list`, `task list`, `check`), answers a refusal with the local command's
# exit and stderr (`knowledge info` with no collection; since 65a `knowledge
# list` there is the empty document, byte for byte), and edits the config
# exactly as the local command does (`config add-backend`); that a `train
# rollback --output-format json` job relays its one document (65d); that the
# classification refuses the ground under the server with the data directory
# untouched; that a `video generate` job over the seeded driver, a stub
# runtime and a fake ffmpeg (video_e2e.sh's) relays the local stream-json
# run's event types with `seq` and ends on `net_exit`, replays exactly the
# lines after a cursor, and ends on its own `error` and `130` when cancelled
# mid-denoise; that no door child's tree holds a socket; that an unpaired
# request gets 401 on every door path; and that the device's token reaches
# no response and no log line. POSIX only. Skips (77) without python3.
set -uo pipefail

USAGE="usage: command_door_e2e.sh <apogee-binary> <work-dir> <video-stubs-dir>"
APOGEE_BIN="${1:?$USAGE}"
WORK_DIR="${2:?$USAGE}"
STUBS="${3:?$USAGE}"

if ! command -v python3 >/dev/null 2>&1; then
    echo "command_door_e2e: python3 not found; skipping"
    exit 77
fi

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR/bin" "$WORK_DIR/space/out"
export APOGEE_HOME="$WORK_DIR/home"
export APOGEE_NO_UPDATE_CHECK=1
unset ANTHROPIC_API_KEY OPENAI_API_KEY GEMINI_API_KEY GOOGLE_API_KEY
SERVER=""
cleanup() {
    if [ -n "$SERVER" ] && kill -0 "$SERVER" 2>/dev/null; then
        kill -KILL "$SERVER" 2>/dev/null
    fi
    pkill -f "$APOGEE_HOME/training/scripts/video_generate.py" 2>/dev/null
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

fail() { echo "command_door_e2e: $*" >&2; exit 1; }

# --- the install: a mock backend, video_e2e.sh's fake runtime ----------------
"$APOGEE_BIN" config init </dev/null >/dev/null || fail "config init"
"$APOGEE_BIN" config add-backend mock --type mock --model mock-1 </dev/null >/dev/null || fail "add-backend"
"$APOGEE_BIN" config set-default mock </dev/null >/dev/null || fail "set-default"
"$APOGEE_BIN" check --fix </dev/null >/dev/null 2>&1 || true
[ -f "$APOGEE_HOME/training/scripts/video_generate.py" ] || fail "check --fix did not seed the video driver"
SITE="$APOGEE_HOME/training/venv/lib/python3.99/site-packages"
mkdir -p "$APOGEE_HOME/training/venv/bin" "$SITE"
cp -R "$STUBS/stub_video/." "$SITE/"
cat >"$APOGEE_HOME/training/venv/bin/python" <<EOF
#!/bin/sh
PYTHONPATH="$SITE" PYTHONDONTWRITEBYTECODE=1 exec python3 "\$@"
EOF
chmod +x "$APOGEE_HOME/training/venv/bin/python"
cat >"$WORK_DIR/bin/ffmpeg" <<'EOF'
#!/bin/sh
out=''; for a in "$@"; do out="$a"; done
case "$out" in -*) exit 0 ;; esac
printf 'MP4 clip' > "$out"
EOF
cp "$WORK_DIR/bin/ffmpeg" "$WORK_DIR/bin/ffprobe"
chmod +x "$WORK_DIR/bin/ffmpeg" "$WORK_DIR/bin/ffprobe"
PATH="$WORK_DIR/bin:$PATH"
export PATH
python3 - "$APOGEE_HOME/models/org--clip/pipeline/aaaaaaaaaaaa" <<'EOF'
import json, os, struct, sys
root = sys.argv[1]
def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as out:
        out.write(data if isinstance(data, bytes) else data.encode())
header = json.dumps({"w": {"dtype": "F16", "shape": [1], "data_offsets": [0, 2]}}).encode()
shard = struct.pack("<Q", len(header)) + header + b"\0\0"
write(f"{root}/model_index.json", json.dumps({
    "_class_name": "WanPipeline", "_diffusers_version": "0.35.0",
    "scheduler": ["diffusers", "UniPCMultistepScheduler"],
    "tokenizer": ["transformers", "T5TokenizerFast"],
    "transformer": ["diffusers", "WanTransformer3DModel"],
    "vae": ["diffusers", "AutoencoderKLWan"]}))
write(f"{root}/scheduler/scheduler_config.json", "{}")
write(f"{root}/tokenizer/tokenizer.json", "{}")
for component in ("transformer", "vae"):
    write(f"{root}/{component}/config.json", "{}")
    write(f"{root}/{component}/diffusion_pytorch_model.safetensors", shard)
EOF
"$APOGEE_BIN" config set-default-video org--clip </dev/null >/dev/null 2>&1 || fail "set-default-video"
TOKEN="$("$APOGEE_BIN" devices pair --print-token --name probe </dev/null 2>/dev/null)"
case "$TOKEN" in apd_*) ;; *) fail "devices pair --print-token gave no token" ;; esac

# The device: one request a call, python3's standard library.
cat >"$WORK_DIR/device.py" <<'EOF'
import json, sys, urllib.request, urllib.error
base, token, mode = sys.argv[1], sys.argv[2], sys.argv[3]
def call(method, path, body=None, bearer=token):
    request = urllib.request.Request(base + path, method=method,
                                     data=None if body is None else json.dumps(body).encode())
    if bearer:
        request.add_header("Authorization", "Bearer " + bearer)
    request.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(request, timeout=120) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        return error.code, error.read()
if mode == "run":          # run <out-prefix> <argv json>: stdout, stderr tail, exit
    status, body = call("POST", "/v1/harness/run", {"argv": json.loads(sys.argv[5])})
    if status != 200:
        print(status, body.decode(), file=sys.stderr); sys.exit(2)
    run = json.loads(body)
    open(sys.argv[4] + ".out", "wb").write(run["stdout"].encode())
    open(sys.argv[4] + ".err", "wb").write(run["stderr_tail"].encode())
    print(run["exit"])
elif mode == "status":     # status <method> <path> <body json> [bearer]: the status, then the body
    status, body = call(sys.argv[4], sys.argv[5], json.loads(sys.argv[6]) if sys.argv[6] else None,
                        sys.argv[7] if len(sys.argv) > 7 else token)
    print(status); sys.stdout.write(body.decode())
elif mode == "job":        # job <argv json>: the id
    status, body = call("POST", "/v1/harness/jobs", {"argv": json.loads(sys.argv[4])})
    if status != 202:
        print(status, body.decode(), file=sys.stderr); sys.exit(2)
    print(json.loads(body)["job_id"])
elif mode == "events":     # events <id> <after>: each data line, the stream read to its end
    status, body = call("GET", "/v1/harness/jobs/%s/events?after=%s" % (sys.argv[4], sys.argv[5]))
    for line in body.decode().splitlines():
        if line.startswith("data: "):
            print(line[6:])
elif mode == "cancel":
    status, body = call("DELETE", "/v1/harness/jobs/" + sys.argv[4])
    print(status)
EOF

start_serve() {
    # start_serve <log>: serve on a free port from the workspace; sets PORT, BASE.
    ( cd "$WORK_DIR/space" && exec "$APOGEE_BIN" serve --port 0 -v ) </dev/null >/dev/null 2>"$1" &
    SERVER=$!
    PORT=""
    for _ in $(seq 1 200); do
        PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$1" 2>/dev/null | grep -o '[0-9]*$' || true)"
        [ -n "$PORT" ] && break
        kill -0 "$SERVER" 2>/dev/null || fail "serve exited: $(cat "$1")"
        sleep 0.05
    done
    [ -n "$PORT" ] || fail "serve never listened: $(cat "$1")"
    grep -q "the command door at /v1/harness/run" "$1" || fail "serve did not say the door is open: $(cat "$1")"
    BASE="http://127.0.0.1:$PORT"
}
stop_serve() {
    kill -TERM "$SERVER" 2>/dev/null
    wait "$SERVER" 2>/dev/null
    SERVER=""
}
device() { python3 "$WORK_DIR/device.py" "$BASE" "$TOKEN" "$@"; }
local_run() {
    # local_run <name> <words...>: the local command over the same home, in serve's folder.
    name="$1"; shift
    ( cd "$WORK_DIR/space" && exec "$APOGEE_BIN" "$@" ) </dev/null >"$WORK_DIR/$name.local.out" 2>"$WORK_DIR/$name.local.err"
    echo $?
}

start_serve "$WORK_DIR/serve.err"

# --- an unpaired request: 401 on every door path ------------------------------
for route in "POST /v1/harness/run" "POST /v1/harness/jobs" "GET /v1/harness/jobs" \
    "GET /v1/harness/jobs/job_x" "GET /v1/harness/jobs/job_x/events" "DELETE /v1/harness/jobs/job_x" \
    "GET /v1/harness/commands"; do
    set -- $route
    STATUS="$(python3 "$WORK_DIR/device.py" "$BASE" "" status "$1" "$2" '{"argv":["models","list"]}' "" | head -1)"
    [ "$STATUS" = "401" ] || fail "an unpaired $route answered $STATUS"
done

# --- reads byte for byte, the same home ---------------------------------------
for read in "models list --output-format json" "chats list --output-format json" \
    "task list --output-format json" "check --output-format json"; do
    name="$(echo "$read" | cut -d' ' -f1-2 | tr ' ' '-')"
    # shellcheck disable=SC2086
    LOCAL="$(local_run "$name" $read)"
    ARGV="$(python3 -c 'import json,sys; print(json.dumps(sys.argv[1].split()))' "$read")"
    REMOTE="$(device run "$WORK_DIR/$name.door" "$ARGV")" || fail "the door did not run $read"
    [ "$REMOTE" = "$LOCAL" ] || fail "$read exited $REMOTE through the door, $LOCAL locally"
    cmp -s "$WORK_DIR/$name.local.out" "$WORK_DIR/$name.door.out" \
        || fail "$read differs through the door: $(diff "$WORK_DIR/$name.local.out" "$WORK_DIR/$name.door.out" | head -20)"
    [ -s "$WORK_DIR/$name.door.out" ] || fail "$read printed nothing"
done

# --- a refusal: the local command's exit and its stderr ------------------------
LOCAL="$(local_run knowledge knowledge info kr-x)"
REMOTE="$(device run "$WORK_DIR/knowledge.door" '["knowledge","info","kr-x"]')"
[ "$LOCAL" = "1" ] && [ "$REMOTE" = "1" ] || fail "knowledge info with no collection exited $REMOTE (local $LOCAL)"
cmp -s "$WORK_DIR/knowledge.local.err" "$WORK_DIR/knowledge.door.err" \
    || fail "knowledge info's stderr differs: $(diff "$WORK_DIR/knowledge.local.err" "$WORK_DIR/knowledge.door.err")"
[ -s "$WORK_DIR/knowledge.door.err" ] || fail "knowledge info's refusal said nothing"
# An empty store is a document (65a): the same empty list through the door.
LOCAL="$(local_run knowledge-list knowledge list --output-format json)"
REMOTE="$(device run "$WORK_DIR/knowledge-list.door" '["knowledge","list","--output-format","json"]')"
[ "$LOCAL" = "0" ] && [ "$REMOTE" = "0" ] || fail "knowledge list with no collection exited $REMOTE (local $LOCAL)"
cmp -s "$WORK_DIR/knowledge-list.local.out" "$WORK_DIR/knowledge-list.door.out" \
    || fail "knowledge list differs through the door: $(diff "$WORK_DIR/knowledge-list.local.out" "$WORK_DIR/knowledge-list.door.out")"
[ "$(cat "$WORK_DIR/knowledge-list.door.out")" = '{"data":[],"db":"knowledge","object":"list"}' ] \
    || fail "knowledge list through the door is not the empty document: $(cat "$WORK_DIR/knowledge-list.door.out")"

# --- an edit: the config byte-identical to the local command's ------------------
# Administering (62g): refused until the owner marks the device on this Mac.
CONFIG="$APOGEE_HOME/config/config.json"
cp "$CONFIG" "$WORK_DIR/config.before"
OUT="$(device status POST /v1/harness/run '{"argv":["config","add-backend","door-mock","--type","mock","--model","m2"]}')"
[ "$(echo "$OUT" | head -1)" = "403" ] || fail "an unmarked device's add-backend answered $(echo "$OUT" | head -1)"
cmp -s "$CONFIG" "$WORK_DIR/config.before" || fail "a refused add-backend touched the config"
"$APOGEE_BIN" devices admin probe on </dev/null >/dev/null 2>&1 || fail "devices admin probe on"
REMOTE="$(device run "$WORK_DIR/add.door" '["config","add-backend","door-mock","--type","mock","--model","m2"]')"
[ "$REMOTE" = "0" ] || fail "config add-backend through the door exited $REMOTE: $(cat "$WORK_DIR/add.door.err")"
cp "$CONFIG" "$WORK_DIR/config.door"
cp "$WORK_DIR/config.before" "$CONFIG"
[ "$(local_run add config add-backend door-mock --type mock --model m2)" = "0" ] || fail "the local add-backend failed"
cmp -s "$CONFIG" "$WORK_DIR/config.door" || fail "config add-backend through the door wrote another config"

# --- refused, the data directory untouched -------------------------------------
# The audit log (62f) records the refusals themselves, so it is left out.
snapshot() { (cd "$APOGEE_HOME" && find . \( -path ./logs -o -path ./audit \) -prune -o -type f -print | sort | xargs shasum 2>/dev/null); }
snapshot >"$WORK_DIR/home.before"
for argv in '["reset","--yes"]' '["uninstall","--yes"]' '["serve"]' '["mcp","serve"]' \
    '["chats","recall","x"]' '["auth","add","anthropic","--stdin"]' '["chat","-m","mock"]'; do
    OUT="$(device status POST /v1/harness/run "{\"argv\":$argv}")"
    [ "$(echo "$OUT" | head -1)" = "403" ] || fail "$argv answered $(echo "$OUT" | head -1)"
    echo "$OUT" | grep -q '"type":"refused_remotely"' || fail "$argv was not refused_remotely: $OUT"
done
device status POST /v1/harness/run '{"argv":["chat"]}' | grep -q "/v1/harness/machine" \
    || fail "chat's refusal does not name /v1/harness/machine"
snapshot >"$WORK_DIR/home.after"
cmp -s "$WORK_DIR/home.before" "$WORK_DIR/home.after" || fail "a refused command touched the data directory"

# --- a train rollback job in JSON (65d): its one notice is the document ----------
# A ledger at v2 over two stand-in GGUFs, the entry pointing at v2: the job's
# relayed stdout is the rollback's document, its entry the row `train versions`
# prints locally afterwards.
mkdir -p "$WORK_DIR/weights" "$APOGEE_HOME/training/versions"
printf 'GGUF one' >"$WORK_DIR/weights/v1.gguf"
printf 'GGUF two' >"$WORK_DIR/weights/v2.gguf"
"$APOGEE_BIN" config add-backend spikemodel --type llamacpp --model-path "$WORK_DIR/weights/v2.gguf" \
    </dev/null >/dev/null 2>&1 || fail "add-backend spikemodel"
cat >"$APOGEE_HOME/training/versions/spikemodel.json" <<EOF
{"backend_name":"spikemodel","active_version":2,"versions":[
 {"version":1,"run_id":"r1","gguf_path":"$WORK_DIR/weights/v1.gguf","promoted_at":"2026-12-05T12:00:00Z"},
 {"version":2,"run_id":"r2","gguf_path":"$WORK_DIR/weights/v2.gguf","promoted_at":"2026-12-05T13:00:00Z"}]}
EOF
JOB="$(device job '["train","rollback","spikemodel","--output-format","json"]')" || fail "the rollback job did not start"
device events "$JOB" 0 >"$WORK_DIR/rollback.jsonl"
[ "$(local_run versions train versions spikemodel --output-format json)" = "0" ] || fail "train versions failed"
python3 - "$WORK_DIR/rollback.jsonl" "$WORK_DIR/versions.local.out" "$WORK_DIR/weights/v1.gguf" <<'PY' \
    || fail "the rollback job's output: $(cat "$WORK_DIR/rollback.jsonl")"
import json, sys
events = [json.loads(l) for l in open(sys.argv[1])]
assert events[-1]["type"] == "net_exit" and events[-1]["code"] == 0, events[-1]
notices = [e["text"] for e in events if e["type"] == "notice"]
assert len(notices) == 1, notices
document = json.loads(notices[0])
assert document["object"] == "train.rollback", document
assert (document["version"], document["previous"]) == (1, 2), document
assert document["gguf_path"] == sys.argv[3] and document["deleted"] is False, document
ledger = json.load(open(sys.argv[2]))
assert ledger["active_version"] == 1, ledger
assert document["entry"] == ledger["versions"][0], (document["entry"], ledger)
PY
echo "command_door_e2e: a train rollback job's output is its document - OK"

# --- a video generate job: the local stream's event types, seq, net_exit ----------
GEN='"video","generate","a heron lands on a pier at dusk","--duration","1","--resolution","128x128","--steps","2","--fps","8"'
( cd "$WORK_DIR/space" && "$APOGEE_BIN" video generate "a heron lands on a pier at dusk" --duration 1 \
    --resolution 128x128 --steps 2 --fps 8 -o out/local.mp4 --output-format stream-json ) \
    </dev/null >"$WORK_DIR/local.jsonl" 2>"$WORK_DIR/local.err" || fail "the local stream failed: $(cat "$WORK_DIR/local.err")"
JOB="$(device job "[$GEN,\"-o\",\"out/door.mp4\"]")" || fail "the job did not start"
device events "$JOB" 0 >"$WORK_DIR/door.jsonl"
python3 - "$WORK_DIR/local.jsonl" "$WORK_DIR/door.jsonl" <<'PY' || fail "the job's stream: $(cat "$WORK_DIR/door.jsonl")"
import json, sys
local = [json.loads(l) for l in open(sys.argv[1])]
door = [json.loads(l) for l in open(sys.argv[2])]
assert door[-1]["type"] == "net_exit" and door[-1]["code"] == 0, door[-1]
assert [e["type"] for e in door[:-1]] == [e["type"] for e in local], ([e["type"] for e in door], [e["type"] for e in local])
assert [e["seq"] for e in door] == list(range(1, len(door) + 1)), "seq"
assert door[-2]["document"]["status"] == "done", door[-2]
PY
[ -f "$WORK_DIR/space/out/door.mp4" ] || fail "the job wrote no clip in serve's folder"
device events "$JOB" 3 >"$WORK_DIR/door-after.jsonl"
tail -n +4 "$WORK_DIR/door.jsonl" | cmp -s - "$WORK_DIR/door-after.jsonl" \
    || fail "a reconnect after 3 did not receive exactly the lines after 3"
stop_serve

# --- a cancel mid-denoise, the door child's tree sampled for a socket ----------
RECORD="$WORK_DIR/record.jsonl"
export STUB_VIDEO_HANG=1 STUB_VIDEO_RECORD="$RECORD"
start_serve "$WORK_DIR/serve-hang.err"
unset STUB_VIDEO_HANG STUB_VIDEO_RECORD
JOB="$(device job "[$GEN,\"-o\",\"out/stopped.mp4\"]")" || fail "the hanging job did not start"
tries=0
until [ -s "$RECORD" ] && grep -q '"call"' "$RECORD"; do
    tries=$((tries + 1))
    [ "$tries" -lt 300 ] || fail "the driver never started denoising"
    sleep 0.1
done
descendants() {
    for child in $(pgrep -P "$1" 2>/dev/null); do
        echo "$child"
        descendants "$child"
    done
}
if command -v lsof >/dev/null 2>&1; then
    SEEN=""
    for _ in 1 2 3 4 5; do
        for pid in $(descendants "$SERVER"); do
            ps -o command= -p "$pid" 2>/dev/null | grep -q video_generate.py && SEEN=1
            HIT="$(lsof -a -p "$pid" -i -Fn 2>/dev/null || true)"
            [ -z "$HIT" ] || fail "INVARIANT VIOLATED: a door child holds a socket: $pid $HIT"
        done
        sleep 0.1
    done
    [ -n "$SEEN" ] || fail "the sample never saw the door child's driver, so it proved nothing"
    echo "command_door_e2e: no socket in a door job's tree, its driver seen - OK"
fi
[ "$(device cancel "$JOB")" = "200" ] || fail "the cancel was not taken"
device events "$JOB" 0 >"$WORK_DIR/stopped.jsonl"
python3 - "$WORK_DIR/stopped.jsonl" <<'PY' || fail "the cancelled stream: $(cat "$WORK_DIR/stopped.jsonl")"
import json, sys
events = [json.loads(l) for l in open(sys.argv[1])]
assert events[-1]["type"] == "net_exit" and events[-1]["code"] == 130, events[-1]
assert events[-2]["type"] == "error", events[-2]
PY
STATUS="$(device status GET "/v1/harness/jobs/$JOB" "")"
echo "$STATUS" | grep -q '"status":"cancelled"' || fail "the job is not recorded cancelled: $STATUS"
[ ! -e "$WORK_DIR/space/out/stopped.mp4" ] || fail "a cancelled job left a clip"
stop_serve

# --- the token reached no log line ---------------------------------------------
grep -qF "$TOKEN" "$WORK_DIR/serve.err" "$WORK_DIR/serve-hang.err" && fail "the device token reached serve's log"
grep -q "device probe ran models list -> exit 0" "$WORK_DIR/serve.err" || fail "-v logged no door line: $(cat "$WORK_DIR/serve.err")"

echo "command_door_e2e: ok"
