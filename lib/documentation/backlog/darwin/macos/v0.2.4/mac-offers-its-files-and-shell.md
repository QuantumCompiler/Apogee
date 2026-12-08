# APP-7b · The Mac offers its own files and shell to a server session

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Apple apps · macOS |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | Sessions on a server › device tools (`BusinessDevice`), Settings › This Mac |
| **Labels** | `device-tools` `server-session` `permissions` |
| **Epic** | Track 7 · the Mac as a client |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The user's vision and calls, from the Apple-platforms spike and brainstorm (2026-11-07) |
| **Created** | 2026-11-07 |

---

## Summary

A Mac pointed at the person's server today cannot let the server's model touch the Mac's files: no driver line returns a tool result, and the server refuses tools from a client. This item is the Mac's side of the CLI's device tools ([60b](../../../../assistant/cli/MILESTONES.md#2026-12-05--device-tools-backlog-item-60b-a-connected-device-offers-its-own-files-and-shell)): the person grants a folder per project, the Mac runs the server's calls there with its own local `apogee`, and asks about each one in the session window on the permission card a local session already uses, marked **On this Mac**.

## Description

### User story

**As** a person using Apogee whose Mac points at their own server,
**I want** a server session I open in a project on my Mac to read, edit and run commands in that project's folder on the Mac, asking me about each call,
**so that** when I ask it to change a project on the Mac, the files that change are the Mac's, and nothing happens on them without my yes.

### Background

The user's vision, 2026-11-07: Apogee as a private, self-hosted harness that feels like Claude on every device the person owns, with one strong machine serving the person's own desktops and phones. The user's call on where the work happens: **server tools by default, and a connected desktop offers its own files and shell**, as Claude Code's are. When the Mac points at the person's server and the person asks it to change a project on the Mac, the files that change are the Mac's.

The CLI's [60b](../../../../assistant/cli/MILESTONES.md#2026-12-05--device-tools-backlog-item-60b-a-connected-device-offers-its-own-files-and-shell) makes that a protocol: a server session may call tools that a connected device runs. This item is the Mac's side of it. The person grants a folder per project, the Mac runs the server's calls there, and the Mac asks about each one in the session window on the permission card a local session already uses.

It delivers:
- a grant per project, made in the session window when a session on a server opens in a folder on the Mac;
- the Mac's device tools offered only to a server session that holds a grant;
- each device call run by the Mac's own local `apogee` in that folder and asked about on the same card, marked **On this Mac**;
- the grants listed in Settings with Revoke, which takes effect at once;
- nothing offered when the session is local.

### Evidence

**W6 — the app side of device tools.** Re-measured 2026-11-07 at `4f92316d` (the branch binary `apogee 0.2.0 (4f92316d, 2026-11-07, macos-arm64)`, a scratch `APOGEE_HOME`, the mock backend):

1. **No driver can run a tool today.** The schema the binary prints (`apogee __machine-schema`, schema `2026-11-01`) lists the lines a driver may write: `user`, `answer`, `attach`, `hello`, `cancel`, `detach`, `set` and `compact`. None of them returns a tool result. Every tool runs inside the child, in the child's working directory. The app sets that directory when it starts a session (`source/business/session/ApogeeClient.swift:78`, applied at `source/infrastructure/process/ProcessSpawner.swift:82-83`). `hello`'s `wants` list is sent (`ApogeeClient.swift:83`), but it "changes nothing in this release" ([machine-mode.md](../../../../reference/cli/machine-mode.md), `:633-642`).
2. **The server refuses tools from a client.** The probe sent one `tools` entry to `serve` on the mock and got `{"error":{"message":"client-side tools are not supported: the server runs its own tool loop and returns only the final answer (tool_mode selects it)","type":"invalid_request_error"}}` (`presentation/httpserver/handler.cpp:648-652`; [http-api.md](../../../../reference/cli/http-api.md) `:86`). Served tools run on the server only, and "nobody can answer a permission prompt on a served request" (`:27`). So a Mac pointed at a server today cannot let the server's model touch the Mac's files.
3. **The card is already there; nothing feeds it from a server.** The `question` event's `kind`, `tool`, `target`, `outbound` and `detail` decode into `Question` (`source/data/protocol/ProtocolEvent.swift:270-294`). The transcript appends a `PermissionCard` (`source/presentation/session/ViewModels/Transcript.swift:465`, the type at `:691`). `PermissionCardView` draws the tool, its whole target, a diff for an edit, and "Leaves this machine: …" for outbound data (`source/presentation/session/Views/PermissionCardView.swift:10`, `:33`). The answers are `yes`, `session`, `always` and `no` (`source/business/session/MachineSession.swift:157-161`), with ⏎ and esc bound to them (`source/presentation/shell/ViewModels/KeyMap.swift:117-118`). Every one of these cards comes from the local child's own gate.
4. **The app has no grant.** A folder is picked with `fileImporter` and becomes a session's working directory (`source/presentation/sessions/Views/ExecuteDoor.swift:84`). Nothing records that a folder was offered to anyone. The app is not sandboxed: the project has no entitlements file and no `ENABLE_APP_SANDBOX` (`Apogee.xcodeproj/project.pbxproj`), so a granted path needs no security-scoped bookmark today.
5. **The CLI's shell takes any folder.** The filesystem tools resolve every path inside their root after following links, and compare by path components (`business/tools/fs.cpp:195-231`, `is_within` at `:34-43`). But `run_command` accepts any directory as its `cwd` (`business/tools/shell.cpp:237-243`), and any command can reach past any folder. A device shell therefore needs its `cwd` held inside the grant and every command asked. Holding the `cwd` is 60b's job, on the CLI side. Asking about every command is this item's.

## Acceptance criteria

- [ ] **Given** a scripted server connection that announces device tools and a session opened in a granted folder, **when** the server makes a device call, **then** the Mac asks before it on the **On this Mac** card; `yes` runs the call on the local device child in that folder and returns its result to the server, and `no` returns a denial the model reads.
- [ ] **Given** a local session, a server session without a grant, or a server that never announced device tools, **when** the session starts, **then** it gets no offer, and **when** a device call arrives anyway, **then** it is refused unrun.
- [ ] **Given** a session in progress with a grant, **when** the person presses Revoke in Settings → This Mac, **then** that session's device child ends, the offer is withdrawn, and the next call is refused in one line.
- [ ] **Given** a server session opening in a folder, **when** the person tries to grant `/`, the home folder or a folder holding `~/.apogee`, **then** the grant is refused, and says why.
- [ ] **Given** no server configured, **when** the app runs, **then** it behaves as it does today: no new sheet, pane row or line. The full suite (`lib/scripts/cicd.sh --app darwin --test`) and the layering check are green.
- [ ] The user's live pass, optional and said: an Apogee Dev app, pointed at an `apogee-dev serve` on another machine of theirs, edits a file in a granted project on the Mac after a yes on the card, and the server's machine is left untouched.

## Constraints

- **The anti-goal: nothing here may make standalone use need a server.** The server is an add-on (the user's call, 2026-11-07; [SPEC](../../../../assistant/gui/SPEC.md) → Non-goals, No server requirement). With no server configured, the app, its sessions and its tests stay byte-identical. **Device tools are never offered while connected locally**: a local session's child already runs in its folder (`ApogeeClient.swift:78`) and already has the files.
- **The GUI is a machine-mode client** (GUI [CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) → The GUI is a machine-mode client, as amended 2026-11-07). The Mac implements no tool. A device call runs on the Mac's own `apogee` binary, as a child over stdio. That child reads, edits, diffs and runs commands with the CLI's code, under the CLI's gate. The app relays the call and the answer, and draws the card.
- **The Mac decides; the server asks.** Serving is the server's job and the files are the Mac's. The server's say is never consent. Each card is raised by the Mac's own device child, which the app spawned, and is answered on the Mac. A call that arrives without a grant, or on a local session, is refused unrun.
- **The Mac never listens** (the CLI's Interactive turns never open a listening socket; SPEC → No HTTP path for local work). Device calls arrive over the Mac's outbound connection to the server, which is 7a's. The device child is a pipe child of `ProcessSpawner`, which spawns every `apogee` child (`source/infrastructure/process/ProcessSpawner.swift`; the app's only other spawn is `LoginShell`'s one bounded ask for the login shell's `PATH`, M6, `source/infrastructure/process/LoginShell.swift:122-141`).
- **What leaves the machine is asked about** (the CLI CLAUDE.md's egress invariant). A device read sends the file's bytes to the server, so a read is asked about as well. The card's existing "Leaves this machine" line names what would leave and where it goes.
- **Secrets are unleakable** (the CLI CLAUDE.md). A grant can never cover the Apogee homes (`~/.apogee`, `~/.apogee-dev`), their `secrets/`, or the app's own preferences. The protocol carries no key field.
- **Additive** (the CLI's [ADR 0006](../../../../adrs/cli/backwards-compatibility.md)). The Mac offers device tools only to a server whose `capabilities` announce them (60b's word, read as `MachineSchema` reads `accepts`: `source/data/protocol/MachineSchema.swift:19-22`, `:43`). An older server sees no new line. An older app ignores device events through its tolerant decoding. The server never depends on an offer.
- **Parity** (the CLI's [ADR 0002](../../../../adrs/cli/mode-parity.md), the GUI's [ADR 0003](../../../../adrs/gui/parity.md)). The Mac offers exactly the tool set a terminal client offers under 60b, built from [60a](../../../../assistant/cli/MILESTONES.md#2026-12-05--one-tool-definition-backlog-item-60a-one-definition-for-every-tool)'s one definition, in the same words. The device child's verb gets its row in the `ParityTable`.
- **The layers** ([ADR 0001](../../../../adrs/gui/layer-enforcement.md), [ADR 0002](../../../../adrs/darwin/presentation-mvvm.md), [ADR 0004](../../../../adrs/darwin/module-schemes-and-previews.md)). Grants live in Data, the relay in Business and the views in Presentation. Every state a person sees differently gets a named preview.
- **The dev channel** (GUI CLAUDE.md → Development runs on the dev channel; [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel)). A development build keeps its grants in its own settings domain, runs `apogee-dev` as its device child, and makes its live passes against an `apogee-dev serve`, never the release `apogee` or `~/.apogee`.

## Technical approach

| File | Change |
|---|---|
| `source/data/protocol/ProtocolEvent.swift`, `EventDecoder.swift` | A device call decoded as 60b's wire states it (its id, the tool, its arguments, the session it belongs to). |
| `source/data/protocol/DriverLine.swift` | The device-tools offer (its folder name, never its absolute path, unless 60b asks for one) and the result, error or withdrawal sent back. |
| `source/data/preferences/Preferences.swift` | `DeviceGrants`: one grant per server and folder (the server's paired identity from [CLI 59a](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), the folder's path, when it was granted). Kept one per line, as the other path lists are (`Preferences.swift:115-123`). |
| `source/business/device/` (new module `BusinessDevice`, with its line on the Business layer card) | `DeviceToolHost`: for each server session that holds a grant, it starts one device child of the local binary in the granted folder (60b's verb), registered with `ChildRegistry` (`source/business/jobs/ChildRegistry.swift:14`). It relays each device call to the child and the child's `question` events to the session window, sends the child's result back over 7a's connection, and stops the child when the session ends, when the grant is revoked, or when the app quits. It refuses a call when the session is local, when no grant is held, or when the server's capabilities never announced device tools. |
| `source/business/session/` | The session's start: when the session is on a server and opened in a folder, it asks for the grant or uses one already held, then sends the offer. A local session never reaches this code. |
| `source/presentation/session/` | The grant sheet at a session's start ("Let <server> work in <folder> on this Mac"), the card labelled **On this Mac** (`PermissionCardView` reused; `always` hidden on a device card), and device tool lines marked "on this Mac" in the transcript. |
| `source/presentation/settings/` | A **This Mac** pane listing each grant (server, folder, date) with Revoke. |
| `source/presentation/shell/ViewModels/Parity.swift` | The device child's verb classified as a carve-out ("run by the app for a server session, not a person's command"). |

The tests the change adds are listed under Testing.

**Reference.** [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server) (the connection, local or the person's server, and how a session knows which it is on); CLI [60b](../../../../assistant/cli/MILESTONES.md#2026-12-05--device-tools-backlog-item-60b-a-connected-device-offers-its-own-files-and-shell) (the device-tool wire, the server's side, the device child's verb, its root holding); CLI [60a](../../../../assistant/cli/MILESTONES.md#2026-12-05--one-tool-definition-backlog-item-60a-one-definition-for-every-tool) (the one tool definition the offer is made in); CLI [59b](../../../../assistant/cli/MILESTONES.md#2026-11-29--machine-mode-over-the-network-backlog-item-59b-one-protocol-two-transports) and [59c](../../../../assistant/cli/MILESTONES.md#2026-11-29--many-sessions-at-once-backlog-item-59c-the-server-runs-many-sessions-at-once) (the machine mode over the network, and many sessions at once, so several sessions can each hold a grant); [7c](../../v0.2.4/every-place-against-a-server.md) (every other place against a server). Precedents: the CLI's ACP host, where Apogee's gate asks through a host's permission sheet and the host's own MCP servers join one session only, through the same gate (56a, 56b; CLI MILESTONES → Milestone AS); the machine-mode spike's W6 (CLI MILESTONES, the host-tools wall answered then by MCP as a sidecar); and Claude Code, whose tools run on the machine the person works on (the user's model for this, 2026-11-07).

**Docs when it ships:** the GUI `CLAUDE.md` (the machine-mode rule's state of play: device tools are relayed, never implemented), `DEVELOPER.md` (trying device tools on the dev channel), the Business layer card.

## Testing

All hermetic: scripted fakes, recorded documents, no binary, no network, no window.

- **`tests/business/device/`** — a scripted server connection from 7a's fake transport and a scripted device child, in the style of `tests/business/session/FakeApogee.swift`. The device host's table: a local session never offers and refuses a stray device call; a server session without a grant, or whose server never announced device tools, sends no offer; a granted session relays a call to the child, the card to the window and the result to the server. A denial reaches the server as a tool result. Revoke stops the child and withdraws the offer.
- **`tests/data/protocol/`** — the device events and lines against a recording of the real device child, captured by `scripts/capture-fixture.sh` as 1b's `mock-actor.jsonl` was. The recorded device-child stream pins the decoder.
- **`tests/data/preferences/`** — grants kept, keyed and revoked, on the dev domain.
- **Refused folders.** The refused-folder cases (`/`, home, a folder holding `~/.apogee`).
- **`tests/presentation/session/` and `tests/presentation/settings/`** — view-model tests for the sheet, the card and Revoke.
- **`tests/architecture/layering`** — the new module; the layering check covers `BusinessDevice`.
- **No-server run.** A no-server run of every existing session test passes unchanged.
- **Previews.** A named preview of the sheet, the card **On this Mac** (read, edit with its diff, command), the This Mac pane empty and full, and a revoked grant.
- **Gate:** the full suite (`lib/scripts/cicd.sh --app darwin --test`) and the layering check, green.

## Open questions

| Question | Status | Answer |
|---|---|---|
| The wire: how a device call, its result and a withdrawal travel; the tool set offered; how the server's side gates and holds the root; the device child's verb | `(consumed decision)` | CLI [60b](../../../../assistant/cli/MILESTONES.md#2026-12-05--device-tools-backlog-item-60b-a-connected-device-offers-its-own-files-and-shell) |
| The connection, its transport, and how a session knows it is local or on a server; which devices the server admits | `(consumed decision)` | The connection: [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server). Which devices the server admits: CLI [59a](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices) |
| What runs device tools on the Mac, and what happens with no local binary? | `[default]` | The Mac runs device tools only through its own local binary on its channel (`apogee`, or `apogee-dev` on the dev channel). With no local binary there is no offer, and the session says why, naming the install line. |
| Which device calls are asked about, and with which answers? | `[default]` | Every device call is asked about, reads included, because a read sends the file to the server. The answers are `yes` (once), `session` (this tool, for the rest of this session) and `no`. `always` is not offered on a device card, because it would write `permissions.<tool>: allow` into a config ([machine-mode.md](../../../../reference/cli/machine-mode.md) `:923-926`), and the grant is the standing consent. |
| Who makes a grant, and when? | `[default]` | The grant is made by the person when a server session opens in a folder: a sheet with Allow and Not now, remembered per server and folder. A server never prompts for one. A session without a grant still runs, on the server's tools. |
| Which folders can never be granted? | `[default]` | A grant is refused for `/`, the home folder itself, and any folder that is or contains `~/.apogee` or `~/.apogee-dev`, with the reason in one line. |
| What does Revoke do, and when? | `[default]` | Revoke takes effect at once. The session's device child gets `cancel` and then the registry's stop, the server is sent the withdrawal, a standing card closes as unanswered, and a later call is refused with "this Mac no longer offers <folder>". |
| How many device children run, where, and for how long? | `[default]` | One device child per server session that holds a grant, its working directory the granted folder, ended with the session and on quit. |
| Do iPhone and iPad offer device tools? | `[default]` | No: iPhone and iPad offer no device tools (no shell, and their files sit in the app's container). Their apps never show the grant sheet or the This Mac pane. |
| How is a grant kept? | `[default]` | A grant is kept as the folder's path. No security-scoped bookmark is needed while the app is unsandboxed; one is added if the app is ever sandboxed. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-07 | Specced from the Apple-platforms spike and brainstorm (the user's calls: Apogee a private, self-hosted harness that feels like Claude on every device the person owns, a strong machine serving the person's own desktops and phones, mimicking frontier harnesses with local models; **C**, server tools by default and a connected desktop offering its own files and shell, so a Mac pointed at a server and asked to change a project on the Mac touches the Mac's files; remote and server mode an add-on, never the only way the application runs, the CLI alone and the Mac app over pipes staying complete and the default; iPhone and iPad clients of the server only, the Mac and the CLI standalone; the approved SPEC amendment, already written: the GUI reaches the CLI over stdio locally, or over an authenticated connection to the person's own `apogee serve`, so device calls ride the Mac's outbound connection and the Mac never listens; no paid features now, so a grant is the person's own, with no account and nothing metered). | the user |
| 2026-11-07 | In v0.2.4 (GUI track 7), gated on 7a and CLI 60b. It needs the Mac's connection to a server and the CLI's device-tool wire first. It lands before the iPad and iPhone work (v0.2.5), because the Mac is the only one of the three platforms whose files a server session changes, and because v0.2.4 carries the one tool definition (60a), which the user placed before v0.2.5. | the spec |
| 2026-11-07 | The Windows and Android apps follow v0.2.5, and are out of this item. | default |

## Out of scope

- Device tools on iPhone and iPad ([8b](../../ipados/v0.2.5/ipad-app.md), [9a](../../ios/v0.2.5/iphone-app.md) are clients only).
- Any device tool beyond files and shell (Xcode's tools, the clipboard, the screen).
- Offering anything to a server other than the person's paired one.
- A server on the Mac itself (the app never connects to a server on its own machine: SPEC → Non-goals, No HTTP path for local work).
- The Windows and Android apps, which follow v0.2.5 (a recorded default, 2026-11-07).

## Links

- **Blocked by:** — (7a shipped 2026-12-07, [Milestone I](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server); CLI 60b shipped 2026-12-05, [Milestone AW](../../../../assistant/cli/MILESTONES.md#2026-12-05--device-tools-backlog-item-60b-a-connected-device-offers-its-own-files-and-shell)) · **Blocks:** —
- **Relates to:** CLI [60a](../../../../assistant/cli/MILESTONES.md#2026-12-05--one-tool-definition-backlog-item-60a-one-definition-for-every-tool), CLI [59a](../../../../assistant/cli/MILESTONES.md#2026-11-29--paired-devices-backlog-item-59a-the-harness-server-admits-only-the-persons-devices), CLI [59b](../../../../assistant/cli/MILESTONES.md#2026-11-29--machine-mode-over-the-network-backlog-item-59b-one-protocol-two-transports), CLI [59c](../../../../assistant/cli/MILESTONES.md#2026-11-29--many-sessions-at-once-backlog-item-59c-the-server-runs-many-sessions-at-once), [7c](../../v0.2.4/every-place-against-a-server.md), [8b](../../ipados/v0.2.5/ipad-app.md), [9a](../../ios/v0.2.5/iphone-app.md), [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel), M6 (`LoginShell`), CLI 56a and 56b (CLI MILESTONES → Milestone AS), [GUI SPEC](../../../../assistant/gui/SPEC.md), GUI [CLAUDE.md](../../../../assistant/darwin/CLAUDE.md), [ADR 0006](../../../../adrs/cli/backwards-compatibility.md), [ADR 0002 (CLI)](../../../../adrs/cli/mode-parity.md), [ADR 0003 (GUI)](../../../../adrs/gui/parity.md), [ADR 0001](../../../../adrs/gui/layer-enforcement.md), [ADR 0002 (darwin)](../../../../adrs/darwin/presentation-mvvm.md), [ADR 0004](../../../../adrs/darwin/module-schemes-and-previews.md), the machine-mode spike's W6 (CLI MILESTONES; a precedent, the host-tools wall answered then by MCP as a sidecar)
- **Follows from:** the Apple-platforms spike and brainstorm (2026-11-07)
