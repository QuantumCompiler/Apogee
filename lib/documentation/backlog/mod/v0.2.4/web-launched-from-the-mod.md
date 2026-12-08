# MOD-3d · The mod launches it

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Claude plugin (mod) |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | The mod: a new Infrastructure package (`src/infrastructure/web/`), `/apogee web`, the pane (`src/presentation/pane/`), the plugin's options; the mod CLAUDE.md and ADR 0001 |
| **Labels** | `web-ui` `launcher` `pane` `spec-revision` |
| **Epic** | Track 3 · Apogee in the browser |
| **Blocked by** | — ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) shipped 2026-12-07) |
| **Blocks** | — |
| **Reporter** | The browser-UI spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

The server ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)) can start, but nothing in Claude starts it or points the person at it. This item makes the mod its launcher: `/apogee web` finds a Python 3.9 or later, starts the server for the session's binary or reuses the one running, and opens it in the browser; `/apogee web stop` ends it. The pane becomes a glance (whether the server runs, its tabs and jobs) with **Open**, **Copy link** and **Stop**, the old detailed pane kept behind a plugin setting for v0.2.4. And the narrowed no-ports rule is recorded where agents read it: the mod CLAUDE.md's invariant and checklist, and a note on ADR 0001.

## Description

### User story

**As** a person using Apogee through Claude,
**I want** one command, or a button in the pane, that opens Apogee in my browser, reusing the server another session started, and a way to stop it,
**so that** the browser view is one press away and never a server I have to manage myself.

### Background

The user's calls (2026-12-05): the SPEC is revised narrowly (call 1: only the mod's own web server, loopback, token-gated, driving `apogee` over pipes; the mod's TypeScript still makes no HTTP call); the server outlives Claude Code, one per machine and channel, reused by every session, stopping after 30 minutes with no tab (call 2); the old pane is kept behind a setting for v0.2.4, the pane defaulting to a glance with Open and Copy link, and removed in a later release (call 3). The agent defaults: Python found by a small ladder (the plugin option `python`, `/opt/homebrew/bin/python3`, `/usr/bin/python3`).

The mod never speaks HTTP: it starts and stops the server by running `main.py` through `$.process`, learns its state by reading `web.json` through `$.fs`, and hands the browser the URL by `open` or the clipboard. The SPEC revisions are dated 2026-12-05 in the [mod SPEC](../../../assistant/mod/SPEC.md) and the [CLI SPEC](../../../assistant/cli/SPEC.md); this item writes the rest of the record.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe; the API read from `lib/src/mod/vendor/claude-code/index.d.ts`, the 2.1.326 declarations):

1. **W1 — written rules forbid the localhost UI.** Mod `SPEC.md:9` ("…never a port") and `:26` ("No ports, no cloud sessions"); mod `CLAUDE.md:26` (⚠ the mod is a client of the binary: "never opens or connects to a localhost port"), `:34` (`$.http` refused, "so nothing of the mod opens a port"), `:90` (the checklist: "no ports"); `adrs/mod/layer-enforcement.md:30` (`http` no layer's, "opens no port"); CLI `SPEC.md:31` and `:77` (local front-ends are pipes, strengthened 2026-08-24); CLI `CLAUDE.md:110` (no HTTP path for local work); GUI `SPEC.md:34`. Settled by the user's call 1, its SPEC revisions dated 2026-12-05; the mod CLAUDE.md and the ADR are this item's.
2. **W4 — in the desktop app a link to `http://127.0.0.1` is plain text.** `LinkProps.href`: "on a remote surface anything but the `https:` URL its wire promises: the text is drawn plain" (`index.d.ts:6712-6714`); the terminal draws OSC 8 links (works). `Markdown` accepts `http:` (`:6774`) with `onLinkPress` (`:6790`); its click behaviour is untested. So the pane cannot rely on a link: an **Open** button runs the platform's opener through `$.process`, beside **Copy link** (`$.ui.copy`, `:2942`) and a Markdown link.
3. **W5 (the mod's side) — nothing the mod spawns outlives it.** No detach option on `ProcessSpawnRequest` (`:10068-10091`); `$.process.spawn`'s loop is the child's life (`:4187-4207`); `session.end` gives one 1.5 s bound (`:13885-13893`). So the mod runs `main.py start` with `$.process.run` (one shot, `:4166-4183`), which returns once the daemon has detached ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)), and never holds the server as its child.
4. **W6 — the mod cannot health-check the server over HTTP.** `$.http` refused in every layer (`tests/architecture/layering/check.mjs:65`). The server's heartbeat in `web.json` ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)) is read through `$.fs.read` (`:3854-3860`), Infrastructure's noun.
5. **W7 — there is no open-in-browser API.** The `$.ui` methods (`:2668-2973`) have none; W4's Open button is the answer.
6. **The pieces the API gives.** `$.plugin.root` locates the plugin's files, `web/server/main.py` among them (`:2655-2662`, `:3861`); `CLAUDE_PLUGIN_DATA` comes from `$.process.hookEnv()` (`:4228-4235`); `$.store` keeps JSON across sessions (`:3992-3997`); `$.clock` timers (`:4074-4115`); `$.session.info()` says the platform (`:3339-3347`; `platform`: `macos | windows | wsl | linux | unknown`, `:14038`). The process API is marked "CLI only" (`~:4160`).
7. **The binary is already resolved.** Discovery's answer (path, version, channel, source) is in `$.state` (`src/business/client/client.ts:33-35`, `src/data/state/binary.ts:10-35`); discovery reads the `binary` and `channel` options (`src/infrastructure/discovery/discovery.ts:56-61`), never `PATH` (`:4`). The launcher hands that answer to the server; it never looks for the binary again.
8. **The pane today.** `/apogee pane` opens it (`src/business/commands/plan.ts:82`); the widget glance "Apogee: N runs training · backend vN" (`src/presentation/pane/pane.tsx:29-31`, `words.ts:74-83`); the full pane `paneLines` (`pane.tsx:33-…`); its reads and 15 s poll (`src/business/pane/pane.ts:30,65-143`). The plugin's options today: `binary`, `channel` (`.claude-plugin/plugin.json`).

## Acceptance criteria

- [ ] **Given** no server running, **when** `/apogee web` runs, **then** the mod finds Python by the ladder, runs `<python> -E -s <plugin root>/web/server/main.py start --binary <discovered path> --channel <channel> --data <CLAUDE_PLUGIN_DATA>`, opens `http://127.0.0.1:<port>/open?token=<token>` with the platform's opener, and answers with the link; the dispatch never waits on the server beyond `start`'s own return.
- [ ] **Given** a live server (heartbeat at most 30 s old) for the same binary and channel, **then** `/apogee web` reuses it (no second server; `start` says `"reused": true`) and opens the same URL.
- [ ] **Given** a live server for another binary, **then** `/apogee web` starts nothing and says which binary's server runs and to run `/apogee web stop` first.
- [ ] **Given** `/apogee web stop` or the pane's Stop, **then** the mod runs `main.py stop` and says whether a server was running.
- [ ] **Given** no Python 3.9 or later on the ladder, **then** `/apogee web` and the pane say each place tried with what it answered, and to install Python 3.9 or later or set the `python` option; the rest of the mod works.
- [ ] **Given** the `pane` option unset or `glance`, **when** the pane is opened, **then** it shows the glance: running or not, since when, its tabs and jobs, the binary and channel it drives, with Open, Copy link and Stop (Start in place of Open and Stop when none runs), and a Markdown link; **given** `detailed`, **then** today's pane, unchanged.
- [ ] **Given** the glance shown, **then** it reads `web.json` on open and every 15 s while shown (the pane's rule), saying a stale heartbeat as "not running".
- [ ] **Given** Copy link, **then** `$.ui.copy` receives the URL and the pane says it was copied (or why not).
- [ ] **Given** a platform with no opener (not macOS or Linux), **then** Open is not offered and Copy link is; **given** Windows, **then** the glance says the browser UI needs macOS or Linux and the `pane` option falls back to `detailed`.
- [ ] **Given** the mod's TypeScript, **then** the layering check still refuses `$.http` in every layer, and only Infrastructure reaches `$.process` and `$.fs`.
- [ ] **Given** the docs, **then** the mod CLAUDE.md's invariant, its `$.http` paragraph and its checklist state the narrowed rule, and ADR 0001 carries a dated note on `web/`.

## Constraints

- **The narrowed no-ports rule** (the user's call 1): the mod's TypeScript opens and connects to no port; the one port is the mod's own Python server's, on `127.0.0.1`, token-gated, driving `apogee` over pipes; `apogee` opens none for local use.
- **The security design and the state file are consumed** ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): the launcher passes the binary and the data folder, reads `web.json`'s fields as 3a defines them, and derives the URL from `port` and `token`. It never writes `web.json`.
- **One door to `$.process`**: every program the mod runs goes through Infrastructure's runner (mod CLAUDE.md → Code Style, "Every run of the binary goes through Infrastructure's runner").
- **Dev never drives production** (`discovery.ts:8-10`): the server is started with discovery's answer and channel, never with a binary of the launcher's own finding.
- **A run that cannot start is a value said, never a throw** (Code Style).
- **The four-layer law** (ADR 0001): Infrastructure runs and reads; Business decides (reuse, stale, which button); Presentation draws and registers; every `on(...)` stays in `hooks/register.tsx`.

## Technical approach

Paths under `lib/src/mod/`.

| File | Change |
|---|---|
| `.claude-plugin/plugin.json` | Two options: `python` (string, default empty: "The python3 to run Apogee's browser UI with, as a path; empty: /opt/homebrew/bin/python3, then /usr/bin/python3") and `pane` (`glance` default, `detailed`: "glance shows Apogee's browser UI and opens it; detailed is the pane as it was, kept for v0.2.4"). |
| `src/infrastructure/runner/runner.ts` | `runProgram($, path, args, init)`, the one door to `$.process.run` for any program; `runBinary` becomes its named use for `apogee`. |
| `src/infrastructure/web/python.ts` | The ladder: the `python` option (trimmed, `~/` expanded), `/opt/homebrew/bin/python3`, `/usr/bin/python3`; each probed by `<path> -E -s -c "import sys; print('%d.%d.%d' % sys.version_info[:3])"` within 10 s, the first at 3.9 or later taken; no `PATH` lookup (discovery's precedent). |
| `src/infrastructure/web/server.ts` | `startServer`, `stopServer` (`main.py start|stop` through the runner, the exit codes of 3a mapped to values), `readServerState` (`$.fs.read` of `<CLAUDE_PLUGIN_DATA>/web.json`, `hookEnv` for the folder), `openUrl` (`open <url>` on `macos`, `xdg-open <url>` on `linux`, from `$.session.info().platform`). |
| `src/data/state/web.ts`, `types/index.d.ts` | The `$.state` atom `apogee.web` (shape `web-1`): the server as last read, the Python found or why none, the last outcome of a start or stop. |
| `src/business/web/web.ts` | The decisions: alive (heartbeat at most 30 s old), reuse or start, the other-binary refusal, the glance's poll (15 s while shown, the pane's rule), the URL from port and token. |
| `src/business/commands/plan.ts` | `web` and `web stop` join the plan (`said === 'web'`, `said === 'web stop'`) and the help list. |
| `src/presentation/commands/apogee.ts`, `render.ts` | `/apogee web [stop]`'s answers: the link, reused or started, or why not. |
| `src/presentation/pane/` | The pane by the `pane` option: `glance.ts` (the glance's words and its Open, Copy link, Stop, Start buttons and Markdown link, the widget placement's line too) beside today's drawing for `detailed`. |
| `hooks/register.tsx` | Reads the two options and hands them down; no new hook (the commands and the pane are registered as today). |
| `tests/infrastructure/web/`, `tests/business/web/`, `tests/presentation/pane/`, `tests/presentation/commands/` | Below. |
| `tests/support/machine.ts` | The scripted machine grows `fs.read` (files by path), `process.hookEnv`, `session.info` (the platform) and `ui.copy`, and scripts `python3` and `main.py`'s answers as it scripts the binary's. |
| `tests/architecture/layering/` | Planted: `$.fs` and `$.process` from Business or Presentation still fail; `$.http` still fails everywhere. |

**Docs this item writes** (the record of the narrowed rule, W1):

- **[mod CLAUDE.md](../../../assistant/mod/CLAUDE.md)**: ⚠ The mod is a client of the binary — the rule reads "The mod's TypeScript never opens or connects to a port; its one port is its own web server's (`web/`, since 3a), bound to `127.0.0.1`, token-gated, driving `apogee` over pipes; `apogee` opens none for local use" with the date and the user's call; the Enforced-by paragraph keeps `$.http` refused and names 3a's tests as the server's enforcement; the checklist line "no ports" becomes "no port from the TypeScript; the web server's rules (3a) hold". The Codebase Map gains `src/infrastructure/web/`, `src/business/web/`, `src/data/state/web.ts`, and the options in the manifest row. Code Style gains "the mod starts the web server and reads its state file, never speaks to it".
- **[ADR 0001](../../../adrs/mod/layer-enforcement.md)**: 3a wrote the note "Beside it 2026-12-07" (`web/` outside the four layers, unread by the layering check, held by its unittest suite and the package test; `http` stays no layer's); this item adds the launcher's side to it (the TypeScript starts the server and reads its state file through `$.process` and `$.fs`, never `$.http`).
- **The mod SPEC**: Core surfaces 3 (the pane) and a new surface (the browser UI) in the words of what shipped; the revision itself is already dated there.
- **The CLI CLAUDE.md `:110` and the GUI SPEC `:34`**: read and left standing when their words concern `apogee` and the GUI (they do not forbid the mod's server); a one-line pointer to the mod SPEC's revision only if a reader could take them to.

## Testing

Hermetic: every test runs over `tests/support/machine.ts` (the engine's test double, `claude-code/testing`), with scripted `python3` and `main.py` answers and scripted files; no real Python, server or binary.

- **The ladder.** The option first; Homebrew's next; `/usr/bin/python3` last; a 3.8 answer passed over with its version said; a hung probe passed over at 10 s (the mocked clock); none found → the value saying each place and answer.
- **Start and reuse.** No `web.json` → `start` run with exactly `-E -s <root>/web/server/main.py start --binary <discovered> --channel <channel> --data <hookEnv's CLAUDE_PLUGIN_DATA>`, then the opener with the derived URL; a fresh `web.json` for the same binary → `start` answers reused, the same URL; exit 5 → the other-binary words; exit 3 and 4 → their words; a stale heartbeat (31 s, the mocked clock) → said not running.
- **Stop.** `main.py stop` run; the glance re-read.
- **The pane.** Over both surfaces (`tests/support/pane.ts`'s `SURFACES`): `pane` unset → the glance with its buttons (each press's run or copy asserted); `detailed` → today's pane tests unchanged and passing; the widget line in each mode; on `windows` → no Open, the fallback said.
- **Platform openers.** `open` on `macos`, `xdg-open` on `linux`, none elsewhere.
- **Layering.** The planted violations above.
- **Gate:** `CLAUDE=<2.1.326 or newer> npm run check` in `lib/src/mod`; a live look on the dev host (`claude --plugin-dir lib/src/mod`, the dev channel): `/apogee web` opens the page; a second session reuses it; quitting Claude leaves it serving; the glance in the desktop app and the terminal (whether the Markdown link's click works, recorded in MILESTONES).

## Open questions

| Question | Status | Answer |
|---|---|---|
| Does `/usr/bin/python3` on a Mac without the Command Line Tools raise an install dialog when probed? | `[default]` | From knowledge, not measured: it is a stub that does. The ladder probes it only after `xcode-select -p` exits 0 (run through the runner); otherwise it says the Command Line Tools or Homebrew's Python are needed. The build measures it and logs the answer. |
| Does Stop ask first? | `[default]` | No: it changes no store, and the server starts again on the next Open. The glance says how many tabs it closes. |
| Is the Python ladder's answer kept across sessions? | `[default]` | No: probed once a session (about 30 ms a probe), kept in `$.state`; `$.store` only if the live look finds it slow. |
| A live server for another binary | `[default]` | Never replaced silently: said, with `/apogee web stop` as the way. |
| The state file's name and fields, the URL, the gates | `(consumed decision)` | [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone). |
| The glance's words and layout | `(consumed decision)` | [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) draws the pane's new glance. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The SPEC is revised narrowly: only the mod's own web server, on `127.0.0.1`, token-gated, driving `apogee` over pipes; `apogee` opens no port for local use; the mod's TypeScript makes no HTTP call (`$.http` stays refused). | the user |
| 2026-12-05 | The server outlives Claude Code: one per machine and channel, reused by every session, stopping after 30 minutes with no tab. | the user |
| 2026-12-05 | The old pane stays behind a setting for v0.2.4; the pane defaults to a glance with Open and Copy link; the old pane is removed in a later release. | the user |
| 2026-12-05 | Placement: mod track 3, the v0.2.4 table. | the user |
| 2026-12-05 | Python found by a ladder: the `python` option, `/opt/homebrew/bin/python3`, `/usr/bin/python3`. | default |
| 2026-12-05 | An Open button running the platform's opener, beside Copy link and a Markdown link, since an `http:` link is plain text on the desktop surface (W4, W7). | the spike |
| 2026-12-05 | The mod reads the server's heartbeat through `$.fs`, never HTTP (W6). | the spike |
| 2026-12-07 | What 3a shipped, for this build: `main.py start` prints the state as one JSON line **without the token** (and `"reused"`), so the launcher reads the token from `web.json` through `$.fs`; the state file stays `web.json` in `CLAUDE_PLUGIN_DATA`, which Claude Code keys by plugin id (`apogee@inline` and an installed `apogee` get different folders); exit 5 means a live server for another binary or channel in that folder. | 3a's build |

## Out of scope

- The server, its security, the state file and the packaging ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)); the page ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane), [3c](web-actions-and-live-training.md), [3e](web-richer-views.md)).
- Removing the detailed pane (a later release, the user's call 3).
- The Claude Code plugin of static files (`claude-code/`): it registers the MCP server only and is unchanged.
- Windows support for the browser UI.

## Links

- **Blocked by:** — ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) shipped 2026-12-07)
- **Relates to:** [3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) · [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) · [ADR 0001](../../../adrs/mod/layer-enforcement.md) · [mod SPEC](../../../assistant/mod/SPEC.md) · [CLI SPEC](../../../assistant/cli/SPEC.md)
- **Follows from:** the browser-UI spike (2026-12-05)
