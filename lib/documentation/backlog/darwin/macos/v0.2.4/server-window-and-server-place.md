# APP-10b · The server window: its way in, and Server

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | Apple apps · macOS |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | The Apogee Server window, first part (`BusinessServer`, `PresentationServer`, the app's scenes, the parity table's verb rows) |
| **Labels** | `admin-mode` `parity` `second-window` |
| **Epic** | Track 10 · the server window |
| **Blocked by** | — (10a shipped 2026-12-07, [Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built)) |
| **Blocks** | [10d](server-window-devices-and-apps.md), [10e](server-window-activity-and-audit.md), [10c](people-screens.md) |
| **Reporter** | The user's call, from the admin-mode and people spike (2026-11-14) |
| **Created** | 2026-11-14 |

---

## Summary

The Mac that runs the person's Apogee server has nowhere in the app to administer it: the app's windows are the harness's, its keys are spent, and `serve` is carved out whole. This item, the first of the three parts the server window was split into (2026-12-08), builds a second **"Apogee Server"** window, offered only on that Mac, that drives the **local** CLI over pipes, with its way in, its own route, sidebar and keys, its two modules, and its first place, **Server**; and it takes the parity law below the top level so `serve` becomes partly a screen and partly refused. Devices and Apps are [10d](server-window-devices-and-apps.md), Activity and Audit [10e](server-window-activity-and-audit.md).

## Description

### User story

**As** a person using Apogee whose Mac runs their Apogee server,
**I want** a separate Apogee Server window on that Mac that administers the server through the local CLI (its status, how clients connect, and the background service),
**so that** I can run my server from the app, while a Mac that doesn't serve, and the CLI alone, stay exactly as complete as today and need no server.

### Background

The user's call, 2026-11-14, from the admin-mode and people spike: the Mac that runs the person's Apogee server gets an **admin mode**. It is a separate **"Apogee Server"** window in the macOS app, offered only on that Mac, that administers its server by driving the **local** CLI over pipes ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces, item 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces, item 4, "Revised again 2026-11-14").

[10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew the window. The whole design was one item, 10b, marked split first; on 2026-12-08 the user chose to split it and build the parts in order. This part builds the window: a second `Window` scene with its own composition (reads and commands only, no session), its own Presentation module in MVVM, and its first place, **Server**, built as 10a draws it. Devices and Apps follow in [10d](server-window-devices-and-apps.md), Activity and Audit in [10e](server-window-activity-and-audit.md), and People in [10c](people-screens.md), all later in the same release. The window also changes the parity law: `serve` becomes partly a screen and partly refused.

### Evidence

**A10 — the app has one window, no second mode, and a parity table that classifies only top-level words.** The track closes the spike's wall A10; this part closes its window, keys and `serve` halves. Re-measured 2026-11-14 at `4acf4a2b`, plus a probe on the built binary (`apogee 0.2.0 (b37b0a9f, 2026-11-09, macos-arm64)`, `lib/src/cli/build/macos-arm64/source/apogee`) in a scratch `APOGEE_HOME` under the session scratchpad, mock backend only, `serve --bind 127.0.0.1 --port 0` killed after:

1. **One window, by rule.** `ApogeeApp.swift:52-54` reads "One window: the app holds one live session, and a second window would mean a second", then declares one `Window(model.title, id: "main")`. The only other scene is `Settings` (`:99`). The application target `Apogee` builds `source/main/` alone. A mode separate from the harness has no scene to live in.
2. **One route, one sidebar, and the keys are spent.** `Destination` has 11 cases (`Destination.swift:8-20`), and its comment records ⌘1–⌘9, ⌘0 and ⇧⌘R as "the number keys spent" (`:4-6`). The shell keeps one `route` (`ShellViewModel.swift:14`), read from one preferences key, `route` (`ShellViewModel.swift:33`; `Preferences.swift:18`, `:55-56`). Adding admin places to `Destination` would put them in the harness's own sidebar and key map.
3. **The keys are app-wide.** `ShellCommands` binds every place's key with `.keyboardShortcut` inside `Commands` (`ShellCommands.swift:24-25`, `:37-38`, over `KeyMap.shell`, `KeyMap.swift:84-91`). `FocusedValue`, `focusedValue` and `focusedSceneValue` appear nowhere in `source/` (grep, 0 hits). With a second window focused today, ⌘1 would move the *harness* window's route. 10a's default that "only the focused window takes them" is something this item must make true.
4. **Parity is top-level, so `serve` cannot be split.** "The classification is top-level; only a refusal may name two words" ([ADR 0003](../../../../adrs/gui/parity.md):44). `serve` is carved out whole as "a daemon the app would orphan when it quits" (`Parity.swift:83`). A refusal matches by prefix (`path.starts(with: $0.words)`, `Parity.swift:123-124`), so refusing bare `serve` also refuses `serve status`. The fixture records top-level words only (`refresh-parity-fixture.sh:23`, `__complete ""`). The census pins 24 screens, 0 queued, 2 console, 4 carve-outs and 3 plumbing over 33 rows (`ParityTests.swift:36-42`). On the probe, `__complete serve ""` answers flags only (`--all-backends --allow-remote --bind --help …`), so a 0.2.0 binary offers the window no verb at all.
5. **Nothing the window would read exists yet, and the port is not a way around that.** On the probe:
   - `serve status --output-format json` exits 109;
   - `config get serve` answers "no such config key: 'serve'" (exit 1) in a home with a config (in a fresh home it says only that there is no config file);
   - while the server ran, the home held `config/admin-token`, `config/config.json`, `config/config.json.lock` and one log file, and nothing that says a server is running or on what port;
   - with the bearer, `/v1/admin/status`, `/connections`, `/devices` and `/apps` answered 404 and `/v1/admin/backends` answered 200; without it, 401.

   The admin plane is no fallback in any case: the app never connects to a server on its own machine ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals). The window reads CLI 62a (`serve status` over a runtime record), 62c (the config's `serve` section) and 62h (the local admin reads), all shipped, and is tolerant of the rest.
6. **What already works, and this item builds on it.**
   - **Every place reaches the CLI through one runner.** `ReadRunner(spawner:)` sits over `ProcessSpawner()` (`ReadRunner.swift:19-25`), and `AppViewModel` composes each place over it (`AppViewModel.swift:86-153`), adopting a binary found later through `connectPlaces()` (`:347`). A server window on its own Mac is ordinary reads and commands against the local binary, with no new transport.
   - **Settings is the pattern.** Its panes run "over the verbs a person types, each change read back" (`SettingsViewModel.swift:8-10`; the six panes at `:18-27`).
   - **There is precedent for a second window.** 7a plans "New Window on <server>" as a second composition, retiring the one-window rule for that window ([7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server) (Technical approach, `source/presentation/app/`: "New Window on <server>" opens a second composition, retiring `ApogeeApp`'s one-window rule for a server window only)).
7. **Re-measured at the split, 2026-12-08, at `6b5b5f10`** (reading the tree; nothing run). 7a, 7c and 7d have shipped since the measurements above, and they moved the ground this part stands on:
   - `ApogeeApp.swift:52-54` now reads "One main window: the app holds one live session on its connection", over `Window(model.name, id: "main")`; 7a's "New Window on <server>" is a `WindowGroup(id: ConnectionState.serverWindow, for: String.self)` (`:67-80`); `Settings` is at `:83`. The Apogee Server window will be the third scene.
   - `focusedSceneValue`, `focusedValue` and `FocusedValue` still appear nowhere in `source/` (grep, 0 hits), so keys are still app-wide.
   - `ParityTable.places` holds 41 rows; the census (`ParityTests.swift:35-43`) pins 24 screens, 0 queued, 7 console (`devices`, `apps`, `audit`, `people` and `usage` among them), 5 carve-outs and 5 plumbing. Every row carries 7c's `RemoteMeaning` (`Parity.swift:36-47`). `serve` is still carved out whole (`Parity.swift:121`), its refusal built from the row by prefix (`:155-157`), so the console refuses `serve status` today.
   - The CLI's own exec line already refuses bare `serve` **exactly**: `ShellRefusal{"serve", …, /*exact=*/true}` (`lib/src/cli/source/presentation/cli/tui_parity.cpp:182-190`, since 62a), running `serve status`, `serve reload` and `serve service` as reads that end. The app's refusals are held to that set word for word (`ParityTests`, `refusalSetIsTheExecLines`).
   - 7c's server fixture (`tests/presentation/shell/Fixtures/server-commands.json`, from `GET /v1/harness/commands`) lists `serve`, `serve status`, `serve reload`, `serve activity` and `serve service install|uninstall|start|stop|restart|status` as the binary's leaves.
   - `ReadRunner`, `ProcessSpawner` (a `+macOS` file), `BusinessReads` and `BusinessJobs` are now ApogeeKit's targets (`Package.swift` at the repository root, 7d), built over the same folders; the layering check reads both maps.

### Split first

This item is the first of the three documents the server window (10b's whole design, `server-window.md`, retired 2026-12-08) was split into:
1. **The window, its way in, and Server** — this document, 10b.
2. **Devices and Apps** — [10d](server-window-devices-and-apps.md), gated on this item.
3. **Activity and Audit** — [10e](server-window-activity-and-audit.md), gated on this item.

## Acceptance criteria

- [ ] **Given** a Mac whose local CLI says it serves, **when** I open the Apogee menu, **then** it has "Apogee Server…" on ⌥⌘S, and it opens a second window titled "Apogee Server" with its own sidebar, Server on ⌘1 (the other places joining at 10a's keys with their parts: Devices ⌘2, Apps ⌘3, Activity ⌘4, Audit ⌘5, People ⌘6).
- [ ] **Given** a Mac that does not serve, or an older binary, **when** the app runs, **then** there is no item and the harness window is exactly today's.
- [ ] **Given** any state, including while the harness window is connected to a server, **when** the server window reads or runs a command, **then** it drives only the local binary over pipes; and **given** a running server, **when** I quit the app, **then** the server is left running.
- [ ] **Given** the server window is on Server, **when** it reads, **then** it shows 62a's status.
- [ ] **Given** Server's How clients connect form, **when** I change a field, **then** it changes `serve.*` through `config set` and reads the change back, saying "applied now" or "needs a restart" where the binary reloads, and "applies when the server restarts" where it does not.
- [ ] **Given** a binary with 62d's verbs, **when** I look at Server, **then** its service controls appear, with Stop and Restart asked first; **given** a binary without them, **then** it says to run `apogee serve` at a prompt.
- [ ] **Given** the server window is key, **when** I press ⌘1, **then** the harness window's place never moves; and the reverse.
- [ ] `ParityTable` holds `serve status` (and the verbs present) as `PresentationServer` screens, and refuses bare `serve` with its reason. ADR 0003 is amended, the verbs fixture is recorded, and the census test is extended.
- [ ] `BusinessServer` and `PresentationServer` are on the layer cards and the layering check's map, with `PresentationServer.xcscheme` committed and a preview per state of this part. The suite passes hermetically, and the fixtures recorder runs clean in a throwaway home.
- [ ] The darwin CLAUDE.md Codebase Map, DEVELOPER.md, ADR 0003 and MILESTONES are updated in the same change.

## Constraints

- **Nothing makes standalone use need a server or an account (the anti-goal).** The user's standing law: remote use is an add-on, and the CLI alone and the Mac app over pipes stay complete and need no server ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals, No server requirement; 9c proves it at v0.2.5, [three-apple-platforms-whole.md](../../v0.2.5/three-apple-platforms-whole.md)). On a Mac that does not serve, the window is not offered: there is no menu item, no key, no sidebar entry, and no line in the harness window about serving. The harness window's places, keys, route and launch reads are byte-for-byte today's, apart from one status read made after the harness's own launch reads. That read creates nothing in `APOGEE_HOME`, needs no server, and is silent against an older binary.
- **Never listens; serving = server.** The window drives the local `apogee` over pipes, never the port on its own Mac ([GUI SPEC](../../../../assistant/gui/SPEC.md) → Non-goals, No HTTP path for local work; [CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → Interactive turns never open a listening socket). Its runner sits over `ProcessSpawner` directly, never 7a's `RoutingSpawner`, so it reaches this Mac's binary even while the harness window is connected to a server. It never opens a socket or a `URLSession`. The window never starts `apogee serve` as its own child. Start, stop and restart are 62d's service verbs, under which the server is launchd's child, so quitting the app leaves the server running. That is the answer to the carve-out's reason (`Parity.swift:121`).
- **One config mutation path** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → One config mutation path). Every change is the CLI verb that makes it: in this part `config set serve.*` (62c) and the service verbs (62d). Each change is read back, as Settings' panes are. The app never writes a file in `APOGEE_HOME`.
- **Secrets are unleakable** ([CLI CLAUDE.md](../../../../assistant/cli/CLAUDE.md) → Secrets are unleakable by construction; [darwin CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) → The GUI is a machine-mode client). No view-model has a field for a token or a hash; the window's commands never land in the console's history (Open questions). The pairing code's rule is [10d](server-window-devices-and-apps.md)'s.
- **Additive, tolerant client** (the CLI's [ADR 0006](../../../../adrs/cli/backwards-compatibility.md); [GUI SPEC](../../../../assistant/gui/SPEC.md) → Principles). The window works against whatever the local binary offers. A place or control whose verb the binary lacks shows 10a's fallback line naming the release that brings it, never an empty place and never an error. Unknown fields in every document are kept and ignored.
- **Parity** (the CLI's [ADR 0002](../../../../adrs/cli/mode-parity.md); the GUI's [ADR 0003](../../../../adrs/gui/parity.md)). Everything in the window is a verb a person can type at a prompt. `ParityTable` stays the one source of the console's refusals, and the census and the fixture move in the same change as the rows.
- **The layers** ([ADR 0001](../../../../adrs/gui/layer-enforcement.md); [ADR 0002](../../../../adrs/darwin/presentation-mvvm.md); [ADR 0004](../../../../adrs/darwin/module-schemes-and-previews.md)):
  - Business: `BusinessServer` holds the typed documents, the argv and what this Mac serves. It is UI-free and imports Foundation only.
  - Presentation: `PresentationServer` holds `Views/` and `ViewModels/` (`@MainActor @Observable`, Foundation and Observation only), `Components/` and `Previews/`, and binds to `styles`.
  - `app` composes the window.
  - The harness's `shell` is not the server window's shell. A visual used by both is promoted to `styles` on its second use, never copied.
  - Every view has a named `#Preview` per visible state, over the binary's recorded documents, inside `#if DEBUG`. `PresentationServer` has its own shared scheme.
- **The words.** The places are Server, Devices, Apps, Activity and Audit. "Connections" stays 7a's word for the servers a Mac connects to. "Role" appears nowhere in the window, because in Apogee it means model roles.
- **The dev channel** ([darwin CLAUDE.md](../../../../assistant/darwin/CLAUDE.md#development-runs-on-the-dev-channel); [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel)). A development build's window administers `apogee-dev`'s server over `~/.apogee-dev`, never the release server. Tests are hermetic. Any probe uses a scratch `APOGEE_HOME`, never `~/.apogee` or `~/.apogee-dev`, and never `launchctl`.

## Technical approach

Paths under `lib/src/darwin/`.

| File | Change |
|---|---|
| `source/business/server/` (new) | New module, `BusinessServer`, with its test bundle `tests/business/server/` in the shared scheme, and a line on the Business layer card |
| `source/business/server/` · `ServeStatus` | 62a's document, typed where the binary types it, every field kept. It carries running or stopped, since when, the address and port, TLS and the pin's first groups, devices-only, the backends served and tools. It also carries 62b's drift (served beside on disk) and 62d's service state where present |
| `source/business/server/` · `ServeSettings` | 62c's `serve.*` keys read by `config get serve --output-format json`, and the `config set` argv for each |
| `source/business/server/` · `ServerOffer` | Whether this Mac serves (62a's answer, read as 62a defines it), and which verbs the binary has, from `__complete <word> ""` |
| `source/business/server/` · `ServerVerbs` | Every argv the window runs, in one place (10d and 10e add theirs) |
| `source/presentation/server/` (new) | New module, `PresentationServer`, with `tests/presentation/server/`, its own shared scheme `xcshareddata/xcschemes/PresentationServer.xcscheme`, and its name on the Presentation layer card's Modules line |
| `source/presentation/server/ViewModels/` | `ServerWindowViewModel` (route, sidebar, the places' lifecycle, polling only while visible); `ServerPlaceViewModel`; `ServerPlace` (the window's own route, growing to five cases with 10d and 10e); and `ServerKeyMap` (⌘1–⌘5) |
| `source/presentation/server/Views/` | `ServerWindowView`, the Server place's view, and the asked-first confirmations (Stop, Restart, removing the service) |
| `source/presentation/server/Previews/` | Fakes and slices of the recorded documents |
| `source/presentation/app/Views/ApogeeApp.swift` | A further scene, `Window("Apogee Server", id: "server")`. The comment at `:52-53` is revised: the one-window rule is about sessions, and the server window holds none. The `.commands` gain "Apogee Server…" in the Apogee menu (after Settings), present only while `ServerOffer` says this Mac serves, opening the window with `openWindow(id: "server")` |
| `source/presentation/app/ViewModels/AppViewModel.swift` | Composes the server window's view-models over a `ReadRunner(spawner: ProcessSpawner())` of its own and the jobs core. The status read runs at launch after the harness's reads, when the app becomes active, and after every server-window command. The window joins `connectPlaces()` (`:347`), so a binary adopted later reaches it |
| `source/presentation/app/ViewModels/Termination.swift` | An in-flight server-window command (a service restart, say) finishes within the existing bound. Nothing at quit stops the server |
| `source/presentation/shell/Views/ShellCommands.swift` (and `SessionCommands`) | The harness's keys act on the focused harness window, through `focusedSceneValue`, and are disabled while the server window is key. The server window publishes its own commands the same way |
| `source/presentation/shell/ViewModels/Parity.swift` | `CommandPlace` gains verb rows; the most specific row wins; a carved-out word that has verb rows refuses exactly its own words. The rules and this part's rows follow the table |
| `source/data/preferences/Preferences.swift` | A `serverRoute` key beside `route` (additive). The window's place is remembered apart from the harness window's |
| `scripts/refresh-parity-fixture.sh` | Also records `tests/presentation/shell/Fixtures/command-verbs.txt`, the second-level words `__complete <word> ""` answers for every family the table splits, flags dropped |
| `scripts/refresh-server-fixtures.sh` (new) | Records the window's documents from a real binary (see Testing) |
| `tests/architecture/layering` | The two new modules on the map, with the rules in Testing |

**`Parity.swift` in full.** `CommandPlace` gains verb rows (`CommandPlace("serve status", .screen(module: "PresentationServer"), …)`). The most specific row wins. A carved-out word that has verb rows refuses exactly its own words, with any options after them, and never a verb that has its own row. New rows in this part: `serve status`, plus `serve reload` (62b) and 62d's service verbs where the binary has them; bare `serve` stays carved out. 10d adds `devices` and `apps`, 10e `serve activity` and 62f's verb.

`config`'s note gains the window's How clients connect (`config set serve.*`, PresentationServer).

**Reference.**

- The track:
  - [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built), the boards this builds from (the design app's `server…` gallery entries and `server` module, the layout page's window and keys, the processes page's launchd child, the contract page's SERVER WINDOW rows and gaps);
  - [10d](server-window-devices-and-apps.md) and [10e](server-window-activity-and-audit.md), the window's other places, gated on this item;
  - [10c](people-screens.md), People in this window.
- The CLI words it reads:
  - [62a](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-status-and-runtime-record-backlog-item-62a-what-the-running-server-is-doing-readable-over-pipes), `serve status`;
  - [62b](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-reload-and-served-vs-disk-backlog-item-62b-a-config-change-reaches-the-running-server-and-what-it-serves-is-read-against-the-file), reload and the drift;
  - [62c](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-section-in-config-backlog-item-62c-how-clients-connect-to-the-server-kept-in-the-config), `serve.*`;
  - [62d](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-as-a-background-service-backlog-item-62d-the-server-as-a-background-service-on-the-mac), the service.
- The app's side of a server:
  - [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server), the client side (Connections, the pair sheet, `RoutingSpawner`, "New Window on <server>");
  - [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server), each command's remote meaning;
  - [7d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--apogeekit-swift-package-backlog-item-7d-the-client-core-as-a-swift-package) and [7e](../../v0.2.4/maintaining-apogeekit.md), ApogeeKit, whose public interface only grows.
- In-house precedents:
  - Settings' panes over the verbs with read-back (`SettingsViewModel.Pane`);
  - the monitor overlay, read every two seconds while open and never while closed;
  - the Models store's asked deletes (`DeletePlan`);
  - 2a's parity law and its fixture;
  - 5a, which carved out `acp` with its registration read for Settings › Xcode, a command that is partly a place and partly refused, done there by a note rather than a row.

**Docs when it ships** (in the same change): [ADR 0003](../../../../adrs/gui/parity.md) amended (dated: verb rows, exact refusal of a split word, the verbs fixture); the darwin [CLAUDE.md](../../../../assistant/darwin/CLAUDE.md) Codebase Map and DEVELOPER.md (the modules and the scene).

## Testing

- **Hermetic view-model tests** (Swift Testing, `lib/scripts/cicd.sh --app darwin --test`), over a scripted runner and the recorded documents, never the binary or a window:
  - Server's states;
  - a refused read drawn in the CLI's words;
  - each fallback against a binary that lacks the verb;
  - every change read back;
  - a change queued behind another;
  - the asked confirmations naming what they drop.
- **The anti-goal pinned:**
  - with `ServerOffer` false, the app's commands contain no "Apogee Server…" item;
  - the harness composition's reads are today's plus the one status read, and that read runs after them;
  - `KeyMap.shell` and `Destination` are unchanged (snapshot);
  - against a fixture of 0.2.0's 109 refusal, nothing is said anywhere.
- **Never the port:**
  - a recording spawner shows every server-window spawn is the local binary's argv;
  - the layering check (`tests/architecture/layering`, with the two new modules on its map) refuses `Network`, `URLSession` and `RoutingSpawner` in both new modules: `BusinessServer` and `PresentationServer` may not import `Network`, may not reference `URLSession`, and may not link `RoutingSpawner`'s module, pinned on a planted miniature as the check's other rules are;
  - a test shows the window's runner reaches the local binary while a fake active connection names a server.
- **Keys:** a test drives ⌘1 with the server window key and shows the harness route unchanged, and the reverse.
- **Parity:**
  - `serve` and `serve --port 0` are refused with the carve-out's reason;
  - `serve status` is not refused;
  - a planted unclassified verb under a split family fails by name;
  - a vanished verb fails;
  - the census is extended to the rows this part adds;
  - `command-verbs.txt` is refreshed from the binary that has them.
- **Previews** (ADR 0004): a named `#Preview` for every state 10a draws for this part (`server:menu`, `server`, `server:stopped`, and Server's fallbacks in `server:older`), over slices of the recorded documents. `PresentationServer.xcscheme` builds the module and runs its tests alone.
- **The spike's probe is the regression fixture.** `scripts/refresh-server-fixtures.sh` re-runs it to record the window's documents: a throwaway `APOGEE_HOME` under `$TMPDIR`, the mock backend, `serve --bind 127.0.0.1 --port 0` killed after, and every read the window makes, recorded into `tests/business/server/Fixtures/` (10d and 10e add their reads to it).
  - It never runs `launchctl` or a service verb that installs or starts anything. The service-installed states are copied byte for byte from 62d's own recorded test documents.
  - The same probe, run by hand on the gating binaries, is how this part shows its gates have landed: `__complete serve ""` answers `status`, and `config get serve` answers.

## Open questions

| Question | Status | Answer |
|---|---|---|
| What does "this Mac serves" mean, and what are the status fields? | `(consumed decision)` | [62a](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-status-and-runtime-record-backlog-item-62a-what-the-running-server-is-doing-readable-over-pipes)'s; the window reads them in that document's words |
| Which changes reload and which need a restart? | `(consumed decision)` | [62b](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-reload-and-served-vs-disk-backlog-item-62b-a-config-change-reaches-the-running-server-and-what-it-serves-is-read-against-the-file)'s; the window reads it in that document's words |
| What are the `serve.*` keys? | `(consumed decision)` | [62c](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-section-in-config-backlog-item-62c-how-clients-connect-to-the-server-kept-in-the-config)'s; the window reads them in that document's words |
| What are the service verbs, and the LaunchAgent's label per channel? | `(consumed decision)` | [62d](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-as-a-background-service-backlog-item-62d-the-server-as-a-background-service-on-the-mac)'s; the window reads them in that document's words |
| The look, the place names, the menu item and its key (⌥⌘S), the window's keys (⌘1–⌘6, People's ⌘6 arriving with 10c), and every fallback line? | `(consumed decision)` | [10a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built)'s |
| What is the remote meaning of the new rows (refused on a connection, except as 62g allows from a marked device)? | `(consumed decision)` | [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server)'s classification, extended by the CLI's 62g |
| Where does People go, and does it join `PresentationServer` or become a module of its own? | `(consumed decision)` | [10c](people-screens.md)'s |
| Is the window a single `Window` or a `WindowGroup`? | `[default]` | The window is a SwiftUI `Window` (one instance), not a `WindowGroup`. Re-choosing the menu item brings it forward. Closing it ends its polls and nothing else. |
| When is the menu item offered, and when is the offer read? | `[default]` | The menu item is offered while `ServerOffer` says this Mac serves, as 62a defines it (a server running from this home, a `serve` section configured, or a service installed). The read runs at launch after the harness's reads, when the app becomes active, and after each server-window command. If the offer goes away while the window is open, the window stays and says the server is no longer set up here, rather than vanishing under the person. Against a binary without `serve status`, there is no item and nothing is said, as on a Mac that doesn't serve. The first setup stays the CLI's (10a's scope note). |
| How does the window learn what the binary offers? | `[default]` | What the binary offers is read once per binary, again when its file changes (4k's `BinaryFingerprint`), from `__complete serve ""`, `__complete devices ""`, `__complete apps ""` and 62f's word. This is the completion protocol the parity fixture comes from. An exit 109 on a read is the backstop, and the place then shows its fallback line. This part builds the mechanism; 10d and 10e read its answers for their words. |
| Which Presentation module holds the window's chrome? | `[default]` | One Presentation module, `PresentationServer`, holds the window's own sidebar, route and five places. The harness's `shell` is not reused for the window's chrome, because `ShellView` is built around `Destination` and the session list (`ApogeeApp.swift:55-56`, the list at `:56`). |
| Where do the window's typed documents live? | `[default]` | A new Business module, `BusinessServer`, rather than growing `reads`. The harness's places never link it, and it stays out of ApogeeKit's public products (7d, 7e): administering a server is the Mac app's and not a client capability, and the package's public interface only grows, so it is not added there speculatively. |
| How do keys reach the right window? | `[default]` | Keys go to the focused window through `focusedSceneValue`. The harness's commands are disabled while the server window is key, and the server window's are disabled while the harness window is. The Apogee menu's ⌥⌘S works from either. |
| What polls, and how often? | `[default]` | Only the visible place polls, every two seconds as the monitor does, and only while the window is visible (not closed, minimized or fully occluded). 62e's default that the status and activity reads don't count themselves keeps the window off its own table. The pairing sheet's own cadence is [10d](server-window-devices-and-apps.md)'s. |
| What happens to a change made while another runs, and which changes are asked first? | `[default]` | A change made while another runs is queued and made in order, never dropped, as Settings does. Stop, Restart and removing the service are asked first, naming the connected devices and apps they will drop (62e's count when the binary has it, otherwise "anything connected"). |
| What are the window's title and subtitle? | `[default]` | The window's title is "Apogee Server". Its subtitle is the binary's version line, as the harness window's is (`ApogeeApp.swift:85`), so a dev build says `dev`. |
| Are the window's commands written to the console's history? | `[default]` | The window's commands run through the same jobs core as the console but are not written to the console's history, so a `pair` line (whose stdout is the code, [10d](server-window-devices-and-apps.md)) never lands there. |
| What does the sidebar show before 10d and 10e ship? | `[default]` | Only the places built: Server alone after this part, each later part adding its places at 10a's keys (Devices ⌘2, Apps ⌘3, Activity ⌘4, Audit ⌘5; People ⌘6 with 10c), so no key ever moves and no place is drawn empty. `ServerPlace` grows a case per place; a remembered `serverRoute` naming a place not yet built opens Server. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Specced from the admin-mode and people spike; the user's calls that shape it are the rows below, through "Already written". | the spec |
| 2026-11-14 | **An admin mode** is a separate "Apogee Server" window in the macOS app, offered only on the Mac that serves, driving the local CLI over pipes. | the user |
| 2026-11-14 | **The window installs the server as a background service** (launchd), and starts, stops and restarts it. | the user |
| 2026-11-14 | **Placement:** the server console (CLI track 62; darwin/macos 10a and 10b) and people and access (CLI track 63; darwin/macos 10c), both in v0.2.4. Nothing already queued is renumbered. | the user |
| 2026-11-14 | **Defaults the user took:** the words "people" and "access" (Owner, Member), never "roles", which in Apogee means model roles; live changes applied on the spot (reload), with what still needs a restart said; an audit kept 90 days of who, what and when, without request contents. | the user |
| 2026-11-14 | **People, later in v0.2.4 (10c and CLI track 63, not this item):** a household or a small team, designed for both. The owner sees members' metadata (devices, apps, activity, which model, when), never chat contents, and is told honestly that whoever controls the server Mac can still read its disk. Members use the server's local models only, unless the owner grants a household cloud key with a limit. The other defaults the user took: collections are shared libraries handed out per person, plus private ones of a member's own; notes and saved decisions are personal by default; a member's apps are paired by the owner at the server Mac, capped at that member's allowance; tasks queue per person rather than being refused. This item builds none of it, but its window is where People lands (⌘6). | the user |
| 2026-11-14 | **Standing law:** remote use is an add-on. The CLI alone and the Mac app over pipes stay complete and need no server. | the user |
| 2026-11-14 | **Already written:** the SPEC amendments (CLI SPEC → Core surfaces 4, "Revised again 2026-11-14"; GUI SPEC → Core surfaces 3). | — |
| 2026-11-14 | darwin/macos 10b, v0.2.4, gated on 10a (the boards it builds from), CLI 62a (whether this Mac serves, and what the server is doing), CLI 62c (how clients connect, as config) and CLI 62h (the reads Devices and Apps need, behind which sit 59a and 59f). It sits after 10a because the design's law draws before it builds. It sits before 10c because People is a place in this window. Activity, Audit, reload, the service and the mark are tolerant (62b, 62d, 62e, 62f, 62g), so the window ships the day its four gates do and each of those places lights up when its verb arrives. macOS only (`backlog/darwin/macos/`): iPhone and iPad never offer it. | the spec |
| 2026-11-14 | **Split first** into three documents. A second scene, two modules, five places, the pairing and scope sheets, a preview per state, and a change to the parity law and its ADR are more than one session builds to the bar. | the spec |
| 2026-11-14 | **The parity law goes below the top level for a family it splits** (ADR 0003 amended in this part). This is the only way `serve status` can be a screen while bare `serve`, the daemon, stays refused with its reason. Every other row stays top-level. | the spec |
| 2026-11-18 | Moved here from v0.2.6 when the releases were merged; the id is unchanged. | the user |
| 2026-11-21 | Re-worded by design 1t, which retired the old one-file prototype and the claude.ai canvas: 10a's boards are the design app's (its `server` module, presets and gallery entries; its contract, layout and processes additions in the Build pages' data). | design 1t (default) |
| 2026-11-21 | **M18 ships first** (the item's default): without it, a development build's window would administer the release server. M18 shipped 2026-11-21, so the default is met. | default |
| 2026-12-08 | **Split and build** (the user's call, 2026-12-07): 10b's whole design (`server-window.md`, retired) is replaced by the three documents its Split first section laid out. This one keeps the id 10b, as the first part (the window, its way in, and Server), gated on 10a, CLI 62a and CLI 62c, all shipped, so it is workable now; Devices and Apps became [10d](server-window-devices-and-apps.md) and Activity and Audit [10e](server-window-activity-and-audit.md), the track's next unused letters, mirroring the CLI's split of 63b into 63b, 63f and 63g (2026-12-05). The run builds them in order, 10b, then 10d and 10e. | the user |
| 2026-12-08 | **What 7a, 7c, 7d and 10a already settled** (the split's re-reading, Evidence 7; the design kept): 7a's "New Window on <server>" is a `WindowGroup` keyed by the server's id, its one-window rule kept for the main window, so the Apogee Server window is the third scene and the revised comment says the rule is about sessions; 7c gave every `ParityTable` row a `RemoteMeaning`, so this part's verb rows carry one (`serve` and its verbs `notRemote`, as the `serve` row is), and ADR 0003 already holds the remote column this part's amendment sits beside; 7d moved `ReadRunner`, `ProcessSpawner`, `BusinessReads` and `BusinessJobs` into ApogeeKit, so `BusinessServer` and `PresentationServer` are app targets that link the kit's per-module products, and the layering rules here are written for both maps; 10a's thirteen presets are `server:menu` … `server:older` and its keys ⌘1–⌘6 with ⌥⌘S listed in Settings › Keyboard, and its gaps G33–G42 are recorded Closed (every CLI item had shipped), so the fallback lines are for an older apogee only. | default |
| 2026-12-08 | **The CLI already refuses bare `serve` exactly** (62a, `tui_parity.cpp`'s `exact` flag), so the app's exact refusal of `serve` mirrors the exec line it is held to (`refusalSetIsTheExecLines`), rather than leading it; the census numbers this part extends are today's (24 screens, 7 console, 5 carve-outs, 5 plumbing over 41 rows), not the spike's. | default |
| 2026-12-08 | **The sidebar shows only built places** (the split's default, in Open questions): the parts ship one after another, so each place joins the route and sidebar with its part at 10a's fixed key. | default |

## Out of scope

- Devices and Apps, the pairing and scope sheets, and the `devices` and `apps` rows ([10d](server-window-devices-and-apps.md))
- Activity and Audit and their rows ([10e](server-window-activity-and-audit.md))
- People, presets, allowances, keys and limits (10c, CLI 63a and 63c)
- Making a Mac that doesn't serve into a server from the app (the first setup stays the CLI's)
- The client side's Connections pane, pair sheet and indicator (7a)
- A server window opened over a connection from a marked device (62g lets the CLI administer from one; a window for it is not queued)
- The window on iPhone or iPad (never offered)
- The Linux and Windows apps' server windows (after v0.2.5)
- Any CLI change

## Links

- **Blocked by:** — (10a shipped 2026-12-07, [Milestone J](../../../../assistant/darwin/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built); CLI 62c shipped 2026-12-05, [Milestone AX](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-section-in-config-backlog-item-62c-how-clients-connect-to-the-server-kept-in-the-config); CLI 62a shipped 2026-12-05, [Milestone AX](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-status-and-runtime-record-backlog-item-62a-what-the-running-server-is-doing-readable-over-pipes)) · **Blocks:** [10d](server-window-devices-and-apps.md), [10e](server-window-activity-and-audit.md), [10c](people-screens.md)
- **Split siblings:** [10d](server-window-devices-and-apps.md) (Devices and Apps) and [10e](server-window-activity-and-audit.md) (Activity and Audit), both gated on this item
- **Tolerant of:** [CLI 62b](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-reload-and-served-vs-disk-backlog-item-62b-a-config-change-reaches-the-running-server-and-what-it-serves-is-read-against-the-file), [CLI 62d](../../../../assistant/cli/MILESTONES.md#2026-12-05--serve-as-a-background-service-backlog-item-62d-the-server-as-a-background-service-on-the-mac)
- **Amends:** [ADR 0003](../../../../adrs/gui/parity.md) (the parity law goes below the top level for a split family)
- **Follows from:** the admin-mode and people spike (2026-11-14), closing its wall A10 with 10d; [GUI SPEC](../../../../assistant/gui/SPEC.md) → Core surfaces 3; [CLI SPEC](../../../../assistant/cli/SPEC.md) → Core surfaces 4
- **Relates to:** [M18](../../../../assistant/darwin/MILESTONES.md#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) (shipped first, 2026-11-21); [7a](../../../../assistant/darwin/MILESTONES.md#2026-12-07--app-connection-local-or-server-backlog-item-7a-the-app-reaches-its-cli-over-its-pipes-or-your-own-server), [7c](../../../../assistant/darwin/MILESTONES.md#2026-12-08--every-place-against-a-server-backlog-item-7c-every-place-works-against-a-server), [7d](../../../../assistant/darwin/MILESTONES.md#2026-12-08--apogeekit-swift-package-backlog-item-7d-the-client-core-as-a-swift-package), [7e](../../v0.2.4/maintaining-apogeekit.md); 9c ([three-apple-platforms-whole.md](../../v0.2.5/three-apple-platforms-whole.md)), which proves standalone use needs no server at v0.2.5
