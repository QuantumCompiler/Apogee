# MOD-3a · The web server

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Claude plugin (mod) |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `lib/src/mod/web/` (the server, its static root, its tests), the mod's packaging (`scripts/package.mjs`) and pipeline (`.github/workflows/mod.yml`) |
| **Labels** | `web-ui` `security` `python` `packaging` |
| **Epic** | Track 3 · Apogee in the browser |
| **Blocked by** | — |
| **Blocks** | [3b](web-ui-at-parity.md), [3d](web-launched-from-the-mod.md) |
| **Reporter** | The browser-UI spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

The mod is to show Apogee in a browser tab instead of (and, for v0.2.4, beside) its pane, served by a local Python web server that drives `apogee` over pipes. Nothing of that exists, and the mod's package, layering law and pipeline have no place for Python or HTML. This item builds the server: Python standard library only, bound to `127.0.0.1` on a port the OS picks, gated by the CLI's own loopback rules, a per-launch token exchanged for a cookie, a custom header on every API request and a fixed table of allowed argv; it daemonizes itself, records itself in a state file with a heartbeat, stops after 30 minutes with no browser tab connected, and ships inside the mod's zip under a declared top-level `web/` folder with its own unittest step in CI. **The security design and the state file are owned here**; the sibling items consume them.

## Description

### User story

**As** a person using Apogee through Claude,
**I want** a local web server that shows Apogee in my browser and runs only the commands the mod already runs, refusing every page but its own,
**so that** I get a full browser view of my models and training without anything on my machine being reachable by another site or another host.

### Background

The user asked (2026-12-05) to replace the Claude Code mod's pane with a browser HTML UI served by a local Python web server that drives `apogee`, the mod becoming its launcher. The spike that day (three probes, a sandboxed `APOGEE_HOME` under the scratchpad, branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, mock trainer and backends only) found every pane datum already a CLI JSON document, the standard library enough for the server, and a written rule against it, which the user narrowed the same day (call 1, below).

Track 3 splits the work: this item (the server, its security and lifetime, its packaging and CI); [3b](web-ui-at-parity.md) (the page at parity with the pane); [3c](web-actions-and-live-training.md) (promote, rollback and live training); [3d](web-launched-from-the-mod.md) (the mod launches it, and the pane becomes a glance); [3e](web-richer-views.md) (charts, the embedded graph, knowledge search). The CLI's siblings ([CLI 65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)–[65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json)) gate none of these; the UI works around each until it ships. The screens are drawn first by [design 2a](../../design/v0.2.4/browser-ui-screens.md).

The shape, in prose. `lib/src/mod/web/server/` holds a small Python package run as `python3 -E -s <plugin root>/web/server/main.py <start|stop|status> …` (the zip writes every entry 0644, so it is never executed directly). `start` daemonizes the server and returns once the state file says it is listening; the daemon binds `127.0.0.1:0`, serves `web/static/` and a JSON API, and runs only the argv in its table against the one binary the mod handed it. The mod ([3d](web-launched-from-the-mod.md)) finds Python, runs `start`, reads the state file through `$.fs` and opens or copies the URL; it never speaks HTTP.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe, branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, mock trainer and backends):

1. **What already works: every datum the page needs is a CLI JSON document, ~30 ms a read** (`check` 281 ms): `models list --output-format json` (`object:list`), `models status --output-format json` (`fields[{field,value}]`), `train status --output-format json` (`active_pipeline, cycle, cycle_active, cycle_error, latest_pipeline, pipelines, recent_runs, running, runs, stale_lock, versions`), `train versions [<backend>] --output-format json` (`object:list`), `graph list`, `knowledge list` (`object:list`), `graph report --graph <g>` (`object:graph.report`, 11,710 bytes), `graph stats <g>` (`object:graph.stats`), `train pipeline status [<id>]`, `datasets list`, and `graph export html --graph <g> -o -` (a self-contained 64,782-byte page, no external URLs). The mod's argv for each: `lib/src/mod/src/business/commands/plan.ts:28-33` (`READ_ARGS`), `:50-52` (`knowledgeQueryArgs`), `:101-107` (`promotePlan`), `:110-116` (`rollbackPlan`); `src/business/pane/pane.ts:33,36,39-46` (`TRAIN_VERSIONS_ARGS`, `KNOWLEDGE_LIST_ARGS`, `PANE_ARGS`); `src/business/status/status.ts:26` (`MODELS_STATUS_ARGS`).
2. **What already works: the standard library serves it.** The probe `sse_probe.py` (39 lines): `ThreadingHTTPServer` + `SimpleHTTPRequestHandler` + an asyncio loop feeding `/events`, bound `127.0.0.1:0`. `GET /index.html` 200; `/events` streamed 3 events ~50 ms apart, unbuffered; `Origin: https://evil.example` → 403; a clean exit when stdin closed; the same on Python 3.14.5 and 3.9.6 (macOS's `/usr/bin/python3` is 3.9.6, hence the floor). FastAPI + uvicorn is ≈10 packages (`pydantic-core` a compiled wheel), Flask ≈6 (from knowledge, not measured).
3. **What already works: a stdlib Python precedent in the repo.** `lib/src/cli/assets/mcp/code_exec_server.py`: 818 lines, standard library only, its Python floor (3.8) checked at runtime (`:353-369`, a probe that says the version it found and the one it needs), tested by `tests/business/mcp/code_exec_server_test.cpp` (11 Catch2 cases, skipped by name without `python3`).
4. **What already works: the loopback rules to copy.** The CLI's `request_refusal` (`lib/src/cli/source/presentation/httpserver/mux.cpp:690-711`, documented `mux.h:161-183`), confirmed live: **Host** must be exactly `localhost`, `[::1]` or `127.a.b.c` (four decimal octets, each 0–255, at most three digits: `is_dotted_loopback`, `mux.cpp:649-675`), any port, an exact match (`127.attacker.example` fails; `is_loopback_name`, `:679-681`); a request with no Host passes. **Origin**, when present, must be a loopback name or equal Host's name (ports ignored); `null` and an origin with `/ ? # @` after the scheme are refused (`host_of_origin`, `:636-646`). Host parsing: `host_of_authority`, `:603-631` (lower-cased, brackets kept, one all-digit port of at most five digits). The refusal is a 403 revealing no routes; what it echoes is bounded (`kEchoLimit` = 200, `:582`) and mended to UTF-8 (`:684-686`).
5. **W2 — Python and HTML have no place in the mod's law or zip.** `scripts/package.mjs:27` `FOLDERS = ['hooks', 'src', 'types']` (beside `.claude-plugin/plugin.json`: 43 files, 176 KB today); its header comment (`:6`) and its summary line (`:160`) name those folders; `tests/pipeline/package.test.mjs:59-77` pins the zip to exactly that set; the layering check reads `.js/.mjs/.ts…` under `hooks/ src/ types/ tests/` only (`tests/architecture/layering/tree.mjs:14,16`) and `tsconfig.json` includes `src`; every zip entry is mode 0644 (`package.mjs:88`), so a script is run as `python3 <path>`; `scripts/validate-package.mjs:111` validates the unpacked zip and ignores files that are not the plugin's; `.github/workflows/mod.yml:40-42`'s comment names the zip's folders. Precedent for a declared folder outside the law: `claude-code/` (ADR 0001's "Beside it 2026-11-28" note).
6. **W3 — no Python in CI.** `mod.yml:110-148` is one `ubuntu-24.04` job whose steps are npm scripts: `npm ci`, `typecheck`, `layering`, `test:node`, `package`, then `validate:package`; there is no `python` anywhere under `.github/`; `tests/pipeline/workflow.test.mjs:80-82` pins the in-`lib/src/mod` steps in that order.
7. **W5 (server side) — everything the mod spawns dies with the session or the module.** `ProcessSpawnRequest` has no detach option (`vendor/claude-code/index.d.ts:10068-10091`); `$.process.spawn`'s loop is the child's life — leaving it, `next.signal` or the module unloading kills it (`:4187-4207`); `session.end` gives one 1.5 s bound in which "only a process a command let go of outlives it" (`:13885-13893`). The user's call 2 wants the server to outlive Claude Code, so it must detach itself.
8. **W6 (the server's half) — the mod cannot health-check over HTTP.** `$.http` is refused in every layer (`tests/architecture/layering/check.mjs:65`: "the mod is a client of the binary and opens no port"). The server must say it is alive where the mod can read: a file, through `$.fs`.
9. **W8 (the gates) — a browser click needs its own gate.** Promote and rollback's only gate today is `$.ui.ask` showing the exact command (`src/presentation/commands/confirm.ts:27-48`); the CLI has no `--yes`, plan mode or JSON for them. A page served on loopback is reachable by any site the person visits (DNS rebinding, cross-site POSTs) unless the server refuses it.
10. **Not `apogee serve`.** The CLI SPEC reserves `serve` for remote use; probed: no CORS, an `OPTIONS` preflight is a 404, a query-string token is refused, and promote/rollback need a paired `apd_` device token (`POST /v1/harness/jobs`). The browser UI is the mod's own server, not the CLI's.
11. **The binary to drive is already resolved.** Discovery (`src/infrastructure/discovery/discovery.ts`): the `binary` override, then the channel's places in `~/.local/bin` (`:46-53`), dev never driving production (`:8-10`), each verified by `<path> version` within 10 s (`:110-151`); its answer (path, version, channel, source) is in `$.state` (`src/business/client/client.ts:33-35`, `src/data/state/binary.ts:10-35`). The server takes it as arguments; it never carries a third copy of the ladder.

## Acceptance criteria

- [ ] **Given** a temp data folder and a fake `apogee`, **when** `main.py start --binary <fake> --channel dev --data <dir>` runs, **then** it exits 0 within 10 s, printing the state as one JSON line, and `<dir>/web.json` exists with mode 0600 and the fields of the state-file table below; the server's socket is bound to `127.0.0.1` and nothing else.
- [ ] **Given** a started server, **when** the process group that ran `start` is killed (a module unloading), **then** the server is still serving, in its own session (`os.getsid(pid)` differs from the launcher's), its stdin, stdout and stderr closed.
- [ ] **Given** a live server for the same binary and channel, **when** `start` runs again (twice at once included), **then** exactly one server exists and both answers carry its pid and port, the second with `"reused": true`.
- [ ] **Given** each Host and Origin in the Testing matrix, **when** a request carries it, **then** the answer is 403 with a body that names the refused header and echoes at most 200 bytes of its value mended to UTF-8, and no route runs; the passing values pass.
- [ ] **Given** no cookie, **when** any path but `/open` is requested, **then** 403; **given** `/open?token=<the state file's token>`, **then** 303 to `/` with `Set-Cookie: apogee_web_<port>=<a session secret, never the token>; HttpOnly; SameSite=Strict; Path=/`; a wrong token is 403 and sets nothing.
- [ ] **Given** the cookie, **when** an `/api/` request lacks `X-Apogee-Web: 1`, **then** 403 and the fake binary was never run.
- [ ] **Given** each row of the command table, **when** its endpoint is called with valid parameters, **then** the fake binary's argv log shows exactly that row's argv after the binary's path, run with no shell; **given** an unknown name or a parameter outside its pattern, **then** 404 or 400 and the log is empty.
- [ ] **Given** an action row (promote, rollback), **when** `/api/run` is called without a plan id, with a used one or with one older than 120 s, **then** 409 and nothing runs; **with** a fresh plan id, **then** the action runs once as a job.
- [ ] **Given** a running server, **then** `heartbeat_at` in `web.json` advances every heartbeat interval; **when** no `/events` stream has been open for the idle limit (and no job is running), **then** the server exits 0 and removes `web.json`; an open `/events` stream keeps it running.
- [ ] **Given** `main.py stop`, **then** the server ends within 5 s and `web.json` is gone; given a `web.json` whose pid is dead, `stop` and `start` clean it up.
- [ ] **Given** Python older than 3.9, **when** any subcommand runs, **then** it exits 3 saying the version found and the 3.9 it needs, before importing anything that needs it.
- [ ] **Given** a binary whose `version` does not answer `apogee …` or reports a different channel, **when** `start` runs, **then** it exits 4 with that said and writes no state.
- [ ] **Given** `npm run package`, **then** the zip holds `web/server/**` and `web/static/**`, never `web/tests/**`, `__pycache__/` or `*.pyc`, and the summary line names `web/`; **given** `mod.yml`, **then** `build mod` runs `npm run test:python` after `npm run test:node`.

## Constraints

- **The SPEC revision is narrow (the user's call 1).** Only the mod's own web server, bound to `127.0.0.1`, gated by a per-launch token, driving `apogee` over pipes. `apogee` itself still opens no port for local use; the mod's TypeScript still makes no HTTP call (`$.http` stays refused, `check.mjs:65`). Recorded as dated revisions in the [mod SPEC](../../../assistant/mod/SPEC.md) and the [CLI SPEC](../../../assistant/cli/SPEC.md); the mod CLAUDE.md invariant and the ADR note are [3d](web-launched-from-the-mod.md)'s.
- **No capability of its own.** The server runs the `apogee` binary and serves files; it parses no prose where a document exists and reimplements nothing (mod SPEC → No capability of its own). Its commands are a fixed table, never a command string from the page.
- **The binary is the mod's.** The server drives exactly the path discovery resolved, on its channel; dev never drives production (`discovery.ts:8-10`). It looks nowhere else.
- **Standard library only, Python ≥ 3.9**, no package install, no build step, no CDN.
- **Hermetic tests.** No real model, no real home, no network beyond loopback.
- **The mod's pipeline law.** A change to `mod.yml`, `scripts/` or the npm scripts changes `tests/pipeline/` with it ([mod CLAUDE.md](../../../assistant/mod/CLAUDE.md) → Implementing a Feature).

## Technical approach

Paths under `lib/src/mod/`.

| File | Change |
|---|---|
| `web/server/main.py` | The entry point. Checks `sys.version_info >= (3, 9)` first, in syntax any Python 3 parses, exiting 3 with the version found; then parses `start`, `stop`, `status` and runs them. |
| `web/server/daemon.py` | `start`: the lock (`fcntl.flock` on `<data>/web.lock`), reuse of a live server, the double fork (`fork`, `setsid`, `fork`; `chdir('/')`, `umask(0o077)`, stdin/stdout/stderr to `/dev/null`), the parent waiting up to 10 s for the child's state file and printing it. `stop`: SIGTERM to the state file's pid, wait up to 5 s, remove the state. `status`: the state and whether it is alive. |
| `web/server/state.py` | `web.json`: written atomically (a temp file in the same folder, mode 0600, then `os.replace`), rewritten each heartbeat; read tolerantly; removed on exit only when its pid is this process. |
| `web/server/http.py` | The `ThreadingHTTPServer` on `("127.0.0.1", 0)`, its handler: the gate (below), the cookie, the routes, the security headers. |
| `web/server/gate.py` | `request_refusal` copied rule for rule from `mux.cpp:582-711`: `host_of_authority`, `host_of_origin`, `is_dotted_loopback`, `is_loopback_name`, the echo bound (200) and UTF-8 mending, each with its source line cited in a comment. |
| `web/server/commands.py` | The command table (below) and its parameter patterns; `run_read` (`subprocess.run`, argv list, `shell=False`, stdin `DEVNULL`, 30 s) and the job runner (`subprocess.Popen`, no time limit, stdout read line by line). |
| `web/server/events.py` | `/events` (Server-Sent Events): the connected-tab count that drives the idle stop, a keep-alive comment every 15 s, and a publish function the siblings' events go through. |
| `web/static/index.html` | A placeholder page ("Apogee · connected", the binary's version and channel from `/api/state`) until [3b](web-ui-at-parity.md) draws the real one. |
| `web/tests/` | The unittest suite (Testing) and `fake_apogee.py`. |
| `scripts/package.mjs` | `FOLDERS` gains `web`; `web/tests/`, `__pycache__/` and `*.pyc` are left out; the header comment (`:6`) and the summary line (`:160`) name `web/`. |
| `tests/pipeline/package.test.mjs` | The wanted set gains `web/server/**` and `web/static/**`; a planted `web/tests/x.py` and a `__pycache__/x.pyc` stay out. |
| `package.json` | `"test:python": "python3 -m unittest discover -s web/tests"`; `check` runs it after `test:node`. |
| `.github/workflows/mod.yml` | A step "The Python tests" (`npm run test:python`, in `lib/src/mod`, the same `if`) after "The node tests"; the comment at `:40-42` names `web/`. The runner's own `python3` (Ubuntu 24.04's) is used; no setup step. |
| `tests/pipeline/workflow.test.mjs` | The pinned step list (`:82`) gains `'npm run test:python'` after `'npm run test:node'`. |

**The security design.**

1. **Bind.** `("127.0.0.1", 0)`: IPv4 loopback only, the port the OS picks, never `0.0.0.0`, never a fixed port. The URL always spells `127.0.0.1`, never `localhost`.
2. **Host and Origin**, on every request, before any route: `gate.py`'s copy of `request_refusal` with `check_host` on. A refusal is a 403 with a JSON body `{"error": "<the CLI's words>"}` and nothing else of the server.
3. **The token for a cookie.** At start the server draws `token` (`secrets.token_urlsafe(32)`), written only to `web.json` (0600), and a separate session secret. `GET /open?token=<t>` compares with `hmac.compare_digest`; on a match it answers 303 to `/` with the cookie `apogee_web_<port>` holding the session secret, `HttpOnly; SameSite=Strict; Path=/` (no `Secure`: plain http on loopback). The port is in the cookie's name because cookies do not separate ports: a release and a dev server on `127.0.0.1` keep their own. The redirect takes the token out of the address bar; the token stays valid for the server's life (every session's Open and Copy link reuse the state file's URL) and dies with it.
4. **Every other path needs the cookie**; without it, 403 saying "open it from Claude: /apogee web".
5. **The custom header.** Every `/api/` request needs `X-Apogee-Web: 1`: a cross-site page cannot set it without a CORS preflight, which the server never grants (`OPTIONS` is 405, no `Access-Control-*` header is ever sent). `/events` (an `EventSource`, which cannot set headers) is a read-only GET that runs no command.
6. **The command table**, fixed in `commands.py`, the only argv the server ever runs (`<binary path>` first, no shell). A parameter is a separate argv element matching its pattern: a name or id `^[A-Za-z0-9_][A-Za-z0-9._:@/-]{0,127}$` (never a leading dash, so never a flag); a question at most 1,000 characters with no NUL or line break, placed after `--`. Anything else is 400 and nothing runs.

| Name | Kind | argv after the binary | Parameters | Mirrors | Used by |
|---|---|---|---|---|---|
| `version` | read (text) | `version` | — | discovery's probe | 3a, 3b |
| `roles` | read | `models status --output-format json` | — | `status.ts:26` | 3b |
| `models` | read | `models list --output-format json` | — | `plan.ts:30` | 3b, 3c |
| `training` | read | `train status --output-format json` | — | `plan.ts:31` | 3b, 3c |
| `ledger` | read | `train versions --output-format json` | — | `pane.ts:33` | 3b, 3c |
| `graphs` | read | `graph list --output-format json` | — | `plan.ts:32` | 3b |
| `knowledge` | read | `knowledge list --output-format json` | — | `pane.ts:36` | 3b |
| `pipeline` | read | `train pipeline status <id> --output-format json` | id | — | 3c |
| `graph-report` | read | `graph report --graph <g> --output-format json` | name | — | 3e |
| `graph-stats` | read | `graph stats <g> --output-format json` | name | — | 3e |
| `graph-html` | read (html) | `graph export html --graph <g> -o -` | name | — | 3e |
| `knowledge-query` | read | `knowledge query --top-k 5 --rerank off --output-format json -- <q>` | question | `plan.ts:50-52` | 3e |
| `promote` | action | `train promote <run> --as <backend>` | id, name | `plan.ts:101-107` | 3c |
| `rollback` | action | `train rollback <backend>` | name | `plan.ts:110-116` | 3c |

   A row is added only by the item that needs it, with its argv test; a row never takes a free-form string except the question after `--`.
7. **Actions are planned, then confirmed.** `POST /api/plan/<action>` with its parameters answers `{"plan": <id>, "command": "<the exact command, binary path first, as the mod's shownCommand writes it>"}`; `POST /api/run/<plan id>` runs it once. A plan id is single-use and lives 120 s; the page shows the server's command, never one it built ([3c](web-actions-and-live-training.md) draws the dialog). At most one action runs at a time (a second is 409, saying which is running).
8. **Headers on every answer:** `Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'`, `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, `Cache-Control: no-store`. A route with other needs (3e's embedded graph) states its own policy in its item.
9. **Nothing secret is logged.** `<data>/web.log` (capped at 1 MiB, one rotation) records starts, stops, refusals (the header's echo only) and each command's name and exit status; never the token, the session secret or a cookie.

**The API** (each `/api/` route behind 2–5): `GET /api/state` (the state file's fields but the token); `GET /api/read/<name>?<param>=…` → `{"name", "command", "exit_code", "document", "text", "stderr", "ms", "at"}` — the document parsed whatever the exit status (the mod's rule), `null` when the output is not JSON, `text` for the text and html rows, stderr bounded at 64 KiB; `POST /api/plan/<action>`, `POST /api/run/<plan id>` → `{"job": <id>}`; `GET /api/jobs` (each job's command, state, exit code, stdout and stderr tails). `GET /events`: `hello` on connect, then whatever the server publishes (`job` started/line/ended in this item; [3c](web-actions-and-live-training.md) adds the training events). Reads are read-only GETs; only `plan` and `run` are POSTs.

**The state file**, `<CLAUDE_PLUGIN_DATA>/web.json` (the folder the mod reads from `$.process.hookEnv()`, `index.d.ts:4228-4235`, passed as `--data`):

| Field | Value |
|---|---|
| `shape` | `"web-1"`; bumped when a field changes meaning |
| `host`, `port` | `"127.0.0.1"`, the bound port |
| `token` | the launch token (the file is 0600) |
| `pid` | the daemon's pid |
| `binary` | `{"path", "channel", "version"}`: what it was started with, `version` the first line `version` answered |
| `python` | `{"path": sys.executable, "version": "3.9.6"}` |
| `started_at`, `heartbeat_at` | UTC, ISO 8601 to the second; `heartbeat_at` rewritten every 10 s |
| `tabs`, `jobs` | open `/events` streams; running jobs (the glance's words) |
| `idle_stop_seconds` | 1800 |

The mod treats a server as alive when `pid` is running and `heartbeat_at` is at most 30 s old ([3d](web-launched-from-the-mod.md)); the launch URL is `http://127.0.0.1:<port>/open?token=<token>`, derived, never stored twice.

**The subcommands** (`python3 -E -s web/server/main.py …`; exit 0 done, 1 failed with the words on stderr, 2 usage, 3 Python too old, 4 the binary refused, 5 a server for another binary is running):

- `start --binary <path> --channel <release|dev> --data <dir> [--idle-seconds 1800] [--heartbeat-seconds 10] [--foreground]`: verifies `<path> version` (10 s; the first line `apogee …`, a `channel:` line, when present, equal to `--channel`); under the lock, reuses a live server for the same path and channel, refuses (5) a live one for another, or starts one and prints its state. `--foreground` skips the fork (the tests' and a developer's form).
- `stop --data <dir>`: ends the server (0 also when none was running, saying so).
- `status --data <dir>`: the state without the token, plus `"alive"`.

**The lifetime (the user's call 2).** One server per machine and channel, reused by every session, outliving Claude Code. It stops itself when no `/events` stream has been open for `--idle-seconds` (1800: 30 minutes, counted from its start until a first tab connects), but never while a job runs (it waits for the job's end, then counts again); on SIGTERM or SIGINT it finishes answering, ends, and removes its state file. The environment the daemon was started with is passed to `apogee` unchanged; the channel's binary picks its own root.

**Reference.** The CLI's `request_refusal` (rules copied, not re-derived; the one divergence: this server also requires the cookie and the header, since it has no device tokens); `code_exec_server.py` (stdlib only, the floor checked at runtime with its words); the spike's `sse_probe.py` (the SSE shape). Classic double-fork daemonizing (`fork`, `setsid`, `fork`) is POSIX; see Out of scope for Windows.

**Docs when it ships:** the [mod CLAUDE.md](../../../assistant/mod/CLAUDE.md)'s Codebase Map (`web/server/`, `web/static/`, `web/tests/` rows), Toolchain (`test:python`, Python ≥ 3.9) and Release and Install Infrastructure (the new step); the mod DEVELOPER.md's Build & test; [ADR 0001](../../../adrs/mod/layer-enforcement.md) gains a "Beside it" note for `web/` (outside the four layers, not read by the layering check, held by its own unittest suite and the package test), as `claude-code/` has; MILESTONES.

## Testing

Hermetic: every test runs the server against `web/tests/fake_apogee.py` in temp folders (`HOME`, `APOGEE_HOME` and the data folder all under `tempfile.mkdtemp`), on loopback only, with no real model and no real binary.

- **The fake binary.** A Python script written into the temp folder, mode 0755, answering `version` (`apogee 0.2.3 (fake, 2026-12-05)` and `channel: dev`), each read row with a recorded-shaped document, an exit status and stderr chosen by the test, and appending each argv as a JSON line to a log the test reads.
- **The gate (`web/tests/test_gate.py`).** Host: `localhost`, `127.0.0.1:<port>`, `127.1.2.3`, `[::1]:80` pass; `127.attacker.example`, `127.0.0.256`, `0177.0.0.1`, `127.0.0`, `evil.example`, `127.0.0.1:8080:9`, `[]` refused; no Host passes (sent over a raw socket). Origin: absent, `http://127.0.0.1:<other port>`, `http://localhost` pass; `null`, `https://evil.example`, `http://127.0.0.1/x`, `http://a@127.0.0.1`, `http://127.0.0.1?x`, `http://127.0.0.1#x` refused. Each refusal's body, its 200-byte echo and its UTF-8 mending, asserted against the CLI's words.
- **The token and cookie (`test_session.py`).** No cookie → 403 on `/`, `/api/state` and `/events`; a wrong token → 403, no `Set-Cookie`; the right one → 303 `Location: /`, the cookie's attributes exactly, its value not the token; another port's cookie name refused; the header's absence on `/api/` → 403; `OPTIONS` → 405 with no `Access-Control-*`.
- **The command table (`test_commands.py`).** Each row's exact argv from the fake's log; parameters with a leading dash, a line break, a NUL, 129 characters, or an unknown name → 400/404 and an empty log; the question placed after `--`; the document returned whatever the exit status; a 30 s read bound (shortened by a test hook) ending a hung fake.
- **Plans and jobs (`test_actions.py`).** No plan, a reused plan, an expired plan (the clock injected) → 409, nothing run; a fresh plan runs once; a second action while one runs → 409; the job's lines and end published on `/events`.
- **The daemon and state (`test_daemon.py`).** `start` returns, `web.json` 0600 with every field, the socket's `getsockname()` on `127.0.0.1`; the launcher's process group killed (`os.killpg`) and the server still answering; `getsid` differs; two `start`s at once → one server; `start` for another binary → exit 5; the heartbeat advancing (interval shortened); the idle stop (`--idle-seconds 2`) removing `web.json`, held off by an open `/events`; `stop` → gone within 5 s; a stale `web.json` (dead pid) cleaned by `stop` and by `start`; a refused binary (wrong channel) → exit 4 and no state; the version gate, its function driven with `(3, 8)`.
- **The packaging (`tests/pipeline/package.test.mjs`) and the workflow (`workflow.test.mjs`)**, as the table says.
- **Gate:** `npm run test:python` and `npm run test:node` in `lib/src/mod`; on the dev host also `/usr/bin/python3 -m unittest discover -s web/tests` (3.9.6, the floor), and `CLAUDE=<2.1.326 or newer> npm run check` (validate over a plugin folder holding `web/`).

## Open questions

| Question | Status | Answer |
|---|---|---|
| One state file per data folder, or one per channel? | `[default]` | `web.json` in `CLAUDE_PLUGIN_DATA`, as the spike recorded. The build checks on Claude Code 2.1.326 whether a `--plugin-dir` load (`apogee@inline`, the dev channel) and an installed `apogee` share that folder; if they do, the file is named `web-<channel>.json` so a dev server and a release server never meet in one file. Recorded in the Decision log either way. |
| Is the launch token single-use? | `[default]` | No: valid for the server's life, so every session's Open and Copy link work; the redirect keeps it out of the address bar and `stop` (or the idle stop) retires it. A single-use token would need a fresh one per Open, which the mod cannot ask the server for without HTTP. |
| Does `/api/` require the header on reads too, or only on POSTs? | `[default]` | On every `/api/` request: one rule, cheap, and cross-site reads are refused twice over (Origin and header). `/events` is the one exception, being a GET an `EventSource` makes. |
| How the browser UI's page is gated before it has a cookie | `[default]` | 403 with a short static page saying to open it from Claude (`/apogee web`); no route, no version, nothing else. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | A browser HTML UI served by a local Python web server driving `apogee` replaces the pane; the mod becomes its launcher. | the user |
| 2026-12-05 | The SPEC is revised narrowly: only the mod's own web server, bound to `127.0.0.1`, gated by a per-launch token, driving `apogee` over pipes; `apogee` opens no port for local use; the mod's TypeScript makes no HTTP call. | the user |
| 2026-12-05 | Lifetime: one server per machine and channel, reused by every session, outliving Claude Code, stopping itself after 30 minutes with no browser tab connected. | the user |
| 2026-12-05 | Scope: parity plus watching (promote, rollback, live training views); starting training runs from the browser is a later item. | default |
| 2026-12-05 | Placement: the mod queue's track 3 in a new v0.2.4 table, not its own queue (promoted to its own application only if it gets a separate release cycle). | the user |
| 2026-12-05 | Code at `lib/src/mod/web/` (`server/` Python, `static/`, `tests/`); standard library only (`ThreadingHTTPServer`), Python ≥ 3.9 (macOS's `/usr/bin/python3` is 3.9.6); `127.0.0.1:0`; SSE for live updates. | default |
| 2026-12-05 | The gates: `request_refusal`'s Host and Origin rules copied; a per-launch token exchanged for an `HttpOnly; SameSite=Strict` cookie by a redirect; a custom header on every API request; a fixed table of argv; actions planned then confirmed. | the spike |
| 2026-12-05 | The server daemonizes itself and keeps a heartbeat in its state file, since nothing the mod spawns outlives the module and the mod cannot speak HTTP. | the spike |
| 2026-12-05 | `apogee serve` is not the server: reserved for remote, no CORS, device-token pairing for actions. | the spike |

## Out of scope

- The page itself ([3b](web-ui-at-parity.md)), the action dialogs and live training ([3c](web-actions-and-live-training.md)), the launcher and the pane ([3d](web-launched-from-the-mod.md)), the richer views ([3e](web-richer-views.md)).
- Starting training runs from the browser (a later item, the scope default).
- Windows: no `fork`; `start` exits 1 saying the browser UI needs macOS or Linux (the mod's own host today), and [3d](web-launched-from-the-mod.md) shows the old pane there.
- HTTPS, IPv6 binds, remote access, more than one person: the server is loopback, one person's.
- Any change to `apogee` itself (the CLI's track 65 siblings carry those).

## Links

- **Blocks:** [3b](web-ui-at-parity.md) · [3d](web-launched-from-the-mod.md)
- **Relates to:** [3c](web-actions-and-live-training.md) · [3e](web-richer-views.md) · [design 2a](../../design/v0.2.4/browser-ui-screens.md) · [CLI 65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document) · [CLI 65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data) · [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest) · [CLI 65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json)
- **Follows from:** the browser-UI spike (2026-12-05) · the SPEC revisions of 2026-12-05 ([mod](../../../assistant/mod/SPEC.md), [CLI](../../../assistant/cli/SPEC.md)) · [ADR 0001](../../../adrs/mod/layer-enforcement.md)
