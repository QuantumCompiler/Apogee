# Backlog

The work queue, seen one release at a time. This page is the **overview**: what is being built right now, and what each release plans across every product, with every item linked to its document. Each product's own index (its `README.md`, linked below) stays the **authority** on its rows, ids, gates and format. This page mirrors it and is updated in the same pass. The [documentation router](../CLAUDE.md) says which product a change belongs to.

## v0.2.4, the release in progress

The branch is `v0.2.4`; the last published release is [v0.2.3](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.3), released 2026-12-05.

**Being built now:** nothing. No item in any queue is marked in progress (🚧).

**Still to build: 38 items.**
- **The CLI:** 24. Track 60, one tool definition and device tools (60a–60e); track 62, the server console (62a–62h); track 63, people and access (63a–63g); and track 65, the browser UI's CLI siblings (65a–65d).
- **The Apple apps:** 8. Track 7, the Mac as a client (7a–7e), and track 10, the server window and its People place (10a–10c, macOS).
- **The mod:** 5. Track 3, Apogee in the browser (3a–3e).
- **The design:** 1. Track 2, the browser UI's screens (2a).

Outside the release, no maintenance item is waiting in any queue.

**No decision of yours blocks an item.**

**Can start today** (nothing gates them): CLI 60a, 62a, 62c, 62f, 62g, 62h, 63a and 65a–65d; the Apple apps' 7a and 10a; the mod's 3a; and the design's 2a. The writer half of CLI [63g](cli/v0.2.4/private-at-every-writer.md) may start today too: its gate, CLI 63b, holds only its training half.

### The build order

Every item planned for this release, across every product, in the order the work has to happen. **Step** 1 waits on nothing still pending, so it can start now; an item in step 2 waits on something in step 1, and so on. Items in the same step can be built side by side. Within a step the rows run CLI, Apple apps, mod, design (the apps are the CLI's clients), each in its own index's build order.

| Step | Product | # | Item | Status | Waits on |
|---|---|---|---|---|---|
| 1 | CLI | 60a | [One tool definition](cli/v0.2.4/one-tool-definition.md) | 🟢 | — |
| 1 | CLI | 62a | [serve status: what the running server is doing, readable over pipes](cli/v0.2.4/serve-status-and-runtime-record.md) | 🟢 | — |
| 1 | CLI | 62c | [How the server connects, kept in the config](cli/v0.2.4/serve-section-in-config.md) | 🟢 | — |
| 1 | CLI | 62f | [The audit log: who changed, approved or used what](cli/v0.2.4/audit-log.md) | 🟢 | — |
| 1 | CLI | 62g | [Administering is local, plus the devices you mark](cli/v0.2.4/administering-local-and-marked-devices.md) | 🟢 | — |
| 1 | CLI | 62h | [What a local admin screen reads](cli/v0.2.4/local-admin-reads.md) | 🟢 | — |
| 1 | CLI | 63a | [People on one server](cli/v0.2.4/people-on-one-server.md) | 🟢 | — |
| 1 | CLI | 65a | [An empty store is a document](cli/v0.2.4/empty-stores-are-documents.md) | 🟢 | — |
| 1 | CLI | 65b | [`models status` states its roles as data](cli/v0.2.4/models-status-roles-as-data.md) | 🟢 | — |
| 1 | CLI | 65c | [A pipeline writes its events beside its manifest](cli/v0.2.4/pipeline-events-file.md) | 🟢 | — |
| 1 | CLI | 65d | [Promote and rollback answer in JSON](cli/v0.2.4/promote-and-rollback-answer-in-json.md) | 🟢 | — |
| 1 | Apple apps | 7a | [The app's connection: local or your server](darwin/v0.2.4/app-connection-local-or-server.md) | 🟢 | — |
| 1 | Apple apps | 10a | [Design the server window](darwin/macos/v0.2.4/design-the-server-window.md) | 🟢 | — |
| 1 | Mod | 3a | [The web server](mod/v0.2.4/web-server.md) | 🟢 | — |
| 1 | Design | 2a | [The browser UI's screens](design/v0.2.4/browser-ui-screens.md) | 🟢 | — |
| 2 | CLI | 60b | [Device tools: a connected desktop offers its own files and shell](cli/v0.2.4/device-tools.md) | 🔒 | CLI 60a |
| 2 | CLI | 60c | [An app's own tools, on every door](cli/v0.2.4/app-tools-on-every-door.md) | 🔒 | CLI 60a |
| 2 | CLI | 62b | [Reload a running server, and show what it serves against what is on disk](cli/v0.2.4/serve-reload-and-served-vs-disk.md) | 🔒 | CLI 62a |
| 2 | CLI | 62d | [The server as a background service on the Mac](cli/v0.2.4/serve-as-a-background-service.md) | 🔒 | CLI 62a, CLI 62c |
| 2 | CLI | 62e | [Connections and activity per credential](cli/v0.2.4/connections-and-activity.md) | 🔒 | CLI 62a |
| 2 | CLI | 63b | [Sessions, attachments, recall and the task ledger carry their person](cli/v0.2.4/sessions-and-tasks-have-a-person.md) | 🔒 | CLI 63a |
| 2 | CLI | 63c | [What each person may use: allowances, whose keys pay, and usage](cli/v0.2.4/allowances-keys-and-usage.md) | 🔒 | CLI 63a |
| 2 | CLI | 63d | [Consent goes to the session's person](cli/v0.2.4/consent-goes-to-its-person.md) | 🔒 | CLI 63a |
| 2 | CLI | 63e | [Tasks per person: a queue, not a refusal](cli/v0.2.4/task-slots-per-person.md) | 🔒 | CLI 63a |
| 2 | Apple apps | 7c | [Every place works against a server](darwin/v0.2.4/every-place-against-a-server.md) | 🔒 | Apple apps 7a |
| 2 | Apple apps | 7d | [ApogeeKit: the client core as a Swift package](darwin/v0.2.4/apogeekit-swift-package.md) | 🔒 | Apple apps 7a |
| 2 | Apple apps | 10b | [The server window: administering this Mac's server](darwin/macos/v0.2.4/server-window.md) | 🔒 | Apple apps 10a, CLI 62a, CLI 62c, CLI 62h |
| 2 | Mod | 3b | [The browser UI at parity](mod/v0.2.4/web-ui-at-parity.md) | 🔒 | Mod 3a, Design 2a |
| 2 | Mod | 3d | [The mod launches it](mod/v0.2.4/web-launched-from-the-mod.md) | 🔒 | Mod 3a |
| 3 | CLI | 60d | [Building an app on Apogee: the guide and the compatibility promise](cli/v0.2.4/building-an-app-on-apogee.md) | 🔒 | CLI 60c, Apple apps 7d |
| 3 | CLI | 63f | [Notes, decisions and collections: personal by default, shared libraries handed out per person](cli/v0.2.4/notes-knowledge-and-collections-per-person.md) | 🔒 | CLI 63b |
| 3 | CLI | 63g | [Private at every writer, and training reads only the owner's chats](cli/v0.2.4/private-at-every-writer.md) (the writer half carries no gate) | 🔒 | CLI 63b |
| 3 | Apple apps | 7b | [The Mac offers its own files and shell to a server session](darwin/macos/v0.2.4/mac-offers-its-files-and-shell.md) | 🔒 | Apple apps 7a, CLI 60b |
| 3 | Apple apps | 7e | [Maintaining ApogeeKit](darwin/v0.2.4/maintaining-apogeekit.md) | 🔒 | Apple apps 7d |
| 3 | Apple apps | 10c | [People in the server window](darwin/macos/v0.2.4/people-screens.md) | 🔒 | Apple apps 10b, CLI 63a, CLI 63c |
| 3 | Mod | 3c | [Actions and live training](mod/v0.2.4/web-actions-and-live-training.md) | 🔒 | Mod 3b |
| 3 | Mod | 3e | [The richer views](mod/v0.2.4/web-richer-views.md) | 🔒 | Mod 3b |
| 4 | CLI | 60e | [Maintaining the app integration](cli/v0.2.4/maintaining-the-app-integration.md) | 🔒 | CLI 60d |

Maintenance items are outside this order: they belong to no release (see [Any time: maintenance](#any-time-maintenance)).

### The CLI ([queue](cli/README.md#v024))

**Track 60, one tool definition and device tools:** one description of every tool that every door speaks (60a), a connected desktop's own files and shell as tools (60b), an app's own tools on every door (60c), and the guide and promise for building an app on Apogee (60d) made a standing rule (60e). **Track 62, the server console:** what a running server is doing (62a), reloading it (62b), how it connects kept in the config (62c), a background service on the Mac (62d), connections per credential (62e), the audit log (62f), administering kept local plus the devices you mark (62g), and what a local admin screen reads (62h). **Track 63, people and access:** an owner and members on one server (63a), sessions, attachments, recall and task ledgers carrying their person (63b), allowances and whose keys pay (63c), consent going to the session's person (63d), task slots per person (63e), notes, decisions and collections per person with shared libraries handed out (63f), and every personal file written private with training reading only the owner's chats (63g); 63f and 63g came from 63b's split on 2026-12-05. **Track 65, the browser UI's CLI siblings:** four gaps in the documents the mod's browser UI reads (65a–65d); none gates the mod.

### The Apple apps ([queue](darwin/README.md#v024))

**Track 7, the Mac as a client:** the app's connection, local or your server (7a); the Mac offering its own files and shell to a server session (7b); every place working against a server (7c); ApogeeKit, the client core as a Swift package (7d), and its upkeep (7e). **Track 10, the server window:** drawn first in the design app (10a), then built (10b) and given its People place (10c), on the Mac that serves.

### The mod ([queue](mod/README.md#v024))

**Track 3, Apogee in the browser:** the mod's own web server on `127.0.0.1` (3a), the browser UI at parity with the pane (3b, once the design's 2a draws it), actions and live training (3c), `/apogee web` launching it (3d), and the richer views (3e).

### The design ([queue](design/README.md#v024))

**Track 2, the browser UI's screens:** every page the mod's 3b and 3e build, drawn first (2a).

**The merge gates hold.** The "Stable: CI must pass" ruleset is in force: `lib/scripts/required-checks.py --verify` exited 0 on 2026-12-05 at the roll to v0.2.4 (the 17 checks v0.2.3's #14 passed, no bypass, the branch up to date).

### Ties to later releases

One item of the Apple apps' v0.2.5 waits on this release: [their 8a](darwin/README.md#v025), the app's code building for iPhone and iPad, on their 7a.

## Any time: maintenance

Maintenance items aren't tied to a release; any one can be picked up by name.

| Product | # | Item | Status | Waits on |
|---|---|---|---|---|

## Later releases

One row per release, with each track linked. Follow a link to see the items and their gates in that product's queue.

| Release | CLI | Apple apps | Mod |
|---|---|---|---|
| v0.2.5 | — | [Track 8, iPad](darwin/README.md#v025) (8a–8c); [track 9, iPhone, the foldable and the three platforms whole](darwin/README.md#v025) (9a–9c) | — |
| v0.2.6 | [Track 61, Apogee-tuned training](cli/README.md#v026) (61a–61b) | — | — |

On 2026-11-18 (the user's call), v0.2.4 took in v0.2.6 and v0.2.7, v0.2.5 took in v0.3.0, and v0.3.1 became v0.2.6. The items kept their ids.

The design has nothing planned after v0.2.4 yet.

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
