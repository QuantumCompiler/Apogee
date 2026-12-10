---
name: apogee-backlog-swap-item
description: Move an Apogee backlog item in Jira — a release to maintenance, maintenance back into a release, or release to release — by changing its parent epic, its `fix-` label and its rank, keeping its key, and sweeping every repo doc that names where it sits. Also covers a cross-queue move — an item re-homed across any two of the products — relabelled for the destination with both products' docs swept. Use when the user says "move M4 into v0.1.3", "move 1d into maintenance", "re-home this item into the GUI queue".
---

# Swap a backlog item between releases, maintenance or queues

Where an item sits in the queue is carried by three Jira fields, never by its identity: its **parent Epic** (its release's, or its product's maintenance Epic), its **`fix-v<x.y.z>` label** (the same release as that Epic; none under a maintenance Epic) and its **rank** (its place in the build order). Moving an item therefore changes those fields and nothing else: **its key never changes**, nothing is renumbered, no other item slides, and no file moves (the user's call, 2026-12-10: the markdown backlog's re-identification, gap-closing and `git mv` are gone with it). What remains deliberate is the placement itself, so **this skill runs only on the user's explicit instruction**, and the result records the move, dated, as the user's call.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

## 1. Ground in the live state first

Parallel sessions build and ship while you work:

1. **Read the moving issue now** (`getJiraIssue`): its status, labels, parent, links and description. A `Done` issue is history and is not moved. Moving an `In Progress` item changes the ground under its builder: flag it to the user first, and do it only on their word.
2. **Read the destination**: the pending items of the destination Epic in rank order, the release's or the product's maintenance (`project = APG AND parent = APG-<n> AND statusCategory != Done ORDER BY Rank ASC`), so the rank the user asked for can be expressed as "before" or "after" a named issue.
3. **Survey the repository's mentions before editing**: grep the item's key (`APG-<n>` as a whole word, so `APG-1` does not match `APG-12`) and, for an item migrated from the markdown backlog, its old id as its `backlog-` label gives it (`backlog-cli-66h` is `CLI-66h`), across `lib/documentation/`. List the hits; each is edited as a targeted string.
4. **Bare old ids are landmines.** `M3`/`M4` match the **M3 Max chip** in MILESTONES' performance records; bare numbers match dates (`\b28\b` hits `2026-09-28`) and model names (`27B`). Never blind-replace — an occurrence is replaced as part of a longer exact string, or hand-verified first.

## 2. What changes — the destination decides

- **Into a release:** its parent becomes that release's Epic (titled by the version; created first when the release has none), and it gains that release's `fix-v<x.y.z>` label, replacing any other `fix-` label it carried.
- **Into maintenance:** its parent becomes its product's maintenance Epic (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), and its `fix-` label comes off with none replacing it.
- **Release to release:** its parent becomes the destination release's Epic, and its `fix-` label follows.
- **Across products:** its `queue-*` label becomes the destination's, and a maintenance item moves under that product's maintenance Epic (a release's item stays under its release's Epic, which holds every product's work). Its summary is the plain title and does not change; a migrated item's old-id label (`backlog-cli-66h`) **stays as it is**, because SPEC, ROADMAP and MILESTONES cite that id. Its Constraints, Technical approach and Testing were written against the old product's invariants: re-read them against the destination's contributor docs and say what no longer holds, rather than moving a ticket that now misdescribes its work.
- **Rank:** it ranks where the user said (before or after a named item, first or last in its release). With no position given, it ranks last among the destination's pending items.
- **Gates travel with the issue.** "Blocks" links are untouched by a move. But the move can make one absurd: an item now planned for an earlier release than something that blocks it, or ranked above its own blocker. Find these (read the item's links and each other end's `fix-` label) and raise each with the user — the fix is their call (move the blocker too, drop the gate, or leave the item where it was), never a silent link edit.

## 3. The move mechanics

All of a piece:

1. **The labels and the parent** (`editJiraIssue`): write back the item's full label list with the one change made (the `fix-` label swapped, removed or added; the `queue-*` label on a cross-product move), every other label kept (`needs-decision`, `split-first`, the migration's `backlog-…` labels), and set the new parent Epic. An item with Subtasks carries them along: each Subtask's `fix-` and `queue-*` labels follow the parent's.
2. **The rank** (`discover` the rank operation, then the `execute*` tool it names): before or after the issue the destination's ordered search named.
3. **The issue's own record**: the description's **Decision log** gains a dated row — the move, from where to where, whose call ("the user") — and any line in the description that states the old release or maintenance home as a fact (Background in the blue panel, Out of scope and Links in the purple one) is rewritten; the changes are made in the text a read returns (markdown, its panels flattened to their headings), and the whole description is then rebuilt as HTML in the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format)'s panel layout and sent (`editJiraIssue` with `contentFormat: "html"`), never a fragment and never that markdown sent back, which would erase the panels. A comment on the issue says the same in one line, so the move shows in its history.
4. **The Epics' stories**: where a release Epic's description tells how a theme split and names this item, the source Epic's gains a dated sentence that the item left and where to, and the destination's that it arrived (each Epic's description read, changed and rebuilt whole as HTML, the same way). A source release Epic left with no pending items is said in the report and left open: it moves to Done when its release ships, and a maintenance Epic never does.
5. **ROADMAP** (`lib/documentation/assistant/<app>/ROADMAP.md`): the item's line moves between sections (a release ↔ the maintenance section), restyled to the destination's line conventions, still naming the same key; on a cross-product move it leaves one product's ROADMAP and joins the other's. Story only — no status, gate or order.
6. **SPEC and the other docs** that name the item's release as a plan ("lands in v0.2.6") are corrected at the surveyed hits. **MILESTONES** changes only if it carries a forward-looking reference to the item's release (rare); shipped history is never rewritten.

## 4. Validate before reporting

By reading back, never from memory of what was sent:

- The issue (`getJiraIssue`): the same key; the right parent; exactly the labels intended — one `fix-` label or none, the right `queue-*`, every unrelated label still there; its status unchanged by the move; its links unchanged; the Decision-log row and the comment present; the description whole, its panels intact (`getJiraIssue` with `expand: "renderedFields"` shows them).
- The destination's ordered search shows it at the position the user gave; the source's ordered search no longer shows it.
- No gate was left absurd without the user having ruled on it: for each "is blocked by", the blocker is not planned for a later release than the item, nor ranked below it.
- Subtasks, if any, carry the parent's labels.
- The repository: the relative-link check passes over every edited doc; the stale greps come back clean — the key appears under its new release's section and not its old one, and no doc still states the old placement except inside deliberate dated history.

If an edit to a repository file fails because a parallel session touched it, re-read the live region and re-anchor — never force the stale version over it. The same holds in Jira: re-read the issue before writing its description or labels back.

## 5. Report

Tell the user: the key and its title; what changed (release label old → new, Epic old → new, product if it moved, where it ranks now); the gates that the move strained and what was decided about each; every file touched (ROADMAP, SPEC, others) and the Epics whose stories were updated; the dated notes recorded; anything deliberately untouched (an `In Progress` item, MILESTONES' shipped history, a migrated item's old-id label); and the validation results.
