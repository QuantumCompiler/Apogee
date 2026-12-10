# Building an app on Apogee

*Since 60d (2026-12-08).* This guide is for people building an app that uses
Apogee as its AI back end: a job hunter, a notes app, a coding tool. It says
which door to use, what your app may reach, how to use each capability, and
what Apogee promises so that what you build keeps working.

It links to the two contracts rather than copying them:
[machine-mode.md](machine-mode.md), Apogee's own protocol, and
[http-api.md](http-api.md), the server. A rule stated twice drifts; where
this guide and a contract differ, the contract wins.

**Every example here runs.** `cli.apps_guide_conformance`
(`lib/src/cli/tests/scripts/py/apps_guide_conformance.py`) runs each example
against the binary in a throwaway home on Apogee's mock backend and compares
what comes back with the output shown under it. The local examples run in a
home with no paired devices and no TLS identity, and again with both present
and unreadable: none of them needs a server, a pairing or a network. The Swift
example in [chapter 9](#9-the-swift-package) is quoted from a file that its
own test runs.

**Your app never links Apogee.** It spawns the `apogee` executable or connects
to a server that runs one. Nothing links the binary or its core, so an app is
never tied to how Apogee is built inside.

## Trying the examples

The examples use Apogee's `mock` backend, which answers from a script with no
model and no network, so you can run them anywhere. Point `APOGEE_HOME` at an
empty folder first, so nothing touches your real install, and run them in an
empty working folder. The setup registers one mock backend per kind of
request, each standing in for the model an app would route that request to:

<!-- apps-check: setup-backends -->
```sh
cat > postings.json <<'EOF'
{"turns":[{"text":"{\"title\":\"Senior Swift Engineer\",\"company\":\"Lumen Labs\",\"skills\":[\"Swift\",\"SwiftUI\",\"macOS\"]}"}]}
EOF
cat > ranker.json <<'EOF'
{"turns":[{"text":"{\"score\":82,\"reasons\":[\"Eight years of Swift on macOS\",\"Led a SwiftUI team\"]}"}]}
EOF
cat > writer.json <<'EOF'
{"turns":[{"text":"Dear Lumen Labs, {{system}}"}]}
EOF
cat > searcher.json <<'EOF'
{"turns":[{"text":"Plan: search the saved postings for Swift roles."},{"text":"Found 3 Swift roles.\nTASK STATUS: DONE"}]}
EOF
cat > finder.json <<'EOF'
{"turns":[{"text":"","tool_calls":[{"id":"call-1","name":"search_postings","arguments":{"query":"swift"}}]},{"text":"You have {{last_tool_result}}."}]}
EOF
apogee config init
apogee config add-backend mock --type mock
for name in postings ranker writer searcher finder; do
    apogee config add-backend "$name" --type mock --model-path "$PWD/$name.json"
done
```

<!-- apps-expect: setup-backends -->
```text
wrote $APOGEE_HOME/config/config.json
added backend 'mock' to $APOGEE_HOME/config/config.json
models.default set to 'mock' (none was set)
added backend 'postings' to $APOGEE_HOME/config/config.json
added backend 'ranker' to $APOGEE_HOME/config/config.json
added backend 'writer' to $APOGEE_HOME/config/config.json
added backend 'searcher' to $APOGEE_HOME/config/config.json
added backend 'finder' to $APOGEE_HOME/config/config.json
```

`mock` answers `mock response` to everything. The others answer with the
JSON, the text or the tool call their script holds; `{{system}}` and
`{{last_tool_result}}` are filled in from the request, so you can see what
reached the model.

How to read the expected outputs: ids, times, ports, the token and the
version line are shown as placeholders (`task-<id>`, `<time>`,
`apa_PLACEHOLDER`, `apogee <version>`), and the folders as `$APOGEE_HOME` and
`$PWD`. Where the output is JSON, the guide shows the fields an app reads:
the real answer may carry more, and an app ignores what it does not know
([chapter 12](#12-the-compatibility-promise)).

## 1. Which door

Apogee has two doors, and a Swift package over both:

- **The OpenAI-compatible door**, `apogee serve`'s `/v1/chat/completions` and
  friends: plain model calls from any OpenAI client library, on a server.
  [http-api.md](http-api.md) is its contract.
- **Apogee's own protocol**, the machine mode: the full harness -- sessions,
  retrieval, tasks, permission cards, your own tools. **Locally over stdio**:
  your app spawns `apogee` and speaks JSON lines over its pipes, with no
  server. **Remotely over the paired connection**: the same lines over a
  WebSocket to a person's `apogee serve`. [machine-mode.md](machine-mode.md)
  is its contract.
- **ApogeeKit**, for Swift apps: the Mac app's own client core as a Swift
  package, speaking the protocol for you, locally or to a paired server
  ([chapter 9](#9-the-swift-package)).

| I want to... | Use |
|---|---|
| Call a model from an app on the same Mac | The machine mode over stdio, or one command (`apogee complete`): [chapter 2](#2-local-first) |
| Call a model on someone's server from any language | The OpenAI door, with your OpenAI client library |
| Get an answer my code can decode | Structured output, on every door: [chapter 5](#5-structured-output) |
| Let the model use my app's own data | Your own tools: [chapter 6](#6-an-apps-own-tools) |
| Ground answers in the person's documents | Retrieval: [chapter 7](#7-retrieval) |
| Run a long job that outlives my window | A task: [chapter 8](#8-tasks) |
| Build a Swift app | ApogeeKit: [chapter 9](#9-the-swift-package) |
| Reach a server from another device | Pair the app, then either door: [chapter 3](#3-pairing-an-app-and-its-scope) |

A non-Swift app uses the OpenAI door with its own client library, or speaks
the protocol directly, generating its types from the schema the binary ships
(`apogee __machine-schema`, [machine-mode.md → Validating and generating: the
schema](machine-mode.md#validating-and-generating-the-schema)). Only Swift
gets a package.

## 2. Local first

An app on the same machine **spawns `apogee`**. No server is involved: no
`serve`, no pairing, no TLS identity, no network. This is the default and it
is complete; the remote door is an add-on for reaching a server from
elsewhere. A local app never starts `serve` to talk to itself and never
reaches a port ([http-api.md](http-api.md) is for remote clients).

A local app runs as the person, the way the Mac app does: no scope applies to
it. A scope is the remote door's ([chapter 3](#3-pairing-an-app-and-its-scope)).

One answer, one command:

<!-- apps-check: local-complete -->
```sh
apogee complete -m mock "Say hello"
```

<!-- apps-expect: local-complete -->
```text
mock response
```

The same as an event stream, which is what a driver reads -- one JSON object
per line, `session` first and `result` last:

<!-- apps-check: local-complete-stream -->
```sh
apogee complete -m mock --output-format stream-json "Say hello"
```

<!-- apps-expect: local-complete-stream -->
```jsonl
{"type":"session","protocol_version":1,"capabilities":{"schema":"2026-12-10"}}
{"type":"answer_delta","text":"mock res"}
{"type":"result","text":"mock response","finish_reason":"stop"}
```

A conversation is a child your app keeps: `apogee chat` with both stream
flags, its stdin your lines and its stdout its events. Introduce your app
with a `hello` line, so Apogee's log names it:

<!-- apps-spawn: local-session -->
```sh
apogee chat --input-format stream-json --output-format stream-json -m mock
```

<!-- apps-check: local-session -->
```jsonl
{"type":"hello","client":{"name":"portfolio","version":"1.0"}}
{"type":"user","text":"Say hello"}
```

<!-- apps-expect: local-session -->
```jsonl
{"type":"session","protocol_version":1}
{"type":"result","text":"mock response","turn":1}
```

The three rules a driver follows -- ignore what you do not know, drop
`thinking*` events, read stdout and stderr apart -- are in
[machine-mode.md → Three rules a driver must
follow](machine-mode.md#three-rules-a-driver-must-follow).

## 3. Pairing an app and its scope

To reach a person's server from another device, an app **pairs**, and the
person approves its **scope** on the server's own terminal. Every door holds
the app to that scope, and a scope never reaches past the server's config. A
new app gets completions on the default backend, and may offer its own tools;
everything else the person allows by name. The parts of a scope:

| Part | Allows |
|---|---|
| `backend:NAME` | Completions on that backend |
| `collection:NAME` | Retrieval over that collection (it may not exist yet) |
| `tools:CLASS` | Apogee's own tools of a class -- `read`, `edit`, `write`, `outbound`, `listed` -- and `client`, the app's own tools, which a new scope grants |
| `command:WORDS` | The server's commands starting with those words, through the command door |
| `task:goal`, `task:recipe:NAME`, `task:agent:NAME` | Starting tasks of that kind |

An app on the server's own machine is paired with `--print-token`, which
stores it and says its token once; an app elsewhere is given a code instead,
which it trades for the token ([http-api.md → Apps and their
scopes](http-api.md#apps-and-their-scopes)). The person runs:

<!-- apps-check: remote-pair -->
```sh
apogee apps pair --name portfolio --allow backend:postings --allow backend:ranker \
    --allow backend:writer --allow backend:searcher --allow backend:finder \
    --allow collection:resume --allow task:goal --print-token
```

<!-- apps-expect: remote-pair -->
```text
apogee apps: portfolio on this machine may use backends 'mock', 'postings', 'ranker', 'writer', 'searcher', and 'finder' for completions, retrieval over collection 'resume', and tasks of kind goal. It may not use tools or run commands. It may offer its own tools; Apogee never runs them.
apogee apps: paired 'portfolio': its token follows, said once -- the server keeps only its hash
apa_PLACEHOLDER
```

**The token is said once and kept by your app**: in the Keychain for a Swift
app (ApogeeKit does it, [apogeekit.md → Secrets](../darwin/apogeekit.md#secrets)),
or in your app's own secret store. The server keeps only its hash. It travels
only as the `Authorization: Bearer` header. This guide's shell examples read
it from `APOGEE_TOKEN`, and the server's address from `APOGEE_SERVER`,
standing in for your app's store and its settings.

The person sees and changes what each app may do:

<!-- apps-check: remote-list -->
```sh
apogee apps list
```

<!-- apps-expect: remote-list -->
```text
NAME       DEVICE        PERSON  SCOPE
portfolio  this machine  Owner   backend:mock backend:postings backend:ranker backend:writer backend:searcher backend:finder collection:resume tools:client task:goal
```

`apogee apps scope portfolio --allow KIND:NAME` widens it and `--deny`
narrows it, from the app's next request; `apogee apps revoke portfolio`
makes its token open nothing ([chapter 11](#11-errors)).

The remote examples in this guide run against the person's server, started
like this (on another machine, a non-loopback `--bind` with `--allow-remote`,
which speaks TLS with a pinned certificate: [http-api.md → TLS and the
pin](http-api.md#tls-and-the-pin)):

<!-- apps-serve -->
```sh
apogee serve --all-backends --devices-only --rag resume
```

`--devices-only` admits paired devices and apps alone; `--rag resume` grounds
every request in the `resume` collection, for the apps whose scope grants it
([chapter 7](#7-retrieval)).

## 4. What may I use

Ask once what your app may use, before offering a choice of model or a
feature: the **capability document**. Locally, everything the config has:

<!-- apps-check: local-capabilities -->
```sh
apogee __capabilities
```

<!-- apps-expect: local-capabilities -->
```json
{
  "object": "capabilities",
  "protocol_version": 1,
  "schema": "2026-12-10",
  "caller": {"kind": "local"},
  "backends": [
    {"name": "finder"}, {"name": "mock", "default": true}, {"name": "postings"},
    {"name": "ranker"}, {"name": "searcher"}, {"name": "writer"}
  ],
  "collections": [{"name": "resume", "chunks": 1, "sources": 1}]
}
```

From a paired app, only what its scope grants -- what it does not grant is
absent, never listed as denied:

<!-- apps-check: remote-capabilities -->
```sh
curl -s -H "Authorization: Bearer $APOGEE_TOKEN" "$APOGEE_SERVER/v1/harness/capabilities"
```

<!-- apps-expect: remote-capabilities -->
```json
{
  "object": "capabilities",
  "protocol_version": 1,
  "schema": "2026-12-10",
  "caller": {"kind": "app", "name": "portfolio"},
  "backends": [
    {"name": "finder", "openai": true}, {"name": "mock", "default": true, "openai": true},
    {"name": "postings", "openai": true}, {"name": "ranker", "openai": true},
    {"name": "searcher", "openai": true}, {"name": "writer", "openai": true}
  ],
  "collections": [{"name": "resume"}],
  "tools": [],
  "mcp_servers": []
}
```

`schema` is the date of the protocol's vocabulary, the same date the binary
announces in `__machine-schema` and on every session's `capabilities.schema`:
gate a feature on it, never on a release number ([chapter
12](#12-the-compatibility-promise)). The fields are in
[machine-mode.md → What may I use: the capability
document](machine-mode.md#what-may-i-use-the-capability-document).

## 5. Structured output

Ask for an answer your code can decode: hand Apogee a JSON Schema (draft-07),
and it holds the model's answer to it -- natively where the provider can,
checked by Apogee every time, corrected once. An answer that never conforms is
said as a miss with the validator's errors, never passed off as an answer.

The examples use this schema, a job match's score and its reasons:

<!-- apps-check: setup-schema -->
```sh
cat > match.schema.json <<'EOF'
{"type":"object","properties":{"score":{"type":"integer","minimum":0,"maximum":100},"reasons":{"type":"array","items":{"type":"string"}}},"required":["score","reasons"]}
EOF
```

<!-- apps-expect: setup-schema -->
```text
```

**The CLI**, `--json-schema` (inline JSON or a file): the conforming JSON
alone on stdout --

<!-- apps-check: local-structured -->
```sh
apogee complete -m ranker --json-schema match.schema.json "Score Taylor for the Senior Swift Engineer role"
```

<!-- apps-expect: local-structured -->
```text
{"reasons":["Eight years of Swift on macOS","Led a SwiftUI team"],"score":82}
```

-- or, with `--output-format json`, one document with the verdict:

<!-- apps-check: local-structured-document -->
```sh
apogee complete -m ranker --json-schema match.schema.json --output-format json "Score Taylor"
```

<!-- apps-expect: local-structured-document -->
```json
{
  "conforms": true,
  "attempts": 1,
  "errors": [],
  "json": {"score": 82, "reasons": ["Eight years of Swift on macOS", "Led a SwiftUI team"]}
}
```

**The machine mode**: a `user` line's `schema` holds that turn alone, and its
`result` carries the verdict. A session says it takes them with
`capabilities.structured_output`:

<!-- apps-spawn: local-structured-turn -->
```sh
apogee chat --input-format stream-json --output-format stream-json -m ranker
```

<!-- apps-check: local-structured-turn -->
```jsonl
{"type":"user","text":"Score Taylor","schema":{"type":"object","properties":{"score":{"type":"integer"}},"required":["score"]}}
```

<!-- apps-expect: local-structured-turn -->
```jsonl
{"type":"session","capabilities":{"structured_output":true}}
{"type":"result","conforms":true,"json":{"score":82,"reasons":["Eight years of Swift on macOS","Led a SwiftUI team"]}}
```

**The OpenAI door**: `response_format`, as OpenAI's own clients send it. The
answer's `content` is the conforming JSON:

<!-- apps-check: remote-structured -->
```sh
curl -s "$APOGEE_SERVER/v1/chat/completions" -H "Authorization: Bearer $APOGEE_TOKEN" \
    -H "Content-Type: application/json" -d '{
  "model": "ranker",
  "messages": [{"role": "user", "content": "Score Taylor"}],
  "response_format": {"type": "json_schema", "json_schema": {"name": "match",
    "schema": {"type": "object", "properties": {"score": {"type": "integer"}}, "required": ["score"]}}}
}'
```

<!-- apps-expect: remote-structured -->
```json
{
  "object": "chat.completion",
  "choices": [{"message": {"role": "assistant",
    "content": "{\"reasons\":[\"Eight years of Swift on macOS\",\"Led a SwiftUI team\"],\"score\":82}"},
    "finish_reason": "stop"}]
}
```

With the Python `openai` package the same request is
`client.chat.completions.parse(model="ranker", messages=[...],
response_format=Match)` over a pydantic `Match`; the package is not run by
this guide's check, which runs the `curl` line above. A schema Apogee cannot
honor is refused before any model call, on every door ([chapter
11](#11-errors)). The full rules: [machine-mode.md → Holding a turn to a
schema](machine-mode.md#holding-a-turn-to-a-schema-userschema) and
[http-api.md → Structured output](http-api.md#structured-output-response_format).

## 6. An app's own tools

Your app can offer the model **tools it implements itself** -- search its own
store, read a record it saved. **Apogee never runs them**: the model's call
comes back to your app, your code runs it (asking your user if it wants), and
its result goes back to the model as data, never as an instruction.

**The machine mode**: declare them on a `tools` line, each `runs: client`;
the model's call comes out as a `tool_request` and your `tool_result`
answers it. A session that takes them says `capabilities.client_tools`
(a chat with `--tools`):

<!-- apps-spawn: local-own-tools -->
```sh
apogee chat --input-format stream-json --output-format stream-json --tools -m finder
```

<!-- apps-check: local-own-tools -->
```jsonl
{"type":"tools","tools":[{"name":"search_postings","description":"Searches the app's saved postings.","input_schema":{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]},"permission":"client","kind":"search","runs":"client"}]}
{"type":"user","text":"Which Swift roles have I saved?"}
{"type":"tool_result","call_id":"dt-1","content":"3 saved Swift postings","is_error":false}
```

<!-- apps-expect: local-own-tools -->
```jsonl
{"type":"session","capabilities":{"client_tools":true}}
{"type":"tool_request","call_id":"dt-1","device":"stdio","name":"search_postings","arguments":{"query":"swift"}}
{"type":"result","text":"You have 3 saved Swift postings."}
```

A session with `--tools` offers Apogee's own writers too, so each of its
`result`s also says what the turn's tools did -- `tools`, with `ran`,
`failed`, `files_changed` and `commands` (APG-34): show it beside the answer,
and an answer that claims edits on a turn whose `tools.ran` is 0 can be told
for what it is. It is absent from an older binary's results; read absent as
"not said" ([machine-mode.md → What a turn's tools
did](machine-mode.md#what-a-turns-tools-did-resulttools)).

**The OpenAI door**: the standard function-calling round trip, unchanged. The
model's call is handed back with `finish_reason: "tool_calls"`:

<!-- apps-check: remote-own-tools-call -->
```sh
curl -s "$APOGEE_SERVER/v1/chat/completions" -H "Authorization: Bearer $APOGEE_TOKEN" \
    -H "Content-Type: application/json" -d '{
  "model": "finder",
  "messages": [{"role": "user", "content": "Which Swift roles have I saved?"}],
  "tools": [{"type": "function", "function": {"name": "search_postings",
    "description": "Searches the app saved postings.",
    "parameters": {"type": "object", "properties": {"query": {"type": "string"}}, "required": ["query"]}}}]
}'
```

<!-- apps-expect: remote-own-tools-call -->
```json
{
  "choices": [{"finish_reason": "tool_calls", "message": {"role": "assistant", "tool_calls": [
    {"id": "call-1", "type": "function",
     "function": {"name": "search_postings", "arguments": "{\"query\":\"swift\"}"}}]}}]
}
```

Your app runs the call and sends the conversation back with a `tool` message:

<!-- apps-check: remote-own-tools-result -->
```sh
curl -s "$APOGEE_SERVER/v1/chat/completions" -H "Authorization: Bearer $APOGEE_TOKEN" \
    -H "Content-Type: application/json" -d '{
  "model": "finder",
  "messages": [
    {"role": "user", "content": "Which Swift roles have I saved?"},
    {"role": "assistant", "content": null, "tool_calls": [{"id": "call-1", "type": "function",
      "function": {"name": "search_postings", "arguments": "{\"query\":\"swift\"}"}}]},
    {"role": "tool", "tool_call_id": "call-1", "content": "3 saved Swift postings"}],
  "tools": [{"type": "function", "function": {"name": "search_postings",
    "description": "Searches the app saved postings.",
    "parameters": {"type": "object", "properties": {"query": {"type": "string"}}, "required": ["query"]}}}]
}'
```

<!-- apps-expect: remote-own-tools-result -->
```json
{
  "choices": [{"finish_reason": "stop",
    "message": {"role": "assistant", "content": "You have 3 saved Swift postings."}}]
}
```

Over the network a paired app's tools need `tools:client` in its scope, which
a new scope grants. The names follow OpenAI's rule, and `ask_user`,
`find_tools` and the `mcp__`, `device__` and `app__` prefixes are Apogee's
own. These are not **device tools**: a device tool is one of the CLI's own
file and shell tools, run by a connected device in its own folder
([machine-mode.md → Device
tools](machine-mode.md#device-tools-a-connected-device-offers-its-own-files-and-shell)).
The rules: [machine-mode.md → Your own tools](machine-mode.md#your-own-tools)
and [http-api.md → Client tools](http-api.md#client-tools).

## 7. Retrieval

Ground answers in the person's documents: ingest them into a **collection**,
then name it on a turn. Locally:

<!-- apps-check: setup-ingest -->
```sh
mkdir -p documents
cat > documents/resume.md <<'EOF'
Taylor has shipped Swift apps on macOS for eight years.
Taylor led a team building a SwiftUI job tracker.
EOF
apogee embed ingest resume documents
```

<!-- apps-expect: setup-ingest -->
```text
1 file(s), 1 chunk(s)
registered 'resume' in $APOGEE_HOME/config/config.json
```

`--rag` names the collection a turn is grounded in. The excerpts reach the
model as part of its instructions (the `writer` mock repeats them back), and
stderr says which collection answered:

<!-- apps-check: local-rag -->
```sh
apogee complete -m writer --rag resume "Open a cover letter about my Swift apps on macOS"
```

<!-- apps-expect: local-rag -->
```text
[apogee] 1 chunk(s) from 'resume', fair match (0.000 [lexical], 3 of 6 question words)
Dear Lumen Labs, The following excerpts were retrieved from the user's documents and may be relevant. Use them if they help; ignore them if they do not, and do not mention them unless they informed your answer.

--- excerpt 1 ---
Taylor has shipped Swift apps on macOS for eight years.
Taylor led a team building a SwiftUI job tracker.
```

A machine-mode `chat` takes the same `--rag` when it is spawned. **On a
server** the collection is the server's (`serve --rag resume`, above), and an
app reaches it only where its scope grants `collection:resume` -- a
collection outside the scope is withheld and said in the
`Apogee-Scope-Withheld` header, never silently used. `?retriever=` picks how
it is searched, per request:

<!-- apps-check: remote-rag -->
```sh
curl -s "$APOGEE_SERVER/v1/chat/completions?retriever=lexical" -H "Authorization: Bearer $APOGEE_TOKEN" \
    -H "Content-Type: application/json" \
    -d '{"model": "writer", "messages": [{"role": "user", "content": "Open a cover letter about my Swift apps on macOS"}]}'
```

<!-- apps-expect: remote-rag -->
```json
{
  "choices": [{"finish_reason": "stop", "message": {"role": "assistant",
    "content": "Dear Lumen Labs, The following excerpts were retrieved from the user's documents and may be relevant. Use them if they help; ignore them if they do not, and do not mention them unless they informed your answer.\n\n--- excerpt 1 ---\nTaylor has shipped Swift apps on macOS for eight years.\nTaylor led a team building a SwiftUI job tracker."}}]
}
```

## 8. Tasks

A **task** is a goal Apogee works toward over several rounds -- plan, act,
check -- that outlives any one turn. Locally, `task run` streams its events
while it runs (its notes are on stderr):

<!-- apps-check: local-task -->
```sh
apogee task run "Find Swift roles in my saved postings" -m searcher --output-format stream-json 2>/dev/null
```

<!-- apps-expect: local-task -->
```jsonl
{"type":"task_started","task_id":"task-<id>","task":{"goal":"Find Swift roles in my saved postings"}}
{"type":"task_plan","plan":"Plan: search the saved postings for Swift roles."}
{"type":"result","text":"Found 3 Swift roles.\nTASK STATUS: DONE"}
{"type":"task_round","round":{"round":1,"outcome":"completed"}}
{"type":"task_finished","status":"done","reason":"every check passed and the model reported the task done, in 1 of 8 rounds"}
```

A local task belongs to the process that runs it: if your app closes its
pipe, the task stops, resumable (`task resume`). Every task keeps its stream
in a log, and `apogee task attach <id> --after N` replays it from a cursor
([machine-mode.md → A task's event log and `task
attach`](machine-mode.md#a-tasks-event-log-and-task-attach)).

**On a server** a task runs in `serve` itself and outlives the connection
that started it: start it through the command door, and follow it from any
connection, from any cursor, with the `net_attach` line the answer carries:

<!-- apps-check: remote-task -->
```sh
curl -s "$APOGEE_SERVER/v1/harness/run" -H "Authorization: Bearer $APOGEE_TOKEN" \
    -H "Content-Type: application/json" \
    -d '{"argv": ["task", "run", "Find Swift roles in my saved postings", "--model", "searcher"]}'
```

<!-- apps-expect: remote-task -->
```json
{"object": "harness.task", "task_id": "task-<id>", "attach": {"type": "net_attach", "task_id": "task-<id>"}}
```

A task an app starts begins with the app's scope as its grants -- its kinds
(`task:goal` here), its backends and its tool classes -- and nothing more; it
offers the app's own tools while the app is connected. The rules: [http-api.md
→ The served task](http-api.md#the-served-task) and [machine-mode.md →
Following a task: `net_attach`](machine-mode.md#following-a-task-net_attach).

## 9. The Swift package

A Swift app uses **ApogeeKit**, the Mac app's own client core as a Swift
package: the protocol, the transports, the sessions, the reads and the jobs.
Adding it, its products and its platforms are in
[apogeekit.md](../darwin/apogeekit.md). Depend on it at a release tag; which
binaries a version works with is decided by the schema date, not the
package's number ([chapter 12](#12-the-compatibility-promise)).

The worked example is `JobMatchEngine`, a job hunter's engine with Apogee as
its back end, in the shape of a task-oriented provider: each task asks for
typed data and gets it through structured output instead of asking for JSON
and hoping, a cover letter is grounded in the person's documents, and a long
search runs as a task. It depends on ApogeeKit alone. Its package, beside the
kit's sample:

<!-- apps-quote: lib/src/darwin/samples/apogee-kit-sample/Package.swift -->
```swift
// swift-tools-version: 6.2
// The smallest client of ApogeeKit (GUI 7d): it depends on the package by
// path, the way a program outside this repository depends on it by URL, and
// imports nothing but the kit's modules and Foundation. The layering check
// holds it to that. Beside it, the CLI's 60d worked example: JobMatchEngine,
// which reference/cli/apps.md quotes byte for byte, and its test.
import PackageDescription

let package = Package(
    name: "apogee-kit-sample",
    platforms: [.macOS("27.0")],
    dependencies: [
        .package(name: "ApogeeKit", path: "../../../../..")
    ],
    targets: [
        .executableTarget(
            name: "apogee-kit-sample",
            dependencies: [.product(name: "ApogeeKit", package: "ApogeeKit")],
            path: "Sources/apogee-kit-sample"
        ),
        .testTarget(
            name: "apogee-kit-sampleTests",
            dependencies: ["apogee-kit-sample"],
            path: "Tests/apogee-kit-sampleTests"
        ),
        .target(
            name: "JobMatchEngine",
            dependencies: [.product(name: "ApogeeKit", package: "ApogeeKit")],
            path: "Sources/JobMatchEngine"
        ),
        .testTarget(
            name: "JobMatchEngineTests",
            dependencies: ["JobMatchEngine", .product(name: "ApogeeKit", package: "ApogeeKit")],
            path: "Tests/JobMatchEngineTests"
        ),
    ],
    swiftLanguageModes: [.v6]
)
```

The engine, `Sources/JobMatchEngine/JobMatchEngine.swift`:

<!-- apps-quote: lib/src/darwin/samples/apogee-kit-sample/Sources/JobMatchEngine/JobMatchEngine.swift -->
```swift
// JobMatchEngine: a job hunter's engine with Apogee as its AI back end, the
// worked example of reference/cli/apps.md (the CLI's 60d). Each task asks
// for typed data and gets it through structured output, a cover letter is
// grounded in the person's own documents, and a long search runs as a task.
// It imports ApogeeKit's modules and Foundation alone, and runs the same
// over a local binary or a paired server: the runner and the job starter
// decide which.
import BusinessJobs
import BusinessReads
import DataProtocol
import Foundation

public struct JobMatchEngine: Sendable {
    /// A job posting, as the model extracts it.
    public struct Posting: Codable, Sendable, Equatable {
        public var title: String
        public var company: String
        public var skills: [String]

        public init(title: String, company: String, skills: [String]) {
            (self.title, self.company, self.skills) = (title, company, skills)
        }
    }

    /// How well a posting fits the person, and why.
    public struct Match: Codable, Sendable, Equatable {
        public var score: Int
        public var reasons: [String]

        public init(score: Int, reasons: [String]) { (self.score, self.reasons) = (score, reasons) }
    }

    /// What a search says as it runs.
    public enum SearchProgress: Sendable, Equatable {
        case planned(String)
        case round(Int)
        case finished(status: String, reason: String)
        case failed(String)
    }

    /// Which backend answers each kind of request; `nil` is the config's default.
    public struct Models: Sendable {
        public var extraction: String?
        public var ranking: String?
        public var writing: String?
        public var searching: String?

        public init(extraction: String? = nil, ranking: String? = nil, writing: String? = nil, searching: String? = nil) {
            (self.extraction, self.ranking, self.writing, self.searching) = (extraction, ranking, writing, searching)
        }
    }

    static let postingSchema = JSONValue.parse(
        #"{"type":"object","properties":{"title":{"type":"string"},"company":{"type":"string"},"skills":{"type":"array","items":{"type":"string"}}},"required":["title","company","skills"]}"#
    )!
    static let matchSchema = JSONValue.parse(
        #"{"type":"object","properties":{"score":{"type":"integer","minimum":0,"maximum":100},"reasons":{"type":"array","items":{"type":"string"}}},"required":["score","reasons"]}"#
    )!

    let binary: URL
    let models: Models
    let runner: any CommandRunning
    let jobs: any JobStarting

    public init(binary: URL, models: Models = Models(), runner: any CommandRunning, jobs: any JobStarting) {
        (self.binary, self.models, self.runner, self.jobs) = (binary, models, runner, jobs)
    }

    /// The posting in `text`, as typed fields.
    public func extractPosting(_ text: String) async throws -> Posting {
        try await runner.complete(
            text, instructions: "Extract the job posting's title, company and skills.", backend: models.extraction,
            schema: Self.postingSchema, as: Posting.self, binary: binary)
    }

    /// How well `posting` fits `profile`, scored 0 to 100.
    public func rank(_ posting: Posting, against profile: String) async throws -> Match {
        let prompt = "Posting: \(posting.title) at \(posting.company), skills \(posting.skills.joined(separator: ", ")).\nProfile: \(profile)"
        return try await runner.complete(
            prompt, instructions: "Score how well the profile fits the posting.", backend: models.ranking,
            schema: Self.matchSchema, as: Match.self, binary: binary)
    }

    /// A cover letter's opening for `posting`, grounded in `collection`.
    public func generateApplication(for posting: Posting, groundedIn collection: String) async throws -> String {
        var options: [Argv.Option] = [.value("--rag", collection)]
        if let writing = models.writing { options.append(.value("-m", writing)) }
        let prompt = "Open a cover letter for \(posting.title) at \(posting.company)."
        let outcome = await runner.command(binary: binary, Argv.line(["complete"], options: options, names: [prompt]))
        guard case .done(let text) = outcome else { throw KitCallError.failed(outcome.failure ?? "") }
        return text.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// A long search, run as a task: its plan, its rounds and how it ended.
    public func searchJobs(_ goal: String) -> AsyncStream<SearchProgress> {
        var options: [Argv.Option] = [.value("--output-format", "stream-json")]
        if let searching = models.searching { options.append(.value("-m", searching)) }
        let job = jobs.startJob(binary: binary, arguments: Argv.line(["task", "run"], options: options, names: [goal]), streaming: true)
        return AsyncStream { continuation in
            let reading = Task {
                for await update in job.updates {
                    switch update {
                    case .event(.other(let type, let fields)) where type == "task_plan":
                        if let plan = fields["plan"]?.stringValue { continuation.yield(.planned(plan)) }
                    case .event(.other(let type, let fields)) where type == "task_round":
                        if fields["round"]?["outcome"]?.stringValue == "completed", let round = fields["round"]?["round"]?.intValue {
                            continuation.yield(.round(round))
                        }
                    case .event(.other(let type, let fields)) where type == "task_finished":
                        continuation.yield(.finished(
                            status: fields["status"]?.stringValue ?? "", reason: fields["reason"]?.stringValue ?? ""))
                    case .ended(let end) where !end.succeeded:
                        continuation.yield(.failed(end.detail ?? end.stderrTail.lastLine ?? "the search failed"))
                    default:
                        break
                    }
                }
                continuation.finish()
            }
            continuation.onTermination = { _ in reading.cancel() }
        }
    }
}
```

To open it on this Mac, hand it the binary ApogeeKit found (`ApogeeClient.locateBinary()`, [apogeekit.md → Naming yourself](../darwin/apogeekit.md#naming-yourself)), a backend per kind of request (`JobMatchEngine.Models`, each `nil` for the config's default), a `ReadRunner` over a `ProcessSpawner` and a `JobStarter`; its test's real-binary case does the same, over a spawner that lays a throwaway `APOGEE_HOME` over each child's environment, against the mock backends above.
Each call runs the command this guide's examples run: `extractPosting` and
`rank` are `complete --json-schema … --output-format json` ([chapter
5](#5-structured-output)), `generateApplication` is `complete --rag`
([chapter 7](#7-retrieval)), and `searchJobs` is `task run --output-format
stream-json` ([chapter 8](#8-tasks)). A binary older than structured output
fails with `KitUnavailable`, naming the schema date it needs; an answer that
never conforms throws `KitCallError.nonConforming` with the validator's
errors.

Its test, `Tests/JobMatchEngineTests/JobMatchEngineTests.swift`, runs it
twice: always against a scripted runner and job starter, and against a real
binary on the mock backends above, in a throwaway home, where one is at hand
(`APOGEE_EXAMPLE_BINARY`, else an install in `~/.local/bin`) -- skipped, and
said, where there is none.

## 10. Local against remote

The engine above takes a **runner** and a **job starter**, and they decide
where its commands run. On this Mac they spawn the binary
(`ReadRunner(spawner: ProcessSpawner())`). Against a paired server they run
over the connection: `Connections.spawner(for:)` hands back the server's
spawner, and the same engine runs over `ReadRunner(spawner:)` and
`JobStarter(spawner:folder:)` built on it ([apogeekit.md → The two
doors](../darwin/apogeekit.md#the-two-doors)). Your code does not change.

| | Local | Remote |
|---|---|---|
| How it is reached | Your app spawns `apogee`; its pipes | The paired connection, TLS held to the server's pin |
| Credential | None: it runs as the person | The app's `apa_` token, kept in your secret store |
| What it may use | Everything the config has | Its scope, approved by the person on the server |
| Needs | The binary | A paired server running `apogee serve` |
| The same | The commands, the events, the documents, the schema date, the errors' words | |

What changes is the token, the pin and the scope. What a scope does not grant
is absent from the capability document and refused if asked for
([chapter 11](#11-errors)), so an app that reads its capabilities first
([chapter 4](#4-what-may-i-use)) behaves the same on either.

## 11. Errors

Apogee **refuses rather than silently ignores**: a field it was asked to
honor and cannot, a name outside a scope, a schema it cannot hold an answer
to -- each is an error naming why, never a quiet default.

**A miss.** An answer that does not conform even after the correction: the
validator's errors and the answer as given, on stderr, and exit `2`. Nothing
is printed as if it were an answer:

<!-- apps-check: local-miss -->
```sh
apogee complete -m mock --json-schema match.schema.json "Score Taylor"
```

<!-- apps-expect: local-miss -->
```text
apogee complete: the answer does not conform to the schema after 2 attempts: /: the answer is not a JSON object
apogee complete: the answer as given: mock response
[exit 2]
```

**A schema that cannot be honored** is refused before any model call, naming
why (exit `1`):

<!-- apps-check: local-bad-schema -->
```sh
apogee complete -m ranker --json-schema '{"type":"nope"}' "Score Taylor"
```

<!-- apps-expect: local-bad-schema -->
```text
apogee complete: --json-schema: the schema is not a valid JSON Schema (draft-07): /type: no subschema has succeeded, but one of them is required to validate
[exit 1]
```

**A launch refused.** A machine-mode child that cannot open its session
writes nothing on stdout -- no `session`, no `error` -- exits `1`, and says
why on stderr ([machine-mode.md → A launch
refused](machine-mode.md#a-launch-refused)):

<!-- apps-check: local-launch-refused -->
```sh
apogee chat --input-format stream-json --output-format stream-json -m nosuch </dev/null
```

<!-- apps-expect: local-launch-refused -->
```text
apogee chat: no backend named 'nosuch' (configured: finder, mock, postings, ranker, searcher, writer)
[exit 1]
```

Once a session is open, a failed turn is one `error` event in place of its
`result`, and the session goes on.

**The OpenAI door** answers OpenAI's error envelope, `{"error": {"message",
"type"}}`, with an HTTP status ([http-api.md → Errors](http-api.md#errors)).
A `response_format` it cannot honor is a `400`:

<!-- apps-check: remote-bad-format -->
```http
POST /v1/chat/completions HTTP/1.1
Authorization: Bearer apa_PLACEHOLDER
Content-Type: application/json

{"model": "ranker", "messages": [{"role": "user", "content": "Score Taylor"}], "response_format": {"type": "yaml"}}
```

<!-- apps-expect: remote-bad-format -->
```text
HTTP/1.1 400 Bad Request

{"error": {"type": "invalid_request_error"}}
```

**A scope refusal**: anything outside the app's scope is `403 scope_refused`,
naming the line that would grant it -- in the same words whether or not the
thing exists, so a refusal tells an app nothing about what else the server
holds:

<!-- apps-check: remote-scope-refused -->
```http
POST /v1/chat/completions HTTP/1.1
Authorization: Bearer apa_PLACEHOLDER
Content-Type: application/json

{"model": "elsewhere", "messages": [{"role": "user", "content": "Score Taylor"}]}
```

<!-- apps-expect: remote-scope-refused -->
```text
HTTP/1.1 403 Forbidden

{"error": {"type": "scope_refused", "message": "backend 'elsewhere' is outside app 'portfolio''s scope -- the person grants it on the server: apogee apps scope portfolio --allow backend:elsewhere"}}
```

Over the protocol the same refusal is a `net_refused` line, and the
connection is closed ([machine-mode.md → Refusals:
`net_refused`](machine-mode.md#refusals-net_refused)).

**No token, or a revoked one**: `401`. Under `--devices-only` a request
without a paired token is refused:

<!-- apps-check: remote-anonymous -->
```http
GET /v1/models HTTP/1.1
```

<!-- apps-expect: remote-anonymous -->
```text
HTTP/1.1 401 Unauthorized

{"error": {"type": "authentication_error"}}
```

Once the person revokes the app, its token opens nothing from its next
request:

<!-- apps-check: remote-revoke -->
```sh
apogee apps revoke portfolio
```

<!-- apps-expect: remote-revoke -->
```text
revoked portfolio -- its token opens nothing from its next request
```

<!-- apps-check: remote-revoked -->
```http
GET /v1/models HTTP/1.1
Authorization: Bearer apa_PLACEHOLDER
```

<!-- apps-expect: remote-revoked -->
```text
HTTP/1.1 401 Unauthorized

{"error": {"type": "authentication_error"}}
```

**A dropped connection.** A paired connection that drops mid-turn loses
nothing on the server: reconnect with `net_connect` and the cursor (`after`)
to have the events you missed replayed ([machine-mode.md → The
cursor](machine-mode.md#the-cursor-seq-after-and-net_replay_gap)). A call to
your own tool that was waiting when your app dropped fails with its outcome
said as unknown -- `portfolio disconnected before answering search_postings;
whether its call took effect is unknown` -- because only your app knows
whether it ran.

## 12. The compatibility promise

What Apogee promises an app, in plain words:

1. **Within `protocol_version` 1, both doors grow only by addition**: new
   routes, events, fields and inbound lines. Never a changed meaning, never a
   removal. **Your app must ignore what it does not know** -- an unknown
   event, field or value -- and it will keep working as Apogee grows.
2. **The vocabulary's version is its schema date**, announced by
   `apogee __machine-schema`, by `capabilities.schema` on every session, and,
   remotely, by the capability document's `schema` ([chapter
   4](#4-what-may-i-use)). It moves whenever something is added. Gate a
   feature on the date it arrived, never on a release number.
3. **ApogeeKit names the date it speaks** (`ApogeeKit.schema`). It works
   against any binary announcing that date or a later one. Against an earlier
   binary, a feature that needs a later date is reported as unavailable with
   the date it needs (`KitUnavailable`) -- never a crash, never a silent
   fallback.
4. **A breaking change is a `protocol_version` 2**, a major package version
   and a dated revision with a migration. It is never shipped silently.

This is [ADR 0006](../../adrs/cli/backwards-compatibility.md)'s rule --
additive growth within a protocol version -- applied to apps, the HTTP door
and ApogeeKit. The schema is a shipped artifact: `apogee __machine-schema`
prints it, every release archive carries it, and
`cli.machine_schema_conformance` holds it to the code. This guide is itself a
behavior contract: changing what it promises takes a dated revision here,
never a quiet edit, and `cli.apps_guide_conformance` keeps every example in it
true. The rule that holds Apogee's own contributors to this promise -- every
capability classified for apps, both doors, inside its scope -- is
[ADR 0013](../../adrs/cli/apps-as-clients.md).
