# APP-10e · The server window: Activity and Audit

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Apple apps · macOS |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | The Apogee Server window, third part (`BusinessServer`, `PresentationServer`'s Activity and Audit, the parity table's `serve activity` and `audit` rows) |
| **Labels** | `admin-mode` `parity` `metadata-only` |
| **Epic** | Track 10 · the server window |
| **Blocked by** | — ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) shipped 2026-12-08) |
| **Blocks** | — |
| **Reporter** | The user's call, from the admin-mode and people spike (2026-11-14) |
| **Created** | 2026-11-14 |

---

## Summary

The Mac that serves has no screen for what its server is doing or what changed on it: 62e's connections and activity and 62f's audit are read only at a prompt. This item, the third of the three parts the server window was split into (2026-12-08), builds the window's **Activity** and **Audit** places in [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)'s window, each shown when the binary offers its read and otherwise a line naming the release that brings it: Activity polled while visible, metadata only with the honesty line; Audit newest first, filtered by who and by kind, read-only.

## Description

### User story

**As** a person using Apogee whose Mac runs their Apogee server,
**I want** the Apogee Server window to show who is connected and what each credential has used, and who changed, approved or used what,
**so that** I can see what my server is doing without ever seeing anyone's prompts or answers.

### Background

The user's call, 2026-11-14, from the admin-mode and people spike: the Mac that runs the person's Apogee server gets an **admin mode**, a separate **"Apogee Server"** window that drives the **local** CLI over pipes ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces, item 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces, item 4, "Revised again 2026-11-14"). Among the defaults the user took that day: an audit kept 90 days of who, what and when, without request contents. [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew the window; on 2026-12-08 the user chose to split the build into three parts and build them in order. [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) builds the window, its modules, keys and Server place, and [10d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window) Devices and Apps; this part adds Activity and Audit, built as 10a draws them.

### Evidence

1. **Nothing the places would read existed on the spike's binary** (2026-11-14, `apogee 0.2.0 (b37b0a9f)`, a scratch `APOGEE_HOME`, mock backend only): with the bearer, the admin plane's `/v1/admin/connections` answered 404, and the window may not use the port in any case ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals). The reads are 62e's and 62f's, over pipes.
2. **Re-measured at the split, 2026-12-08, at `6b5b5f10`** (reading the tree; nothing run):
   - 7c's server fixture (`tests/presentation/shell/Fixtures/server-commands.json`) lists `serve activity` and `audit list` as the binary's leaves: 62e's read is a verb under `serve`, and 62f's word is the top-level `audit`.
   - `audit` is already a **console** row (`Parity.swift:118`, "audit list, read-only -- names and outcomes, never contents", `remote: .onServer` since 7c); `serve` is carved out whole (`:121`) until 10b gives it verb rows.

### Split first

This item is the third of the three documents the server window (10b's whole design, `server-window.md`, retired 2026-12-08) was split into:
1. **The window, its way in, and Server** — [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server), this item's gate, shipped 2026-12-08.
2. **Devices and Apps** — [10d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window).
3. **Activity and Audit** — this document, 10e.

## Acceptance criteria

- [ ] **Given** a binary with 62e's and 62f's records, **when** I open Activity or Audit, **then** each shows them, metadata only with the honesty line; **given** a binary without them, **then** it shows a line naming the release that brings them.
- [ ] **Given** Activity is the visible place, **when** the window is visible, **then** it is read every two seconds, and never while the window is closed, minimized or fully occluded.
- [ ] **Given** Audit, **when** it reads, **then** it lists newest first, filtered by who and by kind, and offers no change.
- [ ] `ParityTable` holds 62e's `serve activity` and 62f's `audit` as `PresentationServer` screens, and the census test is extended.
- [ ] Every view of this part has a preview per state, and the suite passes hermetically.
- [ ] The darwin CLAUDE.md Codebase Map, DEVELOPER.md, ADR 0003 and MILESTONES are updated in the same change.

## Constraints

- **Nothing makes standalone use need a server or an account (the anti-goal).** These places exist only inside the server window, which is offered only on a Mac that serves ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)); the harness window is untouched.
- **Never listens; serving = server.** Every read here runs through 10b's runner over `ProcessSpawner`, never 7a's `RoutingSpawner`, never a socket or a `URLSession` ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals, No HTTP path for local work).
- **One config mutation path** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → One config mutation path). Both places are read-only; the app never writes a file in `APOGEE_HOME`.
- **Secrets are unleakable** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → Secrets are unleakable by construction). No activity or audit row, view-model or fixture holds a pairing code, a token or a hash.
- **Additive, tolerant client** (the CLI's [ADR 0006](../../../../adrs/cli/backwards-compatibility.md); [GUI SPEC](../../../../assistant/gui/SPEC.md) → Principles). A place whose verb the binary lacks shows 10a's fallback line naming the release that brings it, never an empty place and never an error. Unknown fields in every document are kept and ignored.
- **Parity** (the CLI's [ADR 0002](../../../../adrs/cli/mode-parity.md); the GUI's [ADR 0003](../../../../adrs/gui/parity.md)). Everything here is a verb a person can type at a prompt. `ParityTable` stays the one source of the console's refusals, and the census and the fixture move in the same change as the rows.
- **The layers** ([ADR 0001](../../../../adrs/gui/layer-enforcement.md); [ADR 0002](../../../../adrs/darwin/presentation-mvvm.md); [ADR 0004](../../../../adrs/darwin/module-schemes-and-previews.md)). The documents go in 10b's `BusinessServer`, the places in its `PresentationServer`, as 10b's layer rules say; every view has a named `#Preview` per visible state, over the recorded documents, inside `#if DEBUG`.
- **The words.** "Role" appears nowhere in the window, because in Apogee it means model roles.
- **Metadata, never contents.** No place shows a prompt, an answer, a file name or a chat's text. Activity says plainly that anyone who controls this Mac can still read its disk (10a's line).
- **The dev channel** ([darwin CLAUDE.md](../../../../assistant/darwin/CLAUDE.md#development-runs-on-the-dev-channel); [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel)). A development build's window reads `apogee-dev`'s server over `~/.apogee-dev`, never the release server. Tests are hermetic. Any probe uses a scratch `APOGEE_HOME`, never `~/.apogee` or `~/.apogee-dev`, and never `launchctl`.

## Technical approach

Paths under `lib/src/darwin/`.

| File | Change |
|---|---|
| `source/business/server/` · `ActivityRows`, `AuditEntries` | 62e's and 62f's documents |
| `source/business/server/` · `ServerVerbs` | Gains `serve activity` and `audit list` argv |
| `source/presentation/server/ViewModels/` | `ActivityViewModel` and `AuditViewModel`; `ServerPlace` and `ServerKeyMap` gain Activity (⌘4) and Audit (⌘5) |
| `source/presentation/server/Views/` | One view per place (`ActivityView`, `AuditView`) |
| `source/presentation/server/Previews/` | Fakes and slices of the recorded documents |
| `source/presentation/shell/ViewModels/Parity.swift` | 62e's `serve activity` as a verb row under 10b's split `serve`, and `audit` as a `PresentationServer` screen in place of its console row |
| `scripts/refresh-server-fixtures.sh` | Records this part's reads |

**`Parity.swift`.** New rows in this part: 62e's `serve activity` and 62f's verb (`audit`), each with 7c's remote meaning.

**Reference.**

- The track: [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built), the boards (the `server:activity` and `server:audit` entries); [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server), the window this part builds into.
- The CLI words it reads:
  - [62e](../../../../assistant/cli/MILESTONES.md#2026-12-05--connections-and-activity-backlog-item-62e-who-is-connected-to-the-running-server-and-what-each-credential-has-used), `serve activity` (its consumed decision: how the window shows activity and how often it polls);
  - [62f](../../../../assistant/cli/MILESTONES.md#2026-12-05--audit-log-backlog-item-62f-who-changed-approved-or-used-what), the audit.
- In-house precedents: the monitor overlay, read every two seconds while open and never while closed.

**Docs when it ships** (in the same change): [ADR 0003](../../../../adrs/gui/parity.md) (the `serve activity` and `audit` rows); the darwin [CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) Codebase Map and DEVELOPER.md.

## Testing

- **Hermetic view-model tests** (Swift Testing, `lib/scripts/cicd.sh --app darwin --test`), over a scripted runner and the recorded documents, never the binary or a window:
  - each place's states;
  - a refused read drawn in the CLI's words;
  - each fallback against a binary that lacks the verb;
  - Activity polled only while visible.
- **Never the port:** 10b's recording spawner shows every spawn of this part is the local binary's argv.
- **Parity:** `serve activity` and `audit list` are not refused; bare `serve` still is; the census is extended to this part's rows.
- **Previews** (ADR 0004): a named `#Preview` for every state 10a draws for this part (`server:activity`, `server:audit`, and these places' fallbacks in `server:older`), over slices of the recorded documents.
- **The fixtures.** 10b's `scripts/refresh-server-fixtures.sh` records this part's reads into `tests/business/server/Fixtures/`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What are the activity and audit documents and verbs? | `(consumed decision)` | [62e](../../../../assistant/cli/MILESTONES.md#2026-12-05--connections-and-activity-backlog-item-62e-who-is-connected-to-the-running-server-and-what-each-credential-has-used)'s and [62f](../../../../assistant/cli/MILESTONES.md#2026-12-05--audit-log-backlog-item-62f-who-changed-approved-or-used-what)'s; the window reads them in those documents' words |
| The look, the keys (Activity ⌘4, Audit ⌘5), the honesty line and every fallback line? | `(consumed decision)` | [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built)'s |
| What is the remote meaning of the new rows? | `(consumed decision)` | [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server)'s classification, extended by the CLI's 62g |
| How the window learns what the binary offers, and what polls and how often | `(consumed decision)` | [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)'s defaults |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Specced from the admin-mode and people spike, on the user's calls. | the spec |
| 2026-11-14 | **An admin mode** is a separate "Apogee Server" window in the macOS app, offered only on the Mac that serves, driving the local CLI over pipes. | the user |
| 2026-11-14 | **Placement:** the server console (CLI track 62; darwin/macos 10a and 10b) and people and access (CLI track 63; darwin/macos 10c), both in v0.2.4. Nothing already queued is renumbered. | the user |
| 2026-11-14 | **Defaults the user took:** an audit kept 90 days of who, what and when, without request contents; the owner sees members' metadata, never chat contents, and is told honestly that whoever controls the server Mac can still read its disk. Activity and Audit show metadata only. | the user |
| 2026-11-14 | **Standing law:** remote use is an add-on. The CLI alone and the Mac app over pipes stay complete and need no server. | the user |
| 2026-11-14 | **Split first** into three documents: more than one session builds to the bar. Activity and Audit are tolerant of 62e and 62f, so each place lights up when its verb arrives. | the spec |
| 2026-11-18 | Moved here from v0.2.6 when the releases were merged. | the user |
| 2026-11-21 | Re-worded by design 1t: 10a's boards are the design app's (its `server` module, presets and gallery entries). | design 1t (default) |
| 2026-12-08 | **Split and build** (the user's call, 2026-12-07): split from 10b's whole design (`server-window.md`, retired) as the third of the three documents its Split first section listed, with the id 10e, the track's next unused letter after 10d (mirroring the CLI's split of 63b into 63b, 63f and 63g, 2026-12-05). Gated on [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) alone, whose window, modules, runner and polling it builds into; tolerant of CLI 62e and 62f, both shipped 2026-12-05. It gates nothing: 10c reads 62e's activity rows itself. | the user |
| 2026-12-08 | **What already shipped settled** (the split's re-reading, Evidence 2; the design kept): 62f's verb is `audit list`, under a top-level `audit` that has been a console row since 62f shipped and `onServer` since 7c, so this part moves `audit` from console to screen; 62e's is `serve activity`, a verb row under 10b's split `serve`; 10a drew `server:activity` and `server:audit` and recorded their gaps Closed, so the fallback lines are for an older apogee only. | default |
| 2026-12-08 | **10b shipped** ([Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)): this part's gate is met, so it is 🟢 Ready. `serve activity` is already a verb row queued for this item (`.queued(item: "10e")`), to flip to its screen here; the confirms' "Anything connected now is dropped" gains 62e's count when Activity's read lands. | default |

## Out of scope

- The window, its way in, keys and Server ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server))
- Devices and Apps ([10d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window))
- People and its usage (10c, CLI 63a and 63c)
- Any change made from Activity or Audit (both read-only)
- The window on iPhone or iPad (never offered)
- The Linux and Windows apps' server windows (after v0.2.5)
- Any CLI change

## Links

- **Blocked by:** — (10b shipped 2026-12-08, [Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)) · **Blocks:** —
- **Split siblings:** [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) (the window and Server) and [10d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window) (Devices and Apps)
- **Tolerant of:** [CLI 62e](../../../../assistant/cli/MILESTONES.md#2026-12-05--connections-and-activity-backlog-item-62e-who-is-connected-to-the-running-server-and-what-each-credential-has-used), [CLI 62f](../../../../assistant/cli/MILESTONES.md#2026-12-05--audit-log-backlog-item-62f-who-changed-approved-or-used-what)
- **Amends:** [ADR 0003](../../../../adrs/gui/parity.md) (the `serve activity` and `audit` rows)
- **Follows from:** the admin-mode and people spike (2026-11-14); [GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces 4
- **Relates to:** [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server); [10c](people-screens.md), whose People shows each member's activity from 62e directly
