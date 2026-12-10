---
name: apogee-backlog-execute-group
description: Execute an entire backlog group unsupervised — given a group (a release, or a product's maintenance; the skill resolves which application and asks when it cannot), read every item's Jira issue, gather all blocking user input up front, then build each item serially to the full docs-first bar, committing once per shipped item. Use when the user names a group to run ("execute v0.1.3", "run the maintenance table", "work the whole group").
---

# Execute a Backlog Group

The group is one of two things in Jira: **a release** (every pending item under its Epic, the same items its `fix-v<x.y.z>` label finds), or **a product's maintenance** (every pending item under that product's maintenance Epic). This skill runs **every item in that group, serially, without supervision** — the user states the group and walks away. Each item individually gets the full `/apogee-backlog-execute-item` treatment (that skill's process is the per-item law: docs loaded, open questions resolved, built to its Testing and acceptance criteria, verified, shipped through the Documentation and Status flow). What this skill adds is the batch contract: all reading and all questions **up front**, autonomous problem-solving **in the middle**, and a **commit per shipped item** at each boundary.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

## 1. Read everything first, ask everything first

1. Load the working process per `/apogee-backlog-execute-item` step 1 (CLAUDE.md fully, SPEC, ROADMAP, DEVELOPER as needed) and [backlog/README.md](../../../lib/documentation/backlog/README.md). A group that spans products loads each product's contributor docs.
2. **List the group, in build order.** A release: `project = APG AND issuetype != Epic AND labels = "fix-v0.2.6" AND statusCategory != Done ORDER BY Rank ASC`. A product's maintenance: the same with `parent = <its maintenance Epic>` in place of the label. Add `AND labels = queue-<app>` when the user meant one product's share.
3. **Read every issue in the group before building anything** (`getJiraIssue`: the full description and the links). The run's order is rank order with the gates honored, by the [What is ready for work](../../../lib/documentation/backlog/README.md#what-is-ready-for-work) rule applied as the run goes: an item becomes ready when what blocks it is Done, and the items earlier in the run are what make it so. Marked out of the run at the start, and said: an item whose "is blocked by" chain leaves the group and is not Done; an item carrying `split-first` (grooming it is `/apogee-backlog-execute-item`'s step, with the user); an item already `In Progress` (another session's).
4. **Resolve every blocking call now.** Collect the `[user]` rows of every Open questions table across *all* the group's issues (the `needs-decision` label finds them, and each such ticket's yellow panel opens by saying so; the tables are the authority) and ask them together (AskUserQuestion), before the first line of code — mid-run there is no user. Each answer is written into its issue at once: a dated Decision-log row, the question out of the table, `needs-decision` and the yellow panel's opening line off with the last `[user]` row (the description rebuilt whole as HTML in the panel layout, as `/apogee-backlog-execute-item` §4 says). `[default]` rows are taken as their Answer states and recorded the same way (Whose call: `default`). An unanswered `[user]` call drops only its own item (and its dependents) from the run, and the drop is announced in the plan, not discovered at item seven.
5. Check `git status` and what is being built now (`project = APG AND status = "In Progress"`): this skill assumes it owns the checkout — commits punctuate the run — so a dirty tree or another session mid-item on the same checkout means stop and tell the user before starting.

## 2. The serial loop

For each item, in order:

1. **Claim it first**: re-read the issue (it may have been taken or changed since step 1), then transition it to `In Progress` (`transitionJiraIssue`) before anything else. Build **per its ticket** — constraints, technical approach, testing, acceptance criteria, real-weights rules where they apply — and verify (`lib/scripts/cicd.sh --test` before anything is called done).
2. Ship the repository half of the Documentation and Status flow: MILESTONES entry (naming the key); ROADMAP's line for the item moved out of pending; codebase maps updated; SPEC only on a real shape change.
   Superpowers works inside each item exactly as `/apogee-backlog-execute-item` step 5 says ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)). The group command answers its waits in advance:
   - The plan is self-reviewed, and the method is `subagent-driven-development` (or `executing-plans` without a subagent tool).
   - The worktree is consented to and based on the release branch.
   - Finishing's answer is the squash landing: `git merge --squash <item-branch>` onto the release branch, which becomes the one commit below. Then the worktree is removed and its branch deleted with `git branch -D`, both sanctioned here.
   - A failing baseline, `systematic-debugging`'s third failed fix, or a ruling that would reverse a `[user]` decision takes the stuck-item path (§4).
   - Superpowers' `.superpowers/` workspace is git-ignored and goes with its worktree. The run never `rm -rf`s it.
3. **Commit — this skill's own authorization, and only here.** Exactly one commit per shipped item, at its boundary, never a push:

   ```
   git add -A
   git commit -m "<branch> : <Title>" -m "APG-<n>"
   ```

   `<branch>` is the current branch name (`git branch --show-current` — on the `v0.1.3` branch, `v0.1.3`), whatever the group is. `<Title>` is the issue's summary (the plain title), title-cased, with known acronyms fully uppercased, matching the existing history's convention: `Sampling profiles` → `v0.1.3 : Sampling Profiles`, `CLI busy line` → `v0.1.3 : CLI Busy Line`, `GGUF header cache` → `v0.1.3 : GGUF Header Cache`. The body names the item's key, its identity in commits. Session-level attribution trailers follow the session's own rules; the subject line is exactly this form. Outside this skill, committing stays the user's move — one group run grants one commit per item it ships, nothing more.
4. **Close it in Jira, after the commit exists**: a comment on the issue naming the MILESTONES entry and the commit (`addOrEditJiraIssueComment`), then the transition to `Done`. The issue is never deleted. Nothing else needs editing for the gates: an item that waited only on this one is now ready by the rule, because its blocker is Done. The Epic is left alone: a release's Epic moves to `Done` when the release ships, and a maintenance Epic never does.

## 3. Needing to ask for a dangerous operation means rethink

This skill runs for hours under permissions set wide open precisely so nothing waits on a prompt — which makes the rule here absolute: **a step that would warrant a permission ask for a dangerous operation is a step you do not take.** Not silently on the bypass's back (wide permissions are there so safe work flows, never as consent to danger), and not by stopping to ask (there is nobody to answer, and the ask itself is the signal). Wanting to reach for one means the approach is wrong — stop, rethink, and find the route that doesn't need it. There always is one: build in the build tree, probe in the scratchpad's sandbox, work forward instead of destroying backward.

The classes that trigger the rethink, concretely:

- **Destructive filesystem operations** outside the build tree and the session scratchpad — any `rm -rf` of source, documents, or anything untracked.
- **Destructive git** beyond this skill's two sanctioned acts (below): no `reset --hard`, no `clean -fd`, no history rewriting, and **never any push** — force or otherwise.
- **Destructive Jira**: no issue, comment or link is deleted, and nothing outside the group is transitioned, relabelled or re-ranked. The run's Jira writes are its own items' transitions, comments and description edits (answers, decisions), and nothing else.
- **Real user state**: `~/.apogee` (any channel's root), the model store, credentials, keychains — probes run against a temp `APOGEE_HOME` under the scratchpad, always. A build installed for the user to try goes on [the dev channel](../../../lib/documentation/assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel) (`make -C lib/src/cli install MODE=dev`), never the release `apogee`, the user's production install.
- **The machine outside the repo**: installs, system or shell config edits, launch agents, network side effects beyond what a documented test already does.
- **Repository settings**: `required-checks.py --apply` and anything like it stays the user's move, whatever the pipeline docs say about when it is needed — note it in the report instead.

The two sanctioned exceptions, already scoped by this skill: the per-item `git add -A; git commit` at each boundary, and the stuck-item revert of the **working tree** to the last commit boundary — at a boundary, for a recorded reason, nothing beyond the tree. If an item genuinely cannot be built without an operation on the list above, it is a stuck item by definition: revert, record *what it would have needed and why* on the issue, skip its dependents, continue — the ask you wanted to make becomes a line in the final report, where there is a user to read it.

## 4. Unsupervised means unsupervised

This skill is chosen precisely when successive items should complete with nobody watching:

- **Issues are yours to solve.** A failing test, a surprising seam, a ticket ambiguity — debug it, consult the references the ticket cites, re-read the assistant docs, adapt. Never stop to ask what step 1 could have asked.
- **Unforeseen judgment calls** get the most conservative choice consistent with SPEC and the invariants, recorded as a dated Decision-log row in the item's issue *before* it ships (so the decision lands in the MILESTONES record), and flagged in the final report for veto.
- **A genuinely stuck item** — not buildable to its acceptance criteria after real effort — does not ship broken and does not poison the run: revert the working tree to the last commit boundary (the previous item's commit), move the issue back to `To Do` with a comment saying what blocked it and what was left, and a dated Decision-log row in its description saying the same; skip anything it blocks, and continue with the rest. The run ends with the truth, not with a plausible-looking pile.
- **If the Atlassian server fails mid-run**, the run stops at that boundary: the item in hand is not shipped half-recorded (a commit with no `Done`, or a `Done` with no commit, is the state to avoid — finish the pair if the commit already exists and the server answers on one retry, otherwise stop and say exactly which issue is in which state).
- Report outcomes faithfully at each boundary line of the final report: tests that passed, families skipped and said, anything deferred.

## 5. End of the run

- A release whose last item is Done is **not** a release: the roll (VERSION bump, ROADMAP state swap) is `/apogee-maintenance-update-release`'s job, on the user's word, after the pre-merge docs pass (`/apogee-maintenance-update-documents`), following the release's own steps (`lib/documentation/assistant/cli/DEVELOPER.md` → What you actually do).
- **Read the group back** — the run made transitions and commits in pairs, and the read proves they stayed paired: every shipped item is `Done` with its comment naming a commit that exists (`git log`); nothing the run claimed is still `In Progress`; every skipped or stuck item is `To Do` with its reason on the issue; no Epic was moved by the run (a release's closes when the release ships, a maintenance Epic never). The repository docs that changed pass the relative-link check, and no MILESTONES or ROADMAP line names a key that does not exist.

## 6. Report

One report for the whole run: per item, by key — shipped with its commit subject and verification result, or skipped with why (unanswered call, out-of-group gate, `split-first`, stuck with what the issue's comment says — including an item parked because it would have needed a dangerous operation, with the operation and the why); every decision made autonomously, gathered for veto; the group's final state (what is left in it, from the search); and what remains the user's (the release roll, pushes, anything skipped).
