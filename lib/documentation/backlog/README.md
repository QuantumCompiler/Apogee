# Backlog

The work queue, seen one release at a time. This page is the **overview**: what is being built right now, and what each release plans across every product, with every item linked to its document. Each product's own index (its `README.md`, linked below) stays the **authority** on its rows, ids, gates and format. This page mirrors it and is updated in the same pass. The [documentation router](../CLAUDE.md) says which product a change belongs to.

## v0.2.6, the release in progress

The branch is `v0.2.6`; the last published release is [v0.2.5](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.5), released 2026-12-10.

**Being built now:** nothing. No item in any queue is marked in progress (🚧).

**Still to build: 10 items.**
- **The CLI:** 10. Track 66, one executable (66b–66k; 66a cancelled).
- **The Apple apps:** none in this release; their next is v0.3.0.
- **The mod:** none in this release; nothing is queued after v0.2.4 yet.
- **The design:** none planned yet.

Outside the release, no maintenance item is waiting in any queue.

**One decision of yours is open in this release:** [CLI 66g](cli/v0.2.6/bundled-python-packages.md)'s, whether the Python packages ship inside one large executable or as Apogee's own runtime packs. It blocks 66g alone. Five items are split first, groomed into their sub-items before anyone builds them: [CLI 66c](cli/v0.2.6/media-in-process.md), [66d](cli/v0.2.6/pdfs-in-process.md), [66e](cli/v0.2.6/git-in-process.md), [66g](cli/v0.2.6/bundled-python-packages.md) and [66k](cli/v0.2.6/small-libraries-first-party.md). The other open `[user]` call, [Apple apps 8c](darwin/v0.3.0/iphone-and-ipad-distribution.md)'s (join or use the Apple Developer Program, or install by personal sideloading), belongs to v0.3.0.

**Can start today** (nothing gates it): the CLI's 66f, a Python runtime carried in Apogee; 66h, the rule: no external dependencies, MIT kept; and 66i, every dependency's source in the repo.

### The build order

Every item planned for this release, across every product, in the order the work has to happen. **Step** 1 waits on nothing still pending, so it can start now; an item in step 2 waits on something in step 1, and so on. Items in the same step can be built side by side. Within a step the rows run CLI, Apple apps, mod, design (the apps are the CLI's clients), each in its own index's build order.

| Step | Product | # | Item | Status | Waits on |
|---|---|---|---|---|---|
| 1 | CLI | 66f | [A Python runtime carried in Apogee](cli/v0.2.6/bundled-python-runtime.md) | 🟢 | — |
| 1 | CLI | 66h | [The rule: no external dependencies, MIT kept](cli/v0.2.6/the-no-external-dependencies-rule.md) | 🟢 | — |
| 1 | CLI | 66i | [Every dependency's source lives in the repo](cli/v0.2.6/dependency-sources-in-the-repo.md) | 🟢 | — |
| 2 | CLI | 66b | [Linux ships alone too](cli/v0.2.6/linux-ships-alone.md) | 🔒 | CLI 66i |
| 2 | CLI | 66c | [Media in-process, no ffmpeg](cli/v0.2.6/media-in-process.md) (split first) | 🔒 | CLI 66h |
| 2 | CLI | 66d | [PDFs read in-process by Apogee's own text extractor](cli/v0.2.6/pdfs-in-process.md) (split first) | 🔒 | CLI 66h |
| 2 | CLI | 66e | [git read in-process by Apogee's own reader](cli/v0.2.6/git-in-process.md) (split first) | 🔒 | CLI 66h |
| 2 | CLI | 66g | [The requirement sets come from Apogee](cli/v0.2.6/bundled-python-packages.md) (split first) | 🔒 | CLI 66f |
| 2 | CLI | 66j | [The exceptions list: the only outside programs](cli/v0.2.6/the-exceptions-list.md) | 🔒 | CLI 66h |
| 2 | CLI | 66k | [The small libraries become Apogee's own](cli/v0.2.6/small-libraries-first-party.md) (split first) | 🔒 | CLI 66h |

Maintenance items are outside this order: they belong to no release (see [Any time: maintenance](#any-time-maintenance)).

### The CLI ([queue](cli/README.md#v026))

**Track 66, one executable** (rewritten 2026-12-09 from the no-external-dependencies spike, the user's calls): Apogee stays MIT and depends on nothing outside itself. The rule, its licence allowlist and the notices `apogee licenses` prints (66h); every dependency's source in the repository, so a clean checkout builds offline (66i), and Linux shipping alone on it (66b); media, PDFs and git read in-process by Apogee's own code (66c–66e); the Python runtime and packages carried by Apogee, never fetched from the internet (66f, 66g); the exceptions list, the only outside programs Apogee may start (66j); and the small libraries made Apogee's own (66k). 66a, the GPLv3 relicensing, was cancelled.

**The merge gates hold.** The "Stable: CI must pass" ruleset is in force: `lib/scripts/required-checks.py --verify` exited 0 on 2026-12-10 at the roll to v0.2.6 (the 17 checks v0.2.5's #16 passed, no bypass, the branch up to date).

### Ties to later releases

No item of a later release waits on this one, and nothing here waits on a later one: the Apple apps' v0.3.0 (tracks 8 and 9) waits on nothing in v0.2.6.

## Any time: maintenance

Maintenance items aren't tied to a release; any one can be picked up by name.

| Product | # | Item | Status | Waits on |
|---|---|---|---|---|

## Later releases

One row per release, with each track linked. Follow a link to see the items and their gates in that product's queue.

| Release | CLI | Apple apps | Mod |
|---|---|---|---|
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
