---
name: apogee-backlog-execute-call-resolution
description: Resolve every open call in a backlog group's Jira issues (each one's Open questions table), one by one — the user answers the user-owned calls, confirms or vetoes the recorded defaults, and each answer lands in its issue as a dated Decision-log row with its consequences propagated, so the group builds later with nothing left to ask. Use when the user points at a group ("resolve the open calls in v0.2.0", "groom maintenance's calls", "groom the GUI backlog") — resolving which application's queue is meant, and asking when it cannot.
---

# Resolve a Group's Open Calls

A backlog group (a release's items, a product's maintenance, or one product's whole queue) builds fastest when nothing in it is still a question. This skill is the standalone grooming pass: walk every issue in the group, surface every row of its **Open questions** table, and resolve them **one by one** — each answer recorded where it belongs *before* the next question is asked. It changes tickets, never code: `/apogee-backlog-execute-item` and `/apogee-backlog-execute-group` still do the building; after this pass, their ask-everything-first steps find nothing left to ask.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

## 1. Ground and inventory

1. **Name the group as a search.** A release is its Epic, and its label finds the same items (`project = APG AND labels = "fix-v0.2.6" AND statusCategory != Done ORDER BY Rank ASC`); a product's maintenance is its maintenance Epic (`project = APG AND parent = <its maintenance Epic> AND statusCategory != Done ORDER BY Rank ASC`); a product is its `queue-*` label. Add `AND labels = queue-<app>` when the user meant one product's share. Epics are not items: they hold no Open questions table.
2. **Re-read the live state.** Parallel sessions take and ship items. An issue that is `In Progress` belongs to its builder, so its calls are **skipped and said**; an issue that went `Done` since the user spoke is out of the group.
3. Read **every issue in the group** (`getJiraIssue`, the full description), in rank order, and build the inventory: for each one, its Open questions rows by their Status tag — `[user]` (blocks the build), `[default]` (agent-decidable, the default in its Answer, veto-able), `(consumed decision)` (owned elsewhere — verify the owning issue is still pending; if it is Done, repoint the Answer to its MILESTONES record, that's the whole resolution). The label is a shortcut, not the inventory: `needs-decision` finds the `[user]` calls, but `[default]` rows sit in issues without it, and an issue whose label and table disagree is itself a finding to fix.
4. Show the user the map before the first question: how many calls, which issues (by key and title), which are user-owned — so they know the size of the sitting before it starts.

## 2. Resolve, one by one, in build order

Work through the issues in rank order, and within an issue top to bottom. **An answer is recorded before the next question is asked** — the tickets are never left holding a batch of unwritten decisions.

- **`[user]` calls get full attention, one at a time:** one AskUserQuestion each, phrased in plain architecture language — what the call decides, what each option costs, and the ticket's recommendation (when it has one) as the first, recommended option. No jargon, no stacking three decisions into one question.
- **`[default]` calls are confirm-or-veto, batched lightly:** up to four per AskUserQuestion round, each with "take the default (recommended)" first and the default's own wording (its Answer cell) shown. A veto becomes the user's call, recorded as such; a confirmation locks the default.
- **A call that evidence has mooted** (the feature shipped differently, the dependency vanished) is not asked — it is removed with a dated Decision-log row explaining why, and said in the report.
- **"Skip" is a real answer:** a call the user declines to decide stays open, stays tagged, keeps its `needs-decision` label, and is listed in the report as still blocking — never silently dropped, never guessed instead.

## 3. Record each resolution completely

Per answer, in the issue, immediately. The description is edited as a whole: read the current one (`getJiraIssue`), make the changes below in that text, and write the full description back (`editJiraIssue`) — never a fragment, and never a copy read before another session's edit.

1. **Decision log** gains the dated row — the question and the choice in its Decision cell, whose call it was in Whose call (`the user`, or `default` for a default confirmed; the Date column carries the day).
2. **The row leaves the Open questions table** (a table left empty keeps one row, `None open`).
3. **Consequences propagate**: any constraint, Technical approach line, Testing line or acceptance criterion that branched on the call is rewritten to its decided form (the house precedent: when the config-format comments call landed on JSONC, the editor contract, migration golden, template line and acceptance criteria all flipped to the decided shape in the same pass — a decision recorded but not propagated is drift wearing a date). A decision another issue consumes is carried into that issue's `(consumed decision)` row too.
4. **The label comes down with the last `[user]` row**: when the table holds no `[user]` question any more, remove `needs-decision` from the issue's labels (write back the full label list without it); while one remains, the label stays. This is what makes the item [ready](../../../lib/documentation/backlog/README.md#what-is-ready-for-work).
5. **The flags come down elsewhere**: a ROADMAP line or an Epic's description that told of the call as open is updated to say it was answered, with the date — the "**was answered the same day**" phrasing is the house style. An answer that changes what must be built first is a new or removed "Blocks" link, made in the same pass; an answer that moves the item to another release is a changed parent Epic and `fix-` label.

## 4. Validate and report

- Read every issue of the group back: no `[user]` Status cells remain except the deliberate skips; no `[default]` rows remain except those skipped or deliberately left for build time (say which and why); every answered question has its Decision-log row.
- Labels agree with tables: `project = APG AND labels = needs-decision AND statusCategory != Done`, narrowed to the group, returns exactly the issues that still hold a `[user]` row.
- Nothing tore: each edited description still has every section of the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format), and any repository doc that changed passes the relative-link check.
- Report: every call asked and its answer, one line each; the decisions recorded per issue, by key; the consequences that were propagated; the skips (`In Progress` issues, declined calls) with what still blocks what; and the group's state now — ideally "nothing in this group waits on a question."
