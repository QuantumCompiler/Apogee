# CLI-65a · An empty store is a document

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | `knowledge list` and `train cycle status`, with their admin-plane twins, `mcp serve`'s `knowledge_list` read and the shell's Knowledge view |
| **Labels** | `browser-ui` `json-reads` `fresh-install` |
| **Epic** | Track 65 · the browser UI's CLI siblings |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The mod's browser-UI spike (2026-12-05, the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

On a fresh install, `apogee knowledge list --output-format json` exits 1 with only a sentence on stderr, and so does `apogee train cycle status --output-format json`. A screen that draws "no records yet" or "no cycle yet" has to read an error to say it. This item makes both reads answer an empty document (exit 0) on a store that has never been written, as `graph list` and `train pipeline list` already do, closing the spike's wall **W9**.

## Description

### User story

**As** a front end that drives `apogee` over pipes (the mod's browser UI first, then the Mac app and any script),
**I want** a read of a store nothing has written yet to answer the same document it answers later, only empty,
**so that** "nothing here yet" is drawn from data, and a real failure is never mistaken for an empty store.

### Background

The user asked on 2026-12-05 whether the Claude Code mod's pane could become a browser UI, served by a small local Python web server that drives `apogee` ([the mod's track 3](../../mod/README.md#v024)). The spike read every document the pane shows today in a sandboxed `APOGEE_HOME`. Every read answered a document except two, on a fresh install: the knowledge records and the cycle's history. The browser UI works around both (it shows the CLI's sentence and reads `train status`'s `cycle`, which is `null` before the first pass), so this item gates nothing. It makes the CLI say "empty" as data, the way its siblings already do.

The rule this item states: **a list of a store that does not exist yet is the empty list, never an error, and never a created file.** The HTTP twin of `knowledge list` already follows it ([http-api.md](../../../reference/cli/http-api.md) → `GET /v1/admin/knowledge`: "A missing collection is `200` with an empty list -- never an error, and never a created file"). The CLI read, the MCP read and the shell view do not: they all go through `read_knowledge_records`, which refuses. So this is also a parity fix between doors.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): branch build `apogee 0.2.3 (417943c7, 2026-11-30)`, a scratch `APOGEE_HOME` under the session scratchpad, `APOGEE_MINIMAL_INSTALL=1`, mock trainer and backends only. Sources read at `d73032cc`.

1. **W9 — an empty knowledge store answers an error, not a document.** On the fresh home, `apogee knowledge list --output-format json` printed nothing on stdout and exited `1`, stderr: `apogee knowledge: no knowledge collection named 'knowledge' -- capture a record first with 'apogee knowledge capture'`. After one `knowledge capture`, the same read printed `{"data":[{…}],"db":"knowledge","object":"list"}`, exit 0. The Mac app recorded the same refusal (`lib/src/darwin/tests/business/reads/Fixtures/knowledge-list-fresh.err`).
2. **Root cause.** `read_knowledge_records` (`presentation/cli/knowledge.cpp:944-953`) opens the collection through `open_collection` (`:212-222`), which throws `KnowledgeRefusal` when the file is absent (the message at `:216`). `knowledge list`'s callback (`:684-701`) turns that into `fail_user`. The comment on `read_knowledge_records` documents the refusal (`presentation/cli/knowledge.h:55-63`).
3. **Blast radius: every door but HTTP refuses.** The same reader feeds:
   - `knowledge list` text, `--json` and `--output-format json` (`knowledge.cpp:684-701`);
   - `mcp serve`'s `knowledge_list` read (`presentation/cli/mcp_serve.cpp:475-484`), which answers `refused(…)` with the CLI's words;
   - the server inventory `mcp serve` builds (`mcp_serve.cpp:1015-1023`), which swallows it ("No records collection yet");
   - the shell's Knowledge view (`presentation/cli/tui_knowledge.cpp:44-50`), which shows the refusal as its heading;
   - the network door, which runs `knowledge list` as a child (`presentation/cli/remote_parity.cpp:184`, a `Command` row), so it answers whatever the CLI answers.

   The HTTP twin already answers `200 {"object":"list","data":[]}` for a missing collection (`presentation/httpserver/admin_knowledge.cpp:371-376`), with no `db` key, where the CLI's document carries `db` (`knowledge.cpp:970-972`).
4. **W9 — the cycle's history is refused before the first pass.** On the same home, `apogee train cycle status --output-format json` exited `1`, stderr: `apogee train: no cycle history yet ('apogee train cycle run' writes it)`. The builder answers `nullopt` when no history exists (`presentation/operations/training_reads.cpp:266-281`); the CLI turns that into `fail_user` (`presentation/cli/train.cpp:4013-4031`) and the route into `404` (`presentation/httpserver/admin_training.cpp:52-63`). Both are documented contracts: [machine-mode.md](../../../reference/cli/machine-mode.md) ("Until the first pass has written the history there is no document: the read is refused (`no cycle history yet`, exit `1`), as the route answers `404`") and [http-api.md](../../../reference/cli/http-api.md) → `GET /v1/admin/training/cycle` ("`404` until the first `train cycle run` has written it"). The text view already says `no cycle runs yet` and exits 0 (`train.cpp:4040-4048`).
5. **The precedent: empty lists elsewhere.** On the same fresh home, `graph list --output-format json` answered `{"data":[],"object":"list"}` and `train pipeline list --output-format json` answered `{"data":[],"object":"list"}`, both exit 0.
6. **Who reads the cycle's 404 today.** The Mac app reads `train cycle status` only once `train status` says there is a history (the design's [DEVELOPER.md](../../../assistant/design/DEVELOPER.md) → The Training place, "`train cycle status` only once `train status` says it has a history"). The mod reads `train status`'s `cycle` (`lib/src/mod/src/data/documents/training.ts`). No reader found in the repository depends on the exit 1 or the 404.

## Acceptance criteria

- [ ] **Given** a fresh sandbox home with no knowledge collection, **when** `apogee knowledge list --output-format json` runs, **then** it prints `{"data":[],"db":"knowledge","object":"list"}` and exits 0; `--json` prints `[]`; the text view prints `No records in "knowledge".`; and no file is created under the home.
- [ ] **Given** the same home, **when** `mcp serve`'s `knowledge_list` read is called, **then** it answers the same empty document, not a refusal, and the shell's Knowledge view shows an empty list under `knowledge list`'s heading.
- [ ] **Given** the same home and a loopback `serve --port 0`, **when** `GET /v1/admin/knowledge` is called, **then** its body equals `knowledge list --output-format json`'s, byte for byte (plus the CLI's newline), so the route gains `db`.
- [ ] **Given** a fresh home with no cycle history, **when** `apogee train cycle status --output-format json` runs, **then** it prints the history document with `recorded: false`, `runs: []`, `total_runs: 0`, `halted: false`, `active` and `stale_lock` as today, and exits 0; **and** `GET /v1/admin/training/cycle` answers `200` with the same body.
- [ ] **Given** a home whose cycle has run once, **when** the same reads run, **then** their bodies are today's plus `recorded: true`, and nothing else changes.
- [ ] **Given** a cycle history that exists and cannot be read, **when** the reads run, **then** they still refuse (`the cycle history is unreadable: …`, exit 1, route `500`), never answering an empty document.
- [ ] **Given** a `--db` that is not a plain name (`../x`), **when** `knowledge list` runs, **then** it is still refused by `require_plain_name`, before anything is opened.
- [ ] The full suite is green on all five targets.

## Constraints

- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The document is today's shape, empty: no field renamed, `recorded` added. The cycle's exit 1 and `404` are behaviour contracts named in the reference docs, so the change lands with a dated revision in [machine-mode.md](../../../reference/cli/machine-mode.md) and [http-api.md](../../../reference/cli/http-api.md) (2026-12-05), and a line in the release notes' Known limitations is not needed because nothing that worked stops working: a reader that branched on exit 1 now reads `recorded: false`.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). One reader answers every door: the CLI, `mcp serve`'s read, the shell's view and the network door share `read_knowledge_records`; the admin route and the CLI share `training_cycle_document`. The knowledge route's body moves onto the CLI's builder, so the two cannot differ by a byte.
- **A read never creates a store** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → A store is named, never pathed; `admin_knowledge.cpp:131-139`). An empty answer comes from the file's absence; it never opens SQLite on a path that does not exist.
- **A failure is never an empty store.** Only "the file does not exist" reads as empty. An unreadable or corrupt store, a config that names a collection that is not a plain name, and an unreadable cycle history keep their refusals.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The rule lives in Presentation's shared readers (`cli/knowledge.cpp`'s reader, `operations/training_reads.cpp`); no new module and no new link.

## Technical approach

Paths under `lib/src/cli/source/`.

| File | Change |
|---|---|
| `presentation/cli/knowledge.cpp` `read_knowledge_records` (`:944-953`) | When `collection_path(read.db)` does not exist, return the read with no records instead of calling `open_collection`; the plain-name check stays first. `open_collection` and `open_existing` keep refusing for every other verb (`info`, `link`, `status`, `delete`, `reindex`, `query`). |
| `presentation/cli/knowledge.h` (`:55-63`) | The reader's comment: a collection that does not exist reads as no records, never a created file. |
| `presentation/cli/knowledge.cpp` `knowledge list` (`:684-701`) | Unchanged in code: the empty read reaches the three existing faces (`[]`, the document, `No records in "<db>".`). |
| `presentation/cli/tui_knowledge.cpp` (`:44-50`) | The `KnowledgeRefusal` catch stays for a store that cannot be read; an absent store now draws as an empty list. |
| `presentation/cli/mcp_serve.cpp` (`:475-484`, `:1015-1023`) | No code change: the read answers the empty document; the inventory's catch keeps its comment honest ("No records yet"). |
| `presentation/httpserver/admin_knowledge.cpp` `admin_list_knowledge` (`:371-392`) | Without `q`, the body is `commands::knowledge_list_document` over the same filtered records, so it gains `db` (additive) and is the CLI's byte for byte; with `q`, unchanged. If the httpserver module cannot reach `cli/knowledge.h` by the module map ([ADR 0008](../../../adrs/cli/module-map.md)), the document builder moves to `operations/read_views` and both call it, as 62h moves the policy documents. |
| `presentation/operations/training_reads.cpp` `training_cycle_document` (`:266-281`) | When `history_exists` is false, return `history_to_json(CycleHistory{})` with `backend` the config's `training.cycle.backend` (empty when none), `active` and `stale_lock` from the lock as today, and `recorded: false`; when it exists, `recorded: true`. An unreadable history keeps setting `error`. |
| `presentation/operations/training_reads.h` (`:106`) | The return becomes `nlohmann::json` with `error` for the unreadable case (or keeps `optional` and never answers `nullopt` for an absent history: the builder's choice). |
| `presentation/cli/train.cpp` `cycle status` (`:4013-4031`) | The JSON face drops its `no cycle history yet` refusal; the text face is unchanged. |
| `presentation/httpserver/admin_training.cpp` `admin_training_cycle` (`:52-63`) | Answers `200` with the same body; the `404` branch goes. |

**Reference.**
- In-house precedents: `graph list` and `train pipeline list` on a fresh home (Evidence 5); the knowledge route's own rule (`admin_knowledge.cpp:371-376`); 55h's "byte for byte" pairing of `train cycle status --output-format json` with its route.
- Siblings: see Links.

**Docs when it ships:**
- [machine-mode.md](../../../reference/cli/machine-mode.md): the cycle paragraph under "Everything else is a CLI command" gets a dated revision (2026-12-05: an empty history is a document with `recorded: false`), and `knowledge list` gains "a collection that does not exist yet is the empty list".
- [http-api.md](../../../reference/cli/http-api.md): `GET /v1/admin/training/cycle` loses its `404` (dated), and `GET /v1/admin/knowledge`'s listing body gains `db`.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) records the change.

## Testing

Hermetic: a temporary `APOGEE_HOME`, the mock backend, handlers driven through `Mux::dispatch` with no port.

- **`tests/presentation/cli/knowledge_test.cpp`** — on a home with no collection: the three faces of `knowledge list` (document, `--json`, text), exit 0, and no file created under the home (the directory listed before and after); a `--db ../x` still refused; `info` on the same home still refused.
- **`tests/presentation/cli/mcp_serve_test.cpp`** — `knowledge_list` on a fresh home answers the empty document.
- **`tests/presentation/cli/tui_knowledge_test.cpp`** (or the Knowledge view's existing case) — the view on a fresh home draws no rows and no refusal.
- **`tests/presentation/httpserver/admin_knowledge_test.cpp`** — the listing route's body equals `knowledge_list_document`'s, `db` included, on a fresh home and on a populated one.
- **`tests/presentation/operations/training_reads_test.cpp`** — `training_cycle_document` on a fresh home (`recorded: false`, empty runs), on a recorded one (`recorded: true`, today's fields unchanged), and on an unreadable history (still an error).
- **`tests/presentation/cli/train_test.cpp`**, **`admin_training_test.cpp`** — `train cycle status --output-format json` and the route answer the same bytes, 200 and exit 0, on a fresh home.
- **`cli.machine_schema_conformance`** stays green: no event changes.
- **The spike's probe as the fixture** — a fresh home, `knowledge list --output-format json` and `train cycle status --output-format json` run against the real binary in `cli.config_lifecycle` (or the knowledge lifecycle script): each exits 0 with the empty document, and the home's file list is unchanged.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| Does an explicit `--db` naming a collection that does not exist read as empty too, or stay a refusal that catches a typo? | `[default]` | Empty, as the HTTP twin already answers for any `db`, so the doors agree. The typo is still visible: the document names `db`, and the text view says `No records in "<db>".`. A stderr note was considered and left out: a read that answers is not a finished run with something to say. |
| What does the empty cycle document carry? | `[default]` | `history_to_json` of an empty history (`backend` from `training.cycle.backend` or empty, `anchor_version` 0, `anchor_score` 0, `consecutive_fails` 0, `total_runs` 0, `halted` false, `halt_reason` empty, `sessions_until` 0, `runs` []), plus `active` and `stale_lock` as today, plus a new `recorded` field: `false` before the first pass, `true` after. A reader tells "never ran" from "ran and holds nothing" by `recorded`, never by guessing from zeros. |
| Does `knowledge query` on a missing collection answer an empty result too? | `[default]` | Not in this item. Its retriever and rerank resolution run before the store is read, and its refusals ("vector search requires an embedding backend") are real. The browser UI's search (mod 3e) reads `knowledge list` first and offers search only when it has records. A later item may give `query` the same rule. |
| Does `train cycle status`'s text change? | `[default]` | No. It already says `no cycle runs yet` and exits 0. |
| How does the mod's browser UI use this? | `(consumed decision)` | Mod [3b](../../mod/v0.2.4/web-ui-at-parity.md): until this ships it shows the CLI's sentence for knowledge and reads `train status`'s `cycle` for the cycle; afterwards it reads the documents. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question: replace the mod's pane with a browser UI served by a local Python web server that drives `apogee`; the mod becomes the launcher. The user's calls: the SPEC revised narrowly for the mod's own server only (bound to `127.0.0.1`, a per-launch token, driving `apogee` over pipes; `apogee` itself still opens no port for local use, recorded in [CLI SPEC](../../../assistant/cli/SPEC.md) → Principles, "Revised 2026-12-05"); the server outlives a Claude Code session and stops itself after 30 idle minutes; the old pane kept behind a setting for v0.2.4; the screens drawn in the design app first (design 2a). | the user |
| 2026-12-05 | Placement: CLI 65a, v0.2.4, track 65, a sibling of mod 3b that gates nothing; the browser UI works around the gap until it ships. | the user |
| 2026-12-05 | The CLI read joins the HTTP twin's rule (a missing collection is an empty list), rather than the route joining the CLI's refusal: the route's rule is already documented and a screen needs the empty document. | the spike |

## Out of scope

- `knowledge query`, `knowledge info` and every other knowledge verb on a missing collection.
- Creating an empty collection on read.
- Any other store's empty answer: the spike found none but these two.
- The browser UI's empty states (mod 3b; design 2a).

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** mod [3b](../../mod/v0.2.4/web-ui-at-parity.md), the browser UI at parity, which reads both documents.
- **Relates to:**
  - [65b](models-status-roles-as-data.md), [65c](pipeline-events-file.md), [65d](promote-and-rollback-answer-in-json.md): the track's other CLI siblings.
  - design [2a](../../design/v0.2.4/browser-ui-screens.md): the screens that draw the empty states.
