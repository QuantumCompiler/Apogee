---
name: apogee-maintenance-summarize-pull-request
description: Draft the merge-request description for the current branch — what shipped, which backlog items it closed, decisions made, docs updated, how it was verified. Use when the user is opening an MR/PR or asks to "write the PR description", "describe this branch", "draft the merge request".
---

# Apogee Pull Request Description

Drafts the MR description for the current branch against `stable` (the repo's main branch; development happens on version-named branches). In this repo the diff largely narrates itself — a new MILESTONES entry, and its Jira issue moved to Done, *is* the story of a shipped item — so the description is assembled from evidence, not memory.

## 0. Precondition

The docs should already be reconciled — if `apogee-maintenance-update-documents` hasn't been run on this branch, run it first. Describing stale docs produces a stale description.

## 0. Which applications?

Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from). Written `<app>` below. The work queue is not in the repository: it is the Jira space `APG`, read with the Atlassian MCP server as [`backlog/README.md`](../../../lib/documentation/backlog/README.md) says (cloudId `quantumcompiler.atlassian.net`; a product is its `queue-<app>` label, a release its `fix-v<x.y.z>` label). If the server is missing or refuses, stop and tell the user. **The branch decides the scope**: this pass covers every application the diff touched — both homes when both moved, each walked against its own docs. Repo-wide machinery (the pipeline, the release law) is recorded in the CLI's docs and audited once. If the user names a scope the diff disagrees with, ask with AskUserQuestion rather than guessing.

## 1. Gather the evidence

```bash
git log --oneline stable..HEAD
```

```bash
git diff --stat stable...HEAD
```

Plus `git status` — warn if uncommitted work would be missing from the MR. Then read the branch's documentation deltas, which carry the narrative:

- **Jira issues Done under this release** (`project = APG AND labels = "fix-v<x.y.z>" AND statusCategory = Done`, the version being `lib/release/VERSION`; maintenance items carry no `fix-` label, so read them from the MILESTONES entries) + the branch's new `MILESTONES.md` (`lib/documentation/assistant/<app>/MILESTONES.md`) entries → the items this MR **ships** (pull each item's goal and acceptance criteria from the milestone entry, and name it by its Jira key). An issue carrying `cancelled` was closed unbuilt: say so, never "shipped".
- **Issues In Progress, or back in To Do with a comment on what was left** → items **advanced but not finished**; say what state they're left in.
- **New dated rows** in the tickets' Decision log → the decisions this branch settled (including exercised `[default]` questions).
- `ROADMAP.md` (`lib/documentation/assistant/<app>/ROADMAP.md`) checkbox/section changes → release-level framing.
- New/changed files under `lib/src/`, `lib/scripts/`, `.claude/skills/` → the implementation surface.
- Changes under `.github/workflows/` that add, remove or rename a job or change a matrix → the merge needs the required checks re-applied first (DEVELOPER.md → Changing the pipeline (`lib/documentation/assistant/cli/DEVELOPER.md#changing-the-pipeline`)); it goes under **Before merging**.
- **Every release pull request, whatever changed:** run `lib/scripts/required-checks.py --verify` (read-only: it never writes) and carry what it printed under **Before merging**. Exit 0 is the proof that the "Stable: CI must pass" ruleset is in force (DEVELOPER.md → Required checks (`lib/documentation/assistant/cli/DEVELOPER.md#required-checks`)). Anything else -- a missing ruleset above all, which is how it stood until 57m -- is a line that **needs the user**: "`lib/scripts/required-checks.py --pr <N> --apply` once this PR's run passes" for a missing ruleset or a changed list, the ruleset's settings for a bypass list, enforcement or up-to-date, and `--verify` run again from an admin's `gh` when it says it cannot see the bypass list. Never word it as *re*-applying, and never say the checks are required until `--verify` has said so.

## 2. Write the description

Structure (omit empty sections; keep it readable — a reviewer who knows nothing of this session should understand the branch from the description alone):

```markdown
## Summary
<2–4 sentences: what this branch delivers and why, in user-facing terms.>

## Backlog items
- **Shipped:** <item> — <its goal>; acceptance criteria met (see MILESTONES.md → <milestone>).
- **Advanced:** <item> — <state it's left in>.

## Decisions made on this branch
- <date> — <decision + where it's recorded>.

## Documentation
<Docs updated, per the Documentation and Status flow — one line each.>

## Verification
<How it was tested: `lib/scripts/cicd.sh --test` result, platforms exercised, notable fixtures/PTY/lsof suites touched.>

## Review notes
<Where reviewer attention pays: risky seams, invariants touched, deliberate divergences.>

## Before merging
<Steps the merge depends on that CI does not do. Always: what `lib/scripts/required-checks.py --verify` printed -- in force, or what the user must fix. When the pipeline's jobs changed, or the ruleset is missing: once this PR's run passes, `lib/scripts/required-checks.py --pr <this PR> --apply` (the user's to run), or the required checks still name the old jobs -- or require nothing at all.>

## Open questions
<Any `[user]` open questions surfaced or deliberately deferred by this branch.>
```

Suggest an MR **title** in the repo's style: short, imperative, naming the shipped item(s) (e.g. `v0.1.0: config engine — comment-preserving loader + apogee config`).

## 3. Deliver

Present the drafted description to the user as the final output. Do **not** push, open the MR, or run `gh pr create` unless the user explicitly asks — the target is `stable`, and opening it is the user's call. If they do ask, use the drafted description as the body verbatim.
