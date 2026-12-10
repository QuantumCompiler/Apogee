---
name: apogee-backlog-execute-item
description: Take the next recommended Apogee backlog item (or a named one) — CLI, GUI or mod — and work it per that application's docs-first process; the skill resolves which queue is meant and asks when it cannot. Use when the user says "take the next backlog item", "continue", "work the queue", "next item", or names a specific backlog item (a Jira key) to implement.
---

# Work an Apogee Backlog Item

Apogee is built docs-first: every work item is an issue in the Jira space APG, written as a ticket, and an agent builds **straight from that ticket**. This skill is the procedure for taking one.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

## 1. Load the working process first

Before touching the queue, read the contributor docs in `lib/documentation/assistant/<app>/` — they are the source of truth and override anything remembered from prior sessions:

1. `CLAUDE.md` (`lib/documentation/assistant/<app>/CLAUDE.md`) — **read fully**: the working process, adopted invariants, Code Style (the home's own hard rules), and the Documentation and Status flow that defines "done".
2. `SPEC.md` (`lib/documentation/assistant/<app>/SPEC.md`) — product shape, non-goals, principles.
3. `ROADMAP.md` (`lib/documentation/assistant/<app>/ROADMAP.md`) — release context: each release's story and its items by key.
4. `DEVELOPER.md` (`lib/documentation/assistant/<app>/DEVELOPER.md`) — architecture reference, as needed while building.

## 2. Pick the item

Read [backlog/README.md](../../../lib/documentation/backlog/README.md) — how the queue is reached and shaped, what is ready, the lifecycle, the ticket format.

- **The next item** is the first ready one, found with the [What is ready for work](../../../lib/documentation/backlog/README.md#what-is-ready-for-work) procedure, run against Jira now: the candidate search in rank order (narrowed to the product, release or maintenance Epic the user named), then each candidate's links read from the top until one has no "is blocked by" pointing at an issue that is not Done. Never from ROADMAP, a memory or an earlier answer in the conversation.
- If the user named a specific item (a key, or an old id found by its `backlog-` label), take that one instead — but verify it is ready (it is `To Do`, carries neither `needs-decision` nor `split-first`, and nothing that blocks it is pending) and say so if it isn't.
- **Claim it at once**, before reading further or asking anything, so no parallel session takes it while its questions are settled. Re-read the issue first (another session may have just taken it: if it is already `In Progress`, it is not yours — take the next ready one, or tell the user when they named it). Then transition it to `In Progress` (`transitionJiraIssue`). A build that stops without shipping moves it back to `To Do` and comments on what was left ([Lifecycle](../../../lib/documentation/backlog/README.md#lifecycle), step 3).

## 3. Read the item's ticket — it IS the working spec

Read the whole issue (`getJiraIssue`): its type, labels, parent Epic and links, then the description by panel, as the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format) lays it out (a read returns markdown, each panel showing only as its heading) — the blue panel (Description: what the item delivers; the User story, or Steps to reproduce for a bug; Background), the green panel (Acceptance criteria), the yellow panel (Constraints, anything that blocks the build, and the flag of a `[user]` question), the plain sections (Evidence, with any attached evidence file it names; Technical approach with its **Reference.**; Testing; Open questions; Decision log), and the purple panel (Notes: Out of scope, Links, where the ticket came from). Read its comments too (`listJiraIssueComments`): a session that stopped early left what remained there. The release Epic's description tells its theme's story when the item leans on it.

- **Split-first rule:** if the item carries `split-first`, do NOT build from it. The work is to groom it into Subtasks under it (confirm the split with the user; each Subtask written in the ticket format, with the parent's `queue-*` and `fix-` labels, and "Blocks" links where one piece must precede another), take the label off the parent once they exist, move the parent back to `To Do`, and stop. The parent is Done when its Subtasks all are.
- **Reference:** read the in-house precedents and external prior art Technical approach's **Reference.** paragraph names before designing — the tickets cite them because they carry proven behavior and recorded lessons.

## 4. Resolve the Open questions before writing code

Each row of the Open questions table carries one Status tag:

- `[user]` — a user-owned decision that **blocks the build**, flagged at the top of the yellow panel as well as by the `needs-decision` label (the ready rule should have kept such an item out; a named item can still carry one). Ask the user (AskUserQuestion) and wait. Do not start implementation until every `[user]` row on the item is answered; each answer leaves the table as a dated Decision-log row, and with the last one `needs-decision` comes off the issue and the yellow panel loses its opening "needs a decision" line.
- `[default]` — take the default its Answer states, and record it as a new dated row in the ticket's **Decision log** (Whose call: `default`), removing it from the table. The user may veto later.
- `(consumed decision)` — already decided in another ticket; do not reopen it.

These are changes to the issue's description, made in the same pass: read the current description (the connector returns markdown, its panels flattened to their headings), make the change in that text, then rebuild the **whole** description as HTML in the panel layout and send it (`editJiraIssue` with `contentFormat: "html"`) — never a fragment, and never the markdown sent back, which would erase the panels. Check the panels took with `getJiraIssue` with `expand: "renderedFields"`, as the [ticket format](../../../lib/documentation/backlog/README.md#ticket-format) says.

## 5. Build

- One item at a time. Honor the item's Constraints and the repo-wide rules (CLAUDE.md → Invariants and Code Style).
- **Superpowers at this step** ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle), the user's call, 2026-11-07). The item's ticket is the approved design, so `superpowers:brainstorming` does not run again, and the request to build is the approval. Use `superpowers:test-driven-development` for each change. For an item of several tasks, `superpowers:writing-plans`, then `superpowers:subagent-driven-development` (or `executing-plans` where no subagent tool exists), in a worktree from `superpowers:using-git-worktrees`. Its defaults give way here:
  - The plan restates nothing the ticket decides, and it is a session-only file in the scratchpad (with none, a `mktemp -d` directory outside the repository), **never committed**. writing-plans' hand-off is self-review against the ticket, with no wait.
  - The worktree is under `.claude/worktrees/`, made while on the release branch (`worktree.baseRef` is `head`). Before the first task, `git merge-base --is-ancestor <release-branch> HEAD`. Task commits stay on its branch.
  - Every ledger `Ruling:` becomes a dated **Decision log** row in the item's issue before it ships. A ruling that would reverse a `[user]` decision is not made: stop and ask.
  - Before calling it done, run `superpowers:verification-before-completion` and `superpowers:requesting-code-review`. The review's range is `git merge-base <release-branch> HEAD`..`HEAD` for a worktree item, or the working tree against `HEAD` for an uncommitted one, never from `main` or `stable`.
- **Changes found while building go on the ticket, in the same pass**: a new gate is a new "Blocks" link; a decision is a Decision-log row; work that turns out to belong elsewhere is a new issue (`/apogee-backlog-create-item`), never a silent widening of this one.
- **Development runs on [the dev channel](../../../lib/documentation/assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel)** (the user's call, 2026-10-31): a build installed for the user to try is `make -C lib/src/cli install MODE=dev` (or `update MODE=dev`), and a live pass names `apogee-dev` over `~/.apogee-dev`. Never a bare `make install`/`make update`, and never a write to `~/.apogee`, the user's production install, which only a release's installers and updaters change. A live pass of the macOS app is a dev-channel build (GUI M18): "Apogee Dev", from Xcode's Run or `lib/src/darwin/scripts/build.sh open`, which drives `apogee-dev` alone and keeps its own settings — never the Release build.
- Tests per the item's Testing section; verify with `lib/scripts/cicd.sh --test` before calling anything done.
- For a **CLI item**, a check on real weights names the capability and the measure, not the models, per the model families rules (`lib/documentation/assistant/cli/DEVELOPER.md` → On real weights). A **GUI item**'s tests are hermetic — scripted fakes and fixture event streams, no network, no binary required — with any live pass against the installed binary optional and said; real models are always the user's run. A GUI probe may drive the installed `apogee` binary against a sandboxed `APOGEE_HOME` with the scripted mock backend — never the real `~/.apogee`.
- If the item changes the pipeline — a CI job added, removed or renamed, a matrix row, a new workflow, or what the CLI is built from — follow DEVELOPER.md → Changing the pipeline (`lib/documentation/assistant/cli/DEVELOPER.md#changing-the-pipeline`). Its required-checks step comes after the pull request's run passes and before the merge, and `--apply` changes repository settings: tell the user it is needed, and run it only when they say so. Whether the "Stable: CI must pass" ruleset is in force is `lib/scripts/required-checks.py --verify`'s to say (read-only): run it and report what it printed when the item touches the pipeline, when the item shipped is the last pending one of its release (`project = APG AND labels = "fix-v<x.y.z>" AND statusCategory != Done` comes back empty: the release pull request is next), and whenever the user asks about the branch's pull request or its merge -- so every release pull request is checked, not only the ones whose jobs changed. A missing ruleset is a "needs the user" line, never "re-apply".

## 6. Ship — the Documentation and Status flow

*Superpowers' `finishing-a-development-branch`* ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)): its menu gives way to one landing. From the main checkout, already on the release branch, with no checkout or pull, run `git merge --squash <item-branch>`, stage only the item's paths, and the docs flow below lands in the same change. Then remove the worktree (ExitWorktree) and the branch (`git branch -D`). The commit itself is the user's move, as ever (a group run makes it at the boundary). Never merge into `stable` or open a pull request into it: that merge is the release, cut at the boundary. Pushing is on the user's word.

When the acceptance criteria pass, in the same change (per CLAUDE.md, and [Lifecycle](../../../lib/documentation/backlog/README.md#lifecycle) step 4):

1. Record the work in `MILESTONES.md` (`lib/documentation/assistant/<app>/MILESTONES.md`) (fold into the matching milestone, or start a new lettered one), naming the item's key.
2. Move the item's line in ROADMAP.md out of pending, in that file's own style. ROADMAP carries no status of its own: Jira does.
3. Update the Codebase Map in CLAUDE.md and DEVELOPER.md for new/moved files.
4. Update SPEC.md only if scope, non-goals, or principles actually changed.
5. **Close the issue in Jira** — it is never deleted; Done issues are the record. Add a comment (`addOrEditJiraIssueComment`) naming the MILESTONES entry and the commit: the commit's hash when one exists, or, since the commit is the user's move, that the change sits in the working tree of the named branch awaiting their commit. Then transition it to `Done`. Nothing else needs editing for the gates: an item that waited only on this one is ready the moment this one is Done. The Epic is left alone: a release's Epic moves to `Done` when the release ships, and a maintenance Epic never does.

Then **stop and wait** for the user to ask to continue. (A bare "Continue" means: re-read CLAUDE.md, then take the next ready item, asked of Jira afresh.)
