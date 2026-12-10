# Backlog

The work queue, seen one release at a time. This page is the **overview**: what is being built right now, and what each release plans across every product, with every item linked to its document. Each product's own index (its `README.md`, linked below) stays the **authority** on its rows, ids, gates and format. This page mirrors it and is updated in the same pass. The [documentation router](../CLAUDE.md) says which product a change belongs to.

## v0.2.5, the release in progress

The branch is `v0.2.5`; the last published release is [v0.2.4](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.4), released 2026-12-09.

**Being built now:** nothing.

**Still to build: nothing.** Every v0.2.5 item has shipped, and its pre-merge docs pass retired the CLI's v0.2.5 table on 2026-12-09; the release waits on its pull request.
- **The CLI:** none left. Track 61, Apogee-tuned training, shipped whole: 61a and 61b shipped 2026-12-09 ([Milestone Z](../assistant/cli/MILESTONES.md#2026-12-09--sessions-as-training-data-backlog-item-61a-apogees-own-sessions-as-training-data), [Milestone Z](../assistant/cli/MILESTONES.md#2026-12-09--apogee-tuning-regime-backlog-item-61b-an-apogee-tuning-regime-and-its-eval)). Its next is v0.2.6.
- **The Apple apps:** none in this release; their next is v0.3.0.
- **The mod:** none in this release; nothing is queued after v0.2.4 yet.
- **The design:** none planned yet.

Outside the release, no maintenance item is waiting in any queue.

**No decision of yours blocks an item in this release.** Two `[user]` calls are open in later releases: [CLI 66g](cli/v0.2.6/bundled-python-packages.md)'s (the Python packages inside one large executable, or as Apogee's own runtime packs), in v0.2.6, and [Apple apps 8c](darwin/v0.3.0/iphone-and-ipad-distribution.md)'s (join or use the Apple Developer Program, or install by personal sideloading), in v0.3.0.

**Can start today** (nothing gates it): nothing in v0.2.5, which has no item left to build; no maintenance item is waiting. The next queued work is the CLI's v0.2.6 (track 66) and the Apple apps' v0.3.0.

### The build order

Every item planned for this release, across every product, in the order the work has to happen. **Every one has shipped**: the table stays empty until the release roll makes v0.2.6 the release in progress and fills it with v0.2.6's items. **Step** 1 waits on nothing still pending, so it can start now; an item in step 2 waits on something in step 1, and so on. Items in the same step can be built side by side. Within a step the rows run CLI, Apple apps, mod, design (the apps are the CLI's clients), each in its own index's build order.

| Step | Product | # | Item | Status | Waits on |
|---|---|---|---|---|---|

Maintenance items are outside this order: they belong to no release (see [Any time: maintenance](#any-time-maintenance)).

### The CLI ([queue](cli/README.md#index))

**Track 61, Apogee-tuned training, complete:** a tuning regime with a step-level protocol eval, scored on the parsed call against held-out sessions, its promotion held by that gate (61b, shipped 2026-12-09, [Milestone Z](../assistant/cli/MILESTONES.md#2026-12-09--apogee-tuning-regime-backlog-item-61b-an-apogee-tuning-regime-and-its-eval)). Its dataset shipped first: Apogee's own sessions, named or as a collection, exported opt-in as step records and preference pairs with private chats never included and secrets scrubbed, staged and reviewed before any trainer sees them (61a, shipped 2026-12-09, [Milestone Z](../assistant/cli/MILESTONES.md#2026-12-09--sessions-as-training-data-backlog-item-61a-apogees-own-sessions-as-training-data)). **Nothing is left to build here**: the record is [Milestone Z](../assistant/cli/MILESTONES.md#milestone-z--the-training-track) (61).

**The merge gates hold.** The "Stable: CI must pass" ruleset is in force: `lib/scripts/required-checks.py --verify` exited 0 on 2026-12-09 at the roll to v0.2.5 (the 17 checks v0.2.4's #15 passed, no bypass, the branch up to date).

### Ties to later releases

No item of a later release waits on this one, and nothing here waits on a later one: the CLI's v0.2.6 (track 66) and the Apple apps' v0.3.0 (tracks 8 and 9) wait on nothing in v0.2.5, and track 61 shipped without waiting for the Apple platforms (their v0.3.0 apps' sessions join the training record once they ship).

## Any time: maintenance

Maintenance items aren't tied to a release; any one can be picked up by name.

| Product | # | Item | Status | Waits on |
|---|---|---|---|---|

## Later releases

One row per release, with each track linked. Follow a link to see the items and their gates in that product's queue.

| Release | CLI | Apple apps | Mod |
|---|---|---|---|
| v0.2.6 | [Track 66, one executable](cli/README.md#v026) (66b–66k; 66a cancelled), rewritten 2026-12-09: no external dependencies, MIT kept | — | — |
| v0.3.0 | — | [Track 8, iPad, and track 9, iPhone, the foldable and the three platforms whole](darwin/README.md#v030) (8a–8c, 9a–9c) | — |

On 2026-11-18 (the user's call), v0.2.4 took in v0.2.6 and v0.2.7, v0.2.5 took in v0.3.0, and v0.3.1 became v0.2.6. The items kept their ids. On 2026-12-09 (the user's call), the Apple apps' v0.2.5 became v0.3.0, the CLI's v0.2.6 (track 61) became v0.2.5, and its v0.2.7 (track 66) became v0.2.6; the items kept their ids and gates, and nothing had shipped under any of them. On 2026-12-09 (the user's call, from the no-external-dependencies spike), track 66 was rewritten: Apogee stays MIT, 66a (the GPLv3 relicensing) was cancelled, 66c–66e became Apogee's own code, and 66h–66k were added.

The design has nothing planned yet, and the mod nothing after v0.2.4.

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
