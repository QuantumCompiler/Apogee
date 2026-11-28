---
name: apogee-backlog-investigate-bug
description: Investigate a bug in Apogee — CLI, GUI or mod — to root cause with evidence: reproduce it in a sandbox, find the seam, measure the blast radius, then spec the fix into that application's backlog as a maintenance-natured item; the skill resolves which application and asks when it cannot. Use when the user reports broken or misbehaving behavior ("this is wrong", "look at this transcript", "why does X do Y?", "investigate this bug").
---

# Investigate a Bug and Queue Its Fix

A bug report arrives as a symptom — a transcript, a wrong number, a hang, "very poor performance". This skill turns it into two things: a **root cause with evidence**, and a **Maintenance item** that an agent can later build from without this conversation. It differs from `/apogee-backlog-investigate-spike` on purpose: a spike answers a design question and only reports; a bug investigation ends with the fix **specced and queued** — investigation and item creation in one pass, because a diagnosed bug with no queued fix is how evidence gets lost.

## 0. Which application?

Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,backlog,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, with an item for one OS under `darwin/macos/`, `darwin/ipados/` or `darwin/ios/`, and what binds every GUI app under `gui/`), **`mod`** (the Claude plugin), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from). `unix/` and `windows/` hold the apps not yet built. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** An id or table names its queue — the CLI's version tables (`v0.1.<x>`, `v0.2.0`) with their numeric tracks (`52a`) and the standing `M<n>`/`A<n>` queues; the GUI's and the mod's indexes with their lettered tracks. A named document resolves by which backlog holds it. A bare version can mean any queue — they all carry work per release.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans queues gets cross-queue siblings, gated both ways.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads from the chosen application's folders, written `<app>`: its backlog index (`lib/documentation/backlog/<app>/README.md`) is the authority on that queue's tables, numbering, document format and link depths, and its contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first) carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name.

## 1. Ground first

1. `lib/documentation/backlog/<app>/README.md` (`lib/documentation/backlog/<app>/README.md`) — where a fix lands in the home (the CLI's Maintenance queue with its `M<n>` numbering; the GUI's maintenance-natured rows, a table born with its first item), the document format and tag semantics.
2. **Scan the backlog for an existing home.** If a pending item already owns this seam, the evidence extends *that* document instead of spawning a near-duplicate — one concern, one home. Likewise check MILESTONES: a bug in something that just shipped may be a regression against a recorded guarantee, which is worth saying in the diagnosis.
3. `CLAUDE.md` (`lib/documentation/assistant/<app>/CLAUDE.md`) / `SPEC.md` (`lib/documentation/assistant/<app>/SPEC.md`) — the invariants the fix must honor, and the principles that bound it (e.g. open models run; honesty lives in framing, not refusals).

## 2. Investigate — symptom, root cause, blast radius

Evidence, not inference; the probing rules are the spike skill's:

- **Reproduce it honestly.** A probe that touches state runs against a temp `APOGEE_HOME` under the scratchpad — never the real `~/.apogee`. The user's own transcript is already real-binary evidence; keep its exact bytes (markers, scores, timings) for the document. Shell facts: Bash stdin is a pipe (`</dev/null`), no macOS `timeout` (deadlines inside the script), absolute paths. A GUI probe drives a CLI with the scripted mock backend over a sandboxed home. A bug the user reports from production may be read in `~/.apogee` (its logs, sessions, records) but never written there; a build for them to try the fix installs on [the dev channel](../../../lib/documentation/assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel) (`apogee-dev`). Real weights only if a CLI bug needs them, per the model families rules (`lib/documentation/assistant/cli/DEVELOPER.md` → On real weights); display bugs reproduce better from recorded PTY bytes replayed through a terminal model than from live runs.
- **Root-cause with `superpowers:systematic-debugging`** ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)): its Phases 1–3 are this step's. Its Phase 4, the fix, becomes the queued item, with the reproduction as its failing test, and is built only when the user asks.
- **Find the seam, not just the symptom:** the root cause as `file:line` in the source, and the one place the fix belongs. A signal that pattern-matches a known failure may have a different cause — verify in the code before naming it.
- **Measure the blast radius** where numbers exist: how often, how slow, how wrong, which surfaces (the `models list` 14 s → "a seek per vocabulary string" precedent — the measurement decided the fix). Record what *already works* around the bug too; it bounds the item's scope.
- Probe scripts live in the scratchpad; promote one into `tests/` only if the user asks.

## 3. Write the Maintenance item

One document in `maintenance/`, kebab-case, to `/apogee-backlog-create-item`'s full quality bar, with the bug's specifics:

- **Type** 🐞 Bug, with **Steps to reproduce**, **Actual result** and **Expected result** taken from what was actually seen. **Evidence** carries the motivating evidence verbatim-where-it-matters (the transcript's bytes, the measured numbers, the probe's output) and the root cause with its `file:line` — "measured, not guessed (date, method)" — with the blast radius and what already works as bold-led items.
- **Testing: the bug becomes a fixture.** The reproduction is replayed as a regression test — recorded bytes, a scripted store, a golden — so the bug cannot return silently. This is the section that distinguishes a bug item; a fix without the pinned reproduction is half an item.
- **Acceptance criteria** include the inverted symptom: the exact failing case from the evidence, now passing, stated observably.
- Open questions tagged as ever — `[user]` only for genuinely user-owned calls, `[default]` (the default in the Answer) elsewhere; the diagnosis itself is recorded as dated **Decision log** rows.
- If the investigation reveals something **bigger than one focused session or not release-agnostic** — product shape, a feature gap, a SPEC collision — stop and say so with the evidence: that is spike/`/apogee-backlog-create-item` territory and the user decides where it goes. Split-first is also available for a genuinely two-session fix.

## 4. Place it and update the docs

1. **Index**: the row takes the home's next maintenance id ever assigned, at its table's end (claimable at any time by name; a gate only if it truly consumes a pending item); the preamble gains the item's one-sentence origin, and a home whose maintenance table does not exist yet gains it with this first item, the CLI's conventions mirrored.
   - **The overview**: [the release overview](../../../lib/documentation/backlog/README.md#keeping-this-page-true) gains the row, with its Status, in its maintenance table.
2. **ROADMAP**: one line in the home's matching section, in its style — the evidence summarized, the fix's shape, the link.
3. **MILESTONES is never touched**; SPEC only if the user agreed a principle actually changed (rare for a bug — a bug is behavior diverging from the docs, not the docs changing).
4. Validate with the standard scripted routine (rows ↔ docs, sequences, gates, links, and the release overview's maintenance table against the index) before reporting.

## 5. Report

Tell the user: the symptom → root cause chain with the evidence (file:line, numbers, the probe); the new item's id, path and position; the regression fixture the Testing section pins; every `[user]` question; and anything the investigation found that is deliberately *not* in this item (bigger-than-maintenance findings, adjacent oddities worth their own look).
