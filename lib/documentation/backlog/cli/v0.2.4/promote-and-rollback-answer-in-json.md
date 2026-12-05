# CLI-65d · Promote and rollback answer in JSON

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `train promote` and `train rollback`, with their network-door rows |
| **Labels** | `browser-ui` `training` `json-reads` |
| **Epic** | Track 65 · the browser UI's CLI siblings |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The mod's browser-UI spike (2026-12-05, the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

`apogee train promote` and `apogee train rollback` answer only in text: a line naming the backend and version, path lines, hints, and progress on stderr. A front end that runs one has to re-read `train versions` to learn what happened. This item adds `--output-format json` to both, answering one document: the backend, the version now active, the one before it and the ledger entry as `train versions` prints it. It closes the spike's wall **W12**.

## Description

### User story

**As** a front end that offers Promote and Roll back (the mod's browser UI, then the Mac app),
**I want** each verb to answer what it did as a document,
**so that** the confirmation that follows names the version that is now active without parsing a sentence or reading the ledger again.

### Background

The mod's pane already offers both acts: Promote on a complete recent run (a backend picked from the llamacpp and mlx entries, then `train promote <run> --as <backend>`) and Roll back where a ledger has a version below the active one (`train rollback <backend>`), each confirmed by a dialog that shows the exact command, run as a supervised job, then a toast and a re-read ([the mod's track 3](../../mod/README.md#v024); `lib/src/mod/src/business/commands/plan.ts:101-116`, `src/presentation/pane/confirm.ts:27-48`). The browser UI keeps that shape (mod 3c) and re-reads `train versions` afterwards until this item ships; with it, the result says itself.

Progress stays on stderr, where it is today ("[promote] fusing …"); the document is stdout's, once, at the end. A streamed promote (`stream-json`) is not part of this item.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, a scratch `APOGEE_HOME`, mock trainer and converter, the pipeline run `pipe-20261205-182808`. Sources read at `d73032cc`.

1. **W12 — promote prints text.** The first `train promote pipe-20261205-182808-s1 --as spikemodel` printed on stdout `promoted to new backend spikemodel -> v1`, then `  gguf:   <path>/spikemodel-v1.gguf`, `  config: <path>/config.json`, `  eval:   100% (2/2)`, a blank line and `Chat with it:` / `  apogee chat -m spikemodel`; on stderr eight `[promote]` lines (the fuse, the base, the adapter, the output, the mock fuse, the GGUF conversion). The second promote of the same run printed `updated backend spikemodel -> v2`, the same path lines, and `Roll back if needed:` / `  apogee train rollback spikemodel`. `train versions spikemodel --output-format json` then answered `{"active_version":2,"backend_name":"spikemodel","versions":[{…,"version":1},{…,"version":2}]}`.
2. **W12 — rollback prints text.** `train rollback spikemodel` printed `rolled back spikemodel: v2 -> v1`, the `gguf:` line, and `nothing was deleted; v2 stays on disk`. At the oldest version it exited 1: `v1 is the oldest version of 'spikemodel' -- nothing below it to roll back to`.
3. **Neither verb takes a format.** `promote` is registered with `--as`, `--target`, `-f/--force`, `--quantize`, `--keep-fused`, `--trainer`, `--adapter`, `--suite` and `--judge` (`presentation/cli/train.cpp:2761-2802`), and prints at `:2868-2900`; the adapter path prints in `run_adapter_promote` (`:1415-1424`). `rollback` takes the backend alone (`:2905-2911`) and prints at `:2987-2991`. Neither has `--yes`, `--dry-run` or `--output-format`.
4. **What the verbs know when they finish.** `PromoteOutcome` (`train.cpp:638-663`) holds the version, the target, the weights path, the backend key, whether an entry was updated, what retention pruned, an adapter's base and pin, its size, and the eval it was scored on. Rollback holds `from`, `to` and the ledger entry it repointed to (`:2978-2991`). The ledger entry's JSON is built inline in `ledger_to_json` (`business/training/store.cpp:36-70`).
5. **The doors.** Both are `Job` rows on the network door, "the training precedent: what a served backend runs" (`presentation/cli/remote_parity.cpp:108-109`); the admin plane has no route for either "by the track's constraint -- control is CLI-only" (`presentation/httpserver/mux.cpp:361-363`); `mcp serve` serves reads only; the shell's Train view launches both in their text face (`presentation/cli/tui_training.cpp:156-200`).

## Acceptance criteria

- [ ] **Given** a sandbox home, the mock trainer and a passed run, **when** `apogee train promote <run> --as spikemodel --output-format json` runs on a backend that does not exist, **then** stdout is one line, `{"object":"train.promote","backend":"spikemodel","version":1,"previous":null,"created":true,"target":"gguf","gguf_path":"…","weights":"…","config":"…","entry":{…},"pruned":[]}`, the `[promote]` lines stay on stderr, and the exit is 0.
- [ ] **Given** the same run promoted again, **when** the read runs, **then** `version` is 2, `previous` 1 and `created` false; `entry` equals the `versions` row `train versions spikemodel --output-format json` prints for v2, byte for byte.
- [ ] **Given** an MLX promote and an adapter promote, **when** each runs with `--output-format json`, **then** `target` is `mlx` or `adapter`, `gguf_path` is null, `weights` names what the backend runs, and an adapter's `entry` carries `adapter_path` and `base_sha256` as the ledger does.
- [ ] **Given** a ledger at v2, **when** `apogee train rollback spikemodel --output-format json` runs, **then** it prints `{"object":"train.rollback","backend":"spikemodel","version":1,"previous":2,"target":"gguf","gguf_path":"…","weights":"…","entry":{…},"deleted":false}` and exits 0.
- [ ] **Given** a refusal (the gate failed without `--force`, the oldest version, an unknown backend, a backend of another type), **when** either runs with `--output-format json`, **then** stdout is empty, stderr carries today's words and the exit code is today's.
- [ ] **Given** no `--output-format`, **when** either runs, **then** its output is byte for byte today's.
- [ ] **Given** the network door, **when** a paired device runs either with `--output-format json`, **then** the job's output is the same document.
- [ ] The binary's list of verbs that take `--output-format json` includes both; the full suite is green on all five targets.

## Constraints

- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). A new flag; text unchanged; the ledger file unchanged. `entry` is the ledger row's existing shape, so a reader of `train versions` reads it with the same code.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). One builder for a ledger row, shared by `train versions` and both verbs. The network door runs the command, so its job carries the document with no change to its row's class. The admin plane is named as skipped: training control has no route by the track's constraint, and the SPEC revision of 2026-11-30 put control on the command door only. `mcp serve` is named as skipped: it serves reads. The shell's Train view keeps the text face ([ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md)).
- **One config mutation path** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → One config mutation path). Nothing here changes how either verb writes the config: the JSON is said after the same writes.
- **A printed command runs as printed** (CLAUDE.md). The text face's hints stay `harness::render`'s; the JSON face carries no command at all (a front end builds its own from the fields).
- **A finished run's notes are said on stderr in the house voice** (CLAUDE.md). The warnings and notes promote says today (`warning: …`, `note: … cannot run here yet`) stay on stderr in JSON mode.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The ledger row's JSON is Business's (`training/store`), the documents Presentation's (`cli/train.cpp`).

## Technical approach

Paths under `lib/src/cli/source/`.

| File | Change |
|---|---|
| `business/training/store.h/.cpp` (`:36-70`) | `version_entry_to_json(entry)` extracted from `ledger_to_json`'s loop, unchanged in output; `ledger_to_json` calls it. |
| `presentation/cli/train.cpp` promote (`:2761-2900`) | `add_read_format(promote, …)`. In JSON mode the stdout lines are replaced by one `write_document`: `object` `train.promote`, `backend` (`result.backend_key`), `version`, `previous` (the ledger's active version before the promote, null for a new backend; read before the promote starts), `created` (`!result.updated`), `target` (`gguf`, `mlx`), `gguf_path` (null unless GGUF), `weights` (`result.weights_path`), `config` (the config path), `entry` (the new version's ledger row, read back from the ledger), `pruned` (`result.pruned.removed`). stderr unchanged. |
| `presentation/cli/train.cpp` `run_adapter_promote` (`:1343-1430`) | The same document with `target` `adapter`, `base` (`result.base_path`) and `bytes`; `scored_on` when the gate scored on the serving base. |
| `presentation/cli/train.cpp` rollback (`:2905-2991`) | `add_read_format(rollback, …)`; in JSON mode one document: `object` `train.rollback`, `backend` (the configured key), `version` (`to`), `previous` (`from`), `target`, `gguf_path`, `weights`, `entry` (`version_entry_to_json(*target.entry)`), `deleted: false`. |
| `presentation/cli/remote_parity.cpp` (`:108-109`) | Unchanged rows; their comment notes the JSON face. |
| `presentation/cli/tui_training.cpp` (`:156-200`) | No change: the view launches the text face. |

**Reference.**
- In-house precedents: `add_read_format` and `write_document` (the 27j convention, `presentation/cli/helpers.h:296`, `machine/json_reporter.cpp:667`); objects named `graph.report` and `graph.stats` for a verb's own document; M31, "prose reads gain JSON".
- Siblings: see Links.

**Docs when it ships:**
- [machine-mode.md](../../../reference/cli/machine-mode.md) → Everything else is a CLI command: `train promote` and `train rollback`'s documents.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: a temporary `APOGEE_HOME`, the mock trainer and converter.

- **`tests/business/training/store_test.cpp`** — `ledger_to_json` byte for byte unchanged over the existing fixtures after the extraction.
- **`tests/presentation/cli/train_test.cpp`** — the spike's sequence in JSON: promote (new backend, `previous` null), promote again (`previous` 1), rollback (`version` 1, `previous` 2), rollback at the oldest (stdout empty, exit 1, today's words); an MLX and an adapter promote; `entry` equal to `train versions`' row each time; text mode byte for byte unchanged (goldens of the spike's outputs, paths normalised).
- **`remote_parity_test`** — unchanged rows still classified.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| What is in the document? | `[default]` | The spike's four (`backend`, `version`, `previous`, `gguf_path`) plus `object`, `target`, `weights` (what the backend runs, whatever the target), `entry` (the ledger row as `train versions` prints it), and for promote `created`, `config` and `pruned`; rollback's `deleted: false` states what its text says ("nothing was deleted"). |
| `json` only, or `stream-json` too? | `[default]` | `json` only. Progress stays on stderr, which the mod's supervised job already shows; a streamed promote with `notice` events is a later item if a screen needs per-step progress. |
| `--yes` or `--dry-run`? | `[default]` | Neither. The confirmation is the front end's (the mod's dialog shows the exact command); a dry run is a later item. |
| Does the admin plane get a promote or rollback route? | `[default]` | No: training control is CLI-only over HTTP by the track's constraint, and runs from a paired device through the command door. |
| How does the browser UI use it, and until then? | `(consumed decision)` | Mod [3c](../../mod/v0.2.4/web-actions-and-live-training.md): it re-reads `train versions` after either act until this ships, then reads the document. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question and the user's calls (the mod's browser UI, its own `127.0.0.1` server driving `apogee` over pipes; [CLI SPEC](../../../assistant/cli/SPEC.md) → Principles, "Revised 2026-12-05"), as in [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document)'s Decision log. Scope (a default): parity plus watching, with promote and rollback; starting runs from the browser is later. | the user |
| 2026-12-05 | Placement: CLI 65d, v0.2.4, track 65, a sibling of mod 3c that gates nothing; the UI re-reads `train versions` until it ships. | the user |

## Out of scope

- `stream-json` for promote, `--yes`, `--dry-run`.
- An admin route or an MCP tool for either verb.
- `train eval`'s or `train run`'s documents.
- The browser UI's dialogs (mod 3c; design 2a).

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** mod [3c](../../mod/v0.2.4/web-actions-and-live-training.md), actions and live training, which runs both verbs behind its confirmation dialog.
- **Relates to:**
  - [65a](../../../assistant/cli/MILESTONES.md#2026-12-05--empty-stores-are-documents-backlog-item-65a-an-empty-store-is-a-document), [65b](../../../assistant/cli/MILESTONES.md#2026-12-05--models-status-roles-as-data-backlog-item-65b-models-status-states-its-roles-as-data), [65c](../../../assistant/cli/MILESTONES.md#2026-12-05--pipeline-events-file-backlog-item-65c-a-pipeline-writes-its-events-beside-its-manifest): the track's other CLI siblings.
  - design [2a](../../design/v0.2.4/browser-ui-screens.md): the confirmation dialog and the ledger timeline.
