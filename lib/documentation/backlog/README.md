# Backlog

The work queue, seen one release at a time. This page is the **overview**: what is being built right now, and what each release plans across every product, with every item linked to its document. Each product's own index (its `README.md`, linked below) stays the **authority** on its rows, ids, gates and format. This page mirrors it and is updated in the same pass. The [documentation router](../CLAUDE.md) says which product a change belongs to.

## v0.2.2, the release in progress

The branch is `v0.2.2`; the last published release is [v0.2.1](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.1), released 2026-11-26.

**Being built now:** nothing. No item in any queue is marked in progress (🚧).

**Still to build: nothing.** Every item planned for v0.2.2, in every product, has shipped.
- **The CLI:** nothing left to build. Track 58, Claude aware of Apogee, is complete: the MCP server serves graphs and knowledge records since 58b shipped, introduces itself since 58a shipped, offers a lighter set to coding hosts since 58c shipped, and refreshes what you list since 58d shipped. Track 64, self-update, is complete since `apogee update` (64a) shipped. All 2026-11-28.
- **The mod:** nothing left to build. Track 2, Claude aware of Apogee, is complete: Apogee as a Claude Code plugin since 2a shipped, and the desktop mod's graphs and knowledge records since 2b shipped, both 2026-11-28.
- **The Apple apps:** none in this release; their next is v0.2.4.
- **The design:** none planned yet.

Outside the release, 2 maintenance items can be picked up any time: the CLI's M65 and M66, both specced 2026-11-29 from v0.2.2's [pull-request run](../assistant/cli/MILESTONES.md#2026-11-29--v022s-pull-request-run-one-rendering-fix-and-the-tests-held-to-every-build) (M64, the last before them, shipped 2026-11-28); the Apple apps have none. Neither waits on another item, and neither waits on a decision from you.

**Can start today** (nothing gates them): no item of the release is left, so only the maintenance items below that wait on nothing: the CLI's M65 and M66.

### The build order

Every item planned for this release, across every product, in the order the work has to happen. **Step** 1 waits on nothing still pending, so it can start now; an item in step 2 waits on something in step 1, and so on. Items in the same step can be built side by side. Within a step the rows run CLI, Apple apps, mod, design (the apps are the CLI's clients), each in its own index's build order.

| Step | Product | # | Item | Status | Waits on |
|---|---|---|---|---|---|

Nothing of v0.2.2 is left to build in any product: the mod's 2b, the last, shipped 2026-11-28 ([Milestone B](../assistant/mod/MILESTONES.md#2026-11-28--mod-graphs-and-knowledge-backlog-item-2b-the-desktop-mod-shows-graphs-and-knowledge-records)).

Maintenance items are outside this order: they belong to no release (see [Any time: maintenance](#any-time-maintenance)).

### The CLI ([queue](cli/README.md#index))

**Track 58, Claude aware of Apogee:** `apogee mcp serve` answers with 28 read-only tools since 58b added the graph and knowledge reads ([shipped 2026-11-28](../assistant/cli/MILESTONES.md#2026-11-28--mcp-serve-graphs-and-knowledge-backlog-item-58b-the-server-serves-graphs-and-knowledge-records)) and says what it is and what your setup holds since 58a ([shipped 2026-11-28](../assistant/cli/MILESTONES.md#2026-11-28--mcp-serve-introduces-itself-backlog-item-58a-the-server-introduces-itself)), so a host such as Claude Code knows when to use it. A coding host registers `mcp serve --profile knowledge` since 58c ([shipped 2026-11-28](../assistant/cli/MILESTONES.md#2026-11-28--mcp-serve-coding-host-profile-backlog-item-58c-a-lighter-tool-set-for-coding-hosts)): the same server without the file and git tools it has, 20 tools. Since 58d ([shipped 2026-11-28](../assistant/cli/MILESTONES.md#2026-11-28--mcp-serve-opt-in-refresh-backlog-item-58d-the-server-refreshes-what-the-person-lists)) a host refreshes what you list: `graph_update` re-parses a code graph listing `update`, with no model, and `collection_refresh` re-ingests the files a collection listing `ingest` records, through its local embedder -- neither ever reading a new path. The track is complete.

**Track 64, self-update:** `apogee update` is the third install path beside the two installers since 64a ([shipped 2026-11-28](../assistant/cli/MILESTONES.md#2026-11-28--apogee-update-backlog-item-64a-the-installed-binary-brought-to-the-latest-release)): this platform's archive from the latest release, checked against the sha256 GitHub publishes, put in place of the binary, then the new binary's `check --fix` and `bootstrap`; `update --check` says whether one is out; and a once-a-day notice at a terminal, on by default (your call, 2026-11-26), off with `config set update.check false` or `APOGEE_NO_UPDATE_CHECK=1`. The track is complete. With it the CLI's v0.2.2 table is retired (the pre-merge docs pass, 2026-11-28): tracks 58 and 64 are recorded in [Milestone W](../assistant/cli/MILESTONES.md#milestone-w--the-mcp-client) and [Milestone K](../assistant/cli/MILESTONES.md#milestone-k--the-install-contract).

### The mod ([queue](mod/README.md#index))

**Track 2, Claude aware of Apogee:** the server reaches Claude through both hosts. In Claude Code since 2a ([shipped 2026-11-28](../assistant/mod/MILESTONES.md#2026-11-28--claude-code-plugin-backlog-item-2a-apogee-as-a-claude-code-plugin-from-this-repositorys-marketplace)): `/plugin marketplace add QuantumCompiler/Apogee`, then `/plugin install apogee@apogee`, installs Apogee's plugin, which registers `apogee mcp serve --profile knowledge` and a skill saying when to use it. Your first live install, on `apogee-dev` through the plugin's dev variant, is still to come. In the desktop app since 2b ([shipped 2026-11-28](../assistant/mod/MILESTONES.md#2026-11-28--mod-graphs-and-knowledge-backlog-item-2b-the-desktop-mod-shows-graphs-and-knowledge-records)): `/apogee graphs` lists every graph with its kind and size, `/apogee knowledge <question>` shows the five records that best answer it with their branch and date, and the pane's Knowledge section shows the graphs and the five newest records, each over the CLI's own documents and saying, on a binary without 58b, that it is too old and how to update it. Your live look in the desktop app is still to come. The track is complete, and nothing is left to build in the mod's table. With 2b the track is complete and the mod's v0.2.2 table is retired (the pre-merge docs pass, 2026-11-28); its record is [Milestone B](../assistant/mod/MILESTONES.md#milestone-b--claude-aware-of-apogee).

**One step is yours, still open from v0.2.1.** The merge ruleset that makes CI gate merges into `stable` is not in force yet (`required-checks.py --verify`, 2026-11-26 and again 2026-11-28 at v0.2.2's pre-merge docs pass: "there is no 'Stable: CI must pass' ruleset"). `lib/scripts/required-checks.py --pr 12 --apply` creates it from v0.2.1's pull request, the mod's two jobs, `what changed (mod)` and `build mod`, among its required checks ([the ROADMAP line](../assistant/cli/ROADMAP.md#v021--the-mods-cli-siblings-track-54-apogee-in-xcode-track-56-and-the-second-bug-sweep-track-57-released-2026-11-26--release-notes)).

### Ties to later releases

None now.

## Any time: maintenance

Maintenance items aren't tied to a release; any one can be picked up by name.

| Product | # | Item | Status | Waits on |
|---|---|---|---|---|
| CLI | M65 | [A Windows scaffold fits its paths before any file](cli/maintenance/a-windows-scaffold-fits-its-paths-before-any-file.md) | 🟢 | — |
| CLI | M66 | [`graph build` finds a listed tree however it is spelled](cli/maintenance/graph-build-finds-a-listed-tree-however-it-is-spelled.md) | 🟢 | — |

## Later releases

One row per release, with each track linked. Follow a link to see the items and their gates in that product's queue.

| Release | CLI | Apple apps | Mod |
|---|---|---|---|
| v0.2.3 | [Track 59, the harness server](cli/README.md#v023) (59a–59h) | — | — |
| v0.2.4 | [Track 60, one tool definition and device tools](cli/README.md#v024) (60a–60e); [track 62, the server console](cli/README.md#v024) (62a–62h); [track 63, people and access](cli/README.md#v024) (63a–63e) | [Track 7, the Mac as a client](darwin/README.md#v024) (7a–7e); [track 10, the server window and its People place](darwin/README.md#v024) (10a–10c, macOS) | — |
| v0.2.5 | — | [Track 8, iPad](darwin/README.md#v025) (8a–8c); [track 9, iPhone, the foldable and the three platforms whole](darwin/README.md#v025) (9a–9c) | — |
| v0.2.6 | [Track 61, Apogee-tuned training](cli/README.md#v026) (61a–61b) | — | — |

On 2026-11-18 (the user's call), v0.2.4 took in v0.2.6 and v0.2.7, v0.2.5 took in v0.3.0, and v0.3.1 became v0.2.6. The items kept their ids.

The design has nothing planned in a later release yet.

## The queues

| Folder | Product |
|---|---|
| [`cli/`](cli/) | **The CLI**, the harness itself: commands, backends, the TUI, `serve`, machine mode |
| `gui/` | **Every GUI app**, what binds every graphical app alike, whatever its language |
| [`darwin/`](darwin/) | **The Apple apps**, macOS, iPadOS and iOS, one Swift codebase; an item or note for one OS sits in its subfolder |
| [`mod/`](mod/) | **The mod**, the Claude plugin, driving the same binary |
| [`design/`](design/) | **The design**, the prototype every GUI app is built from (`lib/design/`) |
| `unix/` | **The Linux app**, not built yet |
| `windows/` | **The Windows app**, not built yet |

There is no Android queue yet.

## Keeping this page true

A skill or session that changes a product's index changes this page in the same pass:
- **An item is taken:** its row's Status turns 🚧 here and it joins **Being built now**, named with its product and id and linked to its document, in the same pass as its index row and its ticket's header. **Being built now** lists every 🚧 row in every queue, maintenance included, or says "nothing".
- **An item is put back** (the build stopped without shipping): its Status returns to 🟢 or 🔒, and it leaves **Being built now**.
- **An item is added:** its row goes into its release's section here, or into Later releases as a track line, with its Status. An item of the release in progress also joins **The build order** at its step.
- **An item ships:** its row leaves, here and in **The build order**, whose steps are worked out again (an item that waited only on it moves up), and the counts and "can start today" are updated.
- **An item moves:** its row moves.
- **An item is split:** its sub-items replace its row.
- **A gate changes:** the row's "Waits on" changes, and its Status with it (🔒 to 🟢 when its last gate ships); **The build order**'s steps are worked out again.
- **A release ships:** the next release becomes "in progress", and its items make up **The build order**.

Each row's Status here is its index row's Status emoji, and the index stays the authority. This page can only show what the indexes say: an item someone builds without marking it 🚧 looks idle here, so taking an item always marks it.

The docs check (the project-construction validator) catches a stale link, a stale Status, a stale **Being built now**, and a build order that is missing an item of the release in progress or puts one at the wrong step: an item waiting on no other item of the release is step 1, and any other is one step after the latest step it waits on. What it cannot judge — the counts, "can start today", a missing row in a product's section or in Later releases — the backlog skills' validation step compares with the product indexes.
