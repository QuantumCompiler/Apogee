# CLI-62a · serve status: what the running server is doing, readable over pipes

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `serve` and the admin plane: the runtime record, `serve status`, `GET /v1/admin/status`, `check`'s Server rows |
| **Labels** | `server-console` `admin-plane` `runtime-record` |
| **Epic** | Track 62 · the server console |
| **Blocked by** | — |
| **Blocks** | [62b](serve-reload-and-served-vs-disk.md), [62d](serve-as-a-background-service.md), [62e](connections-and-activity.md), [darwin 10b](../../darwin/macos/v0.2.4/server-window.md) |
| **Reporter** | The admin-mode and people spike (2026-11-14), wall A2 |
| **Created** | 2026-11-14 |

---

## Summary

Today only the running `serve` process knows it is serving, and it tells nobody but its own stderr: no verb asks a server anything, nothing on disk says one is running, and the server has no status route. This item makes a running server findable and askable from any local process: `serve` keeps a private **runtime record** while it runs, and **`apogee serve status`** reads it and asks the server itself, over loopback with the admin token, for its live state (`GET /v1/admin/status`). `check` gains Server rows.

## Description

### User story

**As** the owner of the Mac that serves, administering it from the "Apogee Server" window (or any local process driving the CLI over pipes),
**I want** to ask whether this install is serving, where, how, and what the server is doing now,
**so that** the window and every other admin read can find and ask a running server without having started it and scraped its stderr.

### Background

The user's calls of 2026-11-14 (the admin-mode and people spike) give the Mac that serves an **"Apogee Server" window** that administers that Mac's server by driving the local CLI over pipes ([GUI SPEC](../../../assistant/gui/SPEC.md) → Core surfaces 3; [CLI SPEC](../../../assistant/cli/SPEC.md) → Core surfaces 4, "Revised again 2026-11-14": "The server is administered on its own Mac"). The window's first question, and every admin read's, is whether this install is serving, where, how, and what the server is doing now. Today only the running `serve` process knows, and it tells nobody but its own stderr.

Every other admin read in track 62 builds on this item: reload and served-vs-disk ([62b](serve-reload-and-served-vs-disk.md)), the background service ([62d](serve-as-a-background-service.md)), connections and activity ([62e](connections-and-activity.md)), and the server window ([darwin 10b](../../darwin/macos/v0.2.4/server-window.md)).

This item delivers:

- **The runtime record.** Once the port is bound, `serve` writes one `0600` JSON file per running server: pid, an instance id, version and channel, start time, the address (scheme, host, port, URL, whether loopback), the admin plane's location (its URL and the path of the token file, never the token), the config path, the effective flags, and the served backends with the default. It is removed on every stop. A record whose pid is not running is **stale**, and is said so.
- **`GET /v1/admin/status`**: the server's live state behind the admin bearer. It carries the instance id, start time and uptime, version, each served backend with its load state, the live session count, open connections and requests in flight, and running admin jobs.
- **`apogee serve status [--output-format text|json]`**: it reads the records and asks each live server over loopback with the admin token, and prints one document per server: `running`, `not_running`, `stale` or `unresponsive`. With no server it says so: "no server is running for this install".
- **`check`'s Server rows**: whether this install serves, from the record and its pid alone (no socket), with stale records removed by `--fix`.

### Evidence

**A2 — the CLI cannot find or ask a running serve.** Found by the spike on 2026-11-14 and re-measured the same day against the branch binary (`apogee 0.2.0 (b37b0a9f)`), a scratch `APOGEE_HOME` under the session scratchpad, and the `mock` backend, with `serve --bind 127.0.0.1 --port 0` killed after:

1. **No verb asks a server anything.** `apogee serve status` exits `109` with "The following argument was not expected: status". `serve --help` lists start flags and `--print-admin-token` only. The root help names no stop or status verb.
2. **Nothing on disk says a server is running.** While it served, the home held exactly `config/admin-token`, `config/config.json`, `config/config.json.lock` and `logs/apogee-2026-11-14.log`: no pid, address or runtime file. After `kill -TERM` the tree was identical. After `kill -9` it was identical too, so today there is nothing to be stale, and nothing to find.
3. **The address goes to stderr only.** The listener reports the bound port through `on_listening` (`presentation/httpserver/serve.cpp:198-200`), and the command prints it and nothing else (`presentation/cli/serve_cmd.cpp:448-450`, `listening on http://127.0.0.1:54989` in the probe). The operational log's start line names the served backends but no address, port, pid or flags (`serve_cmd.cpp:476`; the probe's log: `INFO [serve] serving mock (default mock) -- tools: none -- rag: off -- sessions idle out after 60 min`). With `--port 0`, the port exists nowhere but that stderr.
4. **The server has no status route.** With the admin token, `GET /v1/admin/status`, `/v1/admin/connections` and `/v1/admin/server` answered `404`; `GET /v1/admin/backends` answered `200`. `GET /health` is `{"status": "ok"}` and "Never calls a model" ([http-api.md](../../../reference/cli/http-api.md):238-240; `handler.cpp:909-911`). The live session count exists in memory (`SessionStore::size`, `httpserver/session.h:75`) and reaches no route as a number. The listener counts no connections: httplib's server gets routes and a logger only (`serve.cpp:141-185`).
5. **`check` has no server row.** `check --output-format json` (91 rows) mentions the server only as `Admin token: present, private (0600)` (`check_secrets`, `check.cpp:1298-1326`, the row at `:1326`), which says a server once ran, not that one runs.
6. **Two servers on one install both start.** Two `serve --port 0` on the same home listened on `:55005` and `:55006` side by side. Whatever this item writes must not assume one server per install.

**So.** An app driving the CLI over pipes cannot tell whether the server is running, on which address, with which flags, or what it is doing, unless it started the server itself and scraped stderr. The window's own lifecycle answer (a background service, 62d) has nothing to report through either.

## Acceptance criteria

- [ ] **Given** a sandbox home with the mock backend and `apogee serve --port 0` running, **when** I run `apogee serve status --output-format json`, **then** it reports one server, `running`, whose pid is the server's and whose port is the start line's. It also carries `scheme` `http`, the admin URL, the token file's path, the effective flags, the served backends with the default, live sessions, open connections (at least 1) and uptime. The admin token appears nowhere in its stdout or stderr.
- [ ] **Given** a running server, **when** I run `serve status` in its text form, **then** it shows the same in one block. **Given** no server, **when** I run it, **then** it prints "no server is running for this install (…)" and exits `0`.
- [ ] **Given** a running server, **when** it gets `kill -TERM`, **then** the record file is gone and `serve status` says not running. **When** it gets `kill -9` instead, **then** `serve status` says stale with the pid, `apogee check` warns with `apogee check --fix` as the remedy, and `--fix` removes the record.
- [ ] **Given** one install, **when** two `serve --port 0` are started on it, **then** both start and `serve status` lists both.
- [ ] **Given** a home that never served, **when** I run `serve status`, **then** it answers not running and leaves the tree byte-identical (no `servers/`, no `admin-token`).
- [ ] **Given** a running server, **when** `GET /v1/admin/status` is asked without the token, **then** it is `401`; **when** asked with it, **then** it is `200`, with the documented fields and no path, pid or config value. [http-api.md](../../../reference/cli/http-api.md) documents it and the record.
- [ ] **When** I run `apogee check --output-format json`, **then** it has a `Server` section: "not running" on a fresh install (Ok), a running server's row, and a stale record as Warn. The record is `0600` in a `0700` directory, and `--fix` tightens a loosened one.
- [ ] **Given** the shell, **when** `serve status` is typed on its exec line, **then** it runs, and bare `serve` is still refused with its reason. The CLI↔HTTP parity table classifies `serve status`.
- [ ] **When** I run `apogee serve` with no verb, **then** it serves exactly as before: same start lines, flags and exit codes. **Given** the record directory absent or unreadable, **when** I run `chat` or `complete`, **then** they work.
- [ ] The full suite is green on all five targets.
- [ ] Optional live pass, said when skipped: the user runs `apogee-dev serve` on the dev channel in one terminal and `apogee-dev serve status` in another, then stops the server and sees "not running".

## Constraints

- **Remote mode is an add-on (the anti-goal).** Nothing here may make standalone use need a server or an account. `chat`, `complete`, `execute`, `task`, `acp`, `mcp serve` and the Mac app over pipes never read the runtime record and never need it. The record exists only while a `serve` runs. `serve status` on an install that has never served answers "not running" and **creates nothing**: no record directory, and no admin token (it reads the token with a read-only load this item adds, never `load_or_create_admin_token`, `admin_auth.h:29-31`; at HEAD that and `generate_admin_token` (`:34`) are the header's only token functions, so there is no read-only load yet). A fresh install with no keys and no models still passes `check` (SPEC → Success criteria), with the new row Ok ("not running").
- **Serving = server; interactive turns never listen** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Interactive turns never open a listening socket). Only `serve` owns a port, and `httpserver/serve.cpp` stays the only object that references `listen`/`accept`. `serve status` is an HTTP **client** of its own install's server, as `curl` is: it connects to the address the record names and opens no socket of its own to listen on. `cli.no_listen_symbols` stays green unchanged. Nothing in `httpserver/` becomes load-bearing for `chat` or `complete`. The GUI law "the app never connects to a server on its own machine" ([GUI SPEC](../../../assistant/gui/SPEC.md):34) holds: the server window spawns `apogee serve status` over pipes, and the CLI does the asking.
- **Secrets are unleakable by construction** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Secrets are unleakable by construction). The record names the token **file**, never the token, and no type that serializes the record or the status document has a token field. `serve status` reads the token into a local string, sends it as `Authorization: Bearer` (header-only, as the gate requires, `mux.cpp:638-639`), and never prints, logs or returns it. The record is written `0600` through `harness::write_file_atomically(…, /*private_mode=*/true)` (`contracts/config_edit.h:478`) in a `0700` directory. `GET /v1/admin/status` carries no path, no pid and no config value: the record, read locally, is the one place those live.
- **One config mutation path** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → One config mutation path). The record is not configuration and is never written through or into the config. Nothing in this item edits `config.json`. The effective flags are reported, not stored as settings: storing them is [62c](serve-section-in-config.md)'s.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). Everything is additive: a new file, a new subcommand, a new admin route, new `check` rows. `apogee serve` with no verb serves exactly as today, with the same flags, start lines and exit codes. Two servers on one install still both start. The record carries `"schema": 1`, and later items (62b-62e, 59a) add fields, never rename or remove one.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md); [ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md)). `serve status` is a read served by `GET /v1/admin/status` in the CLI↔HTTP parity table (`tests/presentation/httpserver/parity_test.cpp`, whose `serve` row is `carve_out("it is the server")` at `:172`). The live half is the route; the record half (pid, paths) is host-local by nature, and the row says so. The shell's exec line refuses `serve` by word prefix today (`cli/tui_parity.cpp:126-128`), which would refuse `serve status` with it. That changes here (Open questions). The app's own table is darwin 10b's.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The record's shape, its reader and writer, and the stale sweep sit in Data. The status route and the connection counters sit in `httpserver` (Presentation). The verb and the `check` rows sit in `cli`. The loopback query goes through `data/transport`'s `HttpTransport` (`transport/http_client.h:16-29`, the class at `:108`), so its tests run against a scripted transport. A new module is declared in `cmake/modules.cmake`, and its links point down.
- **The dev channel** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel)). Any live pass runs `apogee-dev serve` and `apogee-dev serve status` over `~/.apogee-dev` and never touches the release `apogee` or `~/.apogee`. No launchd agent is loaded or bootstrapped by this item or its tests; that is [62d](serve-as-a-background-service.md)'s, and its tests' own rules.

## Technical approach

| File | Change |
|---|---|
| `cmake/modules.cmake` | A Data module `runtime` (`source/data/runtime/serve_record.h/.cpp`), linked by `cli` only (`httpserver` takes the instance id and start time as plain values in its options). It links `platform` (for `process_running`, `platform.h:217-220`, and `current_process_id`) and `contracts` (for the private atomic write). |
| `source/data/runtime/serve_record.h/.cpp` (new) | `ServeRecord` (the fields above), `records_dir(config_path)` (`<dir of config_path>/servers/`), `write_record` (exclusive per pid, `0600`, directory `0700`), `remove_record`, `read_records` (every `*.json`: parsed, or reported as unreadable with its file name, never thrown), `is_stale` (pid not running), and `sweep_stale` (removes only records whose pid is not running). A record that does not parse is reported and left alone, never overwritten. `ScopedServeRecord` is an RAII holder that removes its file on destruction. |
| `source/presentation/httpserver/admin_auth.h/.cpp` | A read-only `read_admin_token(config_path)` beside `load_or_create_admin_token` (`:31`), returning nothing when the file is absent and creating nothing. `serve status` uses it; `serve` keeps the creating load. |
| `source/presentation/httpserver/serve.h/.cpp` | `ServeOptions` gains a `ServeCounters*` (open connections, requests in flight; plain atomics in a socket-free header, `httpserver/serve_counters.h`). `run_server` installs a counting `TaskQueue` over httplib's default `ThreadPool` (`server.new_task_queue`; httplib enqueues one task per accepted socket that processes and closes it, `httplib.h:13866` in the pinned v0.56.0), so a task's start and end are a connection's open and close. The dispatch lambda (`serve.cpp:146-148`) counts requests in flight. Nothing new references `listen`/`accept`. |
| `source/presentation/httpserver/serve_counters.h` (new) | `ServeCounters`: plain atomics (open connections, requests in flight) in a socket-free header. |
| `source/presentation/httpserver/admin_status.h/.cpp` (new) | `GET /v1/admin/status`. It reads the instance id and start time from `AdminOptions`, the served set and default from the `Handler`, each served backend's load state through the same call `GET /v1/model/status` makes (`handler.cpp:887-907`), `sessions().size()`, the counters, and `JobRegistry::list()` for running jobs. |
| `source/presentation/httpserver/mux.cpp` | The row `{"GET", "/v1/admin/status", true, …}` behind the existing gate; `kRoutes` grows from 97 to 98 (`mux.cpp:31`). |
| `source/presentation/cli/serve_cmd.cpp` | The callback generates the instance id before it builds the admin handler. In `on_listening` (`:448-450`), once the actual port is known, it sweeps stale records and writes this server's record, held by a `ScopedServeRecord` that lives until `run_server` returns or throws (`:478-485`). A bind refusal or a bind failure throws before `on_listening`, so it leaves no record. The start line is unchanged; with `-v` it adds one note, `runtime record: <path>`. `status` is a subcommand of `serve`; the parent's callback runs only when no subcommand was given, so `apogee serve` keeps serving as today. |
| `source/presentation/cli/serve_status.h/.cpp` (new) | The verb, `apogee serve status [--output-format text\|json]`. It resolves the config path without requiring the file, reads the records, and for each live one asks `GET <admin.url>/status` through an injected `HttpTransport`. It sets a `Host` matching the record's address, a 2-second connect timeout and a 5-second total, and no proxy, so `http_proxy` in the environment never carries the token off the machine. It checks that the answering instance id is the record's. The JSON document's shape follows the table. Help and completion per [ADR 0007](../../../adrs/cli/tab-completion.md). |
| `source/presentation/cli/check.cpp` | A `Server` section beside `check_secrets` (`:1298`). It shows "not running" (Ok); one row per live record, "running, pid N, <url>, since <time>" (Ok); a stale record, "pid N is not running" (Warn, remedy `apogee check --fix`, which removes it); and a record or directory readable beyond its owner (Warn, `--fix` tightens). It opens no socket. |
| `source/presentation/cli/tui_parity.cpp` | The `serve` refusal matches bare `serve` exactly, and `serve status` runs on the exec line (Open questions). |

The `serve status` JSON document:

```text
{"schema": 1, "running": <any live>, "servers": [{"state", "record": {…}, "live": {…} | null, "problem": "…" | null}]}
```

**Reference.**

- In-house precedents:
  - The PID lock (`platform/pid_lock.h:8-23`, Milestone Z and 27h): a file holding a pid, made exclusively, its holder read as running through `process_running`, a dead holder's file taken over only by the one who means to (`take_stale`). The record follows that shape, and its reads never take over.
  - The admin token beside the config (`admin_auth.h:9-31`): it follows `--config` and `--custom`, and `check` says "not generated yet" as an Ok row (`check.cpp:1303-1307`). The record follows the same rules, since it names that token.
  - `write_file_atomically(…, true)` for private writes (`config_edit.h:478`).
  - `data/transport`'s scripted `HttpTransport` seam (`http_client.h:16-29`, `:108`), which keeps the cloud backends' tests off the network.
  - `GET /v1/model/status` (`handler.cpp:887-907`), whose per-backend load state the status route reuses rather than re-deriving.
- Prior art:
  - Jupyter's runtime files: each server writes `jpserver-<pid>.json` (pid, URL, port and more) in a per-user runtime directory, and `jupyter server list` reads them and drops the dead ones. Divergences: Jupyter's file carries the server's token, and ours names the token's file only. A read here never deletes: the next `serve` and `check --fix` do.
  - Ollama's CLI asks its own local server over loopback HTTP (`ollama ps` lists what the server has loaded). Apogee's verb does the same, but finds the server through the record instead of a fixed port, since `--port 0` and two servers on one install are both legal.
  - Pid files under a service manager (`/var/run/*.pid`, `systemctl status`): a pid alone cannot tell a hung server from a reused pid. The instance id answered over loopback is what tells this server from any other process.

**Docs when it ships:**

- [http-api.md](../../../reference/cli/http-api.md) gets `GET /v1/admin/status`, and a "Finding a running server" note under Starting the server: the record, its location and fields, and that it names the token's file, never the token.
- The CLI `serve --help` epilogue names `serve status`.
- CLI CLAUDE.md's socket sub-rules get one line: "`serve status` is a client of its own install's server; it never listens."

## Testing

Hermetic: a temp `APOGEE_HOME`, the mock backend, handlers driven through `Mux::dispatch` with no port wherever a port is not the point.

- **`tests/data/runtime/serve_record_test.cpp`** — round trip; `0600` file and `0700` directory; the exclusive write; a dead pid read as stale; `sweep_stale` removing only dead pids (sparing live pids); a corrupt record reported, never thrown, never deleted; the scoped holder removing on destruction and on exception.
- **`tests/presentation/httpserver/admin_status_test.cpp`** — `401` without the token and with a one-byte-off token; the document's fields; a session created through `/v1/chat/completions` counted; the counters read through; no path, pid or config value in the body.
- **`tests/presentation/cli/serve_status_test.cpp`**, over a scripted transport — running; not running (no directory, and nothing created); stale; unresponsive (connect refused, timeout); instance mismatch; two servers; text and JSON; the token never in stdout or stderr; no admin token created on a fresh home.
- **`check_test.cpp` and `leak_test.cpp` extended** — `leak_test.cpp` searches the record, the status document (text and JSON), `GET /v1/admin/status` and the `-v` logs for a distinctive admin token.
- **`parity_test.cpp`** — the `serve status` row. **`tui_parity` tests** — bare `serve` refused, `serve status` allowed.
- **The `401` matrix** covers the new route, before routing.
- **The spike's probe is the regression fixture**: the shell case `cli.serve_status` (`tests/scripts/sh/serve_status.sh`) runs the branch binary against a temp `APOGEE_HOME` with the mock backend, and `serve --bind 127.0.0.1 --port 0` in the background, with stdin from `/dev/null`:
  - While it serves, `serve status --output-format json` reports `running` with the pid, and with the port the start line printed.
  - A served chat with a `session_id` moves `live.sessions.live` to 1.
  - After `kill -TERM` the record is gone and the state is `not_running`.
  - After `kill -9` the state is `stale`, `check` warns and `check --fix` removes the record. A second `serve` started over a stale record sweeps it.
  - Two servers give two entries.
  - On a fresh home, `serve status` creates neither `config/servers/` nor `config/admin-token`.
- **The anti-goal** — a test drives `chat` and `complete` with `config/servers/` absent, then present and unreadable. Both still answer, and neither touches it.
- **`cli.no_listen_symbols`** stays green with no allow-list edit.
- **`cli.http_api_conformance`** requires the route documented.
- **`cli.install_parity`** stays green: nothing is seeded.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Where does the record live? | `[default]` | At `<dir of the config file>/servers/<pid>.json`, beside the admin token it names. It follows `--config` and `--custom` as the token does, so `serve status` with the same root flags finds the server started with them. It sits inside `config/`, which the layout already marks private, so no layout row is added and `cli.install_parity` is untouched (the directory is created by the first `serve`, never seeded). The alternative, a new private `run/` layout row in the data directory, would change every install path and `check`'s Filesystem rows for one file a running server leaves, and is not taken. |
| How many records, and how named? | `[default]` | One record per running server, named by its pid. Two servers on one install both start as today (ADR 0006), and `serve status` lists each. The usual case, and what the server window shows, is one. When it finds more than one, the window says so; that is darwin 10b's to draw. |
| When is the record written and removed? | `[default]` | Written once the port is bound, in `on_listening`, so it always holds the real port, `--port 0` included. It is removed on every return from `run_server`, normal or thrown. A `kill -9`, a crash or a power loss leaves it stale. |
| What is stale, and who removes a stale record? | `[default]` | Stale means the pid is not running (`process_running`). The next `serve` sweeps stale records before it writes its own, and `check --fix` removes them. `serve status` and plain `check` report a stale record and never delete it (a read writes nothing). |
| What is a record whose pid runs but whose server does not answer as itself? | `[default]` | A record whose pid is running but whose server does not answer within the timeouts, or answers with another instance id, is `unresponsive`, with the reason ("no answer on <url>", "another server answers on <url>"). That covers a hung server and a reused pid alike, and the verb does not guess which. |
| Which flags does the record hold? | `[default]` | The **effective** values (the bind, the requested and the actual port, `allow_remote`, `-m` or `--all-backends`, the served list and the default, `tools`, `search`, the RAG collection and its source, `rag_limit`, `retriever`, `rerank`, `preload`, `ignore_timeout`, `session_ttl` in minutes, `verbose`), never the raw argv. A later flag can't then smuggle anything into the file unexamined. |
| What does `GET /v1/admin/status` answer? | `[default]` | `{instance, started, uptime_seconds, version, backends: [{name, default, state}], sessions: {live}, connections: {open, in_flight}, jobs: {running}}`. `connections.open` counts the asking connection, and the reference says so. No path, pid or config value is included: those are the record's, read locally. |
| What does `serve status` exit with? | `[default]` | `0` whenever it answers, in every state, the state being in the document. That is the house rule for a read that succeeded. A record directory it cannot read is the usual user error, naming the path. |
| What does the text form show? | `[default]` | One block per server: state and pid, the URL and whether it is loopback, since when (and uptime), what it serves, live sessions, open connections and requests in flight, running jobs, the admin URL and the token file's path. With no server: "no server is running for this install (<config dir>)". |
| Does `check` ask the live server? | `[default]` | No: `check` gains a `Server` section from the record and the pid alone. It opens no socket, so `check` stays offline and fast. The live half is `serve status`'s. |
| Does the shell's exec line run `serve status`? | `[default]` | Yes. The `serve` refusal becomes an exact match on bare `serve`, keeping its reason, and the refusal's tests pin both. If the table cannot express an exact match without growing a new kind of row, it gains one, and the tests pin it. |
| How does the CLI↔HTTP parity table classify `serve status`? | `[default]` | As a read served by `GET /v1/admin/status`. Its note says the record half (pid, paths) is host-local by nature. |
| How does 59d's network door classify `serve status`? | `[default]` | If 59d's network door has shipped when this item builds, `serve status` is classified there as refused. It asks the server's own machine about itself, and remote administering is 62g's to open. If 59d ships later, it classifies the verb the same way. |
| TLS: the record's scheme and pin | `(consumed decision)` | When [59a](../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices) serves `https://` with a pinned self-signed certificate, the record's `address.scheme` is `https` and it gains the pin, and `serve status` pins it on its loopback query. Whichever of 59a and this item lands second adds that. Until 59a, the scheme is always `http`. |
| Keeping the admin plane loopback-only, and the marked devices | `(consumed decision)` | [62g](administering-local-and-marked-devices.md)'s. Whatever it decides must keep `serve status` answering on the server's own machine, including a server bound to one non-loopback address (asked at that address, a same-machine peer). |
| Reload, where each flag came from, `managed_by`, connections per credential | `(consumed decision)` | Reload and served-vs-disk are [62b](serve-reload-and-served-vs-disk.md)'s. Where each flag's value came from is [62c](serve-section-in-config.md)'s. `managed_by` and the service verbs are [62d](serve-as-a-background-service.md)'s. Connections per credential are [62e](connections-and-activity.md)'s. Each adds fields to the record or the route under `schema: 1`. |
| The app's parity row for `serve`, and the window's "this Mac serves" state | `(consumed decision)` | [darwin 10b](../../darwin/macos/v0.2.4/server-window.md)'s. The app's row is today `carvedOut` at darwin `Parity.swift:83`, matched by prefix so it refuses `serve status` too. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Wall A2 found by the admin-mode and people spike, and re-measured the same day against the branch binary (`apogee 0.2.0 (b37b0a9f)`) | — |
| 2026-11-14 | An admin mode, a separate "Apogee Server" window in the macOS app, offered only on the Mac that serves, driving the **local CLI over pipes**. That makes a server's state a thing the CLI must be able to read over pipes, which is this item's reason to exist. | the user |
| 2026-11-14 | The window installs the server as a background service (launchd) and starts, stops and restarts it ([62d](serve-as-a-background-service.md)). A managed server and a hand-started one must both be findable the same way, so the record is written by `serve` itself, never by the service wrapper. | the user |
| 2026-11-14 | Administering is local by default, and the owner may mark chosen paired devices as allowed to administer remotely ([62g](administering-local-and-marked-devices.md)). That revises [59d](../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands)'s default of one admin token for any network caller; otherwise the admin plane stays local-only. `serve status` asks only the server on its own machine. A remote device's view of server status goes through 62g's path, not this verb. | the user |
| 2026-11-14 | Placement: the server console (CLI track 62, darwin/macos track 10's 10a-10b) and people and access (CLI track 63, darwin/macos 10c) both go in v0.2.4, with nothing already queued renumbered. This item is 62a, the first of the track and ungated, because 62b, 62d, 62e and darwin 10b all need a server they can find. | the user |
| 2026-11-14 | The standing law, restated by the user the same day: remote use is an add-on, and the CLI alone and the Mac app over pipes stay complete and need no server. Hence the anti-goal (Constraints): nothing reads the record except `serve status` and `check`. | the user |
| 2026-11-14 | The user's calls on people and access (v0.2.4, track 63) shape what this item may report. The owner sees members' metadata (devices, apps, activity, which model, when), never chat contents, so the status route and the record carry counts and states only: no session id, no message, no prompt, and no person, since a person exists only from [63a](people-on-one-server.md). The user's words are "people" and "access" (Owner, Member), never "roles", which in Apogee means model roles; nothing here names either. The taken default that live changes apply on the spot, with what still needs a restart said, is [62b](serve-reload-and-served-vs-disk.md)'s, and this item's record is what 62b compares against. | the user |
| 2026-11-14 | The SPEC amendments this item serves are already written: CLI SPEC Core surfaces 4 ("Revised again 2026-11-14") and GUI SPEC Core surfaces 3 (the server window). No SPEC edit rides with this item. | the spec |
| 2026-11-18 | Moved here from v0.2.6 when the releases were merged; the id is unchanged. | the user |

## Out of scope

- Reloading a running server, and served vs on disk (62b).
- The `serve` config section (62c).
- The launchd service and its start, stop and restart verbs (62d). A hand-started server still stops with Ctrl-C or a signal, as today. A `serve stop` for one is not added.
- Connections and activity per credential, and caller identity on events (62e).
- The audit log (62f).
- Keeping the admin plane local, and marked devices (62g).
- The other local admin reads (62h).
- A streaming or `--watch` status (`GET /v1/admin/events` already streams lifecycle events).
- Asking a server on another machine.
- The server window itself (darwin 10a, 10b).

## Links

- **Blocked by:** — · **Blocks:** [62b](serve-reload-and-served-vs-disk.md), [62d](serve-as-a-background-service.md) (with 62c), [62e](connections-and-activity.md), [darwin 10b](../../darwin/macos/v0.2.4/server-window.md)
- **Relates to (siblings):**
  - [62b](serve-reload-and-served-vs-disk.md), reload and served vs disk, gated on this item: it adds a `reload` route beside `status`, and reads the record to find the server.
  - [62c](serve-section-in-config.md), the `serve` config section: the record's `flags` gain where each value came from (flag or config).
  - [62d](serve-as-a-background-service.md), the launchd service, gated on this item and 62c: its `service status` is this record plus `managed_by`.
  - [62e](connections-and-activity.md), connections and activity per credential, gated on this item: the route's `connections` counts grow per credential.
  - [62f](audit-log.md), the audit log.
  - [62g](administering-local-and-marked-devices.md), administering local plus the devices you mark.
  - [62h](local-admin-reads.md), what a local admin screen reads.
  - [59a](../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), paired devices and TLS: the record's scheme and pin.
  - [59c](../../../assistant/cli/MILESTONES.md#2026-11-29--many-sessions-at-once-backlog-item-59c-the-server-runs-many-sessions-at-once), many sessions at once.
  - [59d](../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands), the network door that classifies every command.
  - [59f](../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves), paired apps with scopes.
  - GUI: [darwin 10a](../../darwin/macos/v0.2.4/design-the-server-window.md) draws the window's status states, and [darwin 10b](../../darwin/macos/v0.2.4/server-window.md), gated on this item, reads `serve status --output-format json` to decide whether this Mac serves. [7a](../../darwin/v0.2.4/app-connection-local-or-server.md) is the client side, which never connects to this Mac's own server.
- **Relates to (specs and ADRs):** [GUI SPEC](../../../assistant/gui/SPEC.md) → Core surfaces 3; [CLI SPEC](../../../assistant/cli/SPEC.md) → Core surfaces 4; [CLAUDE.md](../../../assistant/cli/CLAUDE.md); [ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0002](../../../adrs/cli/mode-parity.md), [ADR 0006](../../../adrs/cli/backwards-compatibility.md), [ADR 0007](../../../adrs/cli/tab-completion.md), [ADR 0008](../../../adrs/cli/module-map.md), [ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md); [http-api.md](../../../reference/cli/http-api.md)
- **Follows from:** the admin-mode and people spike, 2026-11-14 (wall A2)
