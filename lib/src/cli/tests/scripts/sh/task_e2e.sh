#!/usr/bin/env bash
# The task runner (27h) on the real binary, against scripted mocks, with no
# input after the command is typed:
#
#   * the full cycle -- goal, plan, an incomplete round, the corrective round
#     naming what failed, done, exit 0 -- and the ledger's transition
#     sequence, one transition at a time;
#   * `task status` (the plan, the rounds used, each check's state, the
#     conversation) and `task list` (each task's outcome);
#   * an `ask`-level tool denied with nobody present, the denial the tool's
#     result and the turn going on, recorded in the ledger -- and nothing
#     prompting: stdin is a pipe held open, so a prompt would hang;
#   * the budget and the breaker each ending with an honest status that names
#     the unpassed checks, never a claimed success;
#   * the lock refusing a second `task run` while one is live, naming it;
#   * a task killed mid-round resumed from the ledger to done, the
#     conversation one session with no turn said twice;
#   * `task cancel` ending a running task's turn through the loop's
#     cancellation, and `task halt` stopping one when its round ends;
#   * `chats delete` refused on a live task's conversation, allowed once the
#     task is cancelled; and the task ids offered by completion;
#   * a `task cancel` or `task halt` sent while a resume is still starting --
#     its MCP server connecting -- kept and honoured before any round; and a
#     new run stopped in its setup and killed there leaving no problem for
#     `task list`, before the next run or after it (57u);
#   * the autonomy policy (27i): a write granted with `--allow` run with
#     nothing prompting, the grant and its use with its target in the ledger
#     and `task status`; a question answered by `--on-question answer:` to
#     done, the question and the answer recorded -- and without it, the task
#     failing naming the question; a grant wider than the config or the
#     agent refused at `task run` naming the rule, with no task made; and the
#     repeatable flags taken whole;
#   * the surfaces (27j): a task run under `--output-format stream-json`
#     emitting its lifecycle around the turns' own events -- every stdout line
#     JSON, the `task_started` history and one event per transition after it
#     equal to the ledger's transition sequence, one for one, the grant's use
#     a `task_grant`, and the task's state rebuilt by a driver from the stream
#     alone equal to `task status --output-format json`, which `task_finished`
#     carries; `task list --output-format json` naming the same tasks as the
#     human list; and a halted task resumed in machine mode opening with
#     `task_started`, `resumed: true` and its whole history.
#   * the event log and the served task (59e): the log beside the ledger equal
#     to the machine-mode stream byte for byte, and `task attach` replaying it
#     from a cursor with `seq` into the same reconstruction; a local driver
#     that closes its pipe mid-run still ending the run, interrupted, as
#     today; and under `serve`, a task a paired device starts through the
#     command door running on after the device's connection follows three
#     lines and drops, a second connection attaching from its cursor to
#     exactly the rest, ending at `task_finished` with the status's view; a
#     halt sent through the door taken, and the resume run to done.
#
# Recall is off in the config so no summary spends a scripted turn. POSIX
# only, like the other .sh checks here (CLAUDE.md -> Platforms).

set -uo pipefail

APOGEE_BIN="${1:?usage: task_e2e.sh <apogee-binary> <work-dir>}"
WORK_DIR="${2:?usage: task_e2e.sh <apogee-binary> <work-dir>}"

. "$(dirname "$0")/sandbox.sh"
WORK_DIR="$(sandbox_dir "$WORK_DIR")"
mkdir -p "$WORK_DIR/scripts" "$WORK_DIR/project"
export APOGEE_HOME="$WORK_DIR/home"
export HOME="$WORK_DIR"
trap 'rm -rf "$WORK_DIR"' EXIT
cd "$WORK_DIR/project" || exit 1

fail() { echo "task: $*" >&2; exit 1; }

script() {  # script <backend> <json turns>
    printf '{"turns": [%s]}\n' "$2" > "$WORK_DIR/scripts/$1.json"
}

for name in cycle denied granted asked machine stalled killed cancelled halted served; do
    script "$name" '{"text": "placeholder"}'
done
mkdir -p "$APOGEE_HOME/config"
{
    echo "backends:"
    for name in cycle denied granted asked machine stalled killed cancelled halted served; do
        echo "  $name:"
        echo "    type: mock"
        echo "    model_path: $WORK_DIR/scripts/$name.json"
    done
    echo "models:"
    echo "  default: cycle"
    echo "memory:"
    echo "  recall: false"
} > "$APOGEE_HOME/config/config.yaml"
# A YAML config written by hand, named as the file to read (28i): the compat
# read under test, and no notice -- the user named the file.
export APOGEE_CONFIG="$APOGEE_HOME/config/config.yaml"
"$APOGEE_BIN" check --fix </dev/null >"$WORK_DIR/fix.txt" 2>&1 || fail "check --fix: $(cat "$WORK_DIR/fix.txt")"

# The newest task's id, and a field of a task's ledger.
newest() { "$APOGEE_BIN" task list </dev/null 2>/dev/null | head -n 1 | cut -d' ' -f1; }
ledger() { echo "$APOGEE_HOME/tasks/$1/task.json"; }
field() {  # field <task> <python expression over t>
    python3 -c "import json,sys; t=json.load(open(sys.argv[1])); print($2)" "$(ledger "$1")"
}
wait_for() {  # wait_for <task-or-glob> <grep pattern>: up to 20 s
    local i
    for i in $(seq 1 200); do
        grep -q "$2" $(ledger "$1") 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}
session_of() { echo "$APOGEE_HOME/sessions/$(field "$1" "t['session_id']").json"; }
# What a driver checks of a machine-mode task stream (27j): every line JSON,
# `session` first, the history `task_started` carries then one event per
# transition equal to the ledger's sequence from <first> on, and the state a
# driver rebuilds from the events alone equal to the status document.
#   stream_check <stream.jsonl> <ledger> <status.json> <resumed: 0|1>
stream_check() {
    python3 - "$@" <<'EOF'
import json, sys
lines = open(sys.argv[1]).read().splitlines()
events = [json.loads(line) for line in lines]   # every line on stdout is JSON
ledger = json.load(open(sys.argv[2]))
status = json.load(open(sys.argv[3]))
resumed = sys.argv[4] == "1"
assert events and events[0]["type"] == "session", events[:1]
lifecycle = [e for e in events if e["type"].startswith("task_") and e["type"] != "task_grant"]
assert lifecycle[0]["type"] == "task_started", lifecycle[0]
assert lifecycle[0]["resumed"] is resumed, lifecycle[0]
assert all(e["task_id"] == ledger["id"] for e in lifecycle)
seen = lifecycle[0]["history"] + [e["transition"] for e in lifecycle]
assert seen == ledger["transitions"], (seen, ledger["transitions"])
assert lifecycle[-1]["type"] == "task_finished" and lifecycle[-1]["task"] == status
# A driver's reconstruction, from task_started's view and the events alone.
state = None
for e in events:
    if e["type"] == "task_started":
        state = e["task"]
    if state is None or e not in lifecycle:
        continue
    t = e["transition"]
    state["status"], state["updated_at"] = t["status"], t["at"]
    turn = e.get("round")
    if isinstance(turn, dict):
        state["turns"] = [x for x in state["turns"] if x["round"] != turn["round"]] + [turn]
        state["turns"].sort(key=lambda x: x["round"])
        if t["event"] == "round_ended" and turn["outcome"] == "completed":
            state["self_report"] = turn["self_report"]
    if "plan" in e:
        state["plan"] = e["plan"]
    if "checks" in e:
        state["checks"], state["rounds_used"] = e["checks"], e["rounds_used"]
    if e["type"] == "task_finished":
        state["reason"] = e["reason"]
    if state["status"] not in ("planning", "running"):
        state["process"], state["interrupted"] = None, False
assert state == status, (state, status)
EOF
}
started_after() {  # started_after <previous newest>: the task a background run made
    local i id
    for i in $(seq 1 200); do
        id=$(newest)
        [ -n "$id" ] && [ "$id" != "$1" ] && { echo "$id"; return 0; }
        sleep 0.1
    done
    return 1
}

# --- the full cycle ----------------------------------------------------------
script cycle '{"text": "1. Work out the answer.\n2. Say it."},
              {"text": "Still working it out.\nTASK STATUS: NOT DONE"},
              {"text": "It is 42.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task run "Find the answer" --require 42 </dev/null >"$WORK_DIR/cycle.txt" 2>&1 \
    || fail "the cycle did not finish done: $(cat "$WORK_DIR/cycle.txt")"
CYCLE=$(newest)
[ -n "$CYCLE" ] || fail "no task listed after the cycle"
grep -q "task $CYCLE done -- every check passed and the model reported the task done, in 2 of 8 rounds" \
    "$WORK_DIR/cycle.txt" || fail "the cycle's outcome line: $(cat "$WORK_DIR/cycle.txt")"
SEQUENCE=$(field "$CYCLE" "' '.join(x['event'] + ('@' + str(x['round']) if x.get('round') else '') + ':' + x['status'] for x in t['transitions'])")
EXPECTED="created:planning started:planning plan_started:planning plan_recorded:running round_started@1:running round_ended@1:running round_started@2:running round_ended@2:done finished:done"
[ "$SEQUENCE" = "$EXPECTED" ] || fail "the ledger's transitions:
  got      $SEQUENCE
  expected $EXPECTED"
[ "$(field "$CYCLE" "t['plan']")" = "1. Work out the answer.
2. Say it." ] || fail "the plan was not recorded: $(field "$CYCLE" "t['plan']")"
# The corrective round named what failed, in the conversation itself.
SESSION=$(session_of "$CYCLE")
python3 - "$SESSION" "$CYCLE" <<'EOF' || fail "the conversation is not the task's three turns"
import json, sys
s = json.load(open(sys.argv[1]))
assert s["task"] == sys.argv[2], s.get("task")
users = [m["content"] for m in s["messages"] if m["role"] == "user"]
assert s["turns"] == 3 and len(users) == 3, (s["turns"], len(users))
assert users[0].startswith("Task: Find the answer"), users[0]
assert users[1].startswith("Round 1 of 8: carry out your plan now."), users[1]
assert users[2].startswith("Round 2 of 8. The task is not done"), users[2]
assert '- FAILED: the answer contains "42" -- not in the answer' in users[2], users[2]
EOF

# --- status and list ---------------------------------------------------------
STATUS=$("$APOGEE_BIN" task status "$CYCLE" </dev/null 2>&1) || fail "task status: $STATUS"
for want in "task $CYCLE  done" "conversation:  $(field "$CYCLE" "t['session_id']")" \
    "rounds:        2 of 8 used" "[x] the answer contains \"42\" -- found in the answer" \
    "[x] the model reports the task done" "  1. Work out the answer."; do
    echo "$STATUS" | grep -qF -- "$want" || fail "task status lacks '$want':
$STATUS"
done

# --- an ask-level tool, unattended: denied, recorded, nothing prompts ---------
script denied '{"text": "1. Write the report."},
               {"text": "", "tool_calls": [{"name": "write_file", "arguments": {"path": "report.txt", "content": "the report"}}]},
               {"text": "The write came back: {{last_tool_result}}\nTASK STATUS: DONE"}'
START=$SECONDS
# stdin a pipe held open for a minute: a prompt would wait on it.
mkfifo "$WORK_DIR/stdin.fifo" || fail "mkfifo"
sleep 60 >"$WORK_DIR/stdin.fifo" 2>/dev/null &
HOLDER=$!
"$APOGEE_BIN" task run "Write the report" -m denied --tools --rounds 1 \
    --require-file report.txt <"$WORK_DIR/stdin.fifo" >"$WORK_DIR/denied.txt" 2>&1
CODE=$?
kill "$HOLDER" 2>/dev/null
wait "$HOLDER" 2>/dev/null
[ "$CODE" = 1 ] || fail "a task that cannot pass exited $CODE: $(cat "$WORK_DIR/denied.txt")"
[ $((SECONDS - START)) -lt 30 ] || fail "the denied task waited on its input"
[ -e report.txt ] && fail "a denied write wrote report.txt"
DENIED=$(newest)
grep -q "\[task\] denied: write_file on report.txt -- nobody is present to allow it" \
    "$WORK_DIR/denied.txt" || fail "the denial was not said: $(cat "$WORK_DIR/denied.txt")"
grep -q "The write came back: Error: the user denied permission to run 'write_file'" \
    "$WORK_DIR/denied.txt" || fail "the denial was not the tool's result, the turn going on"
grep -qi "\[y\]es" "$WORK_DIR/denied.txt" && fail "the task prompted"
[ "$(field "$DENIED" "t['rounds'][-1]['denied']")" = "[{'by': 'nobody', 'target': 'report.txt', 'tool': 'write_file'}]" ] \
    || fail "the ledger does not record the denial: $(field "$DENIED" "t['rounds'][-1]")"
# The budget: an honest status naming the check -- the model's own "done"
# claimed nothing.
[ "$(field "$DENIED" "t['status']")" = exhausted ] || fail "the denied task is not exhausted"
field "$DENIED" "t['reason']" | grep "the round budget (1) is spent and the task is not done -- not passed: the file .*report.txt exists and is not empty (no such file)" >/dev/null \
    || fail "exhaustion does not name the check: $(field "$DENIED" "t['reason']")"
"$APOGEE_BIN" task status "$DENIED" </dev/null 2>&1 | grep "round 1: write_file on report.txt" >/dev/null \
    || fail "task status does not show the denial"

# --- 27i: a granted write runs unprompted, recorded with its target -------------
script granted '{"text": "1. Write the report."},
                {"text": "", "tool_calls": [{"name": "write_file", "arguments": {"path": "granted.txt", "content": "the report"}}]},
                {"text": "The write came back: {{last_tool_result}}\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task run "Write the granted report" -m granted --tools --allow write_file \
    --rounds 1 --require-file granted.txt </dev/null >"$WORK_DIR/granted.out" 2>&1 \
    || fail "the granted task did not finish done: $(cat "$WORK_DIR/granted.out")"
[ -s granted.txt ] || fail "the granted write wrote nothing"
grep -qi "\[y\]es" "$WORK_DIR/granted.out" && fail "the granted task prompted"
grep -q "\[task\] write_file on granted.txt -- allowed by this task's grant" "$WORK_DIR/granted.out" \
    || fail "the grant's use was not said: $(cat "$WORK_DIR/granted.out")"
GRANTED=$(newest)
[ "$(field "$GRANTED" "t['policy']['grants']")" = "['write_file']" ] \
    || fail "the ledger does not record the grant: $(field "$GRANTED" "t['policy']")"
[ "$(field "$GRANTED" "t['rounds'][-1]['allowed']")" = "[{'by': 'grant', 'target': 'granted.txt', 'tool': 'write_file'}]" ] \
    || fail "the ledger does not record the grant's use: $(field "$GRANTED" "t['rounds'][-1]")"
STATUS=$("$APOGEE_BIN" task status "$GRANTED" </dev/null 2>&1)
for want in "grants:        write_file" "allowed:" "  round 1: write_file on granted.txt -- this task's grant"; do
    echo "$STATUS" | grep -qF -- "$want" || fail "task status lacks '$want':
$STATUS"
done

# --- 27i: a declared answer, consumed and recorded; without it, a failure ----------
ASK='{"text": "1. Ask which colour."},
     {"text": "", "tool_calls": [{"name": "ask_user", "arguments": {"questions": [{"header": "Colour", "question": "Which colour?", "options": [{"label": "Red"}, {"label": "Green"}]}]}}]},
     {"text": "Told: {{last_tool_result}}\nTASK STATUS: DONE"}'
script asked "$ASK"
"$APOGEE_BIN" task run "Pick a colour" -m asked --tools --on-question 'answer:"blue"' --require blue \
    </dev/null >"$WORK_DIR/asked.out" 2>&1 \
    || fail "the question-asking task did not finish done: $(cat "$WORK_DIR/asked.out")"
ASKED=$(newest)
[ "$(field "$ASKED" "t['rounds'][-1]['answered']")" = "[{'answer': 'blue', 'by': 'declared', 'question': 'Which colour?'}]" ] \
    || fail "the ledger does not record the answered question: $(field "$ASKED" "t['rounds'][-1]")"
grep -q "\[task\] a question answered with the declared answer: Which colour?" "$WORK_DIR/asked.out" \
    || fail "the answered question was not said: $(cat "$WORK_DIR/asked.out")"
STATUS=$("$APOGEE_BIN" task status "$ASKED" </dev/null 2>&1)
for want in 'on question:   answer "blue" -- every question gets this declared answer' \
    'round 1: Which colour? -- "blue", the declared answer'; do
    echo "$STATUS" | grep -qF -- "$want" || fail "task status lacks '$want':
$STATUS"
done
script asked "$ASK"
"$APOGEE_BIN" task run "Pick a colour" -m asked --tools --require blue \
    </dev/null >"$WORK_DIR/unasked.out" 2>&1 && fail "a question nobody answered ended done"
UNASKED=$(newest)
[ "$(field "$UNASKED" "t['status']")" = failed ] || fail "the unanswered task did not fail"
[ "$(field "$UNASKED" "t['reason']")" = "round 1: the model asked a question and no one is present to answer it: Which colour?" ] \
    || fail "the failure does not name the question: $(field "$UNASKED" "t['reason']")"

# --- 27i: a grant wider than the config or the agent is refused, naming the rule ----
printf 'permissions:\n  delete_file: deny\n' >>"$APOGEE_HOME/config/config.yaml"
BEFORE=$(newest)
"$APOGEE_BIN" task run "Delete it" -m granted --tools --allow delete_file </dev/null \
    >"$WORK_DIR/wide.out" 2>&1 && fail "a grant the config denies ran"
grep -q "\-\-allow delete_file: the config says permissions.delete_file: deny -- a task's grant is never wider than the config" \
    "$WORK_DIR/wide.out" || fail "the config's refusal: $(cat "$WORK_DIR/wide.out")"
"$APOGEE_BIN" task run "Write it" -m granted --tools --agent security-review --allow write_file \
    </dev/null >"$WORK_DIR/wide.out" 2>&1 && fail "a grant the agent does not allow ran"
grep -q "the agent 'security-review' runs with tools: read-only, which leaves out write_file -- a task's grant is never wider than its agent's policy" \
    "$WORK_DIR/wide.out" || fail "the agent's refusal: $(cat "$WORK_DIR/wide.out")"
[ "$(newest)" = "$BEFORE" ] || fail "a refused grant made a task"

# --- 27j: machine mode -- the task's lifecycle on stdout, one event per transition ---
script machine '{"text": "1. Write the report.\n2. Say 42."},
                {"text": "", "tool_calls": [{"name": "write_file", "arguments": {"path": "machine.txt", "content": "the report"}}]},
                {"text": "Not yet.\nTASK STATUS: NOT DONE"},
                {"text": "It is 42.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task run "Write and say" -m machine --tools --allow write_file --require 42 \
    --output-format stream-json </dev/null >"$WORK_DIR/machine.jsonl" 2>"$WORK_DIR/machine.err" \
    || fail "the machine-mode task did not finish done: $(cat "$WORK_DIR/machine.err")"
MACHINE=$(newest)
grep -q "task $MACHINE done" "$WORK_DIR/machine.err" || fail "the outcome did not go to stderr"
grep -q '\[task\]' "$WORK_DIR/machine.jsonl" && fail "a person's line reached machine mode's stdout"
"$APOGEE_BIN" task status "$MACHINE" --output-format json </dev/null >"$WORK_DIR/machine-status.json" \
    2>"$WORK_DIR/machine-status.err" || fail "task status --output-format json: $(cat "$WORK_DIR/machine-status.err")"
[ -s "$WORK_DIR/machine-status.err" ] && fail "task status --output-format json wrote to stderr"
stream_check "$WORK_DIR/machine.jsonl" "$(ledger "$MACHINE")" "$WORK_DIR/machine-status.json" 0 \
    || fail "the machine-mode stream does not match the ledger"
python3 - "$WORK_DIR/machine.jsonl" "$MACHINE" <<'EOF' || fail "the stream's turns or grant"
import json, sys
events = [json.loads(line) for line in open(sys.argv[1])]
kinds = [e["type"] for e in events]
# Three turns -- the plan and two rounds -- each ended in its result.
assert kinds.count("result") == 3, kinds
assert "answer_delta" in kinds, kinds
grants = [e for e in events if e["type"] == "task_grant"]
assert grants == [{"type": "task_grant", "task_id": sys.argv[2], "round": 1,
                   "tool": "write_file", "target": "machine.txt", "by": "grant"}], grants
# The grant's event before the round it was used in ended.
ended = next(i for i, e in enumerate(events) if e["type"] == "task_round"
             and e["transition"]["event"] == "round_ended")
assert kinds.index("task_grant") < ended
EOF
# --- 59e: the event log is the stream, and task attach replays it -------------
cmp -s "$WORK_DIR/machine.jsonl" "$APOGEE_HOME/tasks/$MACHINE/events.jsonl" \
    || fail "the event log is not the stream, byte for byte"
grep -q '"seq"' "$WORK_DIR/machine.jsonl" && fail "the run's stdout carries seq"
"$APOGEE_BIN" task attach "$MACHINE" --after 2 </dev/null >"$WORK_DIR/attach.jsonl" 2>"$WORK_DIR/attach.err" \
    || fail "task attach: $(cat "$WORK_DIR/attach.err")"
python3 - "$WORK_DIR/attach.jsonl" "$WORK_DIR/machine.jsonl" "$MACHINE" <<'EOF' || fail "task attach's replay"
import json, sys
attached = [json.loads(line) for line in open(sys.argv[1])]
stream = [json.loads(line) for line in open(sys.argv[2])]
first = attached[0]
assert first["type"] == "task_attached" and first["task_id"] == sys.argv[3], first
assert first["after"] == 2 and first["live"] is False and first["last_seq"] == len(stream), first
rest = attached[1:]
assert [e.pop("seq") for e in rest] == list(range(3, len(stream) + 1))
assert rest == stream[2:], "the replay after 2 is not the stream's lines from 3"
EOF
"$APOGEE_BIN" task attach "$MACHINE" </dev/null | python3 -c '
import json, sys
for line in list(sys.stdin)[1:]:
    event = json.loads(line); event.pop("seq"); print(json.dumps(event))' >"$WORK_DIR/attach-stream.jsonl"
stream_check "$WORK_DIR/attach-stream.jsonl" "$(ledger "$MACHINE")" "$WORK_DIR/machine-status.json" 0 \
    || fail "task attach's stream does not rebuild the task"
"$APOGEE_BIN" task attach "$MACHINE" --after 999 </dev/null >/dev/null 2>"$WORK_DIR/attach.err" \
    && fail "a cursor past the end was taken"
grep -q "its last seq is" "$WORK_DIR/attach.err" || fail "the past-the-end refusal: $(cat "$WORK_DIR/attach.err")"

# The listing as a document: the human list's rows, newest first.
"$APOGEE_BIN" task list --output-format json </dev/null >"$WORK_DIR/list.json" 2>/dev/null \
    || fail "task list --output-format json"
"$APOGEE_BIN" task list </dev/null >"$WORK_DIR/list.txt" 2>/dev/null || fail "task list"
python3 - "$WORK_DIR/list.json" "$WORK_DIR/list.txt" <<'EOF' || fail "task list's document and rows differ"
import json, sys
document = json.load(open(sys.argv[1]))
rows = [line.split("  ")[:3] for line in open(sys.argv[2]).read().splitlines()]
assert document["object"] == "list" and document["total"] == len(document["data"])
assert [[d["id"], d["status"], "%d/%d rounds" % (d["rounds_used"], d["rounds_budget"])]
        for d in document["data"]] == rows, (document, rows)
EOF

# --- the breaker ----------------------------------------------------------------
script stalled '{"text": "1. Try."}, {"text": "No luck."}, {"text": "Still no luck."}'
"$APOGEE_BIN" task run "Find the word" -m stalled --require "eureka" --require "found" --rounds 5 \
    </dev/null >"$WORK_DIR/stalled.txt" 2>&1 && fail "a stalled task exited 0"
STALLED=$(newest)
[ "$(field "$STALLED" "t['status']")" = stalled ] || fail "the breaker did not trip: $(cat "$WORK_DIR/stalled.txt")"
grep -q "task $STALLED stalled -- no progress in 2 rounds -- no check newly passed and no new tool call ran -- not passed: the answer contains \"eureka\" (not in the answer); not passed: the answer contains \"found\" (not in the answer); not reported done by the model" \
    "$WORK_DIR/stalled.txt" || fail "the breaker's status: $(cat "$WORK_DIR/stalled.txt")"

LIST=$("$APOGEE_BIN" task list </dev/null 2>&1)
for want in "$CYCLE  done  2/8 rounds  Find the answer" "$DENIED  exhausted  1/1 rounds" \
    "$STALLED  stalled  2/5 rounds"; do
    echo "$LIST" | grep -qF -- "$want" || fail "task list lacks '$want':
$LIST"
done

# --- the lock, and a task killed mid-round ------------------------------------------
# A task's `interrupted` as its `task list --output-format json` row says it
# (M32), and its status document's, side by side: `true true`.
listed_and_status() {
    "$APOGEE_BIN" task list --output-format json </dev/null >"$WORK_DIR/row-list.json" 2>/dev/null \
        || return 1
    "$APOGEE_BIN" task status "$1" --output-format json </dev/null >"$WORK_DIR/row-status.json" \
        2>/dev/null || return 1
    python3 - "$WORK_DIR/row-list.json" "$WORK_DIR/row-status.json" "$1" <<'EOF'
import json, sys
rows = [r for r in json.load(open(sys.argv[1]))["data"] if r["id"] == sys.argv[3]]
status = json.load(open(sys.argv[2]))
print(" ".join(json.dumps(v) for v in (rows[0]["interrupted"] if rows else None,
                                        status["interrupted"])))
EOF
}
# Round 2 streams slowly: long enough to try a second run, then kill it.
script killed '{"text": "1. Answer."}, {"text": "Not yet.\nTASK STATUS: NOT DONE"},
               {"text": "This answer streams slowly and never finishes here.", "delay_ms": 400}'
BEFORE=$(newest)
"$APOGEE_BIN" task run "Answer slowly" -m killed --require 42 </dev/null >"$WORK_DIR/killed.txt" 2>&1 &
RUNNER=$!
KILLED=$(started_after "$BEFORE") || fail "the background task never started"
wait_for "$KILLED" '"round": 2' || fail "the slow task never reached round 2"
"$APOGEE_BIN" task run "A second task" </dev/null >"$WORK_DIR/second.txt" 2>&1 \
    && fail "a second task ran beside a live one"
grep -q "task $KILLED is running (process $RUNNER) -- one task runs at a time" "$WORK_DIR/second.txt" \
    || fail "the lock did not name the running task: $(cat "$WORK_DIR/second.txt")"
"$APOGEE_BIN" task status </dev/null 2>&1 | grep "task $KILLED  running (now, process $RUNNER)" >/dev/null \
    || fail "status does not show the running task"
[ "$(listed_and_status "$KILLED")" = "false false" ] \
    || fail "task list's row calls the running task interrupted: $(cat "$WORK_DIR/row-list.json")"
kill -9 "$RUNNER"
wait "$RUNNER" 2>/dev/null
"$APOGEE_BIN" task status "$KILLED" </dev/null 2>&1 | grep "running (interrupted -- its process is gone" >/dev/null \
    || fail "status does not say the killed task was interrupted"
# Its list row says so too, as its status document does (M32) -- still
# `running` by its ledger -- and no other row does.
[ "$(listed_and_status "$KILLED")" = "true true" ] \
    || fail "task list's row does not say the killed task was interrupted: $(cat "$WORK_DIR/row-list.json")"
python3 - "$WORK_DIR/row-list.json" "$KILLED" <<'EOF' || fail "task list's rows: $(cat "$WORK_DIR/row-list.json")"
import json, sys
for row in json.load(open(sys.argv[1]))["data"]:
    if row["id"] == sys.argv[2]:
        assert row["status"] == "running", row
    else:
        assert row["interrupted"] is False, row
EOF
# The next round's answer, as the restarted model gives it.
script killed '{"text": "It is 42.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task resume "$KILLED" </dev/null >"$WORK_DIR/resumed.txt" 2>&1 \
    || fail "the killed task did not resume to done: $(cat "$WORK_DIR/resumed.txt")"
[ "$(field "$KILLED" "t['status']")" = done ] || fail "the resumed task is not done"
[ "$(listed_and_status "$KILLED")" = "false false" ] \
    || fail "task list's row still calls the resumed task interrupted: $(cat "$WORK_DIR/row-list.json")"
python3 - "$(session_of "$KILLED")" <<'EOF' || fail "the resumed conversation said a turn twice"
import json, sys
s = json.load(open(sys.argv[1]))
users = [m["content"] for m in s["messages"] if m["role"] == "user"]
assert s["turns"] == 3, s["turns"]
assert len(users) == 3 and len(set(users)) == 3, users
assert users[2].startswith("Round 2 of 8."), users[2]
EOF
[ "$(field "$KILLED" "[x['event'] for x in t['transitions']].count('round_started')")" = 3 ] \
    || fail "round 2 was not started again after the kill"
[ "$(field "$KILLED" "'resumed' in [x['event'] for x in t['transitions']]")" = True ] \
    || fail "the resume is not in the ledger"

# --- task cancel: the running turn ends through the loop's cancellation ---------------
script cancelled '{"text": "1. Take a long time."},
                  {"text": "This answer streams slowly enough to be cancelled while it does.", "delay_ms": 300}'
BEFORE=$(newest)
"$APOGEE_BIN" task run "Take your time" -m cancelled --require 42 </dev/null >"$WORK_DIR/cancelled.txt" 2>&1 &
RUNNER=$!
CANCELLED=$(started_after "$BEFORE") || fail "the background task never started"
wait_for "$CANCELLED" '"round": 1' || fail "the task to cancel never reached round 1"
"$APOGEE_BIN" task cancel </dev/null >"$WORK_DIR/cancel.txt" 2>&1 || fail "task cancel: $(cat "$WORK_DIR/cancel.txt")"
grep -q "asked task $CANCELLED to cancel" "$WORK_DIR/cancel.txt" || fail "cancel did not ask the runner"
wait "$RUNNER"
CODE=$?
[ "$CODE" = 130 ] || fail "a cancelled task exited $CODE: $(cat "$WORK_DIR/cancelled.txt")"
[ "$(field "$CANCELLED" "t['reason']")" = "cancelled by 'apogee task cancel' during round 1" ] \
    || fail "the cancel's reason: $(field "$CANCELLED" "t['reason']")"
# The turn cut short left no trace: the conversation is the plan alone.
python3 -c "import json,sys; s=json.load(open(sys.argv[1])); assert s['turns']==1 and len(s['messages'])==2, s" \
    "$(session_of "$CANCELLED")" || fail "a cancelled turn was left in the conversation"
"$APOGEE_BIN" chats delete "$(field "$CANCELLED" "t['session_id']")" </dev/null >/dev/null 2>&1 \
    || fail "a cancelled task's conversation could not be deleted"

# --- task halt: stopped when its round ends; a live task's chat kept --------------------
script halted '{"text": "1. Answer."},
               {"text": "Round one streams slowly, and ends.\nTASK STATUS: NOT DONE", "delay_ms": 200}'
BEFORE=$(newest)
"$APOGEE_BIN" task run "Answer when asked" -m halted --require 42 </dev/null >"$WORK_DIR/halted.txt" 2>&1 &
RUNNER=$!
HALTED=$(started_after "$BEFORE") || fail "the background task never started"
wait_for "$HALTED" '"round": 1' || fail "the task to halt never reached round 1"
"$APOGEE_BIN" task halt "$HALTED" </dev/null >"$WORK_DIR/halt.txt" 2>&1 || fail "task halt: $(cat "$WORK_DIR/halt.txt")"
wait "$RUNNER"
[ "$(field "$HALTED" "t['status']")" = halted ] || fail "the task did not halt: $(cat "$WORK_DIR/halted.txt")"
[ "$(field "$HALTED" "t['reason']")" = "halted by 'apogee task halt' after round 1" ] \
    || fail "the halt's reason: $(field "$HALTED" "t['reason']")"
HALTED_CHAT=$(field "$HALTED" "t['session_id']")
"$APOGEE_BIN" chats delete "$HALTED_CHAT" </dev/null >"$WORK_DIR/delete.txt" 2>&1 \
    && fail "a live task's conversation was deleted"
grep -q "is the conversation of task $HALTED, which is halted" "$WORK_DIR/delete.txt" \
    || fail "chats delete did not name the task: $(cat "$WORK_DIR/delete.txt")"
# Resumed in machine mode (27j): the stream opens with task_started, resumed,
# carrying everything the ledger held before -- a reconnecting front-end
# needs no other source.
script halted '{"text": "It is 42.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task resume "$HALTED" --output-format stream-json </dev/null \
    >"$WORK_DIR/unhalted.jsonl" 2>"$WORK_DIR/unhalted.txt" \
    || fail "the halted task did not resume to done: $(cat "$WORK_DIR/unhalted.txt")"
"$APOGEE_BIN" task status "$HALTED" --output-format json </dev/null >"$WORK_DIR/unhalted-status.json" \
    2>/dev/null || fail "task status --output-format json of the resumed task"
stream_check "$WORK_DIR/unhalted.jsonl" "$(ledger "$HALTED")" "$WORK_DIR/unhalted-status.json" 1 \
    || fail "the resumed task's stream does not open with its whole history"

# --- 57u: a stop sent while a resume starts is kept, before any model call ------------
# The sweep's probe: a task failed on a question, its config given an MCP
# server that takes six seconds to fail, `task resume` in the background and
# the stop sent 1.5 s into its setup -- while the lock already names the task
# and the runner has not begun. Once acknowledged with exit 0 and then
# cleared by the very run it was for; now the run ends before any round.
"$APOGEE_BIN" mcp create slow --command /bin/sh --args -c 'sleep 6' </dev/null >"$WORK_DIR/slow.txt" 2>&1 \
    || fail "mcp create slow: $(cat "$WORK_DIR/slow.txt")"
turns_of() { python3 -c "import json,sys; print(json.load(open(sys.argv[1]))['turns'])" "$(session_of "$1")"; }
stop_during_setup() {  # stop_during_setup <halt|cancel> <exit code> <status> <reason>
    local verb=$1 want_code=$2 want_status=$3 want_reason=$4 runner code i
    local rounds turns
    rounds=$(field "$UNASKED" "[x['event'] for x in t['transitions']].count('round_started')")
    turns=$(turns_of "$UNASKED")
    "$APOGEE_BIN" task resume "$UNASKED" </dev/null >"$WORK_DIR/setup-$verb.txt" 2>&1 &
    runner=$!
    for i in $(seq 1 200); do
        grep -q "$UNASKED" "$APOGEE_HOME/tasks/task.lock" 2>/dev/null && break
        sleep 0.1
    done
    sleep 1.5
    # Still starting: the ledger has not moved past how it last stopped.
    [ "$(field "$UNASKED" "t['transitions'][-1]['event']")" = finished ] \
        || fail "the resume began before the $verb was sent -- not its setup: $(cat "$WORK_DIR/setup-$verb.txt")"
    "$APOGEE_BIN" task "$verb" "$UNASKED" </dev/null >"$WORK_DIR/setup-$verb-stop.txt" 2>&1 \
        || fail "task $verb during a resume's setup: $(cat "$WORK_DIR/setup-$verb-stop.txt")"
    grep -q "asked task $UNASKED to $verb" "$WORK_DIR/setup-$verb-stop.txt" \
        || fail "task $verb did not ask the starting run: $(cat "$WORK_DIR/setup-$verb-stop.txt")"
    wait "$runner"
    code=$?
    [ "$code" = "$want_code" ] || fail "a resume stopped by $verb in its setup exited $code: $(cat "$WORK_DIR/setup-$verb.txt")"
    [ "$(field "$UNASKED" "t['status']")" = "$want_status" ] \
        || fail "the $verb was not kept: $(cat "$WORK_DIR/setup-$verb.txt")"
    [ "$(field "$UNASKED" "t['reason']")" = "$want_reason" ] \
        || fail "the $verb's reason: $(field "$UNASKED" "t['reason']")"
    # No round run and no model call: the ledger and the conversation as they were.
    [ "$(field "$UNASKED" "[x['event'] for x in t['transitions']].count('round_started')")" = "$rounds" ] \
        || fail "a round ran after the $verb"
    [ "$(turns_of "$UNASKED")" = "$turns" ] || fail "a turn ran after the $verb"
    [ ! -e "$APOGEE_HOME/tasks/$UNASKED/request" ] || fail "the $verb's request was left standing"
}
stop_during_setup cancel 130 cancelled "cancelled by 'apogee task cancel' before round 1"
stop_during_setup halt 1 halted "halted by 'apogee task halt' before round 1"
# A new run stopped in its setup and then killed there, before its signal
# handlers are up -- the person giving up on the 20 s connect: what is left is
# the stop it never read, which `task list` passes over (never `no task
# '<id>'`, ids being never reused) and the next run's lock takes away.
"$APOGEE_BIN" task run "Never started" --tools </dev/null >"$WORK_DIR/setup-killed.txt" 2>&1 &
RUNNER=$!
SETUP_KILLED=""
for i in $(seq 1 200); do
    [ "$(sed -n 1p "$APOGEE_HOME/tasks/task.lock" 2>/dev/null)" = "$RUNNER" ] \
        && SETUP_KILLED=$(sed -n 2p "$APOGEE_HOME/tasks/task.lock") && break
    sleep 0.1
done
[ -n "$SETUP_KILLED" ] || fail "the run to kill never took its lock: $(cat "$WORK_DIR/setup-killed.txt")"
[ ! -e "$(ledger "$SETUP_KILLED")" ] || fail "the run to kill was past its setup"
"$APOGEE_BIN" task cancel "$SETUP_KILLED" </dev/null >"$WORK_DIR/setup-killed-stop.txt" 2>&1 \
    || fail "task cancel during a new run's setup: $(cat "$WORK_DIR/setup-killed-stop.txt")"
grep -q "asked task $SETUP_KILLED to cancel: it stops before it starts" "$WORK_DIR/setup-killed-stop.txt" \
    || fail "task cancel did not ask the starting run: $(cat "$WORK_DIR/setup-killed-stop.txt")"
kill -TERM "$RUNNER"
wait "$RUNNER"
CODE=$?
[ "$CODE" = 143 ] || fail "a run killed in its setup exited $CODE: $(cat "$WORK_DIR/setup-killed.txt")"
# Since 63e the run's writer lock sits in the task's folder too, and a run
# killed before its handlers are up leaves it -- naming the dead run, so stale.
[ "$(ls "$APOGEE_HOME/tasks/$SETUP_KILLED" | tr '\n' ' ')" = "request run.lock " ] \
    || fail "the killed run's directory is not its unread stop and dead lock alone: $(ls -A "$APOGEE_HOME/tasks/$SETUP_KILLED")"
[ "$(sed -n 1p "$APOGEE_HOME/tasks/$SETUP_KILLED/run.lock")" = "$RUNNER" ] \
    || fail "the killed run's writer lock does not name it: $(cat "$APOGEE_HOME/tasks/$SETUP_KILLED/run.lock")"
"$APOGEE_BIN" task list </dev/null >"$WORK_DIR/setup-killed-list.txt" 2>&1 \
    || fail "task list after a run killed in its setup: $(cat "$WORK_DIR/setup-killed-list.txt")"
grep -q "$SETUP_KILLED" "$WORK_DIR/setup-killed-list.txt" \
    && fail "task list names the run killed in its setup: $(cat "$WORK_DIR/setup-killed-list.txt")"
grep -q "skipped" "$WORK_DIR/setup-killed-list.txt" \
    && fail "task list found a problem: $(cat "$WORK_DIR/setup-killed-list.txt")"
"$APOGEE_BIN" mcp disable slow </dev/null >/dev/null 2>&1 || fail "mcp disable slow"
# The next run takes the dead holder's lock over and leaves the unread stop
# be -- its id is never minted again, so a run in the same second lists in
# turn -- and `task list` stays quiet.
script killed '{"text": "1. Answer."}, {"text": "It is 42.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task run "Answer after the kill" -m killed --require 42 </dev/null >"$WORK_DIR/after-kill.txt" 2>&1 \
    || fail "the run after the kill: $(cat "$WORK_DIR/after-kill.txt")"
AFTER_KILL=$(newest)
[ "$AFTER_KILL" != "$SETUP_KILLED" ] && [ "$(field "$AFTER_KILL" "t['goal']")" = "Answer after the kill" ] \
    || fail "the run after the kill is not the newest task: $AFTER_KILL"
"$APOGEE_BIN" task list </dev/null 2>&1 | grep -q "skipped" \
    && fail "task list found a problem after the next run: $("$APOGEE_BIN" task list </dev/null 2>&1)"

# --- completion offers the tasks -----------------------------------------------------
OFFERED=$("$APOGEE_BIN" __complete task status "" </dev/null 2>/dev/null)
echo "$OFFERED" | grep -q "$CYCLE" || fail "task ids are not offered: $OFFERED"
# A finished task is nothing to halt, cancel or resume, so none offers it.
for verb in halt cancel resume; do
    OFFERED=$("$APOGEE_BIN" __complete task "$verb" "" </dev/null 2>/dev/null)
    echo "$OFFERED" | grep -q "$HALTED" && fail "task $verb offers the finished $HALTED: $OFFERED"
done
# Resume offers the stalled task in the folder it was started in, and
# nothing from any other folder -- where resume would refuse it.
OFFERED=$("$APOGEE_BIN" __complete task resume "" </dev/null 2>/dev/null)
echo "$OFFERED" | grep -q "$STALLED" || fail "task resume does not offer $STALLED: $OFFERED"
OFFERED=$(cd "$WORK_DIR" && "$APOGEE_BIN" __complete task resume "" </dev/null 2>/dev/null)
[ -z "$OFFERED" ] || fail "task resume offers tasks started in another folder: $OFFERED"

# --- Recipes (40c): seeded, listed, run as the hand-typed twin, completed ------
for recipe in digest-folder changelog-draft capture-decisions; do
    [ -f "$APOGEE_HOME/recipes/$recipe.yaml" ] || fail "the recipe $recipe was not seeded"
done
LIST=$("$APOGEE_BIN" task recipes </dev/null 2>&1) || fail "task recipes: $LIST"
for recipe in digest-folder changelog-draft capture-decisions; do
    echo "$LIST" | grep -Eq "^$recipe +seeded +yes " || fail "task recipes: $recipe is not listed as seeded: $LIST"
done
"$APOGEE_BIN" task recipes --output-format json </dev/null | python3 -c 'import json, sys; d = json.load(sys.stdin); assert d["object"] == "list" and len(d["data"]) == 3, d' ||
    fail "task recipes --output-format json"
script cycle '{"text": "1. Draft it."}, {"text": "## Unreleased\n### Added\n- Recipes.\nTASK STATUS: DONE"}'
"$APOGEE_BIN" task run --recipe changelog-draft --input "feat: recipes" </dev/null >"$WORK_DIR/out.txt" 2>"$WORK_DIR/err.txt" ||
    fail "task run --recipe: $(cat "$WORK_DIR/err.txt")"
RECIPE_TASK=$(newest)
[ "$(field "$RECIPE_TASK" "t['status']")" = "done" ] || fail "the recipe's task did not finish done"
[ "$(field "$RECIPE_TASK" "t['recipe']")" = "changelog-draft" ] || fail "the ledger does not name its recipe"
[ "$(field "$RECIPE_TASK" "t['checks'][0]['value']")" = "## Unreleased" ] || fail "the recipe's check was not attached"
# On a pipe a suggested grant is said and never given.
"$APOGEE_BIN" task run --recipe digest-folder --input docs --rounds 1 </dev/null >/dev/null 2>"$WORK_DIR/err.txt"
grep -q "digest-folder suggests --allow write_file -- not granted" "$WORK_DIR/err.txt" ||
    fail "a suggested grant was not said: $(cat "$WORK_DIR/err.txt")"
[ "$(field "$(newest)" "t['policy'].get('grants', [])")" = "[]" ] || fail "a suggested grant was given with nobody to say yes"
OFFERED=$("$APOGEE_BIN" __complete task run --recipe "" </dev/null 2>/dev/null)
for recipe in digest-folder changelog-draft capture-decisions; do
    echo "$OFFERED" | grep -qx "$recipe" || fail "completion: --recipe does not offer $recipe: $OFFERED"
done
OFFERED=$("$APOGEE_BIN" __complete task recipes show "" </dev/null 2>/dev/null)
echo "$OFFERED" | grep -qx changelog-draft || fail "completion: recipes show offers nothing: $OFFERED"

# --- 59e: a local driver that closes its pipe still ends the run, as today --------
script served '{"text": "1. Think.", "delay_ms": 600},
               {"text": "Still.\nTASK STATUS: NOT DONE", "delay_ms": 600},
               {"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 600},
               {"text": "1. Think again.", "delay_ms": 600},
               {"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 600},
               {"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 600},
               {"text": "It is 42.\nTASK STATUS: DONE", "delay_ms": 600}'
BEFORE=$(newest)
"$APOGEE_BIN" task run "Close the pipe" -m served --require 42 --output-format stream-json </dev/null \
    2>/dev/null | head -n 3 >/dev/null
PIPED=$(started_after "$BEFORE") || fail "the piped run made no task"
interrupted() {
    "$APOGEE_BIN" task status "$1" --output-format json </dev/null 2>/dev/null \
        | python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if d["interrupted"] and d["status"] in ("planning","running") else 1)'
}
for _ in $(seq 1 100); do
    interrupted "$PIPED" && break
    sleep 0.1
done
interrupted "$PIPED" || fail "a local run whose driver closed its pipe did not end interrupted"

# --- 59e: the served task, under serve, outlives the device's connection ---------
TOKEN="$("$APOGEE_BIN" devices pair --print-token --name probe </dev/null 2>/dev/null)"
case "$TOKEN" in apd_*) ;; *) fail "devices pair --print-token gave no token" ;; esac
( cd "$WORK_DIR/project" && exec "$APOGEE_BIN" serve --port 0 -v ) </dev/null >/dev/null 2>"$WORK_DIR/serve.err" &
SERVER=$!
trap 'kill -KILL "$SERVER" 2>/dev/null; rm -rf "$WORK_DIR"' EXIT
PORT=""
for _ in $(seq 1 200); do
    PORT="$(grep -o 'listening on http://127.0.0.1:[0-9]*' "$WORK_DIR/serve.err" 2>/dev/null | grep -o '[0-9]*$' || true)"
    [ -n "$PORT" ] && break
    kill -0 "$SERVER" 2>/dev/null || fail "serve exited: $(cat "$WORK_DIR/serve.err")"
    sleep 0.05
done
[ -n "$PORT" ] || fail "serve never listened: $(cat "$WORK_DIR/serve.err")"
python3 - "$(dirname "$0")/../py" "$PORT" "$TOKEN" "$APOGEE_HOME/tasks" <<'EOF' || fail "the served task: $(tail -5 "$WORK_DIR/serve.err")"
import json, os, sys, time, urllib.request
sys.path.insert(0, sys.argv[1])
import ws_client
port, token, tasks = int(sys.argv[2]), sys.argv[3], sys.argv[4]
def door(argv):
    request = urllib.request.Request(f"http://127.0.0.1:{port}/v1/harness/run", method="POST",
                                     data=json.dumps({"argv": argv}).encode())
    request.add_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.status, json.loads(response.read())
def ledger(task):
    return json.load(open(os.path.join(tasks, task, "task.json")))
def wait_status(task, statuses, seconds=30):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if ledger(task)["status"] in statuses:
            return ledger(task)["status"]
        time.sleep(0.1)
    raise AssertionError(f"{task} never reached {statuses}: {ledger(task)['status']}")
# Started from a device: the answer is the id, the run on the server.
status, body = door(["task", "run", "Served goal", "-m", "served", "--require", "42"])
assert status == 202 and body["object"] == "harness.task", (status, body)
task = body["task_id"]
assert body["attach"] == {"type": "net_attach", "task_id": task, "after": 0}, body
# The device follows three lines, then drops mid-run, as a phone leaving the network.
first = ws_client.Connection("127.0.0.1", port, token)
first.send({"type": "net_attach", "task_id": task, "after": 0})
held = [first.recv() for _ in range(3)]
assert held[0]["type"] == "task_attached" and held[0]["live"] is True, held[0]
first.drop()
assert ledger(task)["status"] != "done", "the run finished before the drop"
# The run goes on and finishes on the server.
assert wait_status(task, ("done", "exhausted", "stalled", "failed")) == "done"
# A second connection from the cursor: exactly the rest, ending at task_finished.
cursor = held[-1]["seq"]
second = ws_client.Connection("127.0.0.1", port, token)
second.send({"type": "net_attach", "task_id": task, "after": cursor})
rest = second.until_type("task_finished")
try:
    second.recv(timeout=5)
    raise AssertionError("the connection stayed open after task_finished")
except ws_client.Closed as closed:
    assert closed.reason == "the task's stream ended", closed.reason
assert rest[0]["type"] == "task_attached" and rest[0]["after"] == cursor, rest[0]
lines = held[1:] + rest[1:]
assert [e["seq"] for e in lines] == list(range(1, len(lines) + 1)), [e["seq"] for e in lines]
logged = [json.loads(line) for line in open(os.path.join(tasks, task, "events.jsonl"))]
assert [{k: v for k, v in e.items() if k != "seq"} for e in lines] == logged
assert lines[-1]["type"] == "task_finished"
print(json.dumps(lines[-1]["task"]), file=open(os.path.join(tasks, "..", "served-final.json"), "w"))
print(task, file=open(os.path.join(tasks, "..", "served-id"), "w"))
# Halted through the door from another connection, then resumed to done.
status, body = door(["task", "run", "Served again", "-m", "served", "--require", "42"])
assert status == 202, body
again = body["task_id"]
status, halted = door(["task", "halt", again])
assert status == 200 and halted["exit"] == 0, halted
assert halted["stdout"].startswith("asked task " + again + " to halt"), halted
assert wait_status(again, ("halted", "done")) == "halted"
status, body = door(["task", "resume", again])
assert status == 202 and body["task_id"] == again, body
assert wait_status(again, ("done", "failed")) == "done"
EOF
SERVED=$(cat "$APOGEE_HOME/served-id")
"$APOGEE_BIN" task status "$SERVED" --output-format json </dev/null 2>/dev/null \
    | python3 -c 'import json,sys; assert json.load(sys.stdin) == json.load(open(sys.argv[1]))' "$APOGEE_HOME/served-final.json" \
    || fail "the attach's task_finished is not the served task's final view"
grep -q "device probe started task" "$WORK_DIR/serve.err" || fail "serve -v did not log the start"
grep -q "$TOKEN" "$WORK_DIR/serve.err" && fail "the device's token reached serve's log"
kill -TERM "$SERVER" 2>/dev/null
wait "$SERVER" 2>/dev/null

"$APOGEE_BIN" check </dev/null >"$WORK_DIR/check.txt" 2>&1 || fail "check after the tasks: $(cat "$WORK_DIR/check.txt")"
echo "task lifecycle OK"
