# Apogee Mod — Developer Reference

The architecture reference for the Claude plugin. The contributor entry point is [CLAUDE.md](CLAUDE.md); the contracts the mod consumes are the CLI's ([machine-mode.md](../../reference/cli/machine-mode.md), the 28h JSON documents, and `apogee mcp serve`, public since the CLI's 54a, 2026-11-01 -- its tools in [tools.md](../../reference/cli/tools.md#apogee-as-an-mcp-server-apogee-mcp-serve)).

---

## Layout

As built by the scaffold (1a, 2026-11-21) and grown by the tools, slash commands and status line (1b, 2026-11-21), the pane (1c, 2026-11-21) and the pipeline (1d, 2026-11-21; [MILESTONES](MILESTONES.md#milestone-a--the-mod-is-born)), with the Claude Code plugin beside them (2a, 2026-11-28; [below](#the-claude-code-plugin-2a)) and the graphs and knowledge records in the commands and the pane (2b, 2026-11-28; [below](#graphs-and-knowledge-records-2b)), the browser UI's server and page beside them (3a, 2026-12-07; 3b, 3c and 3e, 2026-12-08) and the mod as its launcher (3d, 2026-12-08; [below](#the-launcher-and-the-glance-3d)), per [ADR 0001](../../adrs/mod/layer-enforcement.md) (four layers, dependencies down; a package is a folder `src/<layer>/<package>/`, its tests at `tests/<layer>/<package>/`):

```
lib/src/mod/
  .claude-plugin/plugin.json          the manifest: name apogee, version, engines (claude-code >=2.1.326),
                                      types, and the options binary, channel, and (3d) python and pane
  hooks/hooks.json                    names the hooks module: ./register.tsx
  hooks/register.tsx                  the composition root: every on(...) (session.start, command.run for
                                      /apogee, ui.render for the pane, tool.run for mcp__apogee__*), the options
                                      read once, $ handed down
  claude-code/                        the Claude Code plugin (2a), static files outside the layers: no hooks
                                      module, no build, never in the zip (below)
    .claude-plugin/plugin.json        its manifest: name apogee, version lib/release/VERSION's
    .mcp.json                         its one server: apogee mcp serve --profile knowledge, the apogee on PATH
    skills/apogee/SKILL.md            when to reach for Apogee: the situations, each with its tools
    dev/                              the dev variant: the same plugin naming apogee-dev, beside its own
                                      marketplace (apogee-dev); its skill a copy, held byte for byte
  types/index.d.ts                    the contract: the $.state values (apogee.binary, .tools, .jobs, .status,
                                      .pane, .web since 3d) and the document shapes the pane keeps
  src/infrastructure/discovery/       finding the binary: candidates, locate, the install hints
  src/infrastructure/runner/          the process runner: runProgram (process.run, every program; runBinary its
                                      use for apogee), superviseBinary (process.spawn)
  src/infrastructure/timer/           $.clock wrapped: now, after, every
  src/infrastructure/web/             the browser UI's launcher side (3d): options.ts (python, pane), python.ts
                                      (the ladder), server.ts (main.py start|stop, web.json through $.fs, the
                                      data folder from hookEnv, the platform, the opener)
  src/data/documents/                 the documents, tolerant: check, models list|status, train status, train
                                      versions, graph list (graphs.ts), knowledge list|query (knowledge.ts),
                                      the MCP server's frames, config get's one value; web.json (web.ts, 3d)
  src/data/state/                     the atoms: binary (binary-1), tools (tools-2), jobs (jobs-1), status (status-1),
                                      pane (pane-2), web (web-1, 3d)
  src/business/binary/                findBinary: the answer kept, the absence said once a session
  src/business/client/                the session's binary; readDocument, a command's document through the runner;
                                      isOlderBinary, a read the binary's parser refused (exit status 106 or 109)
  src/business/commands/              the /apogee set: plan (argv per word, the knowledge query's question after --),
                                      reads, the confirmed actions
  src/business/served/                apogee mcp serve, one exchange a run: listServed, callServed
  src/business/surfaces/              what the session start offers: the served tools, apogee_complete's offer;
                                      keepRegistered, what the engine took
  src/business/complete/              apogee_complete: the offer, each backend's bound, the spend checks, the
                                      one-shot's argv, the served path
  src/business/jobs/                  the async law: launchJob (a 30 s window, then a job), detachJob (a job
                                      from its start, begun from a timer), the lost jobs
  src/business/status/                the status line's reads and its poll
  src/business/web/                   the browser UI's decisions (3d): alive, launchWeb, stopWeb, openWeb, the
                                      link, the channel, the glance's poll
  src/business/pane/                  the pane's reads (serialized, kept), its visibility-scoped poll, and what it
                                      offers: Promote's runs and backends, Roll back's ledgers, the newest records
  src/presentation/notices/           the not-installed toast
  src/presentation/session/           the session start, in order
  src/presentation/commands/          /apogee: registered, its documents formatted (a graph's and a record's words
                                      shared with the pane), an older binary said with its update; confirm.ts,
                                      the one shown-command confirmation, shared with the pane
  src/presentation/tools/             the served tools, apogee_complete and apogee_job: registered, answered
  src/presentation/status/            the status line's words
  src/presentation/pane/              the pane: opened and looked at (open.ts), its words (words.ts), the glance's
                                      and /apogee web's words (glance.ts, 3d), its drawing and its presses (pane.tsx)
  web/                                the browser UI's server (3a), Python outside the layers: run as
                                      python3 -E -s web/server/main.py, never loaded by the engine (below)
    server/main.py                    the entry: the Python 3.9 floor checked first, then start | stop | status
    server/daemon.py                  start (verify the binary, the lock, reuse, the double fork), stop, status,
                                      the server's life (heartbeat, idle stop, SIGTERM)
    server/state.py                   web.json: written atomically 0600, read tolerantly, alive = pid + heartbeat
    server/httpd.py                   the ThreadingHTTPServer on 127.0.0.1:0: gate, cookie, header, routes,
                                      security headers, the API and the static page; since 3e /graph/<name>,
                                      the exported graph page under its own sandboxed policy
    server/gate.py                    the CLI's request_refusal (mux.cpp), rule for rule
    server/commands.py                the command table, its patterns, the reads (run_read) and the jobs
    server/events.py                  /events: the tabs, the keep-alive, publish, the replay a late tab gets (3c)
    server/stream.py                  the stream-json decoder and line splitter (3c)
    server/training.py                Watch: the active run followed through train pipeline attach, or polled,
                                      while a tab is connected; Kept, what a late tab is replayed (3c)
    static/                           the page (3b), plain ES modules, no build step (below): index.html,
                                      styles.css, icon.svg, app.js (the wiring), api.js (the one door),
                                      page.js (the loop), documents/ (the decoders), words/ (the words, pure),
                                      draw/ (the DOM); since 3c actions.js (Promote and Roll back), live.js
                                      (the live view's state) and draw/dialog.js (the confirm dialog, the toast);
                                      since 3e charts/ (loss.js, timeline.js: pure SVG descriptions), draw/svg.js,
                                      documents/graph.js and documents/query.js
    tests/                            the unittest suite (npm run test:python) and fake_apogee.py; static/ (the
                                      page's modules under node) and fixtures/ (answers, each with its source);
                                      never zipped
  tests/support/                      machine.ts (the scripted machine: commands, answers, the panes, the mocked
                                      clock), state.ts (the state, watched), apogee.ts (/apogee and the tools
                                      driven), pane.ts (the pane mounted on each surface, its words and buttons),
                                      recorded.ts (recorded documents), handmade.ts (hand-made ones), web.ts
                                      (3d: a python3 on the ladder, main.py as 3a's answers, web.json, openers)
  tests/<layer>/<package>/*.test.ts   claude plugin test's hermetic tests
  tests/architecture/layering/        the layering check (check.mjs) and its planted violations, run by node
  tests/claude-code/                  the Claude Code plugin's check, run by node (plugin.test.mjs), over
                                      recorded/: mcp serve --profile knowledge's listings, mcp presets' self row
  tests/pipeline/                     the pipeline's proofs, run by node: changed.test.mjs (changed.sh mod),
                                      workflow.test.mjs (mod.yml parsed and held to its shape, its gate and
                                      install steps run), package.test.mjs (the zip read back by unzip),
                                      validate-package.test.mjs (the stated skip's wording goldens); support.mjs
  scripts/package.mjs                 npm run package: the plugin zipped to build/apogee-mod.zip
  scripts/validate-package.mjs        npm run validate:package: that zip validated unpacked, or the skip said
  vendor/claude-code/index.d.ts       the 2.1.326 API declarations, vendored unmodified for tsc
  package.json, package-lock.json     the checks' toolchain: typescript 6.0.3 and the npm scripts
  tsconfig.json                       the API header's options; includes vendor/claude-code, hooks, src, types, tests
```

Outside this folder, at the repository's root, `.claude-plugin/marketplace.json` is the marketplace that serves the Claude Code plugin.

Not in git: `node_modules/`; `build/`, where `npm run package` writes the zip; and `.claude-plugin/types/`, the declarations the engine lays beside the mod each time it loads it from a folder. The mod's tsconfig never includes that folder, so a loaded mod's two copies do not collide.

**The layers' nouns.** The layering check holds each `$` noun to one layer: `process`, `fs`, `env` and `clock` (since 1b) to Infrastructure; `state`, `store` and the atom library (`atom`, `derive`, `memberOf`, `read`, `update` from `'claude-code'`) to Data; `ui`, `command`, `tool` to Presentation. `http` is refused everywhere (the client invariant), and the composition root and the contract reach none. The atom library counts however it is taken outside Data: imported or re-exported by name, or `'claude-code'` whole (`import * as`, `export *`). Its other rules: an upward or undeclared edge fails by name, nothing comes from outside the mod but `'claude-code'`, no `import()`, every file at `src/<layer>/<package>/`, every layer with a package and every package with its tests, and an empty graph refused. Outside `src/`, `hooks/` holds `register.tsx` alone and `types/` holds `.d.ts` files alone, importing nothing of the mod but each other; a JavaScript file in a layer is refused, since the engine loads it and the check cannot read it (ADR 0001's Landed note has the full list).

**Discovery** (`src/infrastructure/discovery/`), the macOS app's ladder mirrored (`lib/src/darwin/source/data/discovery/BinaryDiscovery.swift`):

| `channel` | Looked at, in order |
|---|---|
| `release` (the default) | the `binary` override, `~/.local/bin/apogee`, `~/.local/bin/apogee-dev`, `~/.local/bin/apogee-test` |
| `dev` | the `binary` override, `~/.local/bin/apogee-dev` — never the release binary |

A leading `~/` in the override is the home folder (`$.env.get('HOME')`). A place that does not exist is `not installed` and is not run; one that cannot be looked at (`$.fs.exists` rejects, as it does for a network location) is passed over with why, and the ladder goes on. Each one that exists is run as `<candidate> version` (10 s) and must print `apogee <version> …` first; a `channel:` line is kept as the binary's reported channel. Every place passed over keeps its reason. None answering is `{ kind: 'not-found', skipped }`, said once a session as a 10-second toast naming every place and why, then the install line: the README's `curl … install.sh | bash`, or `make -C lib/src/cli install MODE=dev` on the dev channel. Discovery runs awaited in `session.start`, after the engine's own start.

## The surfaces (1b)

Set up at `session.start`, awaited, after discovery: `/apogee` is registered whatever discovery found; with a binary, the server is listed, `apogee_complete` offered or not, the tools registered, and the status line's poll started. Each tool is registered on its own: one the engine refuses is toasted once and said by `/apogee`, the rest are registered all the same, and the session starts regardless. Every run is the binary discovery found, so a development load on the `dev` channel drives `apogee-dev` alone.

**The tools** (`mcp__apogee__<name>`, behind ToolSearch as an MCP server's are):

| Tool | What answers it |
|---|---|
| Every tool `apogee mcp serve` lists but `complete` (22 since the CLI's 54a, in v0.2.1: the native reads and the five status reads; 28 since its 58b, the six graph and knowledge reads after them), by its own name, description and schema | One run of `<binary> mcp serve` a call: the handshake (`initialize`, `notifications/initialized`) and one `tools/call` on its stdin, the reply read back from its stdout (the CLI's own client's way, `lib/src/cli/tests/scripts/py/mcp_serve_client.py`), within 120 s. The server's error result is the call's error, in its words. |
| `apogee_complete` (`prompt`, `backend`, `max_tokens`), offered only for a local, unmetered backend and saying so | Where the listing names the served `complete` (the person's config lists it under a backend's `mcp_serve:`): that tool, its backends its schema's `enum`, each at the bound the server's description says (`<name> (at most N tokens)`; the schema's `maximum` is only the widest), a bound left out never sent so the server holds each backend to its own. Otherwise the configured `llamacpp` and `mlx` backends of `models list` that chat (no `kind`, or `chat` or `vision`), only where `models status` names no active suite and a utility model that is unset or local and unmetered (the one-shot calls those, the served `complete` never does). Each is held to 1024 tokens a call, or its entry's own `max_tokens` when lower (`config get backends.<name>.max_tokens`): `<binary> complete -m <backend> -n <bound> --rag "" -- <prompt>` (retrieval off as the served complete has it; the prompt after `--`). A call runs within ten minutes on either path. With neither, it is not registered and `/apogee` says why. |
| `apogee_job` (`id`) | The job kept in `apogee.jobs`: still running and for how long, its answer or what it printed, why it failed, or lost (a copy of the mod that is gone left it running). Runs nothing. |

The listing is read once a session start (10 s); the names the mod registered are kept in `apogee.tools`, and the root's `tool.run` hook answers those alone, passing on any other `mcp__apogee__` name.

**The `/apogee` set** (`lib/src/cli/source/presentation/cli/` for each argv):

| Typed | Runs | Shows |
|---|---|---|
| `/apogee` (or `help`) | nothing | the binary driven (path, version, channel), the places passed over, the served tools and `apogee_complete` as offered, the set |
| `/apogee check` | `check --output-format json` | every row by section with its status and remedy, and the counts (the report is read whatever the exit status) |
| `/apogee models` | `models list --output-format json` | each backend and stored model by section, with its type, model, state and note |
| `/apogee train status` | `train status --output-format json` | what runs, the newest pipeline, the cycle, each active version, the recent runs |
| `/apogee graphs` (or `graph list`) | `graph list --output-format json` | every graph, a line each: its name, kind (`named` or `collection`) and size, or `not built`, or `unreadable: <why>`, and its last build (2b, [below](#graphs-and-knowledge-records-2b)) |
| `/apogee knowledge <question>` | `knowledge query --top-k 5 --rerank off --output-format json -- <question>` | the collection, the question and the retriever that ran, the search's notes, then the records best first: id, branch, discipline, capture time and score, the why and the decision under each (2b) |
| `/apogee promote <run> --as <backend>` | `train promote <run> --as <backend>`, after the yes | what it printed, or its status and last words |
| `/apogee rollback <backend>` | `train rollback <backend>`, after the yes | the same |
| `/apogee pane` | nothing itself: opens the pane (below), which reads | `Apogee's pane is open.`, or why it is not drawn yet or could not be opened |
| `/apogee web` | the Python ladder, then `<python> -E -s <root>/web/server/main.py start --binary <path> --channel <channel> --data <CLAUDE_PLUGIN_DATA>`, then the opener (3d, [below](#the-launcher-and-the-glance-3d)) | where the page runs and for which binary, the link, and whether it was opened; or why not |
| `/apogee web stop` | the ladder, then `main.py stop --data <CLAUDE_PLUGIN_DATA>` | whether a page was running, with the tabs it closed |

A field a document lacked is said under what is shown. Promote and rollback ask first (`$.ui.ask`: the exact command, `Run it` or `Cancel`); anything but `Run it`, a dismissed dialog included, runs nothing and says so. Neither CLI command has a `--yes`, so the confirmation is the one gate, and no `--yes` is ever passed. They run supervised (`$.process.spawn`), with no time of their own, each a job from its start: the command answers the job's id at once, and the run is begun from a `$.clock` timer, outside the command's dispatch, since the API ends a spawn when the dispatch that started it is abandoned. A toast says its end, and the status line is read back then. With no binary every word says where the mod looked and the install line.

**The async law** (`src/business/jobs/`): a completion gets a 30-second window on `$.clock`. Ended inside it, it answers there. Otherwise it goes on as a job (`complete-1`): the call answers the id at once, a 10-second toast says when it ends, and its outcome is kept for `apogee_job`. A confirmed promote or rollback is a job from its start (`promote-2`, `detachJob`, above). The newest 20 jobs are kept, the running ones always. A session start in a fresh copy of the mod marks the jobs an earlier copy left running lost, since their ends can no longer be heard.

**The status line** (`$.ui.status`): `Apogee: <backend> v<version> · <run state>`, `Apogee (dev)` on the dev channel. The backend is `models status`'s `chat` role (`no chat backend` when it reads `(unset …)`), the version that backend's `active_version` in `train status`'s `versions` (`(no promoted version)` without one), the run state `idle` or `training: <n> runs, pipeline <spec>, cycle pass` from `running`, `active_pipeline` and `cycle_active`. Read at the start, then once a minute (two read-only runs), and after a confirmed command ends; never two at once, each read waiting for the one before it, so a read-back lands after any poll read begun before the command wrote. When the latest read failed, or the reading is two minutes old, the line keeps what it last read and adds `· stale: read <age> ago; <why>`; before any reading it says `status unread: <why>`. Fields the documents lacked are said (`· lacked: …`). With no binary there is no line.

## The pane (1c)

Since 3d this is the **detailed pane**, drawn when the `pane` option is `detailed` (kept for v0.2.4) and on Windows; the default is the glance ([below](#the-launcher-and-the-glance-3d)). The widget's one line is the same in both.

`/apogee pane` opens it: `$.ui.open({ id: 'apogee', title: 'Apogee' })`, the person's command, so it is placed at any width (docked beside the transcript in the desktop app and the fullscreen terminal, inline otherwise); nothing opens it unasked. The root's `ui.render` hook on `{ component: 'Pane', requestId: 'apogee' }` draws it (`drawPane`), its `.catch` drawing the fault in its place. It opens whatever discovery found: with no binary it shows the absence toast's words and reads nothing.

**What it shows**, every value from a document, a line of text a row with its buttons after it (`words.ts`):

| Section | From | Lines |
|---|---|---|
| The heading | the binary found, `apogee.jobs` | `Apogee <version> · <channel> channel` and **Read again**; each confirmed command still running |
| Backends and models | `models status`, `models list` | the roles, `field: value`; the rows by section (`backend · type · model · state`, an MLX row's kind beside its type), each note under its row |
| Training | `train status` | what runs, the newest pipeline, the cycle (the lines `/apogee train status` says: a history it could not read as `Cycle: history unreadable -- <path>: <reason>`, a dead pass's lock as `stopped -- cycle.lock is left; remove <path> to run again`, said once as the cycle's state or on a `Cycle lock:` line of its own); the recent runs, each with its gate where gated, **Promote** on a `complete` one |
| Version ledger | `train versions` | the document as-is: each ledger and its active version, **Roll back** where a version below it is listed; each version with every field it carries |
| Knowledge (2b) | `graph list`, `knowledge list` | **Graphs**: every graph in `/apogee graphs`' words. **Newest records**: the first five `knowledge list` lists (newest first), each with its branch, discipline and capture time and its intent dim under it, then how many more. No button of its own |

Each document not read yet is `Reading <document>…`; one that failed is the command and why; one that failed after a good read keeps it, `Shown as read <age> ago; the latest read failed: …`; a field it lacked is `<document> lacked: <fields>`. Empty is said: `No backends configured and no models stored.`, `No backend is configured.`, `Nothing trained yet: no runs, no pipeline, no cycle.` (only when the document names no cycle history, readable or not, and no lock), `No version promoted yet.` As a widget (the desktop app's minimized form) it is one line, `Apogee: <what runs> · <each active version>`, with no buttons: a document not read yet is `training unread` or `ledger unread`, one that failed with no good read before it is `training read failed` or `ledger read failed`, and a good read kept past a later failure carries its age, `(read 10 min ago; the latest read failed)`.

**Its buttons.** **Promote** opens a pick of the configured `llamacpp` and `mlx` backends `models list` names, each once, and **Cancel**; a backend not listed is `/apogee promote <run> --as <backend>`, said under the pick. With no `models list` to pick from, the pick says which: `models list is still being read, so no backend can be picked yet` or `models list gave no document, so no backend can be picked`, never that it names none; a good read kept past a later failure still offers its backends. A backend picked, or **Roll back**, asks as `/apogee` does (`src/presentation/commands/confirm.ts`, shared): `$.ui.ask` with the exact command, `Run it` or `Cancel`, the argv `plan.ts`'s `promotePlan` and `rollbackPlan` make. Only `Run it` runs it, supervised, as a job from its start; its answer is toasted, and its end too.

**Its reads** (`src/business/pane/`): all six documents (1c's four, and since 2b `graph list` and `knowledge list`) when it opens (begun from a `$.clock` timer, outside the command's dispatch), on Read again, and after every confirmed command ends while it is open, the pane's and `/apogee`'s alike (read back, never mirrored). Every read of the pane waits for the one before it. **The poll**: `train status` every 15 s, one read-only run, only while the pane is shown: before each tick's read `$.ui.panes()` must list it open, placed and the tab in front. A hidden tick reads nothing; a closed pane ends the poll; a read still running is not started twice; one poll a copy. A session start resumes a pane the engine kept open across a reload. The state is `apogee.pane` (shape `pane-2` since 2b): each document as last read (and whether the latest attempt was one the binary is too old for), and the run whose backend is being picked.

**Its tests** loop over `terminal` and `desktop` (`tests/support/pane.ts`'s `SURFACES`, as reference.md advises), the machine answering `$.ui.open` and `$.ui.panes()`; a test hides the pane by its row or closes it by emptying the list.

## Graphs and knowledge records (2b)

The CLI's 58b serves the graphs and the knowledge records; 2b (2026-11-28) shows them to the person. Claude needed nothing new: 1b's registration takes every tool the server lists but `complete`, so a binary with 58b gives a session `list_graphs`, `graph_stats`, `graph_report`, `knowledge_list`, `knowledge_info` and `knowledge_query` by their own names (28 served tools, held to a recording of the branch build by `tests/presentation/tools/tools.test.ts`).

**The documents** (`src/data/documents/graphs.ts`, `knowledge.ts`):
- `graph list`: each row's name, kind, `built`, nodes, edges, `last_build` (null is none) and a store's `error`. Its `collections` and `sources` are not read.
- `knowledge list`: the collection and its records, newest first.
- `knowledge query`: the records best first with their scores, the retriever, `reranked` and the notes.

A record is read for its id, intent, decision, status (its branch), discipline, link, timestamp and `supersedes`, never its provenance or `raw_ref`. `graph stats` is not read: each `graph list` row is the stats read itself.

**The two words.** `/apogee graphs` and `/apogee knowledge <question>` are in the set's table above. The question is every word after `knowledge`, one space between them, passed after `--`. The query never reranks, as the served `knowledge_query` never does (a rerank is a generation call), and keeps the CLI's default branch, `shipped`. A record's date is its `timestamp`, whole, said `captured <timestamp>`. With nothing that answers: `No record answers it.` With no graph: `No graph yet: none is configured, and no collection holds one.` With no question: the usage, and nothing runs.

**An older binary.** A read that exits 106 (CLI11's RequiredError: `graph` with no `list`) or 109 (its ExtrasError: `knowledge query` with no `--output-format`) with no document is one the binary predates (`isOlderBinary`, `src/business/client/client.ts`; the macOS app's 109 rule, `DocumentOrText.swift`). The two commands and the pane's Knowledge section then say so: `Apogee 0.2.1 at <path> is too old to list graphs: graph list --output-format json came with Apogee 0.2.2, and this binary refused it. Update it with: <its channel's install>`. The install named is the README's one-liner on release (never `apogee update`, which a binary that old does not have), `make -C lib/src/cli install MODE=dev` on dev and `MODE=test` on test, by the channel the binary reported, else the place it was found. Every other read keeps its own failure words. Any failure that is no refusal of the words, such as no config or no record ever captured, is said in the CLI's words.

**In the pane**, the Knowledge section comes last (the table above). Its two documents are read with the others (at the open, on Read again, after a confirmed command) and never polled. On a binary too old for `graph list`, the Graphs half says so while the records, 37c's long-served `knowledge list`, are still drawn. The section has no refresh button: refreshing a graph or a collection is the CLI's (58d serves it to Claude where the person lists it).

**The recordings** (`tests/support/recorded.ts`, the block after 1b's) are the branch build's documents. Its comment says how they were taken: `env -i` and throwaway homes under the session scratchpad, mock backends, a code graph, a collection's graph, an unbuilt named graph, one whose store is no database, and six captured records. They are `graph list`'s three, `knowledge list`'s, two `knowledge query`s, the refusal where no record was ever captured, and the server's 28-tool listing and a `list_graphs` call. An older binary's two refusals are hand-made in `tests/support/handmade.ts` in CLI11's shape, since only the branch build is run. Record them again from the branch build the same way when the CLI changes a document.

## The Claude Code plugin (2a)

`claude-code/` is Apogee for Claude Code: a plugin of static files (2a, 2026-11-28), the Claude Code half of the user's "both hosts" call, beside the desktop mod above. It has no hooks module, no TypeScript and no build, so ADR 0001's layers have nothing to hold there; the layering check does not read it, and the zip leaves it out. It shares no code with the desktop mod.

| File | What it is |
|---|---|
| `.claude-plugin/plugin.json` | `name` `apogee`, `version` (always `lib/release/VERSION`'s), a description, the author and the repository's MIT license. No hooks, commands, agents, options or engine floor. |
| `.mcp.json` | One server, `apogee`: `"command": "apogee"`, `"args": ["mcp", "serve", "--profile", "knowledge"]`. That is the coding host's entry `apogee mcp presets` prints (`self`'s `coding_host_entry`, the CLI's 58c), its name and argv exactly; the entry's command is the binary's own path, and the plugin's is the `apogee` on the person's `PATH`. The profile leaves out the 8 file and git tools Claude Code has of its own, and the server introduces itself with the person's inventory each time it starts (the CLI's 58a). |
| `skills/apogee/SKILL.md` | When to reach for Apogee: the person's indexed documents and decisions (`search_documents`, `knowledge_query`), how code in a project they built a graph of connects (`graph_query`, `graph_path`, `graph_explain`), their local models (`models_status`), and what exists now (`list_collections`, `list_graphs`, `knowledge_list`); then, under **Only where the server offers them**, a bounded side task for a local model (`complete`, the CLI's 54b) and a listed graph's or collection's refresh (`graph_update`, `collection_refresh`, 58d). It names tools and situations only, never what the person has: that is the server's introduction. Its code spans are tool names only (and the server's), so the check reads each one as a claim. |
| `dev/` | The dev variant: the same manifest, its description naming `apogee-dev`; `.mcp.json` naming `apogee-dev` with the same argv; the skill, copied byte for byte; and `.claude-plugin/marketplace.json`, a marketplace named `apogee-dev` whose one plugin is the folder itself (`"source": "./"`). The repository's marketplace never lists it. It is a whole plugin because a manifest's `mcpServers` adds to the folder's `.mcp.json` rather than replacing it, a `skills` path must start with `./` and may not climb out of the folder, and `validate --strict` fails a linked folder. |

**The marketplace.** `.claude-plugin/marketplace.json` at the repository's root is named `apogee`, owned by `QuantumCompiler`, and lists one plugin: `apogee`, at `./lib/src/mod/claude-code`, its description the manifest's and its version left to the manifest (at install the manifest's wins, and validate warns when an entry's differs). `/plugin marketplace add QuantumCompiler/Apogee` reads it from the repository's default branch, `stable`, so a release's merge is the plugin's release and there is no separate artifact; `/plugin install apogee@apogee` then installs it (on Claude Code 2.1.275 or later, `/plugin install apogee --marketplace QuantumCompiler/Apogee` does both, the validator's advice).

**The check** (`tests/claude-code/plugin.test.mjs`, 8 tests under `npm run test:node`, so every runner keeps it), hermetic:
- the folder holds exactly the seven files above: static files only, no slash command, hook or status line;
- the manifest is `apogee` at `lib/release/VERSION`'s version and declares no component of its own;
- `.mcp.json` is one server, `apogee`, `command` and `args` alone, the argv the recording was taken with and the coding host's entry from the recorded `mcp presets` (its name, its argv, its command's file name);
- the recording is the knowledge profile's: 20 read-only tools with no config, none of the 8 host tools, and `complete`, `graph_update` and `collection_refresh` after them where a config offers them, the introduction present;
- every code span of the skill is a served tool (or `apogee`), every snake_case word too, the ticket's situations each named with its tools, and the three offered-only tools named under **Only where the server offers them** alone, never in the description;
- the dev variant is the release plugin but for `apogee-dev`, its skill the release's byte for byte, served by `apogee-dev`'s marketplace from `./`;
- the root marketplace serves the release plugin alone, `apogee@apogee`, overriding nothing.

Its recordings are in `tests/claude-code/recorded/`: `capture.json` says how they were taken (the binary, the argv, the requests on its stdin), `serve-knowledge.jsonl` and `serve-knowledge-offered.jsonl` are `apogee mcp serve --profile knowledge`'s stdout with no config and with `complete`, a graph's `update` and a collection's `ingest` listed, byte for byte, and `presets-self.json` is `mcp presets --output-format json`'s `self` row, the binary's path written as `/Users/someone/.local/bin/apogee`. A tool the CLI renames fails the skill's check once the listing is recorded again; record it the way `capture.json` says, in throwaway homes, with the branch build. `npm run validate:claude-code` is the dev-host gate beside it, in `check`: `claude plugin validate --strict` over `claude-code`, `claude-code/dev` and the root marketplace. No runner runs it; its directory checks warn only of the icon.

**A release roll** moves both manifests' `version` with `lib/release/VERSION`: `changed.sh mod` declares that file and the root marketplace, so a bump runs the mod's pipeline, whose check fails until the two manifests say the new number.

### Trying it: a development install drives apogee-dev

A live pass installs the dev variant, which runs `apogee-dev` over `~/.apogee-dev`, never the production `apogee` (the dev channel law, [CLAUDE.md](CLAUDE.md#working-process)):

1. `make -C lib/src/cli install MODE=dev` puts `apogee-dev` in `~/.local/bin`, which must be on the `PATH` Claude Code starts servers with. Give it something to read: `apogee-dev embed ingest <collection> <folder>`, `apogee-dev graph build --source <tree> --graph <name>`.
2. In Claude Code: `/plugin marketplace add <this checkout>/lib/src/mod/claude-code/dev`, an absolute path, then `/plugin install apogee@apogee-dev`. (`claude --plugin-dir lib/src/mod/claude-code/dev` loads it for one session instead.)
3. `/mcp` lists the `apogee` server, its 20 tools (more where the config offers `complete` or a refresh) and its instructions; a question about an indexed document or a graph should reach `search_documents` or `graph_query`.
4. Afterwards, uninstall the plugin and remove the `apogee-dev` marketplace from `/plugin`.

Install one of the two at a time: the release plugin and the dev variant are both named `apogee`, with a server `apogee` and a skill `apogee:apogee` each.

## The web server (3a)

`web/` is the browser UI's server ([MILESTONES](MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): a small Python package, standard library only, Python 3.9 or newer (macOS's own `/usr/bin/python3` is 3.9.6), outside the four layers. The engine never loads it; the mod's 3d runs it. It is the SPEC's one port (the user's narrowing of 2026-12-05): `127.0.0.1` only, token-gated, a fixed table of commands, `apogee` still driven over pipes, and the mod's TypeScript still opening none.

```
python3 -E -s web/server/main.py start --binary <path> --channel <release|dev> --data <dir>
    [--idle-seconds 1800] [--heartbeat-seconds 10] [--foreground]
python3 -E -s web/server/main.py stop --data <dir>
python3 -E -s web/server/main.py status --data <dir>
```

Exit statuses: 0 done, 1 failed (its words on stderr), 2 usage, 3 Python older than 3.9 (the version found said, before anything else is imported), 4 the binary refused (`<path> version` must answer `apogee …` first, and a `channel:` line, when it says one, must be `--channel`), 5 a live server for another binary or channel. `start` verifies the binary, takes `<data>/web.lock` (`flock`), reuses a live server for the same path and channel (`"reused": true`), clears a dead one's state, or detaches a new one (fork, `setsid`, fork; `/`, umask 077, its streams `/dev/null`, every other inherited descriptor closed), waits up to 10 s for its word through a pipe, and prints the state as one JSON line **without the token**. `--foreground` serves in the calling process (the tests' and a developer's form). `stop` sends SIGTERM and waits 5 s; a live pid whose heartbeat is stale is another process the system gave the number to, never signalled, its state removed. `status` prints the state without the token and `alive`.

**The state file**, `<data>/web.json` (mode 0600, written whole through a temp file and `os.replace`; the folder made 0700 when `start` makes it): `shape` (`web-1`), `host` (`127.0.0.1`), `port`, `token`, `pid`, `binary` (`path`, `channel`, `version`: the first line `version` answered), `python` (`path`, `version`), `started_at`, `heartbeat_at` (UTC to the second, rewritten every heartbeat and when a tab opens or closes or a job ends), `tabs`, `jobs`, `idle_stop_seconds`. Alive is the pid running and the heartbeat at most 30 s old. The launch URL is `http://127.0.0.1:<port>/open?token=<token>`, derived, never stored. `<data>/web.log` (1 MiB, one rotation) logs starts, stops, refusals (the echo only), opens, plans and each command's name and exit, never the token, the session secret or a request line.

**Every request**, in order: the gate (`gate.py`: the CLI's Host and Origin rules from `mux.cpp`, 403 `{"error": <the CLI's words>}`, the refused value echoed to 200 bytes mended to UTF-8; every value of a repeated header held to the rule); GET and POST only (anything else 405, and no `Access-Control-*` header is ever sent); `GET /open?token=<t>` (compared with `hmac.compare_digest`; 303 to `/` with `Set-Cookie: apogee_web_<port>=<session secret>; HttpOnly; SameSite=Strict; Path=/`, or 403 setting nothing); the cookie on every other path (403 without it: JSON on `/api/` and `/events`, a short page elsewhere, saying `open it from Claude: /apogee web`); `X-Apogee-Web: 1` on every `/api/` request. Every answer carries the CSP (`default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; frame-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'`; `frame-src 'self'` since 3e), but `/graph/<name>`'s, whose policy replaces it (below), `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, `Cache-Control: no-store` and `Server: apogee-web`.

**The API.** `GET /api/state` (the state but the token); `GET /api/read/<name>?<param>=…` (`{name, command, exit_code, document, text, stderr, ms, at}`: the document parsed whatever the exit status, `null` when not JSON; `text` for `version` and `graph-html`; stderr's last 64 KiB; a read bounded at 30 s, then 504 with `error`; one that cannot start, 502); `POST /api/plan/<action>` with a JSON object of its parameters (`{plan, command}`, the command as `shownCommand` writes it); `POST /api/run/<plan>` (`{job}`; 409 for no plan, a used one, one older than 120 s, or while another action runs, naming it); `GET /api/jobs` (each job's command, state, exit code and its last 200 lines of each stream); `GET /events` (`hello` with the public state, then `job` events: `started`, `line` with its stream, `ended` with its exit code; a `: keep-alive` comment every 15 s). An unknown name is 404, a parameter outside its pattern 400, and in neither case does anything run.

**The command table** (`commands.py`), the only argv ever run, after the binary's path, with no shell: `version`; `roles` (`models status`), `models` (`models list`), `training` (`train status`), `ledger` (`train versions`), `graphs` (`graph list`), `knowledge` (`knowledge list`), each `--output-format json`; `pipeline?id=` (`train pipeline status <id>`), `graph-report?graph=`, `graph-stats?graph=`, `graph-html?graph=` (`graph export html --graph <g> -o -`), `knowledge-query?question=` (`knowledge query --top-k 5 --rerank off --output-format json -- <q>`); the actions `promote` (`run`, `backend`: `train promote <run> --as <backend>`) and `rollback` (`backend`). A name or id matches `[A-Za-z0-9_][A-Za-z0-9._:@/-]{0,127}` whole; a question is 1 to 1,000 characters with no NUL or line break. A row is added only by the item that needs it, with its argv test.

**The lifetime.** One server per data folder (the mod's data folder is per plugin id, so a `--plugin-dir` load and an installed mod keep their own), reused by every session, outliving Claude Code. It stops itself when no `/events` stream has been open for `--idle-seconds`, counted from its start and again from a tab's close or a job's end, never while a job runs; on SIGTERM or SIGINT it ends, and either way removes its state file. The environment it was started with is passed to `apogee` unchanged.

**The tests** (`web/tests/`, `npm run test:python`, about 20 s): `test_gate.py` (the Host and Origin matrices, the echo), `test_session.py` (the token, the cookie, the header, 405, the security headers, the static root), `test_commands.py` (each row's argv from the fake's log, the patterns, the bound), `test_actions.py` (plans, jobs, `/events`), `test_daemon.py` (`main.py` run as the mod runs it: the state file, the detach, reuse, the heartbeat, the idle stop, `stop`, `status`, exits 2 to 5, the log, the version gate), since 3b `test_static.py` (the page as served: types, CSP, every imported module, nothing inline or from outside, each page read's argv), and since 3c `test_stream.py` (the decoder, torn lines) and `test_training.py` (a run followed and polled, the replay to a late tab, the re-attach after a reload, a tab far behind), and since 3e `test_graph_route.py` (the graph route: its policy, the name, the cookie, a failure's words). The fake answers a list of answers in turn and tails a file into an attach (`tail`, `tail_seconds`). `fake_apogee.py` is copied into each test's temp folder as `apogee` and logs every argv; every socket is loopback and every wait has a deadline. Run the floor too where it is at hand: `/usr/bin/python3 -m unittest discover -s web/tests`.

## The browser page (3b)

`web/static/` is the page the server serves ([MILESTONES](MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane)), at parity with the pane and drawn as [design 2a](../design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) draws it: plain ES modules, one stylesheet and an SVG icon, no build step, no library, nothing loaded from outside the server, and nothing inline (the server's CSP allows `'self'` alone, so no `<script>` body, no `style=` and no `element.style`).

- **One door.** `api.js` alone fetches: `/api/read/<name>` (a row of the command table by name) and `/api/jobs`, each with `X-Apogee-Web: 1` -- and since 3c `/api/plan/<action>`, `/api/run/<plan>` and the `/events` source, and since 3e the graph frame's address, `/graph/<name>`, which it names and never fetches. The page names no command and builds no argv; a new read is a new row in `commands.py` first (3a's rule), then its name in `words/words.js`'s `READS`.
- **Pure where it can be.** `documents/` decodes (`reader.js`, the mod's `document.ts` ported: unknown fields ignored, a missing one noted under its path) and `documents/answer.js` says what an answer gives: a document whatever the exit status, an older binary (106 or 109 and no document), an empty knowledge store before the CLI's 65a, or a failure in the CLI's words; `nextRead` keeps the last good reading beside a later failure. `words/sections.js`'s `pageFace(state, now)` is design 2a's `WebPageViewModel.face()`; `page.js` is the loop over an injected server, clock and visibility. Node tests all of them (`web/tests/static/*.test.mjs`, in `npm run test:node`) over `web/tests/fixtures/`.
- **The DOM is drawn, never written as HTML.** `draw/dom.js`'s `h(tag, {class, …}, …children)` sets text as text nodes; a document's words are never markup. `test_static.py` holds the files to it (no `innerHTML`, no `eval`, no dynamic import, only `api.js` fetching).
- **The loop**: on open and on Read again (its button or `r`), `version`, the server's jobs, then `roles`, `models`, `training`, `ledger`, `graphs` and `knowledge`, one at a time; every 15 s while the tab is visible (`document.visibilityState`), jobs and `training` again, and nothing while it is hidden. `1`–`7` go to the sections.
- **The words are design 2a's** (`lib/design/prototype/source/presentation/mod/Models/WebWords.ts`), the pane's where the design is silent; a word the design has that 3b does not show yet is in 3b's MILESTONES entry. **The look** is `styles.css`: the design's tokens (Graphite Light and Dark by `prefers-color-scheme`, High Contrast by `prefers-contrast: more`) and the system's fonts.
- **The fixtures** are answers in `/api/read/<name>`'s shape, each with its `source`: recorded from the branch build in a throwaway home (`apogee config init`, `config add-backend clerk --type mock`, `config set-default clerk`; never `~/.apogee`), design 2a's populated ones named as theirs, and hand-made failures in the CLI's exact shape. Record again when the CLI changes a document the page reads.
- **A look by hand**: start a server over the build-tree binary in a scratch home (`env -i HOME=<scratch> APOGEE_HOME=<scratch>/ah PATH=/usr/bin:/bin python3 -E -s web/server/main.py start --binary <build tree>/apogee --channel release --data <scratch>/data`), open `http://127.0.0.1:<port>/open?token=<token>` from `<data>/web.json`, and `main.py stop` it after.

## Actions and live training (3c)

[MILESTONES](MILESTONES.md#2026-12-08--web-actions-and-live-training-backlog-item-3c-promote-roll-back-and-live-training-in-the-browser). **Promote and Roll back**: the page plans (`POST /api/plan`, which runs nothing), shows design 2a's dialog with the exact command (`draw/dialog.js`; Cancel focused, Escape cancels, Tab held in it), runs the plan once on Run it (`POST /api/run/<id>`), polls `/api/jobs` each second until the job ends, then re-reads jobs, the ledger, models and training and says the outcome. For binaries at or above `commands.JSON_ACTIONS_SINCE` the rows add `--output-format json` and the outcome summarises the answer; an older one is said by its exit and words. One action runs at a time; `actions.js` holds the targets (Promote for a complete run whose gate did not fail, Roll back to the newest unpruned version below active) and the words.

**Live training**: while a tab holds `/events`, `training.Watch` reads `train status` every 5 s; when `active_pipeline` names a run it runs `train pipeline attach <id> [--after N] --output-format stream-json` and publishes each decoded event as a `training` frame (`following`, `event`, `polled`, `ended`). A binary that refuses the words (106/109) or a run with no log is polled with `train pipeline status <id>`. With no tab, attach ends and the run and its last seq are kept, so a reload resumes after it; a late tab is replayed `Kept`'s frames before its hello. `live.js` folds the frames; `words/live.js` says them.

**A look by hand** with a run: as 3b's, then `train pipeline run` a mock pipeline in the same scratch home (a second `env -i` shell) and watch the Training card; Promote and Roll back act on that scratch home's ledger only.

## The richer views (3e)

[MILESTONES](MILESTONES.md#2026-12-08--web-richer-views-backlog-item-3e-the-loss-chart-the-ledger-timeline-the-embedded-graph-and-knowledge-search). **The embedded graph**: `GET /graph/<name>` (behind the cookie, no header: a frame sends none) unquotes the name, holds it to the table's pattern (400 and nothing run otherwise) and runs the `graph-html` row. Its page is served under `httpd.GRAPH_HEADERS`, in place of the page's policy: `sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; connect-src 'none'; frame-ancestors 'self'; base-uri 'none'; form-action 'none'`. The page frames it as `<iframe sandbox="allow-scripts" src="/graph/<name>">` (`api.js`'s `graphPage`), never `srcdoc`, which would inherit the page's policy. An opaque origin: no cookie, no `/api/`, nothing of the page. A failed export is 502 plain text in the CLI's words under the same policy. Never add `allow-same-origin`: `test_static.py` refuses it anywhere in `static/`.

**The charts** are pure functions in `static/charts/` from data to an SVG element description (`{tag, attrs, children, text}`), tested under node, drawn by `draw/svg.js`; their colours are classes in `styles.css` over the tokens (no inline style, no `fill`/`stroke` attributes). `loss.js` draws loss against iteration per stage from the live view's points (`live.js` keeps one per `iteration`, thinned past `MAX_POINTS`); `timeline.js` places a ledger's versions in the order of `promoted_at` and lists the undated apart.

**The graph view and search** are reads of the table's rows through `page.js`: `openGraph(name)` reads `graph-report` then `graph-stats` with `{graph}`, `search(question)` reads `knowledge-query` with `{question}`, trimmed, nothing for an empty one; `api.js`'s `read(name, params)` sends the parameters as a query string. `draw/page.js` draws the live view, the opened graph's report and the search's answer into slots of their own, so the frame is not reloaded and the search box not redrawn on each read; `/` puts the cursor in the box.

**A look at the frame**: the desktop app's built-in browser pane refuses every sandboxed frame itself (`net::ERR_BLOCKED_BY_CLIENT`); look in a real browser, or in the design app's Playwright Chromium (`lib/design/prototype/node_modules/playwright`), headless, from a scratch script.

## The launcher and the glance (3d)

The mod launches the browser UI ([MILESTONES](MILESTONES.md#2026-12-08--web-launched-from-the-mod-backlog-item-3d-the-mod-launches-its-browser-ui)); it never speaks to it. `$.http` stays no layer's: the TypeScript runs `main.py` and the opener through the runner (`runProgram`) and reads `web.json` through `$.fs`.

- **The Python ladder** (`src/infrastructure/web/python.ts`): the `python` option (trimmed, a leading `~/` the home folder), `/opt/homebrew/bin/python3`, `/usr/bin/python3`; never `PATH`. Each is looked at (`$.fs.exists`) and asked `-E -s -c "import sys; print('%d.%d.%d' % sys.version_info[:3])"` within 10 s; the first at 3.9 or later is taken. On macOS `/usr/bin/python3` is asked only once `/usr/bin/xcode-select -p` exits 0, since without the Command Line Tools it is a stub that asks to install them. A Python found is kept in `apogee.web` for the session; none is looked for again at the next launch. None found is said with every place and what it answered (`not set`, `not found`, `3.8.9, older than 3.9`, `not asked: the Command Line Tools are not installed …`).
- **The launch** (`launchWeb`, `/apogee web` and the glance's Start): the platform from `$.session.info()` (`windows` has no page: said, nothing run; a hosted session counts as `unknown`); the ladder; the data folder, `CLAUDE_PLUGIN_DATA` from `$.process.hookEnv()`; `web.json` read, and a live server for another binary or channel refused with `/apogee web stop` as the way; then `main.py start --binary <discovery's path> --channel <the binary's own release or dev, else the channel option's> --data <folder>` (30 s), which reuses a live server for the same binary and channel or starts one and returns once it has detached; `web.json` read again for the port and token; the link `http://127.0.0.1:<port>/open?token=<token>` handed to `/usr/bin/open` (macOS) or `xdg-open` (Linux), none elsewhere. `main.py`'s exit 5 is said as another binary's server; 3, 4 and 1 in its own last stderr line, with the status.
- **The stop** (`stopWeb`, `/apogee web stop` and Stop): the ladder, then `main.py stop --data <folder>`, asking nothing (no store changes; the next Open starts it again); `web.json`'s `tabs` read first, so the words say how many tabs lost the page.
- **The glance** (`src/presentation/pane/glance.ts`, design 2a's `PaneGlance`): the widget's line (`glanceText`, over the pane's own reads); the status (`running, since <stamp> UTC`, not running, starting, the Python not found with each place, another binary's server, a stale heartbeat as not running with its age, `web.json` unreadable); the facts (Tabs, Jobs, Drives, Runs on, Heard from); a Markdown link whose text elides the token (`http://127.0.0.1:<port>/open?token=…`); **Open** (only where there is an opener), **Copy link** (`$.ui.copy` with the press's surface) and **Stop**, or **Start**; what the last press did, or the idle stop's minutes; and the line saying the detailed pane is behind the `pane` option. Alive is a heartbeat at most 30 s old (`ALIVE_MS`). The state file is read at the open and every 15 s while the pane is shown (`startWebPoll`, the pane's rule), beside the pane's own reads.
- **The state** is `apogee.web` (shape `web-1`): the platform, the Python found or every place tried, the server as last read (`running`, `stale`, `none`, `unreadable`) with the link inside it, whether a start is under way, and what was last said. The link with its token lives there and in `/apogee web`'s answer; no drawing shows the token.
- **Its tests** (`tests/infrastructure/web/`, `tests/business/web/`, `tests/presentation/commands/web.test.ts`, `tests/presentation/pane/glance.test.tsx`, `tests/data/documents/web.test.ts`) run over `tests/support/web.ts`: a python3 that answers the probe and runs a `main.py` behaving as 3a's over the machine's files (reuse within 30 s of the heartbeat, exit 5 with its recorded words, `stop`'s two answers), `web.json` in its recorded shape, and both openers. No real Python, server or browser.

## The contracts the mod builds against

- The `--output-format json` documents (models list|status, train status, train versions, check, …) — measured live by the mod spike (2026-10-21); `train versions` is the ledger shape http-api.md's `GET /v1/admin/training/versions` documents, read by the pane since 1c; the tests read the recordings (`lib/src/darwin/tests/business/reads/Fixtures/`, copied into `tests/support/recorded.ts`).
- `train promote <run> --as <backend>` and `train rollback <backend>` — text out, no `--yes` and no question of their own (`train.cpp`).
- Machine mode, for anything session-grade later.
- `graph list` and `knowledge query` with `--output-format json` (the CLI's 58b) and `knowledge list --output-format json` (37c) — the graph and knowledge documents 2b reads ([above](#graphs-and-knowledge-records-2b)), recorded from the branch build into `tests/support/recorded.ts`.
- `apogee mcp serve` (the hidden `__mcp-tools` its alias) — the MCP server, reached one exchange a run (above): 22 read-only tools since the CLI's 54a, the spike's 17 plus the five status reads (`models_list`, `models_status`, `train_status`, `train_versions`, `check`), and 28 since its 58b, with `list_graphs`, `graph_stats`, `graph_report`, `knowledge_list`, `knowledge_info` and `knowledge_query` after them, each answering with its command's JSON document byte for byte (`graph_report` its Markdown); since the CLI's 54b also `complete`, the one tool not read-only, listed only where the person's config lists it under a local backend's `mcp_serve:` (absent otherwise -- the mod's fallback is the CLI path); the registration JSON printed by `apogee mcp presets`.

## Build & test

From `lib/src/mod/`, with node 26 and npm (Homebrew's, at `/opt/homebrew/bin`):

```sh
npm ci                                   # TypeScript 6.0.3 into node_modules/, from the lock file
npm run check                            # the seven below, in order; exit 0 when the mod is sound
npm run typecheck                        # tsc -p . (against vendor/claude-code, no engine needed)
npm run layering                         # the layering check over the tree: "layering: N files and M imports hold ADR 0001"
npm run test:node                        # node --test "tests/**/*.test.mjs" "web/tests/**/*.test.mjs": the check's planted violations, the pipeline's proofs, the Claude Code plugin's check, the browser page's modules (3b)
npm run test:python                      # python3 -m unittest discover -s web/tests: the web server's suite (3a), Python 3.9 or newer
npm run validate                         # claude plugin validate --strict .
npm run validate:claude-code             # the same over claude-code/, claude-code/dev and the root marketplace
npm run test:plugin                      # claude plugin test .: every tests/**/*.test.ts(x), hermetic
npm run package                          # build/apogee-mod.zip: the plugin a person loads, zipped (the pipeline's artifact)
npm run validate:package                 # that zip, unpacked, through claude plugin validate --strict -- or the skip, said
```

`validate`, `validate:claude-code` and `test:plugin` run `$CLAUDE`, or `claude` on PATH when it is unset, and need **Claude Code 2.1.326 or newer**: an older CLI refuses the layered module (2.1.289: `$ is followed only into a function declared in this same file, never across an import`). Point `CLAUDE` at a newer binary when the one on PATH is older, for example the desktop app's engine: `CLAUDE="$HOME/Library/Application Support/Claude/claude-code/<version>/<build>/claude.app/Contents/MacOS/claude" npm run check`. `test:node` builds throwaway commits in a `git clone --shared` under `$TMPDIR`, never in this checkout, and removes it after; it also runs the Claude Code plugin's check (`tests/claude-code/`), which reads that folder, the root marketplace and `lib/release/VERSION`.

Adding a package to the toolchain: `npm install --save-exact <name>` (only what the mod's checks need; the plugin itself imports nothing from npm). Moving the engine floor: replace `vendor/claude-code/index.d.ts` whole with the new build's `claude-code.d.ts` (its first line names the build), raise `engines` in plugin.json, and run `npm run check`.

`check` is the dev-host gate and stays the seven above; `package` and `validate:package` are the pipeline's last two steps, and a developer can run them too.

**The zip** (`scripts/package.mjs`): `.claude-plugin/plugin.json`, `hooks/`, `src/`, `types/` and (since 3a) `web/server/` and `web/static/`, at its top, as the engine's own plugin files have `.claude-plugin/` at theirs, so the folder it unzips into is the plugin (`claude --plugin-dir <folder>`). Left out: what the engine lays beside a loaded mod (`.claude-plugin/types/`), the checks' own files (`tests/`, `vendor/`, `scripts/`, `package.json` and its lock, `tsconfig.json`, `node_modules/`, and `web/tests/` with anything else under `web/` but its two folders), what editors and hosts leave behind (a name starting with a dot, `*~`, `*.swp`, `*.log`) and what Python leaves behind (`__pycache__/`, `*.pyc`); a symbolic link is refused by name, a top folder that is one included. The same tree packs to the same bytes (path order, every entry dated 1980-01-01, `rw-r--r--`, deflated by node's zlib, so no zip tool is needed). `--root` and `--out` pack another tree or write elsewhere.

**`validate:package`** (`scripts/validate-package.mjs`) unpacks the zip into a folder under `$TMPDIR`, reads the floor from the zipped manifest (`engines["claude-code"]`, `>=2.1.326`), asks `$CLAUDE --version` (or `claude`'s on PATH), and runs `$CLAUDE plugin validate --strict` on the folder only at the floor or newer, its exit status the step's. Otherwise it prints the skip in fixed words and exits 0:

```
validate: skipped -- <why>.
validate: the zipped plugin is not validated on this host; claude plugin validate and claude plugin test stay dev-host gates (npm run check in lib/src/mod, with Claude Code 2.1.326 or newer).
```

`<why>` is one of `<claude> could not be run (<error>)`, `<claude> --version exited with status <n>`, `<claude> --version was ended by <signal>`, `<claude> --version printed no version` and `<claude> is Claude Code <version>, older than the mod's engine floor <floor>` (versions compared by number). On a runner (`GITHUB_ACTIONS=true`) a skip adds a `::notice` and a line of the run's summary, and a validate that ran adds only a line of the summary: passed, with the version and the floor, or failed, with the version and the exit status. The folder is removed however it ends. `tests/pipeline/validate-package.test.mjs` holds these words exactly, all but the signal's reason, which no stand-in plays.

### The pipeline

`.github/workflows/mod.yml` (1d, 2026-11-21), the macOS app's `darwin.yml` mirrored, runs on a pull request into `stable` or on request:

| Job | Runs |
|---|---|
| `what changed (mod)` | `ubuntu-24.04`, the whole history: `lib/scripts/latest-release.sh`'s commit, then `lib/scripts/changed.sh mod "$commit" HEAD` on the test merge (`lib/src/mod/`, `.claude-plugin/marketplace.json` and `lib/release/VERSION` since 2a, `lib/scripts/changed.sh`, `.github/workflows/mod.yml`); on request, `mod=true` |
| `build mod` | `ubuntu-24.04` either way, no job-level `if:`, and since 2026-12-09 `timeout-minutes: 15` (a whole run takes a few minutes, so a test that waits forever fails there instead of holding the check open for GitHub's six hours): when the mod changed, node from `package.json`'s `engines` (`actions/setup-node`), then in `lib/src/mod` `npm ci`, `npm run typecheck`, `npm run layering`, `npm run test:node`, `npm run test:python` (since 3a, the runner's own `python3`, no setup step), `npm run package`; the `claude` CLI installed headlessly (`npm install --prefix "$RUNNER_TEMP/claude-code" @anthropic-ai/claude-code@latest`, never into the mod's toolchain, a failed install said and never a failure); `npm run validate:package` with `CLAUDE` that binary; the zip kept as the artifact `apogee-mod`. When it did not, every step is skipped but `Unchanged`, and the job passes under its name |

So `tsc`, the layering check, the node tests and the web server's Python tests gate on every runner; `claude plugin validate` gates where the CLI installs at the floor, the skip said wherever it does not; and **`claude plugin test` is a dev-host gate always**, as is validate wherever the runner skipped it (the dev-host gates, [CLAUDE.md](CLAUDE.md#release-and-install-infrastructure)). `tests/pipeline/workflow.test.mjs` holds the file's shape (its triggers, the two names, no job-level `if:`, every step the gate's but `Unchanged`, the npm scripts in order, the artifact) and runs its gate step over throwaway commits and its install step over a stand-in npm, so a change to the workflow changes that test with it. The release pull request's run is the first on GitHub; its two jobs join the required checks by the user's `required-checks.py --pr <N> --apply` after it passes. No release carries the zip yet.

### A development load drives apogee-dev

`claude --plugin-dir lib/src/mod` (Claude Code 2.1.326 or newer) loads the working copy for that session and watches it, so a save reloads the hooks module. In the desktop app, whose engine is the 2.1.326 build, the same folder loads through `CLAUDE_CODE_PLUGIN_DIRS` (an absolute path) in the process environment or in the `env` block of `~/.claude/settings.json`.

A development load must drive `apogee-dev` over `~/.apogee-dev`, never the production `apogee` (the dev channel law, [CLAUDE.md](CLAUDE.md#working-process)). Discovery's `release` default would find `apogee` first, so before a live pass set the plugin's `channel` option to `dev`, either from `/config` in the development session (each option is a row there, and a change reloads the module) or in `~/.claude/settings.json`:

```json
{ "pluginConfigs": { "apogee@inline": { "options": { "channel": "dev" } } } }
```

A `--plugin-dir` load is keyed `apogee@inline` (or `apogee`), apart from an installed `apogee@<marketplace>`, so this setting never reaches a production install of the mod. On `dev`, discovery tries the `binary` override and `~/.local/bin/apogee-dev` (`make -C lib/src/cli install MODE=dev`) alone. With neither there, the toast names the dev install, and the release binary is never run. Set `binary` too only to drive a particular dev-channel build: a binary of another channel would run over that channel's home.
