# MOD-3e · The richer views

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Claude plugin (mod) |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `lib/src/mod/web/static/` (charts, the graph and knowledge views), `web/server/` (the embedded graph's route) |
| **Labels** | `web-ui` `charts` `graphs` `knowledge` |
| **Epic** | Track 3 · Apogee in the browser |
| **Blocked by** | — ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) shipped 2026-12-08) |
| **Blocks** | — |
| **Reporter** | The browser-UI spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

A browser has room the pane never had. This item adds what only a full page can show, each over a document the CLI already prints: a loss chart for training, a timeline of each backend's version ledger, the interactive graph the CLI exports and its report and stats, and a knowledge search. No wall stands in the way; these are additions.

## Description

### User story

**As** a person training and querying with Apogee,
**I want** to see a run's loss as a chart, each backend's versions along time, my knowledge graphs drawn and explained, and to search my knowledge records,
**so that** I understand my models and knowledge at a glance instead of reading lists.

### Background

The user's scope call (default, 2026-12-05) is parity plus watching; these views are the watching's richer half, drawn by [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) (training with a live chart, a ledger timeline, graphs with the embedded graph, knowledge with search). Charts are SVG drawn by the page's own JavaScript, no library and no build step (default).

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe, branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, mock trainer and backends):

1. **The loss chart's data.** `train pipeline run --output-format stream-json`'s `iteration` events carry `iteration`, `iterations`, `loss`, `lr`, `throughput` and `stage` (the mock 2-stage × 20-iteration run: 40 of its 65 lines); [3c](../../../assistant/mod/MILESTONES.md#2026-12-08--web-actions-and-live-training-backlog-item-3c-promote-roll-back-and-live-training-in-the-browser) decodes them and keeps the active pipeline's last 5,000 for a tab that joins late. Until [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest)'s `events.jsonl`, a run started elsewhere yields no iteration events (W11), so the chart says so and shows the stages from the poll. *(2026-12-08: 65c shipped and 3c follows a run started elsewhere through `train pipeline attach`, so its iteration events reach the page as `training` frames on `/events`; the poll remains for a binary that refuses attach or a run with no log. The recorded events are `web/tests/fixtures/pipeline-attach.jsonl`.)*
2. **The ledger timeline's data.** `train versions --output-format json`: per backend `active_version`, `backend_name`, and `versions[]` each with `version`, `run_id`, `promoted_at` (ISO 8601 UTC), `eval_passed`, `eval_score`, `gguf_path`.
3. **The embedded graph.** `graph export html --graph <g> -o -` prints a self-contained interactive page: 64,782 bytes, no external URLs, its data in one `<script type="application/json" id="graph-data">` and its code in one inline `<script>`. Inline script is what 3a's page policy (`script-src 'self'`) forbids, so it needs a route and a policy of its own.
4. **The graph report and stats.** `graph report --graph <g> --output-format json` → `object:graph.report` (11,710 bytes on the spike's code graph: `communities`, `decisions`, `graph`, `hubs` with ranked nodes, their degrees and relations); `graph stats <g>` → `object:graph.stats`.
5. **Knowledge search.** The mod's query: `knowledge query --top-k 5 --rerank off --output-format json -- <question>` (`lib/src/mod/src/business/commands/plan.ts:42,50-52`: the top 5, never reranked, since a rerank is a generation call; the question after `--` so a leading dash is never a flag).

## Acceptance criteria

- [ ] **Given** a pipeline the page is watching with iteration events, **then** a loss chart (SVG) draws loss against iteration per stage, growing as events arrive, with the latest value labelled; **given** none to be had, **then** the chart's place says why (a run started elsewhere, before CLI 65c).
- [ ] **Given** the ledger, **then** each backend shows its versions along `promoted_at`, the active one marked, each with its run and eval score; a version missing `promoted_at` is listed, not placed.
- [ ] **Given** a graph picked from `graph list`, **then** the server's `graph-html` row's page is shown in a sandboxed iframe (`sandbox="allow-scripts"`, no `allow-same-origin`) served from `/graph/<name>` with its own policy, and it cannot reach `/api/` (an opaque origin, no cookie).
- [ ] **Given** the same graph, **then** its report (hubs, communities, decisions) and stats are drawn beside it from `graph-report` and `graph-stats`.
- [ ] **Given** a question typed in Knowledge, **then** the `knowledge-query` row runs with it after `--`, and the top 5 records are shown with their scores as the document gives them; an empty question runs nothing.
- [ ] **Given** a read that is too old for the binary (exit 106 or 109, no document) or fails, **then** the view says it as [3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) does and the rest of the page works.

## Constraints

- **The security design is consumed** ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): the reads are the table's `graph-report`, `graph-stats`, `graph-html` and `knowledge-query` rows, their names and the question validated by 3a's patterns. The embedded graph's route is the one place a different policy applies, and only inside a sandbox with an opaque origin.
- **No library, no CDN, no build step** (default): SVG drawn by hand.
- **Tolerant reads**: unknown fields ignored, a missing one said.

## Technical approach

Paths under `lib/src/mod/web/`.

| File | Change |
|---|---|
| `server/http.py` | `GET /graph/<name>`: the `graph-html` row's output served as `text/html` with `Content-Security-Policy: sandbox allow-scripts; default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; connect-src 'none'` (the export has no external URL to allow), behind the cookie; framed only by the page (`frame-ancestors 'self'`). The page's own policy gains `frame-src 'self'`. |
| `static/charts/loss.js`, `static/charts/timeline.js` | The SVG drawings, pure functions from data to an SVG element description (tested under node), with a thin DOM step. |
| `static/views/graph.js` | The graph pick, the iframe, the report and stats. |
| `static/views/knowledge.js` | The search box and its results. |
| `tests/test_graph_route.py` | The route's headers and body, its refusal without a cookie, the sandbox. |
| `tests/static/*.test.mjs` | The charts' geometry and the views' words over fixtures. |
| `tests/fixtures/` | A recorded graph export, report and stats, a query answer, the mock run's events (shared with 3c). |

**Docs when it ships:** the mod CLAUDE.md's Codebase Map, MILESTONES; the mod SPEC's browser-UI surface in the words of what shipped.

## Testing

Hermetic: [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)'s fake binary answers the four rows from recorded fixtures; no real graph store, no real model.

- **Charts (node).** Loss: points per stage, axes from the data's range, an empty and a one-point series; timeline: order by `promoted_at`, the active marker, a missing date.
- **The graph route (Python).** 200 with the fixture's bytes and the sandbox policy; 403 without the cookie; the name validated (a leading dash → 400, the fake never run).
- **Knowledge (Python + node).** The fake's argv log holds the question after `--`; an empty question sends nothing; the results' words.
- **Gate:** `npm run test:python` and `npm run test:node` in `lib/src/mod`; a live look on the dev host against `apogee-dev` (the embedded graph interactive inside its frame, in Chrome and Safari), noted in MILESTONES.

## Open questions

| Question | Status | Answer |
|---|---|---|
| The embedded graph: iframe with its own policy, or redrawn from `graph-report`? | `[default]` | The CLI's own export in a sandboxed iframe: no reimplementation (the mod's client invariant), and the sandbox keeps its inline script away from the API. |
| How many knowledge results | `[default]` | 5, the mod's `KNOWLEDGE_TOP_K` (`plan.ts:42`), never reranked. |
| The reads' rows and their validation | `(consumed decision)` | [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)'s command table. |
| The iteration events and their buffer | `(consumed decision)` | [3c](../../../assistant/mod/MILESTONES.md#2026-12-08--web-actions-and-live-training-backlog-item-3c-promote-roll-back-and-live-training-in-the-browser). |
| The views' words and layout | `(consumed decision)` | [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: parity plus watching; these views are its richer half. | default |
| 2026-12-05 | Placement: mod track 3, the v0.2.4 table. | the user |
| 2026-12-05 | Design first: the views are drawn in `lib/design` before they are built. | the user |
| 2026-12-05 | SVG charts drawn by the page, no library, no build step, no CDN. | default |
| 2026-12-08 | What 3b shipped for this item: the page in `web/static/` (`api.js`, `documents/`, `words/`, `page.js`, `draw/`); the ledger drawn as rows in a card per backend until this item's timeline; graphs as rows with no Open; knowledge's 5 newest and "N more records in knowledge.", design 2a's sentence cut short of its ": search below finds the ones that answer a question.", which this item restores with the search. | 3b, at build |

## Out of scope

- Editing graphs or knowledge, capturing records, or any write from these views.
- Charts for runs that left no iteration events (before CLI 65c, a run started elsewhere).
- Machine schemas for the read documents.

## Links

- **Blocked by:** — ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) shipped 2026-12-08)
- **Relates to:** [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) · [3c](../../../assistant/mod/MILESTONES.md#2026-12-08--web-actions-and-live-training-backlog-item-3c-promote-roll-back-and-live-training-in-the-browser) · [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them) · [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest)
- **Follows from:** the browser-UI spike (2026-12-05)
