---
name: apogee-backlog-execute-group
description: Execute an entire backlog table unsupervised — given a group (a CLI table, the GUI index, or a track; the skill resolves which application and asks when it cannot), read every item document, gather all blocking user input up front, then build each item serially to the full docs-first bar, committing once per shipped item. Use when the user names a group to run ("execute v0.1.3", "run the maintenance table", "work the whole group").
---

# Execute a Backlog Group

The group is one home's index table: a version, `maintenance`, `architecture`, the GUI index, or a named track within it. This skill runs **every item in that table, serially, without supervision** — the user states the group and walks away. Each item individually gets the full `/apogee-backlog-execute-item` treatment (that skill's process is the per-item law: docs loaded, open questions resolved, built to its Testing and acceptance criteria, verified, shipped through the Documentation and Status flow). What this skill adds is the batch contract: all reading and all questions **up front**, autonomous problem-solving **in the middle**, and a **commit per shipped item** at each boundary.

## 0. Which application?

Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,backlog,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, with an item for one OS under `darwin/macos/`, `darwin/ipados/` or `darwin/ios/`, and what binds every GUI app under `gui/`), **`mod`** (the Claude plugin), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from). `unix/` and `windows/` hold the apps not yet built. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** An id or table names its queue — the CLI's version tables (`v0.1.<x>`, `v0.2.0`) with their numeric tracks (`52a`) and the standing `M<n>`/`A<n>` queues; the GUI's and the mod's indexes with their lettered tracks. A named document resolves by which backlog holds it. A bare version can mean any queue — they all carry work per release.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans queues gets cross-queue siblings, gated both ways.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads from the chosen application's folders, written `<app>`: its backlog index (`lib/documentation/backlog/<app>/README.md`) is the authority on that queue's tables, numbering, document format and link depths, and its contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first) carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name.

## 1. Read everything first, ask everything first

1. Load the working process per `/apogee-backlog-execute-item` step 1 (CLAUDE.md fully, SPEC, ROADMAP, DEVELOPER as needed) and the backlog README (`lib/documentation/backlog/<app>/README.md`).
2. **Read every document in the group's table before building anything.** The run's order is the table's build order with gates honored; an item whose gate chain leaves the group and is not shipped is marked out of the run at the start, and said.
3. **Resolve every blocking call now.** Collect the `[user]` rows of every Open questions table across *all* the group's documents and ask them together (AskUserQuestion), before the first line of code — mid-run there is no user. `[default]` rows are taken as their Answer states and recorded as dated Decision-log rows in their documents. An unanswered `[user]` call drops only its own item (and its dependents) from the run, and the drop is announced in the plan, not discovered at item seven.
4. Check `git status` and the index's 🚧 marks: this skill assumes it owns the checkout — commits punctuate the run — so another session mid-item on the same checkout means stop and tell the user before starting.

## 2. The serial loop

For each item, in order:

1. Mark its row 🚧 (and its header's Status, and its row and **Being built now** in [the release overview](../../../lib/documentation/backlog/README.md#keeping-this-page-true)), build **per its document** — constraints, technical approach, testing, acceptance criteria, real-weights rules where they apply — and verify (`lib/scripts/cicd.sh --test` before anything is called done).
2. Ship it through the Documentation and Status flow: MILESTONES entry; the document deleted with its index row (and any other item's gate this satisfied, updated in its row and its header's Blocked by); ROADMAP line checked/moved; codebase maps updated; SPEC only on a real shape change.
   The row leaves [the release overview](../../../lib/documentation/backlog/README.md#keeping-this-page-true) in the same change, with its counts, "can start today", the gates it satisfied and **The build order**'s steps.
   Superpowers works inside each item exactly as `/apogee-backlog-execute-item` step 5 says ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)). The group command answers its waits in advance:
   - The plan is self-reviewed, and the method is `subagent-driven-development` (or `executing-plans` without a subagent tool).
   - The worktree is consented to and based on the release branch.
   - Finishing's answer is the squash landing: `git merge --squash <item-branch>` onto the release branch, which becomes the one commit below. Then the worktree is removed and its branch deleted with `git branch -D`, both sanctioned here.
   - A failing baseline, `systematic-debugging`'s third failed fix, or a ruling that would reverse a `[user]` decision takes the stuck-item path (§4).
   - Superpowers' `.superpowers/` workspace is git-ignored and goes with its worktree. The run never `rm -rf`s it.
3. **Commit — this skill's own authorization, and only here.** Exactly one commit per shipped item, at its boundary, never a push:

   ```
   git add -A
   git commit -m "<branch> : <Title>"
   ```

   `<branch>` is the current branch name (`git branch --show-current` — on the `v0.1.3` branch, `v0.1.3`), whatever the group is. `<Title>` is the item's document filename, kebab-case split into words and title-cased, with known acronyms fully uppercased, matching the existing history's convention: `sampling-profiles` → `v0.1.3 : Sampling Profiles`, `cli-busy-line` → `v0.1.3 : CLI Busy Line`, `gguf-header-cache` → `v0.1.3 : GGUF Header Cache`. Session-level attribution trailers follow the session's own rules; the subject line is exactly this form. Outside this skill, committing stays the user's move — one group run grants one commit per item it ships, nothing more.

## 3. Needing to ask for a dangerous operation means rethink

This skill runs for hours under permissions set wide open precisely so nothing waits on a prompt — which makes the rule here absolute: **a step that would warrant a permission ask for a dangerous operation is a step you do not take.** Not silently on the bypass's back (wide permissions are there so safe work flows, never as consent to danger), and not by stopping to ask (there is nobody to answer, and the ask itself is the signal). Wanting to reach for one means the approach is wrong — stop, rethink, and find the route that doesn't need it. There always is one: build in the build tree, probe in the scratchpad's sandbox, work forward instead of destroying backward.

The classes that trigger the rethink, concretely:

- **Destructive filesystem operations** outside the build tree and the session scratchpad — any `rm -rf` of source, documents, or anything untracked; deleting is the Documentation flow's scoped per-file act, never a sweep.
- **Destructive git** beyond this skill's two sanctioned acts (below): no `reset --hard`, no `clean -fd`, no history rewriting, and **never any push** — force or otherwise.
- **Real user state**: `~/.apogee` (any channel's root), the model store, credentials, keychains — probes run against a temp `APOGEE_HOME` under the scratchpad, always. A build installed for the user to try goes on [the dev channel](../../../lib/documentation/assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel) (`make -C lib/src/cli install MODE=dev`), never the release `apogee`, the user's production install.
- **The machine outside the repo**: installs, system or shell config edits, launch agents, network side effects beyond what a documented test already does.
- **Repository settings**: `required-checks.py --apply` and anything like it stays the user's move, whatever the pipeline docs say about when it is needed — note it in the report instead.

The two sanctioned exceptions, already scoped by this skill: the per-item `git add -A; git commit` at each boundary, and the stuck-item revert of the **working tree** to the last commit boundary — at a boundary, for a recorded reason, nothing beyond the tree. If an item genuinely cannot be built without an operation on the list above, it is a stuck item by definition: revert, record *what it would have needed and why* in the item's blocking note, skip its dependents, continue — the ask you wanted to make becomes a line in the final report, where there is a user to read it.

## 4. Unsupervised means unsupervised

This skill is chosen precisely when successive items should complete with nobody watching:

- **Issues are yours to solve.** A failing test, a surprising seam, a doc ambiguity — debug it, consult the references the document cites, re-read the assistant docs, adapt. Never stop to ask what step 1 could have asked.
- **Unforeseen judgment calls** get the most conservative choice consistent with SPEC and the invariants, recorded as a dated Decision-log row in the item's ticket *before* it ships (so the decision lands in the MILESTONES record), and flagged in the final report for veto.
- **A genuinely stuck item** — not buildable to its acceptance criteria after real effort — does not ship broken and does not poison the run: revert the working tree to the last commit boundary (the previous item's commit), restore the item's row, its header's Status and its overview row from 🚧 (it leaves **Being built now**), with a dated Decision-log row in its ticket saying what blocked it, skip anything gated on it, and continue with the rest. The run ends with the truth, not with a plausible-looking pile.
- Report outcomes faithfully at each boundary line of the final report: tests that passed, families skipped and said, anything deferred.

## 5. End of the run

- A version table that empties is **not** a release: the emptied table stays in the index until the pre-merge docs pass retires it (`/apogee-maintenance-update-documents`), and the roll (VERSION bump, ROADMAP state swap) is `/apogee-maintenance-update-release`'s job, on the user's word, and making the overview's next release "in progress" follows the release's own steps (`lib/documentation/assistant/cli/DEVELOPER.md` → What you actually do, step 5). Maintenance and Architecture tables persist empty — they are permanent fixtures.
- Run the standard index validation (rows ↔ docs, sequences, gates, links, and the release overview against the index: its rows, statuses, **Being built now** and **The build order**) — the run deleted rows and documents in step pairs, and the sweep proves it stayed consistent.

## 6. Report

One report for the whole run: per item — shipped with its commit subject and verification result, or skipped with why (unanswered call, out-of-group gate, stuck with the blocking note's location — including an item parked because it would have needed a dangerous operation, with the operation and the why); every decision made autonomously, gathered for veto; the group's final state; and what remains the user's (the release roll, pushes, anything skipped).
