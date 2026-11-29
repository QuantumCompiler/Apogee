# CLI-M63 · The Gemini CLI's models are read from the CLI where it lists them

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | Maintenance (any time) |
| **Component** | Backends › `backends/gemini_cli` (a new `CatalogListing`) and the carried rosters (`backends/model_roster`), read by `models list`, `models info`, completion and model selection |
| **Labels** | `model-rosters` `gemini-cli` `vendor-upkeep` |
| **Epic** | — (maintenance has no track) |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | v0.2.2's pre-merge docs pass (2026-11-28) |
| **Created** | 2026-11-28 |

---

## Summary

Apogee carries the Gemini CLI's three aliases (`pro`, `flash`, `flash-lite`) because the CLI used to print no model list. Since v0.67.0 (2026-11-04) it does: `gemini models list` prints its models as JSON. [ADR 0009](../../../adrs/cli/built-in-model-lists.md)'s rule 3 says such a CLI gets `CatalogListing` and loses its carried list. This item gives the `gemini-cli` backend `CatalogListing` over that command, fetched on the user's word as M13's rosters are, and only on a CLI new enough to have the command. The aliases stay beside the fetched ids, and they stay the whole list on an older CLI.

## Description

### User story

**As** someone whose cloud backend is the Gemini CLI, **I want** `models list`, `-m` and `/model` to offer the models my CLI actually lists, the way Codex's already do, **so that** I can pick `gemini-2.5-pro` or a preview model by name without knowing its id, and a CLI too old to list keeps working as it does today.

### Background

M13 (2026-10-08) made the vendor the source of every model list: an API's models endpoint, fetched at registration and on `providers scan --refresh`, cached with its date, and never hardwired. Item 34 (2026-10-10) extended this to the Codex CLI, whose `codex debug models` prints its catalog. Claude Code and the Gemini CLI printed nothing, so item 35 (the same day, by the user's call) carried a list for each in the binary. For Gemini that list is the CLI's own aliases, read from the installed 0.46.0's `GEMINI_MODEL_ALIAS_*` constants. ADR 0009 made keeping those lists current part of every relevant change. Its rule 3 covers this day: when a CLI gains a list command, its backend implements `CatalogListing` and the carried list goes.

v0.2.2's pre-merge docs pass (2026-11-28) re-checked both lists, as ADR 0009 requires when a branch touches the backends. That time it read the Gemini CLI's upstream sources, not only the installed CLI, and found the list command. The pass kept the aliases and moved `kGeminiCliReviewed` to 2026-11-28. The user's call, the same day, was to queue this item rather than build it in v0.2.2.

The design's shape: the `gemini-cli` backend becomes a `CatalogListing`, as Codex's is. It first asks the CLI its version, and lists only on a version that has the command. M13's one fetch path (`fetch_rosters`) then picks it up with no change of its own. The fetched ids become the roster. The aliases are words the CLI itself maps to its current models, and the fetched list leaves them out, so they stay after the fetched ids instead of being deleted. That keeps `-m flash` working, and it is why ADR 0009 gains a dated note rather than rule 3 applied whole.

### Evidence

1. **What Apogee carries** (2026-11-28, read in the working tree). `lib/src/cli/source/data/backends/model_roster.cpp`:
   - `kGeminiCliModels` holds `pro`, `flash` and `flash-lite`, the CLI's aliases. `auto` is left out because it is the CLI with no `--model`, the entry as configured.
   - `kGeminiCliReviewed` is `"2026-11-28"`. The comment above it already names this item as the one that queues the listing.
   - `built_in_rosters()` adds the list as `gemini-cli`'s `built_in` roster, never saved. `known_rosters()` adds a carried roster only for a type the cache lacks (`try_emplace`), so a fetched roster replaces it whole.
2. **The rule** (2026-11-28, read). ADR 0009's Decision, rule 3: a CLI that gains a command listing its models gets `CatalogListing`, and its carried list is deleted in the same change. CLAUDE.md's per-change checklist and DEVELOPER.md's [Updating a carried model list](../../../assistant/cli/DEVELOPER.md#updating-a-carried-model-list) say the same.
3. **The vendor's command** (2026-11-28, the docs pass's read of the vendor's sources). Gemini CLI PR #29880 (https://github.com/google-gemini/gemini-cli/pull/29880), merged 2026-10-23, adds `gemini models`, `gemini models list` and `--list-models`. With `-o json` it prints an array of entries, each with `modelId`, `id`, `name`, `displayName`, `description` and `contextLimits`.
4. **Releases** (2026-11-28, the same read):

   | Where | Version | Lists its models |
   |---|---|---|
   | First release carrying the command | v0.67.0, 2026-11-04 | yes |
   | The fixes below | v0.70.0 | yes |
   | Homebrew stable | 0.70.0 | yes |
   | Upstream latest | v0.71.1, 2026-11-24 | yes |
   | This machine's installed CLI | 0.46.0 | no |

5. **The two fixes in v0.70.0** (2026-11-28, this spec's read of the two pull requests' pages):
   - **#30253**, merged 2026-11-12: the listing reported an 8,192-token output limit for every model. Known models now report their own limit, and the output limit is left out of `contextLimits` where it is unknown, so that field became optional in the JSON.
   - **#30271**, merged 2026-11-13: for a signed-in user the listing left out a model (`gemini-3.8-flash`) and showed the fallback description for Auto. It now checks the login and refreshes credentials before it builds the list.
6. **What it lists** (2026-11-28, the docs pass's read). `auto` plus real model ids: `gemini-2.5-pro`, and more depending on the login and preview access. It does **not** list the aliases Apogee carries. Listing runs the CLI's login refresh (#30271), which may go over the network.
7. **Why the 2026-11-22 review missed it** (2026-11-28, read). The recipe's Gemini row reads the *installed* CLI's constants (a `grep` over `<gemini-cli>/bundle/*.js`). The installed CLI is 0.46.0, which predates the command, and the recipe looks at no upstream release.
8. **How `CatalogListing` works today** (2026-11-28, read):
   - **The contract** (`contracts/provider.h`): the vendor's catalogue, ids verbatim; fetched on the user's word at registration or an explicit refresh, cached, never read on a hot path; a failure throws a `ProviderError`, never a partial roster.
   - **The API providers** (M13): `anthropic`, `openai` and `google` list over their models endpoints, each through the injected HTTP client.
   - **Codex** (item 34, `backends/codex_cli.h/.cpp`): `list_catalog` runs `codex debug models` over the provider's own spawner, with stdin closed and the stderr tail kept, bounded by `catalog_timeout` (30 s). `parse_catalog` takes each listed entry's `slug` and refuses any other shape, naming the backend.
   - **Claude Code**: `claude-cli` lists nothing, so its list is carried. Only Codex and the three APIs implement the capability.
   - **The one caller** (`presentation/cli/providers_cmd.cpp`, `fetch_rosters`): one fetch per backend type, through `Harness::catalog_for`. It runs after `providers scan --register` and `providers register` (the missing types), and on `--refresh` (every type). It says `fetched <type>'s models: N on the roster`, or `could not fetch <type>'s models: <why>` with the cached roster kept and its date said. The Providers view's `r` runs `providers register`'s core, the same fetch.
   - **The guard**: `cli.no_provider_probes` bans `list_catalog` and `catalog_for` from every hot path, and `tests/scripts/sh/no_provider_probes_e2e.sh` puts a fake `gemini` that logs its runs on `PATH`.
9. **The Gemini backend** (2026-11-28, read). `GeminiCliProvider` (`backends/gemini_cli.h`) is an `LLMProvider`, `StatusReporting` and `ModelBehaviorReporting`, not a `CatalogListing`. Its spawner is injectable, as Codex's is, and `tests/data/backends/gemini_cli_test.cpp` drives it over a fake child.
10. **The CLI already takes real ids, and Apogee already resolves the aliases bare** (Milestone AF, read 2026-11-28):
    - Item 34's verification, 2026-10-10, switched a chat to `gemini:gemini-2.5-pro` on the user's own CLI.
    - Item 35's verification, the same day, switched a chat to `flash` bare. Its tests pin "a Gemini alias" resolving on its sole owner.
11. **Provenance is per roster** (2026-11-28, read, `backends/model_roster.h`):
    - `ProviderRoster` has `built_in` and `fetched_at`, and `RosterModel` only `id` and `name`.
    - `models list` shows SOURCE `built in` or `roster` and VERIFIED `reviewed <date>` or `fetched <date>` from the roster (item 35).
    - The cache file is schema 1, `id` and `name` per model.
12. **A version is cheap to ask on the user's word, and costly on a hot path** (2026-11-28, read). `backends/provider_probe.h` records `gemini --version` at 0.7–0.9 s on every run (the 2026-10-03 spike). The provider cache keeps each binary's version line from the last scan.

## Acceptance criteria

- [ ] **Given** a `gemini-cli` entry and a fake `gemini` reporting `0.71.1` whose `models list --output-format json` prints `auto`, `gemini-2.5-pro` and `gemini-2.5-flash`, **when** `providers scan --refresh` runs, **then** it says `fetched gemini-cli's models: 2 on the roster`, the cache holds those two ids under `gemini-cli` with today's date, and `auto` is in neither.
- [ ] **Given** that roster, **when** `models list` runs, **then** the gemini entry's rows are `gemini-2.5-pro` and `gemini-2.5-flash` as `roster` / `fetched <date>`, then `pro`, `flash` and `flash-lite` as `built in` / `reviewed <date>`. The `--output-format json` listing carries the same rows, and `models info gemini:flash` names the carried list.
- [ ] **Given** that roster, **when** `-m gemini-2.5-` or `/model gemini:` is completed, **then** the fetched ids are offered, and after the colon the aliases too. `-m gemini-2.5-pro` and `-m flash` each resolve bare on their sole owner, and a chat saved with `flash` resumes on it.
- [ ] **Given** a fake `gemini` reporting `0.46.0`, `0.69.0` or a version line Apogee cannot read, **when** `providers scan --refresh` runs, **then** the fake is asked `--version` only, never `models`. The line says that this Gemini CLI lists no models before 0.70.0 and that its aliases stand. `models list` still shows the three aliases.
- [ ] **Given** a fake at `0.70.0` that prints something other than an array of entries each with a string `modelId` (an object, an entry without one, not JSON), exits non-zero, or never finishes, **when** the roster is fetched, **then** the fetch is refused naming the backend and why (a hang cut off at the bound and terminated). Nothing partial is cached, and a roster fetched earlier stands, said with its date.
- [ ] **Given** a `gemini-cli` entry, **when** a plain `providers scan`, `models list`, a completion, `complete`, a piped chat or machine mode runs, **then** the fake `gemini` never runs for a listing or a version: `no_provider_probes_e2e.sh` holds both argv shapes.
- [ ] **Given** the change, **when** it ships, **then**:
  - ADR 0009 carries a dated note on this case;
  - the DEVELOPER recipe's Gemini row reads upstream releases;
  - `kGeminiCliReviewed` has moved;
  - `model_roster_test` holds the merge.

## Constraints

- **Fetched on the user's word only** (M13, `contracts/provider.h`). `list_catalog`, the version ask included, runs only inside `fetch_rosters`: `providers scan --register`, `--refresh`, `providers register` and the Providers view's `r`. Never on a plain scan, a listing, a completion or a turn. The listing's login refresh may go over the network, and those doors are where the API providers' fetches already do. `cli.no_provider_probes` holds it.
- **Never asked of a CLI without the command.** The version decides first, and a version below the floor or unreadable lists nothing. How an older CLI reads the words `models list` was not measured for this spec, and no `gemini` binary was run for it. A turn spent, or a prompt run without the backend's `--approval-mode plan` pin, is the risk the order rules out.
- **The listing is not a turn.** Its argv is fixed and asserted, as `build_arguments` is for a turn: no prompt, no `-p`, no session id, no approval flag, never `--raw-output`. stdin is closed.
- **A child's stderr is captured, never inherited** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md#-a-childs-stderr-is-captured-never-inherited)). The version ask and the listing each keep an 8 KiB stderr tail, folded into a failure and written nowhere.
- **Ids verbatim, never a partial roster** (M13, item 34). The parse takes the CLI's ids as it prints them and refuses any other shape, naming the backend. No model id is added in source.
- **Capability probes never leak a cast** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md#-capability-probes-never-leak-a-cast)). The fetch finds the capability through `Harness::catalog_for`, as it finds Codex's.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). Item 35's shipped behaviour holds: a Gemini alias resolves bare, completes, and a chat saved on one resumes on it. The roster cache stays schema 1, and no per-row flag is written to it.
- **The carried list stays current** ([ADR 0009](../../../adrs/cli/built-in-model-lists.md)). The aliases are still checked against their source at every relevant change and release roll, now the latest release's constants, and the reviewed date moves.
- **Mode parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). Every reader reads `known_rosters()`: completion, resolution, `models list`/`info`, `/models` and the TUI's Models view. Every fetch goes through `fetch_rosters`. No door is added, and the HTTP plane has no roster route. The skipped modes are named here.
- **Hermetic tests.** Fake children over the spawner seam, fake binaries on `PATH` in a scratch `APOGEE_HOME`. No real Gemini CLI, no network, no login.
- **Code style.** `.h`/`.cpp` pairs, formatted with clang-format, with zero warnings on every CI compiler.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `source/data/backends/gemini_cli.h/.cpp` | `GeminiCliProvider` gains `harness::CatalogListing`. `list_catalog` first runs `--version` over the provider's spawner, bounded at 10 s by a constant of its own (the provider probe's bound; `provider_probe.h` itself is `cli.no_provider_probes`' to allow-list, so it is not included here). At or above `kGeminiCliListsFrom` it runs `catalog_arguments()` the same way (stdin closed, the stderr tail kept, `Options::catalog_timeout`, 30 s as Codex's) and reads the output with `parse_catalog`. Below the floor, or with a version it cannot read, it throws a `ProviderError` whose words say this CLI lists no models before 0.70.0 and that its aliases stand. `parse_version`, `catalog_arguments` and `parse_catalog` are public and static, so their rules are asserted. |
| `source/data/backends/model_roster.h/.cpp` | `kGeminiCliModels` stays, its comment rewritten: the CLI's own aliases, kept beside a fetched roster and as an older CLI's whole list (the ADR 0009 note). `RosterModel` gains `built_in`, held in memory and never saved, so the cache stays schema 1. `known_rosters()` appends each carried row that a fetched roster lacks, after the fetched rows and marked `built_in`, for a type whose carried list is kept beside a fetch. That is Gemini's alone; Claude Code's list stays as it is. |
| `source/presentation/cli/models.cpp` | `models list`'s SOURCE and VERIFIED cells and `models info`'s list line read each row's own provenance: a fetched id is `roster` / `fetched <date>`, a carried alias `built in` / `reviewed <date>`. The JSON rows follow. |
| `source/presentation/cli/providers_cmd.cpp` | No change expected: `fetch_rosters` already fetches every `CatalogListing`. The build confirms the too-old line reads well through its existing `could not fetch …` sentence, or gives it its own. |
| `tests/data/backends/gemini_cli_test.cpp` | The listing over a fake child, described under Testing. |
| `tests/data/backends/model_roster_test.cpp` | The merge, described under Testing. |
| `tests/presentation/cli/models_test.cpp`, `providers_cmd_test.cpp`, `complete_sources_test.cpp` | The rows, the fetch's lines and the offers over a written roster cache. |
| `tests/scripts/sh/no_provider_probes_e2e.sh` | The fake `gemini` already logs every run, so the check now names the listing's and the version's argv among the runs that must not happen. |

**The listing, as read on 2026-11-28.** The argv is `models list --output-format json`, the subcommand's own form. The build reads the vendor's source at the v0.70.0 tag for two facts before writing the fixture:
- whether the subcommand, like a headless turn, refuses to run in an untrusted folder without `--skip-trust` (Apogee spawns in whatever folder the shell is in);
- which of `modelId` and `id` the CLI's `--model` takes.

The roster takes that field verbatim, `displayName` as the name (else `name`, else the id), and leaves out `auto` by either field. `contextLimits` and `description` are not read. The floor, `kGeminiCliListsFrom`, is `"0.70.0"`, kept beside the provider with its source and date in the comment, as the carried tables keep theirs.

**Reference.** Item 34's `CodexCliProvider::list_catalog` and `parse_catalog` (`backends/codex_cli.cpp`) are the precedent: the spawner, the bound, the stderr tail, the visibility rule, the refusal of any other shape. One divergence is deliberate. Codex's carried list never existed, while Gemini's stays beside the fetch, because the fetched list leaves out the words the CLI itself still takes. M13's `fetch_rosters` and the roster cache are reused unchanged. External: Gemini CLI PR #29880 (the command) and #30253 and #30271 (its fixes in v0.70.0), cited and not copied.

**Docs when it ships:**
- **[ADR 0009](../../../adrs/cli/built-in-model-lists.md)** gains a dated note, the ADR README's append-only way, as ADRs 0005 and 0007 gained theirs. A carried list whose CLI now lists its models stays only where the fetched list leaves out words the CLI still takes, and as an older CLI's whole list. The Gemini CLI's aliases are that case.
- **DEVELOPER.md's [Updating a carried model list](../../../assistant/cli/DEVELOPER.md#updating-a-carried-model-list)** changes in three places:
  - the Gemini row's source becomes the latest release's `GEMINI_MODEL_ALIAS_*` constants;
  - a step reads both vendors' releases since the reviewed date for a list command or an alias change;
  - the `gemini-cli` roster is said to be fetched from 0.70.0.
- **CLAUDE.md's checklist line** and the Data card's ADR 0009 bullet say the exception.
- **`model_roster.h/.cpp`'s DEVELOPER.md row** follows the change.
- **The MILESTONES entry** goes under Milestone AF, beside items 34 and 35.

## Testing

Hermetic: no network, no real Gemini CLI, nothing written outside the test's own folder.

- **`tests/data/backends/gemini_cli_test.cpp`, the listing over a fake child.**
  - The argv, exactly: `--version` first, then `models list --output-format json`, and nothing a turn passes.
  - The version floor: `0.71.1` and `0.70.0` list; `0.69.0`, `0.46.0`, an empty line and `gemini 0.x` run no second command and throw words naming the aliases.
  - The parse: ids verbatim, `auto` left out, `displayName` as the name, an entry with no `outputTokens` read.
  - Seven malformed documents refused, naming the backend: not JSON, an object, an entry that is not an object, an entry with no id, an empty id, a non-string id, a truncated array.
  - A non-zero exit carries the stderr tail. A hang is cut off at the bound and terminated, and a cancel stops it.
  - Red first: today the provider is no `CatalogListing`.
- **`tests/data/backends/model_roster_test.cpp`, the merge.**
  - With no cache, `gemini-cli` is the three aliases, as today.
  - With a fetched roster, it is the fetched ids, then the aliases, each alias `built_in` and each id not, with no alias repeated when the fetch lists one.
  - `save_roster_cache` writes only the fetched ids, schema 1.
  - Claude Code's carried list is untouched by a cache entry of another type.
- **`tests/business/harness/factory_harness_test.cpp`:** the Harness finds the capability on a built `gemini-cli` entry, as it finds Codex's.
- **`tests/presentation/cli/models_test.cpp` and `complete_sources_test.cpp`:**
  - over a hand-written roster cache, the rows and their provenance in text and JSON;
  - `models info` for an id and for an alias;
  - the bare resolution of both;
  - the offers for `-m` and after `gemini:`.
- **`tests/presentation/cli/providers_cmd_test.cpp`:** `providers scan --refresh` over a fake `gemini` on `PATH`, at `0.71.1` (fetched, the line said) and `0.46.0` (the too-old line, nothing cached). The fake writes its argv to a log the test reads.
- **`cli.no_provider_probes`:** the e2e's fake `gemini` log holds neither argv after complete, a piped chat and machine mode.
- **Gate:** `lib/scripts/cicd.sh --test`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What do users on a Gemini CLI too old to have the command get? | `[default]` | The carried aliases, as today. The version is asked first and nothing else runs below 0.70.0. The refresh says, in one line, that this CLI lists no models before 0.70.0 and that its aliases stand. ADR 0009 gains a dated note for it, rather than rule 3 deleting the list. |
| Aliases or ids in completion and `models list`? | `[default]` | Both: the fetched ids first, then each carried alias the fetch does not list, each row said as what it is (`roster` / `fetched <date>`, `built in` / `reviewed <date>`). The aliases are the CLI's own words, mapped by the CLI to its current models, so they do not go stale the way a list of ids does. Dropping them would break item 35's shipped `-m flash` and a chat saved on an alias. `auto` stays out of both, as the entry with no `--model`. |
| When is the listing fetched? | `[default]` | On the user's word, as M13's rosters are: after `providers scan --register` and `providers register` for a type with no cached roster, and on `providers scan --refresh` for every type, through `fetch_rosters`. Never on a plain scan, a listing, a completion or a turn, so the login refresh's network use happens only where the person asked for a fetch. `cli.no_provider_probes` holds it. |
| Should the DEVELOPER recipe check upstream releases, not only the installed CLI? | `[default]` | Yes. The Gemini row's source becomes the latest release's `GEMINI_MODEL_ALIAS_*` constants (its source at the release tag), with the installed version noted beside it. A new step reads both vendors' releases since the reviewed date for a list command, a new alias or a retired one. The installed CLI alone is what missed this item on 2026-11-22. |
| Which release is the floor? | `[default]` | 0.70.0. It carries both fixes: before #30271 a signed-in user's listing left out a model, and before #30253 the limits were wrong (Apogee reads none). Homebrew stable is 0.70.0. 0.67.0–0.69.x keep the aliases. |
| Which field is the roster id, and does the subcommand need `--skip-trust`? | `[default]` | The field the CLI's `--model` takes, read from the vendor's source at the v0.70.0 tag: `modelId` unless that source says `id`. `--skip-trust` only if that source shows the subcommand refusing to run in an untrusted folder. Each is pinned by the fake child's fixture and recorded in the Decision log at build. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-28 | **Kept for now, queued.** The v0.2.2 docs pass kept the carried aliases, moved `kGeminiCliReviewed` to 2026-11-28 and queued the listing as an item rather than building it in v0.2.2. | the user |
| 2026-11-28 | **Placed in Maintenance as M63**, at the table's end, the next id after M62, by the user's placement of the docs pass's findings. | the user |
| 2026-11-28 | **A ✨ Feature, not a bug.** Nothing Apogee offers for the Gemini CLI today is refused, since the aliases still run. What is missing is the vendor's own list, which is a capability. | the spec |
| 2026-11-28 | **The version decides before the listing runs.** No older CLI's reading of `models list` was measured, and the listing is fetched only on the user's word, so one bounded `--version` costs little where it runs. | the spec |
| 2026-11-28 | **Not gated.** No pending item touches `gemini_cli`, `model_roster` or the roster readers. | the spec |

## Out of scope

- Claude Code's carried list, which stays until Claude Code prints a list of its own (the recipe's new step watches for one).
- Reading `contextLimits` or `description` into Apogee: the roster stays ids and names.
- `serve`'s per-request roster override, still M13's consumed decision.
- A roster fetch on any door other than the four that fetch today.
- Running the real Gemini CLI or a one-turn proof on the user's subscription: that stays the user's, as the recipe's step 4 says.

## Links

- **Blocked by:** — · **Blocks:** —
- **Follows from:** v0.2.2's pre-merge docs pass (2026-11-28), its review of the carried lists; [ADR 0009](../../../adrs/cli/built-in-model-lists.md), rule 3.
- **Relates to:**
  - [M13](../../../assistant/cli/MILESTONES.md#2026-10-08--provider-model-rosters-maintenance-item-m13-registration-brings-the-models), `CatalogListing` and the roster cache;
  - [item 34](../../../assistant/cli/MILESTONES.md#2026-10-10--backend-model-pins-backlog-item-34-model-backendmodel), Codex's catalog, the precedent;
  - [item 35](../../../assistant/cli/MILESTONES.md#2026-10-10--cli-model-aliases-backlog-item-35-every-clis-models-in-the-table), the carried lists and their reviews;
  - [DEVELOPER.md → Updating a carried model list](../../../assistant/cli/DEVELOPER.md#updating-a-carried-model-list).
