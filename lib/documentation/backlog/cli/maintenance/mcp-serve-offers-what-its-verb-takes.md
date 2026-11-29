# CLI-M64 · `--mcp-serve` offers only what its verb takes

| Field | Value |
|---|---|
| **Type** | 🐞 Bug |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | Maintenance (any time) |
| **Component** | Completion › `__complete`'s name kinds (`cli/complete_sources`) for the three `--mcp-serve` flags: `graph build`, `embed ingest`, `config set-backend` |
| **Labels** | `completion` `mcp-serve` `offer-contract` |
| **Epic** | — (maintenance has no track) |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | v0.2.2's pre-merge docs pass (2026-11-28), its completion probes |
| **Created** | 2026-11-28 |

---

## Summary

Each `--mcp-serve` flag completes from its table's one word whatever the entry on the line, and its verb then refuses that word for the entry. `graph build` offers `update` on a collection. `embed ingest` offers `ingest` where the collection's embedder cannot be asked. `config set-backend` offers `complete` on a backend that bills. [ADR 0007](../../../adrs/cli/tab-completion.md) holds an offer to its verb. This item makes each offer read the entry's kind, its source trees and its embedder's or provider's word on billing through the checks the verbs refuse by, and makes Tab say why when nothing is left.

## Description

### User story

**As** someone writing the consent for `apogee mcp serve`, **I want** Tab on `--mcp-serve` to offer only a call the command will take for the entry I named, **so that** completion never leads me to a refusal and, when nothing can be listed, tells me why before I run anything.

### Steps to reproduce

From the docs pass's probes, in a scratch home holding a collection `notes` and an OpenAI backend `paid`:
1. Complete `apogee graph build notes --mcp-serve `. It offers `update`. Run the line with `update`.
2. With no embedder that can be asked for `notes`, complete `apogee embed ingest notes <dir> --mcp-serve `. It offers `ingest`. Run the line with `ingest`.
3. Complete `apogee config set-backend paid --mcp-serve `. It offers `complete`. Run the line with `complete`.

### Actual result

Each offered value is refused:
1. `apogee graph: 'notes' is a collection -- …`
2. `… cannot serve ingest … unknown counts as billed …`
3. The spend rule's refusal, the same way as 2.

Nothing is written, and each refusal says why.

### Expected result

1. `graph build notes --mcp-serve <TAB>` offers nothing, and the hint says `notes` is a collection, which lists `ingest` through `embed ingest`.
2. `embed ingest notes <dir> --mcp-serve <TAB>` offers nothing while the embedder cannot be asked, and the hint says so in the refusal's words. It offers `ingest` once the embedder is local and unmetered, or `--retriever lexical` is on the line.
3. `config set-backend paid --mcp-serve <TAB>` offers nothing, and the hint says the provider bills each call.

Every value still offered runs.

### Background

54b (2026-11-01) let a backend entry list `complete` under `mcp_serve:`, the person's consent for another MCP host to run that model. `config set-backend --mcp-serve` writes it, and only where the entry's provider says it is local and unmetered. 58d (2026-11-28) added the two refreshes:
- a named graph may list `update`, written by `graph build --mcp-serve`;
- a collection may list `ingest`, written by `embed ingest --mcp-serve`, and only where its embedder is local and unmetered.

Each flag's type is the table of words its kind of entry may list, declared with `word_list_value`, so completion offers the table. The verbs then judge the entry. The two halves never met.

CLI-M36 (2026-11-27) fixed the same shape for the permission flags. It added two name kinds, each judged by the verb's own refusal function over what the line before the cursor names (`TASK_GRANT_TOOL`, `TOOL_OR_WEBSITE`). This item does the same for `--mcp-serve`.

### Evidence

1. **The probes** (2026-11-28, the docs pass's completion probes on the build-tree binary in a scratch home: each line's completion answer, then the line run):

   | Line | Offered | The verb's answer |
   |---|---|---|
   | `graph build notes --mcp-serve <TAB>`, `notes` a collection | `update` | `apogee graph: 'notes' is a collection -- …` |
   | `embed ingest notes <dir> --mcp-serve <TAB>`, the embedder not askable | `ingest` | `… cannot serve ingest … unknown counts as billed …` |
   | `config set-backend paid --mcp-serve <TAB>`, `paid` an OpenAI backend | `complete` | refused the same way, 54b's spend rule |

2. **Root cause: three static offers** (2026-11-28, read in `lib/src/cli/source/presentation/cli/`):
   - **`graph build`** (`graph.cpp`, the `build->add_option("--mcp-serve", b->mcp_serve, …)` binding near line 1746, found by text): `->type_name(word_list_value(harness::mcp_serve_graph_names()))`, which is `update` alone.
   - **`embed ingest`** (`embed.cpp`, the `ingest->add_option("--mcp-serve", *in_mcp_serve, …)` binding near line 548): `word_list_value(harness::mcp_serve_collection_names())`, which is `ingest` alone.
   - **`config set-backend`** (`config_cmd.cpp`, `kMcpServeType` near line 1159, used by the field flags `bind_set_backend` adds): `word_list_value(harness::mcp_serve_tool_names())`, which is `complete` alone.
   - **`word_list_value`** (`command.h`) is documented as free text with a set of usual words: the parser takes any word, the command validates it, and completion offers the set. It knows nothing of the entry the line names.
3. **The checks the verbs refuse by** (2026-11-28, read):
   - **`graph build`**, `register_sources` (`graph.cpp`): a collection's name with no `--source` is refused before the listing is read, pointing at `embed ingest … --mcp-serve ingest` through the renderer. A collection with `--source` is refused next (a source tree builds into a named graph). A listing on a graph with no source trees is refused with `graph '<name>' has no source trees -- update re-parses them; add one with --source <dir>`.
   - **`embed ingest`** (`embed.cpp`): before the first byte, `served_call_names` and `mcp_serve_collection_refusal` read the words. Then `collection_embedder_probe(config_path)` asks about the collection as the run leaves it: its entry, or the one the registration would write (`write.entry`). It is refused unless `CollectionEmbedderAnswer::eligible()`, which means not metered and nothing unknown. A collection pinned `lexical` embeds nothing, so it is unmetered. The words are `mcp_serve_collection_ineligible`'s, then `(nothing was ingested or edited)`.
   - **`config set-backend`** (`config_cmd.cpp`, then `operations/backend_fields.cpp`): `set_backend_fields(…, provider_metered_probe(path))` runs `serve_refusal` on the text the edit writes. `provider_metered_probe` (`cli/helpers.cpp`) builds the one entry's provider with `backends::make_provider` and asks `generation_is_metered()`. A provider that cannot be built is unknown, and unknown is metered. The words are `mcp_serve_ineligible`'s, then `(nothing was edited)`.
4. **The precedent's machinery** (2026-11-28, read):
   - `CompletionContext` (`complete_protocol.h`) gives a kind the positionals and flag values before the cursor and the command path.
   - A `NameList`'s `none` is the hint said when nothing is offered.
   - A kind's type ending `,...` makes it a comma list, as `COLLECTION,...` is.
   - CLI-M36's two kinds are declared in `command.h` (`kTaskGrantToolValue`, `kToolOrWebsiteValue`) and listed in `complete_sources.cpp`, each calling the verb's own refusal function.
5. **Blast radius** (2026-11-28, read): the three flags, and no other binding of `--mcp-serve`. `config add-backend`'s flags hold none. The offer is `__complete`'s, which the shell stubs call, and no in-chat command takes these values.
6. **Low impact.** Each refusal says why, and nothing is ingested, built or edited before it: `(nothing was ingested or edited)`, `(nothing was edited)`, and `graph build` refuses before a byte.
7. **Since when** (2026-11-28, MILESTONES): `config set-backend`'s offer since 54b (2026-11-01); the two refreshes' since 58d (2026-11-28), which added two of the three.

## Acceptance criteria

- [ ] **Given** a collection `notes` and no named graph of that name, **when** `graph build notes --mcp-serve <TAB>` (or `graph build --graph notes …`) is completed, with or without `--source`, **then** nothing is offered, and the hint is the verb's refusal: `notes` is a collection, which lists `ingest` through `embed ingest`.
- [ ] **Given** a named graph `shop` with a source tree, **when** `graph build shop --mcp-serve <TAB>` is completed, **then** `update` is offered, and the line runs.
- [ ] **Given** a name that is no graph or collection, or a named graph with no source tree, **when** the line has no `--source`, **then** nothing is offered and the hint is the no-source-trees refusal. **When** the line has a `--source`, **then** `update` is offered.
- [ ] **Given** a collection whose embedder cannot be asked, or bills each call, **when** `embed ingest notes <dir> --mcp-serve <TAB>` is completed, **then** nothing is offered and the hint is `mcp_serve_collection_ineligible`'s words for it.
- [ ] **Given** a collection whose embedder is local and unmetered, or the line naming `--retriever lexical`, **when** it is completed, **then** `ingest` is offered, and the line runs.
- [ ] **Given** a new collection name, **when** it is completed, **then** the offer judges the entry the ingest would register, as the verb does.
- [ ] **Given** a backend whose provider bills (an `openai` entry, or a mock whose script says metered) or cannot be built, **when** `config set-backend <name> --mcp-serve <TAB>` is completed, **then** nothing is offered and the hint is `mcp_serve_ineligible`'s words.
- [ ] **Given** a local, unmetered backend, **when** it is completed, **then** `complete` is offered, and the line runs.
- [ ] **Given** a line that names no entry before the cursor, **when** `--mcp-serve` is completed, **then** the table's word is offered, as today, since the verb will judge the entry the line goes on to name.
- [ ] **Given** each case above, **when** every value the offer left out is run as the verb, **then** it is refused with the hint's reason and nothing is written. Every value offered is accepted.

## Constraints

- **What completion offers, the command accepts** ([ADR 0007](../../../adrs/cli/tab-completion.md)). Both directions: no offered value is refused for the entry the line names, and every value the verb would take for it is offered.
- **One resolver, the verbs' own checks.** Each kind calls the function its verb refuses by, never a copy:
  - the graph's: the collection and source-tree rules that `register_sources` applies, carved out to be called from both;
  - the collection's: `collection_embedder_probe` over the entry the write plan gives;
  - the backend's: `serve_refusal`'s rule with `provider_metered_probe`.

  Where a check is inline in a verb today, it is extracted, with the verb's behaviour and words unchanged.
- **Eligibility is the provider's word** (`contracts/mcp_serve.h`). Billing is asked of the built provider (`generation_is_metered`, `embedding_is_metered`), never judged from a list of backend types. Unknown counts as billed.
- **The per-keystroke budget** ([ADR 0007](../../../adrs/cli/tab-completion.md)). The offer reads the config and builds at most the one provider the line names: no model load, no weights read, no network, no turn. Only these three flags' values pay for it.
- **Completion never errors.** A name the config does not know, or a config that cannot be read, gives an offer and a hint, never a failure. The verb says the rest.
- **`__complete` grows additively** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The kinds are new type names, the protocol's shape is unchanged, and `--help` shows the kind where it showed `TEXT,...:{…}`.
- **Mode parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). The offer is the command line's alone: `__complete`, which the shell stubs call. No in-chat command takes these values, machine mode and the HTTP plane complete nothing, and 58d left the admin plane without a graph's or collection's listing by design. So no other mode changes, and the skipped modes are named here.
- **Hermetic tests.** A scripted config and store in the test's own `APOGEE_HOME`; mock backends whose scripts say metered or not; an `openai` entry with a test key in the environment, built and never sent. No network.
- **Code style.** `.h`/`.cpp` pairs, formatted with clang-format, with zero warnings on every CI compiler.

## Technical approach

Paths under `lib/src/cli/source/presentation/`.

| File | Change |
|---|---|
| `cli/command.h` | Three name kinds: `kServedGraphCallValue` (`SERVED_GRAPH_CALL,...`), `kServedCollectionCallValue` (`SERVED_COLLECTION_CALL,...`) and `kServedBackendCallValue` (`SERVED_BACKEND_CALL,...`), each a comma list, joined to `kNameValues`. |
| `cli/graph.cpp` | `graph build --mcp-serve` takes `SERVED_GRAPH_CALL,...`. The collection and source-tree rules that `register_sources` applies before the listing move into one function both call, with the same words. |
| `cli/embed.cpp`, `cli/embed.h` | `embed ingest --mcp-serve` takes `SERVED_COLLECTION_CALL,...`. The collection the run would leave is planned through the same `plan_collection_write` and asked through `collection_embedder_probe`, exposed for completion to call. |
| `cli/config_cmd.cpp` | `set-backend`'s `mcp_serve` field flag takes `SERVED_BACKEND_CALL,...` in place of `kMcpServeType`. |
| `operations/backend_fields.h/.cpp` | `serve_refusal`'s rule declared for a caller that has no text to write: the entry as the line would leave it, asked through the probe it is given. |
| `cli/complete_sources.cpp` | The three sources, each returning the offer, or none with the verb's refusal as `none`. Each reads from the context: the graph's name (the first positional, else `--graph`) and whether `--source` is on the line; the collection (the first positional) and the flags that shape a new entry (`--retriever`, `--size`, `--overlap`); the backend (the first positional) and the field flags before the cursor. |
| `tests/presentation/cli/complete_sources_test.cpp` | The three kinds, described under Testing. |
| `tests/presentation/cli/mcp_serve_test.cpp` | Each value left out run as the verb, described under Testing. |

**What "as the line would leave it" means.**
- **A backend:** the config's entry with the line's other field flags before the cursor applied, so a `--type` or `--model-path` written beside `--mcp-serve` is judged as the edit would judge it.
- **A new collection:** the entry `embed ingest` would register from the line's flags.
- **A graph:** `--source` counts as given when it is on the line. Whether it names a directory is the verb's own check, and a missing directory is refused for that reason, not for `update`.

**Reference.** CLI-M36's `TASK_GRANT_TOOL` and `TOOL_OR_WEBSITE` (`complete_sources.cpp`, [its MILESTONES entry](../../../assistant/cli/MILESTONES.md#2026-11-27--grant-and-deny-flags-offer-what-they-take-maintenance-item-m36-the-permission-flags-offer-what-their-verbs-take)) are the precedent: a kind per flag, judged by the verb's own refusal over the line before the cursor, with the rule's words as the empty offer's hint. One divergence is deliberate: these offers build a provider, which CLI-M36's never needed, held to the one entry the line names.

**Docs when it ships:** the MILESTONES entry (Milestone N, beside CLI-M36's), `tools.md`'s *Refreshing what you list* where it says each flag completes from its table, and DEVELOPER.md's rows for `complete_sources` and the extracted checks.

## Testing

Hermetic: no network, no models, nothing written outside the test's own folder.

- **`tests/presentation/cli/complete_sources_test.cpp`, each kind held three ways, as CLI-M36's are:**
  - the expected offer and hint for each case in the acceptance criteria, over a scripted config and store: a collection `notes` under an unmetered mock embedder, a metered one, none, and `--retriever lexical`; a named graph with and without a source tree; a mock backend unmetered and metered; an `openai` entry; a name the config does not know; and a line naming no entry;
  - the verb's own check, called directly, giving the same answer for each;
  - each value left out, run as the verb in process, exiting 1 with the hint's reason, the config byte-identical and no store written.
  - Red first: today all three offer their table's word in every case.
- **`tests/presentation/cli/mcp_serve_test.cpp`:** 58d's and 54b's verb cases stay green unchanged, since the extractions keep every refusal's words.
- **`--help`:** any golden naming these three flags changes in exactly those lines.
- **Gate:** `lib/scripts/cicd.sh --test`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What are the kinds called? | `[default]` | `SERVED_GRAPH_CALL`, `SERVED_COLLECTION_CALL` and `SERVED_BACKEND_CALL`, each a comma list (`,...`), after the config words they offer and the entry kind each judges. |
| Is building one provider at Tab inside the per-keystroke budget? | `[default]` | Yes, for the one entry the line names and only on these three flags: a provider is built, never run, so no weights are read and nothing goes over the network. It is the exact check the verb runs, which is what keeps the offer and the verb one truth. The build times one `__complete` for a mock, an `openai` and a `llamacpp` entry and records the times in the Decision log. A provider whose construction would read weights or reach the network is raised with the user, never worked around with a list of types. |
| What is offered when the line names no entry before the cursor? | `[default]` | The table's word, as today: any entry may still follow, and the verb judges it. |
| What does Tab say when nothing is left? | `[default]` | The verb's refusal words, as CLI-M36's hints name the rule that empties the offer, so Tab says why before the line is run. |
| Which entry is judged, the config's or the line's? | `[default]` | The line's, as the verb judges it: the config's entry with the field flags given before the cursor applied (a backend), or the entry the ingest would register (a new collection). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-28 | **Placed in Maintenance as M64**, at the table's end, the next id after M63, by the user's placement of the docs pass's findings. | the user |
| 2026-11-28 | **A 🐞 Bug.** ADR 0007 calls an offered value the verb refuses a completion bug, and all three offers are refused today. | the spec |
| 2026-11-28 | **The fix is the offers', not the verbs'.** The refusals are right: 54b's spend rule, 58d's kind and source-tree rules. The offers learn them. | the spec |
| 2026-11-28 | **Not gated.** No pending item touches these bindings or `complete_sources`. CLI-M63 changes the model rosters, not this completion. | the spec |

## Out of scope

- The verbs' refusals and their words, which are unchanged.
- `apogee mcp serve`'s own reading of a listing at its start and at each call (58d).
- `config set-backend --server-tools`, which completes `server_tool_names()` for every backend while the loader refuses a tool its type's vendor does not run (`server_tools_refusal`). It has the same shape, but it was read in source while specing this item, not probed. A probe of it, and an item if it holds, are separate.
- A hand edit of `mcp_serve:` in the config file, which no completion reaches.

## Links

- **Blocked by:** — · **Blocks:** —
- **Follows from:** v0.2.2's pre-merge docs pass (2026-11-28), its completion probes.
- **Relates to:**
  - [ADR 0007](../../../adrs/cli/tab-completion.md), the offer is a contract;
  - [CLI-M36](../../../assistant/cli/MILESTONES.md#2026-11-27--grant-and-deny-flags-offer-what-they-take-maintenance-item-m36-the-permission-flags-offer-what-their-verbs-take) (shipped 2026-11-27), the precedent;
  - [54b](../../../assistant/cli/MILESTONES.md#2026-11-01--mcp-serve-callable-set-backlog-item-54b-a-local-model-served-on-the-persons-word), the backend's `complete` and its spend rule;
  - [58d](../../../assistant/cli/MILESTONES.md#2026-11-28--mcp-serve-opt-in-refresh-backlog-item-58d-the-server-refreshes-what-the-person-lists) (shipped 2026-11-28), the two refreshes and their flags.
