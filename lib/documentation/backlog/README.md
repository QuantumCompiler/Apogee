# Backlog

The work queue, seen one release at a time. This page is the **overview**: what is being built right now, and what each release plans across every product, with every item linked to its document. Each product's own index (its `README.md`, linked below) stays the **authority** on its rows, ids, gates and format. This page mirrors it and is updated in the same pass. The [documentation router](../CLAUDE.md) says which product a change belongs to.

## v0.2.3, the release in progress

The branch is `v0.2.3`; the last published release is [v0.2.2](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.2), released 2026-11-29.

**Being built now:** nothing. No item in any queue is marked in progress (🚧).

**Still to build: nothing.** Every item of v0.2.3 has shipped, and its pre-merge docs pass retired the CLI's v0.2.3 table on 2026-11-30; the release waits on its pull request.
- **The CLI:** none left. Track 59, the harness server, shipped whole: [CLI 59h](../assistant/cli/MILESTONES.md#2026-11-30--structured-output-on-every-door-backlog-item-59h-every-door-holds-an-answer-to-a-schema-and-refuses-one-it-cannot), structured output on every door, was the last, on 2026-11-30.
- **The Apple apps:** none in this release; their next is v0.2.4.
- **The mod:** none in this release; nothing is queued after v0.2.2 yet.
- **The design:** none planned yet.

Outside the release, no maintenance item is waiting: the last, the CLI's M66, shipped 2026-11-29 ([Milestone AE](../assistant/cli/MILESTONES.md#2026-11-29--graph-build-finds-a-listed-tree-however-it-is-spelled-maintenance-item-m66-graph-build-finds-a-listed-tree-however-it-is-spelled)), specced the same day from v0.2.2's [pull-request run](../assistant/cli/MILESTONES.md#2026-11-29--v022s-pull-request-run-one-rendering-fix-and-the-tests-held-to-every-build) with its sibling M65, which shipped 2026-11-29 too; the Apple apps have none.

**No decision of yours blocks an item.** CLI 59d's, training and the other long verbs from a paired device, was answered 2026-11-29 ("Yes, door only"), and 59d shipped with it.

**Can start today** (nothing gates it): nothing in v0.2.3, which has no item left to build; no maintenance item is left. [CLI 59h](../assistant/cli/MILESTONES.md#2026-11-30--structured-output-on-every-door-backlog-item-59h-every-door-holds-an-answer-to-a-schema-and-refuses-one-it-cannot), structured output on every door, shipped 2026-11-30; it gated nothing. [CLI 59g](../assistant/cli/MILESTONES.md#2026-11-30--capability-discovery-backlog-item-59g-an-app-asks-once-what-its-scope-lets-it-use), what may I use, shipped 2026-11-30 and took its gate off the CLI's 60d (v0.2.4), which now waits on 60c and the Apple apps' 7d. [CLI 59f](../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves), paired apps each held to a scope, shipped 2026-11-30 and released 59g, and in v0.2.4 the CLI's 62h and 63a, and took its gate off 60c and 62e. [CLI 59a](../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), paired devices, shipped 2026-11-29 and released 59b, 59d and 59f; [CLI 59b](../assistant/cli/MILESTONES.md#2026-11-29--machine-mode-over-the-network-backlog-item-59b-one-protocol-two-transports), the machine mode over the network, shipped the same day and released 59e. [CLI 59c](../assistant/cli/MILESTONES.md#2026-11-29--many-sessions-at-once-backlog-item-59c-the-server-runs-many-sessions-at-once), many sessions at once, shipped the same day; it gated nothing. [CLI 59d](../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands), reads and commands over the network, shipped 2026-11-30 and released the Apple apps' 7a and the CLI's 62g (v0.2.4). [CLI 59e](../assistant/cli/MILESTONES.md#2026-11-30--tasks-outlive-the-connection-backlog-item-59e-a-task-runs-on-the-server-whatever-becomes-of-the-connection), tasks that outlive the connection, shipped 2026-11-30 and took its gate off the Apple apps' 7c, which now waits on their 7a alone.

### The build order

Every item planned for this release, across every product, in the order the work has to happen. **Every one has shipped**: the table stays empty until the release roll makes v0.2.4 the release in progress and fills it with v0.2.4's items. **Step** 1 waits on nothing still pending, so it can start now; an item in step 2 waits on something in step 1, and so on. Items in the same step can be built side by side. Within a step the rows run CLI, Apple apps, mod, design (the apps are the CLI's clients), each in its own index's build order.

| Step | Product | # | Item | Status | Waits on |
|---|---|---|---|---|---|

Maintenance items are outside this order: they belong to no release (see [Any time: maintenance](#any-time-maintenance)).

### The CLI ([queue](cli/README.md#index))

**Track 59, the harness server:** `apogee serve` grows from a model server into the harness server for the person's own paired devices and apps, an add-on, never the only way Apogee runs. Devices pair with a one-time code for a per-device token over TLS (59a, shipped 2026-11-29); the stdio machine mode travels over an authenticated WebSocket with a replay cursor (59b, shipped 2026-11-29: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-29--machine-mode-over-the-network-backlog-item-59b-one-protocol-two-transports)); the server runs many sessions at once, a lane per loaded model (59c, shipped 2026-11-29: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-29--many-sessions-at-once-backlog-item-59c-the-server-runs-many-sessions-at-once)); a paired device runs any command the person may run, long ones as jobs (59d, shipped 2026-11-30: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands)); a task outlives the connection that started it (59e, shipped 2026-11-30: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-30--tasks-outlive-the-connection-backlog-item-59e-a-task-runs-on-the-server-whatever-becomes-of-the-connection)); other apps pair like devices, each held to a scope the person approves (59f, shipped 2026-11-30: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves)), and ask once what that scope lets them use (59g, shipped 2026-11-30: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-30--capability-discovery-backlog-item-59g-an-app-asks-once-what-its-scope-lets-it-use)); and every door takes a JSON Schema for its answer (59h, shipped 2026-11-30: [Milestone AU](../assistant/cli/MILESTONES.md#2026-11-30--structured-output-on-every-door-backlog-item-59h-every-door-holds-an-answer-to-a-schema-and-refuses-one-it-cannot)). Nothing is left to build in v0.2.3.

**The merge gates hold.** The "Stable: CI must pass" ruleset, the user's step open since v0.2.1, is in force: `lib/scripts/required-checks.py --verify` exited 0 on 2026-11-30 (17 checks from v0.2.2's #13, no bypass, the branch up to date), so v0.2.3's pull request is the first merge it gates.

### Ties to later releases

No item of the Apple apps' v0.2.4 waits on this release any more: their 7c, every place working against a server, waited on CLI 59e, which shipped 2026-11-30, and now waits on their 7a alone. [Their 7a](darwin/README.md#v024), the app's connection to your server, waited on CLI 59d and is ready since it shipped 2026-11-30.

## Any time: maintenance

Maintenance items aren't tied to a release; any one can be picked up by name.

| Product | # | Item | Status | Waits on |
|---|---|---|---|---|

## Later releases

One row per release, with each track linked. Follow a link to see the items and their gates in that product's queue.

| Release | CLI | Apple apps | Mod |
|---|---|---|---|
| v0.2.4 | [Track 60, one tool definition and device tools](cli/README.md#v024) (60a–60e); [track 62, the server console](cli/README.md#v024) (62a–62h); [track 63, people and access](cli/README.md#v024) (63a–63e); [track 65, the browser UI's CLI siblings](cli/README.md#v024) (65a–65d) | [Track 7, the Mac as a client](darwin/README.md#v024) (7a–7e); [track 10, the server window and its People place](darwin/README.md#v024) (10a–10c, macOS) | [Track 3, Apogee in the browser](mod/README.md#v024) (3a–3e) |
| v0.2.5 | — | [Track 8, iPad](darwin/README.md#v025) (8a–8c); [track 9, iPhone, the foldable and the three platforms whole](darwin/README.md#v025) (9a–9c) | — |
| v0.2.6 | [Track 61, Apogee-tuned training](cli/README.md#v026) (61a–61b) | — | — |

On 2026-11-18 (the user's call), v0.2.4 took in v0.2.6 and v0.2.7, v0.2.5 took in v0.3.0, and v0.3.1 became v0.2.6. The items kept their ids.

The design's next is v0.2.4: [track 2, the browser UI's screens](design/README.md#v024) (2a), which the mod's 3b waits on.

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
