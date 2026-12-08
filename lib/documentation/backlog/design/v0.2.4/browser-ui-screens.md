# DSN-2a · The browser UI's screens

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | Design |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | The design app (`lib/design/prototype/`): a new Presentation module for the Claude mod's two surfaces, the browser page and the pane's glance |
| **Labels** | `design-first` `browser-ui` `mod` |
| **Epic** | Track 2 · the browser UI's screens |
| **Blocked by** | — |
| **Blocks** | [mod 3b](../../mod/v0.2.4/web-ui-at-parity.md) |
| **Reporter** | The mod's browser-UI spike (2026-12-05, the user's request); the user's call 4 |
| **Created** | 2026-12-05 |

---

## Summary

The Claude mod's pane is becoming a browser page that the mod's own local web server serves ([the mod's track 3](../../mod/README.md#v024)). The user's call: the page is drawn in the design app before the mod builds it, as every GUI screen is. This item draws every page mod 3b and 3e build (header, jobs, models, training with its live chart, the ledger timeline, graphs with the embedded graph, knowledge with search), the confirmation dialog mod 3c shows, and the pane's new glance mod 3d shows, over the CLI's recorded documents, with a board for each state. Mod 3b waits on it. It closes no wall itself: it settles the user's call 4 and draws what wall **W13**'s port renders.

## Description

### User story

**As** the person building the mod's browser UI (mod 3b, 3c, 3d and 3e),
**I want** each page, state, dialog and the pane's glance drawn in the design app over the documents the CLI really prints,
**so that** the build copies words, layout and tokens from one reviewed picture, and every part already maps to a CLI read or names the gap it waits on.

### Background

The spike of 2026-12-05 asked whether the mod's pane could become a browser UI served by a local Python web server that drives `apogee`. The user's calls that day: yes, with the SPEC revised narrowly for that server alone (`127.0.0.1` only, a per-launch token, `apogee` driven over pipes; [mod SPEC](../../../assistant/mod/SPEC.md), [CLI SPEC](../../../assistant/cli/SPEC.md), both "Revised 2026-12-05"); the server outlives a Claude Code session and stops after 30 idle minutes; the old pane kept behind a setting for v0.2.4, the pane defaulting to a glance with Open and Copy link; **design first** (call 4); and, as the default scope, parity plus watching (promote, rollback, live training), starting runs from the browser being a later item.

The design app draws the apps that drive the CLI. Its modules mirror the Mac app's module for module ([the design's ADR 0001](../../../adrs/design/react-design-prototype.md) §1), and `gallery` is the one Presentation module the Mac app lacks. The mod is a second app, with two surfaces this item draws: a browser tab (no window chrome, no sidebar, no key map of the Mac's) and a Claude Code pane. So the item adds one Presentation module for the mod and records it on the ADR.

The page is plain HTML, CSS and JavaScript with SVG charts, no build step, no CDN and a strict content-security policy (the mod's defaults, mod 3a and 3b). The design draws only what such a page can draw: no font it cannot ship, no chart library, every color a token the page's stylesheet copies from `lib/design/tokens.json`.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, a scratch `APOGEE_HOME`, mock trainer and backends only. The design app read at `d73032cc`.

1. **What the pane shows today, the page's parity bar** (`lib/src/mod/`):
   - the sections, in `EVERY_DOCUMENT` order (`src/business/pane/pane.ts:49`): a heading (the binary's version and channel, Read again; `src/presentation/pane/words.ts:48`), running jobs (`pane.ts:149-153`), roles (`models status`), local, cloud and other models (`models list`), training (`train status`: runs, pipeline, cycle, recent runs), the version ledger (`train versions`), graphs (`graph list`), and the 5 newest knowledge records with "N more" (`pane.ts:198`);
   - reads on open, training polled every 15 s only while the pane is shown (`PANE_POLL_MS`, `pane.ts:30`, `:112-143`), every document read again after Read again and after a confirmed command ends;
   - the last good read kept beside a failure with its age (`words.ts:102-116`); an older binary detected by exit 106 or 109 (`src/business/client/client.ts:30`, `:68`);
   - the widget's glance, "Apogee: N runs training · backend vN" (`src/presentation/pane/pane.tsx:29-31`, `words.ts:74-83`);
   - Promote on a complete recent run, a backend picked from the llamacpp and mlx entries, then `train promote <run> --as <backend>`; Roll back where a ledger has a version below the active one, `train rollback <backend>` (`pane.ts:167-191`, `src/business/commands/plan.ts:101-116`); each confirmed by a dialog showing the exact command (`src/presentation/pane/confirm.ts:27-48`), then a 10 s toast and the reads again.
2. **Every datum is a CLI document**, about 30 ms each (`check` 281 ms): `models list`, `models status` (`fields`), `train status` (`active_pipeline`, `cycle`, `cycle_active`, `cycle_error`, `latest_pipeline`, `pipelines`, `recent_runs`, `running`, `runs`, `stale_lock`, `versions`), `train versions [<backend>]`, `graph list`, `knowledge list`, `graph report --graph <g>` (`object: graph.report`, 11,710 bytes), `graph stats <g>`, `train pipeline status [<id>]`, `datasets list`, and `graph export html --graph <g> -o -`, a self-contained interactive page of 64,782 bytes with no external URL.
3. **Live training is a typed stream.** `train pipeline run --output-format stream-json` (2 stages × 20 iterations, mock) emitted 65 lines in 16 ms: `job`, `notice`, `stage` (pending → training → evaluating → fusing → passed, with `cumulative_score`), `iteration` (`iteration`, `iterations`, `loss`, `lr`, `throughput`, `stage`), and `document` last.
4. **The gaps the page draws around** (the CLI's track 65): a fresh install's `knowledge list` and `train cycle status` exit 1 with a sentence (W9, [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)); `models status`' values are display text, `clerk   (via models.default)` (W10, [65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data)); a run another process started shows no live progress (W11, [65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest)); promote and rollback answer in text (W12, [65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json)).
5. **The design app's state.** 20 Presentation modules on [its card](../../../../design/prototype/source/presentation/CLAUDE.md) (16 places, `styles`, `shell`, `app`, `gallery`); `gallery/Models/Boards.ts` has 97 entries under 6 headings, five on the Build page; the contract's gaps run to G32 (`gallery/Models/contract.ts`), so the next free id is G33 unless another item (darwin 10a) takes it first. A new module is a folder with `Views/` and `ViewModels/`, its `modules.json` entry, its tests and a preview per view; a new preset needs its fixture, its test and its board ([the design's guide](../../../assistant/design/CLAUDE.md) → What a change touches).
6. **Recordings that already exist** (the Mac app's, read in place through `@recorded`, [DEVELOPER.md](../../../assistant/design/DEVELOPER.md#where-a-recording-lives)): under `lib/src/darwin/tests/business/reads/Fixtures/`, `knowledge-list.json`, `knowledge-list-fresh.err`, `knowledge-query.json`, `models-list-*.json`, `models-status-*.json`, `train-status*.json` (fresh, none, pipeline running, cycle and its locks), `train-versions-adapters.json`; under `business/jobs/Fixtures/`, `graph-report-my-notes.json`, `graph-stats-my-notes.json`, `train-pipeline-run*.jsonl`. **Missing**: a `graph list` document, the `graph export html -o -` page (the Mac's `graph-export-html.txt` is the text line, not the page), a two-version GGUF ledger, and the `version` line with a channel.

## Acceptance criteria

- [ ] **Given** the built `lib/design/main.html`, **when** it starts at each `web…` and `pane…` preset (the boards below), **then** it draws that state in a browser-tab frame (the page) or a Claude Code pane frame (the glance), never inside the Mac window's shell; `npm run check` passes, its walk over every start preset for 30 ticks included.
- [ ] Each new preset has its board in `gallery/Models/Boards.ts`, `{ id, start, title, page: 'build', row, height, draws: 'screen', noOldBoard: true }`, titled `Browser · <state>` or `Pane · <state>`, on a new Build row under the heading "Screens — Apogee in the browser, and the mod's pane".
- [ ] Every part of the page reads a CLI document or stream named on the contract page's new **BROWSER UI** part; the four CLI gaps are open gaps (from the next free id) with their "Until then" fallback drawn on a board of its own and the CLI item that closes each (65a–65d).
- [ ] The page's live training replays a recorded `train pipeline run` stream on the stand-in's clock: the stage list moves and the loss chart grows a point per `iteration`.
- [ ] The confirmation dialog shows what the command does, then the exact command (`apogee train promote <run> --as <backend>`, `apogee train rollback <backend>`) in the code face, Run it and Cancel, focus on Cancel.
- [ ] Every color is a token, every size a `var(--t-…)`, every control a real `<button>`, `<input>` or `<label>`, text at 4.5:1 in all three themes; no board shows a token value, the launch URL's token, or a cookie.
- [ ] The processes page draws the mod's server outside Claude Code's children (it outlives the session), the browser tab reaching it on `127.0.0.1`, and the server driving `apogee` over pipes; nothing reaches an `apogee` port.
- [ ] **Given** the presets that exist before this item, **when** each renders, **then** `npm run parity` reads no new difference on any screen pair it judged before; the new differences on the BuildContract, BuildLayout and BuildProcesses pairs are this item's, each classed by a `fix` verdict citing `2a` in `parity/verdicts.json`, accepted once the design's [MILESTONES.md](../../../assistant/design/MILESTONES.md) holds this item's record under a heading holding "(backlog item 2a)".
- [ ] `lib/design/main.html` is rebuilt from the item's sources and the staleness check passes. Nothing is committed unless the user asks.

## Constraints

- **Every part maps to the CLI** ([the design's guide](../../../assistant/design/CLAUDE.md) → The design's rules). Each section names its read; a part the CLI does not offer is drawn with its fallback and a gap on the contract page, never as if it existed.
- **Honest by default.** The page says what the CLI says, in its words: a failed read shows the CLI's sentence beside the last good read and its age, as the pane does; an older binary says which release brings what it lacks; nothing invents a time estimate, a count or a size. A live chart draws only `iteration`s the stream sent.
- **Every color is a token; the page's stylesheet copies tokens.json.** The 25 colors in three themes and the type scale; nothing new unless genuinely missing, and then in `tokens.json` first. The page is a separate app (the mod's `static/`), so its stylesheet is a copy of the tokens the build makes, which is what `tokens.json` exists for.
- **Drawable by the page the mod builds.** Plain HTML, CSS and JavaScript, SVG charts, no build step, no CDN, a strict content-security policy (mod 3a, 3b). Nothing drawn needs a font, a library or a request the page cannot make. The embedded graph is the CLI's own page in a sandboxed frame (mod 3e), drawn here as a sandboxed `iframe` over the captured page.
- **No secret on a board.** The launch URL's token, the session cookie and the custom header (mod 3a) appear nowhere; the glance's Copy link copies a URL the board shows as `http://127.0.0.1:<port>/…` with the token elided.
- **Never listens; the binary's port is not the page's.** The processes page and the glance draw the mod's server, never `apogee serve`; the browser never talks to `apogee` itself ([CLI SPEC](../../../assistant/cli/SPEC.md) → Principles, "Revised 2026-12-05").
- **The data is the binary's own** ([ADR 0001](../../../adrs/design/react-design-prototype.md) §4). Recordings read in place; new ones captured with `npm run capture` in a throwaway `APOGEE_HOME` with the mock trainer and backends; a state the binary cannot answer yet (65a–65d's documents) hand-made in its item's exact shape, named `*-handmade*`.
- **The design's layers** ([ADR 0001](../../../adrs/design/react-design-prototype.md) §1–§3). The new module's view-models are plain TypeScript over the stand-in's interfaces; `app` is the composition root and decides what a `web…` or `pane…` start mounts; the shell never imports the module.
- **Keyboard first, plain words, no emoji.** The page has a key for Read again and for each section; the dialog is a real modal, Esc cancels.
- **The dev channel.** Any capture runs in a scratch `APOGEE_HOME`, never `~/.apogee` or `~/.apogee-dev`.

## Technical approach

Design only: no mod, CLI or app source changes. Paths under `lib/design/prototype/` (its `source/presentation/` unless said), and the rebuilt `lib/design/main.html`.

| File | Change |
|---|---|
| `source/presentation/mod/` (new module) | The mod's two surfaces. `ViewModels/`: `WebPageViewModel` (the reads in the pane's order, Read again, the 5 s training poll while live, the last good read and its age, the older-binary fallback, the live run folded from `JobProgress`), `PaneGlanceViewModel` (the glance's line, Open, Copy link, Stop, the old pane's setting), `ConfirmPlan` (the dialog's words and command). `Views/`: `WebPage` (the tab frame: address bar, header, sections), one view per section, `ConfirmDialog`, `LossChart` and `LedgerTimeline` (SVG), `EmbeddedGraph`, `PaneGlance`. `Previews/`: a named preview per state below. `Models/`: the section order and words as plain data. |
| `modules.json`, `source/presentation/CLAUDE.md` | The module's entry (`infrastructure/clock`, `infrastructure/process`, `data/protocol`, `business/jobs`, `business/reads`, `presentation/styles`; never `presentation/shell`), `presentation/app` gaining it, and its name on the card's Modules line. |
| `source/business/reads/` | The reads the page needs that no place reads yet: `GraphList` (`graph list`), and the training reads `Training.ts` already has; the ledger as `VersionLedger`. |
| `app/Previews/Presets.ts`, `app/ViewModels/AppViewModel.ts`, `app/Views/ApogeeApp.tsx` | The presets below, and the composition: a `web…` start mounts `WebPage` in a browser-tab frame and a `pane…` start mounts `PaneGlance` in a pane frame, each in place of the shell. |
| `fixtures/business/reads/`, `fixtures/business/jobs/` | Captures: `graph-list.json`, `graph-export-html-page.html` (`graph export html --graph <g> -o -`), `train-versions-gguf.json` (two GGUF versions), `version-dev.txt`; hand-made in their items' shapes: `knowledge-list-empty-handmade.json` and `train-cycle-status-empty-handmade.json` (65a), `models-status-roles-handmade.json` (65b), `train-pipeline-attach-handmade.jsonl` (65c), `train-promote-handmade.json` and `train-rollback-handmade.json` (65d). |
| `gallery/Models/Boards.ts` | A sixth Build row, the heading "Screens — Apogee in the browser, and the mod's pane", its entries in the order below. |
| `gallery/Models/contract.ts` | A **BROWSER UI** part: a row per section and act, naming its read; the four gaps (65a–65d) from the next free id, each with its fallback; and the decisions below in `contractDecisions`. |
| `gallery/Models/layout.ts`, `lib/design/tokens.json` | The page's regions (address bar, header, a single column of sections, the dialog) and the glance's; sizes only where genuinely new. |
| `gallery/Models/processes.ts` | Claude Code and the mod's module; the mod's server, started once and outliving the session (its state file beside it); the browser tab to the server on `127.0.0.1`; the server's `apogee` children over pipes. |
| `parity/verdicts.json` | The `fix` verdicts citing `2a` on the Build pages' pairs. |
| `lib/design/main.html` | Rebuilt by `npm run build`. |

**The boards**, one per preset, each keyed by it, in row order:

| Preset | Draws |
|---|---|
| `web` | The page at parity on a populated home: header (version · channel, Read again), jobs, roles, models (local, cloud, other), training (runs, the latest pipeline, the cycle, recent runs, Promote on a passed run), the ledger (Roll back where a version is below the active one), graphs, the 5 newest records and "N more". |
| `web:fresh` | A fresh install: every section's empty state, knowledge and the cycle in the CLI's sentence (until 65a), Read again. |
| `web:stale` | A read that failed after a good one: the CLI's sentence beside the last good read and its age. |
| `web:older` | An older binary (exit 106 or 109): what it lacks, naming the release that brings it. |
| `web:training-live` | A pipeline the page started, replayed from `train-pipeline-run.jsonl`: the stage list moving, the loss chart growing. |
| `web:training-elsewhere` | A run another process started: stages from `train status` polled every 5 s, the chart's place saying live progress needs a newer apogee (until 65c), then, from 65c's hand-made attach, the same chart. |
| `web:ledger` | The ledger timeline: each version, promoted when, its eval, the active one marked, pruned ones dimmed. |
| `web:confirm-promote` | The dialog for Promote: the backend pick (llamacpp and mlx entries), then the exact command. |
| `web:confirm-rollback` | The dialog for Roll back, the exact command, and the toast after (from 65d's document, else the ledger read again). |
| `web:graph` | A graph's report and stats, and the embedded interactive graph in its sandboxed frame. |
| `web:knowledge-search` | Knowledge with search: a question, the records best first, the retriever that ran. |
| `pane:glance` | The pane's new glance: "Apogee: N runs training · backend vN", Open, Copy link, Stop. |
| `pane:glance-starting` | The glance while the server starts, and when it could not (python3 not found, in the CLI's and the mod's words). |
| `pane:classic` | The old detailed pane behind its setting, as today, for v0.2.4 only. |

**The contract page's new gaps** (numbers from the next free one when drawn):

| Gap | Closed by | Until then (drawn) |
|---|---|---|
| An empty knowledge store and cycle answer documents | [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document) | The CLI's sentence as the empty state; the cycle from `train status`'s `cycle` (null). |
| `models status`' roles as data | [65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data) | Each role's `fields` value printed as the CLI says it. |
| Following a run another process started | [65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest) | Stages from `train status` every 5 s while a tab is open; no chart. |
| Promote and rollback's result as a document | [65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json) | The toast from `train versions` read again. |

**Decisions the design makes** (`contractDecisions`): the browser page is the mod's surface, not a window of an app; the page talks only to the mod's server, which drives `apogee` over pipes; the command is always shown before it runs, and the page never builds one; the glance replaces the detailed pane, which stays behind a setting for v0.2.4.

**Reference.**
- In-house precedents: darwin [10a](../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built), a second surface drawn as one future module with its own frame, presets, contract part and gaps; 1q's boards drawn before the screens they specified; the Training place's replayed pipeline and `JobProgress` (1j), which the live chart folds; Models' and Training's asked confirms.
- The mod's items that build these boards: see Links.

**Docs when it ships:** the design's [DEVELOPER.md](../../../assistant/design/DEVELOPER.md) (a section for the mod's module, its presets and fixtures), [CLAUDE.md](../../../assistant/design/CLAUDE.md)'s codebase map, the module card, [MILESTONES.md](../../../assistant/design/MILESTONES.md), and a dated note on [ADR 0001](../../../adrs/design/react-design-prototype.md) §1 (the mod's module, the second Presentation module the Mac app lacks).

## Testing

- **The design's local gate** ([the design's guide](../../../assistant/design/CLAUDE.md) → Checking a change): `npm run check` in `lib/design/prototype/`: the typecheck, the module's view-model tests (the reads' order, the stale read's age, the older-binary words, the poll only while live, the chart's points equal to the stream's `iteration`s, the dialog's command equal to the plan's), the layering check over the new module (no `shell` import, React only in `Views/`), the token scan, every preset walked for 30 ticks with no `undefined` or `NaN`, and the Playwright tests opening the built file from disk.
- **The decode check** reads every new fixture: each `.json` one document, each `.jsonl` line an event.
- **Consistency**: "every preset has a frame"; the contract's gaps test (every gap row names an open gap and every open gap a row).
- **Themes and contrast**: each board at `main.html?gallery&board=<preset>&theme=<dark|light|contrast>`, text at 4.5:1.
- **Secrets read**: no board, fixture or view holds a token value, a cookie or an unelided launch URL.
- **Before and after**: `npm run parity`, as the acceptance criteria say.
- **The built file**: `npm run build`, then the staleness check.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| Where does the mod's design live in the app's modules? | `[default]` | One new Presentation module, `mod`, for both of the mod's surfaces (the browser page and the pane's glance), mirroring the mod as the other places mirror the Mac app; recorded as a dated note on ADR 0001 §1 beside `gallery`'s exception. |
| How is a browser tab framed? | `[default]` | `app` mounts the module's page in place of the shell for a `web…` start, with a drawn tab and address bar, and the glance in a pane frame for a `pane…` start; the boards stay `draws: 'screen'`. A new `draws` kind only if a frame cannot be a screen. |
| One page or several? | `[default]` | One scrolling page with the pane's sections in its order, a key for each section; the richer views (3e) open in place under their section, not as separate pages. |
| How is the embedded graph drawn? | `[default]` | The captured `graph export html -o -` page in an `iframe` with `srcdoc` and `sandbox="allow-scripts"` (no same origin), as mod 3e serves it; inlined by the build, so the built file still opens from disk with no request. |
| What does the live chart plot? | `[default]` | Loss against iteration, one line per stage, from `iteration` events only; `lr` and `throughput` as the latest values beside it. No smoothing, no estimate of time left. |
| Which recordings are captured and which hand-made? | `[default]` | Captured (mock trainer, scratch home): `graph list`, the graph page, a two-version GGUF ledger, `version` on the dev channel. Hand-made in the CLI items' exact specs, named `*-handmade*`: 65a–65d's documents, replaced by captures once each ships. |
| The words, the security of the page and the server's state | `(consumed decision)` | The command table, token and cookie: mod [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone). The words the build uses come from these boards (mod 3b, 3c, 3d, 3e). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question: the mod's pane replaced by a browser UI served by a local Python web server that drives `apogee`, the mod becoming the launcher. The user's calls: the SPEC revised narrowly for the mod's own server ([mod SPEC](../../../assistant/mod/SPEC.md), [CLI SPEC](../../../assistant/cli/SPEC.md), "Revised 2026-12-05"); one server per machine and channel, outliving a Claude Code session, stopping after 30 idle minutes; the old pane kept behind a setting for v0.2.4, the pane defaulting to a glance with Open and Copy link; **design first: the screens drawn in `lib/design` before mod 3b builds them** (call 4). Scope, a default not asked: parity plus watching (promote, rollback, live training); starting runs from the browser later. | the user |
| 2026-12-05 | Placement: design queue, a new v0.2.4 table, track 2 "the browser UI's screens", item 2a, gating mod 3b. | the user |

## Out of scope

- Building the page, the server or the glance (mod 3a–3e).
- Starting a training run from the browser (a later item).
- Any CLI change (65a–65d).
- A Mac app screen for the browser UI.

## Links

- **Blocked by:** — · **Blocks:** [mod 3b](../../mod/v0.2.4/web-ui-at-parity.md), the browser UI at parity, built from these boards.
- **Relates to:**
  - mod [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone): the server, its token and its command table.
  - mod [3c](../../mod/v0.2.4/web-actions-and-live-training.md): the dialog and the live training view.
  - mod [3d](../../mod/v0.2.4/web-launched-from-the-mod.md): the pane's new glance and the old pane's setting.
  - mod [3e](../../mod/v0.2.4/web-richer-views.md): the loss chart, the ledger timeline, the embedded graph and knowledge search.
  - CLI [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document), [65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data), [65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest), [65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json): the gaps the page draws around.
  - darwin [10a](../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built): the precedent for a second surface drawn first.
