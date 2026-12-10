---
name: apogee-backlog-swap-version
description: Slide Apogee's queued releases by one version — insert a new version target ahead of the queue (bumping later versions' `fix-v…` labels on their Jira issues and every repo doc that names them up), or remove a vacated version (sliding everything back down). Use when the user says "this goes as v0.1.X, bump the rest", "renumber the queue", or "collapse that version".
---

# Swap a version into (or out of) the Apogee backlog queue

A queued release is, in Jira, an Epic titled by its version and a label: every item planned for it sits under that Epic and carries `fix-v<x.y.z>`. Inserting a new release ahead of queued ones — or removing one — means **every pending issue at and above the affected version is relabelled by one and each affected release's Epic is retitled to its new version**, and every repository document that names those versions follows. Keys do not change, no item changes Epic, nothing is renumbered beyond the version itself, and there are no directories or track prefixes to slide (the user's call, 2026-12-10). A version is still an identity people plan against, so **this skill runs only on the user's explicit instruction**, and the result records that it happened, dated, as the user's call.

This skill slides the **queued** versions. The live version pointer the pipeline publishes from (`lib/release/VERSION`) and the in-development release's own documents are `/apogee-maintenance-update-release`'s job.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

A release usually holds several products' work under one version. Unless the user said the slide is one product's alone, it covers **every product's issues** on the affected versions and each product's docs; when they did say so, every search below gains `AND labels = queue-<app>`, and the other products' issues and docs are left exactly as they are, and said.

## 1. Ground in the live state first

Parallel sessions build and ship while you work. Before touching anything:

1. **List what is in scope, from Jira.** For each affected version, its pending issues, Epics included: `project = APG AND labels = "fix-v<x.y.z>" AND statusCategory != Done ORDER BY Rank ASC`. Write the map down (version → keys) before changing any label: once two versions' labels have been merged by a wrong-order relabel, Jira cannot tell them apart again, and this map is the only way back.
2. **Confirm nothing has shipped** under any affected version: `project = APG AND labels = "fix-v<x.y.z>" AND statusCategory = Done` returns nothing but cancelled items, and MILESTONES records nothing under it. Only forward-looking references may be bumped. A version with shipped work is never slid or reused; if one is in the way, stop and tell the user. **Done issues are never relabelled**: their label is the record of what shipped where.
3. **Know what is being built**: an affected issue that is `In Progress` belongs to its builder. Its label is still changed (the release moved under everyone), but the user is told first, since its branch and its commits name the old version.
4. **Survey the repository before replacing anything.** `grep -rln "v0\.2\.[6-9]"` (the affected range) across `lib/documentation/` lists the files in scope: each product's ROADMAP, SPEC, CLAUDE and DEVELOPER, and MILESTONES for forward-looking lines only.
5. **Survey Jira's prose too**: `project = APG AND statusCategory != Done AND text ~ "\"v0.2.7\""` for each affected version finds the descriptions, Epic stories and summaries that state a version in words. List them; each is a hand edit (§4).
6. **Bare numbers are landmines.** Never blind-replace a bare number: `\b28\b` matches the 28 in `2026-09-28` (this has caused real damage). A version is always replaced as the full, word-bounded string `v0.2.7`.

## 2. Relabel the issues — order prevents collisions

One version at a time, and each version completely before the next, working from the map of §1:

- **Insert** (releases slide up): relabel **top-down** — the highest affected version first (`fix-v0.2.8` → `fix-v0.2.9`), then the next (`7 → 8`), down to the version being vacated for the new release. Going bottom-up would pour one release's issues into the next one's label before that one had moved.
- **Remove** (releases slide down): the vacated version must already be empty of pending issues (its items shipped, were cancelled, or were moved with `/apogee-backlog-swap-item` — that happened before this skill); then relabel **bottom-up** — `fix-v0.2.8` → `fix-v0.2.7`, then `9 → 8`.

Per issue (`editJiraIssue`): read its current labels and write back the full list with the one `fix-` label replaced, every other label kept (`queue-*`, `needs-decision`, `split-first`, the migration's labels). Each affected release's Epic is retitled to its new version (its summary is the version alone; a `fix-` label it carries is replaced as its items' are); Subtasks follow their parents. Maintenance Epics are not touched. After each version, run its old label's search again: it must return no pending issue before the next version is started.

**Parents, links and rank are not touched.** A slide renames releases, their Epics with them; it never reorders work, regates it or moves it between Epics.

## 3. The scripted replace in the repository — ordered, word-bounded, case-sensitive

One Python pass over the surveyed files (each product's `assistant/<app>/{ROADMAP,SPEC,CLAUDE,DEVELOPER}.md` — the last two are usually no-ops but cheap to include; MILESTONES is hand-edited, §4). Apply replacements **in the order that prevents cascades**: descending when bumping up (`v0\.2\.8\b → v0.2.9` before `7 → 8` …), ascending when bumping down (`v0\.2\.8\b → v0.2.7` before `9 → 8`). One pattern class:

- **Version strings:** `v0\.2\.<N>\b`, case-sensitive, the leading `v` and the word boundary keeping dates and model names (`Qwen3.8-27B`) safe. Every occurrence the pass would change is a planned, queued version: the survey of §1 confirmed nothing shipped under it, and a hit inside a dated history note or a shipped record is excluded by hand.

`lib/documentation/backlog/README.md` stays out of the pass: its versions are examples in query text, not the queue.

## 4. What the script cannot do — the judgment edits

- **Narratives that the renumber makes false.** Any "asked for … for vX" or "took the slot freed by …" story — in ROADMAP, SPEC, or an Epic's description — must be re-read after the pass and rewritten to stay true (e.g. "planned as v0.2.7; became v0.2.8 the same day when X took v0.2.7 — nothing has shipped under either").
- **Jira's prose**, at the hits §1 listed: a release Epic's story that names a version (its summary was retitled in §2), an issue description that states its version as a fact (Background, Out of scope, Links). Each description is read (the connector returns markdown, its panels flattened to their headings), changed in that text, then rebuilt whole as HTML in the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format)'s panel layout and sent with `editJiraIssue` and `contentFormat: "html"` (the markdown sent back would erase the panels); `getJiraIssue` with `expand: "renderedFields"` shows the panels took. Each affected Epic's description also **records the renumber itself**, dated: that the releases vA–vB became vA+1–vB+1 (or the reverse), labels and documents together, the user's call.
- **The new release (insert direction)** exists in Jira once something carries its label: this skill creates no issues. It gains its ROADMAP section at the right spot (below), and its items are `/apogee-backlog-create-item`'s or `/apogee-backlog-create-spike`'s job, or arrive by `/apogee-backlog-swap-item`.
- **ROADMAP:** insert the new release's section at its release-order position (or remove the vacated one's), telling its story and naming its items by key when it has any; the scripted pass already bumped the surviving section headers. Story only — no status, gate or order.
- **MILESTONES is edited only where it references pending work** — forward-looking lines like "planned for v0.2.7" or a shipped spike's description of its pending split. Shipped history is never rewritten beyond those references.
- **SPEC** usually needs only what the script already did (targeted-version mentions in scope bullets). Read its diff and confirm it is exactly that.

## 5. Validate before reporting

By reading back (a throwaway script for the repository, searches for Jira), never by eye or from memory:

- **Each version holds what the map says it should**: for every affected version, the pending issues under its new label are exactly the keys the map of §1 listed under its old one — same count, same keys. The vacated version's label (insert direction) returns no pending issue until the new release's items are created; the removed version's label returns none at all.
- **Nothing else moved**: no `Done` issue changed labels; no issue lost a non-`fix-` label; parents, links and rank order within each release are as they were (the ordered search per release lists the same keys in the same order as the map).
- **No issue carries two `fix-` labels** and none in scope lost its only one.
- **Jira's prose is true**: the text search for each old version, among pending issues, returns only deliberate dated history.
- **The repository**: the relative-link check passes over every edited doc; stray-reference greps for the old version strings return only shipped history and dated notes; each ROADMAP release section names items whose `fix-` label is that release.

If an edit to a repository file fails because a parallel session touched it, re-read the live region and re-anchor — never force the stale version over it. In Jira, re-read an issue's labels immediately before writing them back.

## 6. Report

Tell the user: the version mapping (old → new, per release) with how many issues each relabel moved, by key; the Epics retitled and whose stories now record the renumber; how many files the scripted pass touched, and every hand edit (especially rewritten narratives, in the repository and in Jira); what changed in MILESTONES/SPEC and why it was only that; anything left alone on purpose (another product's share, `Done` issues, an `In Progress` item whose builder must be told); and the validation results. If the swap was the insert direction and the new release has no issues yet, say so — authoring them is `/apogee-backlog-create-item`'s job, not this skill's.
