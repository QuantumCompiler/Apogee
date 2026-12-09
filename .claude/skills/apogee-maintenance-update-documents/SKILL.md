---
name: apogee-maintenance-update-documents
description: Pre-MR documentation reconciliation — audit every doc in the repo against what the current branch actually changed, fix drift, and report what still needs the user. Run before opening a merge request ("update the docs", "docs pass before the MR", "reconcile documentation", "about to open an MR/PR").
---

# Apogee Document Update (pre-MR pass)

Apogee's docs are the source of truth — a merge request whose docs lag its code ships drift that the next agent will faithfully build on. This skill reconciles every document against the branch's actual changes before the MR is opened.

## 0. Which applications?

Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,backlog,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, with an item for one OS under `darwin/macos/`, `darwin/ipados/` or `darwin/ios/`, and what binds every GUI app under `gui/`), **`mod`** (the Claude plugin), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from). `unix/` and `windows/` hold the apps not yet built. Written `<app>` below. **The branch decides the scope**: this pass covers every application the diff touched — both homes when both moved, each walked against its own docs. Repo-wide machinery (the pipeline, the release law) is recorded in the CLI's docs and audited once. If the user names a scope the diff disagrees with, ask with AskUserQuestion rather than guessing.

## 1. Establish what this branch changed

```bash
git diff --stat stable...HEAD
```

plus `git status` for anything uncommitted. The diff is the audit scope: every claim the docs make about changed areas gets checked; docs about untouched areas are left alone (no drive-by rewrites — small diffs review better).

Where the branch touched the **CLI**, the audit includes the completion surface (its ADR 0007): any new or changed verb, flag, value set or name kind must be accurately tab-completable in this same branch — a verb reachable but not completable is a finding to fix, not a footnote. Where it touched a command, a read, a tool or the protocol, the audit includes the app integration (its ADR 0013 (`lib/documentation/adrs/cli/apps-as-clients.md`)): the command's census row in `tests/presentation/httpserver/parity_test.cpp`, its scope class, its discovery entry, both doors (or the recorded reason one lacks it), the guide for app builders (`lib/documentation/reference/cli/apps.md`) and ApogeeKit's support -- a capability a person can use that no app can reach, with no reason said, is a finding to fix. Where it touched the **GUI**, the audit includes its own laws: the machine-mode-client invariant (nothing linked, nothing reimplemented, unknown events tolerated) and its ADRs.

## 2. Walk the documents against the diff

Work through the system in this order (read `CLAUDE.md` (`lib/documentation/assistant/<app>/CLAUDE.md`) → Documentation and Status first — it defines the flow this skill enforces):

1. **Backlog** (`lib/documentation/backlog/<app>/` (`lib/documentation/backlog/<app>/README.md`)):
   - Any item this branch **completed** → its work is recorded in MILESTONES.md, its document is **deleted**, its index row removed, and the track preamble above the index tables updated. A completed item still sitting in the backlog is the system's cardinal violation.
   - [the release overview](../../../lib/documentation/backlog/README.md#keeping-this-page-true) matches the product indexes: every pending row of the release in progress listed with its gate and its Status, **Being built now** naming exactly the rows marked 🚧, no shipped row left, the counts and "can start today" true, Later releases naming every queued track.
   - Any item this branch **started** → index row marked in progress, and its document's header Status and its overview row (**Being built now**) with it.
   - Any **gate the branch satisfied** → downstream items' rows and their headers' Status and Blocked by updated.
   - Any decision made while building → a dated row in the affected item's **Decision log** (and `[default]` open questions that were exercised moved out of the Open questions table and recorded there).
   - **The in-development version's table, once empty, is retired here** — every item it held shipped or moved (the version is `lib/release/VERSION`, the branch's name). The merge *is* the release (CLAUDE.md (`lib/documentation/assistant/<app>/CLAUDE.md`) → Versioning), so a release's table never outlives its pull request (the user's call, 2026-10-16).
     - Remove its `### v<x.y.z>` heading, its track preambles and the empty table from the index; its directory is gone with its last document.
     - The shipped-tracks paragraph above the tables then names its tracks as complete in that version — in development on its branch, released when the branch merges into `stable` — and names the earliest table still open. The release roll later adds the release's link and date (`/apogee-maintenance-update-release`).
     - The product's section in [the release overview](../../../lib/documentation/backlog/README.md#keeping-this-page-true) says the same: nothing left to build, the tracks it shipped and their milestones.
     - A table with rows still standing is never retired: report the rows; moving them is `/apogee-backlog-swap-item`'s, on the user's word. The standing **Architecture** and **Maintenance** tables are never retired, however empty.
2. **MILESTONES.md (`lib/documentation/assistant/<app>/MILESTONES.md`)** — shipped work folded into the right lettered milestone (goal, what was built, trade-offs), or a new milestone for a genuinely new area.
3. **ROADMAP.md (`lib/documentation/assistant/<app>/ROADMAP.md`)** — checkboxes for shipped themes; the "decisions needed" list still accurate; nothing shipped still listed as pending.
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
- the backlog index rows exactly match the documents on disk, numbering is sequential, and every gate names an existing item earlier in the order;
- the release overview's rows match the product indexes: the same ids, links, gates and statuses for the release in progress and maintenance, **Being built now** listing exactly the 🚧 rows, **The build order** holding every item of the release in progress at the step its gates give it, the counts adding up, one Later releases line per queued track;
- no version table is left empty — the in-development version's emptied table was retired above — and every version table's directory matches its rows;
- every row of every item's Open questions table has a Status of `[user]` / `[default]` / `(consumed decision)`, and every item's header (KEY-id H1, Status, Fix version, Blocked by, Blocks) agrees with its index row;
- no template markers or `_TODO:_` placeholders were newly introduced without being deliberate.

## 4. Report

Summarize for the MR description: which docs changed and why, which backlog items were completed/started/re-gated, whether the in-development version's table was retired (or why not), any decisions recorded, and — explicitly — anything found that needs the **user** (an unanswered `[user]` question the branch stepped around, a SPEC-shape change made without a recorded decision, what `lib/scripts/required-checks.py --verify` printed, and — when it failed, or the branch changed the pipeline's jobs — that `lib/scripts/required-checks.py --pr <N> --apply` must run after the pull request's CI passes and before it merges, which only they should run). Remind that `lib/scripts/cicd.sh --test` should be green before the MR is opened — this skill covers the docs half of "done", not the build half.
