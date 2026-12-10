# Apogee Mod — Roadmap

The lifecycle is the house's: chat → here (and [SPEC.md](SPEC.md) on shape changes) → a Jira issue labelled `queue-mod` ([the queue](../../backlog/README.md) is Jira; the user's call, 2026-12-10) → built from the ticket → [MILESTONES.md](MILESTONES.md). A pending item is named here by its Jira key. **Version scheme:** repo-wide (the CLI docs record the law); the mod's themes ride the releases.

---

## Shipped releases

### v0.2.1 — Track 1, the mod is born *(released 2026-11-26 · [release notes](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.1))*

Opened 2026-10-21 (the user's call, from that day's mod spike; home, layers and placement the user's same-day answers). The spike's ground: the MCP server already answers (17 read-only tools, the registration line printed by `mcp presets`), every pane datum is a JSON document, `complete -m` runs one-shot, and the plugin toolchain works on the dev machine — so the mod is presentation over existing contracts, with the CLI's track 54 (`mcp serve` public; the opt-in callable set) as its cross-queue sibling.

- [x] **The mod scaffold** *(1a, shipped 2026-11-21 — [Milestone A](MILESTONES.md#milestone-a--the-mod-is-born), [DEVELOPER.md](DEVELOPER.md))* — the plugin skeleton, the four layers with the layering check at birth, binary discovery and the not-installed guard, tsc/validate wiring, `changed.sh mod`. Your live look (`claude --plugin-dir lib/src/mod` on Claude Code 2.1.326 or newer) is still to come.
- [x] **Tools, slash commands, the status line** *(1b, shipped 2026-11-21 — [Milestone A](MILESTONES.md#milestone-a--the-mod-is-born), [DEVELOPER.md](DEVELOPER.md#the-surfaces-1b))* — Apogee's served tools registered into the session (one `apogee mcp serve` exchange a call), `apogee_complete` (the CLI's one-shot, or 54b's served tool where the person lists it), `apogee_job`, the `/apogee` set over the JSON documents with promote and rollback confirmed, the status line, and the async long-run pattern. Your live look (`claude --plugin-dir lib/src/mod` on Claude Code 2.1.326 or newer) is still to come.
- [x] **The pane** *(1c, shipped 2026-11-21 — [Milestone A](MILESTONES.md#2026-11-21--mod-pane-backlog-item-1c-the-pane-beside-the-chat), [DEVELOPER.md](DEVELOPER.md#the-pane-1c))* — backends, models, training and the ledger over the documents beside the chat (`/apogee pane`), read back after every confirmed command and polled only while shown; promote/rollback as buttons with the exact command confirmed; the adapters column the follow-on (the CLI's track 53 shipped in v0.2.0). Your live look (`claude --plugin-dir lib/src/mod` on Claude Code 2.1.326 or newer) is still to come.
- [x] **The mod pipeline** *(1d, shipped 2026-11-21 — [Milestone A](MILESTONES.md#2026-11-21--mod-pipeline-backlog-item-1d-the-mods-own-pipeline-honest-about-its-gates), [DEVELOPER.md](DEVELOPER.md#the-pipeline))* — its own workflow, `mod.yml`: `changed.sh`-gated, `tsc`, the layering check and the node tests on every runner, validate over the zipped plugin where the `claude` CLI installs headlessly at the floor (the skip said otherwise), `claude plugin test` a dev-host gate, the plugin folder zipped as the artifact `apogee-mod`. Its first run on GitHub is the release pull request's, and its two jobs join the required checks by your `required-checks.py --apply` after that run passes.

### v0.2.2 — Track 2, Claude aware of Apogee *(released 2026-11-29 · [release notes](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.2))*

Opened 2026-11-07 from that day's spike (the CLI's track 58 carries the walls and the server's half). The user's call **both hosts**: Claude Code gets a plugin, and the desktop mod picks up the new reads. Both items shipped 2026-11-28, so track 2 is complete in development.

- [x] **Apogee as a Claude Code plugin** *(2a, shipped 2026-11-28 — [Milestone B](MILESTONES.md#2026-11-28--claude-code-plugin-backlog-item-2a-apogee-as-a-claude-code-plugin-from-this-repositorys-marketplace), [DEVELOPER.md](DEVELOPER.md#the-claude-code-plugin-2a); its CLI gates satisfied when 58a [shipped](../cli/MILESTONES.md#2026-11-28--mcp-serve-introduces-itself-backlog-item-58a-the-server-introduces-itself) and then 58c [shipped](../cli/MILESTONES.md#2026-11-28--mcp-serve-coding-host-profile-backlog-item-58c-a-lighter-tool-set-for-coding-hosts))* — the server registered with the coding-host profile and a skill saying when to use Apogee, installed from this repository's marketplace. Shipped: `lib/src/mod/claude-code/`, static files: the manifest (`apogee`, at `lib/release/VERSION`'s version), `.mcp.json` registering `apogee mcp serve --profile knowledge` on the `apogee` on `PATH`, and the skill naming situations and tools only, with `complete` and the refreshes under "only where offered"; a dev variant naming `apogee-dev` with its own marketplace; the repository's marketplace at `.claude-plugin/marketplace.json` (`/plugin marketplace add QuantumCompiler/Apogee`, then `/plugin install apogee@apogee`); a check holding the registration to a recording of the binary and every tool the skill names to its listing. Your first live install, on `apogee-dev`, is still to come.
- [x] **The desktop mod shows graphs and knowledge records** *(2b, shipped 2026-11-28 — [Milestone B](MILESTONES.md#2026-11-28--mod-graphs-and-knowledge-backlog-item-2b-the-desktop-mod-shows-graphs-and-knowledge-records), [DEVELOPER.md](DEVELOPER.md#graphs-and-knowledge-records-2b); its 1c gate satisfied 2026-11-21 and its CLI 58b gate 2026-11-28, when 58b [shipped](../cli/MILESTONES.md#2026-11-28--mcp-serve-graphs-and-knowledge-backlog-item-58b-the-server-serves-graphs-and-knowledge-records))* — `/apogee graphs`, `/apogee knowledge` and the pane's Knowledge section. Shipped: `/apogee graphs` runs `graph list --output-format json` and shows every graph with its kind and size (or not built, or why its store could not be read) and its last build; `/apogee knowledge <question>` runs `knowledge query --top-k 5 --rerank off --output-format json -- <question>` and shows the top five records with their branch, discipline, capture time and score, the why and the decision under each; the pane's Knowledge section, after the version ledger, shows the graphs and the five newest records `knowledge list` lists, read with the pane's other documents and never polled, with no button of its own (refreshing is the CLI's). On a binary without the CLI's 58b, each says the binary is too old and names its channel's install to update it, and the rest of the mod works. Claude's six served reads came through 1b's registration unchanged, pinned to a recording of the branch build. Your live look in the desktop app is still to come.

### v0.2.4 — Track 3, Apogee in the browser *(released 2026-12-09 · [release notes](https://github.com/QuantumCompiler/Apogee/releases/tag/v0.2.4))*

From the 2026-12-05 spike (the user's request): the pane's UI is poor, so the mod launches a browser UI, its own small stdlib Python web server on `127.0.0.1`, token-gated, driving the binary over pipes. The SPEC's no-ports rule was revised narrowly the same day (the user's call). The screens are drawn first in the design app (design 2a), and the CLI's track 65 closes four document gaps the UI works around until then.

- [x] **The web server** *(3a — shipped 2026-12-07, [MILESTONES](MILESTONES.md#2026-12-07--web-server-backlog-item-3a-the-browser-uis-server-on-loopback-alone))* — stdlib Python at `lib/src/mod/web/`, `127.0.0.1` only, the CLI's loopback rules, a per-launch token for a cookie, an allowlist of commands, a daemon that outlives Claude Code and stops after 30 idle minutes.
- [x] **The browser UI at parity** *(3b — shipped 2026-12-08, [MILESTONES](MILESTONES.md#2026-12-08--web-ui-at-parity-backlog-item-3b-the-browser-page-at-parity-with-the-pane))* — everything the pane shows, read from the CLI's JSON.
- [x] **Actions and live training** *(3c — shipped 2026-12-08, [MILESTONES](MILESTONES.md#2026-12-08--web-actions-and-live-training-backlog-item-3c-promote-roll-back-and-live-training-in-the-browser))* — promote and rollback behind a shown-command confirmation; live training over SSE.
- [x] **The mod launches it** *(3d — shipped 2026-12-08, [MILESTONES](MILESTONES.md#2026-12-08--web-launched-from-the-mod-backlog-item-3d-the-mod-launches-its-browser-ui))* — `/apogee web`, the pane a glance with Open and Copy link, the old pane behind a setting.
- [x] **The richer views** *(3e — shipped 2026-12-08, [MILESTONES](MILESTONES.md#2026-12-08--web-richer-views-backlog-item-3e-the-loss-chart-the-ledger-timeline-the-embedded-graph-and-knowledge-search))* — a loss chart, a ledger timeline, the embedded graph, knowledge search.

---

## In progress

*(Nothing for the mod in v0.2.6.)*

---

## Up next

*(Nothing queued yet.)*

## Fast follow

*(empty)*

## Unspecced ideas

- Adapters in the pane and an adapter argument on the tools — recorded with the spike; the CLI's track 53 (runtime LoRA), which they waited on, shipped in v0.2.0.

## Explicit non-goals

See [SPEC.md](SPEC.md) → Non-goals: **not Claude's chat model** · **no ports, no cloud sessions** · **no capability of its own**.
