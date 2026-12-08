# MOD-3c · Actions and live training

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Claude plugin (mod) |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `lib/src/mod/web/static/` (the dialogs, the live view), `web/server/` (the training watch and its events) |
| **Labels** | `web-ui` `actions` `live-training` `sse` |
| **Epic** | Track 3 · Apogee in the browser |
| **Blocked by** | — ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) shipped 2026-12-08) |
| **Blocks** | — |
| **Reporter** | The browser-UI spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

The page at parity ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane)) shows training and the ledger but cannot act or watch. This item adds the pane's two actions, Promote and Roll back, each confirmed in a dialog showing the exact command the server will run, and a live training view: pushed over Server-Sent Events while a tab is connected, from the run's events where they can be had and from a 5 s poll of `train status` where they cannot. After an action the page re-reads the ledger, since promote and rollback answer in text today.

## Description

### User story

**As** a person training models with Apogee,
**I want** to promote a finished run or roll a backend back from the browser, seeing the exact command before it runs, and to watch a training run's stages and loss as they happen,
**so that** I can steer and watch training from one window without a terminal.

### Background

The user's scope call (default, 2026-12-05): parity plus watching (promote, rollback, live training views); starting training runs from the browser is a later item. So in v0.2.4 the server starts no training run: every run it watches was started elsewhere (the CLI, the TUI, the app), and the live view reads what such a run leaves behind. The stream-json events a run prints (below) are the shape for all of it: [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest) writes the same events to `training/pipelines/<id>/events.jsonl`, so one decoder serves the file now and a server-held stream later.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe, branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, mock trainer and backends):

1. **What already works: live training as typed events.** `train pipeline run|resume --output-format stream-json` (also `train cycle run`, `models pull`, `datasets pull`) emits one JSON object a line: `job` (`protocol_version`, `schema`, `verb`), `notice` (`text`), `stage` (`count`, `index`, `label`, `pipeline_run_id`, `run_id`, `state`: pending → training → evaluating → fusing → passed, `cumulative_score`), `iteration` (`iteration`, `iterations`, `loss`, `lr`, `throughput`, `stage`), and `document` last (the same as `train pipeline status <id>`). A mock 2-stage × 20-iteration run: 65 lines (1 job, 13 notice, 9 stage, 40 iteration, 1 document) in 16 ms, exit 0. Exit codes: 0 complete, 2 aborted or failed, 130 cancelled, 1 refused. A stage needs an eval suite ("a stage needs an eval_suite -- the cumulative gate is the pipeline's contract").
2. **W11 — only the starting process sees live progress.** The pipeline's folder holds only `manifest.json`, rewritten at stage transitions; run manifests are written at start and end only (`lib/src/cli/source/business/training/pipeline.cpp` ~L166-207); there is no events file. Until [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest) ships, a run started elsewhere is seen only by polling `train status` and `train pipeline status <id>`.
3. **W12 — promote and rollback answer in text, progress on stderr.** Promote: `promoted to new backend spikemodel -> v1` or `updated backend spikemodel -> v2`, then `gguf:`, `config:` and `eval:` lines (`eval:   100% (2/2)`) and a "Chat with it" hint. Rollback: `rolled back spikemodel: v2 -> v1` and `nothing was deleted; v2 stays on disk`; at the oldest version, exit 1 `v1 is the oldest version of 'spikemodel' -- nothing below it to roll back to`. No `--yes`, no `--dry-run`, no `--output-format`. Until [CLI 65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json) ships, the outcome is read back from `train versions`.
4. **W8 (the dialogs) — the pane's actions and their one gate.** Promote is offered on a complete recent run, into a backend picked from the configured `llamacpp` and `mlx` entries of `models list` (`lib/src/mod/src/business/pane/pane.ts:167,173-180`) → `train promote <run> --as <backend>` (`src/business/commands/plan.ts:101-107`); Roll back where a ledger lists a version below its active one (`pane.ts:187-191`) → `train rollback <backend>` (`plan.ts:110-116`). Both are confirmed by `$.ui.ask` showing the exact command (`src/presentation/commands/confirm.ts:27-48`), run as supervised jobs with no time limit (`src/business/commands/actions.ts:29`, `src/infrastructure/runner/runner.ts:39-56`), then a 10 s toast and the documents read back.
5. **A ledger entry** (`train versions --output-format json`): `{"active_version":2,"backend_name":"spikemodel","versions":[{"eval_passed":true,"eval_score":1.0,"gguf_path":…,"promoted_at":"2026-12-05T18:28:18Z","run_id":"pipe-20261205-182808-s1","version":1},…]}`.

## Acceptance criteria

- [ ] **Given** a complete recent run and configured `llamacpp`/`mlx` backends, **when** Promote is pressed and a backend picked, **then** a dialog shows the server's exact command (`<binary path> train promote <run> --as <backend>`), and only Run it runs it; Cancel, Escape or closing the tab runs nothing.
- [ ] **Given** a ledger with a version below its active one, **then** Roll back is offered, and confirmed the same way; **given** none below, **then** it is not offered.
- [ ] **Given** a confirmed action, **when** it ends, **then** the page says how (the exit status, and the CLI's stdout or stderr as written), and reads the ledger, models and training again; the new active version is the re-read ledger's, never parsed from the text.
- [ ] **Given** an action running, **then** both buttons say one is running and a second press is refused with which one.
- [ ] **Given** a pipeline running (started elsewhere) and a tab connected, **then** the live view shows its stages, each one's state, and the current iteration, loss, learning rate and throughput where they can be had, updated within 5 s by poll or at once from `events.jsonl`.
- [ ] **Given** `training/pipelines/<id>/events.jsonl` present ([CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest)), **then** the server tails it and publishes each event on `/events` as it is written; **given** it absent, **then** it polls `train status` (and `train pipeline status <id>` for the active pipeline) every 5 s while a tab is connected, and not at all when none is.
- [ ] **Given** a run ending (a `document` event, or the poll seeing it leave `running`), **then** the view shows its outcome by exit meaning (complete, aborted or failed, cancelled) and the training and ledger sections read again.
- [ ] **Given** a tab opened mid-run, **then** it receives the events buffered so far for the active pipeline before the live ones.

## Constraints

- **The security design is consumed** ([3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)): `promote` and `rollback` are the command table's action rows; the page asks `POST /api/plan/<action>` for the command, shows the server's answer verbatim, and runs it with `POST /api/run/<plan id>`. It never builds a command, and never passes `--yes` (the CLI has none).
- **A command that changes the store runs only on the person's yes, the exact command shown** (mod CLAUDE.md → Code Style, since 1b).
- **A command that changes the store is read back by every surface showing it** (since 1c): the page re-reads; a session's pane and status line are re-read by the mod only when that session ran it.
- **No training is started from the browser** (scope, 2026-12-05).

## Technical approach

Paths under `lib/src/mod/web/`.

| File | Change |
|---|---|
| `server/training.py` | The training watch, running only while `tabs > 0`: finds the active pipeline from `train status`, tails `<APOGEE root>/training/pipelines/<id>/events.jsonl` when it exists (its path from the pipeline's status document, never guessed), otherwise polls every 5 s; publishes `training` events on `/events`; keeps the active pipeline's events (a ring of the last 5,000) for a tab that joins late. |
| `server/stream.py` | The one decoder of stream-json lines (`job`, `notice`, `stage`, `iteration`, `document`), tolerant of unknown types and fields; used for `events.jsonl` now and for a server-held run later. |
| `static/actions.js` | Promote (the backend pick from `models list`'s configured `llamacpp`/`mlx` entries) and Roll back (where a version below active exists): plan, dialog, run, outcome, read back. |
| `static/dialog.js` | The confirmation dialog as design 2a draws it: what the command does, then the command itself in monospace, Run it and Cancel; focus on Cancel. |
| `static/live.js`, `static/words/live.js` | The live view: stages and their states, the iteration line; pure words tested under node. |
| `tests/test_training.py`, `tests/test_stream.py` | Below. |
| `tests/static/actions.test.mjs`, `tests/static/live.test.mjs` | Below. |

**The action outcome, until CLI 65d.** The run's exit status decides: 0 → "done", the ledger re-read and the new active version said from it; non-zero → the CLI's stderr (or stdout) said as written, e.g. the oldest-version refusal. When [CLI 65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json) has shipped before this item is built, the action rows take `--output-format json` and the page reads `{backend, version, previous, gguf_path}` (see Open questions).

**Docs when it ships:** the mod CLAUDE.md's Codebase Map, MILESTONES; the mod SPEC's core surfaces if the words change.

## Testing

Hermetic: [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone)'s fake binary, temp folders, no real training; the fake writes `events.jsonl` lines on the test's clock.

- **The stream decoder (Python).** The recorded 65-line mock run (stored as a fixture) decoded in order; unknown event types and fields passed over; a truncated last line held until its newline.
- **The watch (Python).** With `events.jsonl`: lines appended by the test reach an `/events` client in order; a late client receives the buffer first. Without it: polls every 5 s (the clock shortened) while a client is connected and none when it disconnects; a run leaving `running` publishes its end and a re-read.
- **Actions (Python + node).** Plan → dialog command equals the server's string; run → the fake's argv log holds exactly `train promote <run> --as <backend>` once; exit 0 → ledger, models and training re-read (the fake's log shows them); exit 1 with the oldest-version stderr → said verbatim; a second action while one runs → refused.
- **The words (node).** The live view over the fixture's events (each stage state, the iteration line); the backend pick (only configured `llamacpp`/`mlx`); Roll back offered only below active.
- **Gate:** `npm run test:python` and `npm run test:node` in `lib/src/mod`; a live look on the dev host against `apogee-dev` with a mock pipeline run, noted in MILESTONES.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Do the action rows use `--output-format json` once CLI 65d ships? | `[default]` | Yes, when 65d has shipped before this item is built: the rows take the flag and a `*_SINCE` release constant (the 2b precedent, `GRAPH_AND_KNOWLEDGE_READS_SINCE`, `plan.ts:39`) says which binaries get it; an older one runs the text form and the ledger is re-read. If 65d ships later, its own follow-on switches the rows. |
| Is a live view built for runs the server itself starts? | `[default]` | Only the shared decoder (`stream.py`): starting runs is a later item, and `events.jsonl` mirrors the stream, so that item adds a source, not a second parser. |
| Can the person cancel an action from the page? | `[default]` | No, as in the pane: promote and rollback are short and the CLI offers no safe stop mid-write. |
| The gates, the plan ids and the command table | `(consumed decision)` | [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone). |
| The dialog's and live view's words and layout | `(consumed decision)` | [design 2a](../../../assistant/design/MILESTONES.md#2026-12-07--browser-ui-screens-backlog-item-2a-the-browser-uis-screens-drawn-before-the-mod-builds-them). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: parity plus watching (promote, rollback, live training views); starting training runs from the browser is a later item. | default |
| 2026-12-05 | Placement: mod track 3, the v0.2.4 table. | the user |
| 2026-12-05 | SSE for live updates. | default |
| 2026-12-05 | A browser click gets its own gate: the shown-command dialog over 3a's planned, single-use actions. | the spike |
| 2026-12-05 | Runs started elsewhere are watched by a 5 s `train status` poll while a tab is connected, and from `events.jsonl` once CLI 65c writes it; the outcome of promote and rollback is read back from the ledger until CLI 65d. Neither CLI item gates this one. | the spike |
| 2026-12-08 | What 3b shipped for this item: the page in `web/static/` (`api.js` the one door, `documents/` the decoders, `words/` the pure words, `page.js` the loop with its 15 s poll, `draw/` the DOM); the Training and Version ledger sections without Promote or Roll back; the Jobs section showing the server's running actions as "Promoting" / "Rolling back" and `train status`'s running runs; and design 2a's "Nothing running." cut short of its ": Promote and Roll back run here once you confirm them.", which this item restores. | 3b, at build |

## Out of scope

- Starting, resuming or cancelling training runs from the browser (a later item).
- The loss chart and the ledger timeline ([3e](web-richer-views.md)); this item shows the numbers.
- The CLI's events file and JSON answers ([CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest), [CLI 65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json)).

## Links

- **Blocked by:** — ([3b](../../../assistant/mod/MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane) shipped 2026-12-08)
- **Sibling:** [CLI 65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest) · [CLI 65d](../../../assistant/cli/MILESTONES.md#2026-12-05--promote-and-rollback-answer-in-json-backlog-item-65d-promote-and-rollback-answer-in-json)
- **Relates to:** [3a](../../../assistant/mod/MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone) · [3e](web-richer-views.md)
- **Follows from:** the browser-UI spike (2026-12-05)
