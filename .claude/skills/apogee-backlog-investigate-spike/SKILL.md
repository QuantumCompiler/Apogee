---
name: apogee-backlog-investigate-spike
description: Run an evidence-gathering spike for Apogee — CLI, GUI or mod — probing the real binary or codebase in a sandbox and reporting findings only, including the backlog issues that would need creating (never creating them); the skill resolves which application the question belongs to and asks when it cannot. Use when the user asks for a spike ("do a spike into X", "spike this", "investigate whether we could…").
---

# Run an Apogee Spike

A spike answers a design question with **evidence, not opinion**. Its deliverable is a findings report in chat that maps each obstacle to the backlog item that would remove it — so that when the user later says "execute the spike," the items practically write themselves. A spike that only reasons from memory of the code is an essay; run the real thing.

## 0. Which application?

**The queue is Jira** (the user's call, 2026-12-10): the space **APG**, reached with the Atlassian MCP server exactly as [Reaching the queue](../../../lib/documentation/backlog/README.md#reaching-the-queue) says, and shaped as [How the queue is shaped](../../../lib/documentation/backlog/README.md#how-the-queue-is-shaped) says (an item is an issue, an Epic is a release or a product's standing maintenance, a gate is a "Blocks" link, the build order is Rank, the release is the parent Epic and a `fix-v<x.y.z>` label). **If the server is missing or its calls fail, stop and tell the user** (it is re-authorized with `/mcp`). Never fall back on a document, a memory or git history to decide what is pending, ready or next.

The product still has to be resolved, because it decides two things: the issue's **`queue-*` label**, and **which contributor docs bind the work**. Apogee's documentation is split by kind, then by platform ([the router](../../../lib/documentation/CLAUDE.md)): `lib/documentation/{assistant,adrs,reference}/<app>/`, where `<app>` is **`cli`** (the harness, label `queue-cli`), **`darwin`** (the Apple apps, macOS, iPadOS and iOS, label `queue-darwin`, with what binds every GUI app under `gui/`), **`mod`** (the Claude plugin, label `queue-mod`), or **`design`** (the design prototype at `lib/design/`, the reference every GUI app is built from, label `queue-design`). The Linux and Windows apps are not built yet and have no label. Resolve which application this invocation means before touching anything, in order:

1. **The arguments.** A Jira key (`APG-<n>`) names its issue: read it (`getJiraIssue`) and take the product from its `queue-*` label. An id from the old markdown backlog (`CLI-66h`, `APP-8a`) is found by its label (`project = APG AND labels = backlog-cli-66h`: `backlog-` and the old id lowercased; an old track's items by `epic-cli-track-66`). A release (`v0.2.6`, the Epic titled by that version) holds every product's work, so it does not name a product by itself: its items' `queue-*` labels say which. "Maintenance" is one Epic per product (`Maintenance: CLI`, `Maintenance: App`, `Maintenance: Mod`, `Maintenance: Design`), so it needs its product named.
2. **The conversation.** What the work touches: the harness's commands, backends and seams are the CLI's; screens and windows an app builds are the GUI's; the design prototype itself (`lib/design/`, drawing a screen before an app builds it) is the design's; the Claude plugin (panes, slash commands, `$`-API work, `lib/src/mod/`) is the mod's. Work that spans products is either one issue carrying both `queue-*` labels or sibling issues, one per product, linked with "Blocks" in the direction the work must be built.
3. **Still ambiguous? Ask.** One AskUserQuestion — which application's queue (the CLI, the GUI, the mod, or the design) — before anything is treated as decided. Never guess between them.

Everything below reads the queue from Jira, narrowed by the chosen product's label (`AND labels = queue-<app>`), and reads the rules from the chosen application's contributor docs (`lib/documentation/assistant/<app>/CLAUDE.md` first), which carry the invariants. Where this skill says `<app>`, substitute the chosen application's folder name. [backlog/README.md](../../../lib/documentation/backlog/README.md) is the one statement of how the queue works; this skill points at its sections and does not restate them.

## 1. What a spike is — and is not

- A spike **produces a report, and only a report**: walls, measurements, the issues that would need to be created, and the questions only the user can answer.
- A spike **does not build** anything shippable, **writes nothing to Jira** (no issue, Epic, comment, label, link or transition — it only reads the queue), and does not edit SPEC or ROADMAP — even when the split is obvious. Those happen only if the user asks afterwards.
- **"Execute the spike" / "execute the plan" means create the backlog issues** (via `/apogee-backlog-create-spike`, the whole split in one pass with the evidence baked in; a single stray item can go through `/apogee-backlog-create-item`) — it never means implementing. Building happens later via `/apogee-backlog-execute-item`.
- **Superpowers** ([Superpowers fits the docs-first lifecycle](../../../lib/documentation/assistant/cli/CLAUDE.md#superpowers-fits-the-docs-first-lifecycle)): `superpowers:brainstorming` may carry the conversation around a spike — what the user wants, why, the approaches. But its write-up is this report: nothing is written to `docs/superpowers/specs/`, and its hard gate's hand-off to `writing-plans` gives way. The brainstorm ends with the report, and its outcome becomes backlog issues only on "execute the spike". A throwaway build it offers is a probe: it lives in the scratchpad against a temporary `APOGEE_HOME`. `superpowers:dispatching-parallel-agents` (or a workflow) may run independent probes side by side.
- Findings live **in the report, not the repo**. Do not save a spike write-up file unless the user explicitly asks for one; "internalize it in your context" is the default.

## 2. Ground first

1. **The queue, read from Jira** ([backlog/README.md](../../../lib/documentation/backlog/README.md)): what's already queued for the product (`project = APG AND labels = queue-<app> AND statusCategory != Done ORDER BY Rank ASC`), the open Epics, which are the releases and the products' maintenance queues (`project = APG AND issuetype = Epic AND statusCategory != Done`, each release Epic's description telling its themes' stories), and a text search on the question's words — so the report knows which walls a pending issue already owns, and where a resulting split would land (which release, or a product's maintenance; both products when the question spans them).
2. `lib/documentation/assistant/<app>/CLAUDE.md` and `SPEC.md` (`lib/documentation/assistant/<app>/SPEC.md`) — the invariants and non-goals the findings must respect. If the spike's premise collides with a SPEC non-goal, surface that **as a finding** — a SPEC revision is the user's call, made before any items exist.
3. `ROADMAP.md` (`lib/documentation/assistant/<app>/ROADMAP.md`) — release context; and what waits on the user (`project = APG AND labels = needs-decision AND statusCategory != Done`), for the open decisions that might interact with this question.
4. **Precedents** — if a shipped Apogee item or an external project has already solved an analog, read it before probing; it tells you which walls are real and which are already-solved problems.

## 3. Probe the real thing

Prefer a probe over an argument: run the actual binary, drive it the way the question implies, or parse the actual sources (e.g. build the include/dependency graph) — and measure.

- **Sandbox everything.** A probe that touches state runs against a temp `APOGEE_HOME` under the scratchpad directory. Never touch the real `~/.apogee` — the user's production install, changed only by what a release ships — nor `~/.apogee-dev`, the user's testing install. A branch build installed for the user to try goes on [the dev channel](../../../lib/documentation/assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel) (`make -C lib/src/cli install MODE=dev`, `apogee-dev`), never the release `apogee`.
- **Probe scripts live in the scratchpad**, not the repo. Promote a probe into `lib/src/.../tests/` only when the user asks to keep it.
- Shell facts for probing on this machine: Bash-tool stdin is a pipe, so smoke-test the binary with `</dev/null`; macOS has no `timeout` command (enforce deadlines inside the probe script); use absolute paths.
- A probe that needs a live conversation drives the installed `apogee` binary with the scripted mock backend (the fake-actor idiom) — no network, no real models. A CLI spike that truly needs real weights follows the model families rules (`lib/documentation/assistant/cli/DEVELOPER.md` → On real weights) — one family at a time, model loaded once; most spikes don't, so don't load a model to answer a plumbing question.
- **Play the naive outsider.** When the question is "can X be plugged into / driven by Y," write the probe the way a stranger would — no insider shortcuts, no reading our source to cheat — so every wall a real integrator would hit shows up as a measured failure instead of staying invisible.

## 4. Frame findings as walls

For each obstacle, record three things: the **evidence** (the command or probe step, its actual output, or `file:line`), the **wall** in one plain sentence, and the **minimal capability that removes it**. Number the walls (W1, W2, …) so the report and the eventual item split can reference them.

Just as important: record **what already works with zero changes**. A spike that lists only problems hides the shortest path, and over-scopes the split.

Quantify where possible — "93% of include edges already conform; 6 edge-types violate, 5 of them from one root cause" decides an item split; "the layering is mostly okay" decides nothing.

## 5. Report

Deliver everything in the final chat message:

1. **The question**, as asked.
2. **Method** — what was probed and how (one short paragraph; name the sandbox).
3. **Walls** — numbered, each with its evidence and the capability that removes it; plus the already-works list.
4. **The issues that would need to be created** — the walls grouped into right-sized backlog items (one focused session each), presented as the concrete list: a working title per item, its type (Story, Task or Bug), its product, its Epic (the release's, by key, or by version when it has none yet; or its product's maintenance Epic for a bug or upkeep), what blocks it (a sibling by working title, or a pending issue by key), and which walls it closes. Note which walls one root-cause fix collapses, and which a pending issue already owns. This list is the handoff: when the user says "execute", each entry becomes one issue with nothing left to decide but its open questions.
5. **Questions for the user** — only the genuinely user-owned calls, phrased in plain architecture language (no ML jargon); everything agent-decidable gets a stated default instead. If the user asks to be interviewed, use AskUserQuestion; otherwise list the questions and stop.

Then **wait**. Do not create issues, items, or code until the user says what to execute.
