---
name: apogee-maintenance-update-release
description: Advance or correct Apogee's live release version — bump the version pointer the pipeline publishes from and reconcile every document that names the in-development release, so code, CI and docs agree on one number. Use at a release boundary or on a version change ("bump the version", "open v0.1.X", "roll the release", "this branch ships as vX.Y.Z").
---

# Update the release version and its documents

Apogee's live version is stated in more than one place, and the pipeline trusts them: **`lib/release/VERSION`** names the release CI publishes (a merged PR that changed the CLI publishes via *tag and release* under exactly this name — and one that forgot to bump it would merge and publish nothing, which the workflow guards against), **`lib/src/cli/CMakeLists.txt`** carries the binary's own `VERSION` (what `apogee check` prints), the work branch is named for the release, and the documents narrate it. This skill is the one pass that moves that number — forward at a release boundary, or sideways when the user re-targets the in-development version — and reconciles everything that names it. It changes **state about the release, never the release itself**: publishing is CI's job on the merged PR, and the notes are `/apogee-maintenance-summarize-release`'s.

## 0. Which applications?

A release is repo-wide: the version pointer, the pipeline and the publishing law live in the CLI's docs (`lib/documentation/assistant/cli/`), and every application contributes its own story from its own folders (`lib/documentation/{assistant,adrs,reference}/<app>/`, `<app>` one of `cli`, `darwin`, `mod` or `design`), written `<app>` where a step applies per application. The work queue is not in the repository: it is the Jira space `APG`, read with the Atlassian MCP server as [`backlog/README.md`](../../../lib/documentation/backlog/README.md) says (cloudId `quantumcompiler.atlassian.net`; a product is its `queue-<app>` label, a release its `fix-v<x.y.z>` label). If the server is missing or refuses, stop and tell the user. Walk the repo-wide machinery once, then each application's boards that the release touched. If the user's asked-for scope is unclear, ask with AskUserQuestion rather than guessing.

## 1. Ground in the live state first

1. `git status` and the current branch; the latest *published* release (`gh release list`, or ROADMAP's Shipped sections); the current `lib/release/VERSION` and the `VERSION` line in `lib/src/cli/CMakeLists.txt`. If those two already disagree, say so before anything else — that is a bug to fix, not to roll over.
2. Confirm the direction with what the user said: **a boundary roll** (the in-progress release is done; open the next) or **a re-target** (the same in-development work ships under a different number). The steps below are the boundary roll; a re-target is the same sweep with no shipped/next section swap.
3. Parallel sessions ship while you work: re-read the live ROADMAP (and ask Jira again rather than trusting an earlier answer), and re-anchor any edit that fails.

## 2. The gate: is the release actually done?

At a boundary roll, the shipping version must hold **nothing pending in Jira**: `project = APG AND labels = "fix-v<x.y.z>" AND statusCategory != Done` returns no issue — every item shipped (Done, in MILESTONES), cancelled, or deliberately moved to another release. Issues still listed mean the roll waits, or the user moves them (`/apogee-backlog-swap-item` to another release, or the whole-queue slide via `/apogee-backlog-swap-version`) — ask, never relabel items on your own initiative. Likewise the shipped version's MILESTONES record and ROADMAP board should exist and read complete; gaps are reported, not papered over.

**The carried model lists are checked against their vendors** (ADR 0009 (`lib/documentation/adrs/<app>/built-in-model-lists.md`)). Apogee carries a model list for each vendor CLI whose own list does not name every model it takes, in `lib/src/cli/source/data/backends/model_roster.cpp`:
- Claude Code's is Anthropic's published model ids, since that CLI prints no list;
- the Gemini CLI's is its own aliases, which its list (fetched from 0.70.0) leaves out.

Before a boundary roll, read each list's source, named in the DEVELOPER.md recipe (`lib/documentation/assistant/<app>/DEVELOPER.md#updating-a-carried-model-list`), against the table and its `…Reviewed` date. A model the vendor has added or retired is a gate finding. Report it with the rows that would change. The update is a code change made by that recipe, in its own commit, before the roll and on the user's word; this skill doesn't make it. A list that is current is reported current, with its reviewed date.

## 3. The sweep — every carrier of the live number

In one pass, oldest-truth first:

1. **`lib/release/VERSION`** — the new number, bare (`0.1.4`), no `v`.
2. **`lib/src/cli/CMakeLists.txt`** — the project `VERSION` line, kept byte-equal in meaning with the file above. And **the Claude Code plugin's two manifests** (since 2026-11-28, the mod's 2a) — `version` in `lib/src/mod/claude-code/.claude-plugin/plugin.json` and in `lib/src/mod/claude-code/dev/.claude-plugin/plugin.json`, the same bare number: the mod's check (`tests/claude-code/`) holds both to `lib/release/VERSION`, and `changed.sh mod` runs it on the bump.
3. **ROADMAP.md** — the finished release's `### v0.1.<n>` section moves from **In progress** to **Shipped releases** (release date and `[release notes](…/releases/tag/v0.1.<n>)` link in its header, checkboxes resolved — unfinished lines move with their items, they don't vanish); the next release's **Up next** section is promoted to **In progress**.
4. **The backlog: nothing** — the queue is Jira (the user's call, 2026-12-10), so a roll relabels nothing in the repository's backlog, and [`backlog/README.md`](../../../lib/documentation/backlog/README.md) is not edited. Nothing changes in Jira either: the shipped release's issues are already Done under their `fix-` label, and the next release's are already there under theirs, which makes them the bare-"Continue" queue. **In Jira, the roll closes one epic and opens another**: the shipped release's epic (titled by its version, `v0.1.<n>`) moves to `Done` with a comment naming the release notes, and if the new in-development version has no epic yet, one is created, titled by the version alone ([How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped)). The maintenance epics are never closed.
5. **Root `README.md`** — the status paragraph ("… are out, and `v0.1.<n>` is in development on its branch") gains the shipped release in its list and names the new in-development version.
6. **The rest by survey, not memory:** grep the old number across `lib/documentation`, `README.md`, `lib/scripts` and `.github` and judge each hit — **live-state mentions** (in-development wording, install/CI references to the current version) update; **historical mentions** (MILESTONES records, Shipped sections, dated decisions, dated notes naming *future* versions) stay exactly as written. A release's membership is its `fix-` label in Jira, which this sweep never touches.

Never blind-replace the bare number: `0.1.3` lives inside dates, decisions and shipped records. Every hit is judged, then edited as a longer exact string.

## 4. What this skill never does

- **Never publishes, tags, or pushes** — the pipeline releases on the merged PR; branch creation for the new version is the user's move (say that it's next, don't do it).
- **Never writes MILESTONES' shipped record or the release notes** — the ship flow and `/apogee-maintenance-summarize-release` own those; this skill only verifies they exist at a boundary.
- **Never renumbers queued future versions** — sliding v0.1.5→v0.1.6 targets is `/apogee-backlog-swap-version`.
- **Never rewrites history** — a shipped section, record, or dated decision keeps its numbers forever.

## 5. Validate before reporting

Scripted, never by eye:

- `lib/release/VERSION` == CMakeLists' `VERSION` == ROADMAP's **In progress** header — one number, three places — and the Claude Code plugin's two manifests' `version` say it too (`node --test tests/claude-code/` in `lib/src/mod` checks them). The pending items ROADMAP's In progress section names carry that release's `fix-` label in Jira.
- The old number survives only in historical contexts (Shipped sections, MILESTONES, dated decisions) — grep and judge every remaining hit.
- The full link sweep passes (the two illustrative MILESTONES lines are known false positives), and no link points into a deleted backlog path.

## 6. Report

Tell the user: old number → new number and which kind of roll it was; every file touched; the state swap in ROADMAP (what moved to Shipped, what became In progress); what the gate found (issues still pending in Jira, missing records) and how it was resolved or why it blocks; what remains theirs — creating the new branch, merging the PR that makes CI publish, and the release notes.
