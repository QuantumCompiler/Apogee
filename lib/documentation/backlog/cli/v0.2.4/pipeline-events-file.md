# CLI-65c · A pipeline writes its events beside its manifest

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `train pipeline run`, `train pipeline resume`, `train cycle run` and `train regime run`'s event log, and a new `train pipeline attach`, with their network-door and admin-plane places |
| **Labels** | `browser-ui` `training` `machine-mode` `event-log` |
| **Epic** | Track 65 · the browser UI's CLI siblings |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The mod's browser-UI spike (2026-12-05, the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Only the process that started a training pipeline sees its live progress: the stages and the trainer's iterations go to that process's stdout (or its terminal) and nowhere else, and the pipeline's directory holds only a manifest rewritten at stage transitions. This item keeps every pipeline's machine-mode stream in `training/pipelines/<id>/events.jsonl`, line for line, however the run was started, and adds `apogee train pipeline attach` to follow it from a cursor, as a task's log and `task attach` do (59e). It closes the spike's wall **W11** for runs the browser UI did not start.

## Description

### User story

**As** a person watching training from a second place (the mod's browser UI, the Mac app, another terminal),
**I want** to follow a pipeline someone else started, stage by stage and iteration by iteration, from where I join,
**so that** a run started at a terminal, by a scheduled cycle pass or through the network door shows its loss and its stages live, not only at each stage's end.

### Background

The mod's browser UI shows live training ([the mod's track 3](../../mod/README.md#v024), mod 3c). For a run the UI starts itself, its server holds the run's `--output-format stream-json` and needs nothing new. For any other run (a terminal's `train pipeline run`, a cycle pass launchd started, a run the Mac app started), the only shared record is the manifest, so the UI polls `train status` every 5 seconds while a tab is open and sees a stage change at most, never an iteration. The user's scope call (2026-12-05, a default): the browser watches training; starting runs from it is a later item.

59e solved the same problem for tasks: every task run writes its stream to `tasks/<id>/events.jsonl` beside its ledger, whatever its output format, and `task attach` replays it from a cursor and follows it while the task runs ([machine-mode.md](../../../reference/cli/machine-mode.md) → A task's event log and `task attach`). This item gives pipelines the same: one writer (the pipeline lock's holder), one file, one reader verb. The mod's server reads it through the verb, as every front end reads Apogee: over pipes, never by opening a file under the home.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, a scratch `APOGEE_HOME`, mock trainer, a 2-stage × 20-iteration spec (each stage with an `eval_suite`: "a stage needs an eval_suite -- the cumulative gate is the pipeline's contract"). Sources read at `d73032cc`.

1. **What the starting process sees.** `train pipeline run --output-format stream-json` emitted 65 lines in 16 ms, exit 0: `job`, `notice` (the `[pipeline]` header and each `[train]`, `[eval]`, `[gate]` line), `stage` (pending → training → evaluating → fusing → passed, with `pipeline_run_id`, `run_id`, `cumulative_score`), `iteration` (`iteration`, `iterations`, `loss`, `lr`, `throughput`, `stage`), and `document` last (what `train pipeline status <id>` prints). Exit codes as documented: 0 complete, 2 aborted or failed, 130 cancelled, 1 refused.
2. **W11 — what anyone else sees.** After the run, `training/pipelines/pipe-20261205-182808/` held only `manifest.json`. The manifest is rewritten at each stage transition through `save()` (`business/training/pipeline.cpp:318-324`, called at `:86`, `:130`, `:217` and after each gate); each stage's run manifest is written when the stage starts and when it ends (`:166`, `:193`, `:199`, `:207`, `:250`). The trainer's ticks go only to `request_.on_progress` (`:175-183`), which reaches the stream or the console of the process that started the run. Nothing is written per iteration.
3. **Where the stream is made.** `train pipeline run|resume` builds a `PipelineRelay` over the job's `JsonReporter` only when a stream is open, else a `PipelineConsole` for the terminal (`presentation/cli/train.cpp:3186-3203`); `train cycle run` does the same (`:3917-3940`); `train regime run` uses the console alone (`:3730-3736`), though its pipeline (`<regime id>-pipe`, `business/training/regime.h:31`) is a pipeline like any other. `PipelineRelay` (`presentation/cli/train_stream.h:24-41`, `train_stream.cpp:10-48`) turns each manifest write into `stage` events and each tick into an `iteration`.
4. **The precedent, built.** A task's log: `tasks::EventLogWriter` and `read_after` (`business/tasks/event_log.h:12-90`): one writer under the task lock, a whole line per write, a torn last line cut off by the next writer and never served, a line's `seq` its place in the file. `task run` tees its stream into it through `LogTeeBuf` (`presentation/cli/task_cmd.cpp:114-157`), in text mode too (`:1202-1220`). `task attach` replays and follows it (`task_cmd.cpp:1800` on); the network door classifies it as its own `Session` door, `net_attach` (`presentation/cli/remote_parity.cpp:89-91`).
5. **One writer exists already.** A pipeline run holds its pipeline's lock (`take_pipeline_lock`, `pipeline.cpp:55-66`, taken at `:622`); `pipeline_holder` reports a live holder (`business/training/pipeline.h:237`).
6. **The doors today.** `train pipeline run|resume` and `train cycle run` are streamed `Job` rows on the network door, `train regime run` a plain `Job` (`remote_parity.cpp:110-113`); the admin plane's training slice is reads only, with "no route by the track's constraint" for control (`presentation/httpserver/mux.cpp:361-383`); `mcp serve` serves `train_status` and `train_versions`, one-shot documents (`presentation/cli/mcp_serve.h:87-88`); the shell runs a pipeline as its child in its text face (`presentation/cli/tui_parity.cpp:43-50`).

## Acceptance criteria

- [ ] **Given** a sandbox home and the mock trainer, **when** `train pipeline run --output-format stream-json` runs the spike's 2-stage spec, **then** `training/pipelines/<id>/events.jsonl` holds exactly the lines stdout carried, byte for byte and in order, and stdout is unchanged.
- [ ] **Given** the same spec, **when** `train pipeline run` runs in text (no `--output-format`), **then** the log holds the same sequence of events the stream-json run would have printed (the same types, stages and iterations; ids and times aside), and the terminal's output is unchanged.
- [ ] **Given** an aborted pipeline, **when** `train pipeline resume <id>` runs, **then** its lines are appended after the first run's, so one `seq` runs across both runs.
- [ ] **Given** `train cycle run` and `train regime run`, **when** each runs, **then** the pipeline each runs writes its own log the same way (a cycle pass's `pass` events included where its stream carries them).
- [ ] **Given** a finished pipeline, **when** `apogee train pipeline attach <id> --output-format stream-json` runs, **then** it writes `pipeline_attached` first, then every logged line with `"seq":N` added last, then exits 0; `--after N` replays only the lines after N; a cursor past the end is refused (exit 1) naming the last `seq`.
- [ ] **Given** a pipeline running in another process, **when** `attach` runs, **then** it replays the log, then follows each new line as it is written, and ends once the run no longer holds the lock and its last line was sent; a line torn by a `kill -9` is never sent.
- [ ] **Given** a pipeline run before this item (no log), **when** `attach` runs, **then** `pipeline_attached` says `"logged":false` and carries `train pipeline status <id>`'s document, and nothing is replayed.
- [ ] **Given** a loopback `serve`, **when** `GET /v1/admin/training/pipelines/{id}/events?after=N` is called, **then** it answers the complete lines after N as `application/x-ndjson` with `seq` added, the same bytes `attach` replays, and `404` for an unknown id.
- [ ] **Given** the network door, **when** a paired device runs `train pipeline attach <id> --output-format stream-json`, **then** it runs as a streamed job, classified in `remote_parity.cpp`.
- [ ] **Given** a log that cannot be opened (a read-only directory), **when** a run starts, **then** the run goes on without it and says so once on stderr in the house voice.
- [ ] `apogee __machine-schema` declares `pipeline_attached`; `cli.machine_schema_conformance` and the full suite are green on all five targets.

## Constraints

- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The machine protocol grows additively: one new event type, `pipeline_attached`, declared apart in the schema and announced in no session's `capabilities`, as `task_attached` is; the log's lines are the existing events, unchanged; stdout and the terminal's output are unchanged. A pipeline directory written before this item reads as `"logged":false`.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). Every door that starts a pipeline writes the log, because the writer sits where every pipeline's request is built (the three callers in `train.cpp`), so a pipeline the network door's job, the shell or launchd starts is logged like a terminal's. `attach` is classified on every door: the network door's table (a streamed `Job`), the shell's `train` row (the exec line), the admin plane (a replay-only read), and `mcp serve` named as skipped (its reads are one-shot documents; `train_status` stays its view of training).
- **One writer, no lock of its own.** Only the process holding the pipeline lock writes the log, as only the task lock's holder writes a task's.
- **Never listens** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Interactive turns never open a listening socket). `attach` reads a file and polls the lock; it opens no socket.
- **Text is UTF-8 where it enters** (CLAUDE.md). The log carries what `JsonReporter` wrote, already mended; `attach` adds `seq` to a line's own bytes and re-serialises nothing.
- **A store is named, never pathed** (CLAUDE.md). `attach`'s id and the route's `{id}` are pipeline ids, checked as `train pipeline status` checks them, before any path is joined.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The writer is Business's (`tasks/event_log`, generalised to a directory, or lifted beside it if the module map prefers training not to reach `tasks`); the tee and the reporter are Presentation's, as 59e placed them. No new link unless the move needs one, said in the build.

## Technical approach

Paths under `lib/src/cli/source/`.

| File | Change |
|---|---|
| `business/tasks/event_log.h/.cpp` | `EventLogWriter::open` and `read_after` gain an overload taking the log's directory (the task's callers keep `(root, id)`), so a pipeline's log is `training/pipelines/<id>/events.jsonl` with the same torn-line and `seq` rules. If a training module should not depend on `tasks`, the file moves to a shared Business module and `tasks` keeps its names as aliases. |
| `presentation/cli/task_cmd.cpp` `LogTeeBuf` (`:114-157`) | Moves to a shared Presentation file (`presentation/cli/event_log_tee.h/.cpp`) so `train` and `task` use one tee. |
| `presentation/cli/job_stream.h/.cpp` | `JobStream::log_to(EventLogWriter&)`: every byte the job's stream writes is also teed, whole lines, into the log, so the log equals the stream byte for byte, the `job` line and the closing `document` and `error` included. |
| `presentation/cli/train.cpp` `pipeline run|resume` (`:3186-3203`) | Opens the pipeline's log once the id is reserved and the lock taken. With a stream open, `job->log_to(log)`. Without one, a log-only `JsonReporter` over the tee (forward nothing) writes a `job` line, and a second `PipelineRelay` feeds it beside the console (the two progress callbacks chained), the header notices and the closing document and error written as the stream would write them. |
| `presentation/cli/train.cpp` `cycle run` (`:3917-3940`), `regime run` (`:3730-3736`) | The same, through one helper (`PipelineEventLog`) the three callers share; a regime's pipeline gains an `on_manifest` (`business/training/regime.h:93-94` and `regime.cpp:180` pass it on) so its stages are logged too. |
| `presentation/cli/train.cpp` `pipeline attach` (new leaf) | `train pipeline attach [<id>] [--after N] [--output-format stream-json]`: the default id is the running pipeline, else the newest; `pipeline_attached` (`pipeline_id`, `after`, `status`, `live`, `logged`, `last_seq`, `pipeline`: `train pipeline status <id>`'s document), then the lines after `N` with `seq` added last, then, while `pipeline_holder` reports a live holder, each new line as written (`follow_log`), ending when the run no longer holds the lock and its last line is sent. Text face: the replay rendered as the console renders a run. |
| `presentation/machine/json_reporter.h/.cpp`, the schema (`__machine-schema`) | `pipeline_attached` declared apart, as `task_attached` is. |
| `presentation/httpserver/admin_training.h/.cpp`, `mux.cpp` (`:361-383`) | `GET /v1/admin/training/pipelines/{id}/events?after=N`: the replay alone (no follow), the same bytes `attach` replays after its first line; a read, so it fits the training slice's "reads only". |
| `presentation/cli/remote_parity.cpp` (`:110-113`) | `RemoteRow{"train pipeline attach", Job, "follows a pipeline's log", true}`. |
| `presentation/cli/tui_parity.cpp` (`:43-50`) | The `train` row's text names `attach` among the exec line's verbs. |
| `presentation/cli/mcp_serve.cpp` | No change; skipped, as the Constraints say. |

**Reference.**
- In-house precedents: 59e's task log and `task attach` (Evidence 4), whose rules this item copies word for word; 55h's `PipelineRelay`, "never narrated a second time"; 52b's `JobStream`.
- Siblings: see Links.

**Docs when it ships:**
- [machine-mode.md](../../../reference/cli/machine-mode.md) → A training run: a pipeline's event log and `train pipeline attach`, with `pipeline_attached`'s table row.
- [http-api.md](../../../reference/cli/http-api.md): the events route.
- The CLI's [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) file rows; [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: a temporary `APOGEE_HOME`, the mock trainer, handlers through `Mux::dispatch` with no port.

- **`tests/business/tasks/event_log_test.cpp`** — the directory overload: `seq` across two opens, a torn last line cut and never read.
- **`tests/presentation/cli/train_test.cpp`** — the spike's 2-stage spec under `stream-json`: the log equals stdout byte for byte; in text: the same event sequence (types, stages, iteration counts) with ids and times normalised; a resume appending; a cycle pass and a regime each logging their pipeline; an unopenable log said once and the run unaffected.
- **`tests/presentation/cli/train_attach_test.cpp`** (new) — replay with and without `--after`, a cursor past the end refused naming the last `seq`, `"logged":false` for a pre-existing directory, and a follow over a log a second thread appends to while a lock is held, ending when the lock is let go.
- **`tests/presentation/httpserver/admin_training_test.cpp`** — the events route's bytes equal `attach`'s replay; `404` for an unknown id; a non-plain id refused.
- **`remote_parity_test`, `tui_parity_test`** — the new leaf classified.
- **`cli.machine_schema_conformance`** — `pipeline_attached` validates against the schema.
- **On the real binary** — `cli.training_lifecycle` (or the training e2e script): a mock pipeline started in text in the background, `train pipeline attach --output-format stream-json` from a second process sees `iteration` lines before the run ends and ends on the `document`.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| A file alone, or a file and a verb? | `[default]` | Both. Every front end is a client of the binary ([the router](../../../CLAUDE.md): "no client … reimplements a capability it owns"), so the mod's server reads the log through `train pipeline attach`, never by opening `events.jsonl`; the file is the verb's storage, as `tasks/<id>/events.jsonl` is `task attach`'s. |
| Is the log byte for byte the stream in text mode too? | `[default]` | In stream-json mode, yes, by the tee. In text mode the log is the stream that run would have printed, written by a log-only reporter, as 59e's text-mode task log is. The test compares event sequences, since ids and times differ between two runs. |
| Which runs write a log? | `[default]` | Every pipeline: `train pipeline run` and `resume`, the pipeline a `train cycle run` pass runs, and the pipeline a `train regime run` runs. A single `train run` (no pipeline) writes none in this item. |
| How does `attach` follow a live run? | `[default]` | Through 59e's own loop, `tasks::follow_log` (`business/tasks/event_log.cpp:140-170`: asks whether the run is live before each read, so a run that just ended has left every line on disk), with `running` answered by `pipeline_holder` and `task attach`'s 100 ms poll (`presentation/cli/task_cmd.cpp:2026-2036`); it ends once the holder is gone and the last complete line is sent. `follow_log`'s `is_task_finished` stop becomes a caller's predicate (a pipeline ends on its `document`, or its `error`). No socket, no notification service. |
| What does the admin plane serve? | `[default]` | A replay-only read of the log, `GET /v1/admin/training/pipelines/{id}/events?after=N`; a live follow over HTTP is the network door's (`attach` as a streamed job), as task events follow over `net_attach`. |
| Is the log ever pruned? | `[default]` | It lives and dies with its pipeline directory; a pipeline's deletion removes it. A mock 2-stage × 20 run is 65 lines; a real run reports as often as its trainer does, never more (machine-mode.md's `iteration` row). |
| How does the browser UI use it, and what does it do until then? | `(consumed decision)` | Mod [3c](../../mod/v0.2.4/web-actions-and-live-training.md): it holds the stream for runs it starts, and for others polls `train status` every 5 s while a tab is connected until this ships, then follows `attach`. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question and the user's calls (the mod's browser UI, its own `127.0.0.1` server driving `apogee` over pipes; [CLI SPEC](../../../assistant/cli/SPEC.md) → Principles, "Revised 2026-12-05"), as in [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)'s Decision log. Scope (a default the user did not veto): the browser watches training, promotes and rolls back; starting runs from it is a later item. | the user |
| 2026-12-05 | Placement: CLI 65c, v0.2.4, track 65, a sibling of mod 3c that gates nothing; the UI polls `train status` until it ships. | the user |
| 2026-12-05 | Shaped on 59e's task log rather than a new mechanism: one writer under the existing lock, `seq` as the line's place, a reader verb that replays then follows. | the spike |

## Out of scope

- Starting, resuming or stopping a pipeline from the browser (a later item).
- A log for a single `train run`, `train eval` or `train promote`.
- A live follow over HTTP.
- An `mcp serve` read of a pipeline's events.
- The browser UI's live chart (mod 3c, 3e; design 2a).

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** mod [3c](../../mod/v0.2.4/web-actions-and-live-training.md), actions and live training, which follows runs it did not start through this item.
- **Relates to:**
  - [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document), [65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data), [65d](promote-and-rollback-answer-in-json.md): the track's other CLI siblings.
  - mod [3e](../../mod/v0.2.4/web-richer-views.md): the loss chart drawn from `iteration` events.
  - design [2a](../../design/v0.2.4/browser-ui-screens.md): the training page with its live chart.
  - [59e's record](../../../assistant/cli/MILESTONES.md): the task log and `task attach` this item copies.
