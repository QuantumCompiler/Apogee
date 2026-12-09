# ADR 0001 — Four layers, dependencies point down, regardless of language and framework

**Status:** Accepted · **Date:** 2026-10-21

## Context

The repo's law, third application: the CLI proved the shape and build-enforces it ([its ADR 0001](../cli/layer-enforcement.md)); the GUI adopted it for Swift with its own teeth ([gui ADR 0001](../gui/layer-enforcement.md), the user's call that the law holds "regardless of the language and framework"). The mod is TypeScript inside Claude's plugin host — a third language, the same drift risk — and the user's call (2026-10-21, with the mod spike) extends the same law to it.

## Decision

The mod is four layers, lowest to highest, with the same downward law:

1. **Infrastructure** — the process runner over `$.process.run`, binary discovery: what everything stands on.
2. **Data** — the CLI's documents as tolerant types, the mod's own state atoms: how the outside world is represented.
3. **Business** — the Apogee client: reads, supervised runs, the logic behind tools, commands and the pane's state.
4. **Presentation** — the pane, status line, toasts and slash registration: the only layer that touches `$.ui`.

**A package may depend only on its own layer or below.** The host's `$` APIs are confined to their layers: `$.process` is Infrastructure's, `$.ui` is Presentation's, atoms are Data's — a Business file that renders or spawns is the drift this record exists to refuse. The composition root (`hooks/register.tsx`) wires the layers and holds nothing itself, as `main.cpp` and `ApogeeMain` do.

## Consequences

- Adding a package means declaring its layer; the directory (`src/<layer>/<package>/`) states the declaration.
- Handler logic is Business and testable without the host: Presentation registers, Business decides.
- A change that would point an import upward is an architecture change — the planning docs, never a clever import.

## Enforcement

Lands with the scaffold's first build (the queue's 1a, honoring the law's teeth-at-birth precedent): a layering check over the TypeScript import graph — each file's imports held to its layer's row, an upward or undeclared edge failing by name, an empty graph refused — the CLI's `harness.layering` and the GUI's `tests/architecture/layering` as the reference implementations. Until then, this record and review hold the line.

**Landed 2026-11-21** (1a, the scaffold): `lib/src/mod/tests/architecture/layering/check.mjs`, run by node (`npm run layering` over the tree, its planted violations under `npm run test:node`), never under `claude plugin test`, whose tests have no file system. It reads the graph with the TypeScript compiler API. The import rules: every file of `src/` sits at `src/<layer>/<package>/`; every layer has a package and every package its tests at `tests/<layer>/<package>/`; every file of the plugin has a place the check holds, so `hooks/` holds `hooks/register.tsx` alone, `types/` holds declarations (`.d.ts`) alone, and a layer's file that is not TypeScript (the engine loads `.js`, `.jsx`, `.mjs` and `.cjs` too) fails by name, since the check cannot read it; an upward edge (an import, a re-export or a type-level import, the composition root's included) fails by name; the contract imports nothing of the mod but itself, so no edge is laundered through it; an undeclared edge fails, which is anything from outside the mod but `'claude-code'`, or `'claude-code/testing'` and the tests from inside the plugin; an `import()` fails; and an empty graph is refused. The `$` nouns, by the type checker's word on which property is the engine's, however the engine is named, destructured or indexed: `process`, `fs` and `env` are Infrastructure's; `state`, `store` and the atom library Data's, whether it is imported or re-exported by name or `'claude-code'` is taken whole (`* as`, `export *`); `ui`, `command` and `tool` Presentation's; `http` no layer's, since the mod is a client of the binary and opens no port; and the composition root and the contract reach none. Reading `fs`, `env`, `store`, `tool` and `http` into the Decision's list is that item's call, recorded with it ([MILESTONES](../../assistant/mod/MILESTONES.md#milestone-a--the-mod-is-born)).

**Grown 2026-11-21** (1b, the tools, slash commands and status line; [MILESTONES](../../assistant/mod/MILESTONES.md#milestone-a--the-mod-is-born)): `$.clock` joins Infrastructure's nouns, since time and timers reach the host as processes do. `src/infrastructure/timer/` wraps it for the layers above: the status line's poll and the async law's window. Its planted test fails a Business and a Presentation file that reach it. Every other noun 1b reaches already had its row: `process` (`run`, and `spawn` for a supervised run), `state`, `ui` (`ask`, `status`, `toast`), `command` and `tool`.

**Beside it 2026-11-28** (2a, the Claude Code plugin; [MILESTONES](../../assistant/mod/MILESTONES.md#milestone-b--claude-aware-of-apogee)): `lib/src/mod/claude-code/` is a second plugin, static files with no code, outside the four layers. The check reads `hooks/`, `src/`, `types/` and `tests/` alone, so it never reads that folder; `tests/claude-code/plugin.test.mjs` holds the folder to its seven files instead, so no code lands there unread.

**Beside it 2026-12-07** (3a, the browser UI's web server; [MILESTONES](../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): `lib/src/mod/web/` is the mod's Python server (`web/server/`) and its static page (`web/static/`), outside the four layers. The engine never loads it: the mod runs it as `python3 web/server/main.py`. The check reads `.ts`/`.js`-family files under `hooks/`, `src/`, `types/` and `tests/` alone, so it never reads that folder (a page's `.js` under `web/static/` included); the server is held instead by its own unittest suite (`web/tests/`, `npm run test:python`, in `check` and in CI) and the package test, which pins the zip to `web/server/**` and `web/static/**` without `web/tests/` or Python's leavings. `http` stays no layer's: the TypeScript opens no port, and the server's one port is the user's narrowing of 2026-12-05 (`127.0.0.1` only, token-gated, a fixed command table). 3d adds the launcher's side.

**Launched 2026-12-08** (3d, the mod launches it; [MILESTONES](../../assistant/mod/MILESTONES.md#2026-12-08--web-launched-from-the-mod-backlog-item-3d-the-mod-launches-its-browser-ui)): the TypeScript starts the server and reads its state, never speaks to it. `src/infrastructure/web/` runs `main.py start|stop` and the platform's opener through the runner's one door to `$.process` (`runProgram`, `runBinary` its named use for `apogee`), asks the Python ladder its version the same way, and reads `web.json` through `$.fs` from the data folder `$.process.hookEnv()` names. Business decides (alive, reuse, the other binary's refusal, the glance's poll) and Presentation draws the glance and runs its presses, `$.ui.copy` among them. No noun moved: `process` and `fs` stay Infrastructure's, and `http` stays no layer's, its refusal now worded as the narrowed rule (the TypeScript opens and connects to no port; its one port is `web/`'s own server). Planted tests fail `$.http` in a file of each layer beside the launcher, and `$.fs` and `$.process` reached from `src/business/web/` and `src/presentation/pane/`.
