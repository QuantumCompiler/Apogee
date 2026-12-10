---
name: apogee-maintenance-update-documents
description: Pre-MR documentation reconciliation — audit every doc in the repo against what the current branch actually changed, fix drift, and report what still needs the user. Run before opening a merge request ("update the docs", "docs pass before the MR", "reconcile documentation", "about to open an MR/PR").
---

# Apogee Document Update (pre-MR pass)

Apogee's docs are the source of truth — a merge request whose docs lag its code ships drift that the next agent will faithfully build on. This skill reconciles every document against the branch's actual changes before the MR is opened.

## 0. Which applications?

Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from). Written `<app>` below. The work queue is not in the repository: it is the Jira space `APG`, read with the Atlassian MCP server as [`backlog/README.md`](../../../lib/documentation/backlog/README.md) says (cloudId `quantumcompiler.atlassian.net`; a product is its `queue-<app>` label, a release its `fix-v<x.y.z>` label). If the server is missing or refuses, stop and tell the user. **The branch decides the scope**: this pass covers every application the diff touched — both homes when both moved, each walked against its own docs. Repo-wide machinery (the pipeline, the release law) is recorded in the CLI's docs and audited once. If the user names a scope the diff disagrees with, ask with AskUserQuestion rather than guessing.

## 1. Establish what this branch changed

```bash
git diff --stat stable...HEAD
```

plus `git status` for anything uncommitted. The diff is the audit scope: every claim the docs make about changed areas gets checked; docs about untouched areas are left alone (no drive-by rewrites — small diffs review better).

Where the branch touched the **CLI**, the audit includes the completion surface (its ADR 0007): any new or changed verb, flag, value set or name kind must be accurately tab-completable in this same branch — a verb reachable but not completable is a finding to fix, not a footnote. Where it touched a command, a read, a tool or the protocol, the audit includes the app integration (its ADR 0013 (`lib/documentation/adrs/cli/apps-as-clients.md`)): the command's census row in `tests/presentation/httpserver/parity_test.cpp`, its scope class, its discovery entry, both doors (or the recorded reason one lacks it), the guide for app builders (`lib/documentation/reference/cli/apps.md`) and ApogeeKit's support -- a capability a person can use that no app can reach, with no reason said, is a finding to fix. Where it touched the **GUI**, the audit includes its own laws: the machine-mode-client invariant (nothing linked, nothing reimplemented, unknown events tolerated) and its ADRs.

## 2. Walk the documents against the diff

Work through the system in this order (read `CLAUDE.md` (`lib/documentation/assistant/<app>/CLAUDE.md`) → Documentation and Status first — it defines the flow this skill enforces):

1. **The queue, in Jira** ([`backlog/README.md`](../../../lib/documentation/backlog/README.md) → [Lifecycle](../../../lib/documentation/backlog/README.md#lifecycle)). The repository holds no backlog to edit, so this step checks Jira against the branch and fixes Jira:
   - Any item this branch **completed** → its work is recorded in MILESTONES.md, and its issue carries a comment naming the milestone entry and the commit and is **Done**. List the candidates with `project = APG AND labels = "fix-v<x.y.z>"` (the version is `lib/release/VERSION`, the branch's name) and read the range's new MILESTONES entries beside them: a shipped item still To Do or In Progress is the system's cardinal violation; transition it. A release's epic moves to Done when the release ships, not with its last item, and a maintenance epic never does.
   - Any item this branch **started and did not finish** → `In Progress` only while a session is building it; otherwise back to `To Do` with a comment on what was left (`project = APG AND status = "In Progress"`).
   - Any decision made while building → a dated row in the ticket's **Decision log** (and `[default]` open questions that were exercised moved out of the Open questions table and recorded there; `needs-decision` and the yellow panel's opening "needs a decision" line off with the last `[user]` question; the description is read, changed in that text and rebuilt whole as HTML in the panel layout, as the [Ticket format](../../../lib/documentation/backlog/README.md#ticket-format) says, never the read-back markdown sent back).
   - **The release's leftovers** → `project = APG AND labels = "fix-v<x.y.z>" AND statusCategory != Done`. The merge *is* the release (CLAUDE.md (`lib/documentation/assistant/<app>/CLAUDE.md`) → Versioning), so anything still listed either ships before the merge or moves to another release. Report the keys; changing an item's `fix-` label is `/apogee-backlog-swap-item`'s, on the user's word.
   - **ROADMAP's keys are right** → every pending line names its item's Jira key and URL, the key exists and is that item, and no document restates a status, a gate or a build order.
2. **MILESTONES.md (`lib/documentation/assistant/<app>/MILESTONES.md`)** — shipped work folded into the right lettered milestone (goal, what was built, trade-offs), or a new milestone for a genuinely new area.
3. **ROADMAP.md (`lib/documentation/assistant/<app>/ROADMAP.md`)** — checkboxes for shipped themes; pending items named by Jira key; nothing shipped still listed as pending.
4. **CLAUDE.md (`lib/documentation/assistant/<app>/CLAUDE.md`)** — the Codebase Map covers every file/package the branch added, moved, or deleted; Stack & environment still true; new hard rules earned on this branch promoted into Invariants (`## ⚠` once test-locked); Code Style additions recorded.
5. **DEVELOPER.md (`lib/documentation/assistant/<app>/DEVELOPER.md`)** — directory tree current; package sections exist for new packages; build/test command sections match reality (including `lib/scripts/cicd.sh` behavior); "Adding a new X" recipes added when the branch created an extension point.
6. **SPEC.md (`lib/documentation/assistant/<app>/SPEC.md`)** — only if scope, non-goals, principles, or surfaces actually changed; revisions carry a date, per house style.
7. **Root `README.md`** — if one exists and the branch changed how the project builds or installs, it says so. (There is deliberately **no** repo-root `CLAUDE.md` pointer — `lib/documentation/assistant/<app>/CLAUDE.md` is the entry point.)
8. **Skills** (`.claude/skills/*/SKILL.md`) — any paths or process steps they reference that this branch moved or renamed.
9. **The pipeline** — if the diff touches `.github/` or `lib/scripts/`, walk DEVELOPER.md → Changing the pipeline (`lib/documentation/assistant/cli/DEVELOPER.md#changing-the-pipeline`) against it: `pr-ci.sh` mirrors any changed `ci.yml` pull-request job (`darwin.yml`'s and `mod.yml`'s are rehearsed by the commands their applications' DEVELOPER.md name), `changed.sh` covers anything new each deliverable's build or suite reads (`cli`, `gui-darwin`, `mod`), and `required-checks.py`'s stated assumptions still hold. If a CI job's name, matrix or set changed, the required checks must be re-applied before the merge: run `lib/scripts/required-checks.py --pr <N>` (the dry run; it reads, never writes) if the pull request exists, and carry its output into the report. **On every release pull request, whatever the diff**, run `lib/scripts/required-checks.py --verify` (read-only too) and carry what it printed into the report: exit 0 means the "Stable: CI must pass" ruleset is in force; anything else -- a missing ruleset above all -- is a **needs the user** line (`--pr <N> --apply` once the run passes, the ruleset's settings, or `--verify` again from an admin's `gh` when it cannot see the bypass list), never "re-apply". No document may say the checks are required until `--verify` has said so (57m).
10. **The carried model lists** (ADR 0009 (`lib/documentation/adrs/<app>/built-in-model-lists.md`)) — check them whenever the diff touches a backend (`source/data/backends/`), the rosters, completion or model selection, or whenever a vendor has shipped, renamed or retired a model since a list's `…Reviewed` date.
    - Read `built_in_rosters()`'s tables in `model_roster.cpp` against their sources, as the DEVELOPER.md recipe (`lib/documentation/assistant/<app>/DEVELOPER.md#updating-a-carried-model-list`) names them.
    - A stale list is a finding, fixed in this branch by that recipe: rows, reviewed date, the roster test, a MILESTONES line.
    - A CLI that has gained a list command means its carried list goes and `CatalogListing` comes, in this branch -- unless its list leaves out words the CLI still takes, which then stay beside the fetch (ADR 0009's note of 2026-11-28: the Gemini CLI's aliases). Read each vendor's releases since the reviewed date, not only the installed CLI.
    - Carry each list's reviewed date into the report.

## 3. Mechanical validation

After the edits, verify the whole system (script it — don't eyeball):

- every relative `.md` link in `lib/documentation/`, `.claude/skills/` and the eight layer cards (`lib/src/cli/{source,tests}/<layer>/CLAUDE.md`) resolves, and `harness.layer_context` passes -- the cards, the ADR index and ADRs 0001/0008 agree with `cmake/modules.cmake`;
- `lib/documentation/backlog/` holds its `README.md` and nothing else, and no document links to a ticket file or a per-product index;
- every Jira key ROADMAP.md names exists (`getJiraIssue`), is the item the line describes, and is Done exactly when its box is checked;
- no document carries a status, a gate or a build order for pending work;
- no template markers or `_TODO:_` placeholders were newly introduced without being deliberate.

## 4. Report

Summarize for the MR description: which docs changed and why, which Jira issues were moved to Done, left In Progress or corrected (by key), what the in-development release still holds in Jira, any decisions recorded, and — explicitly — anything found that needs the **user** (an unanswered `[user]` question the branch stepped around, a SPEC-shape change made without a recorded decision, what `lib/scripts/required-checks.py --verify` printed, and — when it failed, or the branch changed the pipeline's jobs — that `lib/scripts/required-checks.py --pr <N> --apply` must run after the pull request's CI passes and before it merges, which only they should run). Remind that `lib/scripts/cicd.sh --test` should be green before the MR is opened — this skill covers the docs half of "done", not the build half.
