---
name: apogee-backlog-create-spike
description: Turn a spike's findings into the backlog — CLI, GUI, mod, or several queues when the split spans them; the skill resolves which and asks when it cannot — create every Jira issue in the spike's proposed split under its release's epic (a bug or upkeep under its product's maintenance epic), with the evidence baked in, placed where the user says. The findings come from the conversation (a spike just run) or from an attached/named findings write-up. Use when the user says "execute the spike", "create the documents from the spike", "turn those findings into items".
---

# Create the Backlog Issues from a Spike

A spike ends as a report: walls with evidence, measurements, a proposed split, and the user's calls. This skill is the step after — the whole split becomes real Jira issues in one pass. It is the batch analog of `/apogee-backlog-create-item`: that skill's quality bar applies **to every issue**, and this one adds what a spike-born set needs — the evidence carried in, the user's answers recorded, the gates wired between siblings, and the spike's story told in its release Epic's description. It creates **tickets, never code**: building remains `/apogee-backlog-execute-item`'s job, later, one item at a time.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

**Superpowers** ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)): a spike's conversation may have run through `superpowers:brainstorming`. Its decisions are the user's answers here, and these issues are its written design: nothing goes to `docs/superpowers/specs/`. The brainstorm ends when the issues are created and placed. Planning and building wait for `/apogee-backlog-execute-item`.

## 1. Gather the findings

The input is wherever the spike's findings live:

- **This conversation** — the usual case: the `/apogee-backlog-investigate-spike` report earlier in the chat (walls, measurements, the list of issues to create, the user's answers since). Context-only spikes are *why this skill exists*: the issues become the only durable record, so nothing from the report may be left behind in the chat.
- **An attached or named write-up** — a findings document the user attaches or points to. Read all of it before writing anything. Treat it as the report: same walls-evidence-split shape expected; where it's thinner than that, say what's missing rather than inventing it.

Either way, extract before writing: the wall list with each wall's evidence, every measurement with its number, the proposed split (items, their release or maintenance, their gates), the questions asked — and which ones the user has since answered, in the conversation or in the write-up's margins.

## 2. Confirm the split and the placement

- **The split is the contract**, but the user may have changed it since the report — fewer items, a different release (possibly via `/apogee-backlog-swap-version` first). Their latest word wins. Identity is whatever keys Jira assigns at creation, never the report's working titles or numbers. A split that spans the applications sits under the one release Epic all the same (a release holds every product's work), each item carrying its own product's `queue-*` label and the siblings gated across products with "Blocks" links.
- **Placement is the user's call**, exactly as in `/apogee-backlog-create-item`: they name the release (its Epic as the parent, and the `fix-v<x.y.z>` label) or maintenance (the product's maintenance Epic as the parent, no `fix-` label) and the rank; ask only where they genuinely haven't said.
- **Re-read the live queue first** (the open Epics and the product's pending items, as `/apogee-backlog-create-item` §1 lists): work that landed in Jira since the spike ran may already own one of the walls, and that issue is extended, not duplicated.
- **A SPEC collision found by the spike blocks the set.** If a finding needs a SPEC revision (a non-goal touched, product shape changed), that revision is settled with the user **before** the issues exist — the amendment, dated, goes in first.

## 3. Write the tickets — the spike's deltas on the quality bar

Every description follows the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format), drafted as HTML in its panel layout, and `/apogee-backlog-create-item`'s bar for each panel and section (ground in backlog/README.md, CLAUDE, SPEC and ROADMAP first; repository links as full GitHub URLs on `stable`, tickets as smart links). Draft the whole set before creating any of it, so the siblings can name one another. On top of that:

- **Evidence is baked in, with its numbers.** Each issue's **Evidence** cites the spike's concrete measurements and `file:line` evidence for the walls *it* closes — "measured, not guessed (date, method)" — so the item builds without this conversation. A measurement that shaped the design appears where it did the shaping. Evidence too long for the description (about 30,000 characters) is attached as a markdown file and named in the section.
- **Walls map to items, visibly.** Each issue says which walls it removes; a wall one root-cause fix collapses is claimed by exactly one issue, and siblings reference it by key rather than re-owning it.
- **The user's answers become dated Decision-log rows**; recommendations they let stand become `[default]` rows in Open questions with the recommendation in the Answer; genuinely user-owned questions still open become `[user]` rows that block that item's build (the issue carries `needs-decision`, and its yellow panel opens by saying a decision is needed). Nothing the spike settled is reopened — mark it `(consumed decision)` where a sibling owns it, naming the sibling.
- **Gates wire the siblings**: the split's build order becomes "Blocks" links among the new issues (real pending issues, no cycles); an item useful on its own carries no gate just to mirror the narrative.
- **One Reference pass for the set** — the spike usually found the precedents already (in-house items and seams, external prior art); cite what it found per issue in Technical approach's **Reference.** paragraph, and leave it out where there is none.

## 4. Create the set and update the docs

1. **The Epic first — it tells the spike's story.** A spike never gets an Epic of its own: its items go under their release's Epic, titled by the version alone (`v0.2.7`), which is created first when the release has none (`createJiraIssue`, type Epic; summary the version, nothing else; its description in the same coloured panels). That Epic's blue panel gains a dated section for the spike, as the ticket format's Epic bullet says (an existing Epic's description is read, changed in that text, and rebuilt whole as HTML in the panel layout, sent with `contentFormat: "html"`): when the spike ran and from what question, what it measured (the headline numbers), what already worked, how it split, and which calls are recorded in which issue. That section is what lets a future agent trust the issues without the chat. An item of the split that is a bug or upkeep goes under its product's maintenance Epic (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`) instead, with no `fix-` label, and the section names it.
2. **The issues, in build order.** One `createJiraIssue` per item under its Epic, with its type (Story, Task or Bug), its summary (the plain `<Title>`, nothing in front), its description (`contentFormat: "html"`) and its labels (`queue-<app>`; `fix-v<x.y.z>` or none for maintenance; `needs-decision` exactly where a `[user]` row exists; `split-first` where it applies), each left in `To Do`. Creating them in build order ranks them in build order; where the set must sit above or below existing work, rank it (`discover` the rank operation). Every issue and Epic created is assigned to the user ([the queue page](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped), Assignee).
3. **The second pass, once every key exists.** Add the "Blocks" links between siblings and to any existing issue the split depends on (`discover` the issue-link operation, then the `execute*` tool it names). Replace every working title in the descriptions and in the Epic's story with a smart link to the real key (each description rebuilt whole as HTML in the panel layout and sent with `editJiraIssue` and `contentFormat: "html"`; never a fragment, and never the markdown a read returns sent back, which would erase the panels).
4. **ROADMAP.md** (`lib/documentation/assistant/<app>/ROADMAP.md`): the release's section (or the maintenance section) gains one line per item, each naming its key; a new release section is introduced with the spike summarized the way the existing sections do it. Story only — no status, gate or order.
5. **SPEC.md** only per step 2's rule — the dated revision agreed with the user, nothing else.
6. **MILESTONES.md is never touched** — unless the spike itself shipped a kept probe or a milestone-recorded run, in which case that record already exists and is only cited, never written here.

## 5. Validate before reporting

By reading the created issues back (`getJiraIssue` on each, and one ordered search of each Epic used: `project = APG AND parent = <epic> ORDER BY Rank ASC`), never from memory of what was sent:

- Every issue of the split is under an Epic, the count created equals the split, and each one's parent is the Epic intended (its release's, or its product's maintenance).
- Each issue's type, summary (the plain title, nothing in front), status (`To Do`) and labels are right: its `queue-*`, its `fix-` label (or none), `needs-decision` exactly where a `[user]` row exists, flagged at the top of that ticket's yellow panel too.
- Every "Blocks" link among the siblings exists, points the right way, names a pending issue, and no cycle was made; the rank order agrees with the gates (nothing ranks above what blocks it).
- No working title or placeholder survives in a description or in the Epic's story: every sibling reference is a real key.
- Every measurement quoted in an issue appears with the same number the report gave.
- Every description came through whole (every panel's heading and every plain section, tables rendered, nothing truncated; the panels themselves checked with `getJiraIssue` with `expand: "renderedFields"` as the ticket format says, four per issue and no table inside one; the Epic's dated section in its blue panel; attachments present where the Evidence names one).
- The repository docs that changed pass the relative-link check (a throwaway script over the edited files), and each ROADMAP line names a key that exists.

## 6. Report

Tell the user: the release Epic's key (and that it was created, if it was) and every issue's key, URL, type, release label and gates, in build order; which walls each one closes; which answers were recorded as decisions, which as defaults; **every `[user]` question across the set** — those are the questions that will block builds later; which docs were updated (ROADMAP, SPEC if revised); and the validation results.
