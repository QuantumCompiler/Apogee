# MOD-3b · The browser UI at parity

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Claude plugin (mod) |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `lib/src/mod/web/static/` (the page), `web/server/` (its reads' routes as consumed) |
| **Labels** | `web-ui` `parity` `rendering` |
| **Epic** | Track 3 · Apogee in the browser |
| **Blocked by** | — ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) and [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) shipped 2026-12-07) |
| **Blocks** | [3c](web-actions-and-live-training.md), [3e](web-richer-views.md) |
| **Reporter** | The browser-UI spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

The server ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)) serves a placeholder; nothing in a browser shows what the pane shows. This item builds the page at parity with the pane: the header (binary version · channel, Read again), jobs, roles, models, training, the version ledger, graphs and knowledge, each read from the CLI's JSON through the server's command table and drawn as [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) draws them, in plain HTML, CSS and JavaScript with no build step. The pane's rendering (~560 lines of TypeScript) is ported to JavaScript over the same documents.

## Description

### User story

**As** a person using Apogee through Claude,
**I want** a browser tab that shows everything the pane shows (my backends, roles, models, training, versions, graphs and knowledge) and keeps the last good reading when a read fails,
**so that** I can watch Apogee in a full window instead of a narrow pane beside the chat.

### Background

The user's calls (2026-12-05): the browser UI replaces the pane (the pane kept behind a setting for v0.2.4, [3d](web-launched-from-the-mod.md)); design first, so this item waits on [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them); scope parity plus watching, the watching and actions being [3c](web-actions-and-live-training.md)'s, the richer views [3e](web-richer-views.md)'s. This item is the parity half: the same sections, the same reads, the same honesty about failures, in a page.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe, branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, mock trainer and backends):

1. **What already works: every section is a document, ~30 ms a read.** `models status` → `{"fields":[{"field","value"}]}`; `models list`, `train versions`, `graph list`, `knowledge list` → `{"object":"list","data":[…]}`; `train status` → `active_pipeline, cycle, cycle_active, cycle_error, latest_pipeline, pipelines, recent_runs, running, runs, stale_lock, versions`. A ledger entry: `{"active_version", "backend_name", "versions":[{"eval_passed", "eval_score", "gguf_path", "promoted_at", "run_id", "version"}]}`.
2. **The pane contract to match (`lib/src/mod/`).** Sections in `EVERY_DOCUMENT` (`src/business/pane/pane.ts:49`: roles, models, training, ledger, graphs, knowledge); the heading (binary version · channel, Read again, `src/presentation/pane/words.ts:48`); running jobs from `$.state` (`pane.ts:149-153`); local, cloud and other models from `models list`; training (runs, pipeline, cycle, recent runs); the version ledger; graphs; the newest 5 knowledge records and "N more" (`pane.ts:198`). Reads on open, serial (`pane.ts:65-73`); the training view polled every 15 s (`PANE_POLL_MS`, `pane.ts:30`) only while shown (`pane.ts:112-143`; shown = placed and shown, `src/presentation/pane/open.ts:53-58`); all six again after Read again and after a confirmed command ends (`open.ts:65-73`, `src/presentation/commands/confirm.ts:44`). The last good read kept beside a failure with its age (`words.ts:102-116`); an older binary detected by exit 106 or 109 with no document (`src/business/client/client.ts:24-30,68`) and said with its channel's update.
3. **W13 — the rendering must be ported.** `src/presentation/pane/words.ts` (277 lines) and `src/presentation/commands/render.ts` (282 lines), with the tolerant decoders in `src/data/documents/*.ts` (`models.ts`, `training.ts`, `versions.ts`, `graphs.ts`, `knowledge.ts`, `document.ts`). The read documents have no machine schema: `apogee __machine-schema` types the events only, and `event_document.document` is `{"type":"object"}`. So the port reads the same JSON tolerantly, as the decoders do; schemas are later.
4. **W9 (worked around here; fixed by [CLI 65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)).** On a fresh install `knowledge list --output-format json` exits 1 with only stderr `apogee knowledge: no knowledge collection named 'knowledge' -- capture a record first with 'apogee knowledge capture'` (`lib/src/cli/source/presentation/cli/knowledge.cpp:216`); `train cycle status` exits 1 "no cycle history yet" (the page reads `train status`'s `cycle`, `null`, instead).
5. **W10 (worked around here; fixed by [CLI 65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data)).** `models status`'s values are display text: `"clerk   (via models.default)"`, `"(unset -- no models.default configured)"`, `"(unset -- the chat's own backend)"`.

## Acceptance criteria

- [ ] **Given** the server and a fake binary answering each read, **when** the page opens, **then** it shows the header, jobs, roles, models (local, cloud, other), training, ledger, graphs and knowledge (5 newest, "N more"), in the order and words [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) draws.
- [ ] **Given** the page open and visible, **then** the training read repeats every 15 s; **given** the tab hidden (`document.visibilityState`), **then** no read is made until it is visible again.
- [ ] **Given** Read again, **then** every section is read again, one read at a time.
- [ ] **Given** a read that fails after one that succeeded, **then** the last good reading stays with its age and the CLI's words for the failure beside it.
- [ ] **Given** a read that exits 106 or 109 with no document, **then** the section says the binary is too old for it and the install for its channel (never `apogee update`), and the rest of the page works.
- [ ] **Given** a fresh store (`knowledge list` exits 1 with the "no knowledge collection named 'knowledge'" stderr), **then** the Knowledge section says there are no records yet, not a failure; **given** [CLI 65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)'s empty list, **then** the same words.
- [ ] **Given** `models status` as today's display text or as [CLI 65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data)'s structured fields, **then** roles show either way, the structured fields taken when present.
- [ ] **Given** a document with unknown fields or a missing one, **then** unknown fields are ignored and a missing one is said under the section, never guessed.
- [ ] **Given** the page, **then** it loads no resource from outside the server (no CDN, no font service) and runs under 3a's CSP with no inline script or style.

## Constraints

- **The security design is consumed, not re-owned** ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): every read goes through `/api/read/<name>` with the `X-Apogee-Web` header; the page builds no argv and names no command.
- **Tolerant reads** (the CLI's ADR 0006, the mod's client invariant): unknown fields ignored, never fatal; a document read whatever the exit status.
- **No build step, no CDN, strict CSP** (default, 2026-12-05): plain ES modules, CSS and SVG, served from `web/static/`.
- **The design draws it first** (the user's call 4): words, layout and states come from design 2a's screens; a state the design lacks goes back to the design queue, not invented here.

## Technical approach

Paths under `lib/src/mod/web/`.

| File | Change |
|---|---|
| `static/index.html` | The page: the sections' containers, one `<script type="module" src="app.js">`, one stylesheet. |
| `static/app.js` | The page's loop: reads on open (serial), Read again, the 15 s training poll while visible, the last good reading per section. |
| `static/api.js` | `read(name, params)`: `fetch('/api/read/…', {headers: {'X-Apogee-Web': '1'}})` and the answer's envelope; nothing else talks to the server. |
| `static/documents/*.js` | The tolerant decoders, ported from `src/data/documents/` one file each: what a document gives and what it lacked. |
| `static/words/*.js` | The sections' words, ported from `words.ts` and `render.ts`: pure functions, document in, a view model out (no DOM), so node tests them. |
| `static/draw/*.js` | The DOM drawing of each view model, as the design draws it (`textContent` only, never `innerHTML` of a document's text). |
| `static/styles.css` | The design's tokens and layout. |
| `tests/test_static.py` | The server serves the page and its modules with the right types and CSP; each section's read reaches the fake binary with its row's argv. |
| `tests/static/*.test.mjs` | The pure words and decoders under node, over recorded documents. |
| `tests/fixtures/*.json` | The documents, recorded from the branch build in throwaway homes (each file naming the command and the build), plus hand-made failures in the CLI's exact shape. |
| `../package.json` | `test:node`'s glob also takes `web/tests/**/*.test.mjs`. |

**Jobs.** The page shows the server's own jobs (`/api/jobs`) and `train status`'s running runs; the mod's session jobs live in that session's `$.state`, which the server cannot see (see Open questions).

**Reference.** The pane (`lib/src/mod/src/presentation/pane/`, `business/pane/`) is the behavior to match; where the design and the pane differ in words, the design wins and the difference is logged.

**Docs when it ships:** the mod CLAUDE.md's Codebase Map (`web/static/` row), MILESTONES.

## Testing

Hermetic: the server runs against [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)'s fake binary in temp folders; node tests read fixtures only.

- **Decoders and words (node).** Each section over its recorded document, an empty list, an unknown field, a missing field, and the too-old exits (106, 109); the knowledge-store stderr read as "no records yet"; `models status` as display text and as structured fields; the age words of a kept reading.
- **The server's half (Python unittest).** `/`, `app.js` and the modules served with `text/html` / `text/javascript` and 3a's CSP; each section's `/api/read/<name>` reaching the fake with the exact argv; a read the fake fails returning its stderr and exit code.
- **Gate:** `npm run test:node` and `npm run test:python` in `lib/src/mod`; a live look on the dev host against `apogee-dev` (Chrome and Safari), noted in MILESTONES.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What the Jobs section shows, since the server cannot see a session's `$.state` | `[default]` | The server's own jobs and `train status`'s running runs. A session's jobs stay in that session's pane or glance. |
| Poll cadence for the training view | `[default]` | 15 s while visible, the pane's `PANE_POLL_MS`; [3c](web-actions-and-live-training.md) raises it to 5 s for its live view while a run is active. |
| How the page is reached and gated | `(consumed decision)` | [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)'s token, cookie, header and command table. |
| Where the words and layout come from | `(consumed decision)` | [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The browser UI replaces the pane; the pane stays behind a setting for v0.2.4 and goes in a later release. | the user |
| 2026-12-05 | Design first: the screens are drawn in `lib/design` before this item builds them. | the user |
| 2026-12-05 | Scope: parity plus watching; starting training from the browser is later. | default |
| 2026-12-05 | Placement: mod track 3, the v0.2.4 table. | the user |
| 2026-12-05 | Plain HTML, CSS and JavaScript, SVG for charts; no build step, no CDN, strict CSP. | default |
| 2026-12-05 | The rendering is ported to JavaScript over the same JSON; schemas for the read documents are later (W13). | the spike |
| 2026-12-05 | The CLI's gaps (W9, W10) are worked around here and fixed by CLI 65a and 65b, which gate nothing. | the spike |

## Out of scope

- Promote, rollback and live training ([3c](web-actions-and-live-training.md)); charts, the embedded graph, the graph report and knowledge search ([3e](web-richer-views.md)).
- The server, its security and its packaging ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)); the launcher and the pane's glance ([3d](web-launched-from-the-mod.md)).
- Machine schemas for the read documents.

## Links

- **Blocked by:** — ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) and [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) shipped 2026-12-07) · **Blocks:** [3c](web-actions-and-live-training.md) · [3e](web-richer-views.md)
- **Sibling:** [CLI 65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document) · [CLI 65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data)
- **Follows from:** the browser-UI spike (2026-12-05)
