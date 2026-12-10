# Apogee Mod — Project Spec

The product spec for the Apogee mod. The board is [ROADMAP.md](ROADMAP.md); the queue is [Jira](../../backlog/README.md) (the issues labelled `queue-mod`); shipped work lands in [MILESTONES.md](MILESTONES.md); how to work is [CLAUDE.md](CLAUDE.md). The harness is specced in [`assistant/cli/SPEC.md`](../cli/SPEC.md).

---

## One-liner

**The Apogee mod** brings Apogee into Claude: a TypeScript plugin that offers the user's local models to Claude as tools, runs Apogee's commands as `/apogee` slash commands, and shows backends, models and training in a pane and status line — by driving the `apogee` binary on the user's own machine, never a port. *Revised 2026-12-05 (the user's call, from the browser-UI spike):* the mod also launches **a browser UI**: its own small web server (stdlib Python, shipped in the mod's `web/` folder), bound to `127.0.0.1` only, gated by a per-launch token and a fixed table of allowed commands, which drives the binary over pipes like the rest of the mod. That server is the one exception: `apogee` itself still opens no port for local use, and the mod's TypeScript still makes no HTTP call ([track 3](MILESTONES.md#milestone-c--apogee-in-the-browser)).

## Background

Apogee's capabilities reach people through its own front ends (CLI, TUI, the macOS app). The mod is the fourth surface, inside someone else's host: Claude sessions on the user's Mac, where Claude can hand work to local models (cheap summaries, a fine-tune's opinion, graph lookups) and the user can see and steer Apogee without leaving the conversation. The spike (2026-10-21) found the hard half already built: Apogee's MCP stdio server answers with 17 read-only tools today, every pane datum is a JSON document, and `complete -m` runs one-shot — the mod is mostly presentation over contracts that exist, plus the CLI's track 54 making the server public and (opt-in) model-calling.

## Core surfaces

1. **Model-callable tools** — Apogee's MCP-served tools (reads today; `complete` per the opt-in) registered into the session.
2. **`/apogee` slash commands** — check, models, train status, graphs, knowledge (a question's records), promote, rollback: each the real command, its result shown.
3. **The pane** — since 3d a glance of the browser UI by default: whether Apogee's page runs and since when, its tabs and jobs, the binary and channel it drives, with Open, Copy link and Stop (Start when none runs). Behind the `pane` option (`detailed`, kept for v0.2.4, removed in a later release), and on Windows, the detailed pane as it was: backends, loaded models, training progress, the version ledger, and the knowledge (the graphs and the newest records); promote/rollback with confirmation.
4. **The status line** — the active backend/version/state at a glance.
5. **In Claude Code, a plugin of static files** (2a, the user's "both hosts" call) — Apogee's MCP server registered with the coding-host profile and a skill saying when to reach for it, installed from this repository's marketplace; it shares no code with the TypeScript plugin above.
6. **The browser UI** (track 3) — Apogee's page in the person's browser, served by the mod's own stdlib Python server (`web/`, 3a) on `127.0.0.1`, at parity with the pane (3b). `/apogee web` launches it (3d): a Python 3.9 or later found by a small ladder (the `python` option, Homebrew's, the system's), the server started for the session's binary or the running one reused, the page opened with the platform's opener (macOS and Linux); `/apogee web stop` ends it. The server outlives Claude, one per data folder, stopping after 30 minutes with no tab; the TypeScript starts it and reads its state file, never speaks to it. *Since 2026-12-08 (3c):* the page promotes and rolls back behind a dialog showing the exact command, one confirmed run per plan, and follows a training run started elsewhere live, through `train pipeline attach`, or by a 5 s poll where it cannot attach. *Since 2026-12-08 (3e):* the live run is drawn as a loss chart, each backend's ledger as a timeline, a graph opens beside its report and stats with the CLI's own interactive page in a frame sandboxed to scripts alone (served from the server's `/graph/<name>` under a policy of its own), and knowledge records are searched (the top 5, never reranked).

## Non-goals

- **Not Claude's chat model.** A plugin cannot replace the model Claude runs on; chatting *with* a local model stays in Apogee's own front ends. The mod offers local models as tools.
- **No ports, no cloud sessions.** The mod drives the binary over pipes on the machine it runs on; it is not installed into cloud sessions, where the binary and models do not exist. *Revised 2026-12-05 (the user's call, from the browser-UI spike):* one narrow exception, the browser UI's web server: `127.0.0.1` only, token-gated, allowlisted commands, the binary still driven over pipes, and nothing of it reachable from another machine.
- **No capability of its own.** The repo's parity law: a wanted capability is built in the CLI first, then surfaced.

## Principles

- **A client of the binary** (the ⚠ invariant): documents and machine mode in, commands out, tolerant reads, no secrets.
- **Turns are never blocked**: long runs launch, toast and poll — a training run or a big completion must not stall the conversation.
- **Honest about absence**: no binary, no models, a cloud session — each a stated condition with its hint, never a crash.

## Success criteria

- Claude completes a prompt through a local backend mid-conversation (`apogee_complete`, 1b).
- `/apogee check` shows the doctor's rows (1b).
- The pane survives a training run without blocking a turn (1c).

Written 2026-11-22, at v0.2.1's pre-merge docs pass, in the words the shape was recorded in, since 1a–1d have shipped; the live look at each, on Claude Code 2.1.326 or newer, is still to come (ROADMAP 1a–1c). Core surface 5 was added 2026-11-28, when 2a shipped; its first live install is still to come too. Surfaces 2 and 3 grew the same day, when 2b shipped: the graphs and knowledge words, and the pane's Knowledge section; their live look is still to come. Surface 6 was added and surface 3 rewritten 2026-12-08, when 3d shipped (3a and 3b had built the server and the page); the live look at `/apogee web` and the glance is still to come.
