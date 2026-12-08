# APP-10d · The server window: Devices and Apps

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Apple apps · macOS |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | The Apogee Server window, second part (`BusinessServer`, `PresentationServer`'s Devices and Apps, the pairing and scope sheets, the parity table's `devices` and `apps` rows) |
| **Labels** | `admin-mode` `parity` `pairing` |
| **Epic** | Track 10 · the server window |
| **Blocked by** | — ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) shipped 2026-12-08; [CLI 62h](../../../../assistant/cli/MILESTONES.md#2026-12-06--local-admin-reads-backlog-item-62h-what-a-local-admin-screen-reads) shipped 2026-12-06) |
| **Blocks** | [10c](people-screens.md) |
| **Reporter** | The user's call, from the admin-mode and people spike (2026-11-14) |
| **Created** | 2026-11-14 |

---

## Summary

The Mac that serves has no screen for the devices and apps paired to its server: today `devices` and `apps` are typed in the console, and their `pair` verbs are refused there. This item, the second of the three parts the server window was split into (2026-12-08), builds the window's **Devices** and **Apps** places in [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)'s window: the lists with pending pairings, the pairing sheet with the code and a QR the app draws, rename, revoke and cancel, each app's scope beside what it asked for with Grant and the scope editor, and 62g's mark; and it makes `devices` and `apps` screens of `PresentationServer`.

## Description

### User story

**As** a person using Apogee whose Mac runs their Apogee server,
**I want** the Apogee Server window to list the devices and apps paired to my server, pair a new one with a code or a QR, and rename, revoke and scope them,
**so that** I can admit and manage what reaches my server from the app, without the code ever leaving the one sheet that shows it.

### Background

The user's call, 2026-11-14, from the admin-mode and people spike: the Mac that runs the person's Apogee server gets an **admin mode**, a separate **"Apogee Server"** window that drives the **local** CLI over pipes ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces, item 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces, item 4, "Revised again 2026-11-14"). [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew it; on 2026-12-08 the user chose to split the build into three parts and build them in order. [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) builds the window, its modules, keys and Server place; this part adds Devices and Apps, built as 10a draws them, and changes the parity law so `devices` and `apps` become screens of this window. Activity and Audit are [10e](server-window-activity-and-audit.md)'s, People [10c](people-screens.md)'s, which builds on this part's places and sheets.

### Evidence

**A10 — nowhere to put devices and apps.** The track closes the spike's wall A10; this part closes its devices-and-apps half. Measured 2026-11-14 at `4acf4a2b`, plus a probe on the built binary (`apogee 0.2.0 (b37b0a9f, 2026-11-09, macos-arm64)`) in a scratch `APOGEE_HOME`, mock backend only:

1. **`devices` is queued as carved out, and `apps` has no classification.** 7a's recorded default classifies `devices` "as carved out beside `serve`" because "a pairing code is minted only on the server's own terminal" ([7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server) (Open questions, the default classifying `devices` as carved out beside `serve`)). 59a says otherwise: the code "appears only on the server's own terminal, or on a local front end over pipes (`devices pair --json`)" ([paired-devices.md](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices) (Open questions, the default that a pairing code is never minted over HTTP)). No GUI document classifies `apps` (59f's `apps pair|list|scope|revoke`, [paired-apps-with-scopes.md](../../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves) (Technical approach, `apps_cmd.h/.cpp`: the `apps pair`, `list`, `scope` and `revoke` verbs)). On the probe, `devices list` and `apps list` exit 109 ("The following arguments were not expected"), and `__complete ""` answers 30 words, neither among them. When 59a and 59f land, the parity suite forces both words to be classified. The recorded default would then carve out exactly the screen admin mode needs.
2. **Admin lists cannot show a secret.** 59a's `DeviceView` and 59f's `AppView` structurally lack the hash ([paired-devices.md](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices) (Constraints, Secrets are unleakable by construction: `DeviceView` structurally lacks the hash); [paired-apps-with-scopes.md](../../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves) (Constraints, Secrets are unleakable by construction: the app's view structurally lacks the hash)).
3. **Re-measured at the split, 2026-12-08, at `6b5b5f10`** (reading the tree; nothing run):
   - `devices` and `apps` are already classified, as **console** rows, not carve-outs, since [2026-11-30's parity entry](../../../../assistant/darwin/MILESTONES.md#2026-11-30--devices-and-apps-have-their-places-and-their-pair-verbs-are-refused-from-cli-59a-59f-59g) (`Parity.swift:115-116`, each `remote: .onServer` since 7c), noting "the server window that will show them is darwin 10a–10b".
   - The console refuses `devices pair` and `apps pair` by their own words (`Parity.swift:150-153`), mirroring the CLI exec line's refusals (`tui_parity.cpp:176-181`, "a pairing code is a live credential … never into the shell's runner, which keeps a command's output on screen and in its scrollback"), and `ParityTests`' `refusalSetIsTheExecLines` holds the app's set to the CLI's word for word.
   - 7c's server fixture (`tests/presentation/shell/Fixtures/server-commands.json`) lists `devices list|pair|rename|revoke|admin|pending|pending cancel` and `apps list|pair|rename|revoke|scope` as the binary's leaves.

### Split first

This item is the second of the three documents the server window (10b's whole design, `server-window.md`, retired 2026-12-08) was split into:
1. **The window, its way in, and Server** — [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server), this item's gate, shipped 2026-12-08.
2. **Devices and Apps** — this document, 10d.
3. **Activity and Audit** — [10e](server-window-activity-and-audit.md).

## Acceptance criteria

- [ ] **Given** the server window, **when** I open Devices, **then** it lists paired devices and pending pairings.
- [ ] **Given** Devices, **when** I press Pair, **then** it shows the code, a QR the app draws from 62h's payload, the addresses, port, pin and the CLI's expiry, and **when** the read-back shows it redeemed, **then** it turns to "Paired as <name>".
- [ ] **Given** a paired device or a pending pairing, **when** I rename it, revoke it (asked first, naming the device's apps) or cancel the pending pairing, **then** the change is made.
- [ ] **Given** the server window, **when** I open Apps, **then** it shows each scope beside what the app asked for, with Grant and the scope editor.
- [ ] **Given** a binary with 62g's mark, **when** I look at a device, **then** it offers "May administer from this device"; **given** a binary without it, **then** the control shows 10a's fallback line.
- [ ] `devices` and `apps` are `PresentationServer` screens in `ParityTable`, and 7a's line is marked amended.
- [ ] Every view of this part has a preview per state, the suite passes hermetically, and no code or secret is found outside the pairing sheet.
- [ ] The darwin CLAUDE.md Codebase Map, DEVELOPER.md, ADR 0003 and MILESTONES are updated in the same change.

## Constraints

- **Nothing makes standalone use need a server or an account (the anti-goal).** These places exist only inside the server window, which is offered only on a Mac that serves ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)); the harness window is untouched.
- **Never listens; serving = server.** Every read and change here runs through 10b's runner over `ProcessSpawner`, never 7a's `RoutingSpawner`, never a socket or a `URLSession` ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals, No HTTP path for local work).
- **One config mutation path** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → One config mutation path). Every change is the CLI verb that makes it: `devices rename|revoke` and `devices pending cancel` (59a, 62h), `apps scope|rename|revoke` (59f, 62h), and 62g's mark. Each change is read back, as Settings' panes are. The app never writes a file in `APOGEE_HOME`.
- **Secrets are unleakable** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → Secrets are unleakable by construction; [darwin CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) → The GUI is a machine-mode client). The pairing code and the QR payload's `secret` exist only in the pairing sheet's view-model, for the sheet's life, from the stdout of the `pair` that minted them (62h). They are never in `Preferences`, the system log, a toast, the console's history, a list, an activity or audit row, or a fixture (see Testing). No view-model has a field for a token or a hash.
- **Additive, tolerant client** (the CLI's [ADR 0006](../../../../adrs/cli/backwards-compatibility.md); [GUI SPEC](../../../../assistant/gui/SPEC.md) → Principles). A place or control whose verb the binary lacks shows 10a's fallback line naming the release that brings it, never an empty place and never an error. Unknown fields in every document are kept and ignored.
- **Parity** (the CLI's [ADR 0002](../../../../adrs/cli/mode-parity.md); the GUI's [ADR 0003](../../../../adrs/gui/parity.md)). Everything here is a verb a person can type at a prompt. `ParityTable` stays the one source of the console's refusals, and the census and the fixture move in the same change as the rows.
- **The layers** ([ADR 0001](../../../../adrs/gui/layer-enforcement.md); [ADR 0002](../../../../adrs/darwin/presentation-mvvm.md); [ADR 0004](../../../../adrs/darwin/module-schemes-and-previews.md)). The documents go in 10b's `BusinessServer`, the places in its `PresentationServer`, as 10b's layer rules say; every view has a named `#Preview` per visible state, over the recorded documents, inside `#if DEBUG`.
- **The words.** "Connections" stays 7a's word for the servers a Mac connects to. "Role" appears nowhere in the window, because in Apogee it means model roles.
- **Metadata, never contents.** No place shows a prompt, an answer, a file name or a chat's text.
- **The dev channel** ([darwin CLAUDE.md](../../../../assistant/darwin/CLAUDE.md#development-runs-on-the-dev-channel); [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel)). A development build's window administers `apogee-dev`'s server over `~/.apogee-dev`, never the release server. Tests are hermetic. Any probe uses a scratch `APOGEE_HOME`, never `~/.apogee` or `~/.apogee-dev`, and never `launchctl`.

## Technical approach

Paths under `lib/src/darwin/`.

| File | Change |
|---|---|
| `source/business/server/` · `PairedDevices`, `PairedApps`, `PendingPairing`, `PairingTicket` | 59a's, 59f's and 62h's documents. `PendingPairing` has no field for a code. `PairingTicket` is the `pair` document (code, `qr_payload`, addresses, port, pin, expiry): its own type, non-`Codable` outward, never persisted |
| `source/business/server/` · `ServerVerbs` | Gains the `devices` and `apps` argv |
| `source/presentation/server/ViewModels/` | `DevicesViewModel`, `AppsViewModel`, `PairingViewModel` and `ScopeEditorViewModel`; `ServerPlace` and `ServerKeyMap` gain Devices (⌘2) and Apps (⌘3) |
| `source/presentation/server/Views/` | One view per place (`DevicesView`, `AppsView`), `PairSheet`, `ScopeSheet`, and the asked-first confirmations (revoke, naming a device's apps) |
| `source/presentation/server/Components/` | `PairingQRCode` (CoreImage's `CIQRCodeGenerator` over the payload's exact bytes, drawn and never written to disk) |
| `source/presentation/server/Previews/` | Fakes and slices of the recorded documents, the code and secret only as the one marked placeholder |
| `source/presentation/shell/ViewModels/Parity.swift` | `devices` and `apps` as `PresentationServer` screens, replacing their console rows (Decision log) |
| `scripts/refresh-server-fixtures.sh` | Records this part's reads, with the one placeholder rewrite (Testing) |

**`Parity.swift`.** New rows in this part: `devices` and `apps` as `PresentationServer` screens, replacing the console rows that stand where 7a's carve-out default would have been; their `RemoteMeaning` stays `onServer` (7c). The `devices pair` and `apps pair` refusals stay (Decision log).

**Reference.**

- The track:
  - [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built), the boards this builds from (the `server:devices`, `server:pending`, `server:pair`, `server:apps` and `server:scope` entries);
  - [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server), the window, modules, runner and keys this part builds into;
  - [10c](people-screens.md), which builds on this part's places and sheets (`--for`, the person column, the scope editor's ceiling).
- The CLI words it reads:
  - [62g](../../../../assistant/cli/MILESTONES.md#2026-12-06--administering-local-and-marked-devices-backlog-item-62g-administering-is-local-plus-the-devices-you-mark), the mark;
  - [62h](../../../../assistant/cli/MILESTONES.md#2026-12-06--local-admin-reads-backlog-item-62h-what-a-local-admin-screen-reads), pending pairings, the QR payload, rename, and the JSON policy reads (its consumed decisions: drawing the QR, the polling cadence, and classifying `devices` and `apps`);
  - [59a](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), [59f](../../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves) and [59d](../../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands).
- The app's side of a server: [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server), the client side's pair sheet, whose carve-out default this part amends.
- In-house precedents: the Models store's asked deletes (`DeletePlan`), for revoke.
- Prior art (the spike's `roles-prior-art`, 2026-11-14, from each product's official documentation unless marked): Plex's one owner with managed members (community pages) and Home Assistant's owner, admins and users shaped what 10c builds on this window; Nextcloud's "Devices & sessions" list (community pages), showing name, created and last used and never the secret, shaped Devices and Apps here.

**Docs when it ships** (in the same change): [ADR 0003](../../../../adrs/gui/parity.md) (the `devices` and `apps` rows); the darwin [CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) Codebase Map and DEVELOPER.md; [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server)'s carve-out default marked amended by this item.

## Testing

- **Hermetic view-model tests** (Swift Testing, `lib/scripts/cicd.sh --app darwin --test`), over a scripted runner and the recorded documents, never the binary or a window:
  - each place's states;
  - a refused read drawn in the CLI's words;
  - each fallback against a binary that lacks the verb;
  - every change read back;
  - a change queued behind another;
  - the asked confirmations naming what they drop.
- **Never the port:** 10b's recording spawner shows every spawn of this part is the local binary's argv.
- **Parity:** `devices list` and `apps scope` are not refused; `devices pair` and `apps pair` are still refused at the console with their reasons, while the pairing sheet runs them through the window's runner; the console row that stood for 7a's carve-out is gone; the census is extended to this part's rows.
- **Secrets:**
  - after a `PairingTicket` is shown and the sheet closes, a test finds the code and the payload's secret in no view-model, no `Preferences` key (an in-memory `KeyValueStore`), no log line the app writes, and not in the console's history;
  - a grep over `Previews/` and the fixtures finds no live-shaped code or secret outside the one marked placeholder.
- **Previews** (ADR 0004): a named `#Preview` for every state 10a draws for this part (`server:devices`, `server:pending`, `server:pair`, `server:apps`, `server:scope`, and these places' fallbacks in `server:older`), over slices of the recorded documents.
- **The fixtures.** 10b's `scripts/refresh-server-fixtures.sh` records this part's reads into `tests/business/server/Fixtures/`.
  - It replaces the minted code and the payload's `secret` with one fixed, marked placeholder of the same shape. This is the one rewrite, and the fixtures' README says so.
  - The same probe, run by hand on the gating binary, is how this part shows its gate has landed: `__complete ""` includes `devices` and `apps`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What is the mark? | `(consumed decision)` | [62g](../../../../assistant/cli/MILESTONES.md#2026-12-06--administering-local-and-marked-devices-backlog-item-62g-administering-is-local-plus-the-devices-you-mark)'s; the window reads it in that document's words |
| What are the pending rows, `qr_payload` and rename? | `(consumed decision)` | [62h](../../../../assistant/cli/MILESTONES.md#2026-12-06--local-admin-reads-backlog-item-62h-what-a-local-admin-screen-reads)'s; the window reads them in that document's words |
| The look, the sheets, the keys (Devices ⌘2, Apps ⌘3) and every fallback line? | `(consumed decision)` | [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built)'s |
| What is the remote meaning of the `devices` and `apps` rows? | `(consumed decision)` | [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server)'s classification (`onServer`, the server's own refusals its word), extended by the CLI's 62g |
| How the window learns what the binary offers, what polls, the queue of changes, and that the window's commands stay out of the console's history | `(consumed decision)` | [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)'s defaults |
| How often does the pairing sheet read? | `[default]` | The pairing sheet reads `devices pending` (or `apps`'s) every second while it is open, up to the CLI's expiry. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Specced from the admin-mode and people spike, on the user's calls. | the spec |
| 2026-11-14 | **An admin mode** is a separate "Apogee Server" window in the macOS app, offered only on the Mac that serves, driving the local CLI over pipes. | the user |
| 2026-11-14 | **Administering is local by default.** The owner may mark chosen paired devices as allowed to administer remotely (62g), which revises 59d's default that the admin plane keeps one token for any network caller. Otherwise the admin plane stays local-only. | the user |
| 2026-11-14 | **Placement:** the server console (CLI track 62; darwin/macos 10a and 10b) and people and access (CLI track 63; darwin/macos 10c), both in v0.2.4. Nothing already queued is renumbered. | the user |
| 2026-11-14 | **The People model (the agent's default, from the prior art):** the owner is implicit (the OS account that owns `APOGEE_HOME` on the server Mac), and members each have an allowance in 59f's `AppScope` shape, set from presets (Full, Family, Limited) rather than groups; a guest is a member on the Limited preset with nothing kept. | default |
| 2026-11-14 | **Standing law:** remote use is an add-on. The CLI alone and the Mac app over pipes stay complete and need no server. | the user |
| 2026-11-14 | **Split first** into three documents: a second scene, two modules, five places, the pairing and scope sheets, a preview per state, and a change to the parity law and its ADR are more than one session builds to the bar. Devices and Apps are gated on CLI 62h (the reads they need, behind which sit 59a and 59f). | the spec |
| 2026-11-14 | **7a's default is amended.** `devices` (and `apps`, unclassified until now) are screens of the server window, not carve-outs. 59a mints a code for "a local front end over pipes" ([paired-devices.md](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices) (Open questions, the default that a pairing code is never minted over HTTP)), and the server window is that front end. The amendment lands in this part, with 7a's line marked in the same change. | the spec |
| 2026-11-18 | Moved here from v0.2.6 when the releases were merged. | the user |
| 2026-11-21 | Re-worded by design 1t: 10a's boards are the design app's (its `server` module, presets and gallery entries). | design 1t (default) |
| 2026-12-08 | **Split and build** (the user's call, 2026-12-07): split from 10b's whole design (`server-window.md`, retired) as the second of the three documents its Split first section listed, with the id 10d, the track's next unused letter (mirroring the CLI's split of 63b into 63b, 63f and 63g, 2026-12-05). Gated on [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server), whose window, modules and runner it builds into, and on CLI 62h, shipped 2026-12-06. It gates [10c](people-screens.md), whose People place pairs for a person through this part's sheet and caps this part's scope editor. | the user |
| 2026-12-08 | **What already shipped settled** (the split's re-reading, Evidence 3; the design kept): 7a kept `devices` as it stood (*flagged* in its record) rather than carving it out, since 2026-11-30's parity entry had already made `devices` and `apps` console rows with their `pair` verbs refused, so this part moves them from console to screen rather than from carve-out to screen; 7c made both rows `onServer`; 10a drew `server:devices`, `server:pending`, `server:pair`, `server:apps` and `server:scope`, the QR as a labelled frame the Mac draws with `CIQRCodeGenerator`, and its Devices and Apps gaps are recorded Closed. | default |
| 2026-12-08 | **The console keeps refusing `devices pair` and `apps pair`** (the split's default, flagged for veto): the parent's test said "`devices pair` is not refused" when `devices` was to stop being a whole-word carve-out; but the app's refusals are held word for word to the CLI exec line's (`refusalSetIsTheExecLines`), which refuses both, and the Secrets constraint keeps the code out of the console's history. So the console still refuses them, and the pairing sheet runs `pair` through the window's own runner. | default |
| 2026-12-08 | **10b shipped** ([Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server)): this part's gate is met, so it is 🟢 Ready. It builds into what 10b left: `ServerPlace` gains `devices` and `apps` at ⌘2 and ⌘3, `ServerVerbs` and `refresh-server-fixtures.sh` gain their reads, `ServerReader.verbs(of:)` asks `__complete devices ""` and `__complete apps ""` (10b asks only `serve`'s), and the parity table's verb rows (ADR 0003, 2026-12-08) are there for any family it splits. | default |

## Out of scope

- The window, its way in, keys and Server ([10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server))
- Activity and Audit ([10e](server-window-activity-and-audit.md))
- People, presets, allowances, pairing for a person (`--for`) and the scope editor's per-person ceiling (10c, CLI 63a and 63c)
- The client side's Connections pane, pair sheet and indicator (7a)
- A server window opened over a connection from a marked device (62g lets the CLI administer from one; a window for it is not queued)
- The window on iPhone or iPad (never offered)
- The Linux and Windows apps' server windows (after v0.2.5)
- Any CLI change

## Links

- **Blocked by:** — (10b shipped 2026-12-08, [Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server); CLI 62h shipped 2026-12-06, [Milestone AX](../../../../assistant/cli/MILESTONES.md#2026-12-06--local-admin-reads-backlog-item-62h-what-a-local-admin-screen-reads)) · **Blocks:** [10c](people-screens.md)
- **Split siblings:** [10b](../../../../assistant/darwin/MILESTONES.md#2026-12-08--server-window-and-server-place-backlog-item-10b-the-apogee-server-window-its-way-in-and-server) (the window and Server) and [10e](server-window-activity-and-audit.md) (Activity and Audit)
- **Tolerant of:** [CLI 62g](../../../../assistant/cli/MILESTONES.md#2026-12-06--administering-local-and-marked-devices-backlog-item-62g-administering-is-local-plus-the-devices-you-mark)
- **Amends:** [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server)'s default that carves out `devices`; [2026-11-30's parity entry](../../../../assistant/darwin/MILESTONES.md#2026-11-30--devices-and-apps-have-their-places-and-their-pair-verbs-are-refused-from-cli-59a-59f-59g) (console rows become screens); [ADR 0003](../../../../adrs/gui/parity.md)
- **Follows from:** the admin-mode and people spike (2026-11-14), closing its wall A10 with 10b; [GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces 4
- **Relates to:** [59a](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), [59f](../../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves), [59d](../../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands); [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server)
