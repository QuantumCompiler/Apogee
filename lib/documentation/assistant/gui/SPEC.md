# Apogee GUI — Project Spec

The product spec: what the Apogee GUI is, what it is for, and the principles that shape it. The high-level plan and progress board are in [ROADMAP.md](../darwin/ROADMAP.md); the work queue is [Jira](../../backlog/README.md) (one issue per pending item, the Apple apps' labelled `queue-darwin`); shipped work is recorded in [MILESTONES.md](../darwin/MILESTONES.md); how to work in the repo is in [CLAUDE.md](../darwin/CLAUDE.md). The harness itself — the product the GUI fronts — is specced in [`assistant/cli/SPEC.md`](../cli/SPEC.md).

---

## One-liner

**The Apogee GUI** is the graphical face of the harness: one native application per platform that drives the `apogee` CLI — over its stdio machine mode on the same machine, or, as an opt-in add-on, over an authenticated connection to the person's own Apogee server — the harness's capabilities rendered graphically, owned by the CLI, reimplemented nowhere.

*Revised 2026-11-07 (the user's call, from that day's Apple-platforms spike):* the GUI reaches the CLI one of two ways. **Locally**, as a child process over stdio, which is unchanged, still the default on the Mac, and complete on its own. **Remotely**, over an authenticated network connection to `apogee serve` on the person's own hardware. The second is an add-on, never the only way the application runs. On the Mac it is opt-in. On iPhone and iPad, which cannot start another program, it is the only way: those apps are clients of the person's Apogee server. The goal is **v0.3.0: macOS, iPadOS and iOS (the iPhone, the foldable iPhone included) fully working** (the target moved from v0.3.0 to v0.2.5, the user's call, 2026-11-18, and back to v0.3.0 on 2026-12-09, the user's call, when the CLI's Apogee-tuned training took v0.2.5). Linux, Windows and Android follow it.

*Added 2026-12-08 (GUI 7d):* the Apple apps' client core -- the protocol, the transports, the sessions, the reads and the jobs below Presentation -- is **ApogeeKit**, a Swift package ([reference/darwin/apogeekit.md](../../reference/darwin/apogeekit.md)) that other apps embed to use Apogee as their AI back end, and that the Mac app links too: one implementation, tested by Apogee, adding no capability the CLI does not own.

## Background

Apogee was built CLI-first and docs-first, with the GUI designed in from the start as a *client*: the machine mode exists precisely so a front end can drive the CLI over stdin/stdout — a JSONL protocol with a published schema (`machine-schema.json`, printed by the binary and shipped in every archive), additive growth as law, and the whole capability surface behind it. The GUI effort opened 2026-10-20 (the user's call), after v0.1.9 shipped the CLI's desktop-parity capabilities. The shape this enables: the GUI is thin and honest — every session, model operation, read and long-running job is the CLI's own, so the CLI's test suite vouches for what the GUI shows.

## Core surfaces

1. **The desktop application** — one per platform (`darwin`, `linux`, `windows`), each the same product: Apogee's sessions and operations in a graphical shell, over the machine-mode child, or, pointed at a server, over its connection (the Mac's own files and shell then offered to the server's agent as device tools, as Claude Code's are; the user's call, 2026-11-07).
2. **The mobile applications** *(added 2026-11-07, the user's call)* — iPhone, the foldable iPhone included, and iPad. They are clients of the person's own Apogee server only, the same product in layouts for each size. They are built from the macOS app's Swift code (`lib/src/darwin`), whose layers below Presentation are already free of AppKit.
3. **The server window** *(added 2026-11-14, the user's call, from the admin-mode and people spike)*: on the Mac that serves, a separate "Apogee Server" window beside the harness window. It administers that Mac's server through the local CLI over pipes: the server itself (status, start and stop as a background service, how clients connect), devices and apps with their scopes and pending pairings, activity and the audit trail, and people with their access. It is offered only on that Mac, never on iPhone or iPad.

## Scope (in)

- **Driving sessions:** chat and execute over the machine-mode protocol — turns, streaming, thinking, tool narration, asks answered from the UI, cancellation.
- **Rendering the reads:** the CLI's `--output-format json` documents (models, chats, suites, check, agents, MCP, tasks, graphs …) as native views.
- **Long-running work:** the CLI's jobs (pulls, conversions, training, video) narrated with progress and cancel, through the protocol's own events.

**The first release's cut** *(stated 2026-10-26, from what shipped; 4l)*: v0.2.0 carries the macOS application -- the first spike's split as the user settled it (macOS first, Swift and SwiftUI, unsigned ad-hoc) and everything built on it: every screen of the design (Milestones A and B), a classified place for every CLI command (Milestone C), MLX kinds (Milestone D) and the CLI/GUI audit's findings fixed (Milestone E). Linux and Windows wait for their own work.

## Non-goals

- **No capability of its own.** The GUI never calls a provider, stores a model, edits config outside the CLI's one path, or grows a feature the CLI lacks — a wanted capability is built in the CLI first, then rendered. (The repo's parity law.)
- **No HTTP path for local work.** Local front-ends are pipes; `apogee serve` is for remote deployments. The GUI spawns the binary; it does not connect to a local server. (The never-listens law.) *Clarified 2026-11-07:* a connection to the person's server is remote work, the add-on above. A Mac with Apogee installed keeps its pipes, and the app never connects to a server on its own machine.
- **No server requirement** *(added 2026-11-07, the user's call)*: the server is an add-on. A failure is anything that makes the CLI or the Mac app need a server, a network or an account to do what they do today, even if the rest technically works.

## Principles

- **Thin client, honest renderer.** The GUI shows what the protocol says — states, errors and refusals in the CLI's own words — and invents nothing on top.
- **Additive protocol, tolerant client.** Unknown events and fields are tolerated, never fatal; a GUI version never requires a breaking protocol change (the CLI's ADR 0006, consumed).
- **Native per platform.** Each app feels at home on its OS — the macOS app is Swift and SwiftUI (the user's call, 2026-10-20). Whether linux/windows share anything beyond ADR 0001's shape is decided when their work opens.
- **Full parity** *(added 2026-10-20 — the user's call, from the first hands-on run of the built app)*: the GUI is meant to do **everything and anything the CLI and TUI do**. Every capability the CLI offers a person has a classified place in the GUI — a screen, the console, or a recorded carve-out with its reason — held mechanically by ADR 0003 and its `ParityTable` since 2a (2026-10-20). "The design doesn't show it" is a reason to grow the design per its own new-screen law, never to drop a capability.

## Success criteria

*(Written 2026-10-26 from behaviors the shipped app has, each traceable to its milestone; 4l.)*

- **A conversation is the app's and the CLI's at once.** A person opens a chat, drives a turn, answers the model's questions and stops it, entirely in the app, with the CLI's own session files as the record; a reopened conversation shows its earlier turns (1c, 1f, 1g and M7; Milestones A and B).
- **Every command has its place.** Each command the CLI offers a person is a screen, the console or a carve-out with its reason, and the app's suite fails the day the binary grows one unclassified (2a, ADR 0003; Milestone C).
- **Long work is supervised.** Pulls, conversions, quantizations, training runs, pipelines and media renders run as jobs with progress and Stop, are on the monitor, and end when stopped (1i, 2i, 4c and 4j; Milestones B, C and E).
- **The app says what the binary says.** Refusals, warnings and capabilities reach the person in the CLI's words, read from the binary -- its capabilities at launch -- never assumed (4b and 4k; Milestone E).
- **Nothing is lost to the app's own moves.** Leaving a place never ends a private conversation without the person's say, and quitting ends every child the app started (4a and 4c; Milestone E).
