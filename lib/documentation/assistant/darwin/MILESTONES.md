# Apogee GUI — Milestones

The **record of finished work** — completed items move here out of [`backlog/`](../../backlog/README.md) (the work queue) so the backlog holds only what's left. This is history and reference: what shipped and how it was built. The release-level board is in [ROADMAP.md](ROADMAP.md); the architecture reference is in [DEVELOPER.md](DEVELOPER.md).

Milestones are grouped by feature area and lettered. Each entry gives the user-facing **Goal**, a checklist of what was built, and a **Notes** line for trade-offs.

When a backlog item ships, **fold** it into the matching milestone here (extend the checklist, or add a dated `###` subsection for a substantial addition) rather than starting a new one, unless it's a genuinely new area — and delete its backlog document per the docs flow.

---

## Milestone A — The macOS application

**Goal.** Apogee as a native Mac app (track 1, opened 2026-10-20 from that day's GUI spike, the user's calls: **Swift and SwiftUI**, macOS first, **unsigned ad-hoc** for now): an Xcode project under `lib/src/darwin/` that drives the `apogee` binary over the stdio machine mode and reimplements nothing, held to the four layers ([ADR 0001](../../adrs/gui/layer-enforcement.md)) and Presentation's MVVM shape ([ADR 0002](../../adrs/darwin/presentation-mvvm.md)) by a check with teeth from its first commit. Its tests are hermetic: scripted fakes, no network, no `apogee` binary, no window.

### 2026-10-20 — `darwin-scaffold` (backlog item 1a): a buildable four-layer app from day one

**Why.** Nothing of the GUI existed in the build -- `cicd.sh` built `APPS=(cli)` and `changed.sh` knew only `cli` -- while the toolchain wall of September was gone: Xcode 27.0 licensed, Swift 6.4 answering, SwiftUI parsing (the spike's measurements). ADR 0001 said its enforcement lands with the first application's build, so the law's teeth had to arrive with the first file, not later.

- [x] **The project** (`lib/src/darwin/Apogee.xcodeproj`: Swift 6 language mode, macOS 27 and later, `arm64` only). **The project is the module map**: each module a framework target building one folder, `source/<layer>/<package>/`, as a file-system synchronized group -- a file added to the folder is in the target with no project edit -- and named `<Layer><Package>`, so where a module lives is its declaration and its dependencies and links are its edges. Each is mirrored by an unhosted unit-test bundle at `tests/<layer>/<package>/`, and the shared scheme `Apogee` (`xcshareddata/xcschemes/`) builds the app and runs every bundle.
  - Infrastructure `process` (`InfrastructureProcess`): `ChildCommand`, a child to spawn -- an absolute executable, never a `PATH` lookup a `.app` cannot make -- with its environment laid over the parent's.
  - Data `protocol` (`DataProtocol`): `MachineProtocol` -- protocol version 1, a stream announcing another refused rather than misread, and the `stream-json` format word.
  - Business `session` (`BusinessSession`): `ChatLaunch`, the child a driven chat starts as -- `chat --output-format stream-json --input-format stream-json --tools`, tools on as the CLI's interactive default.
  - Presentation `styles` (`PresentationStyles`): the shared vocabulary -- the design's Graphite Light and Dark colors (`lib/design/spec/json/tokens.json`, copied, never read) following the system's appearance, its type scale in the system fonts, spacing, radii and window sizes, and the first common component, `EmptyState`.
  - Presentation `app` (`PresentationApp`): the SwiftUI `App` with one window, `Views/` (`ApogeeApp`, `WelcomeView`) over `ViewModels/` (`AppViewModel`, SwiftUI-free: the name, and the version the bundle carries, or "Development build" for a build from Xcode).
  - **The application target `Apogee`** builds `source/main/`: `ApogeeMain`, the entry point that starts `ApogeeApp`, and nothing else -- the composition root, as the CLI's `source/main.cpp` is. It links `PresentationApp` and embeds exactly the frameworks that reaches (`PresentationApp`, `PresentationStyles`), signed on copy. Its `Info.plist` is generated from the target's settings: `com.quantumcompiler.apogee`, the developer-tools category, `LSMinimumSystemVersion` 27.0.
- [x] **The layering check** (`tests/architecture/layering`, a Swift Testing suite): reads `project.pbxproj` as the property list it is -- every target's kind, folder, dependencies, links, embeds and build settings -- and the shared scheme's testables, and the sources, and fails, each violation naming its targets:
  - an empty map (it refuses to pass vacuously); a target building other than one folder whole (no membership exceptions); a module off `source/<layer>/<package>/` or misnamed;
  - an upward edge; anything from outside the project -- a Swift package, a package product, a search path, `OTHER_LDFLAGS` or `OTHER_SWIFT_FLAGS` (the app links nothing of the CLI's);
  - an `import` of a project module the target does not declare;
  - a UI framework (SwiftUI, AppKit, UIKit, Cocoa, Charts, WidgetKit) below Presentation, or in any `ViewModels/` file;
  - a Presentation module without `Views/` and `ViewModels/` holding its files, and a `styles` that depends on a sibling;
  - an application that is not the one `Apogee` at `source/main/` holding one file, or that misses a framework it needs at run time -- the app would not launch -- or embeds one nothing needs;
  - a module without its mirroring test bundle, and a test bundle the shared scheme does not run;
  - a layer card (`source/<layer>/CLAUDE.md`, the CLI's A5 discipline carried over) whose **Modules** line does not name exactly its layer's modules -- the CLI's `harness.layer_context` analog.
  - Each rule is pinned on a planted miniature of the project, and one dependency planted into the real `project.pbxproj`'s objects fails as an upward edge by name. On its first run, against the scaffold's first layout, the check caught the scaffold's own layer cards naming types on their **Modules** lines.
- [x] **The one build entry** (`scripts/build.sh build|test|open|clean`): `xcodebuild` over the shared scheme, its derived data under `build/<target>/xcode/`. `build` makes the Release app with the version stamped from `lib/release/VERSION` (`MARKETING_VERSION`), signed ad hoc (`CODE_SIGN_IDENTITY "-"` in the project), copied to `build/<target>/Apogee.app` and verified with `codesign --verify --deep --strict`; `test` runs the scheme's tests in Debug, and on a failure prints each failed test with its own messages from the result bundle -- `-quiet` names a failure but not why, and on a runner the log is all there is. macos-arm64 on an Apple-silicon Mac only, refused anywhere else; a toolchain line first.
- [x] **The repo's wiring**:
  - `lib/scripts/cicd.sh`: `APPS=(cli darwin)`, each application with its own targets (darwin: macos-arm64) and either build entry -- a CMake project or an app's `scripts/build.sh`, which it calls and knows nothing behind. `--app NAME` (repeatable, `all`) picks the applications, every one by default; `--test` builds and runs darwin's suite, `--unit-tests` its suite alone. On another host darwin's target defers to CI, and `--no-defer` fails it loudly; darwin asked for a Linux or Windows target is said, never an error.
  - The CLI pipeline names its deliverable: `ci.yml`'s four `cicd.sh` calls, `pr-ci.sh`, `linux-unit-tests.sh` and the CLI's Makefile pass `--app cli`, so the CLI's macOS jobs never build the app. No job, name, matrix or gate changed.
  - `lib/scripts/changed.sh gui-darwin`: `lib/src/darwin/`, `cicd.sh`, `changed.sh` and `lib/release/VERSION`. Tab completion learns `--app`. The repository ignores Xcode's per-user `xcuserdata/`.

Decisions taken while building, for veto:
- **An Xcode project, not a Swift package** (the user's call, mid-build, superseding the SwiftPM default 1a was groomed with -- the scaffold was first built as a package named `Apogee`, then rebuilt): one `Apogee.xcodeproj` holding every module as a framework target, Xcode building and signing the `.app` itself, so no bundling script exists. The project file was written once by a throwaway generator, for stable Xcode-shaped identifiers, and is maintained as any project file is from here.
- **Dynamic frameworks, embedded by the application**, rather than static libraries: no final link has to repeat a module's transitive links, and the unhosted test bundles load each framework from the build products. The cost is the embed list, which the check holds to exactly what the app reaches.
- **The entry point is its own target at `source/main/`**, so the application's scene, views and view-models live in a framework and test headlessly; a hosted test bundle would launch the app.
- **Unhosted test bundles, Swift Testing**, and **no root files in a Presentation module** -- its files sit in `Views/`, `ViewModels/` or a directory of their own -- the check's stricter reading of ADR 0002's shape.
- **The version is stamped by the release build only**: `scripts/build.sh` passes `lib/release/VERSION` as `MARKETING_VERSION`; the project carries none, so a build from Xcode says "Development build" rather than a number nobody keeps in step.
- **`cicd.sh --app`, every application by default, and the CLI pipeline's calls pinned to `--app cli`.** A developer's `cicd.sh --test` must cover the app, and the CLI's macOS jobs (Xcode 15 on `macos-14`) must never build it; the only way to have both is for each pipeline to name its deliverable. It touches `ci.yml`'s run lines and nothing else of it -- no job, name, matrix or gate -- so the required checks are unaffected.
- **`lib/release/VERSION` is an input of `gui-darwin`**, because the app reports it: a release bump runs the app's pipeline, where it runs no CLI pipeline.
- **System fonts at the design's sizes**, not the design's IBM Plex (no bundled fonts yet), and the colors following the system's light and dark appearance with no theme setting (the 1c default, honored early).
- **Every module has a mirroring test bundle**, the CLI's ADR 0004 carried over and held by the check.

**Verified.** `lib/scripts/cicd.sh --app darwin --clean --test`: the Release app built, signed ad hoc and verified, embedding `PresentationApp` and `PresentationStyles`; the suite's 31 tests in 7 suites pass, with no compiler warning. A test broken on purpose in a scratch copy was reported by name with its expectation. Bare `lib/scripts/cicd.sh --test` builds and tests both applications: the CLI's 3550 tests passed with `--app` in place (two skipped, as always: the libass caption burn and pdftotext); a second run after the docs pass failed only `cli.mlx_lifecycle`, the flake v0.1.9 recorded ("check did not report the entry's window" -- a race in that test's script, found and fixed later the same day: the CLI's MILESTONES, 50a's entry), which passed alone three times out of three, and the darwin half was then run on its own. `changed.sh gui-darwin` answers `false` on a docs-only range (`9a4d00c..9e45f52`) and `true` on a darwin-only tree (a commit object no branch points at), where `changed.sh cli` answers `false`. With a fake `uname` reporting Linux x86_64, `cicd.sh --app darwin` says darwin has no Linux build, defers `--platform macos-arm64` to CI, and fails it under `--no-defer`. The built app launched on the dev host with its embedded frameworks and stayed up, silent on stderr.

**Not run: looking at the window.** That the window draws the name and version as designed is the user's one manual check (`lib/src/darwin/scripts/build.sh open`, or Run in Xcode).

### 2026-10-20 — `machine-mode-client-core` (backlog item 1b): the CLI as a Swift type

**Why.** The GUI spike had driven the shipped binary end to end with a ~40-line probe, and measured the wall this item owned: a `.app` inherits no shell `PATH`, and `machine-schema.json` is not installed as a file. The core turns the probe into the layers' own packages, so the window (1c) consumes a session and never a pipe.

- [x] **Infrastructure `process`**: a child held by its three pipes and nothing else (`RunningChild`, `ProcessSpawner` over Foundation's `Process`):
  - stdout framed into lines by `LineFramer` -- a line cut across reads comes out whole, UTF-8 decoded only once whole, bytes that are not UTF-8 become U+FFFD (the CLI's own mending);
  - stderr captured into an 8 KiB `BoundedTail`, never shown, its last line what a failure says *(revised 2026-11-26 by [M22](#2026-11-26--jobs-notes-reach-the-person-maintenance-item-m22-a-jobs-notes-reach-the-person): still never shown raw, but a supervised job frames its stderr into lines as well, opt-in, and a successful run's `apogee <verb>: …` notes are shown word for word on its place's card)*;
  - a write to a child that stopped reading is an error, never a SIGPIPE that ends the app (`F_SETNOSIGPIPE` on the pipe);
  - `terminate` and `kill` left to the caller's escalation; the exit awaited with its reason (`exited` or `signalled`);
  - `capture`: a one-shot run whole, its input closed, stopped past its time (SIGTERM, SIGKILL two seconds later) or its stdout limit.
- [x] **Data `protocol`**, the protocol as types:
  - `ProtocolEvent` -- every event of machine-mode.md as a typed case (session and its capabilities, thinking, deltas, memory, tool status, notice, todo, the answer, result with usage absent when absent, question with permission's tool, target, outbound and detail, error); a task run's `task_*` events kept whole; `unknown(type:)` for a type it does not know, or a known one missing what its case needs; `unreadable(line:)` for a line that is not one JSON object with a type. **Every event keeps all its fields**, read and unread, so nothing the binary says is dropped and decoding never fails.
  - `DriverLine` -- `hello`, `user`, `answer`, `attach`, `cancel`, one JSON object each, `type` first, the same bytes every time.
  - `ReadDocument` -- a read's one JSON document kept whole, with a list's entries, total and problems; `JSONValue` keeps any JSON exactly.
  - **The fixture** (`tests/data/protocol/Fixtures/mock-actor.jsonl`): the real v0.1.9 binary's stdout for the mock-actor conversation -- a question, a permission-gated `write_file`, reasoning and a streamed answer -- recorded in a throwaway `APOGEE_HOME` on the CLI's scripted mock backend by `scripts/capture-fixture.sh`, which refreshes it deliberately and reproduced it byte for byte. The decoder is held to it: every line typed, the deltas the result's text.
- [x] **Data `preferences`**: the GUI's own settings, never the CLI's config -- the binary override, in the app's defaults domain (`com.quantumcompiler.apogee`) behind a `KeyValueStore`, so tests write nothing outside themselves.
- [x] **Data `discovery`** (`BinaryDiscovery`): the override, then the release channel (`~/.local/bin/apogee`), then the dev and test channels beside it; each candidate verified by running `apogee version` (ten seconds) and reading its `apogee x.y.z` line; one that is missing, not executable, silent, failing or not Apogee skipped with the reason; none found the typed `notFound`, every place said, with `installHint` (the installer's one-liner).
- [x] **Business `session`**:
  - `MachineSession`, an actor: spawns the child, writes `hello` first, delivers every line as a `ProtocolEvent` on an `AsyncStream`, in order, `.ended(SessionEnd)` last -- `finished`, `failed`, `stopped`, `couldNotStart` or `unsupportedProtocol(n)` -- with the stderr tail and a one-line `message` in the child's own last words. `send(user:)`, `answer(_:)`, `attach(path:)` and `cancel()` write the protocol's lines; `close()` closes the input so the child saves and exits; `stop(grace:)` escalates only as far as it must: a turn in flight cancelled, the input closed, SIGTERM after the grace, SIGKILL two seconds later. A session announcing a protocol version other than 1 is refused -- nothing of it delivered, the child stopped -- rather than misread.
  - `TurnTracker`: where the session stands, from its events alone -- opening, idle, running a turn, asking (answers still owed), over -- numbered from the session's `next_turn`.
  - `ApogeeClient`, the front door: `locateBinary()` with the stored override, `startChat(binary:)` with `--tools` and the user's home directory as its folder.
- [x] **Business `reads`** (`ReadRunner`): one read with `--output-format json` added, captured and bounded (sixty seconds), its outcome a decoded document, a failure with the CLI's words, stdout that is not a document, a timeout, or a start that failed.
- [x] **The tests**, 87 in the app's suite now, hermetic:
  - the real spawner over `/bin/sh`, `/bin/cat` and friends (framing, the tail, a write to a dead child, terminate, the environment and folder, a loud stderr, the captured run's limits);
  - the tolerance matrix and the recorded stream (`EventDecoderTests`), the lines byte-exact (`DriverLineTests`);
  - the discovery table over fake binaries in a home of their own;
  - the session against **a scripted fake `apogee`** (`FakeApogee`, a Python program speaking the protocol by scenario and logging what it reads): the whole conversation in order with the hello, the answer and the question's phases; a cancel mid-stream ending in a cancelled result and the same child answering the next turn; a dying child's stderr tail riding the failure; unknown types, unknown fields and a non-JSON line flowing through; protocol 2 refused; a child ignoring end of input and SIGTERM killed after the grace; a binary that will not start;
  - the reads over fake read scripts;
  - **the real binary**: discovery finding the install on this machine, and the core driving it through the mock-actor conversation in a throwaway `APOGEE_HOME` -- both answered, `todo.md` written, a clean end -- skipped and said where `~/.local/bin` holds no apogee.

Decisions taken while building, for veto:
- **Events keep their fields; the union's shape is a struct of `kind` and `fields`**, not an enum carrying raw JSON in every case, so tolerance is one rule: whatever a case reads, `fields` has everything.
- **A known type missing what its case needs is `unknown`, not guessed**, and a non-JSON line is `unreadable` -- both delivered, never dropped (the window renders them as the quiet row).
- **`AsyncStream`, not a delegate**: the window's view-model iterates it.
- **Discovery's places are the install channels' own** (`~/.local/bin/apogee`, `-dev`, `-test`); a custom `PREFIX` is what the override is for. A channel not installed is reported skipped as "not installed", so the absence names every place looked.
- **A chat starts in the user's home directory** unless given a folder: a `.app` starts in `/`, which is no place for a chat's tools to work.
- **The child inherits the app's environment as it is**, with only the session's own variables laid over it. The cost, named: launched from the Finder, the app's `PATH` is launchd's, so a tool the CLI looks for on a shell's `PATH` (`ffmpeg`, `gh`, `pdftotext`) may not be found by a session the app starts, and the CLI says so in its own words. Widening the child's `PATH` is a later, deliberate call.
- **`stop` waits five seconds before SIGTERM**, and two more before SIGKILL; a read waits sixty seconds, a version probe ten.
- **The fake `apogee` is Python** (`/usr/bin/env python3`), as the CLI's own drivers are: the session tests need `python3` on the machine, which the dev host and GitHub's macOS images have.

**Verified.** `lib/scripts/cicd.sh --app darwin --clean --test`: the Release app built and signed, and all 87 tests pass with no compiler warning, the layering check holding the three new modules; the suite ran green three more times in a row. The real-binary pass ran against the installed v0.1.9 and passed. `scripts/capture-fixture.sh` reproduced the recorded fixture byte for byte. Bare `lib/scripts/cicd.sh --test`: the CLI's suite passed but for `cli.mlx_lifecycle` -- the same recorded flake as 1a's second run ("check did not report the entry's window"), which passed alone twice; nothing of the CLI changed in this item. (Found the same day to be a race in that test's script, not the window -- a `perl | grep -q` pipe under pipefail -- and fixed: the CLI's MILESTONES, 50a's entry.)

### 2026-10-20 — `session-window` (backlog item 1c): a conversation you can watch and steer

**Why.** The client core could drive a session; nothing showed one. This is the first real surface -- the reason the app exists -- and the protocol already carried everything it needed: streamed answers, the thinking phase, tool lines, questions of both kinds, results, honest errors, and a `cancel` that ends a turn the protocol's way.

- [x] **Presentation `session`** (`PresentationSession`), MVVM-shaped:
  - **`Transcript`** (`ViewModels/`), a pure reducer: each `SessionEvent` and each of the user's acts (`userSent`, `answered`, `cancelling`) folded into rows -- the user's message; a turn's **thinking section** (its reasoning and its tool and helper lines, open while live, closed to "thought · N steps" once the answer starts, a new one after each card so the order is what happened); the answer, **exactly its deltas joined** (a result with no deltas before it still shows its text), with its usage when the provider gave one; notices and what memory recalled, quiet; the plan drawn in place; question and permission cards; the error in the CLI's words; "stopped" for a cancelled turn; **a quiet row for an event this client does not know**, a task event or a line that is not JSON; and the session's end, with its one-line message and the stderr tail behind it. The status -- connecting, ready, thinking, working, answering, waiting for you, stopping, ended -- comes from events alone: "stopping" holds from the `cancel` until the turn's own result.
  - **`SessionViewModel`** (`ViewModels/`, SwiftUI-free): locates the binary through `ApogeeClient` and starts the session, folds its events, and sends the user's acts back -- the turn, each answer, `cancel` -- through **one ordered outbox**, so lines leave in the order they were made. No binary: `missing`, with the install hint and every place looked. The input is held while a turn runs or a question stands; Stop is offered only while a turn is in flight. `shutDown` stops the session by escalation.
  - **The views** (`Views/`): `SessionWindow` -- starting, not found (the hint, selectable, the places, Try again), or the conversation: a header with the model and the state, the transcript in the design's 860-point column following its end, and the input bar (Send, ⌘⏎ and ⏎; Stop, ⌘. and Esc). `QuestionCardView`: each question with its options and, every time, a field for the user's own words; one Answer (⏎); answered, it collapses to "asked: … → …". `PermissionCardView`: the tool and its whole target, the whole URL for an outbound one, and Allow once (⏎), Allow for this session, Always allow, Deny -- `yes`, `session`, `always`, `no`; answered, its line ("allowed once", "denied by you"). The error card, the ended card (Details, Start a new session), the plan, the quiet rows. A `Card` component in the module's own `Components/`.
- [x] **The app** shows it: `AppViewModel` composes the session's view-model over `ApogeeClient` (the client's version the bundle's, or "development"), and `ApogeeApp`'s one window opens on it, starts it at launch and stops it when the window closes. The welcome placeholder is gone.
- [x] **Business** grew two protocols the window is written against -- `ChatSession` (what `MachineSession` is to a renderer) and `ChatStarting` (what `ApogeeClient` is) -- so a test hands in scripted sessions; and `SessionEnd.stderrText`.
- [x] **The tests** (103 in the suite), no window and no process:
  - `TranscriptTests`: **the recorded mock-actor stream** folded with the user's send and both answers, to the seven rows a person should see, each state pinned to its event; the deltas joined; a result standing alone; a cancel mid-stream (stopping until the result, the partial answer kept, "stopped"); an error's words exact; unknown, task and unreadable rows; a failed session's message and details; a binary that would not start; the plan in place and the recalled notice; a question during a cancel.
  - `SessionViewModelTests` over a scripted session that records every line it is asked to write: not found; a turn sent as typed and the input held; two answers in order; Stop only in flight; an ended session and a new one. And **end to end over a real `MachineSession`** fed by `ReplayChild` -- an in-memory child replaying the recorded stream, pausing for the user's turn and each answer -- every line the window wrote checked **byte for byte**: the hello, the turn, `{"type":"answer","text":"todo.md"}`, `{"type":"answer","text":"yes"}`; the answer "I wrote todo.md with one item: buy milk."; a clean end.

Decisions taken while building, for veto:
- **Esc stops the turn**, always -- the item's rule -- and the permission card's Deny is its own button. The design has Esc deny a standing permission card instead; a stop during a question fails the turn, where a deny lets it carry on, so this is the call to revisit if Esc-denies is wanted.
- **The answer is its exact text, not rendered Markdown**: the transcript's truth is the deltas joined, and rendering is a later, deliberate step (now in ROADMAP's unspecced ideas).
- **No digit shortcuts on the question card** (the design's 1–N): with the free-answer field focused they would take the user's typing. ⏎ answers.
- **A multi-select answer is the picked labels joined with ", "**, one `answer` line per question; the user's own words win over picked options.
- **The session starts at launch, in the home folder** (1b's default), and **closing the window stops it** by escalation.
- **No UI to set the binary override yet**: the not-found screen gives the hint and Try again; the override is the `binaryOverride` default until a chooser lands (in ROADMAP's unspecced ideas).
- **The session's `Card` stays in its module's `Components/`** -- one module uses it; it moves to `styles` when a second does (ADR 0002).
- **Coverage instrumentation turned off, a 1a defect fixed on the way**: Xcode 27 resolved `ENABLE_CODE_COVERAGE = YES` for every build through the scheme, so even the Release `Apogee.app` and its frameworks carried coverage counters (`__llvm_prf`) and wrote a `default.profraw` into whatever folder it ran from -- found when the live probe left one beside it. The project now sets `ENABLE_CODE_COVERAGE`, `CLANG_ENABLE_CODE_COVERAGE` and `CLANG_COVERAGE_MAPPING` to `NO` and the shared scheme's test action `codeCoverageEnabled = NO`; the Release app and every framework were checked with `otool` and carry none.
- **A defaults-domain bug fixed on the way**: `Preferences.standard()` had asked for a suite named for the app's own bundle identifier, which `UserDefaults` refuses and keeps nothing in -- caught by the live probe below; it uses the app's standard defaults (domain `com.quantumcompiler.apogee` in the app).

**Verified.** Bare `lib/scripts/cicd.sh --test`: the CLI's 3550 tests and the app's 103 all pass; Release and Debug builds with no Swift warning; the layering check holds the new module, its view-models free of SwiftUI. **A live probe of the built app**: launched with `APOGEE_HOME` pointing at a scratch home on the CLI's mock backend (never `~/.apogee`), the app found the installed `~/.local/bin/apogee` itself and spawned `apogee chat --output-format stream-json --input-format stream-json --tools` in the home folder, with the sandbox inherited; quitting the app ended the child; nothing on stderr once the defaults fix was in.

**Not run: driving the window by hand.** Typing a turn, answering the cards and pressing Stop in the real window against the installed binary is the user's run, recorded as such (`lib/src/darwin/scripts/build.sh open`, or Run in Xcode). The tests drive everything the window does through its view-model; what they cannot see is the drawing.

### 2026-10-20 — `darwin-pipeline` (backlog item 1d): built, tested and packaged beside the CLI

**Why.** The repo's law for a sibling application -- its own `changed.sh` entry, its own pipeline beside the CLI's -- was recorded but never exercised. 1a wired the local half; this is the CI half, so every pull request proves the app still builds, passes its suite and signs.

- [x] **`.github/workflows/darwin.yml`**, the app's own pipeline, on pull requests into `stable` and on request (no `closed`: a merge releases nothing of the app):
  - **`what changed (darwin)`** asks `changed.sh gui-darwin` against the latest release, on the pull request's whole test merge -- the CLI pipeline's question, for the app's inputs; on request everything runs.
  - **`build darwin`**: when the app changed, on GitHub's `xcode-27` image, `lib/scripts/cicd.sh --app darwin --platform macos-arm64 --test --no-defer` -- the one build path a developer runs -- then `scripts/build.sh package`, and the zip kept as the artifact `apogee-gui-darwin`. When it did not, the job runs on a Linux runner with every step skipped and passes under its required name.
- [x] **`scripts/build.sh package`**: the built app and a README zipped as `build/<target>/apogee-gui-darwin.zip` (`Apogee-<version>/`), the signature verified before, and again on the app unpacked from the zip. The README says what the app is, the CLI it needs with the installer's one-liner, and the ad-hoc signature's cost plainly: macOS will not open it with a double-click the first time -- right-click, Open.
- [x] **`changed.sh gui-darwin`** gains the workflow file, so a change to how the app is built is exercised by building it.
- [x] **The CLI's docs and `ci.yml`'s header** no longer call `ci.yml` the only workflow: it is the only one that releases (M8's decision, unchanged), with the app's beside it.

Decisions taken while building, for veto:
- **Job names `what changed (darwin)` and `build darwin`**: the CLI pipeline's style, never a CLI job's name -- a required check is named by its job alone, and two workflows' `what changed` would be one ambiguous check.
- **One job builds, tests and packages**, rather than a build job and a package job handing the bundle between runners: one call into `cicd.sh`, the artifact made where the app was built.
- **The build job's runner is the gate's answer** -- `xcode-27` when the app changed, `ubuntu-24.04` when it did not -- so an unchanged app costs no Mac runner. The CLI pipeline runs its no-op jobs on their own runners; this departs from that for cost, keeping the same required-name guarantee.
- **The runner is `xcode-27`**, GitHub's macOS 27 image with Xcode 27 -- the only image with the macOS 27 SDK the app targets -- and it is a **preview** image (since 2026-07-16): queueing may be slower, and should it change or move to general availability under another label, this one line moves with it.
- **The rehearsal is the same two commands on the dev host**, as the item specified; `make pr-ci` stays the CLI pipeline's.

**Verified.** The job rehearsed on the dev host, command for command: the gate's question against the latest release (v0.1.9, `81b0da7`) answers `gui-darwin=true` for this branch, `true` with `cli=false` for a darwin-only commit (1b's), and `false` for a docs-only range; `cicd.sh --app darwin --platform macos-arm64 --test --no-defer` built the Release app and passed all 103 tests; `build.sh package` made a 428 KB zip holding `Apogee-0.1.9/Apogee.app`, its eight frameworks and the README, the signature verified once unpacked. The workflow parses as YAML. Bare `lib/scripts/cicd.sh --test`: the CLI's 3550 tests and the app's 103 all pass.

**Not run, so the user's:**
- **The first pull request's run.** The workflow has never run on GitHub: a pull request touching the app should start `build darwin` on `xcode-27` and leave `apogee-gui-darwin` on the run; one that does not should pass `build darwin` with its steps skipped. No push was made.
- **The required checks.** Once that run passes, and before the merge: `lib/scripts/required-checks.py --pr <N>` shows `what changed (darwin)` and `build darwin` joining the "Stable: CI must pass" ruleset, and `--apply` sets them -- a repository setting, the user's to change.
- **The artifact launched on a Mac** -- downloaded from the run and opened (right-click, Open) -- the item's manual check.

### 2026-10-20 — a Debug build that would not link, fixed

**What happened.** A Debug build in Xcode failed linking `PresentationApp`: `Preferences.standard()` and `ProcessSpawner`'s symbols undefined, "referenced from: default argument 1/2 of `ApogeeClient.init(…)` in `AppViewModel.o`". Two causes, both fixed:
- **The code** (1b's): `ApogeeClient.init` defaulted `spawner: = ProcessSpawner()` and `preferences: = .standard()`. Swift compiles a default argument into its caller, so `PresentationApp` -- which links `BusinessSession`, not `InfrastructureProcess` or `DataPreferences` -- referenced both, and linked only when Swift's auto-linking happened to add them (it did in `scripts/build.sh`'s clean builds, which is why the suite never saw it). Now `ApogeeClient.init(identity:)` supplies those defaults inside `BusinessSession`, and the full initializer takes every argument; `ReadRunner` the same. `PresentationApp`'s binary references neither module now. The rule went into CLAUDE.md -> Code Style.
- **The environment**: SweetPad's build server had written bare `.swiftmodule` files, from the 12:10 source, into Xcode's shared `Build/Products/Debug`, where they shadow the frameworks' modules -- so every later Xcode build compiled `AppViewModel` against that stale interface. The 36 stale files were moved aside (to the session's scratchpad, not deleted) and the same Debug build, in the same derived data, succeeded. DEVELOPER.md -> Build & test says how to keep it from recurring.

**Verified.** The failing Debug build reproduced in the user's own derived data, then succeeded there after both fixes; `scripts/build.sh test`: 103 tests pass, no warning.


### 2026-10-21 — module schemes and previews (ADR 0004): every module alone, every view seen

**Why.** The user's call of 2026-10-21: each Presentation module gets its own scheme, and the views it creates can be previewed with `#Preview`. Until then:
- the one shared scheme, `Apogee`, built and tested everything;
- no view of the 122 had a preview;
- every screen in track 2 was drawn by a render harness written by hand in a scratch folder and never kept.

[ADR 0004](../../adrs/darwin/module-schemes-and-previews.md) records the rule, and this change adopted it whole.

- [x] **19 shared schemes**, one per Presentation module, `styles` and `app` included (`xcshareddata/xcschemes/Presentation<Package>.xcscheme`). Each builds its framework and runs its own test bundle alone, so Cmd-U in it tests that module. `Apogee` stays the one full build: `scripts/build.sh`, CI and the check go through it.
- [x] **274 named `#Preview`s over the 122 views**, every one inside `#if DEBUG`, each named for the state it shows:
  - not read, read, failed, running;
  - a question or a permission waiting;
  - a play narrated or refused;
  - a session ended, failed or paused;
  - a sheet empty and filled.
- [x] **Each module's `Previews/`:**
  - `PreviewSupport.swift`, the fakes:
    - `PreviewRunner` answers each argv by its longest matching prefix;
    - `PreviewJob` and `PreviewJobs` say recorded updates and end as a child does;
    - the session's `PreviewChat` and `PreviewChats` play a recorded stream as the binary paces it: up to its `session`, then to each `question`, ending as a child that exited or failed;
  - `PreviewDocuments.swift`, the recorded fixtures copied byte for byte;
  - `<Module>Previews.swift`, the view-models driven through their public API.

  Each module keeps its own copy, as each test bundle keeps its own scripted support. The media places write their records to a folder under the temporary directory. No preview starts `apogee`, reads `~/.apogee` or the person's folders, or reaches the network.
- [x] **The layering check holds it** (`ModuleMap` now reads every shared scheme). Each rule is pinned on a planted violation:
  - every Presentation module has a scheme named for it, building that target and running that bundle;
  - every top-level view in a module's sources is constructed by a `#Preview` in its own file;
  - previews and `Previews/` files sit wholly inside `#if DEBUG`;
  - `PreviewProvider` appears nowhere;
  - no preview names a real starter or runner (`ApogeeClient`, `ReadRunner`, `JobStarter`, `ProcessSpawner`).
- [x] **Docs:**
  - CLAUDE.md's checklist (a new view has its preview, a new Presentation module its scheme) and its map;
  - the Presentation card's "Seen on its own" and "Changing this layer";
  - DEVELOPER.md's tree, the layering check, "Adding a module" and "Previewing a view".

**Decisions made while building** (2026-10-21, each recorded for veto):
- **Declared dependencies, never reached around.** Where a preview must make another layer's type (a `ReadDocument`, a `ChildExit`, a `ShellViewModel`'s `Preferences`), its target declares that module. Twelve edges joined eight targets, each downward and allowed by ADR 0001; the ADR's Landed note lists them. Swift would have let the types be made through an initializer's parameter with no import. That leaves the link to auto-linking, the cause of 2026-10-20's Debug link failure.
- **A state with no recording has no preview**, rather than an invented one. The ADR's Landed note lists them: compose's failure, a few failed list reads, a website permission, a card with several questions.
- **Documents beyond the two fixture folders,** each cited in a comment beside it:
  - those the module's own tests hold inline;
  - the CLI's pinned `write_file` diff for the permission card's change, from `fs_test.cpp`, since no recorded session carries a diff.

  A trimmed recording counts as a slice: review's empty targets, the store without its voice model.
- **One stream's values were adapted:** compose's rendering preview says scene 2 of 3 to fit its test's three-scene project, from a recorded two-scene stream.

**Verified.**
- `check-previews` (the check's preview rules, scripted) finds nothing across the 19 modules. Each module's scheme builds alone in Debug with no warning.
- Headless runs of the previews' setups against the Debug frameworks reached the states they are named for:
  - a play running and narrated;
  - a question waiting;
  - a session ended, failed and paused;
  - a run training;
  - an ingest running;
  - a refused promotion;
  - the media places' records.

  Offscreen renders drew the library's, the session's, and the tasks', knowledge and training places'.
- `scripts/build.sh test`: 336 cases (331 before, plus five layering tests), no Swift warning. `thisProjectHoldsTheLaw` holds the real project to every new rule.
- Bare `lib/scripts/cicd.sh --test`: exit 0, the CLI's 3,597 tests and the app's 336 cases passing.

### 2026-10-22 — `children-get-the-shell-path` (maintenance item M6): the app's children get the person's shell PATH

**Why.** The user's run, 2026-10-22: a session refused `no backend serves 'claude' (configured backends: GPT-OSS-20B, … Qwen3.8-27B)`, though `claude` worked in their terminal. Launched from the Dock, the app handed every `apogee` child launchd's `PATH` (`/usr/bin:/bin:/usr/sbin:/sbin`). Every vendor CLI their cloud backends run was out of reach:
- `claude` and `codex` in `~/.local/bin`;
- `gemini` in `/opt/homebrew/bin`;
- `ollama` in `/usr/local/bin`.

That was the cost 1b recorded and deferred: "Widening the child's `PATH` is a later, deliberate call." The user read the refusal as a backend rename not mapping. It wasn't; the CLI's M26, shipped the same day, now says why.

- [x] **`ShellPath`, in `InfrastructureProcess`, asks the person's login shell once per launch.**
  - The command is `$SHELL -ilc '/usr/bin/printenv APOGEE_PATH_MARKER; /usr/bin/printenv PATH; /usr/bin/printenv APOGEE_PATH_MARKER'`, with `/bin/zsh` when `$SHELL` is unset. It runs through `LoginShell`, by `posix_spawn` in a session and process group of its own, in `HOME`, its input and errors on `/dev/null`.
  - The marker's value is only in the environment, never in the command text, so a profile that echoes commands can't print it early. Only `PATH` is read, between the marker's first two printings.
  - An answer needs both markers, a non-empty `PATH` and exit status 0. Output is capped at 1 MiB.
  - It has a 5-second deadline. Past it, the shell's whole process group is killed.
- [x] **The fallback** is `~/.local/bin:/opt/homebrew/bin:/usr/local/bin` ahead of the `PATH` the app inherited, `~` expanded and each directory once, in order. It is used for a shell that hangs, fails, isn't there or prints no `PATH`, and before the answer arrives. The reason is said: "didn't answer within 5 seconds", "exited with status 1", "isn't there", "didn't print its PATH", "hasn't answered yet".
- [x] **Every child gets it.** `ProcessSpawner` lays the current `PATH` under each child's own variables (`ChildCommand.environment(over:path:)`) without waiting, so a command's own `PATH` still wins. `capture` goes through `spawn`, and it is the source's only `Process()`.
  - The app's composition (`AppViewModel`) starts the ask before any child. The composition the tests use never starts it.
  - `PresentationApp` now depends on `InfrastructureProcess`, a downward edge, added by hand with no re-sort.
- [x] **Settings' General pane says which `PATH` the app's sessions use,** read only: one directory per line, then whether it came from the shell or the fallback and why. Two new previews (from the shell; the fallback past its deadline). The existing "not read yet" preview covers "Asking your login shell…". Its read runs on its own `.task`, so the deadline never delays the pane's other reads.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open calls' defaults, taken:**
  - the interactive login shell (`-ilc`), as editors such as VS Code resolve it, so `.zprofile` and `.zshrc` are both read, with a 5-second deadline;
  - the read-only Settings row.
- **The fallback's directories go ahead of the inherited `PATH`,** in a terminal's order (Homebrew and `~/.local/bin` before `/usr/bin`). Its base is the inherited `PATH`, launchd's from the Dock and the terminal's when started from one.
- **`posix_spawn`, not `Process`.** `Process` can't give the shell a session and process group of its own. A new session also keeps an interactive shell from taking the terminal of an app started from one. Signals are reset, and no file descriptor of the app's leaks in.
- **A successful ask leaves the profile's background jobs alone;** only a shell past its deadline has its group killed. The run counts as finished once the shell has exited and its output closed or both markers arrived, so a background job holding the output open doesn't stall it.
- **The road not taken stays recorded:** the CLI searching well-known directories itself would guess, and miss nvm's or a version manager's directories.

**Verified.**
- **17 new cases:**
  - `ShellPathTests` (13):
    - the user's case, a profile printing around the markers with a decoy marker-like string;
    - a child through the real `ProcessSpawner` carrying the answer under its own variables;
    - a command's own `PATH` winning;
    - a shell that never answers cut at the deadline, it and its background child gone, children given the fallback;
    - a shell that exits non-zero, no shell at all, and one that exits 0 printing nothing;
    - input closed;
    - a child before the answer given the fallback, and one after the answer;
    - asked once, and never begun meaning never asked;
    - the fallback's shape, and the defaults.
  - `ChildCommandTests` +1, `SettingsViewModelTests` +2 (the shell and fallback wording), `AppViewModelTests` +1 (Settings given the resolver; building the view-models never starts the shell).
- **Live check,** under `env -i HOME=$HOME PATH=/usr/bin:/bin:/usr/sbin:/sbin`: the real `/bin/zsh` answered in 0.83 s with 17 directories. Under launchd's `PATH`, `command -v` found none of `claude`, `codex`, `gemini` or `ollama`. Through `ProcessSpawner()` it found all four. Nothing was run but the lookups.
- **Runs:** `InfrastructureProcessTests` passed 34 of 34, six runs. The `PresentationSettings` and `PresentationApp` schemes passed 10 of 10 and 4 of 4. `build.sh test` passed 400 of 400, three runs. One early flake, the never-answers test missing a 0.5-second deadline under load, was fixed by a 2-second test deadline, with its pid written first.
- `check-previews` finds nothing.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,848 tests and the macOS app's 400 cases passed, with no Swift warning.

**Not done:**
- **csh and tcsh** refuse `-ilc` (their `-l` must stand alone), so those users get the fallback.
- **The design canvas** (`lib/design/spec`) doesn't yet show General's new row.
- **The app run from the Dock against the real binary** (`check` finding all four CLIs) is the user's run: it needs the real `apogee` against `~/.apogee`. The live harness check stands in for it.

### 2026-10-22 — `resumed-chat-shows-its-turns` (maintenance item M7): a resumed chat shows its earlier turns

**Why.** The user: "When we reload a chat, I want the previous turns to show." A reopened conversation drew only `resumed: 5 earlier turns of this conversation aren't shown here -- apogee keeps them, and the model still has them`. The transcript said the turns existed because the CLI handed a driver no read of them. The CLI's M27, shipped the same day, added that read: `chats show <id> --output-format json`.

- [x] **`SavedChat`** (`business/reads`): `chats show`'s document typed, every field optional, unknown fields tolerated.
- [x] **A resuming session reads its turns.** On `start()` (first open, Try again, Start again), a session with a conversation id starts `chats show <id>` and the child together. Before drawing the child's first event, it waits for the read and hands the turns to the transcript.
  - Live events wait in their stream meanwhile, and the input stays on "Starting" until the session event opens it. So whichever comes first, the earlier turns stand above the live ones, and the notice is never drawn when the read succeeds.
  - A session the app paused and carried on, or restarted for its settings, reads nothing.
  - `Transcript.earlier` folds only into an empty transcript.
  - The Sessions library passes its runner to every session, and a new session it later identifies reads its turns back when started again.
- [x] **The earlier turns are drawn as live ones:**
  - the user's text, the answer, and tools as folded activity lines (`[tool] read_file {"path":…} -- returned 30 bytes`);
  - a compaction as a notice where it happened ("history compacted; what came before is this summary:");
  - an unanswered turn as "no answer kept: the turn was cancelled or failed", the CLI text view's words;
  - attachments as quiet notices, one heading the turns ("attached to the chat: …") and one after the turn each rode.

  A divider, "earlier in this conversation" with an up-arrow, stands where the live session takes over, and live turns number on from the session's `nextTurn`.
- [x] **An older binary keeps the notice.** Where the read is refused or prints no chat, the notice reads exactly as before.
- [x] **ADR 0003:** `chats show` is recorded on the `chats` row's note (Sessions, plus the session window) and pinned by a test, since the table classifies top-level words. The parity fixture's refresh against the branch's binary left it unchanged (29 words).
- [x] **Recorded from the branch's binary** over a sandbox home in scratch, the home written `/Users/someone/.apogee`. A driven `chat --tools` was run over stream-json, hello first as the app runs it, with two mock backends and an unreachable one. It made every shape asked for and one more:
  - a compaction, a plain turn, a `read_file` tool call, an attachment, and a failed turn (`answered: false`);
  - `chats show`'s JSON and text (`chats-show.json`, `.txt`), `chats list`, the resumed session's opening (`resumed-chat.jsonl`, `next_turn` 6, one live turn 6);
  - a pre-M27 build's refusal of the read (`chats-show-refused.err`).

  The previews embed them byte for byte.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open calls' defaults, taken:** every earlier turn is drawn as a live one, with no paging, tools folded and a compaction a notice where it happened.
- **The read is held before the first live event,** rather than spliced in later. The live path is unchanged, and no row already drawn is moved or removed. The wait has no deadline of its own beyond the read's 60-second limit; `chats show` answers in milliseconds.
- **The divider stands where the live session takes over,** as the item's seam put it, with an up-arrow so it reads as pointing at the turns above.
- **Answers are plain text, live and earlier alike.** The app draws no markdown in a live answer, and earlier answers share that row, so `**bold**` shows literally in both. Rendering markdown would change every live answer and is its own item.
- **Attachments are quiet notices,** not chips in the user's card, which would have changed the user row everywhere.
- **Two new row kinds,** `.unanswered` and `.divider`. The history does not say whether an unanswered turn was cancelled or failed, so it is neither the "stopped" row nor the failed-turn card.

**Verified.**
- 17 new cases:

  | Suite | Cases |
  |---|---|
  | `SavedChatTests` (6) | `recorded`, `numberedAsTheSessionNumbers`, `textFormAgrees`, `theRead`, `tolerant`, `notAChat` |
  | `TranscriptTests` (+3) | `earlierThenLive` (the reducer over the recorded read and stream, live turn 6, no notice), `olderBinaryNotice`, `earlierOnlyIntoAnEmptyTranscript` |
  | `ResumedSessionTests` (6) | `readFirst`, `sessionFirst` (status held at connecting with no rows until the read answers), `olderBinary`, `unreadable`, `pausedAndCarriedOn` (reads once), `newThenStartedAgain` |
  | `SessionLibraryTests` (+1) | `openedChatReadsItsTurns` |
  | `ParityTests` (+1) | `chatsShowPlaced` |
- **Module schemes:** `PresentationSession` passed 42 of 42, `PresentationSessions` 25 of 25, `PresentationShell` 19 of 19, and `BusinessReadsTests` with the layering check 64 of 64.
- **`check-previews`** finds nothing.
- **A live harness over the real binaries** drew the earlier turns, the divider and live turn 7 on the M27 build, and the notice on the older one.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,859 tests and the macOS app's 417 cases passed, with no Swift warning.

**Not done:** markdown in answers, live or earlier.

### 2026-10-22 — `markdown-in-chat-answers` (maintenance item M8): chat answers render their markdown

**Why.** The app drew every chat answer as plain text, live and resumed. The answer row was a `Text(answer.text)` (`session/Views/TranscriptRow.swift:25–31`), and SwiftUI parses markdown only from a string literal, never from a `String` value. So `**bold**`, inline code, lists and code fences showed raw. Nothing in the app rendered markdown. The design draws answers formatted (`lib/design/spec/html/main.html:300–345`): prose, inline code, and a code block under a caption with Copy. M7, which draws resumed turns through the same row, named the gap.

- [x] **`MarkdownText`, a shared component in `styles`, over a Foundation-only model** (`Components/MarkdownDocument.swift`). The model runs `AttributedString(markdown:)` with its full syntax and groups the runs into a tree by their `PresentationIntent` components; that grouping is its only parsing of its own. The blocks it yields:
  - paragraph, heading (`#` h1, `##` h2, deeper h3), and list with its items, keeping written numbers;
  - quote, code (its language or "code" as the caption), rule, and table with column alignments, short rows padded;
  - runs in no block (HTML) kept as written.

  Inline: emphasis, strong, code, strikethrough, link and image.
- [x] **Drawn in the design's terms:**
  - **Inline code:** mono on `Palette.control`, rounded through a `TextRenderer`, used only on text with code or links, so a plain answer is pixel-identical to before in both themes.
  - **Code blocks:** bordered on `Palette.code`, under the language caption and a **copy** button that says "copied".
  - **Links and images:** links in the text colour, underlined in `line.strong`. An image is drawn as its alt text and address, never fetched.
  - **Selection** works within each block.
- [x] **Links follow the system only for `http`, `https` and `mailto`.** Every other scheme, `file:` included, is drawn but not opened. A small bubble above a link shows its address on hover, adding "not opened" where it isn't followed.
- [x] **Streaming.** The answer row draws `MarkdownText(answer.text, streaming: !answer.finished)`. The parse runs in an `Equatable` child, so once per redraw, not per delta, and once for a finished answer.
  - **At the stream's edge:** an unclosed fence draws as a code block in progress, never its fence line raw, and an unclosed `**` or backtick shows literally until it closes.
  - **Two edge rules, applied only while streaming:** a last line of markers alone waits for the rest of its line (else `Text\n-` flashes as a heading), and a last paragraph opening with `|` waits for its delimiter row.
- [x] **Recorded from the branch's binary,** over a sandbox home in scratch, the home written `/Users/someone`.
  - A driven `chat`, launched as the app's `ChatLaunch` launches it, with the scripted mock answering the design's asyncio answer in markdown. The answer carries every shape, plus an ordered list, a quote, a rule, and `mailto:` and `file:` links. It streamed as 150 deltas of 8 bytes (`markdown-answer.jsonl`).
  - Its `chats show` (`chats-show-markdown.json`).
  - The script asserts the deltas join to the scripted text.
- [x] **Previews:** `styles` gained its `Previews/`, with 5 previews of the component plus one more (a table's header waiting for its delimiter row). The session has 3 new row previews: a full answer, a resumed one, and one mid-stream with an open fence.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open calls' defaults, taken:** no syntax colouring; the user's own words unrendered; the answer re-parsed per redraw, with no caching.
- **No caching, by measure.** One parse took 0.41–0.49 ms for the recorded 1.2 KB answer, 4.3–4.5 ms at 12 KB and 18.6–18.9 ms at 48 KB (Release). 1,500 re-parses of the 12 KB answer averaged 2.15 ms, a quarter of a 60 Hz frame. Foundation's own parse is about 90% of each figure, and caching blocks would mean splitting the source before Foundation reads it, the hand-rolled parser the item ruled out.
- **A single newline stays a line break,** unlike CommonMark, as the CLI's terminal renderer keeps it, so a plain answer reads as written.
- **The design's line heights are not applied,** matching the rest of the app. Its 10 and 14 point gaps map to `Spacing.m` and `Spacing.s`.
- **Two files, not one,** so the model being SwiftUI-free is structural.

**Verified.**
- 12 new cases:
  - `MarkdownTests` (11):
    - `recordedAnswer`, `readBack` (M7's read-back answers render too);
    - `streamedInPieces`: each of the 150 recorded prefixes keeps blocks that never change once settled, and no closed marker raw;
    - `openFence`, `edge`, `plainAnswers`, `structure`;
    - `linkSchemes`, `linkClicks`, `imageNeverFetched`, `copyCode`. File links and images are checked through an injected opener, with network requests recorded beside a control fetch.
  - `TranscriptTests` +1: `markdownLiveAndReadBack`.
- Three mutants were each caught by at least one test: no held-back line, no table wait, and a soft break as a space.
- The `PresentationStyles` scheme passed 16 of 16, `PresentationSession` 43 of 43, and `build.sh test` 429 of 429. The layering check passes, and `check-previews` finds nothing. The project file is unchanged.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,859 tests and the macOS app's 429 cases passed, with no Swift warning.

**Not done:**
- Hover with a real pointer is the user's live pass. SwiftUI ignores synthetic mouse events, and the bubble's placement was checked on a scratch copy instead.
- Syntax colouring: the design's `code.*` tokens are not in `Palette`.
- Markdown in Review, Knowledge and Tasks, which can reuse the component.

### 2026-10-22 — `code-syntax-colouring` (maintenance item M9): code blocks coloured by syntax

**Why.** M8 drew a chat answer's fenced code in one colour (`MarkdownText`'s `Text(verbatim: code.text)`), leaving out the design's five code colours by its own open call. The design colours code with `code.keyword`, `code.string`, `code.comment`, `code.number` and `code.function` (`json/tokens.json`; the prototype's `.k .s .c .n .f`, `main.html:18`). It colours a diff's added lines `status.accent` and its context `text-tertiary` (`main.html:414–424`). The app's `Palette` carried none of the five. Every pair clears 4.5:1 on `surface.code` in each theme; the lowest is `code.string` in light, at 4.81:1.

- [x] **The five code colours join `Palette`** as `ColorToken`s with the design's light, dark and contrast values, in `Palette.tokens`, pinned to the design. `ColorToken` gained an internal `nsColor` for the code block's build.
- [x] **`CodeLexer`** (`styles/Components/CodeLexer.swift`, Foundation only) is one left-to-right pass over the code's UTF-8 bytes, producing spans (kind and range). Each language is one row of a table: keywords, line and block comment markers (nesting in Swift, Rust and Kotlin), string forms, definition words, and whether a call names a function. It finds:
  - **keywords,** with the literals (`None`, `true`, `nil`). A word after `.` is a member and never a keyword (`promise.catch(`), except Rust's `.await` and Swift's `.self`, `.init` and `.Type`.
  - **comments.** In shell and YAML, `#` starts one only where a word could start, so `$#` and `a#b` are not comments.
  - **strings:**
    - escapes and triple quotes;
    - raw strings (Swift `#"…"#`, Rust `r#"…"#`, C++ `R"x(…)x"`, Go backticks, C# `@""`);
    - JavaScript/TypeScript templates, tagged ones too, their interpolations read to the matching bracket;
    - characters, so a Rust lifetime `'a` is no string;
    - here-documents in shell and Ruby, and SQL/YAML doubled quotes;
    - prefixes (`rb''`, `u8""`).
  - **numbers:** ints, floats, hex, octal and binary, exponents, underscores, suffixes, and versions like `1.2.3`. Never inside a word, and a shell `$1` is no number.
  - **function names:** the word after `def`, `func`, `fn`, `function`, `fun` (SQL's `function`, `procedure`) on its line, past qualifiers such as `def self.name`; a word directly before `(`; Rust's `name!(` macros.
- [x] **Languages:**
  - python (`py`, `python3`, `py3`), swift;
  - javascript (`js`, `jsx`, `mjs`, `cjs`), typescript (`ts`, `tsx`, `mts`, `cts`);
  - c (`h`), cpp (`c++`, `cc`, `cxx`, `hpp`, `hxx`, `hh`), objc (`objective-c`, `obj-c`, `objc++`, `mm`, …);
  - rust (`rs`), go (`golang`), java, kotlin (`kt`, `kts`), csharp (`cs`, `c#`), ruby (`rb`);
  - shell (`sh`, `bash`, `zsh`), sql, json, yaml (`yml`), toml;
  - diff (`patch`).

  The language is the info string's first word, in any case (`python:src/x.py` too). Any other, or none, is uncoloured as before.
- [x] **A diff colours by line:**
  - `+` `Palette.accent`, `-` `Palette.error`;
  - `@@`, `+++`, `---` and the tool's lines (`diff --git`, `index`, `\ No newline`) `textTertiary`;
  - context `textTertiary`, as the design draws it.
- [x] **Drawn once per change.** The code `Text` sits in a private child redrawn only when the code changes, so hover and copy never re-lex. Each span's colour is set over its range in one `NSAttributedString`, five times faster than appending styled runs (6.8 ms against 34 ms at 48 KB). Copy still takes `code.text` alone. Selection's plain-text flavour equals the code.
- [x] **Streaming:** the lexer runs where M8's parse runs, and only the growing block re-lexes. A token is decided only from what precedes it and the rest of its own line, so a finished line never changes colour, and an open string or block comment colours to the edge.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open calls' defaults, taken:**
  - the languages, plus the aliases above;
  - no language guessed;
  - a diff coloured by line;
  - inline code uncoloured.
- **A diff's context is `textTertiary`,** as the design's figure draws it. The permission card's diff uses `textSecondary`; switching is one line in `MarkdownText.token(for:)`.
- **`+++` and `---` are known by prefix,** as the permission card knows them, so a removed line whose own text starts with `--` reads as a header.
- **The lexer follows the design's lead:**
  - **Swift argument labels:** a keyword used as one (`sleep(for: …)`, `default: 0`) stays plain. The recording showed `for:` coloured as a keyword without the rule.
  - **Built-in types** that are not reserved words (`str`, `Int`, `i32`, Go's `int`) stay plain, as the design leaves `str` plain. In C, Java and C# they are keywords.
  - **Quotes:** one opens a string only where a word could start, so the apostrophe in `don't` opens nothing, and a one-line string stops at its line's end.
- **Selection's rich-text flavour now carries the colours.** The plain-text flavour equals the code. Stripping colour from the rich text would mean taking over AppKit's copy; it is left as is.

**Verified.**
- **Measured** (optimised build):

  | Block | Lexing | Building the coloured text |
  |---|---|---|
  | 12 KB | 0.19 ms | 1.7 ms |
  | 48 KB | 0.62 ms | 6.8 ms |
  | 200 KB | 2.5 ms | 28 ms |

  A 48 KB block arriving in 8-byte pieces lexes in 0.31 ms on average, 0.67 ms at worst, per redraw. The recorded answer's 2,977 bytes add 0.014 ms to its 0.358 ms parse.
- **Recorded** as M8's was, from the branch's binary over a sandbox home, driven as the app launches a chat, against the scripted mock:
  - `code-answer.jsonl`, 373 deltas: fences in Python, Swift, TypeScript, Rust, bash and JSON, the design's patch as a diff, an unnamed fence of program output, and an Elixir fence for one the lexer does not know;
  - its `chats show` (`chats-show-code.json`).

  The previews embed them byte for byte.
- **20 new cases:**
  - `CodeLexerTests` (17), among them:
    - `designsAnswer`: M8's recorded Python coloured exactly as `main.html` marks it;
    - `everyCut`: every sample cut at every character;
    - `streamedInPieces`: all 373 recorded prefixes;
    - `drawnInItsColours`: each exact token colour found in rendered pixels;
    - `copyTakesThePlainCode`.
  - `StylesTests` +2:
    - `codeTokensMatchTheDesign`;
    - `codeContrast`: every code colour and the three diff colours at least 4.5:1 on `surface.code` in each theme, the WCAG ratio computed in the test.
  - `TranscriptTests` +1: `codeLiveAndReadBack`.
- **Mutation:** 8 of 8 mutants were caught.
- **Runs:** the `PresentationStyles` scheme passed 35 of 35, `PresentationSession` 44 of 44, and `build.sh test` 449 of 449, the layering check's 25 among them. `check-previews` finds nothing.
- **Previews:**
  - code coloured by language, in Graphite Light, Graphite Dark and High Contrast;
  - a diff;
  - a fence open mid-stream with a string open at its edge;
  - the session's code answer, live and read back.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,859 tests and the macOS app's 449 cases passed, with no Swift warning.

**Not done:**
- Selection's rich-text colours, recorded above for the user's call.
- No live pass of the app against the installed binary. The renders were offscreen.

### 2026-10-26 — `session-label-follows-its-chat` (maintenance item M10): a session's window says the chat and the model it is running

**Why.** The user, 2026-10-22, with a screenshot: "I am running a local model and it is not displaying it correctly. It just says claude, instead of the local model name." Their window was headed `claude`, and its inspector named the chat `20261022-214642-9a66`, 0 turns, model and backend `claude`. Meanwhile a Gemma conversation's eighth turn streamed in it. The saved records said `9a66` was `claude` with 0 turns, and the conversation was `20261022-214648-d3e2`, on `Gemma4-26B-Instruct-mixed_4_8`. Both defects reproduced on today's source as failing tests first:
- **The label followed only the opening event.** `Transcript` set `model` from the `session` event alone and ignored each answer's `result.model`. A switch made from the settings sheet (since 4b a held `set` line) left the header and the inspector on the launch model all session (`SessionLabelTests`: `labelFollowsTheAnswer`, `headerFollowsTheSwitch`, `olderBinaryLabelsTheSame`).
- **A new session was pinned to the wrong chat.** Its "listed before" snapshot came from the cached list, not a read after the left session had closed, and the guess took any chat that appeared, empty ones included.
  - **On a binary before the CLI's M28,** which saves an unsent chat with 0 turns, a new session opened from an unsent one was named for the empty chat (`73de` in the recording).
  - **Rename and Delete followed it:** they ran `chats title 73de` and `chats delete 73de`, and a relaunch reopened it (`SessionIdentityTests`, six of seven failing first).

- [x] **The label follows the CLI's word.** A `result` naming a model moves `model`, and the header and the inspector's Model read it. A `set` notice is never read for a name.
- [x] **So do the meter and the monitor.**
  - **The context meter** re-reads the window (`models info <model>`) when a `result` names a different model, since neither `result` nor its `usage` carries one. A failed read shows unknown, a late read for a model no longer answering is let go, and an answer from the same model reads nothing again.
  - **The monitor:** `MachineSession` renames the session's registry entry "Session: <model>" on such a result.
- [x] **A session that names its chat is identified by it at once.** The `session` event's `chatID` (the CLI's M28) is decoded, an unknown field tolerated as before, and `preferences.openChat` records it.
  - **Named versus written.** On M28 a new chat is written only once a turn is answered, so `--resume` of an unsent session's id would be refused. `SessionViewModel` keeps `isSaved` and `savedChatID`, learned from the list, not inferred. Relaunching, reading back, Rename, Delete and the inspector's Saved line use the saved id, and a chat named but unwritten starts afresh on a pause, suite switch or Start again.
- [x] **Without `chat_id`, the guess is made right.** Its snapshot is a fresh `chats list` read in `SessionLibraryViewModel.replace(with:starter:)`, inside the close loop, as 4a left room for. If another opening arrives while the read waits, the loop closes it and reads again, and `make()` runs synchronously after the loop, so only one child is ever live. `identifyNewSession` passes over chats with 0 turns.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:**
  - between a switch and the next answer, the header (and the meter) keep the model that last answered, and the CLI's notice stands in the transcript;
  - the inspector's Backend reads the session's own chat row, refreshed after each turn. After the switched turn it says `Gemma4-26B-Instruct`.
- **A `--private` session ignores any `chat_id`,** keeping 4i's `whereItCannot`.
- **The 0-turn skip has one exception:** the older private fallback's promised delete, so an unsent `--no-recall` chat on a pre-52d binary is still deleted.
- **The snapshot is read only for a launch that may need a guess:** new, execute, the older private fallback. A failed read makes no guess. ⌘N and launch now read `chats list` twice.
- **A relaunch reopens only a listed chat,** so an unsent one opens a new session.

**Verified.**
- **Recorded** from the branch's binary over a sandbox home, with mocks `claude` (the default) and `Gemma4-26B-Instruct`, each session driven as the app launches one, the home written `/Users/someone`:
  - `switched-to-local.jsonl`, `new-unsent.jsonl` and `private-unsent.jsonl`;
  - the lists around them;
  - each model's `models info`, the local one over a stand-in GGUF header as 4i made them (8192 tokens).

  **The older shapes are partly hand-made.** The installed binary is M28's own commit, so `switched-to-local-older-handmade.jsonl` and `new-unsent-older-handmade.jsonl` are its recordings with `chat_id` alone removed. The older lists are real, holding the empty chat a pre-M28 binary wrote during M28's probe (`20261025-050011-73de`, 0 turns).
- **24 new cases:**
  - `SessionChatTests` (2);
  - `SessionLabelTests` (5);
  - `SessionNamedChatTests` (3);
  - `SessionIdentityTests` (9), among them `olderBinaryGuessesRight`, `olderBinaryActsOnTheRightChat`, `emptyChatPassedOver` and `namedAtOnce`;
  - `SessionMeterTests` (3);
  - `SessionRegistryLabelTests` (2).
- **Repeat runs** over 10 iterations: `PresentationSession` 840 of 840, `PresentationSessions` 830 of 830 and `BusinessSessionTests` 310 of 310. `check-previews` finds nothing in session or sessions.
- **Mutation:** removing the fresh snapshot, the 0-turn skip, the private delete's exception, the window re-read, its late-read check or failed-read fallback, or the rename each fails its own test.
- **Three new previews:** the header after a switch has answered, the same switch not yet answered, and the inspector on the identified chat.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 834 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- The user's own empty chats from before M28 (`9a66`, `7e1e`) stay listed until they delete them.

### 2026-11-21 — `app-dev-channel` (maintenance item M18): a development build of the app runs on the dev channel

**Why.** The user's call, 2026-10-31: development runs on the dev channel. The release `apogee`, `~/.apogee` and the installed `Apogee.app` are the production install, changed only by what a release ships, so its updaters are tested for real (the CLI docs' [Development runs on the dev channel](../cli/CLAUDE.md#development-runs-on-the-dev-channel)). The CLI has had the channel since its M10; the app had none. Measured 2026-10-31: discovery tried the release `~/.local/bin/apogee` before `apogee-dev`, so any build with both installed drove production; Debug and Release shared `com.quantumcompiler.apogee`, so a development run read and wrote the installed app's `UserDefaults`, its binary override among them; and `build.sh open`, the way to try a build, built the Release app.

- [x] **Discovery takes the channel as a value** (`DataDiscovery`). `InstallChannel` (new, `release` and `dev`): `init(bundleValue:)` reads a bundle's `ApogeeChannel`, `dev` being the dev channel and anything else or nothing the release, and `installHint` is the channel's install line. `candidates(override:channel:)` and `locate(override:channel:)` replace the channel-less pair. The release channel looks where it always has (the override, `apogee`, `apogee-dev`, `apogee-test`); the dev channel at the override and `apogee-dev` alone, so the release binary is never run. `DiscoveryOutcome.notFound(skipped:channel:)` carries its channel, and the outcome's `installHint` is that channel's: on the dev channel, `Install the dev channel with: make -C lib/src/cli install MODE=dev`, the mod's own wording.
- [x] **The client and the not-found screen.** `ApogeeClient` holds a `channel` and locates on it; its existing initializers stay on the release channel and two new ones take a channel. The session's not-found screen shows the outcome's channel's line, and a preview draws it ("Apogee Dev, apogee-dev isn't installed").
- [x] **The composition root reads the channel once.** `AppViewModel` reads the bundle's `ApogeeChannel`, keeps it as `channel`, names the window "Apogee Dev" on the dev channel and builds its `starter`, `ApogeeClient`, on it. Nothing below reads a build setting (ADR 0001). `PresentationApp` now links `DataDiscovery` to name the type, a declared Presentation-to-Data edge. The About panel and the menu bar say "Apogee Dev" through the bundle's own name.
- [x] **The project** (`Apogee.xcodeproj`, the app target's two configurations): `APOGEE_CHANNEL` (`dev` in Debug, `release` in Release), `APOGEE_CHANNEL_SUFFIX` (`.dev`, empty), `PRODUCT_BUNDLE_IDENTIFIER = com.quantumcompiler.apogee$(APOGEE_CHANNEL_SUFFIX)`, `PRODUCT_NAME` and `INFOPLIST_KEY_CFBundleDisplayName` "Apogee Dev" in Debug (Release's unchanged), `ASSETCATALOG_COMPILER_APPICON_NAME = AppIcon-Dev` in Debug, and `INFOPLIST_FILE = Info.plist` in both. `lib/src/darwin/Info.plist` (new) holds one key, `ApogeeChannel = $(APOGEE_CHANNEL)`, merged into the generated Info.plist. The schemes are untouched.
- [x] **The dev icon** (`AppIcon-Dev.appiconset`, committed). `icon.sh generate` makes it beside `AppIcon` from the same images: `scripts/icon-dev.swift` (new, compiled and run by the script) draws each of the ten into sRGB and multiplies its red, green and blue by the design's warning amber (`#E9A23B`, `status.warning` on the dark theme), so the rocket's white is amber on the same black. `icon.sh verify` requires the icon the bundle's `ApogeeChannel` names: `AppIcon` for the release channel or a bundle naming none, `AppIcon-Dev` for the dev channel, any other channel refused.
- [x] **`build.sh --channel release|dev`.** The channel picks the configuration and the bundle: `build` makes the release channel unless told otherwise (`build/<target>/Apogee.app`, CI's path, unchanged), `open` the dev channel (`build/<target>/Apogee Dev.app`), `package` the release channel alone, and `test` and `clean` take none. Every bundle `build` makes, and the one `package` zips, is read back before its signature: its `CFBundleIdentifier`, `CFBundleName` and `ApogeeChannel` must be its channel's.
- [x] **The checks.** `ChannelCheck` (new, in the layering bundle; `ModuleMap` now reads each target's settings by configuration) holds each configuration to its channel, identifier, product and display names and Info.plist, `$(...)` expanded as Xcode does. The Release identifier is pinned to `com.quantumcompiler.apogee` and its name to "Apogee". `IconSetCheck` holds both sets to the master and each configuration to its channel's icon. `BuildChannelTests` covers `build.sh`'s refusals and its read-back on planted bundles. Every call runs a copy of `build.sh` in a temporary app directory with no project, so a refusal that regressed would clean or build that directory, never `lib/src/darwin/build/`, where the suite runs. The per-channel discovery table runs over scripted binaries. `RealBinaryTests` names the channel of the binary it found as a value, so it never depends on the channel the test host was built for.
- [x] **The docs:** the GUI `CLAUDE.md` (the dev channel as built, its "Not yet true of the app" list retired; the codebase map), `DEVELOPER.md` (the tree, the module rows, the icon, the tests, and **Channels: the release app and Apogee Dev**), the layer cards for `discovery` and `app`, the CLI's `DEVELOPER.md` channel table (a column for the app) and its law's line on the app, ROADMAP, the indexes, and every backlog document that waited on this one.

Decisions taken (2026-11-21), each for veto:
- **The recorded decisions:** development runs on the dev channel and the app must not disturb the production install (the user, 2026-10-31); the item sits in the GUI's Maintenance queue, ungated (the spec, 2026-10-31).
- **The document's three defaults, taken as stated:** the dev build's identifier is `com.quantumcompiler.apogee.dev` and its name "Apogee Dev"; Debug builds (Xcode's Run) are the dev channel, `build.sh open` builds dev, and `build` and `package` stay release; the dev channel has no `apogee-test` fallback, and a test-channel app is out of scope until asked.
- **The channel is the configuration.** `--channel` selects Debug or Release, never a settings override on one configuration, so each build has one channel, read from its configuration alone, and the check can pin each. A dev build from `build.sh` is therefore a Debug build, as Xcode's Run is. It is stamped with the release's version like any `build.sh` build; Xcode's Run still says "Development build".
- **`Info.plist` sits beside the project, not in `source/main/`** *(flagged)*. Xcode's generated Info.plist drops a key it does not know: a build with `INFOPLIST_KEY_ApogeeChannel=dev` produced none, measured. A plist inside the synchronized folder is also copied as a resource: in a scratch clone Xcode warned and the bundle carried a stray `Info.plist`. The layering check refuses a membership exception.
- **The release bundle gains one key, `ApogeeChannel = release`**, the document's key. Its identifier, names, icon, executable and settings domain are unchanged (Verified). A bundle naming no channel is read as the release app, as the mod reads its option. An unknown value is read as release by the app and refused by `icon.sh verify`.
- **`PresentationApp` links `DataDiscovery`** *(flagged)*, so the composition root can name `InstallChannel`. That is one build file, one dependency and its proxy in `project.pbxproj`, beyond the document's build settings. Swift links a type's symbols into whatever names it, so routing the value through `BusinessSession` would have failed to link, as `PresentationApp`'s first link failure taught (Code Style).
- **The dev icon is the release icon in the design's warning amber** *(flagged for the user's look)*. The document asked only for an icon made from `Logo.png` through `icon.sh` that is visibly not the release app's. A tint keeps every image's shape, the small sizes' thickened rocket included, and needs no hand-drawn artwork. No design board draws it yet.
- **`package` packages the release channel alone; `package --channel dev` is refused** *(flagged)*. The document's table has `build` and `package` default to release. A dev package would write `apogee-gui-darwin.zip`, the release asset's name, so a dev build is never zipped.
- **`test` and `clean` take no channel.** The suite's bundles are unhosted, and `clean` removes both apps.
- **The discovery API lost its channel-less forms**, so every caller names a channel. `notFound` carries the channel, defaulting to release, rather than a hint string.
- **The not-found screen's title and message are unchanged** ("Apogee isn't installed"); the line to run and the places looked are the channel's.
- **Dated 2026-11-21, the run's date**, though the work ran past midnight.

**Verified.**
- **The gate** (`lib/scripts/cicd.sh --app darwin --test`, run alone, on the final code): green, the Release app built, its identity, signature and icon verified, then **1,245 of 1,245** tests by the result bundle's `totalTestCount` (1,203 before; 42 new), none skipped. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`. Clean Debug (`build-for-testing`) and Release builds in a fresh derived data raised no compiler warning.
- **Red first:** each new test failed before its code existed: compile failures for the new API, then the dev not-found line failing on the release hint. **Fifteen faults planted one at a time in a scratch clone**, fourteen caught by a named test: the release binary among the dev places, the release hint on the dev channel, the session ignoring the outcome's channel, the composition or the client passing the release channel, an unknown bundle value read as dev, the Release suffix moved, Debug naming the release icon, `Info.plist` naming a fixed channel, `verify` ignoring the channel, the tint changed, `generate` not writing the dev set, `package` taking dev, and `package` skipping the read-back. The fifteenth, skipping `build`'s read-back, cannot be reached without building. It runs the same function as `package`'s, and the two real builds below exercised it. Three refusal faults were planted again after review moved `BuildChannelTests` onto copies of `build.sh`: `clean` taking a channel, the `test`/`clean` refusal dropped, and `package` taking dev. Before the move, the first deleted the clone's `build/macos-arm64/` before its test failed. After it, each fault fails its test through its own expectation in seconds, and a marker in the clone's `build/macos-arm64/` survives. The dropped refusal no longer starts a second suite.
- **The Release app, before and after** (`build.sh build`; the before build made before any code changed, the after build on the final code, and a clean Release build in a fresh derived data): `CFBundleIdentifier` `com.quantumcompiler.apogee`, `CFBundleName` and `CFBundleDisplayName` "Apogee", executable `Apogee`, `CFBundleIconName` `AppIcon`, `Contents/Resources` holding `AppIcon.icns` and `Assets.car`, as before. `AppIcon.icns` is byte-identical (sha256 `c4441110…`). The catalog holds `AppIcon` alone, its entries identical by `assetutil --info`; its bytes differ only in the header's Xcode version (the before build reused a catalog compiled by Xcode 27.1) and timestamp. The Info.plist differs by one added key, `ApogeeChannel = release`.
- **The dev app** (`build.sh build --channel dev`, never opened): `Apogee Dev.app`, `com.quantumcompiler.apogee.dev`, `CFBundleName` and `CFBundleDisplayName` "Apogee Dev", executable `Apogee Dev`, `ApogeeChannel = dev`, `CFBundleIconName` `AppIcon-Dev`, its catalog holding `AppIcon-Dev` at every size (`icon.sh verify`), signature verified. A clean build's Resources hold `AppIcon-Dev.icns` alone. The incremental build over derived data from before this item also carried a stale `AppIcon.icns` beside it, harmless since the bundle names `AppIcon-Dev`.
- **`icon.sh generate`**, run twice, wrote identical bytes. `AppIcon.appiconset` and `Logo-320.png` are unchanged from the committed files.
- **`project.pbxproj` compared parsed**, before and after: only the settings above and the one link. The schemes are untouched.

**Not done.**
- **The user's look** (the acceptance criteria's live half): after `make -C lib/src/cli install MODE=dev`, `lib/src/darwin/scripts/build.sh open` opens "Apogee Dev", its Dock icon amber beside the installed app's white rocket, its About and window saying "Apogee Dev". With both CLIs installed it drives `apogee-dev` over `~/.apogee-dev`, and the installed app's settings are untouched (the dev app's domain is `com.quantumcompiler.apogee.dev`). No development build was launched in this run, and nothing was installed.
- **The design draws no board for the dev icon.** If the amber stays, the design queue may want one beside 11a's logo board.
- **Not run:** CI's rows, which wait for a push.

---

### 2026-12-10 — `answer-cut-off-offers-continue` (APG-25): an answer cut off at its length limit says so and offers Continue

**Why.** A long answer stopped mid-sentence -- the ticket's session ended at 1,612 characters, "…by using `Form` for standard spacing" -- and the window drew it as finished, so the person had to see it was cut off and type "Please continue." themselves. The CLI said `stop` on that turn's `result` (its half of APG-25, [the CLI's MILESTONES](../cli/MILESTONES.md#2026-12-10--chat-says-an-answer-was-cut-off-apg-25-a-chat-answer-cut-off-at-its-cap-says-length)); now it says `length`, and the app reads it.

- [x] **The transcript marks it** (`PresentationSession`, `ViewModels/Transcript.swift`): a `result` whose `finish_reason` is `length` (`Answer.cutOffReason`) marks the turn's last answer `cutOff`; it still counts as an answered turn. Read from the field `ProtocolEvent.Result.finishReason` already decoded, so ApogeeKit is unchanged and its interface baseline untouched.
- [x] **Continue** (`ViewModels/SessionViewModel.swift`): `continueAnswer()` sends `continuation`, "Please continue.", as a turn through the window's one send path, the draft left as it was, and nothing while a turn runs; `canContinue(_:)` offers it only while no turn has been sent since the answer (as `canResend` does for Send again).
- [x] **The row** (`Views/TranscriptRow.swift`): under a cut-off answer, "Cut off: the answer reached its length limit" in the warning colour with a scissors symbol, and a Continue button (help: "Asks the model to go on from where the answer stopped"), disabled until the session takes a turn. New strings are SwiftUI literals, as every string in the app is: the app has no string catalog yet.
- [x] **Its preview**, "Cut off at the length limit -- Continue, the session taking turns", over `SessionPreview.cutOff`, a hand-written stream in the recorded shape (`Previews/SessionPreviews.swift`).
- [x] **Tests:** `TranscriptTests` "an answer its result says reached the length limit is marked cut off; one that stopped is not (APG-25)" (the mark, still an answered turn, the continuation's `stop` answer unmarked, a result with no answer marking nothing); `SessionLinesTests` "an answer cut off at its length limit offers Continue, which sends the continuation turn and is offered no more (APG-25)" (over `ScriptedSession`: the row drawn cut off, Continue sends `user: Please continue.`, the draft kept, offered no more once sent, nothing sent mid-turn). `shape` (`Scripted.swift`) draws `answer cut off: …`.
- [x] **Docs:** DEVELOPER.md's `PresentationSession` row and the window's tests; the CLI's machine-mode reference says what `length` means.

**Decisions** (the user's calls, final): the app half is in APG-25; when a result's `finish_reason` is `length`, the app marks the answer cut off and offers a Continue that sends a continuation turn.

**Decisions made while building** (2026-12-10, each recorded for veto):
- **Continue sends "Please continue."**, the words the person typed in the ticket, as an ordinary turn -- no new protocol line, so any binary takes it.
- **Offered until another turn is sent**, then gone, so an old cut-off answer high in the transcript offers nothing that would no longer follow it.
- **Not drawn in the design app first.** The state is one line and one button on the existing answer row; the design queue may want it drawn beside the session board.
- **A turn read back from a saved chat is never marked**: `chats show` keeps no finish reason.

**Verified.**
- **Red first, by mutation:** with the `length` check never matching, both new cases failed (2 of 2); restored, they pass.
- **The suite**, the shared scheme `Apogee` (Debug, `xcodebuild … test`, the project's bundles): **1,346 of 1,346** by the result bundle's `totalTestCount`, no Swift warning; ApogeeKit's own scheme with `-skip-testing:BusinessSessionTests/RealBinaryTests`: **418 of 418**, unchanged code.

**Not verified.**
- **No live pass of the app** (never launched in this item): the row and its button are seen only in their preview's code, not on screen.
- **CI has not run.**

---

### 2026-12-10 — `tools-turns-show-what-they-did` (APG-34): every tools turn shows what its tools did

**Why.** In a session with tools on, the model wrote files with `write_file` on earlier turns, then, asked to "turn this demo into a real xcode project that I can run", answered "…I've updated the following files to make the project "ready" for Xcode: …" on a turn that ran no tool. The window drew that answer exactly as it drew the turns whose files were written; the person learned otherwise only when the code would not build. The CLI knew which tools ran and said none of it; now each turn's `result` carries `tools` (its half of APG-34, [the CLI's MILESTONES](../cli/MILESTONES.md#2026-12-10--turns-say-what-their-tools-did-apg-34-a-tools-turn-says-what-its-tools-did-or-that-none-ran)), and the app draws it. The app decides nothing: it shows the CLI's count.

- [x] **ApogeeKit reads it** (`DataProtocol`, `ProtocolEvent.swift`, `EventDecoder.swift`): `TurnTools` -- `ran`, `failed`, `filesChanged`, `commands`, `noneRan` -- read tolerantly from a `result`'s `tools` (a field missing is zero or empty, an unknown one ignored, a non-object no tools), and `TurnResult.tools`, `nil` from an older binary or a session with no writer. A second `TurnResult` initializer carries it; the old one stays, so the public interface only grows (baseline refreshed: 14 symbols added, none gone).
- [x] **The transcript keeps it per turn** (`PresentationSession`, `ViewModels/Transcript.swift`): a `result` with `tools` puts them on the turn's last answer (`Answer.tools`); a turn that answered nothing but said its tools gets an empty answer to carry them. `Answer.toolsLine` is the words (`ToolsLine`): "No tools ran this turn; no files changed" (refusals counted in it), or "3 tools ran · changed Package.swift, App.swift · ran swift build" -- each file by its last component, three of each then the rest counted -- and `detail`, every file and command whole.
- [x] **The row** (`Views/TranscriptRow.swift`): under each answer of a tools session, the line with a hammer, in the secondary colour -- or, when no tool ran, with a wrench in the warning colour, so an answer claiming edits reads beside it; its help names every file and command whole. An empty answer draws only the line. A result without `tools` draws nothing new.
- [x] **Its preview**, "A tools turn: what its tools did, and a turn that ran none", over `SessionPreview.toolsTurns`: the ticket's two turns, hand-written in the recorded shape (`Previews/SessionPreviews.swift`).
- [x] **Tests:** `KitProtocolTests` "a result says what its turn's tools did; an older result says nothing, and an unknown field is ignored (APG-34)"; `TranscriptTests` `toolsTurns` (a turn that wrote four files, failed a call and ran a build; the ticket's claiming turn, drawn "No tools ran this turn; no files changed"; an empty answer carrying its tools; the turns still counted answered), `noToolsSaid` (no row without `tools`) and `toolsDetail` (the help, refusals worded); `SessionLinesTests` `toolsPerTurn` (over `ScriptedSession`, both turns' rows). `shape` (`Scripted.swift`) draws the line after the answer as ` [<line>]`.
- [x] **Docs:** DEVELOPER.md's `DataProtocol` and `PresentationSession` rows and the window's tests; [reference/darwin/apogeekit.md](../../reference/darwin/apogeekit.md)'s note on `TurnResult.tools`.

**Decisions** (the user's calls, final): the app half is in APG-34, one commit with the CLI's.

**Decisions made while building** (2026-12-10, each recorded for veto):
- **The line rides the answer**, as APG-25's cut-off mark does, not a transcript item of its own: a new item kind would touch every switch over the transcript's 17 kinds for one line.
- **"No tools ran" is drawn in the warning colour** on every such turn of a tools session, a question answered without tools included: the turn that matters is indistinguishable from the rest by anything but the answer's wording, which the app does not read.
- **File names by last component** on the line, the whole path in its help.
- **Not drawn in the design app first.** One line on the existing answer row; the design queue may want it drawn.
- **A turn read back from a saved chat shows nothing**: `chats show` keeps no tool count.
- **`ApogeeKit.schema` moves to 2026-12-10** with the CLI's, over a new recorded fixture, `machine-schema-2026-12-10.json` (from the build-tree binary's `__machine-schema`; it differs from 2026-12-05's only by `result.tools` and the date). No `KitFeature` gates on it: an older CLI sends no `tools` and the app draws nothing new.

**Verified.**
- The app scheme's tests, `RealBinaryTests` skipped: 1354 of 1354 passed (the result bundle's `totalTestCount`); `ApogeeKit`'s package tests: 420 of 420 passed.
- The ApogeeKit interface baseline refreshed by its script: 14 symbols added, none removed.

**Not verified.**
- **No live pass of the app** (never launched in this item): the row is seen only in its preview's code, not on screen.
- **CI has not run.**

### 2026-12-10 — `base-models-flagged-in-pickers` (APG-28): a base model is flagged in the chat pickers and never chosen for the person

**Why.** `google/gemma-4-12B`, a base (pretrained) model, was pulled and registered as a chat backend with no warning, and the app offered it in its chat pickers like any other -- four turns on it then failed. The CLI's half of APG-28 ([the CLI's MILESTONES](../cli/MILESTONES.md#2026-12-10--base-models-said-marked-never-the-default-apg-28-a-base-model-is-said-marked-and-never-the-chat-default)) decides it from the model's files and states it as `base_model: true` on the `models list` row; the app reads that field and never decides itself.

- [x] **ApogeeKit reads it** (`BusinessReads`, `Models.swift`): `ModelRow.isBaseModel` from the row's `base_model` (false when absent -- every other row, and every row of a binary before APG-28), and `ModelRow.baseBackends(_:)`, the configured backends among the rows that are base models. Two public symbols added; the interface baseline refreshed (`refresh-apogeekit-interface.sh`).
- [x] **The pickers flag it** (`PresentationSession`, `PresentationSessions`): `SessionViewModel.baseModelChoices` and `modelChoiceLabel(_:)` -- the one label every chat picker shows a backend by, `<name> (base)` for a base model -- read by the settings sheet's Configured picker (`SessionExtras.swift`) and the execute door's Model picker (`ExecuteDoor.swift`), the library handing both the set (`SessionLibraryViewModel.baseModels`, each new session's sheet too).
- [x] **Never chosen for the person**: `SessionLibraryViewModel.suggestedModel`, the first choice that is no base model, or none -- which leaves the configured default to the CLI; the door's preview that preselects a model asks it. A base model stays offered, flagged: a person may still pick one (training starts from one).
- [x] **The Backends table** marks the row `base` beside its name (`ModelsViewModel.baseMark`, `ModelsScreen.swift`).
- [x] **Tests:** `BaseModelChoicesTests` (3: flagged in both pickers and in a new session's sheet; the suggestion skips a base model, and with only base models suggests none; a list from a binary before APG-28 reads as before), `RowsThatChatTests` "a base model's row says so as the binary states it, and still chats", `ModelsViewModelTests` "a Backends row the binary states is a base model carries the base flag" -- over `store-list-base-model.json`, recorded from the branch's built binary (`config scan --register` over an F16 of `google/gemma-4-12B` with no chat template and one of `google/gemma-4-12B-it` with one, in a scratch home).

**Decisions made while building** (2026-12-10, each recorded for veto):
- **Flagged, not hidden.** The ticket allowed either; a base model stays in the chat pickers as `<name> (base)`, since one may be wanted on purpose and the CLI registers it for that reason, and it is never the one a picker chooses on its own. The training pickers are unchanged: a base model is what fine-tuning starts from.
- **The flag's words are "(base)"**, as `models list`'s table says it; the Backends row says `base` beside the name. Not drawn in the design app first -- one word on existing rows.

**Verified.**
- **The suite**, the shared scheme `Apogee` (Debug, `xcodebuild … test`): **1,350 of 1,350** by the result bundle's `totalTestCount` (4 new), no Swift warning of ours; ApogeeKit's own scheme with `-skip-testing:BusinessSessionTests/RealBinaryTests`: **419 of 419** (1 new). `PublicInterfaceTests` holds the refreshed baseline (2,727 symbols).

**Not verified.**
- **No live pass of the app** (never launched in this item): the flag is seen in its view-models' tests and the views' code, not on screen.
- **CI has not run.**

### 2026-12-10 — `models-info-several-sets-tolerated` (APG-33): a model's several-sets document is read without a set's facts made up

**Why.** The CLI's APG-33 ([its MILESTONES](../cli/MILESTONES.md#2026-12-10--models-info-shows-a-models-sets-apg-33-models-info-on-a-model-name-shows-its-sets)) makes `models info <model>` a read: one set prints that set's document, several print a summary record with `data: {"model", "sets": [<each set's document>]}`. The app reads `models info` (`ModelInfo`) only by a backend's name, a weights path or a set's handle -- never a bare model name -- so nothing it asks changes shape; the guidance asked that it tolerate the new one all the same.

- [x] **Checked, unchanged code**: `ModelInfo(document:)` reads `name`, `fields` and every `data` fact as optional, so the several-sets document decodes with its fields and no set's facts (`format`, `handle`, `bytes` nil, `lineage` empty, `memory` nil) -- nothing is read as a set. No public symbol added; the interface baseline unchanged.
- [x] **Test**: `ModelsTests` "models info on a whole model with several sets (the CLI's APG-33) is tolerated: its fields read, no set's facts made up", over the shape the CLI branch's built binary printed (two SafeTensors sets, each set's document trimmed).

**Decisions made while building** (2026-12-10, each recorded for veto):
- **No typed `sets` in ApogeeKit**: no screen asks a model name, so a reader would be unused public surface; the day one does, it reads `data.sets` as `ModelInfo`s.

**Verified.**
- **ApogeeKit's own scheme** (`xcodebuild -scheme ApogeeKit-Package … test -skip-testing:BusinessSessionTests/RealBinaryTests`): **420 of 420** by the result bundle's `totalTestCount` (1 new), passed.

**Not verified.**
- **The shared scheme `Apogee` was not run** (no project file changed; the kit's scheme holds the one changed test). **No live pass of the app.** **CI has not run.**

## Milestone B — The design's screens

**Goal.** The whole of the design (`lib/design/spec`: the 29-screen prototype, its layout and contract boards) built around the shipped session window (track 1's design-completion split, grown 2026-10-20 from that day's spike, the user's call): every place the sidebar names, its states, and the overlays, each drawn from the commands and events the CLI already offers -- and where a CLI growth was missing when the item was specced, on the contract board's stated fallback, upgraded once the growth shipped (track 52, the CLI's Milestone AO). Hermetic tests throughout: scripted reads and streams, no binary, no window.

### 2026-10-20 — `app-shell` (backlog item 1e): the window around every screen

**Why.** The shipped app was one session window; the design is an application around it -- a sidebar of places, a key for every destination, overlays, and a window law. Everything screen-shaped in the split gated on this frame, so it came first: the places, the route, the keys, the overlay and toast scaffolding, with an honest placeholder wherever a screen was not yet built.

- [x] **`PresentationShell`** (`source/presentation/shell/`, a new module): `ViewModels/` -- `Destination`, the design's seven places in its order (Sessions, Models, Suites, Tasks, Code graph, Video, Voice) with their titles, symbols and keys ⌘1–⌘7, and for an unbuilt one a `Placeholder` (what will live there, and the command that does it today); `Overlay` (the system monitor); `KeyMap` -- `KeyChord`s written as the Mac's menus write them (⌃⌥⇧⌘), the shell's `KeyBinding`s, and the design's whole keyboard list (`main.html`'s `set.keys`, twenty lines, verbatim) as `KeyMap.reference`; `ShellViewModel` (SwiftUI-free) -- the `route`, the `overlay`, the sidebar hidden or not, the measured width, the toast, `perform(ShellCommand)`, and `ShellLayout`, the window law as a value: below 900 points the sidebar is a 56-point column of icons and side panes close; hidden is hidden at any width. `Views/` -- `ShellView` (the sidebar beside the place shown, the overlay as a sheet, the toast at the bottom centre for five seconds), `Sidebar` (the session list's slot on top, the places row, Settings and the monitor below; icons only when narrow), `ShellCommands` (a Go menu with every place and ⇧⌘L, and the View menu's Hide Sidebar ⌃⌘S and System Monitor ⌥⌘M), `PlaceholderScreen`, `ScreenHeader` (a screen's 52-point header, for every screen to come), `SessionListPlaceholder`, `SettingsPlaceholder`.
- [x] **The shell knows places, not screens**: `ShellView` takes each place's screen and the sidebar's session list from the composition, so `PresentationApp` mounts a screen and the shell never links it. The shipped session window is the Sessions place's screen.
- [x] **The application** (`PresentationApp`): one `Window` scene (no New Window: a second window would mean a second live session, and it frees ⌘N for New session), floored at 960×640 (`.windowResizability(.contentMinSize)`), with the shell's commands, and a `Settings` scene -- ⌘, its own -- holding the settings placeholder. `AppViewModel` composes the shell over the app's preferences beside the session.
- [x] **Navigation is state**: the route and whether the sidebar is hidden are kept in the app's preferences (`Preferences.route`, `Preferences.sidebarHidden`, in its own defaults domain), so a relaunch opens where the window was left; a remembered place this build does not have opens Sessions. The window's frame is SwiftUI's own restoration.
- [x] **`styles` grown by promotion**: the design's sidebar, inspector, selection, strong-line and three model-kind tokens (`model.local`, `model.api`, `model.subscription`) from `tokens.json`, and the layout sizes the shell draws with (sidebar 256 and 56, header 52, a place 40×34, media content 820).

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The keys are the design's list.** The shell binds every place (⌘1–⌘7), Models library (⇧⌘L), the monitor (⌥⌘M) and the sidebar (⌃⌘S); ⌘, is the Settings scene's own; the keys a screen owns (⌘N, ⇧⌘N, ⇧⌘M, ⌥⌘I, ⇧⌘F) arrive with that screen, and ⌘. was already the session's Stop. System conflicts, resolved: ⌥⌘M is macOS's Minimize All (the Window menu's Option alternate of ⌘M) -- the design's key kept, the app's View menu item takes it; ⌃⌘S is the platform's own Hide Sidebar key; ⌘N would have been WindowGroup's New Window, which the single `Window` scene removes.
- **Compositions live under Video**, as the prototype draws them (its second tab, `mediaTab`), so the places are the design's seven, not eight.
- **Where the window's state lives**: the app's preferences (`UserDefaults`, its own domain), not a file under Application Support -- the design's decision 4 is that the app's state is the app's and `~/.apogee` stays the CLI's, which holds.
- **The window keeps the platform's title bar** (the design's window controls are "the platform's"), the sidebar's buttons below it.
- **The window law, both halves**: the floor holds the window at 960×640, and the collapse is keyed to the measured width, so it engages wherever the system lays the window out narrower than 900 (a split-screen tile, a small display) -- the threshold pinned in the view-model's matrix.
- **The places row fits its seven** in the 256-point sidebar rather than scrolling sideways.
- **Settings is a `Settings` scene**, the design's own native mapping (BuildLayout: "a Settings scene with its own sidebar").

**Verified.** `scripts/build.sh test`: every test case passes (117 in the gate's run), the layering check holding the new module and its edges (`PresentationApp` → `PresentationShell` → `PresentationStyles`, `DataPreferences`; the app embedding `PresentationShell`); the Release app builds, signs and verifies with nine frameworks, with no Swift warning. The new tests: the route matrix over every place with restoration across a fresh view-model, an unknown remembered route, each command, overlays, the window law's threshold (899.5, 900, hidden at any width), the toast's lifetime and newest-wins dismissal, the key map against the design's list (seven places on ⌘1–⌘7 in order, no chord twice, every shell key listed by the design), the placeholders' honesty, and the app's composition. **Drawn offscreen**: the shell rendered through `ImageRenderer` against the Debug frameworks -- the full layout at 1100×700 (light, Models' placeholder, a toast) and the narrow one at 860×640 (dark, icons only, Code graph's placeholder) -- matched the design's frame. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (two skipped, as always: the libass caption burn and pdftotext) and the app's suite passes.

**Not run: looking at the live window.** The dev host's screen was locked through the run, so the built app could be launched but not seen; the window by hand -- the places, the keys, the narrow collapse by resizing -- is the user's check (`lib/src/darwin/scripts/build.sh open`).

### 2026-10-20 — `session-library` (backlog item 1f): the saved sessions, one live at a time

**Why.** The Sessions place was one window on one new session; the design's is a library -- the saved conversations by date, opened, renamed and deleted -- with an inspector beside the open one. Every part of it was ready in the CLI (`chats list`, `chats title`, `chats delete`, `chat --resume`, `models status`); what the app had to bring was the design's two laws: one live chat child, and read back rather than mirror.

- [x] **`PresentationSessions`** (`source/presentation/sessions/`, a new module): `SessionLibraryViewModel` (SwiftUI-free) -- the list as `chats list` last read it, filtered by a part of a name and grouped as the design draws it (Today, Yesterday, Previous 7 days, Earlier; an undated row is Earlier), each row's time as the list shows it (the time today and yesterday, the weekday within the week, the date before that); the open session; `open(.chat(id))` and `newSession()`; `rename` and `delete` as the commands a person types, each read back and said in the toast; the questions it asks first (`Pending`: stop a running turn, delete); and the `Inspector` -- the session's row, the model it named, its backend and kind when the list says, the last turn's tokens (absent is "not reported", never zero), and the roles from `models status`. The views: `SessionList` in the sidebar's slot (search, collapsible date groups, a row's glyph, Rename… and Delete… on its menu, `RenameSheet`), `SessionsScreen` (the open session, the inspector pane at 360 points, the confirmations and the failure alert), `SessionCommands` (New Session ⌘N in place of New, Search Sessions ⇧⌘F, Show Inspector ⌥⌘I).
- [x] **One live chat child.** Opening another session ends the open one's child first -- a turn running in it is asked about ("Stop the turn and switch"), never cut silently -- so exactly one child lives at a time. Leaving the place pauses an idle session: its child ends and its model is freed, the conversation stays on screen with no ending card; mid-turn, the turn finishes first and the session pauses when it ends. Coming back resumes it with `--resume <id>` and reads the list again. The shell tells the library each change of place (`ShellViewModel.routeChanged`); at launch with another place in view no child starts until Sessions is shown.
- [x] **Read back, don't mirror**: the list is read on launch, on coming into view, after every turn's end and after every rename or delete; a failure is the CLI's last stderr line and its exit, word for word. **A new session's id**: the CLI names a chat when its first turn saves it, and the stream does not carry the id, so the library takes the one id that appeared in the list since the session opened -- two at once name none, rather than guess. The open session's id is kept (`Preferences.openChat`), so a relaunch resumes the session left open; one deleted or never saved opens a new one. The inspector's state is kept too (`Preferences.inspectorOpen`).
- [x] **The model glyph** (the design's G8): one neutral glyph per row until the list names the backend (the CLI's 52a, shipped the same day: `chats list` rows carry `backend` and `model`) -- then the backend's kind from `models list`'s `backend_type`: on this machine (`llamacpp`, `mlx`, `ollama-cli`), cloud API, billed (`anthropic`, `openai`, `google`), subscription (`claude-cli`, `codex-cli`, `gemini-cli`); the mock backend or a type this build does not know stays neutral. Read only when some row names a backend.
- [x] **The client core grew** for it: `ChatLaunch.resume` (`--resume <id>`, after the flags); `ChatStarting.openChat(binary:launch:)`, with `openChat(binary:)` the new chat it always was; `LocatedStarter`, so discovery runs once and each session after opens on what it found; `CommandRunning` in `BusinessReads` -- `read` and `command`, the second running `apogee <arguments>` exactly as typed, its `CommandOutcome` (`done`, `failed`, `timedOut`, `couldNotStart`) and a `failure` sentence for it and for a read; typed reads `ChatSummary` (a row without an id skipped, an unparsable stamp unknown), `Field` (a `label: value` record) and `ModelKind`.
- [x] **The session window grew**: `SessionViewModel` takes a launch, knows its `chatID` (the one it resumed, or the one the library identified), tells an `observer` every event, and can `pause()` -- the child ended, the conversation kept, `Transcript.Status.paused` -- and `resume()`, carrying on with `--resume`, or starting afresh when nothing of it was saved. A resumed conversation says its earlier turns exist ("resumed: 3 earlier turns of this conversation aren't shown here -- apogee keeps them, and the model still has them"). The ended card's button is **Start again** (it resumes a saved conversation). `SessionWindow` takes a header accessory -- the inspector's toggle.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The session opened at launch** is the one open when the app last ran (the design's startup "open the last session", read with its decision 4's "open sessions" as the app's own state), else a new one -- not whichever conversation the CLI touched last.
- **Switching mid-turn asks**, so "exactly one child" holds without cutting a turn silently; leaving the *place* mid-turn needs no question, since nothing else opens.
- **A new session is identified by the one id that appears**; two at once (a CLI session saving meanwhile) name none -- the session then resumes nothing if paused, and starts afresh.
- **`openai` counts as a billed API**: the type cannot tell a local OpenAI-compatible server from the vendor's, and saying "billed" of a free server is the safer error than the reverse.
- **List order and grouping** are the prototype's: newest first, the four date groups, each collapsible; a search opens every group.
- **⇧⌘F shows the sidebar** if it was hidden, since it focuses the sidebar's field.

**Found: a gap the board does not list.** No read hands a driver a saved conversation's turns: `chats info` has no `--output-format json` and prints no messages, so a resumed session shows only what is said from the resume on (and says so). A CLI growth -- `chats info <id> --output-format json` carrying the messages -- would let the window show them; it is not built here (the GUI builds no capability of its own) and is the user's to queue.

**Verified.** `scripts/build.sh test`: every test passes (142 cases), the layering check holding the new module (`PresentationSessions` → `PresentationShell`, `PresentationSession`, `BusinessSession`, `BusinessReads` and Data below; the app embedding it and `BusinessReads`), no Swift warning. New: the library's matrix over a scripted runner and scripted sessions -- launch resuming the last open session, launch out of view starting nothing, one child at a time (the open one's `stop` before the next opens), the mid-turn question and both answers, leaving idle (paused at once) and mid-turn (paused at the turn's end), coming back resuming with `--resume`, a new session identified and the ambiguous case naming none, rename and delete as argv with read-back and their failures in the CLI's words, the date groups and search, the glyph fallback and its upgrade, the inspector's fields, a missing binary, a failed read; the session's pause and resume; the resumed notice; the command runner over a shell script (argv as typed, a refusal's last line and exit); the typed reads with and without 52a's fields; `--resume` in the launch. **Against the real binary**: the library driven through the installed v0.1.9 in a throwaway `APOGEE_HOME` on the mock backend (never `~/.apogee`) -- the list read, a session started, its first turn sent and the new chat identified from the list, paused (its child gone), resumed with `--resume` and a second turn read back as 2 turns, renamed, deleted, and a new session in its place. **Drawn offscreen** through an AppKit window (`NSHostingView`, cached to a bitmap -- scroll views draw this way, where `ImageRenderer` leaves them blank): the Sessions place at 1360×760 with five rows across the four groups, the glyphs of three kinds and one neutral, the open session and the inspector, matched the design's layout. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 142 cases pass.

**Not run: the live window by hand** (the screen was locked through the run): clicking rows, the context menu, the confirmations and ⌘N/⇧⌘F/⌥⌘I in the real window are the user's check.

### 2026-10-20 — `session-states` (backlog item 1g): every state of a session, and the input's reach

**Why.** The session window rendered a conversation; the design gives it its whole vocabulary -- a new session's start, a private one, a failed turn you can send again, the excerpts an answer drew on, the chats a turn recalled, a file change shown before it is allowed -- and an input that reaches files, the model's settings and the session's own acts. The CLI's track 52 had shipped the same day (52a's `sources`, recall names and permission diffs; 52d's `detach`, `set`, `compact` and `--private`), so each affordance is built on the board's fallback *and* its upgrade, the build's own `capabilities.accepts` deciding which.

- [x] **The protocol grew** (`DataProtocol`, additively): `ProtocolEvent.Kind.sources` with `Source` (file, pages, lines or times, score, retriever, and `place` -- `pages 41–42`, `line 12`, `0:30–1:05`); `ProtocolEvent.recalled`, a `memory` event's named chats (`RecalledChat`), empty from a build before 52a; `SessionInfo.isPrivate`; `DriverLine.detach`, `.set(RunSettings)` and `.compact`, byte-exact, `set`'s settings in the order the CLI applies them (the model first); `RunSettings` with `changes(to:)` (what differs -- clearing is no change a session can make) and `merging`.
- [x] **The client core grew** (`BusinessSession`): `ChatLaunch.settings` (`-m`, `-s`, `--think`, `--effort` -- `auto` effort being the default, and temperature having no launch flag), `privately` (`--private`) and `noRecall` (`--no-recall`); `MachineSession.detach`, `set`, `compact` and the same on `ChatSession`; `Mentions` -- the `@` being typed at the draft's end (after a space or at the start; an address's `@` is none) and the session folder's entries that complete it, folders marked, hidden ones only when asked.
- [x] **The states**, from events (`PresentationSession`): **new** -- "What are we working on?", the model's tag, Attach a folder, Choose a model, Private session instead, and the keys' hint; **private** -- what is kept said exactly: on a build with `--private` "Nothing of this session is written: no transcript, no recall in later sessions.", on the fallback "Never recalled in later sessions, and deleted when you close it. This apogee writes it until then." (`PrivateMode`); **a failed turn** -- the CLI's words, and **Try again**, which sends the last turn as typed and leaves the draft alone; **recalled** -- "recalled 1 earlier chat and 2 decisions" with each chat a link that opens it (52a; a count alone before it); **sources** -- numbered chips, `[1] report.pdf · pages 41–42`, as the answer cites them; **a file change** on the permission card -- `+5 −1` and Show changes over the unified diff (52a's `detail` on `write_file`/`edit_file`; the path alone before it, the board's G1 fallback); streaming, questions and the ended session as 1c built them.
- [x] **The input's reach**: **attach** -- the paperclip (a file, folder, image, recording or video through the file chooser), a drop on the window, or `/attach`: the protocol's `attach` line, a chip above the input, the outcome in the CLI's notices; **detach** -- a chip's ✕ and `/detach`, only where the build takes `detach` (else the chip offers none, G2's fallback); **`@`** -- the session folder's paths offered as typed, ⏎ completing; **the context meter** in the header -- the last finished turn's `usage.input_tokens` against the model's window (`models info <model>`: a stored set's typed `data.window.tokens` from the CLI's 52e, else the leading count of its `window` field, "8192 tokens (the default)"), warning at 80% in the design's colour, "unknown" with no window and "not reported" with no usage, never guessed (`ContextMeter`); **settings mid-session** -- the sheet (⇧⌘M, `/model`, Choose a model): model (free, or a configured backend), thinking, effort, system prompt, and temperature where the build takes `set`; applied as the `set` line (the CLI says each "-- from the next turn"), or on an older build by restarting the child with the new flags and `--resume`, which the app says ("restarting with model claude, effort high -- this apogee changes settings by restarting the session; the conversation carries on, and a local model loads again"), the board's G5 fallback; **slash commands** -- the app's own acts, each onto a line or command that exists (`SlashCommand`: `/new`, `/private`, `/model`, `/attach`, `/detach`, `/compact`, `/rename`, `/delete`, `/inspector`, `/stop`), offered only where they can run now (`/compact` and `/detach` on a 52d build, `/stop` mid-turn, `/rename` and `/delete` for a saved session), ⏎ running the first.
- [x] **The library's side** (`PresentationSessions`): **New Private Session** (⇧⌘N, the sidebar's eye button, `/private`): `--private` when the last session announced 52d's lines -- nothing to delete, never listed -- else `--no-recall`, the chat identified as a new one is, kept out of the list, and deleted (`chats delete`) when it closes -- switched from, replaced, or the window closed; an "Open now" row in the sidebar while it is open. The models list is read at launch for the sheet's backends, and `models info` of the session's model when it names it, for the meter. The window's acts reach the library (`SessionAction`): rename (the sheet now in the Sessions place), delete, the inspector, opening a recalled chat. A list row's Rename… and Delete… bring the Sessions place into view, where they ask.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **Which build is which** is read from the session's own `capabilities.accepts` (`detach`, `set`, `compact` arrived together in 52d, as `--private` did), never from a version number; before any session has spoken, a private session takes the fallback, which is the honest one.
- **The private fallback is said as what it is** -- written until it closes -- not "never written".
- **The slash set** is the prototype's acts that map onto something that exists; `/help` and the rest of the CLI's terminal commands are not offered.
- **⇧⌘M opens the session settings** (the design's "switch model"), the model field first.
- **The window for the meter** comes from `models info` of the model the session names, as the board says -- 52e's typed window where the document carries one, else the count that leads its `window` line (presentation arithmetic over the CLI's words; anything else is unknown). An API model states none, so its meter says unknown -- the design's own "not reported" state.
- **Try again resends the last turn** rather than retrying the CLI's request: machine mode has no retry line, and a resent turn is what a person does.

**Verified.** `scripts/build.sh test`: 163 cases pass, no Swift warning. New: the growths read and written (sources with each place form and an excerpt with no file skipped, recall names and their absence, `private`, the three lines byte-exact, the settings' difference and merge); the launch's flags; `Mentions` over a temporary folder; the session's states over scripted sessions announcing an old and a 52d build -- attach and its chip, detach and compact only on 52d, settings by `set` and by restart with `--resume` and the said line, Try again, the meter's arithmetic and its unknowns, the slash list's availability and each act, the private words, `@` completion, the recalled and sources rows; the library's private sessions on both builds (`--private` with nothing deleted; `--no-recall`, unlisted, deleted on close) with the meter's window and the sheet's backends, the window read from both document shapes and its unknowns, and the window's acts. **Drawn offscreen**: the new session, the private one (dark), a busy session -- recalled chat, numbered sources, the answer with its tokens, a permission card's `+5 −1` diff, the slash list, two attachment chips, the meter at 83% in the warning colour -- and the settings sheet, each as the design draws it. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 163 cases pass.

**Not run: the live window by hand** (the screen was locked): the file chooser, dropping a file, ⏎ on a suggestion and the sheet in the real window are the user's check; and **against a 52d build**: the installed binary is v0.1.9, so the 52d paths ran against scripted sessions announcing 52d's `accepts`, while the fallbacks are what the installed binary exercises.

### 2026-10-20 — `models-library` (backlog item 1h): the models library and the roles

**Why.** Models was a placeholder; the design's place is the library of everything the CLI runs -- local weights by format, pipelines, voice models, cloud APIs and subscriptions -- with each model's details, the changes a person makes to them, and the roles that say which model does which job. All of it was ready in the CLI (`models list`, `models info`, `models status`, `models delete | rename | repair`, `config set-default*`); two measured caveats shaped the details (the GUI spike): `models info` takes a backend or one stored set, not a bare model name, and its document is display fields -- with the typed `data` (window, cache, bytes, lineage) only since the CLI's 52e, shipped the same day.

- [x] **`PresentationModels`** (`source/presentation/models/`, a new module): `ModelsViewModel` (SwiftUI-free) -- the tabs (All, On this Mac, Cloud & subscriptions, Downloads, Roles, the design's), the rows as `models list` last read them under the CLI's own groups (`ModelGroup`: SafeTensors, GGUF, MLX, Pipelines, Voices, Ollama, Other, then each provider, local first), a model's details as `models info <backend>` reads them, `delete` (asked first, then `models delete <name> --yes`, with `--and-backends` only when chosen -- the CLI's `--yes` never implies it), `rename` (`models rename <name without its level> <new>`), `repair` ("Check its files": its own words in the toast), the roles from `models status` moved through `config set-default` / `set-default-<role>`, each change read back. The views: `ModelsScreen` (the header's tabs, the confirmations, the rename sheet, the failure alert), `ModelTable` (name with kind and roles, format and quantization, on disk, status), `ModelDetails` (the 380-point pane: Use in a new session, More -- Assign a role…, Rename…, Check its files, Show in Finder, Delete… -- the note, the typed facts, the record, the lineage), `RolesView`.
- [x] **The details, honestly**: the record's fields in the CLI's words always; where the document carries 52e's typed `data` -- a stored set's -- **Facts from its files** too: format, on disk, the window (its tokens, `the default` or `context_size`, the trained window), the cache at that window, **memory** (weights plus cache, only when the files state both; else "not known: the files state no cache"), the handle, and the **lineage** step by step back (`quantized from …`, `pulled from …`, an inferred or vanished step said so). A backend's document has no `data`, so its record stands alone -- the board's fallback, which is also the CLI's answer.
- [x] **Typed reads** (`BusinessReads/Models.swift`): `ModelRow` (`models list`'s fields; `kind` from the backend's type; `renameName`, the name `models rename` takes -- `qwen3-8b-Q4KM` is `qwen3-8b`), `ModelInfo` (`fields`, and `Facts` -- `Window`, `Cache`, `Step` -- each `nil` where the format's reader states nothing; `memory`), `RoleAssignment` (the CLI's words, the backend it names, whether it is set or falls back, its verb).
- [x] **Wired in**: the Models place mounts the screen (the shell's placeholder for it gone); Use in a new session opens Sessions on a new session with `-m <backend>` (`SessionLibraryViewModel.newSession(on:)`); the library's binary (`binaryURL`) is the place's, read on launch and again whenever Models comes into view. The Downloads tab is an honest placeholder until the downloads item; `PlaceholderView` is public in the shell for it.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **Grouping is the CLI's own** (`section` and `group` on every row since 36), local groups in its order then the providers, rather than "configured, then stored-unconfigured": `models list` lists what the config runs, and the CLI's grouping is the one the terminal shows.
- **Details are read by the row's backend name**, which `models info` takes for every row it lists; a set's handle appears in its typed facts.
- **Delete offers both answers** -- the files alone, or the files and the backends that use them -- as two buttons, since the confirmation is the person's only chance to choose `--and-backends`.
- **Rename and Delete are offered for local rows only**; a cloud backend is renamed or removed in Settings' backends (its config), not here.
- **"Check its files" is `models repair`** (it re-verifies against the record and fixes only a damaged SafeTensors set in place); the whole-install `check` is Settings' (1p).
- **No "unset" for a role**: no verb clears one; the picker sets, and an unset role says how it falls back in the CLI's words.

**Verified.** `scripts/build.sh test`: 170 cases pass, no Swift warning, the layering check holding `PresentationModels`. New: the library over a scripted `models list` with every kind (GGUF, MLX with its window prose, a pipeline with components and bytes, an API, a subscription) -- groups, tabs, counts, no kind guessed for a pipeline; details before 52e (the record alone, a path for Show in Finder) and with it (the typed facts, memory, the window's words, the lineage, an inferred step); memory unknown when no cache is stated; delete asked, then `--yes`, `--and-backends` only when chosen, read back and said; rename by the name without its level, repair's own words, a refusal in the CLI's words; the roles' words, backends and fallbacks, each verb (`set-default` for chat), nothing run when already set; read on coming into view, a vanished selection closing, the missing-binary and failed-read states. **Drawn offscreen**: the library at 1200×720 -- GGUF, Pipelines, Voices, Anthropic and Claude Code groups, the kinds and roles, a pipeline's and a voice model's bytes -- with a GGUF set's details (the typed facts with memory 9.86 GB at its window, the record in the CLI's words, a three-step lineage with a vanished and an inferred step), and the roles in dark, each as the design draws them. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 170 cases pass.

**Not run by hand**: deleting, renaming and checking a real stored model -- the user's store, never touched by the run -- and the live window (the screen was locked).

### 2026-10-20 — `downloads-jobs` (backlog item 1i): the one supervisor of every long run, and downloads over it

**Why.** The design's long runs -- a download, a clip, a composition, a speech -- each take minutes, each can be stopped, and each reports progress; held per screen, they would be four copies of process code in Presentation. This item built the one supervisor they share, and the first screen on it: Models › Downloads. Progress was stderr text until the CLI's 52b (`--output-format stream-json` on `models pull`, `video generate`, `video compose`, `voice say`), shipped the same day -- so both: the stream where the build announces it, the board's G9 fallback where not.

- [x] **`BusinessJobs`** (`source/business/jobs/`, a new module): `SupervisedJob` (an actor) spawns `apogee <arguments>` in a working folder with its input closed, yields `JobUpdate`s -- each stdout line as a 52b `JobEvent` when the run streams, else as a line the verb printed for people (`said`) -- samples stderr's last line every 250 ms as the busy line (`busy`: shown, never decided on), and ends with `JobEnd` (the exit, the stderr tail, whether it was stopped). **Stop is Ctrl-C's**: an interrupt (SIGINT), terminated after a grace if the child will not go, killed two seconds later. `JobEvent` reads the stream tolerantly -- `job`, `stage`, `bytes` (a total only when known), `ready`, `step`, `frames`, `assembling`, `segment`, `scene`, `notice`, `document`, `error`, and anything else kept whole (`other(type:fields:)`: a task's lifecycle, a turn's events). `JobProgress` folds the updates into what a screen shows -- the stages by index, the bytes and their fraction, the notices, the busy line, the documents, a media run's step, segment, scene and device, and the status (`running`, `stopped` with the started stage marked stopped, `failed` in the stream's own words or stderr's last line, `done`) -- and `resumeCommand`, the command a notice names for carrying on ("the one command that resumes it", in the CLI's words). `JobStarting`/`JobRunning` are what a screen is written against; `JobStarter` is the app's.
- [x] **Infrastructure**: `RunningChild.interrupt()` -- SIGINT, as Ctrl-C at a terminal.
- [x] **Downloads** (`PresentationModels`: `DownloadsViewModel`, `DownloadsView`): the form -- a reference (`owner/repo`, `owner/repo:file.gguf`, `name:tag`), and "Full weights, then convert and register them" with the levels to register (`--safetensors --register-with Q4_K_M,…` in the CLI's order; `--register` alone with none) -- its command shown as typed; each download a card: its stages (started, done, failed, stopped), the bytes as a bar where the total is known and an indeterminate one where it is not, the file moving and its index, the step in a few words (the stream's stage; without it the busy line's words for the step -- downloading, converting, quantizing, registering, checking -- and "working" for anything else, the doc's degrade), Stop, **Run …** for the command the CLI named to carry a stopped or failed chain on (its whole command on the button's help), **Run again** otherwise, Dismiss, and the log (the notices and the stderr tail). A finished pull reads the library back. Only the four streaming verbs get `--output-format stream-json`; a resume command (`models convert`, `models quantize`) runs as typed.
- [x] **Which build streams** is the last session's announcement: `capabilities.events` containing `job` (the session library's `streamsJobs`); until a session has spoken, the fallback.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The fallback recognizes the busy line's step words only** (the doc's default), case-blind, and says "working" otherwise; nothing decides on them.
- **Resume runs the command the CLI names** in its notice, exactly: it is the command a person would copy from the terminal, and the app shows it before it runs. Where none is named, "Run again" runs the same pull, whose finished steps the CLI skips.
- **No `--yes`** on a pull: the unrunnable-architecture warning stops it as the CLI decides, and its words say so; the person can type the flag.
- **The busy line is sampled from the stderr tail** (every 250 ms) rather than streaming stderr: the tail is already kept, and the line is display-only. *(Revised 2026-11-26 by [M22](#2026-11-26--jobs-notes-reach-the-person-maintenance-item-m22-a-jobs-notes-reach-the-person): the busy line is still the tail's 250 ms sample, display-only, but the job now also reads its stderr as lines for the notes of a run that succeeded, which a tail can lose from its head.)*

**Verified.** `scripts/build.sh test`: every case passes (190 in the gate's run), no Swift warning, the layering check holding `BusinessJobs` (Business over Infrastructure and Data; `PresentationModels` and `PresentationApp` reaching it, the app embedding it). New: the stream's events typed and the unknown kept; a streamed pull's fold (stages, bytes and fraction, a new stage's bytes reset, documents, done); stopped and failed (the stage marked, the stream's words kept over stderr's, the resume command read from a notice, stderr's last line when the stream said nothing); a real child through `JobStarter` -- prose lines and a busy line without the stream, Stop as an interrupt a script traps (exit 130 after its `error` line), a binary that will not start; an interrupt's signal on a real `sleep`; the downloads view-model -- the form's argv, a streamed pull with its library read-back, the fallback's step words and degrade, Stop then Run again then a named resume run as typed (no stream flag on `models quantize`), nothing without a binary. **Drawn offscreen**: the Downloads tab with the form (levels and the command), a running pull at 3.2 GB of 9.8 GB on its second file, and a stopped one with Run models convert…, as the design draws them. Bare `lib/scripts/cicd.sh --test`: its first run failed one of this item's own new tests -- the Stop test interrupted its fake run after a fixed 300 ms, before the script had set its trap under the suite's load (the end came as SIGINT, not the script's exit 130); the test now stops the run once its first line is out, three runs of the suite were green, and the gate's second run passed: the CLI's 3593 tests (the two usual skips) and the app's 182 cases.

**Not run: a real download** -- the run pulls no model (the standing rule); a pull through the app against the installed binary is the user's run.

### 2026-10-20 — `tasks-screens` (backlog item 1j): tasks, from the ledger's own events

**Why.** Tasks was a placeholder; the CLI's whole task surface was ready -- `task run … --output-format stream-json` streams the ledger's transitions one for one, `task list` and `task status` read the rest, and `halt`, `cancel`, `resume` are the controls. The design binds one law on it: tasks never ask, so whatever a tool would ask for is granted up front, and the sheet says so.

- [x] **`PresentationTasks`** (`source/presentation/tasks/`, a new module): `TasksViewModel` (SwiftUI-free) -- the ledger's tasks (`task list`, read on launch and on coming into view, never polled), a task's view (`task status <id>`), the runs the app started followed live through the jobs core (`task run …` and `task resume <id> --output-format stream-json`, in the folder the sheet chose), `halt` (`task halt <id>`: stop after this round) and `cancel` (`task cancel <id>`: stop now), each read back, and time so far on the app's own clock over the ledger's stamps. `TaskRunState` folds a live run's stream: the history `task_started` carries first, then each event's `transition` -- the ledger's sequence one for one -- the plan, each round (`kind`, `outcome`, checks passed, what it denied, its tokens), the checks, the grants a round let through, the answer streaming in the turn now, notices and a turn's error, and `task_finished`'s status and reason. `NewTaskForm` assembles the run exactly as typed: the goal, `--require` per line, `--require-file` per line, `--rounds` clamped to 1–32, `--tools` with `--allow write_file --allow edit_file` and `--allow run_command` only when granted, `-m`, and `--output-format stream-json`. The views: `TasksScreen` (the 300-point list -- a live run listed before the ledger's next read catches it -- and the detail: status, Stop after this round, Stop now, Resume, the plan, the checks, the rounds, the grants, the activity), `NewTaskSheet` (the goal, the checks, the budget, the grants, the model, the folder, "Tasks never ask. A tool that would ask is denied unless it is allowed here, and every use is recorded.", and a warning when no check is given), New task… ⇧⌘T.
- [x] **Typed reads** (`BusinessReads/Tasks.swift`): `TaskSummary` and `TaskView` -- the view `task status` prints and `task_started`/`task_finished` carry: goal, status, reason, plan, rounds used and budget, `Check`s, `Round`s, the conversation, the folder, the grants, the stamps, the process.
- [x] **The jobs core carries it**: a task's stream reaches the screen as `JobEvent.other(type:fields:)` kept whole, so the core needed no task-specific code.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **Grants default off**: the sheet's tools are on (reading needs no grant), writing and commands off until allowed -- the conservative side of the design's "grants up front".
- **The sheet does not offer `--on-question answer:…`**: a declared answer is kept in the ledger and shown by `task status`, and a sheet field for it invites a credential; a question ends the task, as the CLI's default says.
- **Recipes are not in the sheet** (the doc's scope note).
- **The live run's view leads** while it runs; the read takes over once it ends, read back with the list.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `PresentationTasks`. New: the sheet's argv (bare, everything, rounds clamped, no `--tools` without grants); **a recorded real run** -- the installed v0.1.9 on the mock backend, `task run "say hello" --require mock --rounds 2 --output-format stream-json`, its 30 lines kept as a fixture (`tests/presentation/tasks/Fixtures/`, paths made neutral) -- folded to its ledger (history first, `plan_recorded`, three rounds plan/execute/correct, one check passing, `exhausted` with the CLI's reason); a run started from the sheet in its folder, followed live, listed before the read, read back at its end; halt, cancel and resume as their verbs; a task from elsewhere read on focus from the recorded `task status`. **Drawn offscreen**: the Tasks place with two ledger tasks and the live run's plan, check, rounds and controls. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 187 cases pass.

**Not run by hand**: a real task run through the app's window -- the user's run (a task writes files where it is told to).

### 2026-10-20 — `monitor-suites` (backlog item 1k): the system monitor and the suites, honestly

**Why.** Two system-shaped surfaces were placeholders: the monitor overlay (⌥⌘M) and the Suites place. The monitor's read was ready (`system --output-format json`); the suites' members were readable (`config get`, `models status` -- verified by the spike); but "will it fit?" has no read in the CLI (the board's G10, marked Later), so the app works it out from what `models info` and `system` state, unknown wherever they state nothing.

- [x] **`PresentationMonitor`** (`source/presentation/monitor/`, a new module): `MonitorViewModel` (SwiftUI-free) reads `system` every two seconds **while open and only then** (`opened()` starts the poll, `closed()` cancels it; the view's appearance drives both), and each of the app's own children's resident memory -- the open session's child, each running download and task -- by process id from the system (`ProcessMemory.resident`, `proc_pidinfo`), never by parsing `ps`. `MonitorView`: CPU with its utilization, memory used of total, the GPU and what models may use, the store's volume and what the store holds, and the children by name. The shell now takes an overlay's content from the composition (`ShellView`'s `overlay:`), as it takes screens; the monitor's placeholder is gone.
- [x] **`PresentationSuites`** (`source/presentation/suites/`, a new module): `SuitesViewModel` -- the suites (`config get suites`, then `config get suites.<name>` per suite: `role: backend`, a pinned `(window N)`), the default (`models status`'s `suite` field), each member's memory -- **none** for a cloud API or subscription (by its backend type), **known** from 52e's typed `bytes` and `cache` where a document carries them, else the record's `size` and `cache` lines in MiB, else **unknown** -- and the verdict against `system`'s model budget: fits, does not fit, unknown (naming the members with no size), or no budget stated; a backend serving two roles is held once. "Use for new sessions" is `config set-default-suite <name>` (and `off`), read back. `SuitesScreen`: the 280-point list with each suite's verdict, the members table (role, model, weights, cache, window), and the line saying the verdict is worked out here and `chat --suite` reaches its own.
- [x] **The cores grew**: `ProcessMemory` in `InfrastructureProcess`; `processIdentifier` on `MachineSession`/`ChatSession`, `SupervisedJob`/`JobRunning`, and the session, download and task view-models' `children`; `SystemReading` and `Suite` in `BusinessReads`.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **No sidebar system strip**: the design's strip shows the same read, and polling it while the sidebar is open would break the monitor's own row ("every 2 s while the monitor is open"); the sidebar keeps the monitor's button.
- **The GPU's utilization is not shown**: `system` reports none (the budget only), and none is guessed.
- **The record's sizes are read in MiB only** (`size: 4800 MiB`, `cache: 4608 MiB at f16`): any other unit, or no line, is unknown -- presentation arithmetic over the CLI's words, retired if G10's read lands.
- **Suite editing stays the CLI's** (`config add-suite`, `set-suite`): the doc's scope is the existing verbs; the place names the command.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding both modules. New: the monitor's poll lifecycle (nothing read while closed, several reads on a 40 ms interval while open, none after closing), the children's memory through an injected reader, a size said as a number ("0 bytes", never "Zero KB"), the missing-binary state; `ProcessMemory` on this test's own process and a gone pid; the suites read through `config get` and `models status`, the fit -- does not fit over the budget, a cloud member holding nothing, an MLX member unknown, a backend in two roles held once and fitting -- 52e's typed facts taken first, MiB the only unit read, `set-default-suite` and `off` read back, no suites and no binary said. **Drawn offscreen**: the monitor in dark over the machine's real `system` document (the M3 Max's CPU, memory, GPU budget and disk) with two children's memory, and the Suites place -- a suite that fits (15.74 GB of 107.52 GB, the members' weights, cache and a pinned window) and one whose MLX member states no size, said unknown. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 196 cases pass.

**Not run by hand**: the monitor over a real machine in the live window (the screen was locked); a suite's verdict against the user's real store.

### 2026-10-20 — `graph-screen` (backlog item 1l): the code graph, from its documents

**Why.** The Code graph place was a placeholder while every read it needed was ready (`graph stats | query | explain`, each with its JSON document) and the layout was the design's own app-side row. Documents in, views out: the screen draws what the reads say, laid out by arithmetic in its view-model, never by embedding the CLI's HTML export.

- [x] **`PresentationGraph`** (`source/presentation/graph/`, a new module): `GraphViewModel` -- the graphs (the binary's own completion of a graph's name, `__complete graph stats ""`: no read lists them), the chosen graph's counts (`graph stats`), a search (`graph query <question> --graph <g>`: the entities named and the neighbourhood around them), a node explained (`graph explain <name> --graph <g>`: degree, where it is written, its neighbours by relation), a walk to a neighbour (explained; asked about first when the picture does not hold it), **Rebuild** (`graph update <g>` for a sourced graph, `graph build <g>` otherwise) and **New graph…** (`graph build <name> --source <folder>`: no model, no key, no network) as supervised jobs, read again after. `GraphLayout`: a seeded Fruchterman–Reingold layout over the query's nodes and edges -- 300 passes, start positions from SplitMix64, scaled into the unit square inside an inset -- the same graph giving the same picture whatever order its nodes came in. The views: `GraphScreen` (the graph picker and counts, Rebuild, the search), `GraphCanvas` (edges on a `Canvas`, each node a button at its place, the question's own nodes outlined, the selection's edges in the accent), `ExplainCard` (the 300-point pane: the node, its description, its degree, where it is stated, its relations -- "called by", "calls", "defines", "defined in" -- each neighbour a step to walk, a capped relation saying "n of total"), `NewGraphSheet`.
- [x] **Typed reads** (`BusinessReads/Graph.swift`): `GraphNode` (name, type, description, file and line, the query's hop, `short`), `GraphEdge`, `GraphQuery` (edges kept only between nodes the document listed: the caps honoured, never an unbounded walk), `GraphExplain` (with each `Relation`'s heading), `GraphStats`.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The graph list is the binary's completion** (`__complete`, the shells' protocol, answered from live state per the CLI's ADR 0007): `config get graphs` refuses the key, and no read lists the named graphs -- a gap the board does not carry, for the user to queue (a `graph list --output-format json`).
- **The layout is seeded Fruchterman–Reingold** (the doc's default), deterministic under test, over the query's capped node set.
- **A search is the way in**: the place opens on the graph's counts and a search, rather than drawing a whole graph the documents never bound.
- **Communities and the prose graph** stay out (the doc's scope note).

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `PresentationGraph`. New, over **the real binary's documents** -- a four-file Python tree built into a named graph in a throwaway `APOGEE_HOME` (`graph build demo --source …`: 16 nodes, 21 edges, no model), its `stats`, `query`, `explain`, `neighbors` and `show` documents kept as fixtures (`tests/presentation/graph/Fixtures/`, paths made neutral): the graphs from the completion (a description after a tab dropped), the counts, a search's eight entities with the edges between them laid out, `Runner` explained (4 in, 1 out; called by, defined in, defines; stated at `ingest/runner.py:4`), a walk inside the picture (no new query) and outside it (asked about, then explained), Rebuild as `graph update` read back, a new graph as `graph build --source`, no graph said; the layout -- deterministic whatever the node order, a different seed a different picture, inside its inset, no two nodes on top of each other. **Drawn offscreen** over the same fixtures: the graph picker and counts (16 nodes, 21 edges, 4 files), the query's eight nodes laid out with the question's own outlined and `Runner`'s edges in the accent, and its explain card -- called by `main`, defined in `runner.py`, defines `__init__`, `_fetch`, `run_batch` -- as the design draws them. Bare `lib/scripts/cicd.sh --test`: the CLI's 3593 tests pass (the two usual skips) and the app's 202 cases pass.

**Not run by hand**: a graph of a real repository in the live window.

### 2026-10-20 — `video-clips` (backlog item 1m): the clips library and the generate flow

**Why.** Video was a placeholder; the CLI generates and iterates clips (`video generate` with `--from`, `--extend`, `--draft`, `--final`, `--lora`, `--no-lora`, 49c–49e) and writes each clip's record beside it. The design makes the library the records themselves -- `~/Movies/Apogee` and the folders the person adds, nothing written over -- the runs supervised, and the runtime's install the app's question, never its assumption.

- [x] **`BusinessMedia`** (`source/business/media/`, a new module): `ClipRecord` (the `video.generation` document: status, output, sidecar, model, prompt, seed image and mode, seed and its source, the settings, codec, the run's seconds, the parent's move and clip, the preset, the LoRAs, the error) and `SpeechRecord` (the `voice.speech` document, its sentences laid onto the file's own clock: each segment's offset plus the sentence's; `sentence(at:)`); `MediaLibrary` -- `scan`, a shallow walk of the folders for `*.json` records of an object, newest first, each whose output is still there, a record whose file is gone or that is not JSON skipped and said; `freePath` (a taken name gets a number, its record's name counted too: nothing is written over); `stem` (a file name from a prompt's first words); `chain` (a clip's parents, back to the first); `installCommand` (the `train setup --with …` a refusal names). `ClipForm` assembles `video generate` exactly as typed: a new clip (a prompt or a seed image), `--from` a record (the seed held) or `--extend` a clip, `-o`, `--image`, `-m`, `--seed`, `--duration`, `--resolution`, `--steps` (none under a preset), `--fps`, `--draft`/`--final`, each `--lora`, or `--no-lora`.
- [x] **`PresentationVideo`** (`source/presentation/video/`, a new module): `VideoViewModel` -- the library (read on coming into view and after every run), the folders (`~/Movies/Apogee` and those added, kept in `Preferences.videoFolders`), a clip's page, the generate sheet (its command and its free output shown before it runs), the run supervised through the jobs core (`--output-format stream-json` on a 52b build: the step of steps; else the narration's last line, shown), Stop as Ctrl-C ("nothing was written"), and **the install consent**: a run refused because the video runtime is not installed names `apogee train setup --with video`; the app asks -- the CLI's own words, what installing does, the command -- and only on Install runs it, then the refused run again; Not now installs nothing. The views: `VideoScreen` (Clips | Compositions, the design's tabs; compositions are the next item's), `ClipsView` (the 264-point list, the run row, records skipped and why, Add a folder…), `ClipPage` (the player, the prompt, Run again…, Continue it…, Make the final for a draft, Show in Finder, the record's facts, "made from"), `ClipSheet`, `ConsentSheet`.
- [x] **Preferences** keep the media folders added (`videoFolders`, `voiceFolders`: paths one a line).
- [x] **`styles`' `MediaPlayer`**: a clip plays through `AVPlayerView` itself. Drawing the clip page offscreen found that SwiftUI's `VideoPlayer` links only its SwiftUI shim (`_AVKit_SwiftUI`), never AVKit -- whose `AVPlayerView` the shim subclasses -- so the class was missing at run time and the page crashed its process ("failed to demangle superclass of VideoPlayerView"); in the app, the first clip page would have crashed. Naming the view links AVKit into `styles`, every media module plays through it, and a styles test holds `AVPlayerView` loadable.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The records scan is a shallow walk for `*.json` sidecars, on focus and after runs** (the doc's default): no file-system watching yet.
- **The library's folder for new clips is `~/Movies/Apogee`**, created when the first clip is made; added folders are read, never written.
- **The consent is asked when a run is refused for its runtime**, from the refusal's own words naming the command -- the app does not probe the runtime ahead of time.
- **A clip's player is the system's** (`VideoPlayer`), under the design's controls only as far as the system's go.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `BusinessMedia` and `PresentationVideo`. New: the scan over fixture folders (newest first, a chain linked, a gone clip and a broken record skipped and said, a speech record not counted as a clip); free names (numbered past a taken file and a taken record); every documented flag combination argv-exact (new, everything, a preset dropping `--steps`, `--no-lora`, `--from` with `--final`, `--extend` with a new prompt); a speech's sentence clock; a clip generated into a free name, supervised, read back and selected; a 52b run's step and Stop; the consent -- refused, asked, nothing installed before yes, installed, the refused run again; run again and continue from a record; folders added and remembered. **Drawn offscreen**: the Video place over three fixture clips (a draft, its final made from it, another), the final's page with the player, its facts and "made from", and the Run again sheet with its `--from … --final` command and free output -- after the player fix, with no AVKit linked by the drawing harness, which is the proof the app loads it. Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips: the libass caption burn, pdftotext) and the app's 213 cases. Two earlier runs failed on the CLI side alone and were not this item's: a PTY timing case under load (green three times alone), then sixteen e2e lifecycle cases whose temporary homes a concurrent run of the suite in the same build tree removed mid-test.

**Not run: a real clip.** No model is pulled or run by the run (the standing rule); generating through the app against the installed binary and its pipeline is the user's run.

### 2026-10-20 — `compose-screens` (backlog item 1n): a brief to a video, edited by instruction

**Why.** Compositions were a placeholder under Video. The composer and its whole edit vocabulary are the CLI's (`video compose` with `--from`, `--edit`, `--redo-scene`, `--voice`, `-m`, `--music`, `--no-captions`, 50c/50d); the project document beside the output, saved after every step, is the progress; and two fallbacks stood until the CLI's 52c (shipped the same day): a new brief planned and rendered in one run with Stop (G12), and an edit's diff by comparing the documents (G13).

- [x] **`PresentationCompose`** (`source/presentation/compose/`, a new module): `ComposeViewModel` -- the compositions (the `video.project` records in the video library's folders, listed even before their video exists), a composition's page, **the project document as the progress** (while a composition renders, the document beside it re-read every second -- its scenes spoken and rendered as the composer saved them, never an accounting of the app's), Stop (every finished scene stands), **Resume** and **Render it** (the composition's last command again, which renders only what the project lacks; for one the app did not start, its brief and output), the new sheet (brief, your stills and clips, music, captions, voice, pipeline; **Plan first** where the build plans alone -- 52c's `--dry-run` on a brief -- else one run with Stop, said), and **edit by instruction** (the instruction and the scenes to render again on fresh seeds; **Preview the changes** runs the edit's `--dry-run --output-format json` and draws its diff; **Render** runs the same command without it -- and so plans the edit again, since that dry run writes nothing, which 6j's entry in [Milestone G](#milestone-g--the-second-sweeps-gui-findings) has the sheet say). `ComposeView`: the 264-point list (status, scenes made, EDIT n), the page (the video, the brief, the run's scene and step, Stop, Resume, Edit by instruction…, Show in Finder, the diff, the scene cards, the captions said honestly -- burned in, or kept beside it when this ffmpeg can't), `ComposeSheet`.
- [x] **`BusinessMedia` grew**: `ProjectRecord` (status, brief, title, output, the scenes -- narration, visual, seconds, asset, seed, the voice and clip files, and since 52c `from`, `changes`, `moved` -- captions, parent, edits, `removed`, error), `ProjectRecord.beside(_:)`, `MediaLibrary.projects`, `MediaLibrary.diff` (**52c's own comparison** where the edited project carries it -- kept, changed with what, new, removed, moved -- else **the documents compared scene by scene in order, said as a comparison**: before 52c the scenes do not name their source), and `ComposeForm` (`video compose` exactly as typed: a new brief with its options, or `--from`, `--edit`, each `--redo-scene` in order; `--dry-run` when asked).

**Decisions made while building** (2026-10-20, each recorded for veto):
- **52c's presence is read from the session's schema date** (2026-10-20 or later: the whole of track 52), the same release that brought 52b's stream.
- **An edit is always previewable**: `--dry-run` with `--from` predates 52c, so every build previews; only the diff's source differs.
- **The project document is polled once a second while a run is live**, and only then -- no file-system watching (the media scan's own default).
- **A scene card's fields** are the prototype's that the document carries: narration, what it shows (or its asset), spoken, rendered, seed.
- **`PresentationCompose` and `PresentationTasks` link `InfrastructureProcess` and import it**, as `PresentationMonitor` does: both read `BoundedTail.lastLine` off a job's end, which only the transitive autolink resolved, so nothing ordered the link after that framework's -- a person's build of the app failed to link `PresentationCompose` on `lastLine` (a clean build passed), and a declared link closes the race. A stricter guard was tried and left: Swift's `MemberImportVisibility` flags the same gap at compile time, at the cost of an explicit import in some dozen files.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `PresentationCompose`. New: the project document read (made scenes, captions not burned); 52c's diff from the document (kept, changed with what, new, removed) and the compared fallback (said as compared); every command argv-exact (new with every option and `--dry-run`, an edit with its redo scenes in order, nothing without an instruction or a scene); a stopped composition listed before its video exists; a composition composed with its scenes read as the document moved, stopped with its finished scenes standing; plan first as one run before 52c and as a dry run then the same command after; an edit previewed from its dry run's JSON with its diff, then rendered. **Drawn offscreen**: the Compositions tab over three fixture projects -- a finished one, its edit (EDIT 1, its page with the player and 52c's changes: kept, changed with what, new, removed) and a stopped one (Resume, "2 of 4 scenes made -- the finished scenes stand", the scene cards spoken and rendered or not) -- and both sheets with their commands: the new brief with its voice, and the edit with its instruction, a scene to render again and a free output name beside the taken one. Drawing the stopped page first with a made-up `stopped` status hid Resume; the composer writes `cancelled` (the CLI's `compose.cpp`), which the page reads and words as stopped. Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 221 cases.

**Not run: a real composition** -- no model is run (the standing rule); the user's run.

### 2026-10-20 — `voice-screen` (backlog item 1o): speeches, the say flow, the timings

**Why.** Voice was a placeholder while every part was ready: `voice say … --output-format json` returns the `voice.speech` document with per-sentence timings (50a), the voices come from the voice model's own `models info`, the library is the records in `~/Music/Apogee` and the folders the person adds, and the install is the app's question.

- [x] **`PresentationVoice`** (`source/presentation/voice/`, a new module): `VoiceViewModel` -- the speeches (`MediaLibrary.speeches` over `~/Music/Apogee` and `Preferences.voiceFolders`, read on coming into view and after each run), **the voices as the model lists them** (the store's voice row in `models list`, then its `models info` `voices` field, one language a line -- never a list of the app's), the say sheet (the text, a voice from the model's own by language, the speed; `voice say <text> -o <free name> [--voice …] [--speed …]`, shown before it runs), the run supervised (52b's segment of segments where the build streams it), the install consent (`train setup --with voice`, asked from the refusal's own words, then the refused run again), and **playback by the record's timings**: `position` is the player's clock, `currentSentence` the sentence the document's offsets and lengths say is being spoken, `start(of:)` where a click seeks. `VoiceScreen`: the list, the speech page (Play/Pause on space, the time, the sentences lit as they are spoken and each a seek, Show in Finder), `SaySheet`, the consent sheet.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **Player affordances** are the prototype's that the record supports: play and pause, a sentence clicked to seek; no waveform scrubbing (the document carries no samples).
- **The clock is the system player's** (`AVAudioPlayer.currentTime`, read every 50 ms); the highlight is the document's arithmetic over it, never a re-measure.
- **With no voice model in the store**, the sheet says so and names the pull that brings one.
- **A speech's length** is the record's `seconds` (which `voice say` always writes), else where its last sentence ends -- never a zero and a dangling separator for an older or partial record (found drawing a record without it).
- **Every place is built**: the app's place `switch` lost its placeholder arm (now dead, and a compiler warning); `Destination.placeholder` stays, nil for every place, as the shell's way to stand in a place to come.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `PresentationVoice`. New: the voices from the model's `models info` grouped by language; say as the real command into a free name, read back and selected; the timing cursor on a scripted clock (the first sentence, the second after its offset, nothing past the end) and seeking to a sentence's start; the consent and the refused run again. **Drawn offscreen**: the Voice place over two fixture speeches (voice and length in the list), a speech's page with the clock at 2.4 s lighting the second sentence by the document's timings, the voice and model line, and the say sheet -- the voice picker from the model's `models info`, the speed, the free name beside a taken one, and the command as typed. Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 225 cases (the result bundle's count).

**The app's case counts corrected.** The counts this group's entries recorded (1f to 1n) were read off the test log, which repeats some cases' lines -- each was 6 to 8 high; they now read the result bundle's totals, which equal the suite's `@Test` declarations at each commit.

**Not run: real synthesis** -- no model is run (the standing rule); the user's run.

### 2026-10-20 — `settings-panes` (backlog item 1p): Settings, five panes, and the theme switch

**Why.** Settings was a placeholder scene. The design's window has its panes over verbs the CLI already has -- backends and providers, keys, health with remedies, the gate's levels, the media default -- and an Appearance setting whose three themes supersede 1a's system-following default (the design's call). Two fallbacks stood until the CLI's 52e (shipped the same day): plain config keys read but not set (G15), and no way to forget recall (G16).

- [x] **`PresentationSettings`** (`source/presentation/settings/`, a new module): `SettingsViewModel` -- **General**: the command-line tool's path and version, "Use another apogee…" (the discovery override, from the next launch) and the design's keyboard list; **Appearance**: `ThemeSettings` -- Follow the system, Graphite Light, Graphite Dark, High contrast, and the text size (Small, Medium, Large, Extra large: `tokens.json`'s factors) -- kept in the app's preferences; **Backends & keys**: the configured backends (`models list`), the keys stored (`auth list`: names only), **Add key…** -- the key typed into a secure field, sent as `auth add <provider> --stdin` on the child's standard input, never an argument, and dropped: no property, preference or log keeps it -- and Remove (`auth clear`), the providers on this machine (`providers scan`), health (`check --output-format json`, its document kept even when a row fails) with each failing row's remedy, and **check --fix** and **bootstrap** as supervised jobs; **Video & voice**: the default pipeline (`config set-default-video`, or `off`) and where media goes; **Permissions**: each tool's gate level (`config get permissions`, moved by `config set-permission`), the websites `fetch_url` reaches without asking (`add-allowed-host` / `delete-allowed-host`, their own words the confirmation: this build has no read of the list), the web search address and recall read through `config get` (unset is the default, said so) and set with `config set tools.search.url` / `memory.recall` where the build has 52e -- read-only with the honest hint before it (G15) -- and **Forget every recalled summary** (`chats recall --forget`) only where it exists (G16: hidden before). Each change read back. `SettingsView`: the 220-point pane list and the panes.
- [x] **`styles` grew the theme switch** (ADR 0002's module owns it): `ColorToken` carries the High Contrast value beside Light and Dark (`tokens.json`'s three themes); `Appearance` holds the theme and the text scale (behind a `Mutex`), every token resolving by it -- the system's light or dark when following -- and `Appearance.colorScheme` the window's scheme; `TypeScale.scaled` multiplies every step by the text size, rounded to the half point, and the `Font.apogee*` steps scale with it. The app applies the setting to the window and the Settings scene and draws them again when it changes.
- [x] **The client core grew**: `capture(…, input:)` writes a child's standard input then closes it; `CommandRunning.command(binary:_:input:)` (the app's sends the input; a scripted runner's default ignores it) and `report(binary:_:)` -- a read whose document stands whatever the exit (`check` exits non-zero when a row fails).
- [x] **Gone**: the shell's settings and session-list placeholders.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The panes are the item's five**; the design's Models & roles is the Models place's Roles tab, and its Web access and Memory rows sit in Permissions.
- **The theme is applied by redrawing the window** (the view tree rebuilt when the theme or size changes): a view's own transient state -- an open group in the sidebar -- resets with it.
- **The allowed websites are written blind**: no read lists them in this build (`config get tools.allowed_hosts` refuses the key), so each change shows the CLI's own sentence -- a gap for the user to queue (a read of the list).
- **The binary override takes effect at the next launch**, said so, rather than re-locating mid-session.
- **A key provider's name** is its company's spelling (Anthropic, OpenAI, Google); any other provider reads as the CLI says it.
- **The health pane's two jobs stack** (check --fix, then bootstrap): side by side they truncated at the window's 860-point minimum, found drawing it.

**Verified.** `scripts/build.sh test`: every case passes, no Swift warning, the layering check holding `PresentationSettings`. New: every pane's reads (backends, keyed providers by name, providers, health with a remedy and its summary from a failing check, the gate's levels, unset keys as defaults); **the secret's path** -- `auth add anthropic --stdin` run, the key in no argument, written once to the child's input, held by no property of the view-model (a mirror of it searched) and no preference; each change as its verb, read back; 52e's setters and forget used only where the build has them; check --fix as a supervised job; the theme and size remembered; the styles' theme switch (each theme picks its value, the system's by appearance, the scheme, the text size's half-point rounding); a command's input reaching a real child's stdin (counted, never echoed); a report's document kept on a failing exit. **Drawn offscreen**: all five panes at 900 x 640 over fixture reads -- General (the path, the version, the keyboard list), Appearance, Backends & keys (two backends, the stored key marked billed, OpenAI and Google unset, two providers found, a failing check with its remedy and the two jobs), Video & voice, Permissions (six tools' levels, the allowed-sites field, the web search address and recall read as defaults with the hint) -- and Appearance under High contrast at Extra large, the whole pane in the theme's colors and the bigger steps. Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 236 cases.

**Not run by hand**: adding a real key -- the user's keychain is never touched by the run -- and bootstrap, which installs runtimes over the network: the user's buttons.

### 2026-10-20 — `design-board-sync` (backlog item 1q): the contract board catches up

**Why.** The GUI spike checked the design's contract board (`lib/design/spec/html/BuildContract.dc.html`) against the shipped repo and found the board itself behind: its macOS line said 14 where the shipped decision is 27, two of its four "verify" rows were really gaps the board did not list, and the other two had passed. By the design's own law (`lib/design/spec/CLAUDE.md`), a board change lands in the repo file and the canvas together.

- [x] **macOS 27 stands**: decision 8 reads "macOS 27 or later, on Apple silicon", and the "Calls for you" line on the lowest version reads answered -- the same correction, not a revisit (1a's shipped decision).
- [x] **The verify rows settled** as the probes measured them: *Made-from history* -- `models info`'s fields carry the lineage, as prose: **ready**; *Suites and their members* -- `models status` names the default suite, `config get suites` and `suites.<name>` its members: **ready**; *Memory a model needs at a window* -- the fields are display strings and a SafeTensors set states no window, cache or bytes: **gap G17**; *Forget all session summaries* -- no command forgets them: **gap G16**. The counts follow: 31 ready, 13 the app's own, 17 gaps, 0 assumed ("each checked by probe").
- [x] **The ledger gains G16 and G17**, in the board's own voice, each with its fallback and its owner: G16 *Recall can't be forgotten* (`chats recall --forget`; until then, hide Forget; owned by the CLI's 52e); G17 *A model's details are display strings* (`models info <set>`'s typed `data`; until then, the record's prose, memory at a window unknown; owned by the CLI's 52e).
- [x] **The canvas**: read first -- its `project/BuildContract.dc.html` was byte-identical to the repo's (nobody had edited it since its last publish) -- then the corrected file alone published to its canvas path (the Apogee Desktop canvas, version 32; the other boards and `canvas.json` kept: the layout did not change) and read back identical to the repo's (sha-256 `b70d7f2c…`).

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The board's "Calls for you" line on macOS is marked answered** with the version that stands: it is the same correction as decision 8, and leaving "Recommended: 14" beside it would contradict the board.
- **G16 and G17 are listed as gaps with 52e named as their owner** even though 52e shipped the same day: the item's scope leaves flipping a gap to landed to each CLI ship's own docs pass.
- **The Layout board's "SwiftUI · macOS 14" column heading** (`BuildLayout.dc.html`) is left as it is: outside this item's three corrections ("nothing else on the board moves"); recorded for the user.

**Verified.** The design's own health check (`lib/design/spec/CLAUDE.md`, the node run of every start screen for 30 ticks): 29 start screens, no problems. The board's counts checked against its chips: one of each kind in its legend, then 31 ready, 13 the app's own, 17 gaps and none assumed; the ledger G1 to G17 matches the gaps the map names; its markup balanced (334 `div`s open and closed). The board's text after the edit, read back: the decision line, the call, the four rows' statuses, G16 and G17 with their fallbacks. Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 236 cases.

### 2026-10-20 — `stored-weights-by-handle` (maintenance item M1): every stored set its own row

**Why.** The user ran the built app, and the Models library showed none of the 16 SafeTensors sets and 2 MLX models in their store. The root cause was measured, not guessed: the store's metadata was mirrored into a scratch `APOGEE_HOME`, the installed 0.1.9 listed it with `models list --output-format json`, and the screen was drawn over that document.
- **The CLI's side.** It writes its table's placeholder, `(not configured)`, as the backend of every stored row no backend points at. The handle is in `model`.
- **The GUI's side.** It keyed and named rows by `backend`, so all 18 rows shared one identity. One row drew, then blank space, and the MLX group drew empty.
- **The same name reached every verb.** Info, delete and repair asked the CLI for `(not configured)`, which it refuses. Voice asked `models info "(not configured)"` for its voices, and Settings offered the placeholder as a pipeline.
- **Why tests missed it.** The fixtures behind 1h, 1o and 1p held stored rows hand-written with made-up backend names.

- [x] **`ModelRow` names stored weights by their handle.**
  - `isStored`: the CLI's two markers together, the backend `(not configured)` and the type `-`.
  - `name`: a configured row's backend, or stored weights' handle. `id` is `name`.
  - `renameName`: for stored weights, the handle's directory.
  - `ModelRow.folded(in:)`: the list's own count.
- [x] **The library.**
  - Rows are drawn by name, and details and every verb go by `name`: `models info`, `delete` and `repair <handle>`, `models rename <directory>`.
  - A stored row's status: "not configured" for a GGUF or MLX model a backend could point at; "stored" for a SafeTensors set, pipeline or voice model, which no backend runs; the CLI's own state where it has one ("cannot load").
  - Stored weights get no "Use in a new session" and are no role target.
  - The fold appears in the CLI's sentence, with **Show them** (`models list --all`, held while the place is open) and a way to fold them again.
- [x] **Voice** finds the store's voice model by its handle. **Settings** offers the pipelines' handles and lists configured backends only.
- [x] **The recorded fixtures**: `tests/business/reads/Fixtures/models-stored-{list,list-all,info-set,info-voice}.json`, with paths made neutral.
  - Recorded from the installed binary over a scratch store built to the CLI's own completeness rules, with sparse weights.
  - The store holds two SafeTensors sets, an MLX model converted from a third (which folds), a pipeline, a voice model and a configured mock backend.
  - The Models, Voice and Settings tests read these, and their hand-written stored rows take the CLI's real shape.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **A stored row is recognized by the CLI's two markers together** (the open call's default), pinned by the recorded fixture, so a CLI rewording fails a test rather than the screen. An explicit field (`"configured": false`) would be a CLI item, if wanted.
- **Show them holds while the place is open** (the open call's default): coming back into view folds them again.
- **The status says what stored weights are.** This refines the item's "not configured": no backend ever runs a SafeTensors set, a pipeline or a voice model, so "not configured" would invite a step that does not exist. They read "stored", and a GGUF or MLX model reads "not configured".
- **The fixture's configured row is the mock backend:** no weights and no network. A stored GGUF would need a parsable header, and every stored kind takes the same placeholder (`models.cpp`), so the SafeTensors, MLX, pipeline and voice rows cover the rule.

**Verified.**
- `scripts/build.sh test`: 240 cases (the result bundle's count), no Swift warning. New tests cover:
  - the recorded list: six rows with six names, the five stored ones by handle, a fold of 1, and `--all` listing the consumed set;
  - the library's groups and statuses over it and the roles' targets; the fold said, `--all` read on asking and dropped on coming back;
  - info, delete, repair and rename argv-exact for stored weights, with the placeholder never used as a name;
  - Voice's voice model and voices from the recorded `models info`;
  - Settings' pipelines by handle, with stored weights listed as no backend.
- **Drawn offscreen** over the user's store as mirrored (18 stored rows): all 18 drawn under SafeTensors and MLX, each named by its handle, with "2 snapshots consumed by conversions are folded · Show them" beneath and a set's details read by its handle.
- Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 240 cases.

**Not run:** the app on the user's real store. The screen was drawn offscreen over its mirrored metadata; running it for real is the user's step.

### 2026-10-31 — resizable sidebar and inspector (the user's own change, `b26550bb`, no backlog item)

**Why.** Recorded by v0.2.1's pre-merge docs pass (2026-11-22), which found the change in the app with no entry here. It is the user's own commit, "v0.2.1 : Darwin UI Tweaks", and its wording is theirs to amend.

- [x] **The sidebar and the Sessions inspector are dragged to width.** The sidebar's trailing edge drags it between 200 and 420 points (256 by default, `ShellViewModel.setSidebarWidth(_:)`), and the inspector's leading edge between 280 and 560 (360 by default, `SessionLibraryViewModel.setInspectorWidth(_:)`). Each width is kept in `Preferences` (`sidebarWidth`, `inspectorWidth`), so the window opens as the person left it.
- [x] **The sidebar's place row scrolls sideways** rather than fitting its width: a horizontal `ScrollView` with its indicators hidden, each place's button padded by `Layout.placePadding` (12 points).
- The same commit's Xcode re-save dropped `codeCoverageEnabled = "NO"` from the `Apogee`, `PresentationReview` and `PresentationShell` schemes; the docs pass put it back, as the user's call recorded with M2 (2026-10-21, Milestone C) did the last time Xcode dropped it.

**Not done:** no design board draws the drag handles; whether the design app needs a counterpart is the user's call.

### 2026-11-21 — `confirmations-act-on-their-answer` (maintenance item M20): a confirmed action runs

**Why.** The user reported on 2026-11-21 that deleting a session from its right-click menu never works: the dialog closed, the session stayed, and nothing was said. The cause was measured the same day. The CLI deletes: a sandboxed run of the installed 0.2.0, over copies of the user's three chats, ran `apogee chats delete <id>`, printed `deleted <id>` and removed the file. The app loses the answer: a throwaway probe of the real dialog (`swiftc`, the macOS 27 SDK, its Delete `NSButton` pressed by `performClick`) logged SwiftUI's order on a press. The button's action runs, then the dialog closes and calls its binding's `set(false)` -- `dismissPending()`, which clears the question -- and only then does the `Task` the action started run. `confirm()` found no question and returned. Every confirmation since the session library (1f) and the models library (1h) of 2026-10-20 was built that way: 23 buttons in 12 dialogs in 9 views. The view-model tests called the ask and then `confirm()`, an order the dialog never produces, so every one passed. One entry here for every place, since it is one cause, one change of shape and one check.

- [x] **Each view-model's yes takes the answer the dialog showed** and clears its question only while it is still that answer, so a newer question stays to be answered. The `guard let pending` that read the question back is gone; each command, its arguments, its read-back, its words and its toast are as they were.
  - `SessionLibraryViewModel.confirm(_:)` (`Pending`): the two switches, Delete, Compact it, Forget every summary.
  - `ModelsViewModel.confirmDelete(_:andBackends:)` (`PendingDelete`, `--and-backends` only where the answer's own plan names a backend) and `confirmRemove(_:)` (the backend's name).
  - `StoreViewModel.confirm(_:andBackends:)`, the button's choice handed in with the answer (`false` by default). The `andBackends` property the `Task` used to set is gone.
  - `ReviewViewModel.confirm(_:)`, `TrainingViewModel.confirm(_:)`, `GraphViewModel.confirmDelete(_:)` (the graph's name), `RecordsViewModel.confirmDelete(_:)` (the record), `CollectionsViewModel.confirmDelete(_:)` (its `PendingDelete`), and the Library's `AgentsViewModel.confirmDelete(_:purge:)`, `SymphoniesViewModel.confirmDelete(_:)` and `MCPViewModel.confirmRemove(_:)`.
- [x] **Each view captures the answer where it builds the button**, `if let answer = model.pending { … Task { await model.confirm(answer) } }`, in `SessionsScreen`, `ModelsScreen` (two dialogs), `StoreView`, `ReviewScreen`, `TrainingScreen`, `GraphScreen`, `KnowledgeScreen` (two) and `LibraryScreen` (three). Cancel and Keep it clear the question as before. The three dialogs that already worked stay as they were: Settings' Forget every summary, Xcode's Remove and the Library editor's closing prompt.
- [x] **A suite goes with its question.** `dismissPending()` clears `nextSuite` too, the suite a new chat was asked under (GUI 4i), and the dialog's closing calls it before the yes. So a "Stop the turn and switch" to a new chat under a suite would have opened it under no suite. The library now keeps the suite with the switch question it was asked with (`suiteAsked`, set by `askToSwitch(_:)`) and gives it back for that answer's yes. Only a question that opens a new chat takes the suite. A newer question for another target, asked while the dialog is up (a private chat, a saved chat, an execute session), leaves it with the suite's question. So the suite's own answer still opens the chat under it, and the newer question's yes never carries the suite on to a later plain new chat. Keep it still drops it.
- [x] **The dialog check** (`tests/architecture/layering/LayeringCheck.swift`, `dialogs(of:)`). Every `.confirmationDialog` in a Presentation module's `Views/` is read. A `confirm…` call in one of its `Task`s must take, first, a name the dialog bound outside that `Task`: `if let answer = …`, a `case … (let …)`, or the actions closure's parameter, so the `presenting:` form passes too. No `Task` in a dialog may read the dialog's question back: the property its `isPresented` reads (`$model.forgetting`, or `Binding(get: { model.pending != nil } …)`), by its last name. Each failure names the file and line. The source is read with its comments and string literals blanked first, interpolations, raw and multi-line strings included (`LayeringCheck.code(_:)`), so code in a string or a comment is never read as code.
- [x] **Previews** follow the person's path with the answer: the Models previews' deletes and removal, the Sessions preview's compaction, and Training's pipeline and cycle previews.
- [x] **Tests** (Swift Testing, hermetic). 24 new, each in the dialog's own order: asked, the question cleared as the binding clears it (`dismissPending()`, or the property set to `nil`), then the answer handed in.
  - Sessions, 10. `ConfirmedActionRunsTests` (9): Delete of a saved chat (`run chats delete c1`, read back without it, "Deleted Recipes", the open session left alone); the open session's Delete (its child stopped and a new session made in its place while the delete is held, then the delete, the new session not a resume); a newer question (A's answer deletes A, B's question stays, B's answer then deletes B); Keep it stays a no; Stop the turn and switch; End it and switch; a suite going with its question (a plain new chat after Keep it, `--suite pair` after the yes); a newer question for another target asked over the suite's (a private chat): its yes opens no suite, nor does a later plain new chat; and the suite's own answer pressed after that newer question, which opens under `--suite pair`. `SavedChatActsTests.compactAndForgetInTheDialogsOrder` (1): Compact it (`chats compact <id> --yes` as a job) and Forget every summary (`chats recall --forget --yes`).
  - Models, 4. Backends' two deletes with their flags, Remove the backend, the store's two deletes with the button's choice, and the store's model delete, Remove the backend and Register them.
  - Review 1 (Post, Sweep and post, Remove), Training 1 (four changes, a pipeline run and a cycle pass), Graph 1, Knowledge 2 (a record, and a collection and a source), Library 3 (an agent both ways, a symphony, an MCP server).
  - The layering check, 2: a planted dialog with today's shape, a labelled-only call, a read-back and an unbound name, each failing at its line; and one whose buttons hand in their answer, beside the three shapes that never read their question, a `Task` outside any dialog, and braces, quotes and `//` in strings and comments, holding.
  - Every existing call of a no-argument confirm moved to the answer-taking form and kept its checks: 66 sites (Sessions 15, the app's `ChildrenSeenTests` 2, Models 18, Review 3, Training 19, Graph 1, Knowledge 3, Library 5).
- [x] **The docs:** the darwin `CLAUDE.md`'s rule in Implementing a Feature (a dialog's button hands its answer to the view-model and never reads the question back) and its tests row, the Presentation layer card (its Shape and Enforced by, the Modules line untouched), `DEVELOPER.md`'s view-model rows and the layering check's list, ROADMAP, the index, and the backlog overview.

Decisions (2026-11-21), each for veto:
- **The recorded decisions:** reported by the user from the development app (2026-11-21); diagnosed the same day, the CLI deleting and the dialog clearing its question before its action (the probe); maintenance, as M20, ungated; one item for every dialog, not one per place (the spec).
- **The document's three defaults, taken as stated:**
  - the view-model's `confirm…` takes the answer the dialog was built with, and the view captures it where it builds the button. Rejected: a synchronous wrapper in the view-model that captures `pending` and starts its own `Task` (it works only because the action happens to run before the dialog closes, and the tests could not await the work); and a binding whose `set(false)` does not clear the question (a stale question behind every dismissal);
  - a source check in the layering check keeps a new dialog from repeating it, since the view-model tests cannot see SwiftUI's order; the probe stays a scratch tool, as it needs a window and the suite runs none;
  - the probe is not kept in the repository: its method and output are in the item's record above.
- **The consumed decisions, not reopened:** the CLI does not change (every verb here already works); the development app drives `apogee-dev` (M18).
- **The check keys on a dialog's `confirm…` calls and on its question** *(flagged)*. The document's wording, "every Task a dialog's button starts hands it a value captured outside it", read literally, would also fail the three dialogs it found working (Settings' Forget, Xcode's Remove, the editor's Put it back), whose actions never read their question. Those stay as they are, as the item says. A verb not named `confirm…` that reads its question inside the view-model is beyond what a check of the view can see. Every yes in the app today that acts on its question is a `confirm…` verb. The three that are not, `SettingsViewModel.forgetRecall()`, `XcodeSettings.remove()` and the editor's `restoreAndClose()`, `discardAndClose()` and `leaveAndClose()`, clear their question and never read it, so the check would not see one of them start reading it. The rule in `CLAUDE.md` says why none may.
- **The answer is the call's first argument and a bare name**, `confirm(answer)` or `confirmDelete(answer, purge: true)`, so the check stays exact. `confirm(.delete(chat))` would fail it, so every button hands in `answer`.
- **The suite travels with its question** *(flagged; found by reading the code against criterion 2, "with the same arguments", and not in the document)*. The yes takes back the suite it was asked with, and Keep it still drops it. Only a question that opens a new chat (`.stopTurn(for: .new)`, `.endPrivate(for: .new)`) is paired with the suite; a newer question for another target leaves the pairing as it was, so its yes never brings the suite back (found in review, 2026-11-21: a newer question had taken the suite with it, and a later plain new chat opened under it). `nextModel`, which `dismissPending()` never cleared, is unchanged.
- **The store's `andBackends` property is removed** rather than kept unused: the choice travels as `confirm(_:andBackends:)`, as the Technical approach says. Nothing else read it.
- **The MCP test "a dismissed question runs nothing" no longer calls `confirmRemove()` after the dismissal.** A Cancel hands no answer in, and that test only passed because of the bug's own order. Its check that nothing runs stays.
- **Dated 2026-11-21, the run's date**, though the work ran past midnight.
- **No project edit.** The new test file sits in a synchronized folder. Xcode, open on this Mac, re-saved one line of `project.pbxproj` during the run (the application's product reference renamed "Apogee Dev.app"): not this item's, and restored to the committed text. After the gate the project file and the schemes are identical to the commit.

**Verified.**
- **Red first.** The tests were written before the code.
  - The layering check's planted test failed before the rule existed (86 cases, 1 failed).
  - With the rule, the check on this project named exactly Evidence 4's 23 buttons by file and line: `SessionsScreen.swift:71`–`:79`, `ModelsScreen.swift:78`, `:82`, `:94`, `StoreView.swift:46`–`:54`, `GraphScreen.swift:105`, `KnowledgeScreen.swift:148`, `:327`, `TrainingScreen.swift:106`, `LibraryScreen.swift:161`, `:162`, `:254`, `:356`, `ReviewScreen.swift:52`–`:54`. It named none of the three working dialogs.
  - The 19 dialog-order tests that need a command to run were written against today's `confirm()` and run on today's code: all 19 failed by their expectations, nothing run (407 cases in the seven bundles, 388 passed). That is the bug, pinned in the suite. The Keep-it test passed, as it should.
  - On the code, every bundle passed.
  - The review's two suite tests (a newer question for another target asked over the suite's) were run on the code before their fix: both failed by their expectations. The suite's own answer opened the chat with no `--suite`, and the newer question's yes let `--suite pair` into the next plain new chat. On the fix (`askToSwitch(_:)` pairing the suite only with a question that opens a new chat), the Sessions bundle passed, 125 of 125.
- **The check against planted violations, in a copy** (`git clone --shared` at `44acd069` under the scratchpad, this item's files copied in; the check compiled alone with `swiftc` over `LayeringCheck.swift`, `ModuleMap.swift` and `SourceTree.swift` and a driver). HEAD's tree: 23 violations. The fixed tree: 0. Today's Delete button planted back (`Task { await library.confirm() }`, `SessionsScreen.swift:75` then, `:79` now): 1, naming `SessionsScreen.swift:79`. A store button reading `store.pending!` in its `Task`: the read-back failure at `StoreView.swift:54`. This checkout's files were never edited for it.
- **The gate** (`lib/scripts/cicd.sh --app darwin --test`, run alone, on the final code): green. The Release `Apogee.app` was built, signed ad hoc and verified, then **1,277 of 1,277** tests passed by the result bundle's `totalTestCount` (1,253 before; 24 new), none skipped. Of the two gates run after the review's fix, the first failed two Knowledge tests M20 never touched, `RecordsViewModelTests/capture()` and `CollectionsViewModelTests/ingest()`, each a supervised job's line awaited under load. That bundle alone then passed ten iterations, 290 of 290, and the second gate, the one recorded here, passed whole. The layering check held with its new rule. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`. No compiler warning in the log.

**Not done.**
- **The user's look** (optional): on a development build, "Apogee Dev" (`lib/src/darwin/scripts/build.sh open`, driving `apogee-dev` since M18), right-click a throwaway session, Delete…, then Delete. The session leaves the list, its file is gone, and "Deleted <name>" is said. Worth a glance too: a store delete with its backends, and a Review post. No app was launched in this run.
- **The probe** is not in the repository (the default above).
- **Not run:** CI's rows, which wait for a push.

## Milestone C — CLI parity

**Goal.** The GUI does everything the CLI and the TUI do: the user's mandate from their first hands-on run, 2026-10-20, recorded as the SPEC's **Full parity** principle. Track 2 gives it teeth and fills the gaps:
- the parity law and its table (2a);
- the console, which runs any verb (2b);
- the families with no place yet: knowledge and collections, training, agents, MCP and symphonies, execute sessions, and review (2c–2g);
- the model store's own verbs (2h, 2i).

Every screen stays a machine-mode client of the binary, tested hermetically.

### 2026-10-20 — `parity-law-and-table` (backlog item 2a): every command has a place

**Why.** Nothing held the GUI to the CLI's whole surface. The audit against the TUI's own table (`tui_parity.cpp`, the CLI's ADR 0010) found 8 command families with no GUI place and no recorded carve-outs. The TUI never drifted because its law is mechanical, and the GUI had no analog.

- [x] **ADR 0003** (`lib/documentation/adrs/gui/parity.md`): every top-level command the CLI offers a person has one classified place in the GUI: a screen named by its module, the console, a gap named by its queued item, a carve-out with its reason, or plumbing. It is in the house shape and indexed.
- [x] **`ParityTable`** (`source/presentation/shell/ViewModels/Parity.swift`), the GUI's `tui_parity`, as one SwiftUI-free declaration, beside the shell's places.
  - **Today's truth:** 15 screens (chat, chats, models, config, version, tui, system, check, providers, graph, task, auth, video, voice, bootstrap); 9 gaps by item (knowledge and embed 2c; train and datasets 2d; agents, mcp and symphonies 2e; execute 2f; review 2g); the console's 2 (`analyze`, `complete`); 3 carve-outs; 3 plumbing.
  - **The carve-outs**, each with the GUI's own reason: `serve` (a daemon the app would orphan), `reset` (it deletes the data directory the running app stands on), `uninstall` (the app never uninstalls the binary it runs).
  - `ParityTable.refusal(of:)` is the console's refusal; `violations(words:)` is the law over a word list.
- [x] **The fixture**: `tests/presentation/shell/Fixtures/command-words.txt` holds the 29 top-level words `apogee __complete ""` answers, sorted. They are recorded from the installed `apogee 0.1.9 (31b170c)` in a throwaway home by `scripts/refresh-parity-fixture.sh`, beside `capture-fixture.sh`.
- [x] **The checklist** (CLAUDE.md, Implementing a Feature) carries the rule: a CLI command added or removed is classified in the same change.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The word list is a committed fixture refreshed by a script** (the open call's default). No test asks a binary, which keeps it hermetic, like the protocol fixture. A live pass is the refresh script, run against a new CLI.
- **The table lives in `PresentationShell`, and its check in the shell's own tests.** The doc suggested `tests/architecture/`, but the table names each command's place as `Destination` names the places, the console (2b) reads its refusals from it, and every module's tests mirror the module (ADR 0001).
- **`tui` is a screen: the window itself.** The app is the full-screen shell's counterpart, as the TUI's own table names the shell. It is not a fourth carve-out.
- **A gap's item is held to the backlog index.** A queued row whose item no longer has an index row fails the suite. Shipping 2c–2g therefore forces their rows to name the screens that now draw them, and the table cannot keep claiming a gap is queued.
- **Plumbing is classified but exempt from the vanished check**, since completion never lists it.

**Verified.**
- `scripts/build.sh test`: 246 cases, no Swift warning. New:
  - every fixture word is placed and nothing classified has vanished;
  - a planted `frobnicate` fails by name, a removed `voice` fails as vanished, and an empty list never passes;
  - the census is pinned;
  - every screen's module has its folder, and every gap's item is an index row;
  - the console's refusals give the carve-outs' reasons and nothing else.
- Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 246 cases.

### 2026-10-20 — `gui-console` (backlog item 2b): every verb reachable, today

**Why.** The parity law (2a) names a place for every command, and the console is the place that makes reach true now. A family's screen improves the experience, while the console guarantees reach as screens accrete, as the CLI's exec line (37h) did for the TUI.

- [x] **`PresentationConsole`** (`source/presentation/console/`, a new module), a shell overlay on **⇧⌘K**. It joins the View menu, gets a terminal button beside the monitor's in the sidebar, and a line in the keyboard list.
  - **`ConsoleViewModel`:**
    - **The line:** split as a shell splits it (quotes group, a backslash escapes; an open quote runs nothing), with a leading `apogee` dropped.
    - **Completion:** the binary's own, `apogee __complete <words> <the word being typed>` in one bounded run. One candidate completes the word, and several are offered.
    - **A run:** the jobs core's, with stdout streamed, the busy line live, the stderr tail kept, and the ending said ("Done.", "Exited with status 1.", "Stopped."). Stop is Ctrl-C's, and one run goes at a time.
    - **Refusals:** a carved-out command is refused with `ParityTable`'s reason and never started.
    - **History:** recalled with ↑ and ↓.
  - **`ConsoleView`:** the transcript, whose lines keep their width so a table's columns hold, scrolling sideways; the busy line and Stop; the candidates as buttons; the input, where Tab completes and Return runs.
- [x] **The shell:** `Overlay.console`, `ShellCommand.toggleConsole`, and ⇧⌘K among `KeyMap`'s bindings and the design's keyboard list.
- [x] **The design (canvas versions 35 and 36):**
  - the prototype's console overlay and its `console` start;
  - the board `ScreenConsole`, slotted after the monitor's with the row's note grown;
  - the contract board's row, "The console: any command, as typed", ready, which makes 40 ready parts;
  - the Layout board's key row;
  - the keyboard list's ⇧⌘K.

  The design's health check passes all 33 start screens. Every changed file was read back from the canvas identical to the repo's.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The console is an overlay sheet on ⇧⌘K** (the open call's default: a global sheet on a key, keyboard-first). ⇧⌘K was free in the design's list.
- **Completion runs through `CommandRunning`'s one-shot command**, a bounded run per Tab, rather than growing the jobs core. Completion is no long job and needs no supervision.
- **Stderr is kept at the end and shown live as the busy line.** The jobs core reads stderr as a bounded tail, and the console prints it whole when the run ends, in the CLI's words. *(Revised 2026-11-26 by [M22](#2026-11-26--jobs-notes-reach-the-person-maintenance-item-m22-a-jobs-notes-reach-the-person): the jobs core also reads a job's stderr as lines for its notes. The console still prints the tail, and showing its notes is the follow-up every done path shares.)*
- **The board's transcript is the binary's own output**: `models list` over a scratch store, and the completion `apogee __complete models ""` answers. The design never invents a CLI word.

**Verified.**
- `scripts/build.sh test`: 252 cases, no Swift warning. New:
  - the word-splitting matrix (quotes, escapes, the word being typed, an open quote);
  - completion argv-exact (`__complete|models|li`, a leading `apogee` dropped, an empty word after a space), with one candidate completing;
  - a run argv-exact on the jobs core, with stdout, the busy line, stderr and "Done.";
  - a failure's status and stderr, one run at a time, and Stop;
  - the three carve-outs refused by their reasons with nothing started;
  - an empty line, an open quote, no binary, and the history;
  - the keyboard list at 21.
- **Drawn offscreen over the real binary in a scratch home:** a real `models list` run through the jobs core (every table's columns intact), `reset` refused in the table's words, and the ten candidates `__complete models ""` returns.
- Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 252 cases.

### 2026-10-20 — `knowledge-collections` (backlog item 2c): the record layer's screens

**Why.** Two whole families had no GUI place, the organizational records (`knowledge`) and the embed store (`embed`). The graph screen also lacked its prose half: 1l shipped code graphs only. The TUI has had all three since 37c.

- [x] **The Knowledge place** (⌘8, the eighth place; `PresentationKnowledge`, `source/presentation/knowledge/`, a new module), with tabs **Records** and **Collections**.
  - **`RecordsViewModel`:**
    - the records `knowledge list` reads, newest first, narrowed by branch;
    - a question answered by `knowledge query <q> --status <branch|""> --json`, each score on the retriever's own scale and the retriever named;
    - Link (`knowledge link`), Move to (`knowledge status`) and Delete (`knowledge delete`, confirmed here, since the CLI asks nothing on a pipe), each read back;
    - Export (`knowledge export --format markdown|json [--anonymize] -o <file>`, the file chosen in a save panel);
    - **Capture** (the clerk's one model call: `knowledge capture <text> [--status] [--discipline] [--link]`) and **Reindex**, both supervised.
  - **`CollectionsViewModel`:**
    - the collections `embed list` reads, and a collection's `embed info` (chunks, the text index's health, its vectors or "a text index only", its sources);
    - a search, `embed query`, shown as the CLI prints it (it has no document form);
    - **Ingest** (`embed ingest <collection> <path> [--retriever] [--graph]`), supervised;
    - deletes confirmed: a whole collection with `--yes` only after the person's word, since the CLI only describes the delete without it; one source as the CLI takes it.
  - **`KnowledgeScreen`:** the two tabs with their sheets, the capture and the ingest each showing its command as typed.
- [x] **The Graph place's prose half.**
  - A collection's graph (completion already listed them) says "Build its graph" until built, then shows its **report**: `graph report --output-format json`, read as `GraphReport` (the summary, communities with their members, decisions, the busiest entities).
  - **Find communities** runs `graph communities` supervised.
  - A node's explanation shows its **communities** and attached **decisions**.
- [x] **The reads:**
  - `Knowledge.swift`: `KnowledgeRecord`, `KnowledgeQuery`, `CollectionRow`, `CollectionInfo`;
  - `Graph.swift` grew `GraphCommunity`, `GraphDecision` and `GraphReport`, `GraphExplain`'s `communities` and `decisions`, and `GraphStats`' `kind`, `communities` and `isProse`.
- [x] **The parity table:** `knowledge` and `embed` are screens of `PresentationKnowledge`, and `graph`'s note names the prose half (17 screens, 7 gaps).
- [x] **The design (canvas version 37):**
  - the prototype's Knowledge place (⌘8, its records with a question answered, its collections with a search) and the graph's "Collection · notes" view;
  - the boards `ScreenGraphProse`, `ScreenKnowledge` and `ScreenCollections`;
  - the contract board's KNOWLEDGE rows and the prose-graph row (43 ready);
  - the Layout board's ⌘1 – ⌘8.

  Every string on the boards is the binary's own, from the recorded documents. The health check passes all 36 start screens.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **One place, two tabs:** Knowledge holds Records and Collections, on ⌘8. A single place keeps the eight-key sidebar, where two would have needed ⌘9.
- **A records question runs as a command, its stdout the document.** `knowledge query` takes `--json` and refuses `--output-format`, which the read helper always appends. The live drawing found this: the scripted test had passed it.
- **A collection's search is the CLI's text** (no `--json` exists), shown in a code block, never re-scored.
- **The prose half lives in the Graph place**, which already lists collection graphs, rather than in Knowledge. Building a collection's graph is the same `graph build` its Rebuild runs.
- **Capture and reindex are supervised jobs.** Capture is one model call and can take a while.

**Verified.**
- `scripts/build.sh test`: 266 cases, no Swift warning. They read documents recorded from the installed binary over a scratch home (`tests/business/reads/Fixtures/knowledge-*`, `collection*`, `graph-prose-*`, paths made neutral). That home held records captured by a scripted mock clerk, a lexical collection of three notes, and its prose graph built by a scripted extractor, its community summarised and a decision record captured into it. New tests cover:
  - the records, the query's scores and retriever, the collections, the prose graph's stats, report and explain;
  - every verb argv-exact: query, link, move (and nothing for the same branch), delete, export, capture with overrides, ingest with its options, `--yes` only on a whole collection;
  - capture and ingest supervised, read back at their end;
  - the report read for a built collection graph, Find communities, and an unbuilt graph's honest line;
  - the keys and places at eight.
- **Drawn offscreen over the real binary in the scratch home:** a question answered with its scores and a record open; a collection's health, sources and a search as printed; the notes graph's report, then Heat pump's communities, decision and relations.
- Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 266 cases.

### 2026-10-20 — `training-studio` (backlog item 2d): runs, regimes and datasets

**Why.** The whole training track had no GUI place: the kits and regimes, a run's gate and promotion, the datasets. The TUI has had Train and Datasets since 37f.

- [x] **The Training place** (⌘9, the ninth place; `PresentationTraining`, `source/presentation/training/`, a new module), with tabs Runs · Regimes · Datasets.
  - `TrainingViewModel` reads `train status`, `train versions`, `train regime list`, `datasets kits`, `datasets list`, and `models list --all` for the students (the stored SafeTensors sets by handle) and the backends.
  - **Runs:**
    - the runs (running first, each once), each with its trainer, loss and the gate's verdict, said plainly ("failed the gate (46%) -- promote refuses it unless forced");
    - **New run…** (`train run <handle> --dataset <d> [--method] [--iters] [--batch-size] [--num-layers] [--grad-checkpoint] [--mask-prompt]`), launched only from the sheet;
    - **Gate it** (`train eval <run>`);
    - **Promote…** (`train promote <run> --as <backend> [--target] [--quantize] [--force]`, the sheet saying the gate's verdict first);
    - the promoted versions per backend, with **Roll back…** (`train rollback`, confirmed).
  - **Regimes:** each one's kits in order, and **Run this regime** (`train regime run <name>`).
  - **Datasets:**
    - the datasets and the kits;
    - **New dataset…** (`datasets create <name> --from template|sessions|empty`);
    - **Synthesize…** (`datasets synth <name> --teacher --kit [--count] [--topic]`, a cloud teacher said to be billed);
    - **Prepare a file…** (`datasets prepare <path>`);
    - **Delete…** (`datasets delete <name> --yes`, after the person's word).
  - Every long act is supervised on the jobs core with Stop, its busy line in the CLI's words.
- [x] **The reads** (`Training.swift`): `TrainingRun`, `TrainingStatus`, `VersionLedger`, `TrainingRegime`, `TrainingKit`, `TrainingDataset`.
- [x] **The parity table:** `train` and `datasets` are screens of `PresentationTraining` (19 screens, 5 gaps).
- [x] **The design (canvas version 38):**
  - the prototype's Training place (⌘9: a gated run, a run's busy line, the regimes, the datasets and kits);
  - the boards `ScreenTraining` and `ScreenTrainingDatasets`;
  - the contract board's TRAINING rows (46 ready) and **gap G21**, "A run's progress is text", with its fallback;
  - the Layout board's ⌘1 – ⌘9.

  The health check passes all 38 start screens.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **The trainer's stream does not reach a driver.** The item assumed it did ("rendered as received, no fallback needed"), but `train run` takes no `--output-format`, and its iterations reach stderr as text (`[train] iter 2/4 · loss 0.6200 · …`). The run's busy line is shown verbatim and nothing is decided from it. The machine face is recorded as **G21**, for later CLI growth (52b's shape for the pulls and the media runs). This is a premise correction recorded for the user.
- **One place, three tabs, ⌘9.** Training is its own place rather than a Models tab: its acts (runs, gates, promotions) are hours long and its own.
- **Students are the stored SafeTensors sets by handle.** `train run` takes a handle, checked against the binary.
- **Gate and regime runs take the CLI's defaults** (the run's own suite, the regime's own tuning). Their flags stay the console's until a sheet wants them.

**Verified.**
- `scripts/build.sh test`: 273 cases, no Swift warning. Most tests read documents recorded from the installed binary over a scratch home (`train-status`, `train-regimes`, `train-regime`, `datasets-kits|list|info`, `train-run.err`): a run on `--trainer mock` gated on a kit, the seeded regimes and kits, and a dataset from the template. A promoted version needs a real conversion, so its ledger is the CLI's own shape, written out. The tests cover:
  - the run with its loss, gate verdict and score;
  - the regimes, kits and datasets, and the version ledger (GGUF or MLX, active, pruned);
  - every act argv-exact: run (with every option), gate, promote (`--force` only when chosen), regime, create, synthesize, delete (`--yes` only after the confirm), rollback;
  - a run supervised with the trainer's busy line;
  - nothing started until the sheet's launch;
  - the places and keys at nine.
- **Drawn offscreen over the real binary in the scratch home:** the runs with the gated run open, the regimes, the datasets, and the promote sheet with the gate's verdict.
- Bare `lib/scripts/cicd.sh --test`: green -- the CLI's 3593 tests (the two usual skips) and the app's 273 cases.

**Not run:** real training. No venv was created and no model was trained, by the standing rule. Hours-long runs are the user's.

### 2026-10-20 — `agents-mcp-symphonies` (backlog item 2e): the library's resources

**Why.** Three resource families had no GUI place: agents, MCP servers and symphonies. The TUI has had them since 37d and 37g.

- [x] **The Library place** (⌘0, the tenth place; `PresentationLibrary`, `source/presentation/library/`, a new module), with tabs Agents · Symphonies · MCP servers.
  - **`AgentsViewModel`:**
    - `agents list`, the shipped agents and the person's own;
    - **New agent…** (`agents create <name> [--description] [--model] [--tools] [--no-schema]`, byte for byte the scaffold's own create);
    - **Delete…** (`agents delete --purge` or `--keep-files`, as chosen; the CLI asks nothing on a pipe);
    - the person's own prompt and schema files **edited in place**, at the paths `agents list` names under the data directory, which comes from `apogee config path`.
  - **`SymphoniesViewModel`:**
    - the catalog (`symphonies list`, its three sources shown);
    - **Play** (`symphonies play <name> --input <text> --output-format json`, supervised: the stage lines as it goes, each stage's answer and the output from the play's document);
    - the person's own spec file edited in place and then **checked by the binary**: `symphonies show` either refuses the file in its words or lists its problems, and **Put it back as it was** restores it;
    - **Copy** (`symphonies create <name> --from`) and **Delete…** (a config entry's `symphonies delete`).
  - **`MCPViewModel`:**
    - `mcp list`, each server's state and tools (its environment said only as set or not), read when the place opens because listing connects to every server;
    - the presets, each **registered** byte-identically (`mcp create <name> --from <preset>`) or showing its refusal in the CLI's words;
    - **Enable/Disable**, and **Try it** (`mcp test <server> <tool> <json>`, its answer as printed).
  - `LibraryScreen` and `DefinitionEditor` (the editor sheet with the binary's word under it).
- [x] **The reads** (`Library.swift`): `AgentEntry`, `MCPServer`, `MCPPreset`, `Symphony` (with `Stage`, `isOwnFile`), `SymphonyPlay`.
- [x] **The parity table:** `agents`, `mcp` and `symphonies` are screens of `PresentationLibrary` (22 screens; 2 gaps, `execute` 2f and `review` 2g).
- [x] **The design (canvas version 39):**
  - the prototype's Library place on ⌘0;
  - the boards `ScreenLibrary`, `ScreenLibrarySymphonies` and `ScreenLibraryMCP`;
  - the contract board's LIBRARY rows (49 ready) and **gap G22**, "An agent's files are checked only when it runs";
  - the Layout board's ⌘1 – ⌘9, ⌘0.

  The health check passes all 41 start screens.

**Decisions made while building** (2026-10-20, each recorded for veto):
- **One place, three tabs, on ⌘0.** The design's law gives every place a key, and ⌘1–⌘9 were taken, so the tenth place takes ⌘0. One tabbed Library holds the three families, where three places would have had no keys.
- **A play inside the live session is 2f's.** `/play` is an `execute` session's turn (machine-mode.md), and the session window drives `chat`, where it would be plain text. So 2e's plays run on their own, supervised and narrated. The in-session play lands with 2f's execute door.
- **In-app editing covers the person's own files only:** an agent's prompt and schema, and a `file` symphony's spec. A shipped starter or a config entry is edited at a prompt (`symphonies edit`, the $EDITOR's), as the page says. The CLI's own edit of a starter writes a config entry that stands in for it, and the app does not reimplement that.
- **No GUI-side parser.** A symphony's save is checked by `symphonies show`. Nothing in this build checks an agent's files short of running it, so a save is read back and said as such, and the gap is recorded as **G22**.
- **MCP servers are listed when the place opens, never at launch:** listing starts every server.

**Verified.**
- `scripts/build.sh test`: 282 cases, no Swift warning. They read documents recorded from the installed binary over a scratch home (`agents-list`, `mcp-list`, `mcp-presets`, `symphonies-list`, `symphony-show`, `symphony-play`): the shipped agents and one scaffolded, `code-exec` registered and connected, the starters with a spec file and a config entry, and a play on a mock backend. New tests cover:
  - every read;
  - create, delete (purge and keep), a shipped agent's files read-only, an own file written where the CLI reads it and said honestly;
  - a play argv-exact and supervised, with its document read;
  - an own spec saved, refused verbatim by a scripted `symphonies show`, and put back;
  - MCP: nothing at launch, a preset registered byte-identically, disable, a tool tried as typed.
- **Drawn offscreen over the real binary in the scratch home:** an agent with its files; `critique-revise` played on the mock, with each stage's answer and the output; the connected `code` server with its tools, `code-exec`'s description and `self`'s refusal.
- Bare `lib/scripts/cicd.sh --test` passed in 7m26s: the CLI's 3,593 tests, none failing, and the app's 282 cases, none failing and none skipped, with no warning.

### 2026-10-21 — `execute-sessions-plays` (backlog item 2f): execute sessions, plays and recipes

**Why.** The session window spoke plain chat. The CLI's session surface is wider, and the parity audit named what was missing:
- **execute sessions:** under a suite, bare on one model, or in a project, with `--orchestrate` offering the symphonies as tools;
- **plays:** `/play` in a session;
- **task recipes:** `task run --recipe`.

- [x] **The execute door** (`PresentationSessions`, `Views/ExecuteDoor.swift`): ⌥⌘N, the sidebar's hammer, or New Execute Session… in the File menu.
  - **The sheet:** the suite (a configured one, or left to the config: its default suite, else bare), the model (`-m`), the folder it opens in, and orchestrate, with the command shown as it will run.
  - **The suites are read when the door opens:** `config get suites` and `config get models.default_suite`.
  - **Orchestrate** is offered only where a suite is there to offer: one named, or the default. Bare, the CLI refuses it.
- [x] **The launch** (`BusinessSession`, `ChatLaunch`):
  - `ChatLaunch.Execute` (`--suite`, `--orchestrate`) makes the child `apogee execute`, with the same two stream-json directions;
  - `ChatLaunch.folder` is where the child works;
  - `ApogeeClient` opens a launch in its folder.
  - A session paused and resumed reopens as it opened (`execute --resume <id> --suite …`), in its folder.
  - A project's context file and the coder persona are said by the session's own `notice`s.
- [x] **Plays** (`PresentationSession`):
  - `/play` is offered in an execute session only (the CLI's execute-only rows), with its description in the CLI's words.
  - After `/play `, the symphony catalog is offered from `symphonies list`, read when the door opens a session. A name completes the line; the input follows, and the line is sent as typed.
  - **Narration** (`ViewModels/Play.swift`, `PlayNarration`): a play's `tool_status` lines are kept as the CLI wrote them, and read only to say which stage it is on. The activity's summary is `playing summarize-verify · stage 2 of 2`, then `played … · 2 stages`, and each stage line carries its `1/2` mark. The model's own play (`play — the model chose …`) is named by that line; a typed one by its `/play`.
  - **The header's banner:** `execute · suite coding · orchestrating · in ingest`.
- [x] **Recipes** (`BusinessReads`, `Recipes.swift`, `TaskRecipe`; `PresentationTasks`):
  - The new-task sheet's Recipe picker lists `task recipes`. The chosen recipe is read whole (`task recipes show`): what it does, its input with the CLI's description of it, and its suggested grants as unticked toggles.
  - **The launch** is `task run --recipe <name> --input …`, plus the person's own checks, `--rounds` only when moved off the recipe's, and an `--allow` per ticked grant.
  - **The expansion** is shown before it runs: the hand-typed twin, with the goal rendered as the CLI renders it, the recipe's checks before any typed, `--tools`, its rounds, its agent and the grants given. It is quoted as a shell takes it (`NewTaskForm.typed`).
- [x] **The parity table:**
  - `execute` is a screen of `PresentationSessions`: 23 screens, 1 gap (`review`, 2g);
  - `task`'s note now covers recipes;
  - `analyze` stays the console's.
- [x] **The design (canvas version 40):**
  - the prototype's execute chat with a play narrated, `/play` and its catalog in the slash menu, the door's sheet, and the new-task sheet's recipe picker with its expansion;
  - the boards `ScreenSessionPlay`, `ScreenSessionExecute` and `ScreenNewTaskRecipe` (44);
  - the contract board's rows: 52 ready and 21 gaps, with **gap G23**, "An execute session's suite and its orchestration, in its session event";
  - ⌥⌘N on the Layout board and in Settings › Keyboard.

  The health check passes all 44 start screens.

**Decisions made while building** (2026-10-21, each recorded for veto):
- **The door is a sheet in Sessions on ⌥⌘N, not a place.** An execute session is a session: the one live child, listed and paused like any other.
- **There is no bare choice while a default suite is set.** `execute` refuses `--suite off`, so the door offers each suite and "left to the config", and names the default where one is set.
- **The banner says what the launch said, and no count.** The `session` event names the model only. So the suite comes from the door's flags (or the config's default, read), and orchestration is said without the `orchestrating N` the terminal prints. Recorded as **G23**.
- **A saved execute conversation reopened from the list resumes as chat.** `chats list` does not say how a conversation was opened. The door's flags last while it is the open session, paused and resumed with them.
- **`/play` is an execute session's alone,** as the CLI's slash rows are. In a chat, `/play` is a prompt like any text, and the app offers nothing after it.
- **A recipe launches as `--recipe`** (the ledger keeps its provenance), and its hand-typed twin is drawn from the recipe's own document by the CLI's expansion rules: shown, never run.
  - Suggested grants start unticked.
  - The sheet's write and command toggles are hidden for a recipe: its tools are its own.

**Verified.**
- `scripts/build.sh test`: 303 cases, no Swift warning. They read streams recorded from the installed binary over a scratch home with mock members (`execute-play`, `execute-orchestrate`, `execute-play-refused`, `execute-project`) and the recipe documents (`task-recipes`, `task-recipe-show`). New tests cover:
  - the launch per rung (left to the config, `--suite`, `--orchestrate`, bare `-m`, resumed) and its folder, a real child started there;
  - the door end to end: suites read, launch argv, orchestrate never sent without a suite, the banner in each case, the catalog handed to `/play`;
  - `/play` offered, completed and sent as typed in execute and absent in chat;
  - narration over each recorded stream: a typed play, the model's own, a refused one (the CLI's error, no narration made up), a project's notices, a chain's stage line;
  - recipes read, the launch argv (input, grants only ticked, rounds only moved), the expansion byte for byte. Its goal is the very text `task run --recipe digest-folder --input docs` wrote to its ledger, read back from the binary.
- **Drawn offscreen over the real binary in a scratch home:**
  - the door's sheet;
  - an execute session opened by the door in a project, with `/play echo2 hello` played through the app's own client: the persona and project notices, the two stages, and the answer;
  - the `/play ` catalog;
  - the new-task sheet with `digest-folder`, its input and grant, and the expansion.
- Bare `lib/scripts/cicd.sh --test` passed in 7m19s: the CLI's 3,593 tests, none failing, and the app's 303 cases, none failing and none skipped, with no warning.

### 2026-10-21 — `review-screen` (backlog item 2g): merge requests, targets and skills

**Why.** The review agent (the CLI's track 48) had no GUI place. The TUI classified it as covered by the runner and left a Review view for later; the parity mandate (2026-10-20) makes the GUI's view now.

- [x] **The Review place** (`PresentationReview`, `source/presentation/review/`, a new module): the eleventh place, on ⇧⌘R, with tabs Reviews · Targets and sweeps · Skills.
  - **`ReviewViewModel`, a review:**
    - `RunForm` gives the reference, the lenses (`--skills`) and the model (`-m`).
    - **A review is a dry run first:** `review mr <ref> --dry-run --output-format json`, supervised on the jobs core with the CLI's narration (`[review] hunting with security`) as its busy line. Its `review.run` document is read from stdout and drawn: the merge request, head and mode, the lenses and plan, each finding (severity, kind, `file:line`, the claim, the suggested fix, confidence, the lenses that found it, inline or summary-only), the counts in the CLI's order, the batch's fate and the notes.
    - **Posting only on the person's click on the shown batch:**
      - **Post…** is offered only on a dry run with findings, and asks first, saying what goes (`postWords`).
      - Only that yes passes `--yes`, on the same review's argv.
      - The posted document is drawn after.
    - **Silence is a complete review:** "nothing to say: silence is a complete review" is drawn as one, never as a failure, and no Post is offered.
    - **A forge's refusal** (missing `gh`, logged out) is shown in the CLI's last words, its fix with it. No document is made up.
  - **Targets and sweeps:**
    - **Targets:** `review targets` is listed, with each target's grant ("posts when swept" or "documents only"). **Add target…** builds `review targets add <name> --repo|--owner … [--forge] [--host] [--skills] [--post] [--drafts] [-m]` as typed. **Remove…** asks first (`review targets delete`). Each change is read back.
    - **A sweep** is a dry run (`review sweep --dry-run [--target …] [--since …] [-m]`) unless consented. **Sweep and post…** asks, naming the targets it would post on: those whose own `post: true` grants it, or every one it reaches with `--allow-post`, chosen in the sheet.
    - **The `review.sweep` document is drawn:** the totals; per target its grant; per project its watermark before and after, or that a first sweep starts at now; each review; any error; and where the CLI kept the document.
  - **Skills:** `review skills list` shows the seven lenses and the person's own, with their source and what each applies to (or every file). One is read whole with `review skills show`: its prompt, read only.
  - `ReviewScreen`, `RunPage`, `FindingCard`, `TargetsView`, `SweepPage`, `SkillsView`, `TargetSheet`, `SweepSheet`, `RunningLine`.
- [x] **The reads** (`Review.swift`): `ReviewFinding`, `ReviewRun` (with `Posted`, `isSilent`, `inlineFindings`, `overCap`), `ReviewTarget`, `ReviewSweep` (with `Target`, `Project`), `ReviewSkill`.
- [x] **The shell:** `Destination.review`, the eleventh place on ⇧⌘R (`arrow.triangle.pull`), and the key on the keyboard list.
- [x] **The parity table:** `review` is a screen of `PresentationReview`. That makes 24 screens and **no gap**: every CLI command now has its place.
- [x] **The design (canvas version 41):**
  - the prototype's Review place, with its place-bar icon and ⇧⌘R;
  - the boards `ScreenReview`, `ScreenReviewPost`, `ScreenReviewTargets` and `ScreenReviewSkills` (48);
  - the contract board's REVIEW rows: 58 ready and 22 gaps, with **gap G24**, "Post the batch a dry run found";
  - the Layout board's ⇧⌘R row.

  The health check passes all 48 start screens. Every skill's description and prompt opening on the boards is the binary's own.

**Decisions made while building** (2026-10-21, each recorded for veto):
- **Review is the eleventh place, on ⇧⌘R.** The design gives every place a key, and ⌘1–⌘0 are spent. A review is no library resource, so it isn't a Library tab.
- **The post runs the review again.** No verb posts a dry run's kept batch, so the consent says the post reviews again and posts what that run finds; the posted document is drawn after. Recorded as **G24**.
- **The app never sends an unconsented, non-dry run.** A pipe's "nobody to ask -- run with --yes to post" refusal is read as the CLI says it, never provoked.
- **A sweep that posts names where it posts** before it runs. `--allow-post` is a choice in the sheet, never a default.
- **Skills are read only** (editing them is out of scope). This session's reviews are held in memory: the CLI keeps no review history but a sweep's documents, so the Reviews tab shows the last run.
- **`gh` is found the way the CLI finds it, on the child's PATH.** An app opened from the Finder runs with launchd's PATH, so a `gh` installed by Homebrew can be "not on PATH" for it. The CLI's own refusal says so verbatim, and the app does not search for `gh` itself.

**Verified.**
- `scripts/build.sh test`: 314 cases, no Swift warning, including the layering check over the new module. They read documents recorded from the installed binary over a scratch home, with a fake `gh` first on PATH (the CLI's own review e2e's way) and a mock reviewer:
  - `review-run-{dry,refused,posted,silent}`, `review-targets`, `review-sweep`, `review-skills`, `review-skill-show`;
  - the forge's refusal with no `gh` (`review-no-gh.err`).

  New tests cover:
  - every read;
  - a dry run argv-exact, supervised, its finding drawn;
  - the consent pin: nothing posts without the yes, cancel runs nothing, `--yes` appears once, on the consented run, and the posted document is read;
  - silence offering no Post;
  - the forge's refusal verbatim;
  - targets added (repository, and owner with forge, host, post and drafts), removal asked then run, read back;
  - a dry sweep's argv and document, the posting targets named, the consented `--allow-post` sweep;
  - the skills listed and one shown.
- **Drawn offscreen over the real binary and the fake `gh`:**
  - a dry review of `acme/widget#12`, its finding and Post…;
  - the targets, and a sweep that reviewed nothing new past its kept watermark;
  - the security lens whole.
- Bare `lib/scripts/cicd.sh --test` passed in 7m25s: the CLI's 3,593 tests, none failing, and the app's 314 cases, none failing and none skipped, with no warning.

### 2026-10-21 — `model-store-screen` (backlog item 2h): backends and stored weights, apart

**Why.** On 2026-10-20 the user asked for the store in the GUI: "There's no actual way to look at like the safe tensors and then convert them and everything else like you can in the CLI." The Models place still mixed backends and stored weights in one table. Only `models delete`, `rename` and `repair` reached the store.

- [x] **The tabs are Backends · Stored weights · Jobs · Roles** (`ModelsViewModel.Tab`). Downloads became Jobs, which 2i grows.
- [x] **Backends lists only what can be used:** local backends, then cloud and subscription ones. A pipeline and a voice model move to Stored weights. A local backend has:
  - **Show its weights**, which opens its set under Stored weights;
  - **Remove the backend…**, which asks first and runs `config delete-backend`, the weights kept;
  - **Delete with its weights…**, which is `models delete --yes`, with `--and-backends` only when chosen.
- [x] **Stored weights** (`StoreViewModel`, `StoreView`):
  - **Every set by its handle, grouped by model folder.** Each row shows its format, precision, size and state. The state is "weights only · convert to run", "used by a conversion", "not registered", "backend `<name>`", "pipeline", "voice model", or the CLI's own (`cannot load: …`).
  - **Each row's made-from line** ("quantized from …"), and each group's count with its size where every set states one.
  - **The fold** keeps M1's sentence and its Show them (`models list --all`, whose difference from the plain list marks what a conversion consumed).
  - **"Register the N not registered…"** shows `config scan`'s own report, word for word, then runs `config scan --register`.
- [x] **A registered set is found through the CLI's own documents.** `models list` names no handle on a backend's row, so a backend's `models info` gives its `model_path`, and `models info <that path>` answers with the set's handle and typed facts. Nothing is parsed from a path.
- [x] **A set's details:**
  - the typed size, window and cache, then the record's own lines;
  - **made from**, each step linked where the store lists the parent, inferred and gone said;
  - **made from it**, as the CLI's `made from it` lines name them, each linked;
  - the design's note on why it doesn't run yet;
  - the model's **Rename…** (`models rename`, its backends following) and **Delete all of it…**;
  - `apogee models info <handle>`.
- [x] **The actions by format:**
  - GGUF or MLX not registered: **Register…**;
  - registered: **Use in a new session** and **Remove the backend…**;
  - a pipeline: **New clip with it** and **Make it the default** (`config set-default-video`);
  - a voice model: **Open Voice**;
  - every set: **Show in Finder** and **Delete…**.

  Convert, quantize and check its files are 2i's.
- [x] **Register…** builds `config add-backend <name> --type llamacpp|mlx --model-path <file> [--mmproj-path] [--context-size] [--cache-type]` and shows it as typed:
  - the name is the one `config scan` lists the path under, the CLI's own naming;
  - the window and the cache are left out unless changed (q8_0 is the CLI's default), and an MLX backend takes no cache type;
  - a projector the record names is carried.
- [x] **Sizes in the CLI's own units:** whole KiB and MiB, and GiB to a tenth, each truncated as `format_progress_size` truncates them.
- [x] **The design (canvas version 42):** the drift is settled on both sides; see the decisions. The health check passes all 48 start screens.

**Decisions made while building** (2026-10-21, each recorded for veto):
- **Stored weights has its own view-model, `StoreViewModel`,** beside `ModelsViewModel`, which narrows to the backends. M1's handle-keyed verbs on `ModelsViewModel` stay, and are tested.
- **A registered set's handle is the CLI's answer for its path,** two reads per local backend. A backend outside the store gets no set.
- **Each set's `models info` is read after the table draws** (the item's default), one at a time.
  - It was not measured on the person's own store: a probe there would read real user state.
  - On the scratch store, the reads take well under a second.
- **The drift settled.**
  - **The app took the design's words:** the states "pipeline" and "voice model", the format names, each row's made-from line, each group's count and size, the kicker (`GGUF · Q4_K_M`), the design's notes, and "New clip with it".
  - **The design took two of the app's:** the summary reads "in the model store", since the app can't assume the store is `~/.apogee/models`; and a registered set offers "Use in a new session", the item's own words.
  - **A set's facts are the record's own lines**, after the typed ones, rather than the prototype's composed list.
- **Convert, quantize and Check the files are left to 2i.** The design draws them, and 2i builds them on the jobs core.

**Verified.**
- `scripts/build.sh test`: 323 cases, no Swift warning. They read documents recorded from the installed binary over a scratch store, built from sparse copies of M1's sets and tiny GGUF headers with records (the CLI's own e2e technique; nothing converted or quantized). The store holds:
  - a pulled Llama SafeTensors set, converted to an F16 GGUF (not registered) and quantized to a Q4_K_M one (registered);
  - a Gemma SafeTensors set, and the MLX model converted from it (not registered);
  - a voice model.

  New tests cover:
  - the sets by handle, the registered one through its backend's documents;
  - the states, the fold, `--all`'s consumed marks;
  - made from and made from it, linked;
  - Register…'s name from `config scan` and its flags, left out unless changed (none for MLX), run as typed and read back;
  - register all, asked with the scan's report;
  - deletes with and without `--and-backends`, a backend's removal asked first;
  - rename by the model folder;
  - the sizes;
  - Backends holding only backends, M1's tests carried over.
- **Drawn offscreen over the real binary on that store:** Stored weights with the registered Q4_K_M open (its made-from lines, sizes, actions); the register sheet for the F16 with the CLI's name; Backends with Show its weights.
- Bare `lib/scripts/cicd.sh --test` passed in 7m23s: the CLI's 3,593 tests, none failing, and the app's 323 cases, none failing and none skipped, with no warning.

### 2026-10-21 — `convert-quantize-jobs` (backlog item 2i): the store's long runs as jobs

**Why.** This is the second half of the user's ask of 2026-10-20 ("look at like the safe tensors and then convert them and everything else like you can in the CLI"). 2h gave every stored set a place, but no path reached `models convert` or `models quantize`, and Check its files held the Models place through a re-hash with no Stop.

- [x] **The convert sheet** (`ConvertSheet` over `ConvertForm`) opens from a SafeTensors set's **Convert to GGUF…** and **Convert to MLX…**. It is one command, the CLI's own chain:
  - the precision `-t`: GGUF f16 (the default, left out), bf16, f32, q8_0, auto; MLX 4bit (the default), 3bit, 6bit, 8bit, mxfp4;
  - **Then quantize to** (GGUF) or **Also make, one conversion each** (MLX), as `--register-with` in the CLI's order;
  - **Register what's made** (`--register`), on by default and forced on by a level;
  - **Names begin with** (`--base-name`), and MLX's **Model type** (`--model-type`);
  - the steps listed, each with an estimate labelled "about" (bits per weight over the set's stated bytes), and the names it registers by the CLI's naming (`<base>-F16`, `<base>-Q4KM`, `<base>-4bit`);
  - the command, shown as typed.
- [x] **The quantize sheet** (`QuantizeSheet` over `QuantizeForm`) opens from an unquantized GGUF's **Quantize…**. A GGUF is unquantized by the precision its row states, else by the level its file is named with.
  - The level is Q4_K_M by default (left out), with estimates.
  - **Register it**, and its name: `<base>-<level>`, following the level until typed.
  - `models quantize` registers nothing, so the job then runs `config add-backend <name> --type llamacpp --model-path <the new file>`. The new file comes from the read-back's `models info` of the set that landed. A refusal leaves the GGUF made and is said in the CLI's words.
- [x] **Check the files** is `models repair <handle>` as a job, from every set under Stored weights and from a backend's More menu. `ModelsViewModel.repair` hands the check to the jobs core and no longer holds the place.
- [x] **The Jobs tab** grows from 1i's Downloads (`DownloadsViewModel`), and holds pulls, conversions, quantizations and checks. Until G18:
  - each step ticks as the sets it makes land in `models list --all`, read again as the verb speaks (at most every two seconds) and at its end;
  - a registration ticks when the run ends well;
  - the running step shows how long it has run, with no percent;
  - the CLI's busy line and text show as said, and decide nothing;
  - Stop is the interrupt: the sets already made stay;
  - a resume command the CLI names runs as typed (1i).
- [x] **At the end:** the CLI's own last words (a check's result is its last line, G20's fallback), the store read back, and **Show the weights**, which opens the first set it made under Stored weights.
- [x] **The design:** no change. The sheets and the Jobs card take the prototype's words (the boards `ScreenModelsConvert` and `ScreenModelsDownloads`, "Models · jobs"), so the canvas stays at version 42. The health check passes all 48 start screens.

**Decisions made while building** (2026-10-21, each recorded for veto):
- **The sheets build the CLI's own chain:** one `models convert … --register-with …` (the item's decision). Only quantize's registration is the app's second command, because the verb has none.
- **Ticks are counted, never matched.** The k-th set to land ticks the k-th step that makes one, in the order the CLI makes them; nothing is read from a set's name to decide which step it was.
- **Estimates come from bits per weight over the stated bytes, said "about"** (the item's default). Where no size is stated, there is no estimate.
- **The register names on the convert sheet** are the CLI's documented naming (`models_pull.h`: the level without its underscores), shown and never passed. The CLI names them itself.
- **Check the files leaves the one-shot path for a job** (the item's default). Its result is the exit and the last line.
- **The quantize sheet offers Q2_K to Q8_0,** as the design does. The CLI's `-t F16` is a console line.

**Verified.**
- `scripts/build.sh test`: 331 cases, no Swift warning. New tests cover:
  - the convert form's argv matrix (GGUF and MLX, precision, levels, register, base name, model type), each flag pinned to the binary's own `--help` text, recorded as `models-convert-help.txt` and `models-quantize-help.txt`;
  - the steps, names and estimates;
  - the quantize form, with and without its registration;
  - the base name rule;
  - supervised runs over scripted jobs and read-backs:
    - a conversion's steps ticking as sets land, and Show the weights;
    - Stop keeping what landed, and the CLI's resume command run as typed;
    - a quantization registering from the read-back, and a refused registration said;
    - a check passing and failing;
  - Stored weights opening the sheets by format and handing the jobs on.

  Nothing converts: the standing rule.
- **Drawn offscreen over the real binary on 2h's scratch store:** the convert sheet for the Llama SafeTensors set, and the quantize sheet for its F16. No job was started on real weights; a real conversion through the app is the user's run.
- Bare `lib/scripts/cicd.sh --test` passed in 7m28s: the CLI's 3,593 tests, none failing, and the app's 331 cases, none failing and none skipped, with no warning.

### 2026-10-21 — `store-commands-the-cli-takes` (maintenance item M2): every store command one the binary takes

**Why.** The user's run of the built app on 2026-10-21 met the binary's refusals from the Models place:
- an MLX conversion of 8bit then 4bit: `with --mlx, --register-with names every precision to convert -- drop --type, or name it in the list`;
- a rename of the MLX backend `GPT-OSS-20B-mixed_4_8`: `no model named 'GPT-OSS-20B-mixed_4_8' -- name it as its backends share it …, or by its stored directory`.

The convert sheet wrote `-t 8bit --register-with 4bit`, where since the CLI's M16 `--register-with` names every MLX precision. The same form sent a GGUF precision other than f16 with Register, which the CLI refuses because registering and quantizing start from the F16. And the Backends tab's Rename… always ran `models rename`, which takes a GGUF family or a stored folder, never a backend's own name. 2i had checked each flag against `--help`, which names flags and not the rules between them, and its tests pinned the refused commands.

- [x] **The convert sheet builds only what the CLI takes** (`ConvertForm`).
  - With `--mlx` and further precisions, `--register-with <written>,<rest…>` and no `-t`, in the order the CLI converts and names them.
  - A GGUF at another precision is made on its own. Choosing one clears Register and the levels, and the sheet says why where the levels were. Turning Register on, or choosing a level, puts f16 back.
- [x] **Rename is two acts** (`ModelsViewModel.Renaming`). **Rename the backend…**, on every backend, runs `config rename-backend`: the backend and every reference to it, the store left alone. **Rename the model…** runs `models rename`, offered only where the binary completes the row's family name: `__complete models rename ""`, read with the list. The sheet says which act it is.
- [x] **The bug is a fixture.** `scripts/refresh-store-commands-fixture.sh` records the binary's verdict on every command the convert and quantize sheets can build: 92, each run in a throwaway home of its own against a set that does not exist, so nothing converts. It also records the rename's listing and completion from a sandbox holding a GGUF family and an MLX model with a mixed recipe, as the user's is. `StoreCommandsTests` fails on a sheet command the binary refuses, and on one it was never asked, naming the line to add.
- [x] **Previews:** both rename acts and the completion as recorded (ADR 0004).

**Decisions made while building** (2026-10-21, each recorded for veto):
- **The GGUF sheet ties precision to Register and levels**, the item's default: the sheet never offers a command the CLI refuses.
- **Rename the backend is offered on every backend, cloud ones included,** the item's default: `config rename-backend` takes any.
- **The verdicts are recorded by a script** beside the parity fixture's, the item's default.
- **A family is named from the level its listing states, and confirmed by the binary's list.** A GGUF whose listing states no level, because its header cannot be read, is renamed as a backend only. That is conservative, and Stored weights still renames its folder. The recorded sandbox's GGUF is such a placeholder, so the family case is pinned on the listing `ModelsViewModelTests` holds, with the binary's verdict on the command recorded.
- **A 2i test raced its own reads.** `storeOpensTheSheets` waited for the sets and then checked what each set's `models info` says, which is read after them. The first full run failed it. It now waits for the reads it checks.
- **The schemes' `codeCoverageEnabled = "NO"` was put back** in `Apogee.xcscheme` and `PresentationReview.xcscheme`, the user's call, after Xcode re-saved them without it.

**Verified.**
- The `PresentationModels` scheme's own tests: 36 of 36.
- The recorded verdicts: the 89 commands the sheets build or the renames use are taken. The three refusals are the user's two and the latent GGUF one, kept as recorded evidence.
- `check-previews` finds nothing.
- Bare `lib/scripts/cicd.sh --test`: the CLI's 3,610 tests passed. The app's first run failed the 2i race above, at 340 of 341. Once that test waited for its reads, `cicd.sh --app darwin --test` passed 341 of 341, with no Swift warning, the CLI's tree unchanged in between.

**Not done:** a convert button on a set no converter takes, such as a diffusion model or a draft head. That is M3's, once the CLI's M20 states which conversions a set takes.

### 2026-10-21 — `convert-offers-what-the-set-takes` (maintenance item M3): Convert follows what the CLI says a set takes

**Why.** The same run as M2: Stored weights offered **Convert to GGUF…** and **Convert to MLX…** on every SafeTensors set. That included the user's `Wan-AI--Wan2.2-TI2V-5B`, a diffusion transformer no converter takes, whose MLX conversion ran three seconds and failed in mlx-lm's words, and their four Assistant draft heads. The app rightly decides nothing about weights. The CLI's M20 now states the fact as `models info`'s `data.converts_to`.

- [x] **`ModelInfo`'s `Facts` reads `convertsTo`.** It is `nil` where the document does not say: another format, or a binary before M20.
- [x] **Stored weights offers the conversions the set takes** (`StoreViewModel.converts(_:mlx:)`), and `askToConvert` opens no sheet around the view. A set that takes none shows no convert action and no advice to convert. Its facts carry the CLI's own `format:` line saying why. Against a binary before M20, both are offered, and the CLI's refusal stays the answer.
- [x] **Recorded:** `models list` (plain and `--all`) and `models info` for each of the three, from the binary that ships M20, over a sandbox holding the user's three kinds of set: the Wan transformer, the 12B draft head and a Llama snapshot. The sandbox's home is written `/Users/someone/.apogee`, as 2h's store fixtures are.
- [x] **Previews:** a diffusion model and a draft head, each with no convert action, over those documents (ADR 0004).

**Decisions made while building** (2026-10-21, each recorded for veto):
- **No convert buttons, rather than greyed-out ones,** for a set that takes no conversion, the item's default. The CLI's `format:` line in its facts says why.
- **The SafeTensors advice ("convert them to GGUF … or to MLX") is withheld** for such a set too, since it would say the opposite of the facts beside it.
- **The draft head's preview says its base by its width**, as the recording does: the sandbox held no base model, and the preview is named for what it shows.

**Verified.**
- The `PresentationModels` scheme's own tests: 37 of 37. The new case covers no conversion and no sheet for the Wan set and the draft head, the CLI's words in the facts, both for the Llama snapshot, and both again over 2h's older document.
- `check-previews` finds nothing.
- Bare `lib/scripts/cicd.sh --test`: green. The CLI's 3,614 tests passed, and the app's 342 cases, with no Swift warning.

**For the user:** the installed `apogee` predates M20, so until it is reinstalled (`make install`) the app offers both conversions as before, and the CLI's own refusal answers.

### 2026-11-28 — `update` is a carve-out, as the shell's row is (from CLI-64a)

**Why.** The CLI's 64a adds `apogee update`, which replaces the running binary and repairs the install it stands on, and carves it out of the full-screen shell (`tui_parity.cpp`'s `kRefusals`). The app's parity table is held to that set (`ParityTests.refusalSetIsTheExecLines` reads it) and to the binary's command words, so the day the CLI gained `update` the app's suite would fail until it was classified.

- [x] **The row.** `ParityTable` gains `CommandPlace("update", .carvedOut(...))` after `uninstall`: "replaces the binary the app runs and repairs the install it stands on -- the app never updates the binary it runs; run it at a prompt, with the app closed". The console refuses it by that reason, as every carve-out.
- [x] **The words.** `tests/presentation/shell/Fixtures/command-words.txt` refreshed by `scripts/refresh-parity-fixture.sh` against the branch's build-tree binary (`apogee 0.2.2`, `7d252ec1`) under `env -i` with a scratch home: 31 words, `update` the new one.

Decisions (2026-11-28), for veto: **a carve-out, not a place.** The app drives the binary it found and never replaces it, as it never uninstalls it; the person updates at a prompt.

**Verified.** Red first: with the fixture refreshed and no row, five `ParityTests` cases failed on `update` (the places law, the refusal set read from `tui_parity.cpp`, the law's teeth). With the row, the census pinned at five carve-outs and the refusal order at `… reset, uninstall, update`, the `PresentationShellTests` bundle passed whole.

The whole suite, on the same tree with only the real-binary pass skipped (it runs the installed binary): **1,400 of 1,400** passed by the result bundle's count, no Swift warning.

**Not done.** CI's macOS row, which runs on the release pull request.

### 2026-11-30 — `devices` and `apps` have their places, and their `pair` verbs are refused (from CLI-59a, 59f, 59g)

**Why.** The CLI's v0.2.3 adds `apogee devices` (59a) and `apogee apps` (59f), and its shell's exec line refuses `devices pair` and `apps pair`, whose code or token is a live credential said once at a prompt (`tui_parity.cpp`'s `kRefusals`); 59g adds the hidden `__capabilities`. v0.2.3's pull-request run (#14) failed `ParityTests.refusalSetIsTheExecLines` on the macOS row: the app's refusals lacked the two `pair` verbs.

- [x] **The rows.** `ParityTable` gains `devices` and `apps` as console commands (list, revoke, and `apps scope`, run there as typed) and `__capabilities` as plumbing.
- [x] **The refusals.** `devices pair` and `apps pair`, after the `$EDITOR` verbs, each in the app's own words: "mints a live pairing code[, or an app's token], said once -- run it at the server's own prompt".
- [x] **The words.** `tests/presentation/shell/Fixtures/command-words.txt` refreshed by `scripts/refresh-parity-fixture.sh` against the branch's build-tree binary (`apogee 0.2.3`, `417943c7`) under `env -i` with a scratch home: 33 words, `apps` and `devices` the new ones.

Decisions (2026-11-30), for veto: **console commands, not screens or carve-outs.** Listing, scoping and revoking read and change the server Mac's registry and run in the console as typed; the server window that will show them is darwin 10a–10b (v0.2.4). Pairing alone is refused, as the shell refuses it. *Amended 2026-12-08 by [10d](#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window): both are now that window's screens; the console still runs their verbs and still refuses pairing.*

**Verified.** Red first: CI's run failed the exec-line case; with the rows and no refreshed fixture, five more `ParityTests` cases failed by name (the places law on `devices` and `apps`, the census, the refusal order). With the fixture and the census pinned at four console commands and four plumbing rows, `PresentationShellTests` passed 34 of 34, and `PresentationConsoleTests` with `ArchitectureLayeringTests` (which reads the fixture) 106 of 106. The whole suite was not run locally (its real-binary pass drives the installed binary); CI's macOS row runs it.

## Milestone D — MLX kinds in the app

**Goal.** The app follows the CLI's MLX-for-every-kind track (its 53e–53m, from the 2026-10-21 spike the user asked for). That track makes MLX directories of six kinds (`chat`, `vision`, `embedding`, `drafter`, `video`, `voice`), and adds an MLX engine for clips and voice, and drafters for Gemma 4. The app shows what each set is and offers only what runs it, and its sheets say which engine and converter a run uses. ADR 0003's parity holds: what the CLI does, the app does.

### 2026-10-22 — `mlx-kinds-in-stored-weights` (backlog item 3a): each MLX set says its kind

**Why.** Stored weights read every MLX set as a chat model's weights:
- **Register…** opened the same `config add-backend --type mlx` form for any of them.
- **Use in a new session** was offered on any MLX backend.
- The convert sheet said nothing of which converter would run.

Since the CLI's 53e, each set's record says its kind, and `models info` and `models list` state it.

- [x] **The reads.**
  - `ModelRow.mlxKind` and `ModelInfo.Facts.kind` carry the kind through the business `MLXKind` type: the six words, and any other word kept as written. `ModelRow.kind` already names where a backend runs, hence `mlxKind`.
  - `ModelInfo.Facts` also gains `mlxConversion` (`towers`, `converter`, `text_only`) and `vectorWidth`.
  - A document with no kind, from a binary before the CLI's 53e, reads as before: every MLX set is a chat model's.
- [x] **The kind is said beside the format** (`MLX · vision`) in the table and the details' header. `StoreViewModel.actions(_:)` lists what each set offers:
  - `chat` and `vision` register as before, and a vision set says it reads images;
  - `embedding` registers as an `mlx` entry (`config add-backend --type mlx`, as `config scan --register` does), and the registered set offers **Use for embeddings** (`config set-default-embedding`);
  - `drafter` draws **Pair with its base…** disabled, with a tooltip and an advice line giving the CLI's `config set-backend <base> --draft <path>`. Pairing is 3b's (`Action.pairWithBase`);
  - `video` offers **New clip with it** and **Make it the default** (53l takes an MLX video model as the default);
  - `voice` offers **Open Voice**;
  - an unknown kind offers only **Delete…**, plus **Remove the backend…** if one was registered by hand.

  Register all counts only chat, vision and embedding, as the binary does. The Backends tab offers **Use in a new session** only on an entry that chats.
- [x] **The convert sheet follows the converter the CLI names** (`mlx_conversion.converter`).
  - A towered set says its towers are kept through mlx-vlm and offers **Text only** (`--text-only`), which it passes whenever `text_only` says only mlx-lm's build is offered.
  - Draft heads, Wan sets, voice models and any converter word the app does not know get none of `--register`, `--register-with`, `--text-only` or `--model-type`, all of which the CLI refuses there.
  - Defaults follow the CLI's: bf16 for a drafter or a voice model, 4-bit otherwise. Wan offers only 4-bit and 8-bit.
  - A voice-format set is offered **Convert to MLX…** where `converts_to` says `mlx`. M3 had kept conversions to SafeTensors sets.
- [x] **Recorded from the binary that ships the CLI's 53e–53m**, over three sandbox homes in scratch (the home written `/Users/someone/.apogee`; nothing read `~/.apogee`):
  - one MLX directory of each kind, plus one recorded `music`, before and after `config scan --register`;
  - a Python environment holding only the files the CLI reads to choose a converter.

  That gave 26 documents in `tests/business/reads/Fixtures/` (`store-list-kinds*`, `store-info-kind-*`, `store-info-kinds-*`, `store-list-routes`, `store-info-route-*`, `config-scan-kinds*`, `models-status-kinds-registered`).
  - `store-route-verdicts.txt` holds the binary's refusals of the four flags on a draft head, a Wan set and a voice model.
  - `store-command-verdicts.txt` gains 71 commands, all taken. Its 92 earlier verdicts came back unchanged.
- [x] **Previews:** 22 new previews (20 in Stored weights, 2 in Backends) over those documents, 25 of them embedded byte for byte (ADR 0004). The layer cards name `MLXKind`.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open call's default, taken:** the kind is a word beside the format, `MLX · chat` included when the binary says so. Nothing the CLI lists is hidden.
- **Registering an embedding set does not also point the embedding role.** **Use for embeddings** is its own act, since chaining them would silently move an existing role and drop collections built with the old one back to text-only search.
- **Roles needed no change.** The role verbs take any backend, and Roles already lists every backend for every role.
- **A drafter's pairing is drawn but disabled** until 3b, saying the CLI's command, rather than hidden.
- **An unknown kind is read strictly:** only its details and its delete, with no "Check the files" or "Show in Finder".
- **`wan_layout` is not parsed.** The CLI's own `diffusion:` line in the facts already says it.

**Verified.**
- 17 new cases: `rowsCarryTheirKind`, `kindsAndWhatRunsThem` and `factsOfTheKinds`, then:

  | Suite | Cases |
  |---|---|
  | `StoreKinds` | `eachKindSaid`, `eachKindsActions`, `embeddingRegistersForTheRole`, `visionReadsImages`, `drafterPairsLater`, `videoAndVoice`, `olderBinaryReadsAsToday` |
  | `ConvertRoutes` | `toweredKeepsItsTowers`, `onlyTextOnly`, `registeringRoutes`, `noRegistrationWhereNoBackendRuns`, `voiceConvertsToMLX` |
  | `StoreCommands` | `routesNoBackendRuns` |
  | `ModelsViewModel` | `embeddingEntryForTheRole` |

  `convertCommandsTaken` now covers every converter and Text only.
- The `PresentationModels` scheme passed 51 of 51, and `BusinessReadsTests` 34 of 34.
- `check-previews` finds nothing. The layering check's 25 cases pass.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,839 tests and the macOS app's 359 cases passed, with no Swift warning.

**Not done:**
- Sessions, Suites, Settings and Training still list every backend whatever its kind, so an embedding entry can be offered there as a chat backend. The CLI refuses the chat.
- The Backends table does not show the kind; the document scoped it to Stored weights.

### 2026-10-22 — `mlx-engines-and-drafters` (backlog item 3b): engines and drafters in the app

**Why.** Three of the CLI's items changed how something runs rather than what is stored:
- a drafter pairs with its MLX base (53i);
- `video generate` gains an MLX engine (53l);
- `voice say` gains one too (53m).

The app had no draft field on a backend. Its clip and say sheets built their commands with no engine, and its records read none. Since 53m, once the user's Kokoro is converted, a bare `voice say` is refused because two voice models stand, and the Voice page ran exactly that.

- [x] **Drafters.**
  - **Pair with its base…** works on a drafter in Stored weights. Its sheet offers only the backends the binary's own completion offers for it. It runs `config set-backend <base> --draft <drafter path>` and reads the result back. With no base registered, it says so and offers nothing.
  - A paired drafter says whose draft it is and offers **Unpair from <backend>**.
  - A backend's details have a Drafter section in the CLI's own words, with **Unpair** (`--draft ""`).
  - The draft is read from the backend's `models info` `draft:` line (`BackendDraft`). The Backends tab re-reads when shown, so a pairing made in Stored weights appears there.
- [x] **The clip sheet.**
  - Its model field is a picker: the default, each stored video model, or another.
  - A line says which engine the run uses, from the chosen model's kind.
  - `-m` and `--engine` are passed only where one folder holds both a pipeline and its MLX conversion, since the binary refuses `-m <folder>` then.
  - The default is read with `config get models.default_video`. With none set, the sheet says the CLI will refuse.
- [x] **The say sheet.**
  - When the store holds more than one voice model, a picker appears, PyTorch first. The command passes `-m <handle>`, and `--engine` where Kokoro sits beside its MLX build.
  - With one voice model the command is the bare one, as before.
- [x] **The pages.** A clip's and a speech's page say the record's engine and its MLX versions when the record states one. A record with no `engine` is PyTorch and reads exactly as before (`MediaEngine`, read additively by `ClipRecord` and `SpeechRecord`). An MLX clip's first fact is labelled "Model", not "Pipeline".
- [x] **Recorded from the branch's binary, nothing hand-written,** over sandbox homes in scratch, the home written `/Users/someone/.apogee`:
  - `drafts-*`: the list, the drafter's and the backend's infos before and after pairing, the three completions, and the pair and unpair output.
  - `media-*`: the list, both voice models' infos, and the default video set and unset.
  - Four real records (`clip-torch`, `clip-mlx`, `speech-torch`, `speech-mlx`), written by the binary over the CLI's own stub runtimes and a stub ffmpeg, as `cli.video_lifecycle` sets them up.
  - `engine-command-verdicts.txt`: 21 commands, 13 taken and 8 refused as evidence. The refusals include the bare `voice say` naming both models, `-m <folder>` over two models, and the wrong `--engine`.
  - `drafter-pairing-verdicts.txt`: 5 commands. Pairing by path, pairing by handle and the clear are taken. A 3840-wide base and an mlx-lm `chat` base are refused.
  - The 163 store-command verdicts came back unchanged.
- [x] **Previews.** 18 new previews, and 3a's drafter preview renamed. The embedded documents are byte-identical to the fixtures. `PresentationVideo` now depends on `BusinessReads` and `DataProtocol`, added to the project by hand with no re-sort. Its runner is a settable `reader`, as `DownloadsViewModel`'s is.

**Decisions made while building** (2026-10-22, each recorded for veto):
- **The open call's default, taken:** the engine is shown, not chosen, except where one folder holds both. Then the sheet offers the choice, PyTorch first, and names the set's handle with `-m`.
- **The pairing passes the drafter's path,** as the CLI's own `models info` suggests. Completion only chooses which bases to offer, and both forms are recorded as taken.
- **Unpair is offered from the drafter too,** beyond the document. It runs the same command, held to the same verdicts.
- **The clip sheet's picker shows on older binaries too,** wherever the store lists a video model. The commands for the same picks are unchanged.

**Verified.**
- 24 new cases:

  | Suite | Cases |
  |---|---|
  | `Engines` | 6 |
  | `VideoEngines` | 8 |
  | `VoiceEngines` | 4 |
  | `DrafterPairing` | 6 |

  3a's `drafterPairsLater` became `drafterPairs`.
- The bundles touched all passed:

  | Bundle | Passed |
  |---|---|
  | `BusinessMediaTests` | 15 of 15 |
  | `PresentationModelsTests` | 57 of 57 |
  | `PresentationVideoTests` | 13 of 13 |
  | `PresentationVoiceTests` | 8 of 8 |
  | `PresentationAppTests` | 3 of 3 |
  | the layering check | 25 of 25 |

- `check-previews` finds nothing in models, video, voice or app.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,839 tests and the macOS app's 383 cases passed, with no Swift warning.

**Not done:**
- `video compose`, and the engine on Run again, are untouched. The CLI replays a record's engine itself.
- The Backends table does not mark a paired backend, and a drafter cannot yet be paired from the backend's side.
- There is no preview of a pairing that can no longer draft, since no recording of that state exists.

### 2026-10-26 — `chat-choices-follow-kind` (maintenance item M4): only backends that chat are offered to chat

**Why.** Since the CLI's 53h, `config scan --register` registers an `embedding`-kind MLX directory as an `mlx` entry, which never chats: its chat, stream and complete refuse before anything starts. An `mlx` entry over a drafter, video or voice directory chats no better. Since 53e each such row in `models list` carries its `kind`, and 3a's Use in a new session already asked it. Every other place that picked a backend to chat with or to train still offered them all. Over 3a's recorded registered kinds, each such place failed first:
- **the session settings sheet's Configured picker** (also opened by `/model` and ⇧⌘M) and **the execute door's Model**, both offering `["(not configured)", "EmbeddingGemma-300M-bf16", "Gemma4-E4B-4bit", "Qwen3-8B-4bit"]`;
- **Training's Synthesize Teacher,** which opened on the embedding entry, first in the list;
- **adapter promote's Judge and Onto,** writing `--judge EmbeddingGemma-300M-bf16`;
- **Models › Roles' chat row,** the app's only choice of a default chat backend. The CLI takes `config set-default` on an embedding entry, and the chat role then points at a backend whose every chat is refused.

- [x] **One answer to "does this row chat":** `ModelRow.chats` (`business/reads/Models.swift`), from the row's MLX kind. `chat` and `vision` chat. `embedding`, `drafter`, `video`, `voice` and any kind word the app doesn't know don't. A row with no kind chats as before. `ModelRow.chatBackends(_:)` returns the configured backends that chat, in list order.
- [x] **Every chat and train picker asks it.** The settings sheet, the execute door, Synthesize's Teacher, adapter promote's Judge and Onto, and the Roles chat row (`ModelsViewModel.choices(for:)`) all ask it. A chat role already on an entry that can't chat stays in its own picker, shown as it stands.
- [x] **The places that show backends keep every entry:** the Backends tab, Stored weights, Roles' other five rows (the embedding role still offering the embedding entry), and Settings › Backends & keys.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** a picker doesn't explain an entry it leaves out; its place is the Backends tab.
- **The Roles chat row narrows, while Roles still shows every entry.** The two criteria read as offering and showing: the chat role's picker is a place that offers a backend to chat with.
- **Sessions' two pickers drop the stored weights' placeholder `(not configured)`,** which they offered whenever the store held unregistered sets, over lists from before the CLI's 53e too. It is no backend, and every other picker already left it out. That is the one place an older binary's lists don't get exactly what they got before.
- **A kind word the app doesn't know doesn't chat,** as 3a reads it.
- **Kept, by what the verb does:**
  - **Training's other inputs:** the run's Student, a stored set; merge mode's free-text name; the regimes, pipelines and cycle, which offer no backend.
  - **Suites and the suite chooser,** which offer suites the CLI resolves.
  - **Pair with its base…,** from the binary's completion.
  - **The clip, voice and compose model pickers,** which offer their own kinds.
  - **The free-text model fields.**
  - **The console's completion.**

  Settings never had a default-chat picker; the document's row for it was the Roles chat row.

**Verified.**
- **Recorded** from the branch's binary over a sandbox home with tiny fake MLX directories, each recording repeated byte-identical, the home written `/Users/someone`:
  - `store-list-kinds-by-hand.json`: `mlx` entries over a drafter, a video model, a voice model and an unknown kind, written into the config by hand, since `config add-backend` refuses all four even with `--force`;
  - `store-list-chat-on-embedding.json` and `models-status-chat-on-embedding.json`: the chat role pointed at the embedding entry.
- **21 new cases:**
  - `RowsThatChatTests` (4), `SessionChatChoicesTests` (5), `TrainingChatChoicesTests` (6) and `RolesChatChoicesTests` (4);
  - `BackendsKeepEveryEntryTests` and `SettingsBackendsKeepEveryEntryTests`, one each;
  - each picker's older-binary case among them.
- **Repeat runs:**
  - over 10 iterations: `PresentationModels` 840 of 840, `PresentationSessions` 710 of 710, the training choices 60 of 60;
  - `PresentationSession` 76 of 76, `PresentationSettings` 25 of 25 and `BusinessReadsTests` 65 of 65.

  The layering check passed 25 of 25, and `check-previews` finds nothing in session, sessions, training, models or settings.
- **Six new previews:** the settings sheet, the execute door, Synthesize and adapter promote over the registered kinds; Roles' narrowed chat row; and a chat role already on the embedding entry.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 801 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- **A CLI gap:** `config set-default <embedding entry>` exits 0 and makes it the chat role, while a voice entry is refused ("cannot take a role").

### 2026-10-26 — `backends-say-kind-and-drafter` (maintenance item M5): the Backends table says each entry's kind and drafter

**Why.** 3a said an MLX set's kind in Stored weights. 3b paired a drafter from the drafter's side and showed a backend's drafter in its details, with Unpair. Its record left three gaps on the Backends side, each reproduced as a failing test first:
- **No kind or drafter in the table.** A person scanning their backends couldn't see which ones embed or draft.
- **No pairing from the base.** Someone looking at the model they wanted to speed up had to find its drafter in Stored weights.
- **No "cannot draft" state.** It was never recorded, so a drafter deleted, or a base converted again as mlx-lm's `chat` build, showed only as the CLI's refusal.

Probed on the branch's binary over sandbox homes with tiny fake MLX directories (a vision base, the drafters that pair with it, and a 12B base with its own):
- **`models list` doesn't say a pairing:** it is byte-identical before and after. The base's `models info` states it in its `draft:` and `drafter:` lines.
- **`__complete config set-backend <base> --draft ""`** answers exactly the drafters that pair: the E4B's assistant for the E4B, the 12B's own for the 12B, nothing for mlx-lm's Qwen3, and nothing once the drafter is deleted.
- **With the drafter deleted:**
  - the draft line reads `<path> -- cannot draft beside it: there is no drafter at <path> -- 'apogee models convert <a draft head> --mlx' makes one`;
  - the list row's state becomes `draft`;
  - `check` warns with the remedy `apogee config set-backend <base> --draft ""`;
  - a chat refuses in the same words.
- **A base converted again as mlx-lm's build** refuses with "…is mlx-lm's build (kind chat, recorded)…".

- [x] **The table says an `mlx` entry's kind,** `MLX · vision` over its precision, as Stored weights says it. Every other row is unchanged.
- [x] **A paired base is marked.** A small drafter glyph after its name carries the tooltip "Drafter: <its handle, or its path once the store no longer lists it> -- <the CLI's words>". The glyph turns the warning colour when the drafter can't draft. Each `mlx` entry's `models info` is read with the list, as 3b's `BackendDraft` reads it, and only when the list states kinds.
- [x] **Pair a drafter… from the base's details** (`PairDrafterSheet`), on a `vision` entry with none paired. It offers exactly what the binary's completion offers, then runs `config set-backend <base> --draft <drafter path>` and reads back. 3b's `BackendDraft` and Unpair are reused.
- [x] **A pairing that can no longer draft is drawn in the CLI's words,** from its "cannot draft beside it:" phrase (`BackendDraft.refusal`), as a warning section in the details.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** a small drafter glyph with the drafter's name in its tooltip, rather than a column of its own.
- **The kind cell is two lines** in the existing 110-pt column, the precision truncated with its full text in the tooltip.
- **An older binary's table costs no extra reads.** Drafters are read only when the list states kinds, and a failed read leaves that backend unmarked.
- **Pair a drafter… is offered only with none paired.** Replacing a pairing means Unpair first, since no verdict exists for replacing one.
- **The sheet's "none offered" line is the app's own,** since the completion prints nothing when no drafter pairs.

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, the home written `/Users/someone`, a second run byte-identical: 18 documents in `tests/business/reads/Fixtures/`.
  - **The pairing:** `base-pair-*`, the list, each base's completion and `models info` paired and not.
  - **The drafter deleted:** `draft-gone-*`, its list, info, `check` and chat refusal.
  - **The base converted again:** `draft-rebuilt-*`, its list, info, `check` and chat refusal.

  The rebuilt homes needed a placeholder Python environment with an `mlx_lm` marker, so the CLI's checks reach the draft rung. `drafter-pairing-verdicts.txt` gains two lines:
  - the 12B pairing, taken;
  - the E4B paired with the 12B's drafter, refused: "…drafts for a 3840-wide gemma4 model… is a 2560-wide gemma4 model -- a drafter runs only beside a base of its family and width".
- **9 new cases** in `BackendsKindAndDrafterTests`:
  - `tableSaysEachKind` and `pairedBaseMarked`;
  - `pairFromTheBase`, `pairFromTheBaseHeldToVerdicts`, `pairsAndReadsBack` and `noDrafterOffered`;
  - `drafterGone` and `baseRebuiltAsChat`;
  - `olderBinaryKeepsTodaysTable`, which held before and after.
- **Repeat runs:** `PresentationModels` passed 930 of 930 over 10 iterations. The layering check passed 25 of 25, and `check-previews` finds nothing in models.
- **9 new previews:**
  - the table with kinds and a paired mark;
  - the base's details with Pair a drafter…;
  - the sheet's offered drafters, and none offered;
  - the deleted drafter, in the table and the details;
  - the rebuilt base;
  - the glyph;
  - an older binary's table.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 810 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- Use in a new session is still offered on a base whose drafter can't draft, as before.
- **CLI gaps:**
  - `models list` names no pairing, costing a `models info` per `mlx` entry on each refresh;
  - the completion gives no reason when nothing pairs;
  - `chat -m <backend>` refuses with every backend's problem, not only the named one's.

---

## Milestone E — The audit's GUI findings

**Goal.** The app does what it says. The CLI/GUI audit of 2026-10-22 (the user's call: a very thorough bug and feature-disparity audit over both applications, every issue a v0.2.0 item in its queue) ran 14 dimensions with probes against the branch binary and a three-lens adversarial panel per finding. 68 of the 111 surviving findings were the GUI's: 37 bugs, 27 disparities and 4 doc drift, 11 of them high. Track 4 groups them into twelve items:
- the session's lifecycle and honesty (4a, 4b);
- the children's supervision (4c);
- rendering (4d);
- the store's jobs (4e) and the media studio (4f);
- the console and every argv (4g);
- the parity screens' correctness (4h);
- the verbs still unreached (4i, 4j, 4k);
- the docs and the contract board (4l).

The CLI's 43 are its track 55 ([CLI Milestone AR](../cli/MILESTONES.md#milestone-ar--the-audits-cli-findings)). Every fix stays a machine-mode client of the binary, tested hermetically.

### 2026-10-25 — `private-sessions-survive` (backlog item 4a): private sessions survive navigation, stop and quit

**Why.** The audit found three high-severity breaks in the session lifecycle; three hunters found the first independently. Each still reproduced on today's source, as a failing test first:
- **Leaving Sessions wiped a private conversation.** `leftView` paused the live session unconditionally. A `--private` session has no chat id to resume by, so the return started an empty one; the CLI refuses `--private --resume`.
- **⌘Q never finished the shutdown.** The app had no delegate, only the window's `onDisappear` task, which nothing waited on. The stop escalation and the private fallback's `chats delete` never ran. A window reopened inside the 5-second grace started a second child beside the first.
- **A stop during a launch did nothing.** `session` was set only after `locateBinary` returned, so a stop, pause or switch in that window missed it, and the child spawned moments later ran unsupervised.

- [x] **A private conversation stays live when its place is left.** `isLostIfEnded` names a session that can't come back: `--private`, no chat id, a turn sent, its child not ended. `leftView` never pauses one, so it stays the one live child. Switching away from it, or opening a new session, asks first, in the dialog "Stop the turn and switch?" uses: "This private conversation can't be reopened", with **End it and switch** or **Keep it running**. Ordinary sessions still pause on leave.
- [x] **Quit waits for the sessions.** `AppDelegate` (`app/Views/AppDelegate.swift`, through `@NSApplicationDelegateAdaptor`, now the owner of `AppViewModel`) asks `Termination` (`app/ViewModels/Termination.swift`, AppKit-free). It answers `.terminateLater` while a child is live or launching, or a private session's delete is still to run.
  - `SessionLibraryViewModel.quit()` stops new starts, ends the open session (joining a close already in flight), runs the delete, and only then replies.
  - The child is waited for at most `SessionViewModel.grace` (5 s) on an injectable clock, then given up. A run-loop backstop at 15 s replies even when the main actor can't run.
  - Each step is written to the system log (subsystem `com.quantumcompiler.apogee`, category `quit`).
- [x] **A reopened window waits for the close in flight.** `start(inView:)` joins it first, so no second child starts during the grace.
- [x] **A launch can be called off.**
  - Each launch has a number. A stop or pause calls it off, and a newer launch supersedes it.
  - After `locateBinary` returns, a launch opens its child only if it is still current. That open is synchronous on the main actor, so no stop lands between the check and the spawn: the late child is never made.
  - A pause during a launch now pauses. `shutDown()` is final and joinable, so a settings restart can't relaunch after a stop.
  - `switchTo`, delete and start go through one `replace()`, which closes what is open before making the next.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The defaults, taken:** a private session stays live when its place is left, and a switch away asks; quit waits at most the 5-second grace per session.
- **A child still alive at 5 s** gets its escalation's SIGTERM, but the SIGKILL step at 7 s doesn't run once the app has exited. A bound of grace + 2 s would guarantee the kill.
- **An empty private session** (no turn sent) has nothing to lose: it pauses on leave, and a switch asks nothing.
- **A private conversation with a turn running** asks the private question, whose message says the turn stops too.
- **Closing the window and ⌘Q end a private conversation without asking.** The criterion's "never without the person's say" is navigation's.
- **The `--no-recall` fallback's private session** is resumable by its chat id, so it keeps pause-on-leave.
- **Nothing starts while the window is closed or the app is quitting.** That also stops ⌘N with the window closed from starting a child no window shows.
- **The backstop** isn't in the document. A scratch AppKit probe showed `.terminateLater` services the main actor only when the quit comes from the event loop (⌘Q, the Dock, a logout). Asked from inside a main-queue job, the shutdown could never run and quit would hang. Nothing in the app quits that way today.

**Verified.**
- 28 new cases: `SessionLaunchTests` (4), `SessionLifecycleTests` (17) and `TerminationTests` (7). Among them:
  - `leaveAndReturn`, `leaveMidTurn` and `switchAsks`: the private conversation kept;
  - `stopWhileLocating`, `pauseWhileLocating`, `switchWhileLocating`, `returnAndOpenAtOnce`, `twoSwitchesAtOnce`, `restartWhileLocating` and `stopDuringRestart`: no child left;
  - `reopenWaitsForTheShutdown`;
  - quit's order, recorded by a shared ledger (the private session's stop, then `chats delete`), and a child that won't die given up when a scripted clock reaches 5 s;
  - a lifecycle matrix checking at most one live child after every step.
- The module schemes: `PresentationSession` 48 of 48, `PresentationSessions` 42 of 42 and `PresentationApp` 11 of 11, each also over 10–15 repeated runs. The layering check passed 25 of 25, and `check-previews` finds nothing in session, sessions or app. One new preview: a private conversation's end waiting on the person's word.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 477 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app: running it would write the person's preferences and reach real discovery. Scratch AppKit probes covered the delegate's mechanism.
- `newSession(on:)` leaves its chosen model pending when the question is dismissed, so the next ⌘N uses it. That predates this item, but the private question makes it easier to hit.
- Supervised jobs at quit are 4c's.

### 2026-10-25 — `session-lines-honest` (backlog item 4b): the session's lines and transcript stay honest

**Why.** The audit found eight places where the app's view of a session drifted from the session. Each reproduced on today's source as a failing test first:
- **A `set` or `detach` sent mid-turn was shown applied, and a pending question ate it.** The CLI drops every non-answer line while a card waits (52d; `machine-mode.md` says so since the CLI's 55b). On the branch binary, a `set` sent under a question produced no notice and left no `params` in the saved chat, while the sheet and chips claimed it.
- **Pause/resume relaunched on the launch's settings.** A `set model` never reached `launch.settings`, so `--resume <id> -m <old>` won over the switch.
- **A card orphaned by a cancelled or failed turn stayed answerable,** and its answer went out as a stray line.
- **Temperature could never be set at launch,** though `chat` and `execute` both take `-t/--temperature`.
- **Live events matched earlier rows by turn number alone.** The CLI's 55b reconciled the counts, but they still collide across children: after a stopped turn the live numbers run 1, 2, 3 while the saved chat counts [1, 2] and resumes at `next_turn` 3. A binary before 55b resumes a countless chat at 1 over earlier rows 1 and 2.
- **A resumed chat's standing attachments had no chips,** so `/detach` stayed disabled though the CLI accepts it.
- **`chats show`'s warning was lost.** The read kept the document only, so a chat with a dropped message looked unbroken. The resume `notice` events were already drawn.
- **A rename of the open session was undone by its next turn** on a binary before 55b.

- [x] **Lines wait for a moment the CLI takes them.** `set`, `attach`, `detach` and `compact` are held (`HeldLine`) while a turn runs or a card stands, and go in order once the status is ready (or connecting) with no card open, before anything the person sends next. Settings and chips change only when the line is sent. The sheet starts from the intended settings, and a strip under the input says what is waiting.
- [x] **Relaunch carries what the session runs.** Every `set` sent updates `launch.settings`. A value the CLI refuses by name (`set model: no backend named 'nosuch'`) is put back, so a relaunch never carries it either.
- [x] **A dead card closes.** Cards close on the turn's result or error, on the child's end, and on pause or reopen, and are drawn "not answered: the turn ended first". `answered(_:with:)` says whether it took the answer, and only a taken one is written.
- [x] **`-t` at launch.** `ChatLaunch` passes the temperature, and the sheet always offers it; on a binary without `set`, applying it restarts the session with `-t`.
- [x] **Rows know their range.** `TranscriptItem.range` is 0 for the turns read back, then 1, 2, … for each child, and live events match on (range, turn). No live usage or result lands on an earlier row, and a result-only live answer is never dropped.
- [x] **A resumed chat's attachments have chips,** seeded from the names `chats show` lists. The branch binary took `detach` by that name.
- [x] **The read's warnings are drawn.** `SavedChat.warnings` decodes the document's `warnings` (`nil` when the key is absent). A `.warning` row heads the earlier turns in the CLI's words. Only a document with no `warnings` key falls back to the read's stderr, which `ReadRunner` now keeps on success (`ReadWithStderr`, `CommandRunning.readKeepingStderr`).
- [x] **A rename sticks.**
  - **A binary that keeps outside renames:** one announcing schema `2026-10-25` or later. There Rename runs `chats title` in place and reads back. On the branch binary such a rename survived the session's next turn.
  - **An older binary:** the open session is paused, renamed and resumed. The installed `2026-10-24` build put its own title back on its next turn. Mid-turn, the rename waits for the turn to end ("Renaming when this turn ends"); if the child ends first, `chats title` alone does it.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The defaults, taken:** lines queue rather than apply and roll back; Rename is conservative, in place only on a binary that keeps outside renames.
- **The schema date tells the two apart.** 55b landed before 55h moved the date to `2026-10-25`, so a development build between them announces `2026-10-24` and takes the pause path, which still renames correctly.
- **A refused value is put back**, or a relaunch would carry `-m nosuch`, which the binary accepts at launch while every turn fails.
- **Ranges are per child, not only earlier and live,** since on the branch binary the collision is between children.
- **Cards also close** when the child ends and on pause or reopen.
- **`attach` and `compact` are held too,** and connecting counts as between turns.
- **Chips reset on a fresh start,** so a dead session's chips don't carry over.
- **A read's warning has its own row,** in the warning colour, rather than a quiet notice.
- **Temperature is written as the `set` line writes it** (`1`, not `1.0`).

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, against the scripted mock, the home written `/Users/someone`:
  - **Session streams** (`tests/data/protocol/Fixtures/`): `question-then-set`, `set-between-turns`, `set-refused`, `set-model`, `question-cancelled`, `permission-cancelled`, `resumed-switched`, `stopped-turn`, `resumed-after-stop`, `resumed-warnings`, `resumed-detach` and `rename-outside`.
  - **Reads** (`tests/business/reads/Fixtures/`): `chats-show-warnings.json`, `chats-show-after-stop.json`, `chats-show-attached.json` and `chats-list-renamed.json`.
  - **The older shapes,** from the installed binary over a sandbox, the saved chats hand-edited to drop a field or a count:
    - `chats-show-warnings-older.json` and its `.err`;
    - `chats-show-countless.json` and `chats-list-renamed-older.json`;
    - `resumed-warnings-older.jsonl`, `resumed-countless.jsonl` and `rename-outside-older.jsonl`.

  The previews embed them byte for byte.
- 25 new cases:
  - `SessionLinesTests` (10), among them `theCLIDropsASetMidQuestion`, `setHeldUntilTheTurnEnds`, `relaunchCarriesTheSwitch`, `refusedValuePutBack`, `deadCardTakesNoAnswer`, `resumedChips` and `olderWarningsFromStderr`;
  - `TranscriptHonestyTests` (6): `deadCardCloses`, `deadPermissionCloses`, `endedChildClosesItsCard`, `earlierRowsApart`, `usageOnTheLiveRow` and `childrenApart`;
  - `SessionRenameTests` (5), among them `whatEachBinaryKeeps`, `renamedInPlace` and `pausedRenamedResumed`;
  - `ChatLaunchTests` +1 (`temperatureAtLaunch`, the old "no launch flag" expectation updated), `SavedChatTests` +2 and `ReadRunnerTests` +1.
- The module schemes: `PresentationSession` 64 of 64 and `PresentationSessions` 47 of 47; `BusinessReads` and `BusinessSession` 68 of 68. The layering check passed 25 of 25, and `check-previews` finds nothing in session or sessions.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 502 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- On a binary without `set`, a settings change made mid-turn still restarts at once: that is a restart, not a line.

### 2026-10-25 — `children-end-cleanly` (backlog item 4c): children end cleanly and are seen

**Why.** The app supervises every `apogee` child through `infrastructure/process` and `business/jobs`. The audit found five defects in that machinery; all five still reproduced on today's source, 7 cases failing first:
- **A grandchild holding stdout wedged a stopped job.** The reader waited for stdout to close, and only stderr had the 2-second failsafe. Once the child had exited, a grandchild ignoring SIGINT was never terminated, and SIGKILL went to the child's pid alone. The job's card ran on, Stop apparently ignored.
- **`FoundationChild` leaked.** Both pipe handlers and the failsafe captured it strongly, and the timeout path never cleared a handler.
- **A failing binary override fell back silently.** Discovery returned the override's failure reason, and the session library and the session both dropped it, so the app ran another binary than the one pointed at.
- **A profile that printed its environment poisoned `PATH`.** `ShellPath` took the text between the marker's first two occurrences, and `env`, `export -p` or `set` printed the marker's variable first.
- **The monitor missed the heaviest children.** It listed the session, downloads and tasks only: no video, compose, voice, training, graph, knowledge, symphony, review or console run.

- [x] **A stopped job always ends.**
  - Foundation's `Process` already starts each child at the head of its own process group, and what it starts joins that group. A scratch program showed it, and `ProcessGroupTests/ownGroup` pins it, so no `posix_spawn` rewrite was needed.
  - `interrupt()`, `terminate()` and a new `kill()` now all signal the group, whether or not the child itself still runs, falling back to the pid only if no group exists. `groupRunning` says whether anything of the group is left.
  - Stdout has a failsafe 2 s after the child's exit, as stderr has.
  - `SupervisedJob.stop` escalates (interrupt, terminate after the grace, kill 2 s later) until the job has ended and nothing of its group is left. Its card still ends within the failsafe after the run exits.
  - `MachineSession` keeps its steps, now reaching its group, and ends within 2 s of the child's exit. It doesn't wait for leftovers in its group, which would stretch 4a's 5-second quit.
- [x] **No child outlives its process.** Every handler captures weakly, and both are cleared at end of stream, at the failsafe, on a failed start and on release.
- [x] **The binary in use is the one said.** `DiscoveryOutcome.skippedOverride` picks out a passed-over override.
  - The library says it once per launch, as a toast: "Not using <path>: <reason> -- running <binary> instead". A session that locates for itself reports it through `onLocated`.
  - Settings › General shows "Not using <path>: <reason>. This launch runs the one above." in the warning colour. "From the next launch: …" now appears only for an override chosen since launch.
- [x] **The marker stands alone.** `ShellPath` counts the marker only as a whole line, with the `PATH` on the line between two of them. The command asked now starts with `/bin/echo;`, so the marker begins a line even after a profile's output with no trailing newline. Checked against the real `/bin/zsh` with a profile running `env`, `export -p` and `set` in a temporary home.
- [x] **Every child is seen: `ChildRegistry`** (`business/jobs`). It is thread-safe, one for the app (`.app`), each entry carrying an id, kind (session or job), label, pid and that child's own Stop.
  - **Supervisors register, never screens.** A `SupervisedJob` registers when it spawns and leaves just before its end is announced. `MachineSession` registers as "Session: starting" and is renamed "Session: <model>" once the session says its model.
  - **Every job registers,** because every job-running place goes through the composition's one `JobStarter`: Downloads and the store jobs, Tasks, the console, Graph, Records, Collections, Training, Symphonies, Review, Settings' fix, Video, Compose and Voice. Jobs a screen keeps only in a local, such as installs and previews, are seen too.
  - **What reads it.** `AppViewModel.liveChildren` reads the registry. `DownloadsViewModel.children`, `TasksViewModel.children` and `SessionViewModel.processIdentifier` are gone. A row's label is the command words before the first option.
  - **At quit,** `Termination` stops the running jobs beside the session: a 3-second grace, SIGTERM, then SIGKILL at 5 s, inside 4a's bound, each said in the quit log.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The default, taken in substance:** children run in their own process group and Stop reaches it. Foundation already makes the group, so the spawner stayed as it was, and the signals were what changed.
- **Stop keeps escalating until the group is empty,** while the card ends within the failsafe.
- **The session doesn't wait for its group's leftovers,** to keep 4a's quit bound.
- **The monitor's labels became command words** (`apogee models pull org/model`) rather than "Download: …" and "Task: <goal>".
- **Quit also ends the running jobs.** The document left this optional.
- **New project edges:**
  - `BusinessSession` and `BusinessSessionTests` now depend on `BusinessJobs`, so the session can register.
  - `PresentationAppTests` gained `BusinessJobs`, `BusinessReads`, `DataProtocol` and `InfrastructureProcess`.

**Verified.**
- 24 new test functions:

  | Suite | Tests |
  |---|---|
  | `ProcessGroupTests` | 5 |
  | `ShellPathTests` | +1, over `env`, `export -p` and `set` |
  | `JobGroupTests` | 1 |
  | `ChildRegistryTests` | 4 |
  | `MachineSessionRegistryTests` | 2 |
  | `OverrideSkippedTests` | 3 |
  | `SettingsViewModelTests` | +2 |
  | `ChildrenSeenTests` | 4 |
  | `TerminationTests` | +2 |

  `ChildrenSeenTests` runs every job-running place and the session over a fake `apogee` script in a temporary home.
- **Repeat runs:**
  - the process-related bundles: 12, then 15 iterations, all green;
  - the whole plan: four runs of 10 iterations each. The one failure was `GraphViewModelTests/rebuild()`, which fails the same way on an untouched copy of HEAD, 4 of 10 iterations: the test reads the toast before the view-model has said it.
- The module schemes: `PresentationApp` 17, `PresentationSettings` 12, `PresentationMonitor` 2, `PresentationSessions` 50, `PresentationSession` 64, `PresentationModels` 57 and `PresentationTasks` 10, all passing. The layering check passes, and `check-previews` finds nothing in settings, monitor, app, sessions, session, models or tasks.
- Two new previews:
  - General with your apogee passed over, the installed one running;
  - the monitor with media and training runs beside the session.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 526 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- `GraphViewModelTests/rebuild()`'s flake predates this item and is left for an item that touches the graph (4k).

### 2026-10-25 — `markdown-code-edges` (backlog item 4d): Markdown and code keep every line the model wrote

**Why.** M8 and M9 render chat answers as Markdown and colour code. The audit found five places where the rendered answer lost text the model wrote. Each reproduced on today's source, 10 of the 48 styles tests failing first:
- **Reference-style definitions vanished.** Foundation reads `[1]: https://…` as link metadata, so `Sources:` followed by two definitions drew only `Sources:`, and while streaming the line flickered `[2`, `[2]:`, then nothing. It also resolved `[text][1]` into a link and `[^1]` into one pointing at "note". The CLI prints them all as text: its `link()` accepts only `](` (`markdown/inline.cpp:171`, `:187`).
- **Short answers were held back whole.** Digits, space and pipe were construct markers, so `128 * 8 = 1024`, `42` and `2 + 2 = 4` streamed as nothing.
- **A pipe-led paragraph hid for the whole stream,** and a completed numeric table row lagged a delta.
- **A finished answer ending at a bare fence opener drew that line as nothing.** The fallback ran only when parsing threw, and `` ```python `` parses to zero runs.
- **`CodeLexer` read a shift as a here-document,** so `echo $((a<<b))` and Ruby's `x<<Const` coloured the rest of the block as a string.

- [x] **Definitions kept, as the CLI prints them.** Before parsing, a noncharacter (U+FDD0) goes between `]` and `:` on any line that could be a definition, inside quotes and list items too. Foundation then reads the line as text, linking its address as a bare URL as the CLI does (`bare_url`, `inline.cpp:284`). The mark is removed from every run afterwards. Footnote definitions and reference uses (`[text][1]`) stay as written.
- [x] **Hold-back is bounded**, streaming only:
  1. **A marker line is held.** The last line is held when, after its indentation and any `>` or list marker followed by a space, what remains is one of:
     - nothing;
     - only backticks or only tildes;
     - only `#`s;
     - only `-*_=+` and blanks;
     - a 1–9 digit number and `.` or `)`;
     - only `|`, `:`, `-` and blanks with at least one `|`.
  2. **A possible table header is held.** When the last block is a top-level paragraph ending in a `|`-led line whose line before is not `|`-led, that line alone waits. Any next line, or a blank one, ends the hold.

  Nothing else is ever held. A real table still never flickers: its header waits under the second rule and its delimiter under the first, and when the delimiter's newline arrives the table draws whole. A lone `|` starting a new row waits too.
- [x] **A finished answer never draws a non-empty line as nothing.** An answer ending at a fence-shaped line is parsed with a probe line (U+FDD1) appended, which shows whether the fence opened with nothing under it. If it did, that line is drawn as written. Any other parse yielding nothing for non-blank text draws the text as written.
- [x] **A shift is a shift.** `isShift` decides from what precedes `<<` on its line alone, so a streamed line never changes colour. `<<` is a shift:
  - directly after a letter, digit, `_`, non-ASCII byte, `)`, `]`, `}` or quote, with no space;
  - after another `<`;
  - inside a `((` its line opened and hasn't closed.

  Real here-documents (`cat <<EOF`, `<<-EOF`, `<<~EOF`, `<<'EOF'`, Ruby's `<<~SQL`) still colour as strings, and `<<<word` here-strings no longer do.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The default, taken:** definitions render as plain text lines, never resolved, and a reference use stays as written, as the CLI does it.
- **Footnote definitions are kept the same way,** since Foundation dropped them too.
- **The fence fallback is wider than the finding:** prose then a bare opener (`Intro` then `` ```python ``) is drawn too, and a finished lone `#` draws as written.
- **A `|`-led line straight under prose waits,** where M8 drew it as prose and reshaped it when the table formed. An answer that is only one `|`-led line appears when it finishes.
- **`1.` is still held, as M8's test requires, and a bare `1` is not,** so a delta ending between the digit and the dot can show `1` for one redraw.
- **`cat<<EOF` with no space is no longer coloured as a here-document,** a deliberate miss under "prefer false negatives".
- **`[1]:https://…` with no space:** Foundation links the address and the CLI doesn't. The text is kept either way; the autolink difference predates this item.

**Verified.**
- **Recorded** from the branch's binary over a sandbox home, driven with the app's `chat` arguments and hello against the scripted mock in 8-byte chunks, the home written `/Users/someone`:
  - `edges-answer.jsonl`, 812 bytes in 102 deltas: a short arithmetic line, a table straight under prose, a here-document and shifts in bash and Ruby, a reference use with two definitions, two lines of pipe-led prose, and a final `42`;
  - its `chats show`, `chats-show-edges.json`.

  The deltas, the result and the read-back all equal the scripted answer. The CLI's own rendering of the same answer, replayed from a terminal session, is pinned as the oracle's literals.
- 13 new cases:
  - `MarkdownTests` +8: `probeMatrix`, `linkDefinitionsAsTheCLIPrintsThem`, `definitionsStream`, `onlyMarkersWait`, `pipeRuleBounded` (two tables cut at every character), `finishedAtAFenceOpener`, `edgesAnswer` and `edgesStreamedInPieces`;
  - `CodeLexerTests` +5: `shiftsAreNotHeredocs`, `realHeredocs`, `edgesAnswer`, `everyCutOfTheEdges` and `edgesStreamedInPieces`.

  M8's and M9's tests stay green, `everyCut` and `streamedInPieces` among them.
- **Mutation:** all 12 mutants were caught. One survived at first, and a lone-`#` case was added for it.
- **Measured** (Release, median ms, the old and new code compiled alike and run interleaved):

  | Input | Before | After |
  |---|---|---|
  | M8's answer, 1.2 KB | 0.40 | 0.40 |
  | M8's answer ×40, 48 KB | 19.1–19.2 | 19.1–19.2 |
  | 1,500 streaming re-parses, 12 KB (mean) | 2.38 | 2.38 |
  | M9's code answer | 0.356 | 0.372 |
  | the edge answer ×56, 48 KB (112 definitions) | 17.2 | 19.0 |
  | the edge answer in 8-byte pieces, mean / worst | 0.126 / 0.24 | 0.132 / 0.28 |

  - **M9's code answer** pays 0.016 ms for the probe line, since it ends at a fence.
  - **The edge answer's 10%** is Foundation now parsing the definitions as visible text; the marking costs 0.15 ms.
  - **Shell and Ruby with shifts** lex in 0.38 ms at 48 KB. They were faster before only because the false here-document made the rest of the block one string.
- The module schemes: `PresentationStyles` 48 of 48 (was 35) and `PresentationSession` 64 of 64. The layering check passed 25 of 25, and `check-previews` finds nothing in styles or session. Six new previews draw the edge answer streaming and finished.
- **A flake the gate hit, fixed.** The first full gate failed on `GraphViewModelTests/rebuild()`, which fails about 4 runs in 10 on an untouched HEAD (found by 4c's repeat runs). The view-model clears `isBuilding` before the read-back that follows a build, and says its toast after it, so the test's wait for `!isBuilding` could end before the toast. The test now waits for both; `GraphViewModelTests` then passed 30 of 30 iterations. The view-model is unchanged.
- `lib/scripts/cicd.sh --test`, run again with nothing else: green. The CLI's 3,992 tests and the macOS app's 539 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- Three edges past this item still draw nothing:
  - an empty fenced block in the middle of an answer;
  - `Text` then a lone `#`, finished;
  - a fence left open inside a list item or quote at an answer's end.

### 2026-10-25 — `downloads-and-store-jobs` (backlog item 4e): store jobs keep their identity

**Why.** The Models place's Jobs and Stored weights tabs (2h, 2i) run pulls, conversions and quantizations as supervised jobs. The audit found four defects, and all four reproduced on today's source as failing tests first:
- **A quantization's registration could bind the wrong GGUF.** It took the first GGUF in a store-wide before/after difference, so with jobs running side by side `config add-backend Llama3.2-1B-Instruct-Q4KM` was given Gemma's file. A failed first read became an empty snapshot, after which every GGUF counted as landed.
- **A finished chain offered a resume.** The CLI prints `from here on, if this stops, resume with: …` after the pull stage even on success (`model_chain.cpp:68`), and a standalone convert ends with a suggested quantize. The app offered either as a resume on a done job.
- **Run again and the named resume re-entered store jobs as plain pulls:** no steps, no registration, no before-snapshot, and an elapsed time that ran forever.
- **Delete swallowed the CLI's words.** The stranded-backend warning and its two doors (CLI M14) were dropped whenever a `done` string was passed, and the confirm dialog named no backend.

Probed on the branch's binary over a sandbox:
- **`models quantize` takes no `--output-format`.** Its plain output names the stored file on a line of its own (`already quantized:` and the path when asked again). The tiny F16 files it quantized were built as the CLI's own tests build them.
- **`models delete <handle>` without `--yes` prints a plan** and exits 0, removing nothing and never prompting. When a backend points in, the plan says `backend 'X' points into this and will stop working until it is repointed.` and the `--and-backends` door.

- [x] **A job registers what it made.** It takes the first line of its own output that is a path to a `.gguf`, asks `models info <that path>` for the set, and accepts it only as a GGUF in the job's own model folder. Then it registers that document's `model_path`. A failed first read fails the job in the read's words, with nothing run (`JobEnd.notStarted`).
- [x] **Steps tick on the job's own work.** The store read-back counts a set in the job's own model folder, or a backend its own run registered: one its output names as `registered <name>` or `already registered: <name>`, or one the app registered after a quantization. Another job's backend never counts.
- [x] **Resume only on stops.** `JobProgress.resumeCommand` answers only for a stopped or failed job.
- [x] **Re-runs keep their identity.** A store job's again and resume keep its kind, steps, registration and model folder, followed by the store follower. They carry the first run's before-snapshot and what it made, so finished steps stay ticked. Pulls record `endedAt` too.
- [x] **Delete says what it will do and what it did, on both tabs.** `DeletePlan` and `DeleteNarration` (`models/ViewModels/DeletePlan.swift`) are shared by Stored weights and Backends' **Delete with its weights…**:
  - **Before:** asking runs the dry plan, and the confirm shows its lines.
  - **The button:** the "and the backends that run from it" choice appears only when the plan names a backend, and `--and-backends` is passed only then.
  - **After:** the CLI's output stays in `DeleteNarrationCard` above the table until dismissed, on every path.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The default, taken:** the confirm's affected backends come from the CLI's own plan, the delete run without `--yes`, so the app computes no references itself.
- **The narration card shows only when the CLI said more than what it removed.** A plain delete keeps its toast alone.
- **A delete that would strand only a drafter or the default video** offers no second button. The plan's words and the CLI's door afterwards still show.
- **A backend counts only on the run's own words or the app's own registration,** never on the sheet's predicted names, keeping 2i's rule that nothing is predicted.
- **The Backends tab's delete and the convert step's ticking** weren't in the document's files. They are the same defects at a neighbouring seam, closed in this change.
- **A set the CLI found already quantized registers too,** found while fixing the first defect (`alreadyQuantizedRegisters`).

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, the home written `/Users/someone`, re-recorded byte-identical: 36 documents in `tests/business/reads/Fixtures/` (13 `quantize-*`, 23 `delete-*`), plus `backends-status.json` and `backends-complete-rename.txt`.
  - The failed quantization is real: the store was made read-only, so llama.cpp failed.
  - The delete answers by backend name equal those by handle byte for byte, so the `delete-*` set stands for both tabs.
  - **Hand-made:** `tests/business/jobs/Fixtures/pull-chain-done-handmade.jsonl`, transcribed from the events the CLI's `model_chain_test.cpp` pins, since a real chain needs the network and real weights.
- 18 new cases:
  - `JobResumeTests` (3);
  - `JobIdentityTests` (8), among them `concurrentQuantizesRegisterTheirOwn`, `failedFirstReadFailsTheStep`, `doneChainOffersNoResume`, `againOnAFailedQuantizeRegisters`, `resumeKeepsTheStoreJob` and `convertTicksOnlyOnItsOwn`;
  - `StoreDeleteTests` (3), `BackendsDeleteTests` (3) and `StoreJobsTests/quantizeNamesNothing`.

  `StoreJobsTests/quantizeJob` now runs over the recorded quantization.
- **Repeat runs:**
  - the touched suites over 20 iterations, 960 of 960;
  - the whole plan over 10 iterations, twice. One run had one failure, `MachineSessionTests/conversation()`, about 1 in 5,500, in code this item didn't touch (it passed 100 of 100 alone). The other was all green.
- The module schemes: `PresentationModels` 72 of 72 and `BusinessJobsTests` 14 of 14. The layering check passes, and `check-previews` finds nothing in models.
- 12 new previews:
  - a finished chain with no resume;
  - a failed quantization run again, now registering;
  - each tab's confirm, with and without a backend named;
  - each tab after a delete, the backend kept with its doors or removed;
  - the narration card alone.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 557 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- No preview of a failed store read, since none is recorded.
- The design canvas doesn't draw the delete's plan in the confirm or the narration card.
- `MachineSessionTests/conversation()` failed once under a 10-iteration load, a timing race this item didn't touch.

### 2026-10-25 — `media-studio-finished` (backlog item 4f): the media studio, finished

**Why.** Video, Compose and Voice share the media machinery. The audit found seven gaps:
- **The consented runtime install ran with no UI.** It was a local job that nothing drew, `isRunning` ignored it, a failure was never said, and a second generate re-raised the sheet.
- **Compose could not name a voice model.** Once the store holds two, the CLI refuses every composition, Plan included: `the store holds 2 voice models -- name one with --model:`.
- **Compose had no install consent,** only an OK alert.
- **Plan first toasted "Composed <name>.mp4".**
- **The edit preview's dry run was unsupervised.** Stop couldn't reach it, nothing bounded it, and it could run beside a render.
- **Compose dropped the scan's skipped projects.**
- **Captions' burn ability was learned only after a render,** though `check` states it (52e), and Health showed no `skipped` row or its remedy.

Six reproduced on today's source as failing tests first. The seventh mostly did: the retry after a successful install already worked.

Probed on the branch's binary over a sandbox with a stub Python whose pip never runs:
- **Compose without its runtime** says on stderr `torch and diffusers are not installed in Apogee's Python environment -- apogee train setup --with video`. Under `stream-json` the stream holds only the `job` line. Once video is in, it refuses the same way for `--with voice`.
- **`--voice-model` takes a store handle, id, model or path.** With it, two voice models plan.
- **`check` on this Mac:** both ffmpeg rows `ok`. Behind a wrapper hiding libass's filters, `ffmpeg captions` is `skipped` with the remedy `brew install ffmpeg-full && brew unlink ffmpeg; brew link --force ffmpeg-full`.

- [x] **Installs are supervised jobs,** drawn by one shared card.
  - **The card:** `styles/Components/InstallCard.swift` draws running with Stop, then installed, stopped or failed with Dismiss. `InstallConsentSheet.swift` is Video's consent sheet and Voice's inline one, promoted to `styles` (ADR 0002).
  - **Its words** come from `RuntimeInstall` (`business/jobs`), the fold of the install's progress.
  - **The job is kept and counts as a run,** so a second generate is refused and said. `stop()` reaches it, a failure is a toast in the CLI's words, the refused run is retried only on success, and `dismissInstall()` is the card's Dismiss.
  - **On the monitor and at quit** with no wiring, through 4c's registry.
- [x] **Compose names its voice model.** `ComposeForm.voiceModel` adds `--voice-model`. The store's voice models come from one read, `MediaModel.voiceModels(in:)` in `business/media/StoreMedia.swift`, shared by Voice and Compose. The picker appears only with two or more, PyTorch first.
- [x] **Compose asks to install,** as its siblings do. `InstallConsent` (`business/media`) reads the failure and stderr together, and a run retried after video's install that is refused for voice asks again. Other refusals stay an alert.
- [x] **A plan says "planned":** "Planned <name>: nothing is rendered yet -- Render it, on its page, renders the plan".
- [x] **The edit preview is a job.** Stop reaches it, a 5-minute limit is shown in the sheet and said when reached, and it never runs beside a render, nor a render beside it.
- [x] **Skipped projects are listed** under the compositions with their reasons, and the Voice place now draws its skipped records too.
- [x] **Captions are said up front.** `CaptionsAbility` (`business/media`) reads `check`'s `ffmpeg captions` row when the compose sheet opens. The sheet says whether captions burn in or are kept as `.srt`, with the remedy. Settings' `healthRows` (fail, warn, then `skipped` rows carrying a remedy) are what Health draws.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The default, taken:** the voice-model picker appears only with two or more voice models.
- **One install at a time.** While a `train setup` or `bootstrap` runs anywhere in the app, a refusal isn't offered another; each place asks the children registry.
- **A free output name skips a taken `<name>.srt` while captions are on,** since the CLI's 55c refuses to write over one.
- **Compose reads the store and `check` only when its sheet opens,** so nothing extra runs at launch.
- **A finished install card stays until dismissed.**
- **The skipped-captions `check` was recorded through a wrapper** that hides libass from the real ffmpeg, rather than hand-edited, so its row and remedy are the binary's own words.
- **A refusal with no Python environment at all** (`Run 'apogee train setup' first`) names no set, so it stays an alert with no consent.

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, the home written `/Users/someone`: 23 documents under `tests/business/media/Fixtures/` and `tests/business/reads/Fixtures/`.
  - The refusals with their `.err`, the planned dry run and its project, and the store lists.
  - Both `check` documents.
  - The installs failed and done, against a stub interpreter, so nothing was downloaded or installed.

  **Hand-made:**
  - a `check` with a skipped row and no remedy, shaped as `check.cpp`'s "could not ask ffmpeg" branch;
  - the older `check` with no captions row;
  - the cut-short and moved project documents.
- 43 new cases:

  | Suite | Cases |
  |---|---|
  | `VideoInstallTests` | 8 |
  | `VoiceInstallTests` | 7 |
  | `ComposeStudioTests` (voice model, consent, plan, preview, library, captions) | 17 |
  | `SettingsHealthTests` | 2 |
  | `RuntimeInstallTests` | 4 |
  | `MediaStudioTests` | 5 |
- **Repeat runs:** the Video, Voice, Compose, Settings and Styles schemes at 10 iterations, and Video, Voice and Compose at 30. The whole plan passed two 10-iteration runs, after a race in `drawnAndElsewhere` was fixed by deciding Dismiss and the retry from the install's own fold.
- **New project edges:** `BusinessMedia` → `BusinessReads` and `PresentationCompose` → `BusinessReads`, with their layer cards. The layering check passed 25 of 25, and `check-previews` finds nothing in video, compose, voice, settings or styles.
- **20 new previews:**
  - the install card's four states;
  - each place's install running, failed and done;
  - compose's picker, captions both ways, consent, installing, the planned run, the preview with Stop, and skipped projects;
  - Health with skipped rows.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 600 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- The planned toast is the shell's, so the compose preview shows its words under the page.
- **Two CLI gaps found by the probes, for the CLI's queue:**
  - a runtime refusal under `stream-json` emits no `error` event;
  - compose's two-voice-models refusal names `--model`, where compose's flag is `--voice-model`.

### 2026-10-25 — `console-and-argv-safety` (backlog item 4g): the console and every argv are safe

**Why.** ADR 0003 makes the console (2b) the app's catch-all, and every screen assembles argv for the binary. The audit found five ways a command ran that shouldn't, or ran the wrong command. All five reproduced on today's source as failing tests first:
- **A root option let a carve-out through.** The gate checked the first word only, and the binary takes root options before the command. Of 270 typed lines, 264 started a job: only the six bare carve-outs were refused, and `--release serve`, `--dev reset -y` and every carve-out behind any of 14 root prefixes started.
- **The console had none of the TUI exec line's door and editor refusals.** All 180 door and `$EDITOR` lines started: `chat` ended silently on its closed stdin, and `agents edit` ran `vi` with no terminal.
- **A person's text was read as an option.** `video compose "-m cats brief"` took the brief as `-m`, and `voice say "--draft"` answered "text is required". A brief of `--dry-run` made Compose report the run as planned.
- **A bare `apogee` answered "A quote is left open."**
- **Completion corrupted a quoted or escaped word:** `models info "My Mo"` + Tab became `models info "M"My Model" `, and `My\ Mo` ran with `MMy Model`.

Probed on the branch's binary over a sandbox:
- **Root options:** `-h/--help`, `-V/--version`, `--release`, `--dev` and `--test` take no value; `--config PATH` and `--custom PATH` take one, which may itself start with a dash. They are accepted only before the command.
- **`--` stops the binary's verb dispatch.**
- **Every free-text site takes `--`.** With the text after `--`, each verb took dash-leading text as text; without it, each failed: `voice say`, `video compose`, `video generate`, `task run`, `graph query`, `graph explain`, `chats title`, `knowledge capture`, `knowledge query` and `embed query`.
- **`--output-format` before the `--` is honoured.**

- [x] **The console refuses by the command path.** `ConsoleViewModel.commandPath` skips every dash-leading word before the command, and the value after `--config` or `--custom`, as the TUI's `first_verb` does. It then matches `ParityTable.refusal(of:)`.
- [x] **One refusal table, the TUI exec line's eight, in its order.** Two-word entries are grown in `ParityTable.refusals`, with no second list in the console:

  | Words | Reason |
  |---|---|
  | `chat` | a conversation is a session in the app -- New session (⌘N), or reopen one from Sessions |
  | `execute` | an execute session is a session in the app -- New execute session (⌥⌘N) |
  | `tui` | the app is the full-screen shell's counterpart already -- run it at a prompt for the terminal's own |
  | `agents edit`, `symphonies edit` | opens your `$EDITOR`, which needs a terminal the console doesn't have -- run it at a prompt |
  | `serve`, `reset`, `uninstall` | their carve-out reasons |

  The parity law also fails a refusal of a command the binary no longer has, or one with no reason. ADR 0003 records the set.
- [x] **No user text is ever an option.** `Argv` (`business/reads/Argv.swift`) puts text last after `--` and inserts added flags before it. `ReadRunner`'s `read`, `readKeepingStderr` and `report` put `--output-format json` before the `--`.
  - **Sites changed:**
    - the clip prompt, a new composition's brief and its resume, the speech text;
    - the task goal (run and expansion);
    - the graph query and explain;
    - the chat title;
    - the knowledge capture and query, and the collection search.
  - **Planning** is read from the options only, never from the text.
  - **`ChildRegistry`'s label** keeps the text after `--`, so 4c's monitor rows read as before.
- [x] **Bare `apogee`:** "Nothing to run: type a command after apogee -- Tab offers them, and --help lists them all." Nothing starts, and the line stays in the input.
- [x] **Completion edits what was typed.** The split records where the word being typed starts, as typed. Tab replaces from there and re-quotes the candidate in double quotes, escaping `"` and `\`.

**Decisions made while building** (2026-10-25, each recorded for veto):
- **The default, taken:** the console mirrors the TUI exec line's refusal set exactly. The `edit` reasons don't point at the Library's editor, since that redirect waits on 2e's editor being offered as one.
- **Every dash-leading word before the command is skipped,** as the TUI does, so `-h serve` and `-- serve` are refused conservatively.
  - `--config serve` still runs: there `serve` is a config path, and the binary runs nothing (`neighboursRun`).
  - `agents -- edit x` isn't refused, since the binary won't dispatch past `--`.
- **The text sites beyond the document's list** (knowledge capture and query, collection search, graph explain) take `--` too: a node name can start with a dash, as Objective-C's `-[Foo bar]` does.
- **Left as they were:**
  - option values, which the binary takes whole even when dash-leading;
  - typed names in create, rename and targets, which the CLI validates *(revised by [M21](#2026-11-26--listed-name-reaches-the-verb-maintenance-item-m21-a-listed-name-reaches-the-verb-as-listed), 2026-11-26: most names are listed, not typed, and the parser refuses a dash-led one before the CLI's validation runs)*;
  - `mcp test`'s JSON, which never starts with a dash;
  - `config set` values;
  - `knowledge link`'s identifier.
- **`Argv` lives in `BusinessReads`,** which every caller already imports, so no project edge was added.
- **The console's empty state still names only the three carve-outs,** as the design board draws it (`main.html:1926`).

**Verified.**
- 25 new cases:
  - `ConsoleSafetyTests` (5): the refusal matrix behind every root option, `bareApogee`, `completionEditsWhatWasTyped` and `candidatesQuoted`;
  - `ParityTests` +2 (`refusalSet`, `refusalLaw`), `ReadFormatBeforeTextTests` (2), `ArgvTests` (2) and `JobGroupTests` +1;
  - the argv of each text site: `MediaTextAfterDashesTests` (2), `ComposeTextTests` (3), `VideoTextTests`, `VoiceTextTests`, `TaskTextTests` (2), `GraphTextTests`, `KnowledgeTextTests` (2) and `ChatTitleTextTests`.

  30 existing cases that pinned the old argv order were updated one by one.
- **`engine-command-verdicts.txt` re-recorded** from the branch's binary, after the 3b store rebuilt in a sandbox first reproduced the old file byte for byte. All 21 verdicts are unchanged in the new order. The compose, generate and say streams recorded both ways are identical but for their seeds and times, so they stand. The parity fixture needs no refresh: the classification didn't change.
- The module schemes, all passing: Console 11, Shell 21, Compose 23, Video 22, Voice 16, Tasks 12, Graph 9, Sessions 51 and Knowledge 10. The layering check passed 25 of 25, and `check-previews` finds nothing in any module touched.
- Two new previews: a door refused after a root option, and an editor refused.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 625 cases passed, with no Swift warning. The two layer cards' console and reads lines were then brought up to the new refusals and `Argv`, and the layering check passed alone.

**Not done:**
- No live pass of the app.
- The second word of a two-word refusal isn't held to the binary, since the parity fixture records top-level words only.
- Completing inside an unclosed quote (`"My M` + Tab) still offers nothing, as before.

### 2026-10-26 — `library-tasks-review-correctness` (backlog item 4h): Library, Tasks, Knowledge and Review do what their buttons say

**Why.** The parity wave's screens (2c–2g) shipped fast, and the audit found nine correctness defects across them:
- **Tasks' Resume ran in the home folder,** so the CLI refused it for every task started elsewhere (`… resumes only there -- cd there first`).
- **Resume was offered on an exhausted task,** which the CLI refuses ("spent its round budget … start a new one"). It was never offered on a task killed mid-round: `interrupted` wasn't parsed, so such a task showed Halt and Cancel as if running.
- **A Library save wrote back the copy taken when Save was pressed,** reverting what was typed meanwhile while the verdict said "Saved."
- **A fresh install's Records tab showed a failure,** since `knowledge list` exits 1 by design on a store that never captured.
- **A play's document landed on whichever symphony was selected when it finished.** So did a collections search.
- **Library and Review refreshes kept the old list on a failed read,** with nothing said.
- **Review and Training raised a missing binary as an alert on every visit.**
- **MCP Register and Create dataset selected the new name even when the create was refused.**
- **The Add-target sheet had no lenses control,** though its form carries `--skills`.

Eight reproduced on today's source as failing tests first. The ninth, a sheet with no control, was confirmed by reading the view.

Probed on the branch's binary over sandbox homes with the mock backend:
- **A task killed mid-round** reads `"status":"running","interrupted":true,"process":null`. `task list` carries no `interrupted`.
- **The refusals:** resume outside the task's folder, and resume of an exhausted task.
- **On a fresh store,** `knowledge list` exits 1 with `no knowledge collection named 'knowledge' -- capture a record first with 'apogee knowledge capture'`, while `embed list` exits 0 with an empty list.

- [x] **Resume runs in the task's folder, for exactly the states the CLI resumes.**
  - `TaskView.interrupted` and `isResumable`: halted, cancelled, stalled, failed, or killed mid-round.
  - `isRunning` leaves an interrupted task out, so a killed task shows Resume and no stops, with a line saying Resume reruns the round.
  - Resume says its folder ("in <folder>, where it was started"), and once the app's own run ends the read takes over.
- [x] **No save loses typing.** `DefinitionEditor.saving` makes the agents' and symphonies' editor read-only with a progress line, and the save's result lands on the editor as it stands then. Save and "Put it back" wait for it.
- [x] **A fresh install's Records are empty, not failed.** `RecordsViewModel.neverCaptured` matches exit 1 and the CLI's whole last line, for any collection name. Every other failure, a timeout or a killed read stays a failure.
- [x] **Async results land where they started.** A play's document and progress carry their symphony's name, and another symphony's page says "<name> is playing -- one play at a time". The collections search re-checks its selection.
- [x] **Failed reads are said.** Each list has its own listing state: `LibraryListing`, `ReviewViewModel.Listing`, and Training's six reads (runs, promoted versions, regimes, kits, datasets and the stored models its sheets pick from).
  - **Where it's said:** in the CLI's words, where the list is drawn.
  - **What's kept:** earlier rows, as Records and Tasks keep them.
- [x] **A missing binary is an empty state** in Review, Training and the Library, each tab saying it once, its add and new buttons disabled.
- [x] **Selection follows only a successful create.** `change` returns Bool, and MCP Register and Create dataset select on success alone.
- [x] **Targets pin their lenses.** One `LensesMenu` serves the review form and Add target, feeding `TargetForm.skills`.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** the editor is read-only while a save runs, then re-enabled with the saved text.
- **A killed task offers no Stop.** The CLI would take `task cancel` on one, but the document offers Resume.
- **Resume's states are the CLI help's list, written out.** A status a later CLI adds isn't offered until it's added here.
- **A missing folder isn't checked before a resume,** to keep the tests hermetic. A missing one fails to start, and the run says so.
- **Closing the editor mid-save leaves it closed.** Text that changed during a save anyway is kept and said unsaved.
- **Choosing another symphony keeps the last play's result,** so going back shows it. A failed play's alert names its symphony.
- **Training's failed reads, and the Library's missing binary,** weren't in the document's lists. They are the same discipline at neighbouring seams.

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, the home written `/Users/someone`; none hand-made:
  - **Task views:** `task-status-interrupted.json`, `task-status-exhausted.json` and `task-list-interrupted.json`.
  - **Fresh stores:** `knowledge-list-fresh.err` and `collections-list-fresh.json`.
  - **Refused creates** (`mcp create`, the command Register runs, since this binary has no `config add-mcp-server`): `mcp-create-taken.err` and `mcp-create-unseeded.err`. Also `datasets-create-taken.err`.
  - **A config missing a comma:** six refusals, `*-bad-config.err`, for agents, symphonies, MCP, review targets, regimes and the store.

  Timeouts, a killed read and status variants are scripted inline. `train status`, `train versions`, `datasets kits` and `datasets list` exited 0 over everything tried.
- 24 new cases: `TaskResumeTests` (5), `LibraryCorrectnessTests` (7), `KnowledgeCorrectnessTests` (4), `ReviewCorrectnessTests` (4) and `TrainingCorrectnessTests` (4). `TasksViewModelTests/controls` was updated: it pinned the old resume.
- The module schemes, each over 10 iterations: Tasks 17, Library 12, Knowledge 14, Review 12 and Training 8. The layering check passed 25 of 25, and `check-previews` finds nothing in tasks, library, knowledge, review or training.
- **26 new previews:**
  - an interrupted task with Resume, and an exhausted one without;
  - the editor during a save;
  - Records on a fresh install;
  - each read failure;
  - each tab with no apogee;
  - another symphony playing;
  - the target sheet's lenses.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 649 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- A killed task's row in the task list still reads running, since `task list` carries no `interrupted` (a CLI gap); its page knows.

### 2026-10-26 — `training-and-suites-parity` (backlog item 4i): training and suites reach the CLI's v0.2.0 surface

**Why.** The full-parity law (the SPEC; ADR 0003) puts every CLI capability on a screen. The CLI's track 53 and the TUI's suite actions shipped after the Training and Suites screens, and the audit found four gaps. Each reproduced on today's source as a failing test first:
- **Adapters were out of reach.** The promote sheet had no `--adapter`, so a ledger holding adapter versions was unpromotable from the screen. The version reader dropped `adapter_path`, and no screen listed or edited a backend's `adapters`.
- **The Datasets tab had no `datasets pull`.**
- **The Suites fit double-counted a shared base.** It added weights per backend, so on recorded data the app said "does not fit: 120.4 GB of 107.52 GB" where the CLI says fits.
- **No chat ran under a suite of its choosing.** There was no `--suite` at launch, no switch and no `/suite`, so a plain chat ran under the global default only.

Probed on the branch's binary over sandbox homes, with a mock trainer and stand-in GGUF headers:
- **`train promote` has its adapter mode** (`--adapter`, `--suite`, `--judge`, `--trainer`, `--keep-fused`) and refuses six ways, from a plain promote into an adapter ledger to `--suite` without `--adapter`.
- **Adapter reads:** `config get backends.<name>.adapters` prints `path[:scale]` per line and no pin. The pin is only in `check`'s Adapters rows. `set-backend --adapters` takes a comma list, and `""` clears it.
- **`datasets pull`** takes no `--output-format`.
- **The CLI states a suite's verdict:** `models status --suite <name> --output-format json` carries `footprint`, a line per member and a total ending `fits`, `fits as far as known`, `it does not fit`, `budget not known here` or `no member holds memory`.
- **The protocol carries no suite.** A `set` naming one is refused whole, and a `/suite` user line is a prompt.
- **A resumed chat runs under its last suite,** so "none" is always `--suite off`.

- [x] **Adapters on the screens.** The promote sheet has an adapter mode, and each mode sends only the flags the CLI takes in it. A refused promote offers "Change the promotion…", which reopens the sheet in the mode the refusal names, the refusal shown. The sheet says what the backend's ledger holds, from `train versions`. Models lists a backend's adapters with scale and pin (`business/reads/Adapters.swift`, `models/ViewModels/BackendAdapters.swift`) and edits them as one list through `set-backend --adapters` (`Views/AdaptersSheet.swift`), read back after.
- [x] **Datasets pull** is a Pull… sheet run as a supervised job. When it ends, **Prepare it** runs `datasets prepare` on the folder the CLI named.
- [x] **The fit is the CLI's.** The Suites screen shows `models status --suite`'s verdict and member lines. Its own estimate, labelled "estimated here", is only the fallback: a weights file counted once, adapters priced by their files.
- [x] **A chat under a suite.**
  - New chats take `--suite` at launch.
  - `/suite`, the session header's suite name and "Choose a suite" open `SuiteSheet`: each suite with the CLI's verdict, and None.
  - An open session switches by stopping and resuming with `--resume` and `--suite`, said in the transcript. A switch made mid-turn waits for the turn.
  - A suite the CLI refuses is put back in its words, the session going on under the old one.
  - Suites gains **Open a chat under it** and **Switch the session to it**.
- [x] **The parity rows** for `chat`, `models`, `config`, `train` and `datasets` name suites, the CLI's footprint, adapters and pull.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** a live session's suite switch is a pause and resume with `--suite`, said in the transcript; the protocol has no suite on `set`.
- **A switch drops `-m` on the relaunch,** or the model flag would beat the suite's chat member.
- **A refused switch relaunches under the previous suite** on its own.
- **An execute session is offered named suites only,** since `execute` refuses `--suite off`.
- **A private chat with a turn can't switch,** since it can't be resumed.
- **`--force` goes only from a button labelled "anyway",** on a suite the CLI says doesn't fit.

**Verified.**
- **Recorded** from the branch's binary over sandbox homes, the home written `/Users/someone`: 47 documents under `tests/business/reads/Fixtures/` and 7 streams under `tests/data/protocol/Fixtures/`.
  - The adapter reads and `check` rows.
  - The six promote refusals.
  - `models status --suite`'s footprints, a shared base among them.
  - Sessions launched and switched under a suite.

  The stand-in bases are sparse GGUF headers with size records, as the CLI's own tests make them. **Hand-made:** `datasets-pull-handmade.txt`, from `datasets.cpp`'s output lines, since a real pull needs the network.
- **46 new cases:**
  - reads +5, `ChatLaunch` +2;
  - Suites 5, among them `SharedBaseFitTests/sharedBaseAdmitted`;
  - Shell 1 (`trainingAndSuitesRows`);
  - Session 12, `SuiteSessionTests` among them;
  - Sessions 4, Training 9, Models 7, App 1.

  Four existing cases that pinned the old reads or slash list were updated.
- **The module schemes** each passed ten iterations (Session 760 of 760). The layering check passed 25 of 25, and `check-previews` finds nothing in training, models, suites, session, sessions or shell.
- **26 new previews:**
  - the adapter promote sheet and a refused promote reopened;
  - a backend's adapters;
  - datasets pull;
  - a shared-base suite fitting;
  - the suite chooser in a session.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 695 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- `/suite --warm` isn't offered.
- The fallback estimate ignores drafters and the parts of the shared-base key the app can't see.
- **CLI gaps the probes found:**
  - nothing reports which suite a resumed chat runs under;
  - the footprint is text inside a field, not typed JSON;
  - launch refusals and admission lines reach stderr only;
  - `datasets pull` has no stream output.

### 2026-10-26 — `pipeline-and-cycle-screens` (backlog item 4j): the Training place sees pipelines and the cycle

**Why.** The Training place was blind to two of `train`'s four run families. Nothing ran `train pipeline run|resume|status`, and nothing ran `train cycle run|status|halt|resume`. `TrainingStatus` decoded only the pipelines' count and `cycleActive`, shown nowhere. A pipeline ran only inside a regime, with no stage view and no resume. The item waited on the CLI's 55h, since neither family took `--output-format`; 55h shipped 2026-10-25 with their documents and streams.

Probed on the branch's binary over a sandbox with the mock trainer: two named pipelines (one stage; two, the second regressing the first's suite) and the cycle over a queue directory, its breaker at 1.
- **No verb lists the named specs.** Only `__complete train pipeline run --pipeline ""` names them.
- **`train pipeline status`** is `{"data":[…],"object":"list"}`, with rows `{id, kind, spec_name, status, stages, passed, started_at[, completed_at]}`, status `running`, `complete` or `aborted`.
- **`train pipeline status <id>`** is the manifest. Its stages count from 0, the stream's from 1, and a stage still training records `cumulative_score` 0.0.
- **The streams:** `job` (schema `2026-10-25`), `notice`s, `stage {count, index, label, pipeline_run_id, run_id?, cumulative_score?, state}`, `iteration {iteration, iterations, loss, lr, stage, throughput}`, `pass {state, text}`, the `document`, and `error`.
- **Exit codes:**
  - a pipeline: aborted 2, complete 0, refused 1, Ctrl-C 130;
  - a cycle pass: passed or skipped 0, failed 2, refused 1.
- **`train cycle status` with no history** exits 1 (`no cycle history yet`). `train status` carries `cycle: null` until there is one.
- **Halt and resume** answer in prose, all exit 0.

- [x] **The Pipelines tab** lists the named specs, each with Run…, and every pipeline run newest first.
  - **A run's page** shows each stage's word, its run id, its cumulative score once gated, and the iteration while it trains. It is live from the stream while the run is here, then read back from `train pipeline status <id>`.
  - **Resume…** appears on an aborted or failed run and names the stage it starts from.
- [x] **The Cycle tab** shows the backend, the anchor, the state, the failures in a row and the passes newest first, with gate reasons and notes.
  - **Run one pass…** asks in the TUI's words; Halt… and Resume… ask too.
  - **Scheduling stays the person's own** (`launchd` or cron), and the tab says nothing in the app schedules it.
  - **With `cycle: null`** it draws the empty state, never asking the read that exits 1.
  - **A pass running here** is drawn live: its narration and its pipeline's stages.
- [x] **Every run is supervised** through the jobs core: on the monitor (`apogee train pipeline run`, `apogee train cycle run`), with Stop. `JobEvent.stage` gains `pipelineRunID`, `runID` and `cumulativeScore`, and `iteration` and `pass` are typed. `JobProgress.lastSaid` is the header's line.
- [x] **The reads** decode the pipeline list and manifest, the cycle history and `train status`'s `cycle`, `active_pipeline`, `latest_pipeline`, `cycle_active` and `pipelines`, tolerant of unknown fields (`business/reads/Training.swift`).
- [x] **The parity row** for `train` names Runs, Pipelines, Cycle and Regimes, the pipeline and cycle verbs, and "its schedule the person's own, launchd or cron".

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** the Cycle tab offers run-once, halt and resume only, and says scheduling is the person's.
- **Two new tabs** (Runs · Pipelines · Cycle · Regimes · Datasets) rather than sections inside Runs.
- **The spec names come from completion,** since no read lists them, as Graph's do.
- **All five acts ask first:** a pipeline's run and resume, and the cycle's run, halt and resume.
- **Run and resume pass the CLI's defaults only.** `--continue-on-fail`, `--judge` and `--trainer` stay the console's.
- **Resume only for `aborted` or `failed`,** so a manifest a crash left `running` isn't resumed from the app.
- **A score is shown only once its stage is gated** (fusing, passed, failed), hiding the stale score a resumed stage repeats. A cycle score of 0 goes unsaid, as the CLI's table prints `-`.
- **Halt isn't offered while a pass holds the cycle,** and Run one pass is held back while the cycle is halted or held, the reason said. Halt stays available with no history, which the CLI accepts.
- **Pipeline and cycle runs share the place's one job slot.**
- **The confirm's words live in the view-model,** with `isDestructive` choosing the button's role.

**Verified.**
- **Recorded** from the branch's binary over the sandbox, the home written `/Users/someone`; none hand-made:
  - 26 reads in `tests/business/reads/Fixtures/` (`train-pipeline-*`, `train-cycle-*`, `train-status-*`);
  - 14 streams in `tests/business/jobs/Fixtures/`.

  The mid-run documents (a running manifest, `active: true`, the locked refusal) were caught by not reading a run's stream while the reads ran, the pipe's backpressure holding it mid-stage.
- 36 new cases:
  - `PipelineCycleReadsTests` (6);
  - `TrainingStreamTests` (12), every line of every stream typed;
  - `PipelineCycleTests` (16), among them `watchedStageByStage`, `resumed`, `cycleNoHistory`, `scheduleStaysYours`, `runOnceConfirmed` and `haltAndResume`;
  - `ParityTests/pipelinesAndCycleRow` and `ChildrenSeenTests/pipelineAndCycleSeen`.
- **Repeat runs:** Training 33 of 33 over two 30-iteration runs, after three tests were made to wait for the read-back rather than the job's end. App and Shell passed over 10 iterations; the reads, jobs and layering bundles 114 of 114 over 10.
- **Mutation:** five mutants planted in the view-model were each caught.
- The layering check passed 25 of 25, and `check-previews` finds nothing in training or shell.
- **Previews:**
  - no pipelines, and pipelines listed;
  - one running stage by stage, and one failed at a stage with Resume;
  - the cycle with no history, active and halted;
  - the run-once confirm.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 731 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- No design board draws the two tabs.
- `TrainingStatus.running` decodes run objects where the CLI sends ids, so it stays empty. That's harmless, since `recent_runs` carries the running run. *(Answered 2026-11-08 by 6i, below: it holds only while the running run is among the newest five, and `runningIDs` now reads the ids.)*
- **CLI gaps the probes found:**
  - **No read lists the named pipeline specs** or their stage plan before a run.
  - **A halt during a pass is lost.** `train cycle halt` taken while a pass holds the lock answers "cycle halted", then the pass's save overwrites it: loaded at `cycle.cpp:403`, written at the end.
  - **A failed pass under `stream-json` writes nothing to stderr,** though `machine-mode.md` says failures are said there too.
  - **A resume's stream and manifest carry the previous attempt's score** on the stage that trains again.

### 2026-10-26 — `settings-sessions-graph-parity` (backlog item 4k): Settings, Sessions, Graph and Library reach their remaining verbs

**Why.** Under the full-parity law, the audit found seven places where a classified screen didn't reach a verb its command owns. Each was console-reachable, the law's floor and not its bar:
- **Saved chats** could not be compacted, inspected or have their recall reviewed from Sessions.
- **Settings could not register one scanned provider** from its row.
- **No surface showed a backend's `server_tools`,** its recorded consent for a vendor to run tools under the person's key (the CLI's 47a).
- **Graph's export, report `--out`, dedupe and delete** had no button.
- **Library could add an MCP server but never remove one.**
- **Knowledge never showed a record's archived conversation** (`knowledge info --raw`, text only).
- **Track-52 capabilities were learned only from a chat session's `session` event,** and a session starts only when Sessions is in view. A launch restored onto another place ran a capable binary on fallbacks, and Settings asserted "this apogee has no config set" without having asked.

Each reproduced on today's source as a failing test first. Two more turned up:
- **"Forget every recalled summary" never worked when recall held anything:** it ran `chats recall --forget` without `--yes`, which the CLI refuses on a pipe.
- **No CLI verb registers one provider.** `register_provider` runs in-process, reached only by the TUI's `r`.

Probed on the branch's binary over sandboxes:
- **`__machine-schema`** answers with an empty home, writes nothing and refuses `--output-format`. It is a JSON Schema 2020-12 document whose `x-apogee` holds `{protocol_version: 1, schema: "2026-10-25"}`.
  - **Its `$defs`:** 31 `event_<type>` and 8 `line_<type>` (answer, attach, cancel, compact, detach, hello, set, user).
  - **The installed 0.1.9** answers `2026-10-24`.
- **Text-only answers:** `chats info` prints `label: value` lines, and `chats recall` a count and a path, never the summaries. `graph dedupe` has `--dry-run`, text only. `knowledge info --raw` marks its part `-- Raw conversation --`.
- **`config get backends.<name>.server_tools`** prints one tool per line, empty when unset. The installed binary refuses: `no such config key`.
- **`graph delete`** asks nothing and keeps the graph's config entry.
- **An MCP server is removed by `config delete-mcp-server <name>`.**

- [x] **Capabilities are known from launch.**
  - **The read:** the library runs `__machine-schema` (`data/protocol/MachineSchema.swift`) right after locating the binary, before any session starts. It runs again whenever the binary's file changes (`data/discovery/BinaryFingerprint.swift`: its number, size or modification date), checked on every place change and every Settings refresh.
  - **The flags:**
    - `streamsJobs` is `event_job`;
    - `hasTrack52` a schema dated 2026-10-20 or later;
    - `keepsOutsideRenames` 2026-10-25 or later;
    - compact and detach their lines.
  - **Per session,** detection stays as a refresh.
  - **Settings** says "this apogee has no config set" only after the binary has said so, and otherwise "hasn't said what it can do".
- [x] **Saved chats:** a row's menu and the inspector offer Details… (`chats info`) and Compact… (asked, then `--yes`, read back).
  - **The open session's own chat** compacts through its session's `compact` line, so the CLI never rewrites a file under a running session.
  - **The inspector's Recall section** shows `chats recall` as printed, with "Forget every summary…" asked first and run with `--yes`.
  - **Compact and recall** are offered only on a track-52 binary.
- [x] **One provider registers from its row.** A row the scan calls `not registered` gets Register…, asked in the TUI's words; Ollama asks for its model. It runs `config add-backend <id> --type <type>`, the entry `register_provider` writes.
- [x] **Consent is visible.** Each anthropic, openai or google backend in Settings shows its consented tools through `config get` (`business/reads/ServerTools.swift`). An older binary's refusal is shown in its words, never as "none".
- [x] **Graph's More menu:**
  - **Export** (HTML, GraphML, Mermaid) and **Save the report**, each through an `NSSavePanel` in the view, offering the CLI's own file name.
  - **Dedupe…**, the dry run first, Merge offered only when it names groups, the merge supervised.
  - **Delete the graph…**, asked first.
- [x] **MCP Remove…** asks first, runs `config delete-mcp-server`, and reads back.
- [x] **A record's raw conversation:** a record with an archive (`raw_ref`, now decoded) offers its conversation from `knowledge info --raw`, run as a command and cut at the CLI's marker (`RawConversation`).
- [x] **The parity rows** for `chats`, `config`, `providers`, `graph`, `knowledge` and `mcp` name what their screens now reach; `__machine-schema` stays plumbing.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** exports and the report write through a save panel to a path the person picks, never a default location.
- **The startup schema read supersedes per-session detection** as the source of the flags (the document's decision). It lives where the binary is found, `SessionLibraryViewModel.start`, and `AppViewModel` wires the re-checks.
- **Register composes `config add-backend`** because the CLI has no single-provider verb. Unlike the TUI's `r`, it neither sets `models.default` when none is set nor fetches the roster.
- **Settings › Backends hides a roster's rows** (`<backend>:<id>`, listed there since M13), keeping the `server_tools` reads to config entries.
- **The graph's acts** (export, report, delete and the dry run) are commands bounded at 60 s. The merge is supervised.

**Verified.**
- **Recorded** from the branch's binary over sandboxes, the home written `/Users/someone`:
  - `machine-schema.json`;
  - 32 documents in `tests/business/reads/Fixtures/`: chats, providers, `server_tools`, graph export, report, dedupe and delete, MCP delete, and knowledge `--raw`;
  - **the older shapes,** from the installed binary over a sandbox: `machine-schema-older.json` and two `server_tools` refusals.

  **Hand-made:**
  - `machine-schema-pre52-handmade.json`, the 2026-10-24 schema cut back to v0.1.7's `protocol.cpp` line types, since no pre-52 binary is at hand;
  - two dedupe answers written to `graph.cpp`'s lines, since the mock embedder can't make two entities agree.
- **49 new cases:**
  - `RemainingVerbsRowTests` (7);
  - `CapabilitiesTests` (4), `CapabilitiesFromLaunchTests` (3), `MachineSchemaTests` (3) and `BinaryFingerprintTests` (1);
  - `SavedChatActsTests` (7) and `RecallForgetTests` with `RecallSeenTests` (3);
  - `SettingsParityTests` (7), `GraphActsTests` (6), `MCPRemoveTests` (2), `RawConversationTests` (3) and `RemainingVerbsReadsTests` (3).
- **Repeat runs:** each touched scheme and bundle, ten iterations green (Sessions 660 of 660, Shell 400 of 400). The layering check passed 25 of 25, and `check-previews` finds nothing in sessions, settings, app, graph, library, knowledge or shell.
- **21 new previews:**
  - a saved chat's info and recall;
  - the compact confirm;
  - a provider row's Register;
  - a backend's `server_tools`;
  - Settings on a capable binary restored onto another place;
  - graph export, dedupe and delete;
  - MCP remove;
  - a raw record.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 3,992 tests and the macOS app's 780 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- `server_tools` shows in Settings only, not the Models place.
- The dedupe's merged state has no preview: `PresentationGraph` doesn't reach `InfrastructureProcess`, which a finished preview job needs.
- **CLI gaps the probes found:**
  - no verb registers one provider;
  - no verb lists recall's summaries;
  - `chats info`, `chats recall`, `graph dedupe` and `knowledge info --raw` have no JSON;
  - `graph delete` keeps the graph's config entry, so the picker still lists it;
  - `config add-backend` never sets a default backend.

### 2026-10-26 — `docs-and-board-catch-up` (backlog item 4l): the GUI docs and the contract board catch up

**Why.** The audit found the GUI's planning docs and the design's contract board describing an earlier state:
- **The contract board** (`lib/design/spec/html/BuildContract.dc.html`) marked only G9 and G17 closed. The gaps the CLI's track 52 shipped still read as open with their "Until then" fallbacks. The header said "22 gaps open" and "Checked against apogee 0.1.9", and the first call recommended landing G1, G8, G9, G11 and G12 before v1, though they had shipped. Flipping each gap was left to "each CLI ship's own docs pass" (1q), and that pass never happened.
- **The ROADMAP** kept "The answer as Markdown … a deliberate later step" as an idea, though M8 and M9 shipped it.
- **The SPEC had three stale gates:**
  - its scope's TODO waited on the first spike's feature cut, which shipped as 1a–1q;
  - parity was held mechanically "once 2a lands", which it did on 2026-10-20;
  - its success-criteria TODO cited open, drive and cancel as examples, which 1c already shipped.
- **CLAUDE.md** named Milestones A and B as shipped, missing C and D.

- [x] **The board, each gap probed** on the branch's binary (`apogee 0.2.0`, `f72f05f6`) over a sandbox, the scripted mock and fixture-made video and voice sets.
  - **16 of its 24 gaps are closed:** G1–G9 and G11–G17. Each probe's command and evidence is in the item's run: a permission `question` carrying its diff, `detach` and `set` answered as notices, `chat --private` writing nothing, `chats list` rows carrying `backend` and `model`, compose's dry run writing a plan alone, `check`'s ffmpeg rows, and so on.
  - **Open:** G10 and G18–G24. G18–G20 are the store verbs taking no `--output-format`; G21 is `train run` with no stream (55h gave `train pipeline` and `train cycle` theirs); G22 is no `agents show`; G23 is no suite on the `session` event; G24 is no `review mr --post`.
  - **The closed gaps** are dimmed in the board's way, each naming the CLI item that landed it (52a–52e) and what the app does now, in place of its "Until then". Every number and its original ask stay.
  - **The contract map's 14 rows** that named them say what the app uses. The slash-commands row names the `set`, `detach` and `compact` lines first, no longer "a restart with flags".
  - **The header** reads "Checked against apogee 0.2.0 (f72f05f6)". The stats went from 58 / 11 / 22 / 0 to 72 / 11 / 8 / 0, and now match the chips (before, two rows carried both an app chip and a gap).
  - **The first call** reads answered, and names the four open gaps marked before v1: G18–G21.
  - **G10 is corrected, not closed.** The fit read has existed since the CLI's 27e, so "offers no read" was never true. It stays open as "A suite's fit is text", narrowed to the typed form 4i recorded, its fallback what the app does.
- [x] **The canvas**, read first: its `BuildContract.dc.html` and `canvas.json` were byte-identical to the repo's, so nobody had edited it since its last publish. The board alone was published (canvas version 46) and read back identical to the repo's (sha-256 `c5826f6b…`). `canvas.json`, the other boards, `support.js` and the `.md` files were not sent. The design's README line counts sixteen closed.
- [x] **SPEC.md** (dated 2026-10-26):
  - **The first release's cut** is stated from what shipped: the macOS application, Milestones A–E, with Linux and Windows waiting for their own work.
  - **Full parity** is held by ADR 0003 and `ParityTable` since 2a.
  - **The success criteria** are five behaviours the shipped app has, each traced to its milestone: a conversation the app's and the CLI's at once; every command placed; long work supervised; the binary's words shown; nothing lost to the app's own moves.
- [x] **ROADMAP.md** drops the shipped Markdown idea.
- [x] **CLAUDE.md** names Milestones A–E as what v0.2.0 carries.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The default, taken:** the success criteria are written from five behaviours the shipped app demonstrably has, each traceable to a milestone, as observable outcomes.
- **G10 stays open, narrowed,** rather than flipped landed: no item landed it, since its read predates the board.
- **The CLI gaps this run found aren't added to the board.** They are listed below for the CLI's queue: the board's flips were this item's scope, and its rows for the new pipeline and cycle tabs are a design change of their own.

**Verified.**
- **The design's health check:** 48 start screens, no problems.
- **The board's markup** balances (497 `div`s, 495 `span`s). It holds no `{{hole}}`. Its stats match its chips, and its ledger's 8 open gaps are the 8 the map names.
- **Served locally and opened,** the board renders with no console errors, its closed rows dimmed.
- **The GUI docs' link sweep and the index validation** pass.
- `lib/scripts/cicd.sh --test`: green on the second run, the CLI's 3,992 tests and the macOS app's 780 cases passing with no Swift warning. The first run lost `cli.busy_line` to a timeout: `apogee check` under a PTY ran past 60 s while the suite loaded the machine. The CLI is unchanged in this run, and the test passed alone three times in 11.6 s.

**Not done:**
- **The board has no rows** for the `train pipeline` and `train cycle` reads and streams the app uses since 4j.
- **The design canvas doesn't draw this run's other additions:** 4e's delete plan and narration card, 4f's install card, 4i's suite sheet and adapters, 4j's tabs, and 4k's verbs.
- **CLI gaps found across this run, for the CLI's queue:**
  - a runtime refusal under `stream-json` emits no `error` event;
  - compose's two-voice-models refusal names `--model`, where its flag is `--voice-model`;
  - `task list` carries no `interrupted`;
  - nothing says which suite a resumed chat runs under, and suite refusals and admission lines reach stderr only;
  - the footprint is text, not typed JSON;
  - `datasets pull` has no stream;
  - no read lists the named pipeline specs;
  - a `train cycle halt` taken during a pass is overwritten when the pass saves;
  - a failed pass under `stream-json` writes nothing to stderr;
  - a resume repeats the previous attempt's score;
  - no verb registers one provider;
  - no verb lists recall's summaries;
  - `chats info`, `chats recall`, `graph dedupe` and `knowledge info --raw` have no JSON;
  - `graph delete` keeps the graph's config entry;
  - `config add-backend` never sets a default;
  - `config get tools.allowed_hosts` reads nothing.

### 2026-10-26 — `design-draws-pipelines-and-cycle` (maintenance item M11): the design draws Training's Pipelines and Cycle tabs

**Why.** 4j gave the app's Training place two tabs the design didn't have: Runs · Pipelines · Cycle · Regimes · Datasets, where the prototype drew Runs · Regimes · Datasets. Neither tab had a board, and the contract board had no row for the CLI's pipeline and cycle reads and streams (4j's and 4l's "Not done"). The design is the reference every app is built from, so an app screen it never drew is drift.

- [x] **The prototype's Training place** (`lib/design/spec/html/main.html`) has the five tabs.
  - **The `trn` section** replays 4j's recordings one event per tick: a pipeline's stages pending, training (with its iteration), evaluating and passed, and the cycle's passes skipped, passed and failed, the breaker tripping.
  - **What is reachable:** the empty states ("no named pipelines…", "no pipeline runs yet…", the cycle with no history), a failed stage's Resume and its confirm, and the run-once, halt and resume confirms.
  - **The Cycle tab** says scheduling is the person's own (launchd or cron) and nothing in the app schedules it.
- [x] **Two new boards:**
  - `ScreenTrainingPipelines.dc.html`, start `training:pipelines`: `skills` running, stage 1 passed, stage 2 at iteration 2 of 4, as the app's own preview draws it;
  - `ScreenTrainingCycle.dc.html`, start `training:cycle`: the cycle idle, anchor v1, its skipped and passed passes.

  They sit at x 36480 and 38000 on the Training row (`json/canvas.json`, the row heading widened to 39440), and the README counts 50 boards.
- [x] **The contract board** gains four ready TRAINING rows, each saying what the app uses: the named specs (`train pipeline list | show`, the CLI's M30), pipeline runs and Resume (`status [<id>]`, `resume`), a run live stage by stage (`run … stream-json`), and the cycle (`status`, `run`, `halt`, `resume`). Its stats went from 72 / 11 / 8 / 0 to 76 / 11 / 8 / 0, the chips matching. No gap was added; the map names the ledger's 8 open gaps.
- [x] **The canvas,** read first: its `App.dc.html`, `BuildContract.dc.html` and `canvas.json` were byte-identical to the repo's. `main.html` (as `App.dc.html`), the contract board, the two new boards and `canvas.json` were published (canvas version 48) and read back identical to the repo's.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:** two boards, the empty states and confirms drawn in `main.html` only; the specs drawn as `train pipeline list` states them, with no gap.
- **Halt during a pass follows the CLI, not the app.** Since the CLI's M30 a halt taken while a pass runs is kept, so the design leaves Halt… enabled then, in the CLI's words. 4j's app disables it and says the halt is lost, which is now wrong: an app follow-up.
- **The CLI's words over the app's** where they differ ("the pass running now finishes", "the first passing cycle", the empty-list lines).
- **The empty states are reached from the older starts** (`training`, `training:datasets`, which now model a world with nothing named and no cycle), so the start options stay one-to-one with boards.
- **A failed run or pass shows the CLI's message in a toast,** the prototype's convention, where the app opens an alert.
- **The contract header adds** that the named pipelines' reads are the CLI's M30.

**Verified.**
- **The design's health check:** 50 start screens, no problems, `training:pipelines` and `training:cycle` among them.
- **Markup** balanced in every changed file; all 123 holes in the Training block resolve.
- **Served locally and opened:** each flow ran through, with no errors and no `undefined` or `NaN`.
- **Words:** 71 strings are verbatim from the recordings or the CLI reference, and 32 from 4j's views. The rest are the app's templates filled with recorded values, CLI lines found in `train.cpp`, and one composed line ("2 stages · student tiny").
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 4,059 tests and the macOS app's 834 cases passed; no code changed in this item.

**Not done:**
- **The app's Halt during a pass** still says the halt is lost (4j); since the CLI's M30 it is kept.
- **The app's Pipelines tab** still names specs from completion, not `train pipeline list`.
- **The contract board** renders taller than its canvas frame (about 8,900 px against 5,600), as it already did before this change.

### 2026-10-26 — `design-draws-track-4-additions` (maintenance item M12): the design draws track 4's other additions

**Why.** Track 4 and M5 grew the app's existing screens with states and controls the design never drew. Each item recorded it under "Not done", and 4l listed them together. Training's tabs were M11; this item is everything else, so the design is again the reference a Linux or Windows build can take whole.

- [x] **Sessions** (`lib/design/spec/html/main.html`):
  - the private conversation's keep-or-end question (before, the prototype wiped it);
  - the strip of lines held for the turn's end;
  - a card closed by its turn, Stop now showing while a card waits;
  - the read's warning row above a resumed chat's earlier turns;
  - the suite chooser (`/suite`, the header's suite name, "Choose a suite");
  - a row's ⋯ menu with Details…, Rename…, Compact… and Delete…, and the inspector's SESSION and RECALL sections with Forget.
- [x] **Models:**
  - both tabs' delete confirms showing the CLI's plan (the second button only when it names a backend), and the narration card after;
  - a backend's ADAPTERS section and sheet;
  - `MLX · vision` over the precision;
  - a paired 12B's drafter glyph, DRAFTER section and Unpair;
  - an E4B whose drafter was deleted, in the CLI's "cannot draft beside it:" words;
  - Pair a drafter…, offering what pairs or "No stored drafter pairs with …".
- [x] **Media:**
  - the install card running, failed (the recording's offline-pip words), stopped and done, behind the app's consent sheet;
  - compose's voice-model picker, its captions line with the remedy, "Planned …", the edit preview's "at most 5 minutes" with Stop, and two skipped projects;
  - the install card on `ComponentsMedia`.
- [x] **Settings:**
  - General's passed-over override, now the default world;
  - Backends & keys' vendor-run tools on the cloud rows, PROVIDERS ON THIS MACHINE with a registrable Gemini CLI, and HEALTH with its remedies and fixes.
- [x] **Training and Suites:**
  - Promote… with adapter mode, its refusals and "Change the promotion…" reopening it, and the PROMOTED VERSIONS list;
  - datasets Pull…, its replayed bar and Prepare it;
  - the Suites screen redrawn as the CLI's verdict, with Open a chat under it and Switch the session to it ("… anyway" on a suite that doesn't fit).
- [x] **Library, Tasks, Knowledge, Review and Graph:**
  - the editor read-only while saving, then its verdict;
  - MCP Remove…;
  - an interrupted task's Resume in its folder;
  - a record's RAW CONVERSATION;
  - the target sheet's lenses;
  - Graph's More menu (export three ways, the report, dedupe with Merge, delete to the empty state).
- [x] **The machine's own states** (failed reads, no binary) are reached by a new prototype prop, `apogee`: `installed` (the default), `missing` or `config-typo`.
- [x] **Three new boards:** `ScreenSessionSuite.dc.html` (`chat:suite`), `ScreenModelsDelete.dc.html` (`models:delete`) and `ScreenVideoInstall.dc.html` (`video:install`), each beside its siblings in `json/canvas.json`, the row headings widened. The README counts 53 boards.
- [x] **The contract board** gains a Sessions row for the suite (the app's own restart, since machine mode carries no suite in the app's binary) and a Code graph row for export, report, dedupe and delete. Rows for `chats info`, `datasets pull`, `config delete-mcp-server` and `knowledge info --raw` are extended. Stats went from 76 / 11 / 8 / 0 to 77 / 12 / 8 / 0, the chips matching, with no gap added.
- [x] **The canvas,** read first: its `App.dc.html`, `BuildContract.dc.html`, `ComponentsMedia.dc.html` and `canvas.json` were byte-identical to the repo's. All seven changed files were published (canvas version 49) and read back identical.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:**
  - exactly the three boards named, everything else in `main.html`;
  - the item finished in one session, so nothing shipped place by place.
- **The `apogee` prop** models what the machine decides (a missing binary, a config typo) rather than a fake flow, keeping the starts one-to-one with boards.
- **Existing boards changed to match the app:**
  - every session board gains the inspector's SESSION section;
  - Training shows two runs and the promoted versions;
  - Settings › General shows the passed-over override;
  - the Suites screen is redrawn, the design's old estimator, window picker and keep-loaded toggles removed;
  - the private empty state takes the app's current words.
- **The CLI's words over the app's** where they differ, as M11 did: the default-suite toasts, the Suites screen's suite names, `/Users/someone/…` in CLI lines.
- **States the CLI's M29–M33 changed are drawn as the app draws them today:** the footprint as text, registration through `config add-backend`, recall as its count.

**Verified.**
- **The design's health check:** 53 start screens, no problems, under each `apogee` value. 36 interactive states opened in Node came back clean.
- **Markup** balanced in every changed file. All 2,338 holes in `main.html` are plain dotted lookups. No colour is hard-coded but the modal scrim.
- **Words** checked against the app's sources, the recordings and the CLI source. The values filling sourced templates (sizes, ids, times, counts) are the design's own, as M11's were.
- **Served locally and opened:** the three new boards, and a run through each place's new states.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 4,059 tests and the macOS app's 834 cases passed; no code changed in this item.

**Not done:**
- The edit preview's five-minute timeout alert can't be reached, since the prototype's preview ends after four ticks.
- Register… for Ollama isn't drawn, since Ollama isn't in the design's world.
- The no-binary words on Training's Pipelines, Cycle and Regimes tabs, and Voice's skipped records, weren't in this item's list.
- `ComponentsMedia` renders taller than its canvas frame, as it already did.

### 2026-10-26 — `sessions-read-suite-and-refusals` (maintenance item M13): sessions and media read the suite and the refusals the CLI now sends

**Why.** The CLI's M29 made the session opening and the media verbs tell a driver what they used to keep to stderr. The app still worked from its own fallbacks, each gap failing as a test first over recordings from the branch binary:
- **A resumed chat's header and inspector said no suite,** and execute's banner never said it orchestrates. `session` now carries `suite` and `orchestrating`.
- **The suite's admission line could appear twice:** beside the app's own switch line, and again on every pause and resume.
- **A refused `-m` launch drew as "Session ended" with an exit status.** Since M29 a model that can't start is refused at launch.
- **The install consent read stderr,** not the stream's `error` that M29 now sends.

- [x] **The suite is the CLI's word.** `session`'s `suite` and `orchestrating` are decoded and held by `Transcript`. `SessionViewModel` takes the suite from that event first, then its own launch flags and the config default.
  - **The inspector** gains Suite and Orchestrating lines.
  - **The suite chooser** starts on the suite the CLI names.
  - **Execute's banner** says it orchestrates.
  - **Telling binaries apart:** a binary announcing schema `2026-10-26` or later (`MachineProtocol.namesSuite`), or sending `suite`, is read as M29's. There no `suite` means none; on an older binary it means "not said", and today's fallback applies.
- [x] **Each suite line appears once.** On an M29 binary the app's own switch line is dropped where the CLI's admission line says it. A relaunched child's launch notices that repeat the previous child's aren't drawn again.
- [x] **A refused launch is drawn as refused.** A child that fails before its `session` event becomes a "Refused at launch" card: its words are the stderr tail's last line, with Try again, and with "Choose a model…" when the launch named `-m`. A failure after the session spoke is still "Session ended".
- [x] **The consent reads the stream.** `JobProgress.error` keeps the stream's own `error`, and `InstallConsent(error:failure:stderr:)` reads it alone when one arrived, stderr otherwise.
- [x] **Compose's `--voice-model` refusal** is pinned beside the older binary's `--model` words, both kept.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:** the app's switch line yields to the CLI's admission line, and a launch refusal is drawn as the failed state with Try again.
  - **Where the app's switch line stays:** for `--suite off`, which gets no admission line, and for an unsaved conversation with turns, where it says more.
- **A missing `suite` on an M29 binary means none,** as `machine-mode.md` says.
- **The suite is kept through a pause and forgotten on a switch,** so the header neither flickers on resume nor shows the old suite mid-switch.
- **A refused suite switch draws no ended card on any binary:** 4i's put-back note carries the CLI's words.
- **When the stream's `error` names no install, nothing is asked,** even if stderr names one.
- **The preview chats** say the notices that follow `session` at once, as the binary does.

**Verified.**
- **Recorded** from the branch binary (schema `2026-10-26`) over sandboxes, the home written `/Users/someone`:
  - chats under, resumed under, switched to and off a suite;
  - three execute sessions (orchestrating, by flag, not);
  - four refused launches (`-m` unstartable, unknown, execute, resume), each `.err` and exit 1;
  - the three media runtime refusals ending in `error`;
  - compose's `--voice-model` refusal.

  Every older fixture is unchanged and still pinned.
- **42 new cases:**

  | Suite | Cases |
  |---|---|
  | `SuiteSaidTests` | 11 |
  | `LaunchRefusedTests` | 6 |
  | `TranscriptSuiteTests` | 6 |
  | `SuiteInspectorTests` | 4 |
  | `SessionSuiteTests` | 4 |
  | `ComposeRefusalErrorTests` | 3 |
  | `VideoRefusalErrorTests` | 2 |
  | `VoiceRefusalErrorTests` | 2 |
  | `InstallConsentErrorTests` | 2 |
  | `JobErrorTests` | 2 |
- **The module schemes** over 10 iterations: Session 1,070, Sessions 870, Video 240, Voice 180, Compose 260, and DataProtocol, BusinessMedia and BusinessJobs 860, all passing. The layering check passes 25 of 25, and `check-previews` finds nothing.
- **A race the first gate caught:** `SuiteSaidTests/switchSaidOnce` checked the notes as soon as the status read ready, while the admission notice is folded a moment after `session`. Under the full suite's load it lost. It now waits for the notes, and passed 30 of 30 iterations.
- **New previews:**
  - the header and inspector naming a resumed suite;
  - the switch with its line once;
  - execute orchestrating;
  - a refused `-m` session and its card;
  - consent from the stream's error in Video, Voice and Compose.
- `lib/scripts/cicd.sh --test`, run again with nothing else after the race fix: green. The CLI's 4,059 tests and the macOS app's 876 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- A switch made before any child has spoken keeps the app's line, since the library's launch-time schema read isn't consulted for it.

### 2026-10-26 — `training-reads-pipelines-and-pulls` (maintenance item M14): training reads named pipelines, the cycle's halt and datasets pull as the CLI states them

**Why.** The CLI's M30 fixed what 4j's Training tabs had worked around, and the app still worked around it:
- **Named pipelines came from completion,** with no stage plan before a run.
- **Halt was disabled during a pass,** with "A halt taken during a pass is lost when the pass records itself". Since M30 the CLI keeps it, and M11's design draws that.
- **4i's Pull… ran `datasets pull` as text,** with no bytes and its folder read from prose.

Ten of 13 new Training cases failed first.

- [x] **Named specs from `train pipeline list`.** `PipelineSpec` (`business/reads/Training.swift`) decodes `list` and `show`. Each row reads "2 stages · student tiny", and a spec's page shows `show`'s stage plan with Run…. When `list` fails (an older binary), the names come from completion, as in 4j.
- [x] **Halt during a pass, kept.** On a binary whose machine schema is dated `2026-10-26` or later, Halt is enabled while a pass holds the cycle, asked in the CLI's words. The pass's `[cycle] halted while this pass ran …` notice is drawn live, said as a toast, and stays on the Cycle tab while the halt stands. An older or unknown binary keeps today's disabled button and warning.
- [x] **`datasets pull` as a job.** On the same binaries Pull… runs `--output-format stream-json`: a progress bar with the bytes and file, Stop through the registry, and Prepare it on the `dataset.pull` document's `path`. A stopped pull says the CLI's own "cancelled -- nothing was written". An older binary pulls as text.
- [x] **The schema date reaches Training at launch** (`SessionLibraryViewModel.vocabulary`, wired by `AppViewModel`). The `train` parity row names `train pipeline list | show`.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:**
  - the spec list replaces completion, a row showing its stage count and student;
  - Halt during a pass is enabled on schema `2026-10-26` or later.
- **Telling binaries apart:** the specs by trying the read; the halt and the pull by the schema date.
  - **A development build between the CLI's M29 and M30** also announces `2026-10-26` without the fix, so it would offer a halt that is lost. No release is affected, and the constants' comments say so.
  - **The two dates live in `TrainingViewModel`** (`keepsHaltSince`, `streamsPullSince`), inside the seam. They could move beside M13's in `MachineProtocol`.
- **A `list` that fails on a new binary** (a bad config, say) falls back to completion silently.
- **The halt notice is matched by its documented prefix,** and cleared by Resume or the next pass.
- **A race in an M13 test, found by the whole-plan runs.** `SuiteSaidTests/pausedAndResumedOnce` failed 2 of 7 runs: its `ready()` helper didn't wait for the admission notice, so the first turn could overtake it. `ready()` now waits for it, test-only.

**Verified.**
- **Recorded** from the branch binary over a sandbox with the mock trainer, the home written `/Users/someone`:
  - **The specs:** `train pipeline list` and `show`, text and JSON; the empty list; the unknown-name refusal.
  - **The halt:** a pass held on its lock by a FIFO nobody read, `cycle status` and `train status` before and after `cycle halt`, the halt's answer, the drained pass ending in its notice, the next pass refused, and the reads after `resume`.
  - **The pull:** refused as a stream, and stopped with Ctrl-C while its listing waited on a loopback proxy that never answers, leaving nothing.
  - **The older shapes,** from the installed binary (schema `2026-10-25`): `list` refused, the pull's stream flag refused.
  - **Hand-made:** `datasets-pull-handmade.jsonl`, the successful stream, from `datasets.cpp`'s lines and M30's test, since a pull that lands needs the network.
- **27 new cases:**
  - `PipelinesHaltPullTests` (13), three pinning the older binary;
  - `PipelineSpecReadsTests` (5) and `PassHaltPullStreamTests` (6);
  - `CapabilitiesFromLaunchTests/trainingFollowsTheVocabulary`, `ChildrenSeenTests/pullSeen` and `ParityTests/pipelineSpecsPlaced`.
- **Repeat runs:** over 10 iterations, Training 520, App 240, Sessions 870, Session 1,070, Shell 410, and the reads, jobs and layering bundles 1,340, all passing. `build.sh test` was green over 5 of 5 whole-plan runs at 903 cases. The layering check passes 25 of 25, and `check-previews` finds nothing.
- **Nine new previews:**
  - the specs with the `skills` plan open, and with none open;
  - another's pass holding the cycle with Halt offered, Halt asking first, halted mid-pass, the notice live, and the notice kept after the pass;
  - a pull streaming its bytes, and pulled with Prepare it.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 4,059 tests and the macOS app's 903 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- The design draws the spec rows (M11), but no spec's plan page.

### 2026-10-26 — `reads-become-documents` (maintenance item M15): the app reads chat details, recall, dedupe, raw records and the footprint as documents

**Why.** The CLI's M31 gave five prose reads a JSON face, and the app still read each as text: a saved chat's Details…, recall's count line, the dedupe dry run's prose, the raw conversation cut at its marker, and the Suites fit parsed from its text. With recall read as a count, Forget erased summaries no one had seen. Eighteen of 22 new view-model and app cases failed first. The other 4 pin the older binary.

- [x] **One way to ask.** `CommandRunning.documentOrText` (`business/reads/DocumentOrText.swift`) asks for the document on a binary whose schema is dated `2026-10-26` or later (`ProseReads.documentsSince`). It falls back to the text on a refusal (exit 109, "arguments were not expected") whatever the date, reusing the schema date read at launch.
- [x] **Details…** reads `chat.info` (`ChatDetails`), shown with the text's own labels so the two agree line for line. A failure other than the refusal is shown in the CLI's words.
- [x] **Recall lists its summaries** (`RecallListing`) in the inspector and Settings, each by name and date, its text on selection or hover. Forget's question says how many and names them, and is disabled when nothing is held; it still runs `--forget --yes` as text. This fixed a latent bug: the text fallback read the *last* line, which on the new binary's text is a summary row.
- [x] **Dedupe…** draws the groups from the body (`DedupePlan`), Merge offered only when there are any and still run supervised.
- [x] **The raw conversation** reads `raw`, with `null` meaning unavailable. A document with no `raw` key falls back to the text cut at the marker.
- [x] **The Suites fit** reads the typed footprint whenever its object is present: the members' exact bytes shown as GB/MB, the verdict word the CLI's. With no object it reads the text field as before.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:**
  - JSON first on schema `2026-10-26` or later, with the text read on a refusal;
  - recall listed by name and date, its text on selection, and Forget naming what it erases.
- **The date lives in `BusinessReads` (`ProseReads`),** beside the reads it gates. M13's is in `MachineProtocol` and M14's in `TrainingViewModel`.
- **The Suites fit asks no date:** the typed object comes in the same document.
- **The sessions previews embed the `2026-10-26` machine schema,** putting the preview library on an M31 binary through its real launch read.

**Verified.**
- **Recorded** from the branch binary (and the installed one, schema `2026-10-25`, for the older shapes) over sandboxes, the home written `/Users/someone`: 34 documents.
  - **Chats:** `chats info` and its refusals; `chats recall` with three summaries, one written by the older binary with no `summary` field; Forget's JSON refusal.
  - **Dedupe:** the code graph's empty body, and a prose graph built with a mock embedder whose hash-based vectors make real but arbitrary groups.
  - **Raw:** `knowledge info --raw` with `raw`, with `null` once the archive is deleted, and the older binary silently dropping it.
  - **Footprints:** 4i's sandbox recorded again with typed footprints, a shared base and a `partial` suite for "fits as far as known".
- **38 new cases:**

  | Suite | Cases |
  |---|---|
  | `ProseReadsTests` | 16 |
  | `ReadsAsDocumentsTests` | 8 |
  | `RecallListedTests` | 2 |
  | `DedupeDocumentTests` | 4 |
  | `RawDocumentTests` | 4 |
  | `TypedFootprintTests` | 3 |
  | `readsFollowTheVocabulary` | 1 |

  `typedAndTextAgree` and `sameVerdictEitherWay` hold the typed and text footprints to the same verdict across fits, does not fit, fits as far as known, and no member holds memory.
- **Repeat runs:** each touched scheme over 10 iterations, all passing (Sessions 950, Settings 270, Graph 190, Knowledge 210, Suites 140, App 250, Session 1,070, the reads and layering bundles 1,110). The whole plan ran four times, 941 of 941 each. The layering check passes 25 of 25, and `check-previews` finds nothing.
- **Previews:**
  - Details from the document;
  - recall's summaries, chosen and not, and Forget naming them;
  - Settings' listing;
  - dedupe groups with Merge, and none;
  - raw, and raw null;
  - a shared base's exact bytes, fits as far as known, and a suite over budget.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 4,059 tests and the macOS app's 941 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- "Budget not known here" has no recording, since no sandbox can hide this machine's memory; it is pinned through the CLI's five verdict words only.

### 2026-10-26 — `rows-and-config-verbs-follow-the-cli` (maintenance item M16): list rows and config verbs follow the CLI

**Why.** The CLI's M32 and M33 put facts on list rows and finished four config verbs, and the app still worked around each:
- **A killed task read as running** in the task list (only its page knew).
- **The Backends table read every `mlx` entry's `models info`** to mark drafters (M5).
- **Settings' Register composed `config add-backend`,** with no default and no roster.
- **Permissions wrote allowed hosts without reading them.**
- **Register, Register all and the delete narrations dropped the CLI's new "default set" and "role cleared" lines.**

Twenty-two of 35 new cases failed first. The rest pin the older binary and the decoders.

- [x] **An interrupted task's row says so.** `TaskSummary.interrupted` is decoded from the row and `isRunning` leaves it out. The row says "interrupted" in the warning colour, and its menu offers Resume, which opens the task for its folder and resumes there. With no field, the row reads as today.
- [x] **Drafters from the list.** Each mark comes from the row's `draft`. A row without one counts as unpaired when any row carries `draft` or the schema is `2026-10-26`+; otherwise M5's per-row read runs. The details pane still reads the selected base's `models info`.
- [x] **Register through `providers register`.** On schema `2026-10-26`+ (`ConfigVerbs.has`), Register reads `providers register <id> --output-format json` (`ProviderRegistration`, `business/reads/ConfigVerbs.swift`). Its first line is the toast, and a card keeps every line when there are more. Older or unknown binaries use `config add-backend` exactly as before. Ollama with a model typed runs the `config add-backend … --model` the CLI itself names, since `providers register` takes no model.
- [x] **Permissions reads its hosts** through `config get tools.allowed_hosts` (`AllowedHosts`), each with Remove, read back after every change. Older binaries are never asked.
- [x] **The CLI's add and delete lines are shown.** `RoleChange` finds an M33 line, and 4e's `DeleteNarration(title:movingRoles:)` keeps the output when it does. Used by Backends' Remove, Stored weights' Register, Register all, and Remove the backend.

**Decisions made while building** (2026-10-26, each recorded for veto):
- **The defaults, taken:** an interrupted row in the warning colour with Resume from its menu; Register through `providers register` on schema `2026-10-26`+.
- **No refusal fallback for Register.** A `2026-10-26` development build from before the CLI's M33 shows `providers register`'s refusal in its words rather than retrying. The same caveat covers a pre-M32 build without `draft`. No release is affected.
- **The row stays quiet while the app's own resume of that task runs.**
- **4e's names are kept:** registrations reuse `DeleteNarration` and its card. Register all's card shows only what follows the scan's report, which the confirm already showed.
- **Stored weights' Remove the backend,** also `config delete-backend`, gets the cleared-role card too.

**Verified.**
- **Recorded** from the branch binary (and the installed one for every `-older` shape) over sandboxes, the home written `/Users/someone`: 61 documents. Fake `claude`, `codex` and `ollama` scripts stood in, so no key was written and no roster fetch left the machine.
  - **Tasks:** running, killed mid-round (`interrupted: true` beside an exhausted row), and the older list.
  - **Drafters:** a paired base, a base whose drafter was deleted (`can_draft: false` with the refusal), and an unpaired one.
  - **Registrations:** `providers register` as JSON and text for each provider, and its refusals.
  - **Hosts:** `config get tools.allowed_hosts` empty, after adding and after deleting.
  - **Add and delete lines:** add-backend and `scan --register` setting the default; delete-backend and `models delete --and-backends` clearing roles.
- **36 new cases:**

  | Suite | Cases |
  |---|---|
  | `ListRowsAndConfigVerbsTests` | 9 |
  | `InterruptedRowTests` | 4 |
  | `DraftersFromTheListTests` | 5 |
  | `RoleLinesNarratedTests` | 8 |
  | `RegisterAndHostsTests` | 9 |
  | `CapabilitiesFromLaunchTests` | +1 |
- **Repeat runs:** each touched scheme over 10 iterations (Tasks 210, Models 1,060, Settings 360, App 260, reads and layering 1,200), all passing. The whole plan passed 977 of 977 on three runs of the final state. The layering check passes 25 of 25, and `check-previews` finds nothing.
- **16 new previews:**
  - the killed row;
  - the table's drafters;
  - Remove and delete clearing roles, and Register setting the default;
  - `providers register` for codex and Ollama, and their sheets;
  - the hosts list, and the empty list.
- `lib/scripts/cicd.sh --test`, run with nothing else: green. The CLI's 4,059 tests and the macOS app's 977 cases passed, with no Swift warning.

**Not done:**
- No live pass of the app.
- A quantization's registration on the Jobs tab still keeps only its first line, so the "default set" line is dropped there.
- The CLI's text task list and the TUI still say "running" for a killed task.

### 2026-10-31 — the install sheet takes a rebuild (the CLI's M19, finished)

**Why.** The CLI's M19 gave an environment on a Python a set cannot run on (the user's: Homebrew's 3.14.5, where Kokoro never installs) a refusal naming its way out, `apogee train setup --rebuild --with voice`. The app read a refusal's command only as `train setup --with <set>`, so the install it offered failed with that refusal, and the failure was the last word. The work was written on 2026-10-21, before 4f, and sat uncommitted in its worktree; it lands in v0.2.1, ported onto 4f's shared consent.

- [x] **`MediaLibrary.installCommand`** reads `--rebuild`: a refusal naming the rebuild gives `train setup --rebuild --yes --with <set>`. The CLI asks only at a terminal, which the app is not, and the sheet is the person's answer. `MediaLibrary.rebuilds` tells a rebuild from an install, and `MediaLibrary.rebuildNote` holds what a rebuild costs.
- [x] **`InstallConsent.init?(afterFailed:failure:stderr:)`**, the one rule: a failed install whose own words name another command asks for that one next; one naming itself, or nothing, asks nothing. `InstallConsent.rebuilds` says which it is.
- [x] **Video, Voice and Compose** follow it: the failed install gives way to the question, and the refused clip, speech or composition is kept to run once the rebuild is in. Compose had no such path in the 2026-10-21 work; it shares 4f's consent, so it takes the rule too.
- [x] **`styles`' `InstallConsentSheet`** takes `rebuild:` -- "Rebuild Apogee's Python environment?", what it downloads again, that a failure puts the old environment back, and a Rebuild button -- with its own preview.

**Decisions made while porting** (2026-10-31, each recorded for veto):
- **The 2026-10-21 work's own `Consent` types and sheets were not kept**: 4f had replaced them with `InstallConsent` and `InstallConsentSheet`, so the rule went there instead.
- **Its store-test fix was already in** (`StoreJobsTests` waits for the documents its sheets read), so the branch's copy was dropped.
- **`RuntimeInstall`'s card still says "Installing the voice set"** while a rebuild runs: the words are the set's, and a rebuild reinstalls it.

**Verified.**
- `InstallConsentErrorTests/afterFailedInstall`: the rebuild named next, and nothing asked for a failure naming the same install, pip's own failure, or none.
- `VideoViewModelTests`: the rebuild parsed, `--yes` and all, and `rebuilds`.
- `VoiceViewModelTests/rebuildConsent` (new): the user's case -- the refused run's install, the install failing with M19's refusal, the rebuild offered next with nothing run before the yes, then the rebuild and the refused speech again.
- `lib/scripts/cicd.sh --test` on v0.2.1: green. The CLI's 4,061 tests and the macOS app's 979 cases passed, with no warning.

**Not done:**
- No live pass of the app.
- A rebuild's card has no words of its own (above).

### 2026-10-31 — `app-ships-with-its-release` (maintenance item M17): the macOS app ships with its release

**Why.** The v0.2.0 release, the app's first, carried the CLI's five archives and no `Apogee.app`. That was the pipeline's design: `darwin.yml` kept the app as a run artifact, its release "its own later step, on the user's word" (1d, 2026-10-20), and `release-from-pr.sh` knew one deliverable. The user's word, 2026-10-31: v0.2.0 gets its app now, and every release carries it from here.

- [x] **v0.2.0 repaired by hand, the same day** (the user's call): #11's final Darwin run (41226403105, head `0e5b0f23`, the test merge of the same two parents as the merge `b54b25e9`) still held `apogee-gui-darwin`. The zip was downloaded and checked — `Apogee-0.2.0/Apogee.app`, version 0.2.0, ad-hoc signature verified, arm64 — attached to the release as `apogee-gui-darwin.zip` (sha256 `73d35d5a…`, matched after upload), and the release notes amended in six places to say the app is among the downloads.
- [x] **`build.sh package`** writes `build/<target>/apogee-gui-darwin.source` (`commit`, `tree`), the CLI's `package.sh` format, and **`darwin.yml`** keeps it in the artifact beside the zip.
- [x] **`release-from-pr.sh` step 4d**: `changed.sh gui-darwin` against the latest release. Changed: the newest successful `darwin.yml` run of the head (`event=pull_request`; a re-cut: of the commit, any event) holding an unexpired `apogee-gui-darwin`, its `.source` tree equal to the released tree, the zip's `Apogee.app` saying the version (its `Info.plist` read with `plistlib`) — or nothing is published, saying why and how to re-cut. Unchanged: the latest release's zip, copied; a latest release carrying none gives none, said. The zip joins the assets of the one `gh release create`.
- [x] **A latent break fixed**: with the app on a release, the CLI's copy path (4b) took `apogee-gui-darwin.zip` for a CLI archive, so the next CLI-unchanged release would have stopped on "holds no apogee binary". 4b now leaves `apogee-gui-*` to 4d.
- [x] `ci.yml`'s `tag and release` comments and the CLI `DEVELOPER.md` release steps name the app; the GUI ROADMAP's parked idea became this item.

**Decisions made** (2026-10-31): the asset is `apogee-gui-darwin.zip`, the artifact's name; the item sits in the GUI's Maintenance queue, changing the repo-wide release machinery the CLI docs record; and three defaults, taken — a re-cut whose app changed needs a Darwin run at the commit (`gh workflow run darwin.yml --ref stable`, `make release` unchanged); a CLI-style copy from a release with no app publishes without one, said; and verification by a stubbed-`gh` harness, since only builds from now on carry the `.source`.

**Verified.**
- A scratch harness ran the real script against this checkout's commits with `gh` and `latest-release.sh` stubbed. **Changed and matching**: both deliverables attached, the `--publish` call's `gh release create` carrying the CLI archive and `apogee-gui-darwin.zip`, the Darwin lookup asking `event=pull_request` for the head. **Refused, nothing published, each saying why**: the app's tree differing, no Darwin run, the artifact expired, no `.source`, the app saying 0.1.0. **Copied**: CLI and app from a release carrying both (two assets), and the CLI alone from one carrying no app. **The re-cut** at the branch head: the Darwin run looked up by the commit, both attached. **The latent break**: the script before this change, on the copy scenario, stopped with "apogee-gui-darwin.zip holds no apogee binary".
- A Python plist read from a pipe failed in the harness's first run (`plistlib.load` needs a seekable file); it reads the bytes first now.
- `bash -n` on both scripts. `shellcheck` is not installed on this host.

**Not done:**
- The build path is proven on the stubbed `gh` only: the first real proof is the next release pull request's rehearsal (`gh workflow run CI --ref <branch> -f release_rehearsal_pr=<PR>`), the first whose Darwin artifact carries a `.source`.
- Notarization and a Developer ID stay out (the 2026-10-20 call).

### 2026-11-01 — the session reads the CLI's `tool_call` (beside the CLI's 56a)

**Why.** The CLI's 56a (`apogee acp`, [its record](../cli/MILESTONES.md#milestone-as--apogee-in-xcode)) grew machine mode a `tool_call` event for every driver: each dispatched call's state, `pending`, `running`, then `done` or `failed`, keyed on the model's call id -- at least three events a call. The app's decoder had no case for it, so each decoded as `unknown`, and the transcript keeps an unknown event as a quiet row ("apogee said something this app does not know yet: tool_call"), with nothing folding repeats. A development build driving an `apogee-dev` from v0.2.1 would have drawn three or more of those rows for every tool call. 56a's review found it, and that no item owned it: 5a classifies `acp` and nothing more.

- [x] **`DataProtocol`**: `ProtocolEvent.Kind.toolCall(ToolCall)` -- `id`, `name`, `state` as written (a state a later build adds kept as it is), `target` when the tool names one. One missing its `id`, `name` or `state` is kept as `unknown`, as every known type is.
- [x] **`Transcript`** folds a `toolCall` into no row. The call is drawn by its `tool_status` line (`[tool] <name>`) in the activity row, which the CLI keeps writing, so the session reads as it did before the event.

**Decisions made** (2026-11-01, recorded for veto): built with the CLI item that grew the event, through this home's docs flow, as the CLI's M19 rebuild was on 2026-10-31 -- the conservative route of the two the review offered, since it changes nothing a person sees; the other was a GUI backlog item, with the noise standing until it shipped. A card per call, as an ACP host draws one, is not drawn: the design has none.

**Verified.**
- `EventDecoderTests/toolCall` (new): a pending call with its target, a done call naming none, a later state kept as written, and one with no id kept as `unknown`.
- `TranscriptTests/toolCallsAddNoRow` (new): a turn with a read's three states and a call to no such tool folds to the same rows as the turn without them -- the user's line, the activity with `[tool] read_file`, the answer -- and ends ready.
- `lib/scripts/cicd.sh --test`, with the CLI's 56a: the CLI's 4,116 tests passed (one skipped, no `pdftotext`). The app's run had one failure, `JobGroupTests/stopEndsTheJob` (a grandchild's PID file not seen within its 2 s wait, the CLI's suite just ended), which nothing here touches: it passed 3 of 3 alone, and the app's whole suite then passed through `cicd.sh --app darwin --test`, 981 of 981 cases (979 before), with no Swift warning.
- Run again with the CLI's last 56a fixes, which end a call stopped at its permission question `failed` rather than leave it `pending` -- a state this decoder already reads, so nothing here changed: the full gate's own app run passed 981 of 981 (the xcresult's `totalTestCount`), no failure.

**Not done:**
- No live pass of the app (M18 has not shipped).
- The recorded `mock-actor.jsonl` predates the event; its next re-recording (`scripts/capture-fixture.sh`) will carry `tool_call` lines, which now decode, so `EventDecoderTests/recordedStream` stays green.

### 2026-11-26 — `listed-name-reaches-the-verb` (maintenance item M21): a listed name reaches the verb as listed

**Why.** The app lists what the CLI lists, and the CLI writes stores and datasets named `-x`, `-h`, `--graph` or ` sp` after `--` today; older configs and hand-edited JSONC keep backends named so. The app then acted on such a name by passing it before any `--`, and the CLI's parser (CLI11) read a dash-led one as an option before the verb ran. Measured 2026-11-26 against the built CLI in a sandbox:
- a `-x` collection's page never loaded (`embed info -x` exits 106, "Run with --help for more information.");
- deleting a dataset `-h` printed the verb's help with exit 0, which the app toasted as success, the dataset kept;
- Ingest more… into ` sp` trimmed the name and wrote and registered a different store `sp`;
- `config rename-backend -x <new>`, the way out the CLI's own edits point to, exited 106.

This revises 4g's record, which left "typed names in create, rename and targets, which the CLI validates" before `--`: most names are read back from the CLI's listings, not typed, and for a dash-led one the CLI's validation never runs, because the parser refuses first. This item builds the seam and moves the rows where a person met harm; APP-M23 moves every other site.

- [x] **`Argv.line(_:options:names:)`** (`business/reads/Argv.swift`): the command, then its typed options (`Argv.Option`: `.flag`, `.value`), then -- when there are names -- `--` and the names, so a line holds one end of options. An option the binary takes a following `--` as its own end is moved before the others: `endOfOptionsEaters`, by command, from the binary's recorded verdicts, never from the help's ` ...` (`agents create --mcp` shows one and eats nothing). `positionals(of:)` reads the words after `--`. `shown(_:)` renders the line a person types: options, then names, `--` only before a dash-led name, each word a shell would split or lose quoted. An option value that is itself `--` is written as one word, `--name=--`. `text`, `adding` and `options(of:)` stay.
- [x] **Collections:** ingest, the two deletes, `embed info` and search put the collection after `--`. A name Ingest more… hands in is kept byte for byte while the field still holds it (`IngestForm.name`); typed text is trimmed. `ingest()` selects the name the line passed.
- [x] **Graph:** the list is the binary's completion asked after `--` (`__complete graph stats -- ""`), every candidate kept as written, a description after its tab dropped, no name filtered for its dash. Stats, update, build, communities, both dedupes and delete put the graph after `--`. The option-value sites (query, explain, report, export) go through the builder with their lines unchanged. New graph runs `graph build --source <folder> --graph <name>`, since `--source` eats a following `--`.
- [x] **Training:** a dataset's delete (`datasets delete --yes -- <name>`), create (`createArguments`) and synthesis put the name after `--`. The pipelines' completion fallback keeps its candidates as written.
- [x] **Models, the Backends tab:** a rename (`Renaming.arguments(to:)`), `models info` (the details, the drafter read, an offered drafter), delete, remove, Unpair, a drafter paired from its base, a role (`RoleAssignment.arguments(pointingAt:)`) and the adapters edit put the backend after `--`. The adapters sheet's line names the backend once (`AdaptersForm.shown`).
- [x] **The lines a person reads are the lines that run,** each from its argv with `Argv.shown`: the collection and record delete dialogs and the ingest sheet; the Graph delete, dedupe and New graph lines; Training's sheets and confirm dialog; the Backends tab's delete and remove dialogs, the pair, rename and adapters sheets, and the Unpair, Pair and adapters tooltips. The static builders behind them are `RecordsViewModel.deleteArguments`, `GraphViewModel.deleteArguments`, `dedupeArguments` and `buildArguments`, and `ModelsViewModel.deleteArguments`, `removeArguments` and `unpairArguments`.
- [x] **Recorded from the built CLI** (`apogee 0.2.2`, `b83a533c`) over sandbox homes, `HOME` and `APOGEE_HOME` both scratch, the home written `/Users/someone`, a second run byte-identical:
  - `argv-end-of-options-verdicts.txt` (61 lines): each candidate eater directly before `--` and earlier, every line this item builds with a dash-led name, and today's shapes refused;
  - the dash-named stores' `embed list`, three `embed info`s and the Graph completion; a `-x` backend's `models list` and `models info`; the datasets' help and delete; the rename's output and the delete-backend refusal;
  - the store-command verdicts' three rename lines again in the new order, through `refresh-store-commands-fixture.sh` run from a scratch copy with the built binary, the other 160 unchanged;
  - the drafter-pairing verdicts: 3b's and M5's sandbox rebuilt from the CLI's own test configs (`tests/support/draft_head_configs.h`) and a placeholder mlx-vlm environment reproduced all seven recorded verdicts byte for byte. The base side's lines were then recorded in the new order: the two pairings, the refused cross-width pairing and Unpair. The file holds 9 lines, the store side's five unchanged.

Decisions (2026-11-26), each for veto:
- **The recorded decisions:** specced from the CLI's M45/M46 investigation and a sandboxed investigation with two skeptics and a critic; maintenance, as M21, ungated, gating M23; split three ways (this seam and the reachable rows, M22's job notes, M23's every other site); no CLI change, since `--` reads the same on every shipped binary and `graph build --graph` exists since v0.1.4.
- **The document's five defaults, taken as stated:** no app-side check of typed names; a listed name passed and selected byte for byte, only typed text trimmed (a listed name edited in the sheet counts as typed), the Graph list's trim gone too; the dialogs show `Argv.shown`, `--` only before a dash-led name; the Graph list's `--` ask does not wait for CLI-M45; a CLI refusal after `--` is enough for the config entries it refuses.
- **`Argv.shown` quotes what a shell would split or lose** *(flagged; the document left quoting open)*. An empty word is shown as `""`. Whitespace, quotes, `$`, globs, operators, `#`, `~`, zsh's `^` and a leading `=` go in single quotes. The review checked the quoting round-trips through `sh`, `bash` and `zsh`.
- **The eater set is keyed by command** (`embed delete --source` takes one value; `graph build --source` eats). It holds APP-M23's eaters too, so that item inherits a complete set: `graph build --source`/`--lang`, `models convert --register-with`, `review targets add --skills`, `mcp create --args` and `video generate --lora`. A line whose only options eat has no safe order. That is documented and pinned by a test: the caller names the thing another way.
- **An option value that is itself `--` is written as `--name=--`** *(found in review: a graph named `--`, now listed, broke `adding`)*. Probed: the verb reads `--` as the name.
- **Every line these rows show comes from their argv,** beyond the document's list, since each would otherwise show the old order. Graph's option-value sites and the offered drafter's `models info` moved too, so Graph and the Backends tab keep no hand-ordered array; neither is on APP-M23's list. `DeletePlan`'s plan read stays APP-M23's, as its Evidence lists, so Delete… on a `-x` backend still stops at the plan read until then.
- **New graph's monitor label reads `apogee graph build`.** `ChildRegistry`'s label stops at the first option, and the label is APP-M23's to build from `Argv.shown`.
- **The previews answer a `models info` read after `--` too** (`ModelsPreviews.afterEnd`): the Backends tab and Stored weights share preview homes, and only the Backends tab moved. The review found one details preview over the store's home reading nothing, and it was fixed.
- **`CollectionsViewModelTests/ingest` waits for its read-back.** Its moved expectation inherited a race under load, the one M20's record names, and it failed 2 of 10 iterations before the change and none after.
- **The recording scripts stay in the scratchpad.** APP-M23 brings the refresh paths: a verdict sweep, the drafter verdicts' refresh, and the store script taking the binary as a required argument with `HOME` set.

**Verified.**
- **Red first.** Each new suite was run on the code before its change and failed: Collections 7 of 8 (only the listing passed), Graph 6 of 6, and Training, Models and `Argv` on the missing API.
- **35 new cases** (Swift Testing, hermetic). A name before `--` is scripted to answer CLI11's refusal (exit 106, or the verb's help), and after `--` to answer the recorded document.
  - `ArgvTests` +7: order and one `--`, eaters moved, a value that is `--`, positionals, `shown`, the eater table equal to the one the recorded verdicts derive, today's shape refused.
  - `CollectionNamesTests` 9: the list byte for byte; `-x`, `--graph` and `-h` pages load; search; Ingest more… into `-x` and into ` sp`; deletes and the dialog line; a typed name trimmed.
  - `GraphNamesTests` 7: the completion after `--` and kept as written; a description dropped; choose; every act after `--`; update; the shown lines; New graph and the CLI's refusal of `-g` in its words.
  - `DatasetNamesTests` 4: `-h`'s delete toasts `removed.`; create; synth; the candidates.
  - `BackendNamesTests` 7: the rename reaches the verb; the details load; a refusal in the CLI's words; delete, unpair and roles; the dialog lines; the adapters line; pairing.
  - `KnowledgeViewModelTests` +1: the record delete's line.
  - Every existing expectation that pinned an M21 line moved to the new order, in Knowledge, Graph, Training, Models and the app's `ChildrenSeenTests`. `StoreJobsTests.pinned` reads `Argv.options(of:)`.
- **Repeat runs:** the new suites and the Knowledge bundle, 10 iterations, every new case passing each time. The two Knowledge flakes M20 recorded showed there (`CollectionsViewModelTests/ingest` 2 of 10, `RecordsViewModelTests/capture` 1 of 10); the first is fixed above, and the second is untouched by this item.
- **The review** (a fresh reviewer over the working tree): no critical finding. Its important one (the store-home preview) and its minor ones (a value that is `--`, the `=` and `^` quoting, the tooltips, the rename sheet's line, `--graph`'s page, New graph's blank-name line) were fixed; the monitor label is recorded above.
- **The gate** (`lib/scripts/cicd.sh --test`, run alone, on the final code): green. The CLI's 4,575 of 4,575 tests passed, two skipped as at the run's baseline (no `pdftotext`; the write guard's extended attributes). The macOS app's Release build was signed ad hoc and verified, then **1,312 of 1,312** cases passed by the result bundle's `totalTestCount` (1,277 before; 35 new), none skipped. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`. The layering check held, and the log holds no Swift warning. Xcode, open on this Mac, re-saved one line of `project.pbxproj` during the run (the product reference renamed "Apogee Dev.app"): not this item's, and restored to the committed text.

**Not done.**
- **The user's look** (optional): on "Apogee Dev" (`lib/src/darwin/scripts/build.sh open`, driving `apogee-dev`), over a home holding a `-x` store (`apogee-dev embed ingest -- -x <file>`), select it: the page draws, and Delete… removes it. No app was launched in this run.
- **Every other site, the layering rule and the verdict sweep** are APP-M23's, now unblocked.
- **The design prototype's mirrors** of the Collections argv (`CollectionsViewModel.ts`) are a design follow-up, as the item's Out of scope says.
- **Not run:** CI's rows, which wait for a push.

### 2026-11-26 — `jobs-notes-reach-the-person` (maintenance item M22): a job's notes reach the person

**Why.** When a job exits 0, the app showed one stdout line and never read stderr. The CLI says what a person must know about a finished run on stderr, in its house voice (`apogee <verb>: …`), and keeps the exit at 0 by design. Measured 2026-11-26 against the built CLI in sandbox homes:
- `embed ingest -- 'my notes' …` exits 0 with stdout `1 file(s), 1 chunk(s)` and stderr `apogee embed: could not register 'my notes' in config -- …`. The config is untouched, so the collection forgets its chunking. The app toasted the stdout line and dropped the note.
- `graph build -- 'my notes'` says `could not register` and `could not set graph.enabled on 'my notes'`, so retrieval won't use the graph. A config-less home's ingest says `not registered in config -- … cannot open config file`. A capture in a validating suite says `apogee knowledge: validated by utility (checker): the record agrees with its source`.
- Even the 8 KiB stderr tail lost a note: a 150-file `embed ingest --graph` writes 9622 bytes in 153 lines, with notes at lines 1, 152 and 153, and its tail starts mid-line (`xt (file 21/150, chunk 21/150)`), the first note gone.

This revises three records. 1b's stderr "never shown" (above) and 1i's "the busy line is sampled from the stderr tail" still hold for every child, but a supervised job now also reads its stderr as lines for its notes. 2b's "the jobs core reads stderr as a bounded tail" is the same: the console's tail is unchanged, and its job also carries notes it does not show yet.

- [x] **Infrastructure: stderr as lines, opt-in.** `ChildCommand.framesErrors` (false unless asked) asks for `RunningChild.errorLines`, an `AsyncStream<String>` that is `nil` for every child that doesn't ask, through a protocol-extension default. `ProcessSpawner` then frames stderr with a second `LineFramer`, beside the unchanged tail. Each line is cut at `errorLineLimit` (4 KiB, `LineFramer(maxLine:)`: the first bytes kept, the rest up to the newline dropped). Lines are said under the child's lock, and `closeErrors()` says the last unended line and finishes the stream before the exit's waiters resume, the failsafe path included. `BoundedTail.cut` says bytes were dropped. Every other child -- sessions, reads, commands, version probes -- behaves byte for byte as before.
- [x] **Business: `JobNotes`** (`business/jobs/JobNotes.swift`). `isNote(_:)` is `apogee`, then one or more lowercase words (a letter first, then letters, digits, `-` or `_`), each after one space, then `: `. It is never the verb-less `apogee: …` line (Settings › Health shows it) and never `[tag] …` narration. The value keeps the first 20 notes in order, word for word, and `more` counts the rest; `shown` adds one line counting them. `init(in:)` reads a tail, skipping a cut first line, since a fragment is never a note. `SupervisedJob.start` sets `framesErrors`; a task collects notes from the lines as they come, and `pump` awaits it before `.ended`. `JobEnd.notes` comes through `init(…, notes: JobNotes? = nil)`, resolved in the body as `notes ?? JobNotes(in: stderrTail)`, so the 64 `JobEnd(` call sites and the scripted children keep compiling and fold their tails. `JobProgress.notes` is set only when the status becomes `.done`. A failure's words are still stderr's last line, and a stop keeps none.
- [x] **`styles`' said-card** (`styles/Components/SaidCard.swift`, `SaidCard(title:lines:dismiss:)`). Models' `DeleteNarrationCard` is promoted here (ADR 0002): a title, every line as printed in secondary text in the code font on the code background (never a warning colour), and Dismiss, with a styles preview. Models draws its narration on it unchanged, and its five narration previews moved to `StoreView.swift`.
- [x] **Collections:** an ingest that succeeded keeps `doneNotes` (`DoneNotes`: its collection and its notes) on that collection's page, titled "What the ingest said". The toast stays stdout's first line. The card clears on Dismiss, the next ingest, another collection chosen, or a refresh that drops the selection. A failure is the alert, as before, with no card.
- [x] **Records:** a capture's or a reindex's notes stand above the list ("What the capture said", "What the reindex said"), cleared on Dismiss or the next run. The toast is unchanged (`Captured kr-…`).
- [x] **Graph:** a build, update, communities or merge keeps `doneNotes` for the graph it ran on, under the header ("What the rebuild said", "What the build said", "What finding communities said", "What the merge said"). It is kept apart from the run's toast and a dropped node's. It is shown while its graph is the one chosen, and clears on Dismiss, the next run, `choose(_:)` of another graph, or a read that no longer lists its graph, never on a node's selection. A graph chosen while the run goes keeps the notes for the run's graph, shown once that graph is chosen again. `PresentationGraph` now depends on `InfrastructureProcess`, as Knowledge does, so its previews can end a recorded run.
- [x] **Named previews:** "Collections after an ingest that left a note", "Records after a capture that left a note", "A rebuild that left a note", and the said-card's own. Each is over the recordings, copied byte for byte into the modules' `PreviewDocuments`, with a preview job that ends (`recordedRun`).
- [x] **The design drew it first** (`lib/design/prototype/`, as M11 and M12 drew theirs; no design-queue sibling):
  - `business/jobs/JobNotes.ts` mirrors the rule, `JobEnd.notes` and `JobProgress.notes`;
  - `BoundedTail.cut`, and the stand-in's `ReplayRules.errors`, stderr as lines, as the Mac's supervisor frames them;
  - the said-card is promoted (`styles/Components/SaidCard.tsx`, its preview `styles/Previews/SaidCard.preview.tsx`), with Models on it;
  - Collections' ingest and Records' capture are ported from toast stubs to supervised runs over the stand-in (`runIngest`, `runCapture`, with the Mac's run line). The header's Ingest… and Capture… still say the old sheet toasts, since the sheets are a follow-up;
  - Graph keeps its notes;
  - three presets read the recordings: `knowledge:ingested-with-a-note`, `knowledge:captured-with-a-note` and `graph:built-with-a-note`, each with its gallery frame and named preview;
  - the contract board gains a ready KNOWLEDGE row and a ready CODE GRAPH row for a finished run's notes (89 ready);
  - `lib/design/main.html` is rebuilt.
- [x] **Recorded from the built CLI** (`apogee 0.2.2`, `b83a533c`) over sandbox homes (`HOME` and `APOGEE_HOME` both scratch, `env -i`, stdin `/dev/null`, mock backends), the home written `/Users/someone`. They are committed to `tests/business/jobs/Fixtures/` as `.out`, `.err` and `.exit`, and a second run was byte-identical but for the capture's record ids:
  - notes that survive CLI-M46: `embed-ingest-no-config` (`c6`), `graph-build-source-gone` (`c4b`: New graph's line over a graph whose second tree is gone), `knowledge-capture-validated` (`c2`);
  - the collection-name class: `embed-ingest-unregistrable` (`c1`), `graph-build-unregistrable` (`c7`), `knowledge-capture-unregistrable` (`c8`);
  - the long run `embed-ingest-graph-many` (`c5`), exactly as the investigation measured it: 9622 bytes, 153 lines, notes at 1, 152 and 153;
  - guards: `embed-ingest-registered` (`c1b`), `embed-ingest-legacy-yaml` (`c3`, the verb-less line alone) and `graph-update-source-gone` (`c4`, the stdout remainder that CLI-M58 moves);
  - a failure: `embed-ingest-no-config-graph` (`c6b`, exit 1);
  - read back in the same sandboxes, for the previews, tests and presets: `embed-list-my-notes.json`, `embed-info-my-notes.json`, `graph-stats-my-notes.json`, `graph-report-my-notes.json`, `graph-explain-my-notes.json` and `knowledge-list-validated.json`.

Decisions (2026-11-26), each for veto:
- **The recorded decisions:** specced from CLI-M46's Out of scope, a sandboxed investigation, two skeptics and a critic. It is maintenance, as M22, beside M21 and built after it, with no gate. The design draws it here. Warnings on stdout go to the CLI (CLI-M58, M59, M60), and CLI-M58 waits on this item.
- **The document's seven defaults, taken as stated:**
  - a note is the house shape on a run that exited 0, word for word and in order, the first 20 with a count, never `apogee: ` or `[tag] …`;
  - notes go on a card on the place's page, the promoted narration card, neutral, with the toast still the outcome line;
  - stderr is read as lines in Infrastructure, opt-in for supervised jobs alone, each line capped, the tail and the busy sampler kept;
  - a failed run shows no notes;
  - the card is on Collections, Records and Graph, and the other done paths are a follow-up;
  - stdout warnings are not covered (the CLI's M58);
  - nothing waits on CLI-M45 or CLI-M46.
- **The house prefix is relied on, unpinned.** The CLI writes `apogee <verb>: ` as a string literal at each site (`embed.cpp`, `graph.cpp`, `knowledge.cpp`), partly pinned by its tests (`suites_e2e.sh`) and documented nowhere. The app already decides on it at `RuntimeInstall` (an install's `apogee ` lines) and `RecordsViewModel.neverCaptured`. The rule keys on the shape, never the words: the same `graph.enabled` note reads differently in two homes (`c7`, `c5`).
- **"Lowercase words" take digits, `-` and `_` after a letter** *(the item's build)*, so `apogee set-default: …` and `apogee mcp serve: …` are notes. Two spaces, a capital, a missing space after the colon, or an indent make no note.
- **The line cap is 4 KiB** (`ProcessSpawner.errorLineLimit`) *(the item's build)*: past any note the CLI writes, and bounding a runaway line.
- **The cards' titles are the app's words** *(the item's build)*: "What the ingest said", "What the capture said", "What the reindex said", "What the rebuild said", "What the build said", "What finding communities said" and "What the merge said". Past 20 notes, one line reads "… and N more notes".
- **A card belongs to its place's subject** *(the item's build)*. Collections draws it only on its collection's page. Graph keeps it for the run's graph, through the same graph chosen again and through a graph chosen while the run went, and drops it when another is chosen or its graph leaves the list (found in review: a choice made mid-run first lost the notes). Records names no selection, so only Dismiss and the next run clear it.
- **`PresentationGraph` depends on `InfrastructureProcess`** *(the item's build)*: its previews end a recorded run with a `ChildExit` and a `BoundedTail`, as Knowledge's do. `project.pbxproj` gained the dependency and its link (15 lines).
- **The said-card is `SaidCard`** *(the item's build)*, in the app and the prototype. Models' five narration previews moved to `StoreView.swift`, where the card is drawn; the prototype's one moved to the styles preview with a run's notes beside it.
- **Read-backs were recorded beyond the Testing list** *(the item's build)*, in the same sandboxes, so every preview, test and preset reads what the CLI read after the run. `knowledge-capture-validated` was re-recorded with its list; its record id changes per run.
- **The prototype ports the runs, not the sheets** *(the item's build)*. `runIngest` and `runCapture` are what the Mac's sheets call, driven by the presets. The header buttons keep the old sheet toasts, since the old prototype has no sheet to port. The new lines use the Mac's M21 shape (`--` before the names). The prototype's older Collections and Graph lines stay M21's design follow-up.
- **The preset walk exempts the said-card's lines from its `null` check** *(the item's build)*: the CLI's own note ends "and not null", which is its word, not an unread value.
- **The stand-in frames stderr as the supervisor does** *(the item's build)*: `ReplayRules.errors`, so a replayed run's notes come from every line, as the Mac's do, and a config refusal's replay carries its own lines.

**Verified.**
- **Red first.** Each new suite was run on the code before its change and failed on the missing API: the process suite (`BoundedTail.cut`, `LineFramer(maxLine:)`, `errorLines`), `JobNotesTests` (`JobNotes`), the Knowledge and Graph notes suites (`doneNotes`). The review's case, a graph chosen while the run goes, failed before its fix.
- **42 new cases** (Swift Testing, hermetic: recorded runs, scripted jobs, real `/bin/sh` children, no window, no apogee binary):
  - `ProcessSpawnerErrorLinesTests` 5: not asked, no lines; asked, whole lines across writes with a CRLF trimmed, the last unended line said, the tail unchanged; the cap; the failsafe with a grandchild holding stderr; every line said before the exit is answered.
  - `LineFramerTests` +2 (the cap, and none) and `BoundedTailTests` +1 (`cut`).
  - `JobNotesTests`: the rule table, each recording's notes, the YAML line, `c5`'s cut tail giving 2 notes and never a fragment, a whole tail, the limit and `shown`, the folds (done, others, guards, a failure, a stop), a real child through `JobStarter(spawner: ProcessSpawner(), folder:)` catting `c5`'s stderr (all 3 notes, the tail lacking the first and `cut`), and a scripted end reading its tail.
  - `CollectionsNotesTests` and `RecordsNotesTests`: `c1` and `c6` toast `1 file(s), 1 chunk(s)` and keep the note; `c1b` leaves none; Dismiss, the next ingest, another collection and a dropping refresh clear it; `c6b` is the alert with no card; `c2` and `c8` toast `Captured kr-…` and keep the line; a reindex's title; the next run and Dismiss clear it.
  - `GraphNotesTests`: `c7` toasts its last line and keeps both notes; New graph over `c4b` keeps the warning and never the parse line; `c4`'s update leaves none; a node's selection keeps the card and another graph drops it; a graph chosen mid-run keeps the notes for the run's graph; a read that no longer lists the graph drops them; the next run and Dismiss; the dropped node's toast apart; the merge's title; a failure.
- **Repeat runs:** the five new suites, 10 iterations each, every case passing each time.
- **The design's local gate** (`npm run check` in `lib/design/prototype/`, after `npm run build`): green: the typecheck, 1,959 unit tests (1,915 at the run's start), the layering check's 79, the staleness check's 19 (`main.html` current) and the 220 Playwright tests that open the built file from disk.
- **The review** (a fresh reviewer over the working tree): no critical finding. Its important one was fixed with a test: a graph chosen while the run went lost the run's notes, since the read-back cleared any graph's but the one shown. Its minor ones were fixed too: doc comments on the `DoneNotes` members and `LineFramer.init(maxLine:)`, a test that the lines are done before the exit is answered, a redundant clear in `build(name:folder:)` dropped, and the two follow-ups written down as ROADMAP ideas (the darwin "Every done path shows its notes", the design's "Knowledge's ingest and capture sheets").
- **The gate** (`lib/scripts/cicd.sh --test`, run alone, on the final code): green.
  - The CLI's 4,575 of 4,575 tests passed, two skipped as at the run's baseline (no `pdftotext`; the write guard's extended attributes).
  - The macOS app's Release build was signed ad hoc and verified.
  - **1,354 of 1,354** cases passed by the result bundle's `totalTestCount` (1,312 before; 42 new), none skipped. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`.
  - The layering check held with Graph's new edge, and the log holds no Swift warning.
  - `project.pbxproj` holds only this item's 15 lines; Xcode re-saved nothing during the run.

**Not done.**
- **The user's look** (optional): on "Apogee Dev" (`lib/src/darwin/scripts/build.sh open`, driving `apogee-dev`), ingest a file into a collection named `my notes`. The page shows the CLI's note on the card, and the toast says `1 file(s), 1 chunk(s)`. No app was launched in this run. The design's three presets open from `lib/design/main.html?start=knowledge:ingested-with-a-note` (and `knowledge:captured-with-a-note`, `graph:built-with-a-note`).
- **Every other done path** (Training, Settings' fix, Sessions' compact, the Downloads card, the console's tail) gets the notes from the core but does not show them yet: the follow-up "every done path shows its notes".
- **Warnings on stdout** are CLI-M58's, released by this item. Re-recording `graph-update-source-gone` as a note once it ships is this queue's chore.
- **A remote job's notes** are APP-7c's to fill from a server job's warnings.
- **Not run:** CI's rows, which wait for a push.

### 2026-11-27 — `every-name-the-app-passes-is-read-as-a-name` (maintenance item M23): every name the app passes is read as a name

**Why.** M21 built `Argv.line` and moved the rows where a person met harm. About 95 other sites in 24 files still passed a name, path or id before any `--`, and the CLI's parser (CLI11) reads a dash-led one as an option before the verb runs. Measured 2026-11-26 against the built CLI in sandboxes: 78 of 81 name positions probed with `-x` were refused, and a typed `-h` in a create form printed the verb's help with exit 0, which the app toasted as success. This item moves every other site onto the builder and adds the three checks that keep the rule.

This supersedes 4g's record, which left "typed names in create, rename and targets, which the CLI validates" before `--`: for a dash-led name the CLI's validation never ran, because the parser refused first. Every positional the app passes now goes after `--`.

- [x] **Every argv on the builder.** Library (agents, symphonies, MCP servers, the preset's registration), Review (a ref, a target, a skill), Tasks (ids, a recipe, a goal), Sessions (a chat's delete, title, info, compact and show), Suites, Voice, Settings and Xcode (a provider, a key's provider, a permission, a host, a plain key and its value, the video default, a key path held in a variable), Records (an id, a link's ref, a branch, a question), Training's remaining runs (run, promote, rollback, eval, a regime, a pipeline's run, resume, show and status, a pull, a prepare), Stored weights and the Jobs tab (register, pair, unpair, the embedding role, delete and its plan, rename, the video default, convert, quantize, repair, a pull), and in Business ClipForm, ComposeForm, the install line `train setup`, `SavedChat`'s read and `MCPPreset.registration`. A later option goes through `Argv.adding` -- every stream flag and JSON flag -- never `+`.
- [x] **The options that eat `--`.** ClipForm passes `--lora` first: `-o O --lora L -- '-dash first'` exited 109 on a binary that does not stream. Review keeps `--repo`/`--owner` last, after `--skills`. Two eaters were found by this item's probes and join `Argv.endOfOptionsEaters`: `review mr --skills` and `models pull --register-with`. A GGUF conversion with levels passes `--register` beside `--register-with`, which the CLI says it implies: with nothing else to follow it, a dash-led set was refused.
- [x] **The readers by position** read `Argv.positionals(of:)`: a resume's target (`TasksViewModel.resumedTask`), the registered name, a pull's reference and the name registered after a quantization. The busy labels in Settings and Xcode are the line through `Argv.shown`, never its first three words. The monitor's label (`ChildRegistry.label`) keeps 4g's shape through `Argv.shown`: the command's words, then its names and text, a dash-led one after `--`, a word a shell would split quoted. `BusinessJobs` now depends on `BusinessReads` for it (`project.pbxproj`, 15 lines).
- [x] **Every line a person reads is the line that runs**, built from its argv with `Argv.shown`: the Sessions delete and compact dialogs, the info and rename lines; Stored weights' delete, remove and rename dialogs, its caption, tooltips and sheets; the Models roles line; and beyond the item's list, Library's create sheet and remove dialog, Review's dialogs and sheets, Tasks' typed line (`NewTaskForm.typed`), Training's tooltips and the resume's hold, the Knowledge, Compose, Video, Voice and Downloads sheets, the execute door, Settings' key and register lines, the Xcode pane's, and the Suites tooltip.
- [x] **The layering rule** (`argvViolations`, beside M20's `dialogViolations`, in `LayeringCheck.swift`). An array literal whose first element is a command word (`command-words.txt`) holds only string literals opening with their author's text, read from the source at the positions `code(_:)` blanks. Nothing but a list of such literals is added (`+`, `+=`, `append`, `insert`) to a line literal or to a name declared from one: a member by the tree's public names, a bare name by its file's. Nothing is added to a line `Argv` built. Planted miniatures fail at their lines: `["embed","ingest",collection,path]`, `role.verb + [backend]` (`verb` declared in another file too), `arguments += ["--from", record]`, `line + ["--json"]`, `line + names` and `line + (name.map { [$0] } ?? [])`. The builder's shapes, literal lines, `__complete` asks, dictionaries, subscripts, strings and comments hold. It failed 251 sites in 27 files before the move.
- [x] **The verdict sweep.** Each place's names suite (`LibraryNamesTests`, `ReviewNamesTests`, `TaskNamesTests`, `SessionNamesTests`, `SuiteNamesTests`, `VoiceNamesTests`, `SettingsNamesTests`, `RecordNamesTests`, `TrainingNamesTests`, `StoreNamesTests`) drives its acts with `-x`, `-h` and `--graph`, or calls its builders. It looks every line holding one up in `tests/presentation/shell/Fixtures/argv-name-verdicts.txt` (240 lines), and fails a line never recorded and a verdict that is the parser's (help, or exit 100-115). Each bundle keeps its own `NameVerdicts.swift`. Per place, a name before `--` is scripted to answer CLI11's refusal and after `--` the binary's recorded answer (`tests/presentation/library/Fixtures/`, `review/Fixtures/`).
- [x] **The preview-reads test.** Nine modules' preview support carries a task-local `PreviewReadLog`. Each module's `PreviewReadsTests` drives its preview homes as their previews do. It fails a read holding a name after `--` that no recorded document answers (for Models, whose tabs read more than its previews, one whose words its home records under another prefix), and a prefix holding a name after `--` that no line reaches. Every preview prefix holding a name is built through the builder; `ModelsPreviews.afterEnd` is gone.
- [x] **Recorded from the built CLI** (`apogee 0.2.2`, `2b4c8330`) over sandbox homes, `HOME` and `APOGEE_HOME` both scratch, the home written `/Users/someone`, each script run twice byte-identical:
  - `scripts/refresh-argv-name-verdicts.sh <binary>` (new): the shipped config with a hand-written `-x`, `-h` and `--graph` in every section the app lists (backends, agents, MCP servers, suites, review targets, symphonies), and stores and datasets of those names;
  - `scripts/refresh-store-commands-fixture.sh <binary>`: the binary a required argument, `HOME` set, and the route verdicts recorded too, over a store rebuilt from the CLI's own test layouts (a draft head beside its base, Wan's original layout whole, a Kokoro voice model, a placeholder mlx-video), which reproduced the 12 recorded refusals byte for byte before they moved to the new order. `store-command-verdicts.txt` keeps 163 lines: 160 taken, the user's three refusals;
  - `scripts/refresh-drafter-pairing-fixture.sh <binary>` (new): M21's scratch sandbox made a script. It reproduced the 9 recorded verdicts byte for byte; the file now holds the 7 lines the builder makes;
  - `argv-end-of-options-verdicts.txt` gains the two new eaters' four lines (65).

  Each script runs the binary under `env -i` and `sandbox-exec`: no network, writes only to its sandbox and the system's temporary paths, and a 60-second limit per run in the sweep. Nothing of `~/.apogee` or `~/.local/bin` is touched.

Decisions (2026-11-26 and 2026-11-27), each for veto:
- **The recorded decisions:** specced from the investigation behind M21; maintenance, as M23, gated on M21.
- **The document's four defaults, taken as stated:**
  - every positional, CLI-minted ids included, only `__complete` exempt;
  - all three checks;
  - the CLI's refusal after `--` is enough for the config entries it refuses;
  - the design prototype's mirrors stay a design follow-up.
- **The rule's shapes** *(the item's build)*: as above. A variable's words added to a line by any form the rule does not read stay review's to catch.
- **A `config get` key path written in place stays one literal word** *(the item's build)*: `suites.\(name)` and `backends.\(b).adapters` open with their section and never begin with a dash. One held in a variable goes after `--` through the builder.
- **Two new eaters and `--register` beside a GGUF's levels** *(the item's build)*, as above, each recorded.
- **The monitor's label keeps 4g's shape** *(the item's build)*. Showing its options would fill the label with paths and push a prompt past its 120 characters, and the places that name a running install (`installing(in:)`) would say its flags. New graph still reads `apogee graph build`. The busy labels show the whole line.
- **Every shown line through `Argv.shown`, beyond the item's three views** *(the item's build)*.
- **The preview-reads check** *(the item's build)*: a task-local log in the modules whose previews hold a name (Models, Tasks, Training, Voice, Suites, Review, Settings, Knowledge, Graph). The Suites recorded home's four `models info` rules had been dead since 4i -- the CLI prices those suites, so the app never estimates them -- and went with their documents.
- **The refresh scripts are confined** *(the item's build, two of them found in review)*: the closing `version` read runs in the sandbox, and a run may write only there.
- **The execute banner no longer opens its list with `execute`** *(the item's build)*, which the rule read as a line.
- **A listed host is removed byte for byte; a typed one is trimmed** *(the item's build)*.

**Verified.**
- **Red first.** The layering rule over the tree before the move: 251 sites in 27 files. Library's names suite against HEAD's sources: the missing API. The preview-reads check against a Models prefix put back in the old shape: `models info -- qwen3-8b-Q4KM` misshapen. Every sweep failed on its lines until they were recorded.
- **46 new cases** (Swift Testing, hermetic): the ten names suites (33), the nine preview-reads tests, three planted layering tests, and ClipForm's LoRA-first line held to its recorded verdict. Every existing expectation that pinned an argv, a shown line or a label moved to the new order, in 58 test files.
- **The review** (a fresh reviewer over the working tree): no critical finding. Its two important ones were fixed: the rule now reads any operand added to a line, and members by the tree's public names (two concatenated reads it found moved to the builder), and the scripts' closing `version` read runs in the sandbox, every write confined. Its minor ones were taken where they were cheap: the parser's exits read as 100-115, help found anywhere in the output, first lines read without a pipe, the Quantize sheet's name trimmed, three more tooltips through `Argv.shown`, the rule's name scan linear.
- **The gate** (`lib/scripts/cicd.sh --test`, run alone, on the final code): green.
  - The CLI's 4,575 of 4,575 tests passed, two skipped as at the run's baseline (no `pdftotext`; the write guard's extended attributes).
  - The macOS app's Release build was signed ad hoc and verified.
  - **1,400 of 1,400** cases passed by the result bundle's `totalTestCount` (1,354 before; 46 new), none skipped. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`.
  - The layering check held with its argv rule over the whole tree, and the log holds no Swift warning.
  - `project.pbxproj` holds only this item's 15 lines; Xcode re-saved nothing during the run.

**Not done.**
- **The user's look** (optional): on "Apogee Dev" (`lib/src/darwin/scripts/build.sh open`, driving `apogee-dev`), over a home whose config names an agent `-x` (or after typing `-h` as a new agent's name), Delete… and Create say the CLI's words, never its help. No app was launched in this run.
- **The design prototype's mirrors** (`ClipForm.ts` and its test among them) are a design follow-up.
- **Not run:** CI's rows, which wait for a push.

### 2026-11-28 — a printed command is read whichever channel's binary printed it (from CLI-M61)

**Why.** The CLI's M49 begins every command it prints with the build's own installed name, and its M61 moved the rest of its printed commands onto that renderer, among them the two the app reads with code: a media verb's install remedy (`… -- apogee train setup --with video`) and a stopped models chain's resume line (`  apogee models convert …`). The app found both by the literal `apogee`. On the dev channel the CLI now prints `apogee-dev train setup --with video` and `apogee-dev models convert …`, so the app's development build, which drives `apogee-dev`, showed a refused Video, Voice or Compose run with no Install or Rebuild sheet, and a failed chain with no Resume. Found by the review of CLI-M61, by reading both sides; the release channel was never affected.

- [x] **One reader of a printed command** in `Argv` (`source/business/reads/Argv.swift`): `programNames` -- `apogee`, `apogee-dev`, `apogee-test`, each channel's installed binary -- and `printed(_:in:)`, the first place a program name stands as a word of its own followed by a verb's words. A note's house voice (`apogee <verb>: `) is every build's and is not one of them.
- [x] **Its three readers**: `MediaLibrary.installCommand` and `InstallConsent`'s naming line read `printed(["train", "setup"], in:)`; `JobProgress.resumeCommand` reads `printed([], in:)`; the Console's `arguments` drops a leading `apogee-dev` or `apogee-test` as it drops `apogee`, so a remedy a dev build printed, pasted there, runs.

Decisions (2026-11-28), each for veto:
- **The app reads the CLI's words as printed; the CLI is not changed back.** Printing a literal `apogee` on the dev channel would undo the CLI's M49: a dev build's remedy, pasted into a shell, would run the release.
- **No root flag is read.** The app passes none, so its CLI never prints `apogee --dev …`.

**Verified.**
- **Red first.** `JobResumeTests`' `resumeByChannelBinary`, `InstallConsentTests`' `byChannelBinary` and `ConsoleViewModelTests`' two new expectations -- an `apogee-dev` and an `apogee-test` line each, and a `myapogee` that is no binary -- failed on the unchanged code, and pass.
- **The suite**, run on the final code with only the real-binary pass skipped (`-skip-testing:BusinessSessionTests/RealBinaryTests`, since it runs the installed `~/.local/bin` binary): **1,400 of 1,400** cases passed by the result bundle's `totalTestCount`, the layering check among them; the log holds no Swift warning.

**Not done.**
- **The recordings** under `tests/` still say `apogee`: they were made on the release channel, which prints it.
- **The Release build** and its signature were not made by this change; CI's macOS row makes them.

## Milestone F — Apogee in Xcode, the app's side

**Goal.** Track 5 (opened 2026-10-31, the user's call, from that day's Xcode research): the CLI's track 56 made Apogee an Agent Client Protocol agent Xcode 26.6 and later can run (`apogee acp`), gave Apogee's agents Xcode's own tools through a preset (`xcode`, over `xcrun mcpbridge`), and printed the fields Xcode's Add an Agent sheet takes (`acp registration`) -- the setup a person does from a terminal. The app had no place for any of it (wall W7). Its side gives that setup a pane in Settings, every fact in the CLI's words and nothing that reaches Xcode, and classifies `acp` in the parity table.

### 2026-11-08 — `xcode-in-settings` (backlog item 5a): Settings › Xcode

**Why.** Measured on `v0.2.1` (2026-10-31): Settings had five panes and the design nine, none for Xcode; Health draws only failing, warning and remedied skipped rows, so `check`'s Xcode rows -- every one `ok` or `skipped` -- would never show; `MCPPreset` dropped the presets' `runnable`, `missing`, `remedy` and 56d's `note`; Library's read is `mcp list`, which connects to every server, so a registered `xcode` would start `xcrun mcpbridge` and raise Xcode's approval just to draw a list; and `ParityTable` had no row for `acp`, so the suite would fail the day the fixture was refreshed against a CLI that has it.

- [x] **The reads** (`BusinessReads`):
  - `XcodeSetup.swift`, new: `AgentRegistration`, the `acp.registration` document as printed (`location` -- the document's `where` --, `name`, `executable`, `interpreter`, `arguments`, `environment` as `Variable`s in the document's order, `channel`, `xcodeMinimum`, `approval`, and `heading`, the line the CLI's text prints above the fields, from the document's own words), `nil` for any other document or one with no Executable; `XcodeCheck`, `check`'s `Xcode` section and its rows by 56d's names; `MCPServerEntry`, `config get mcp_servers.<name>` read as registered (its command), not registered (the CLI's `no such config key`) or unread in its words.
  - `MCPPreset` decodes `runnable`, `missing`, `remedy` and `note`, each optional, and gives `serverName` and `registration` (`mcp create <server> --from <preset>`, as Library's Register builds it) only from its own `register` line's shape -- never a server name the app makes up. Library's screen is unchanged.
- [x] **The pane** (`PresentationSettings`): `SettingsViewModel.Pane.xcode`, "Xcode" (`hammer`), listed last and always. `ViewModels/XcodeSettings.swift`, owned as `xcode` the way `theme` is:
  - **its own reads**, when the pane is chosen (the view's `.task`, keyed on the binary's path so a new binary is read afresh) and after each of its changes, never in `refresh()`: `mcp presets`, then -- where the binary lists an `xcode` row -- `config get` of the server that row's `register` line names, then `acp registration`;
  - **`check`'s Xcode rows** from the read Settings already made (`checkRead`, new, so nothing is said before `check` printed): every row, ok rows included, each remedy kept; Health keeps its filter;
  - **Register** runs the row's own line, `mcp create xcode --from xcode`, offered only where the row is `runnable`, the server reads as not registered, and `check` doesn't say this Mac lacks the Xcode or the bridge; a row that can't run shows its `missing` and `remedy`. **Remove** is asked first, then runs `config delete-mcp-server xcode`. Each change is read back -- the pane's reads, and `check` again alone (`rereadCheck`) -- and every line the CLI printed is kept (`said`), its first line the toast; a refusal is said in its words;
  - **what a binary lacks**, only from its own answers: "This apogee checks nothing of Xcode." (a `check` with no Xcode section), "This apogee ships no Xcode preset." (no `xcode` row), "This apogee printed no registration: …" (its refusal's words); before a read, nothing.
  - `Views/XcodePane.swift`: `XcodePane` -- "What check says of Xcode", "Let Apogee use Xcode's tools" (the preset's description, its config state, its `note` before Register, and the app's one sentence that Register writes the config and connects to nothing, Xcode first reached when a session starts the server and asking then), "Use Apogee as an agent in Xcode" (the CLI's heading, the fields, the `approval`, and that the app writes nothing into Xcode) -- over `XcodeCheckRows`, `XcodeToolsRoute`, `XcodeAgentFields`; and `RegistrationField`, each line of the sheet -- Name, Executable, Interpreter (the CLI's `(leave empty)` for the document's `null`, nothing to copy), each argument, each environment variable -- whose `copy(to:)` writes the pasteboard from the view, as `MarkdownCode.copy(to:)` does.
  - Previews, each over the recorded documents: Xcode found, the preset registered, after Register (the CLI's words), Remove asked, Xcode absent, `xcrun` not on the PATH, an older apogee, not read yet, and one for each of the three parts. `Previews/PreviewDocuments.swift` holds the recordings; `PreviewRunner` gained `readRefusals`, a read refused in recorded words.
- [x] **The parity table** (`PresentationShell`): `acp` the fourth carve-out, mirroring 56a's row in `tui_parity.cpp` -- "speaks the Agent Client Protocol to the agent host that starts it over its own stdio, such as Xcode, and the app never starts it -- the fields Xcode's Add an Agent takes are in Settings › Xcode, and print at a prompt (apogee acp registration)". The console refuses it by its prefix, `acp registration` with it, as the exec line does. The `mcp`, `config` and `check` rows name Settings › Xcode, the `mcp` row that the pane never runs `mcp list` or `mcp test`. Census: 24 screens, 2 console, 4 carve-outs, 3 plumbing. The fixture, refreshed from the build tree's `apogee-dev` (`scripts/refresh-parity-fixture.sh lib/src/cli/build/default/source/apogee-dev`), gained exactly `acp`: 30 words.
- [x] **The recordings** (`tests/business/reads/Fixtures/xcode-*`, 13 files), from the build tree's `apogee-dev` (9a9fcc4d, `make -C lib/src/cli build MODE=dev`) copied into a sandbox home's `.local/bin`, `HOME` and `APOGEE_HOME` in the sandbox, seeded by `check --fix`, the home written `/Users/someone`: `check` with Xcode 27.1 found, after Register, and absent (a stub `xcode-select` that exits 2, first on `PATH`: `not installed -- …`); `mcp presets`, and with `xcrun` off `PATH`; `config get mcp_servers.xcode` registered and not; `mcp create xcode --from xcode`, refused when taken and without `xcrun`; `config delete-mcp-server xcode`; `acp registration --output-format json`; and the build tree's release `apogee` of 2026-10-26 (07e26c6d), before 56d, refusing `acp registration --output-format json` (exit 109). A binary before 56d's presets and `check` are 2e's `mcp-presets.json` and 4f's `check-captions-skipped.json`. Nothing reached Xcode: no `mcp list`, `mcp test` or session ran under a home where `xcode` was registered; `check`'s Xcode rows asked only `xcode-select -p`, `xcrun xcodebuild -version` and `xcrun --find mcpbridge`.
- [x] **The design** (`lib/design/spec`): `main.html` draws Settings › Xcode -- the pane last in the list (after Keyboard), its markup, the `settings` section's `xcode*` values from the same recordings, `xcodeReg`/`xcodeSaid` state, Register with its words, Remove asked (`confirm.kind` `xcodeRemove`) -- and a `settings:xcode` start; a new board `ScreenSettingsXcode.dc.html`, copied from `ScreenSettingsPermissions.dc.html`; its `json/canvas.json` entry (page `build`, the Settings row's next slot, x 7600); README's count, 54 boards; and `BuildContract.dc.html`'s row naming the five sources, the console row naming `acp` among the refusals.
- [x] **The docs**: ADR 0003's dated note and its carve-outs (four); this file's codebase map, DEVELOPER.md's `BusinessReads`, `PresentationSettings` and `PresentationShell` rows, and the Business and Presentation layer cards.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - the pane is "Xcode" (`hammer`), listed last in the app (after Permissions) and in the design (after Keyboard), always listed; with Xcode absent it says so in `check`'s words and offers nothing that needs Xcode;
  - the pane's own reads (`mcp presets`, `config get mcp_servers.xcode`, `acp registration`) run when it is chosen and after each of its changes, never in `refresh()`; its `check` rows come from `readCheck`; Health keeps its filter;
  - every row of `check`'s Xcode section is drawn, ok rows included, each remedy kept; the approval row (W3) in its words;
  - whether the preset is registered is `config get mcp_servers.xcode`, never `mcp list`;
  - Register is the preset row's own `register` line, built as Library's `register(_:as:)` builds it, offered only where the row says `runnable` (else its `missing` and `remedy`); Remove is asked first, then `config delete-mcp-server xcode`;
  - the fields are drawn as the document gives them, each with Copy; Xcode's menu path is the document's `where` and the approval its `approval`;
  - what an older binary lacks comes from its own answers, with no version or date compare and no fallback the app composes;
  - `acp` mirrors 56a's row: a carve-out, `acp registration` refused by its prefix; census 24 screens, 4 carve-outs;
  - the design draws the pane in this item; its contract row names `check`, `mcp presets`, `config get`, `mcp create --from` / `config delete-mcp-server` and `acp registration`.
- 2026-11-08 — **After a change, `check` is read again alone** *(flagged)*: the document said the pane's reads run after each change and its rows come from `refresh()`'s `check`; read back only by its own three reads, the `mcpbridge` row would still say `apogee mcp create xcode --from xcode` after Register until Settings next refreshed. So a change runs `check` once more (`SettingsViewModel.rereadCheck`) -- one read, not every pane's -- and the row says `registered as 'xcode'`.
- 2026-11-08 — **Each route is offered only where its own `check` row is `ok`** *(flagged)*: Register where the `mcpbridge` row is, the fields where the `acp agents` row is, besides the `xcode` row the document named for Xcode absent. An Xcode below 26.3 or 26.6 has those rows `skipped` with their reasons (56d), so the route that would fail there is not offered and the row says why. Where `check` said nothing of Xcode -- not read, or a binary with no section -- nothing is asserted, and the other documents decide.
- 2026-11-08 — **What Copy copies** *(flagged)*: Name and Executable whole; each argument on its own; each environment variable as `NAME=value`, the CLI's text form, since its text says "Arguments and Environment Variables take one entry a line"; the Interpreter, `null` in the document, shown as the CLI's `(leave empty)` with nothing to copy. If Xcode's sheet takes a variable's name and value apart, Copy should take the value alone -- a one-line change in `RegistrationField.fields(of:)`; the user's paste into the sheet settles it.
- 2026-11-08 — **The heading** above the fields is the CLI text's own line, `Add <name> to Xcode <xcode_minimum> or later: <where>` (`render_acp_registration`), built from the document's fields; drawn only where the document gave `where`.
- 2026-11-08 — **A refused `acp registration` is said in the house's failure form**: the stderr's last line and the exit, as every read's refusal is. For a binary before 56d that line is its parser's `--output-format json is taken by: …` list, not its first line, `The following arguments were not expected: …`.
- 2026-11-08 — **The config is asked only of the server the preset's line names**: with no `xcode` row (a binary before 56d) `config get` is not run, so no server name is ever the app's own.
- 2026-11-08 — **The recorded home's Executable is the dev install's path**: the build tree's `apogee-dev` was copied into the sandbox home's `.local/bin` and run there, so the recorded Executable, once the home is written `/Users/someone`, is `/Users/someone/.local/bin/apogee-dev` -- where `make install MODE=dev` puts it -- with no other rewrite. `APOGEE_HOME` was set for the run, so the Environment carries it beside `PATH`.
- 2026-11-08 — **The refusal set is also read from `tui_parity.cpp` itself** *(an addition to the guardrails)*: `ParityTests/refusalSetIsTheExecLines` reads `kRefusals`' words from the CLI's source and requires the app's set to equal it, so a refusal the exec line gains or drops fails the app's suite the day it lands, not only when someone updates the pinned list.
- 2026-11-08 — **Copy says nothing in the app**, as a code block's Copy doesn't; the prototype toasts "Copied to the clipboard", as its code blocks do. *Reversed by M19 (2026-11-21, [below](#2026-11-21--xcode-copy-says-copied-maintenance-item-m19-copy-in-settings--xcode-says-it-copied)): a code block's Copy does say something, its label reading "copied" (M8).*
- 2026-11-08 — **The prototype draws the recorded registration as recorded** -- `Apogee (dev)` and `apogee-dev`'s path -- though its sidebar reads `apogee 0.1.9 · release`: the recording is the fact, and the user's run registers `apogee-dev`.
- 2026-11-08 — **`MCPPreset` gained a public initializer** with defaults for the new fields (its memberwise one was internal), so tests can build a row to pin `serverName`'s strictness.

**Verified.**
- **Targeted**: the `PresentationSettings` scheme, 54 cases passed (each count the xcresult's `totalTestCount`) -- `XcodeSettingsTests` 18 (new), and `SettingsViewModelTests/keyboard` pinning the six panes; the `Apogee` scheme over `BusinessReadsTests`, `PresentationShellTests`, `PresentationConsoleTests` and `ArchitectureLayeringTests`, 173 cases passed -- `XcodeSetupTests` 8 (new), `ParityTests` (census, `acpRow`, `xcodeRows`, `refusalSet`, `refusalSetIsTheExecLines`), `ConsoleSafetyTests` (four `acp` lines refused behind every root option and both leads; `--config acp`, `mcp presets` and `config get mcp_servers.xcode` run) and the layering check (every new view previewed).
- **A planted violation**: `XcodeSettings.read()` reading `mcp list` failed exactly `XcodeSettingsTests/neverConnects`, and nothing else; the file was put back from a saved copy and compared.
- **The design**: the start-screen check over all 54 starts, 30 ticks each -- no problems; `settings:xcode`'s Register, Remove asked and Remove run walked through the logic.
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1010 of 1010 (the xcresult's `totalTestCount`), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **The user's look at the pane** in a development build of the app driving `apogee-dev` (GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched here), and **pasting the fields into Xcode 27.1's Add an Agent**: that registers `apogee-dev`'s absolute path as the development build prints it, never `apogee`'s, and settles whether an environment variable is taken as `NAME=value` (above). Both are the user's runs.
- **The canvas** (the user's publish): read its `App.dc.html`, `BuildContract.dc.html` and `canvas.json` first, then publish `html/main.html` (as `project/App.dc.html`), the new `html/ScreenSettingsXcode.dc.html`, `html/BuildContract.dc.html` and `json/canvas.json` (a board added), and read them back identical. Until then the acceptance "the canvas matches the repository" is open.
- **Library › MCP servers** still reads `mcp list`, so it connects to every server, `xcode` included, as it did before (out of scope).
- `scripts/refresh-parity-fixture.sh`'s default is still the release binary; this item passed `apogee-dev` by hand.

### 2026-11-21 — `xcode-copy-says-copied` (maintenance item M19): Copy in Settings › Xcode says it copied

**Why.** Found by the design pass of 2026-11-14 (its whole-design check of the v0.2.1 states) and confirmed in the source the same day. 5a's Copy (`Button("Copy") { field.copy() }`) wrote the pasteboard and said nothing, though the design says "Copied to the clipboard"; 5a had decided so for veto, on the belief that a code block's Copy says nothing, while M8's label reads "copied" for two seconds. A row with no label -- the second environment variable, `PATH=…`, in the recorded registration -- had a Copy that VoiceOver read as "Copy " (`"Copy \(field.label)"` over an empty label). And every line Settings says went to the shell's toast, which only the main window draws: Settings is its own window, the `Settings` scene, and drew none, so a line from Register, a key or a fix was seen only if the bottom of the main window was in view.

- [x] **Copy says it copied** (`PresentationSettings`). `RegistrationField.copy(to:)` now reports whether the pasteboard took the value (`setString`'s answer, `@discardableResult`): `false` for the Interpreter, which has nothing to copy and writes nothing. The pane's Copy calls `XcodeSettings.copied()` only on `true`. `copied()` says `XcodeSettings.copiedLine`, "Copied to the clipboard", the design's words for every field, through the pane's `say`. It runs nothing and reaches nothing, and the pasteboard is still written from the view, never the view-model (5a's rule).
- [x] **Every Copy named for what it copies.** `RegistrationField.copyLabel` is "Copy" and the field's label ("Copy Name" through "Copy Environment Variables"), or "Copy the next entry" for a row with no label, a second argument or variable. The row's blank label column stays, as the design draws it.
- [x] **The Settings window's own toast.** `SettingsViewModel` keeps `toast`, the shell's `Toast`, with `dismissToast(_:)` as the shell's; `windowActive(_:)` and the read-only `windowIsActive`; and `windowClosed()`, which counts as not active and drops a toast that is showing. One route, `tell(_:)`, carries every line Settings says -- its eleven own calls (the binary override's, a change's, a registration's, a fix's or a bootstrap's) and `xcode.say` -- to the window's toast while the window is active, and otherwise to `say`, the shell's, which `AppViewModel` still sets (unchanged). A toast showing when the window stops being active stays for its own time. `SettingsView` reads `@Environment(\.appearsActive)` and passes it to `windowActive(_:)` on every change, the first included (`onChange(of:initial:)`), calls `windowClosed()` from `onDisappear`, and draws the toast at the bottom, timed by `Toast.lifetime` as `ShellView` times its own.
- [x] **One toast, promoted** (ADR 0002). `ToastView` moved unchanged from `shell/Views/ShellView.swift` to `styles/Components/Toast.swift`, with its preview "The toast", and takes its text (`ToastView(text:)`), so `styles` names no other module's type; the shell draws it with its toast's text. `Toast` stays in `shell/ViewModels/ShellViewModel.swift` and gains a public `init(id:text:)`, as 5a gave `MCPPreset` one.
- [x] **Previews.** "Settings › Xcode after Copy: Copied to the clipboard at the bottom of the window" (`SettingsView.swift`), over the pane's recordings; it calls `windowActive(true)` itself before `xcode.copied()`, since a canvas may not appear active. "The toast" now lives with its view in `styles`.
- [x] **Tests** (Swift Testing, hermetic, the pasteboard a named one of its own). `XcodeSettingsTests`: `copiedSays` (exactly "Copied to the clipboard", once per Copy, through Settings' `say` with the window not active); `copyNames` (the five names over the recorded registration, and the same document with a second argument added naming that row "Copy the next entry" too; no name ends in a space); `copyEachField` pins `copy(to:)`'s answer, `true` for each row with a value, `false` for the Interpreter, whose pasteboard still holds "before"; `neverConnects` has Copy's word in its story and checks it ran no command. `SettingsViewModelTests`, six new: `activeWindowSaysEveryLine` (Copy's line, the override's, a permission change's and a fix's each the window's toast, the shell hearing none), `activeWindowToastIsOneLine`, `inactiveWindowSendsToTheShell`, `closedWindowSendsToTheShell` (never opened, and closed after it was in front), `closingDropsTheToast` (and going inactive does not), `windowToastEndsOnItsOwnTime`. Every existing Settings toast test passes unchanged: the window starts closed and not active, as at launch.
- [x] **The docs:** the codebase map (`styles`, `shell`, `settings`), `DEVELOPER.md`'s `PresentationStyles`, `PresentationShell` and `PresentationSettings` rows, the Presentation layer card (its Modules line in plain words: the layering check reads every backticked word there as a module name), ROADMAP, the index and the backlog overview.

Decisions (2026-11-21), each for veto:
- **The recorded decisions:** found by the design pass and confirmed in the source (2026-11-14); maintenance, as M19, ungated (the user, 2026-11-14); this item reverses 5a's "Copy says nothing in the app" (the user, 2026-11-14; 5a's line above now says so); the design is built as it stands, no design change riding on it (the spec, 2026-11-14); the document re-worded by design 1t when the old prototype retired (2026-11-21).
- **The document's five defaults, taken as stated:**
  - the acknowledgment is the design's toast, "Copied to the clipboard", the same for every field, not a label that changes to "copied";
  - the Settings window draws its own toast while it is the active window, for every line Settings says, Copy's included; otherwise a line goes to the main window as before, so a fix that finishes after Settings closed, or while the main window is in front, is still seen;
  - a row with no label has a Copy named "Copy the next entry", the design's words;
  - Copy says it copied only when the pasteboard took the value; if it did not, nothing is said, since an error line would need words the design does not have;
  - this item does not make VoiceOver read the toast aloud: nothing in the app announces anything, and a toast that is announced is a change to the whole shell, not queued and a later item only on the user's word. A VoiceOver user hears each Copy named for what it copies, but no acknowledgment.
- **The consumed decisions, not reopened:** what Copy copies (5a: Name and Executable whole, each argument on its own, each variable as `NAME=value`, nothing for the Interpreter, settled by the user's paste into Xcode); a code block's Copy keeps its "copied" label and shows no toast (M8).
- **The route is a new internal `tell(_:)`, and `say` keeps its meaning**, the shell's, set by the composition. `AppViewModel` and every existing toast recorder stay as they were; only Settings' own calls changed.
- **The window's state is readable as `windowIsActive`**, a public read-only property beside the document's `windowActive(_:)`, named apart so the method and the property never share a name.
- **The settings test bundle does not import `PresentationShell`** *(flagged)*. The tests read the toast's `text` and `id` through `SettingsViewModel.toast`, so `PresentationSettingsTests` links what it did and the project file is untouched; `Toast`'s public initializer is held by `PresentationSettings` compiling against it, since the memberwise one is internal.
- **No project edit.** `styles/Components/Toast.swift` sits in `styles`' synchronized folder. During the run Xcode, open on this Mac, re-saved one line of `project.pbxproj` (the application's product reference renamed "Apogee Dev.app" after a Debug build): not this item's, and restored to the committed text. After the gate the project file and the schemes are identical to the commit.
- **The design's facts, re-read in the design app** (the old prototype retired by design 1t): the words in `lib/design/prototype/source/presentation/settings/ViewModels/XcodeSettings.ts` (`copied()` saying "Copied to the clipboard"; each button's `aria`, "Copy" and its label or "the next entry"), and the toast, `ToastHost` in `shell/Views/Hosts.tsx`, a `role="status"` line at the bottom. One divergence, as the document's honesty rule decides: the design's page toasts even when the browser refuses its clipboard ("either way"), while the app says it only on the pasteboard's yes.
- **Dated 2026-11-21, the run's date**, though the work ran past midnight.

**Verified.**
- **Red first.** The tests were written before the code; against compile-only stubs (`copied()` silent, `copyLabel` "Copy" and the label, `copy(to:)` reporting `false`, no window toast) the `PresentationSettings` scheme ran 69 cases and 9 failed by their expectations: every new or changed test. `neverConnects` passed, a guard that Copy runs nothing. On the code, the scheme passed 69 of 69 (`totalTestCount`).
- **Ten faults planted one at a time in a scratch clone** (`git clone --shared`, the item's files copied in; the clone's own derived data), each caught by a named test, with none caught by the baseline: the route ignoring the active window, `xcode.say` sent straight to the shell (today's line 243), the override's line sent straight to the shell, closing keeping the toast, closing leaving the window active, going inactive dropping the toast, an older toast's time ending a newer one, `copied()` saying twice, a row with no label named "Copy " plus nothing, and nothing to copy reported as copied. Each file was put back from its saved text and compared.
- **The gate** (`lib/scripts/cicd.sh --app darwin --test`, run alone, on the final code): green, the Release `Apogee.app` built, its identity, signature and icon verified, then **1,253 of 1,253** tests by the result bundle's `totalTestCount` (1,245 before; 8 new), none skipped. The layering check held: `ToastView` in `styles` with its preview, `styles` leaning on no sibling, every view previewed, the card's modules. `RealBinaryTests` ran against the installed binary in a throwaway `APOGEE_HOME`. No compiler warning in the log.

**Not done.**
- **The user's look** (optional, the document's live half): on a development build, "Apogee Dev" (`lib/src/darwin/scripts/build.sh open`, driving `apogee-dev`), Settings › Xcode, press Copy on each field and see "Copied to the clipboard" at the bottom of the Settings window for about five seconds, the paste matching the row; with VoiceOver, the `PATH=…` row's button read "Copy the next entry"; with the main window in front, a line Settings says (a fix finishing) shown in the main window. Worth a glance too: a line said while a sheet (a key's) is open over Settings. No development build was launched in this run.
- **VoiceOver announcing toasts** stays out of scope, not queued (above).
- **Not run:** CI's rows, which wait for a push.

## Milestone G — The second sweep's GUI findings

**Goal.** Track 6 (opened 2026-10-31, the user's call: a second bug sweep over both applications, every finding queued in v0.2.1 per queue; the method and the counts are the CLI's track 57 preamble, [CLI Milestone AT](../cli/MILESTONES.md#milestone-at--the-second-sweeps-cli-findings)). The app's 41 findings and its side of 18 shared ones group into ten items, 6a–6j, each a place where the app said one thing and the child, the disk or the binary another. Every fix stays a machine-mode client of the binary, tested hermetically.

### 2026-11-08 — `session-lines-survive-restarts` (backlog item 6a): a session keeps its own chat, its lines and its answers through restarts, deaths and quit

**Why.** Eight findings, each past a three-lens skeptic panel and re-verified at `b26550bb` (2026-10-31), all on the session's lifecycle across a stop, a restart, a death or quit -- the paths the app ships for an older binary or a dying child, where the person can least see:
1. **An older binary's new or private session adopted an unrelated chat.** `identifyNewSession` took the one non-empty chat that appeared since the session opened, on every refresh, sent or not. On a binary before the CLI's M28, a chat a terminal wrote while the session sat unsent became its own: renamed, resumed, reopened next launch -- and, for the `--no-recall` fallback before 52d, deleted on close while the private chat stayed on disk. Against M10's "Without `chat_id`, the guess is made right".
2. **A suite switch held over a new chat's first turn said the turns couldn't be carried on, and could drop them.** The held move ran from the turn's `result` before the library's post-turn `chats list` read had marked the chat written, so it drew "the earlier turns can't be carried on", and its restart could relaunch without `--resume`, the CLI's saved chat left an orphan.
3. **A turn or line made while a pause or restart stopped the child was silently lost.** The status stayed ready through the 5 s grace, so Send stayed on and lines went out; the input was already closed, and `try?` hid the failed write. A turn stayed drawn unanswered; an attach showed a chip for a file never sent; a detach took away a chip the resumed child still held.
4. **Quit gave up at 5 s just before the stop's own SIGTERM** (the library's timer started first; the actor's deadline was ~20 ms later), so with no jobs and an ordinary session the app usually exited with the child -- and its model's memory -- unsignalled. A regression of 4a's "A child still alive at 5 s gets its escalation's SIGTERM".
5. **An answer whose child died mid-stream streamed forever.** `.ended` and `paused()` never finished open answers, so the held-back last line (`Totals:\n| Q1 | 42 |` drew only `Totals:`) never showed. A regression of 4d's bounded hold-back.
6. **Lines held for a turn that ended in the child's death kept saying "Sent when this turn ends", and Start again dropped them.** `start()` cleared `held` and relaunched on settings a held `set` never reached.
7. **A rename made while a close was in flight ran `chats title` while the old child was still alive.** `pause()` returned at once on a session already shutting down, so on a binary before 55b the child's exit save put its own title back. A regression of 4b's "A rename sticks".
8. **Quit deleted the `--no-recall` private chat while a child it gave up on could still be running,** and a binary before 52d saves a cancelled turn's rollback on its way out, writing the chat back.

- [x] **Finding 1 -- the guess made only on the session's own answered turns** (`SessionLibraryViewModel.identifyNewSession(closed:)`): on a binary without `chat_id`, nothing is guessed until a turn of the session's own is answered; then only a chat that appeared since it opened whose `turns` equals the session's `Transcript.answeredTurns` (each `result` not stopped -- a stopped turn is rolled back before the CLI saves). A chat that appears while the session has sent nothing joins the baseline it is measured against, so it is never a candidate later; two candidates still name none. Closing (`closed: true`, the child gone), the guess runs whatever was answered, so the private fallback's close finds its own chat -- an unsent one saved empty -- and deletes only that. A session that names its chat (M28) is untouched.
- [x] **Finding 2 -- the held suite move waits for the list's word** (`SessionViewModel.movesAfterReadBack`, `runHeldMove()`): the library sets `movesAfterReadBack`, so a move released by a turn's end is kept until `turnEnded()` has read `chats list` and run its identify, then made -- carried on with `--resume` where the list says the chat is written. A turn sent before the read answers holds the move again for that turn's end. A session with no library (the module's own tests) moves at the turn's end, as before.
- [x] **Finding 3 -- a stop says so, and its lines wait** (`Transcript.Status.restarting`, `restarting()`): `pause()` and the restart set it before they wait; Send is off, the header says "Restarting" (with the spinner) and the input "The session is restarting"; a stopped turn's own `result` or `error`, or a late question, leaves it standing. An attach, detach, set or compact made while a child is to come -- the stop, the gap before the next launch, a launch locating its binary, a pause to be resumed -- is held (`HeldLine`) and sent once the next child speaks; none is taken once the session is shut down or has ended. A `user` line the child refuses anyway is drawn `TranscriptItem.Content.notSent` -- a "Not sent" card under the turn, "apogee had stopped taking input, so this message never reached it.", with **Send again** (`resend(_:)`, offered while no turn was sent after it, `canResend(_:)`) -- instead of being hidden by `try?`.
- [x] **Finding 4 -- quit signals before it gives up** (`MachineSession.terminateNow()`, on `ChatSession`; `SessionViewModel.terminateNow()`): the escalation's terminate step, taken now -- the input closed, SIGTERM to the child's group once; a stop in flight sends no second SIGTERM at its deadline and still kills two seconds after it. `quit()` calls it as soon as the 5 s grace passes on its clock, so `Termination` replies only after the signal. The 5 s bound and 4a's decision not to wait for the 7 s SIGKILL stand.
- [x] **Finding 5 -- a dead child's answer is finished**: `.ended` and `paused()` mark every open answer finished, in every range, so `MarkdownText` draws every line the model wrote; the streaming hold-back (`MarkdownTests`) is unchanged.
- [x] **Finding 6 -- held lines outlive a death**: `start()` keeps `held`; they are sent once the new child speaks, as a resume or restart sends them, and the strip says them until then with when they go, following the session (`SessionViewModel.heldWords`, `heldHelp`): "Sent when this turn ends" only while a turn runs or a card stands, "Sent when the session starts again" once it has ended -- its child dead, or no binary found -- and "Sent once the session is back" while a stop, a pause or the next launch stands (finding 3's lines too); "Sent once the session starts" while no child of it has spoken yet (a new session locating its binary); nothing once the session is shut down. A line made while the new child's input is open but before it speaks waits behind the held ones, so they reach it in the order made. The settings sheet's footer follows the same states (`settingsFooter`): a change made after a death -- on any build, `set` or not -- starts the session again with it, and the footer says so rather than "A turn is running"; a `set` still held then goes into the relaunch's flags under the change (`apply`), so the person's latest choice is the one the session runs on and no older `set` is sent after it. A held `attach` whose path is gone is answered by the CLI's own notice.
- [x] **Finding 7 -- a pause on a session already shutting down waits for it**: `pause()` awaits the shutdown's `ending`, so a rename made during a close -- one waiting on the turn, or one from the sidebar just after a switch is confirmed -- runs `chats title` only after the old child has gone; the closed session is not resumed. Leaving Sessions passes a session already closing over (`leftView()`): it has nothing to pause, so the next place's first reads never wait on its child's exit, and the session a switch opens starts once Sessions is back in view.
- [x] **Finding 8 -- the private delete only after the signal**: `quit()` runs `deletePromised` after `terminateNow()`; `ShutdownReport.deletedWhileEnding` says a delete ran while the given-up child was still ending, and `Termination` logs "quit: the private session was deleted while its child was ending; an older apogee may write it back". The give-up line is now "…; sent it SIGTERM, and the app quits without waiting for it".
- [x] **Previews**: `InputBar` "Restarting: Send off while the child is stopped, a message waiting in the draft"; `SessionWindow` "Restarting: moved to another suite, the child being stopped -- Send off, the input says why" and "A message not sent: a stop closed the child's input first -- Send again once it is back", over `PreviewChats`' new `holdsStop` and `refusesTurns`; `TranscriptRow` "Not sent: a stop closed the child's input first -- Send again, the session taking turns" and "Not sent, the session not back yet: Send again waits"; `HeldLines` "Held when the child died: sent when the session starts again", "Held while the child is stopped for another: sent once the session is back" and "Held before a new session's first child has spoken: sent once it starts"; `SettingsSheet` "Settings after the child died: applying starts the session again" and "Settings while the child is stopped for another: sent once the session is back". Both modules' `PreviewChat` and every test fake (`ScriptedSession` in both bundles, `NeverChat`) gained `terminateNow()`; the session bundle's `ScriptedSession` gained `closeInput()`, a turn refused after it as `MachineSession` refuses one.
- [x] **The docs**: this file's codebase map, DEVELOPER.md's `BusinessSession`, `PresentationSession`, `PresentationSessions` and `PresentationApp` rows, and the Business and Presentation layer cards.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - finding 1: on a binary without `chat_id`, the guess waits for the session's own answered turn and takes only a chat that appeared since whose `turns` equal its answered turns; an outside chat that appears while it is unsent, or doesn't match, is passed over; two candidates name none;
  - finding 2: the held move decides "carried or not" only after the library's post-turn `chats list` read has run its identify -- the library runs it after `refresh` -- and nothing is inferred from the `session` event's `chat_id` alone (M10's "learned from the list, not inferred", consumed);
  - finding 3: `pause()` and `restart()` set a stopping status before they wait, Send off and the input saying the session is restarting; an attach, detach, set or compact made then is held and released on the new child; a `user` write that fails anyway is shown not sent, with a way to send it again;
  - finding 4: on giving up, quit has the stop's escalation send its SIGTERM at once (a `MachineSession` call taking the escalation's terminate step now), and `Termination` replies only after it; the 5 s bound and not waiting for the 7 s SIGKILL (4a) stay (4a's quit bound, consumed);
  - finding 5: `.ended` and `paused()` finish every open answer, in every range;
  - finding 6: `start()` keeps `held` and releases it on the new child's ready; a held `attach` whose path is gone is said in the CLI's words when sent;
  - finding 7: `pause()` on a session already shutting down waits for its `ending`;
  - finding 8: the promised delete runs only after finding 4's SIGTERM, and the quit log says when the child had not ended; keeping the id for a next-launch delete is out of scope.
- 2026-11-08 — **A chat that appears while the session is unsent joins the baseline** *(flagged)*: the default says such a chat is passed over; measuring a later guess only by `turns` would still name none when the outside chat and the session's own both have one turn -- the session then never identified, so never resumed, renamed or reopened. So a chat listed while the session has sent nothing, and is not shut down, is counted among those "listed before". The cost: a chat a pre-M28 binary saved for this session before any turn was sent would be passed over too -- none does (an unsent session is saved only as it closes, which `closed` covers).
- 2026-11-08 — **What "answered" counts** *(flagged)*: each `result` whose `finish_reason` is not `cancelled`. The CLI counts a turn when its loop returns (`++session.turns`, `chat_turn.cpp`), an `error` adds none, and a binary of the fallback era rolls a stopped turn back before saving (`cancelled_result`). A turn counted differently -- a compaction's, a `/play` that fails mid-way -- leaves the session unidentified rather than wrongly identified.
- 2026-11-08 — **One status for both stops, "Restarting"** *(flagged)*: a pause is followed by a resume (a rename's) or happens out of view (leaving the place), so the window that shows it is always about to restart; one `Transcript.Status.restarting` serves both. The input's text field is disabled while it stands, as in every state but ready, so the placeholder says why only when the draft is empty; the draft is kept, never drawn as sent.
- 2026-11-08 — **Lines held across every gap a child is coming through** *(flagged)*: not only the stop's wait but the moment between one child's end and the next launch, a launch locating its binary, and a paused session -- before, a line made with no child open was dropped without a word. Once the session is shut down or has ended, a line is taken by nothing (before, it was written to a closing child and failed unseen); after a death the input's attach is off, and a settings change starts the session again as before.
- 2026-11-08 — **The not-sent row and its button** *(flagged)*: a card of its own ("Not sent", warning accent) under the turn rather than the turn-failed card, whose Try again shows only on the last row; **Send again** sends that row's text (`resend(_:)`), enabled once the session takes a turn, offered while no turn has been sent after it. A restart that starts an unsaved conversation afresh drops it with the turns, as such a restart does every row but the notices.
- 2026-11-08 — **A move that meets a new turn is held again** *(flagged)*: a turn sent between the turn's end and the list read would be ended by the restart, so `runHeldMove()` holds the move for that turn's end instead. A list read that fails leaves the chat unidentified, and the move then says the turns can't be carried on: the list is the word, and the session event's `chat_id` alone is not.
- 2026-11-08 — **`terminateNow()` closes the input first and is on `ChatSession`**: the same step the stop takes at its deadline, so a caller that never called `stop` still gives the child its EOF; one SIGTERM per child (`terminated`), whoever sends it.
- 2026-11-08 — **The strip's words follow the session** *(flagged)*: the acceptance's "the strip shows only what will still be sent" is kept by when it says they go, not only by what -- "Sent when this turn ends" while a turn runs or a card stands; "Sent when the session starts again" once the session has ended (a death, a refused launch, no binary found), since no turn is there to end; "Sent once the session is back" while a stop hands it to the next child, while it is paused, and while the next child starts. The help says why each waits. A session shut down -- a switch, a delete or the window's close under way -- has the strip say nothing: no child will take its lines. The settings sheet's footer, which said "A turn is running" in every state but ready, says the same states the way `apply` treats them: sent once the session is back, or -- ended -- the session started again with the change (the footer moved from the view into the view-model, `settingsFooter`, so the tests pin it).
- 2026-11-08 — **Leaving Sessions never waits on a close** *(flagged)*: finding 7 makes `pause()` wait for a session already shutting down, which a rename needs; `leftView()` -- which the app's route change awaits before the next place's first reads -- passes such a session over instead, as there is nothing to pause, so Models (or any place) is not held up to the 5 s grace (7 s with the kill) while a switch or a delete closes a slow child. The session the switch opens then starts once Sessions is back in view, as any session opened out of view does.
- 2026-11-08 — **A change after a death folds the held sets in, under it** *(flagged)*: `apply` with no child to come -- the session ended, or no binary found -- takes every held `set` out of `held`, lays them over one another in the order made and the new change over them, and starts the session again on the result; the note names all of it ("starting again with model loud, temperature 0.4"). Before, the held `set` was sent to the new child after it spoke and overwrote the person's later choice -- the window saying one setting and the child running another. Only the `set`s go into the flags: an attach, a detach, a compact or a suite move still held is sent to the new child as before. A value the CLI would have refused by name in a `set` now meets it as a launch flag, as any change made after a death always has.
- 2026-11-08 — **Lines keep their order behind a child that has not spoken** *(flagged)*: while the new child's input is open but it has not spoken, a line made then is held behind the ones already waiting rather than sent ahead of them (`sendOrHold`); all go, in order, once it speaks. A line made with nothing held still goes at once, as before.
- 2026-11-08 — **"Sent once the session starts"** *(flagged)*: a line held while no child of the session has spoken yet -- a new session locating its binary, or one started again whose children all died before speaking -- is said sent once the session starts, not "once it is back" (`everSpoke`).
- 2026-11-08 — **An older build's footer after a death** *(flagged)*: on a binary without `set`, the settings sheet after a death says what `apply` does there too -- "The session has ended: applying starts it again with the change." -- not "This apogee changes these by restarting the session"; with no binary found the note says "starting again with", not "restarting with".
- 2026-11-08 — **`moveAwaitsReadBack`, read-only**: whether a move released by a turn's end waits for the library's read, so `SuiteSessionTests/switchHeldOverAFirstTurn` checks the move was kept, not made, without a sleep; nothing draws it.
- 2026-11-08 — **The design is not drawn here** *(flagged)*: the new states -- "Restarting" with Send off, the "Not sent" card, and the strip's two new wordings (the prototype's `heldText` says only "Sent when this turn ends") -- are the app's; drawing them in `lib/design/spec` is left for a design follow-up, as M12 drew track 4's states after it shipped.

**Verified.**
- **Targeted** (the `Apogee` scheme over `PresentationSessionTests`, `PresentationSessionsTests`, `PresentationAppTests`, `BusinessSessionTests`, `ArchitectureLayeringTests` -- every view previewed -- and `PresentationStylesTests`): 359 cases passed, no compiler warning. 26 new cases -- `SessionIdentityTests` 3 (`outsideChatWhileUnsent`, `outsideChatOfOtherTurnsPassedOver`, `privateNeverDeletesAnOutsideChat`), `SuiteSessionTests` 3 (`switchHeldOverAFirstTurn`, `listReadAfterTheChildStopped`, `moveHeldAgainForTheNextTurn`), `SuiteLibraryTests/switchHeldOverAFirstTurn`, `SessionLinesTests` 9 (`linesDuringARestart`, `lineDuringAPause`, `turnNotSent`, `heldSurvivesADeath`, `heldNotSaidOnceShutDown`, and after the second review `laterSettingAfterADeathWins` -- a held `set` of model quiet, the death, then model loud applied: the relaunch on loud, nothing held, no `set` sent after the new child speaks --, `lineKeepsItsPlaceBehindHeld`, `heldBeforeTheFirstChild`, `olderBinaryFooterAfterADeath`), `TranscriptTests` 2 (`deathFinishesTheAnswer`, `pauseFinishesTheAnswer`), `SessionRenameTests` 3 (`renameWaitingWhenASwitchCloses`, `renameJustAfterASwitch`, `leavingDuringASwitchWaitsForNothing`: `leftView()` returns while the closing child's stop is held), `QuitTests/privateDeletedOnlyAfterTheSignal`, `TerminationTests` 2 (`deletedWhileEndingIsSaid`, `signalledBeforeTheReply`, a real library over a child that ignores cancel and EOF, no jobs, not private, its SIGTERM recorded before the reply), `MachineSessionTests` 2 (`terminateNowSignalsAtOnce`, `earlySignalThenTheKill`) -- and `QuitTests/givenUpAfterTheGrace` and `TerminationTests/givenUpIsSaid` updated to the signal and its words; `SessionLinesTests`' `setHeldUntilTheTurnEnds`, `linesDuringARestart`, `lineDuringAPause` and `heldSurvivesADeath` pin the strip's words, its help and the settings footer in each state they reach.
- **Each fix undone, the tests fail**: with seven fixes reverted at once in the working tree (the guess at once on any non-empty chat, the move at the turn's end, no restarting status, no SIGTERM at the give-up, `.ended` leaving answers open, `start()` dropping `held`, `pause()` returning on a shut-down session), 16 of the new and updated cases failed, each on its finding; the rest (`turnNotSent`, `pauseFinishesTheAnswer`, the `MachineSession` pair, `deletedWhileEndingIsSaid`) pin code those reversions left alone. The sources were put back from saved copies. After review, the strip's when planted back to "this turn ends" in every state and `leftView()`'s guard removed: `linesDuringARestart`, `lineDuringAPause`, `heldSurvivesADeath` and `leavingDuringASwitchWaitsForNothing` failed, each on its expectation; the footer planted back the same way: `heldSurvivesADeath`, `linesDuringARestart` and `heldNotSaidOnceShutDown` failed. Each source was put back from a saved copy and compared. After the second review, the fold, the order, `everSpoke`, the ended footer and the move's wait for the read planted back at once: `laterSettingAfterADeathWins`, `lineKeepsItsPlaceBehindHeld`, `heldBeforeTheFirstChild`, `olderBinaryFooterAfterADeath` and `SuiteSessionTests`' `switchHeldOverAFirstTurn` (now on `moveAwaitsReadBack`, no sleep), `listReadAfterTheChildStopped` and `moveHeldAgainForTheNextTurn` failed, each on its expectation; the source put back from its saved copy and compared (`cmp`).
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1036 of 1036 (the xcresult's `totalTestCount`, 1010 before and the 26 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **The design** (above): "Restarting", the "Not sent" card and the held strip's "Sent when the session starts again" and "Sent once the session is back" are not in the prototype or on the canvas; a design follow-up draws them, and publishing the canvas is the user's.
- **A suite move held over a turn that ended in a death launches twice**: Start again opens the next child under the suite the session had, and the held move then restarts it under the new one -- correct, but a local model loads twice. Folding the move into the launch before `start()` would change the order a held `set` and the move apply in (the move's relaunch drops `-m`) and how a refusal at launch is read, so it is left for a follow-up.
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build of the app was launched; every finding is pinned over scripted sessions, runners and recorded documents. Findings 1, 7 and 8 matter only on binaries before the CLI's M28, 55b and 52d -- a pass over such a binary is the user's.
- **A private chat deleted while its given-up child was ending** can still be written back by a binary before 55b if the child saves before the SIGTERM lands; the log now says so. Keeping its id for a delete on the next launch stays out of scope until a pass shows the write-back.
- **A chat an older binary saved for a session paused before any turn** (an empty chat, saved as the child closed) is passed over by the guess and, for the private fallback, never deleted -- as before.

**CI fix (2026-12-08).** PR #15's `build darwin` crashed in `SessionLinesTests/laterSettingAfterADeathWins()`: `starter.launches[1]` trapped because the relaunch never came. A child's event loop shows `.ended` one step before it reaches the end of its stream and lets go of the child; a probe showed the gap in 1,994 of 2,000 runs. A setting applied in that gap found `childToCome` true (it looked at `outbox` before the death), so the setting was held and nothing relaunched. Three changes: `childToCome` now checks for an ended session first; `beginLaunch` lets go of a dead child's input and session; and a loop's cleanup clears `session` and `outbox` only while they are still its own (`childLaunch`), so it never clears a newer child's. A setting applied, or Try again pressed, the moment a death is drawn now behaves as it does a moment later. The test uses `#require` before indexing, and a new case, `settingTheInstantOfADeath`, applies a setting on the first look that sees the death. That case fails on the old code every time.

### 2026-11-08 — `sessions-reads-stay-current` (backlog item 6b): the Sessions place reads the binary it runs, current and in order

**Why.** Five findings from the second sweep (2026-10-31), each re-read at HEAD the same day, all the Sessions library reading or acting on something stale:
1. **A binary Try again found was never adopted.** With nothing found at launch, the window's Try again located for itself and the chat answered, but the library's `onLocated` took only a passed-over override: every list read and act returned on `guard let found` without a word, the list kept saying "Apogee isn't installed", every other place kept the launch's nil binary, and a `--no-recall` private session's promised delete never ran. MILESTONES 4c names the path and adopts only the override.
2. **A failed recall read kept the last listing**, so the inspector drew the old count and summaries beside the new failure, Forget asked `These go: 2 chat summaries: "A" and "B"` while `--forget --yes` erased whatever recall held now, and an earlier empty listing kept Forget disabled. Settings cleared both on the same failure, so the screens disagreed. A regression of GUI M15.
3. **A saved chat's Compact… was killed at 60 s.** `chats compact <id> --yes` ran through `ReadRunner`'s read timeout, though compaction is a full model turn over the chat's history; a large enough chat could never be compacted from the app. (The CLI saves only once a compaction succeeds, so nothing was corrupted.)
4. **A re-ask in flight let a second place change run ahead of it.** A changed binary's `__machine-schema` cleared the flags, then waited; a place change made meanwhile passed `checkBinary()` at once (the fingerprints already matched) and, each change its own unordered `Task`, Sessions then Tasks could resume a session's child while Tasks was on screen, and a place could read the flags as unknown (a pull without `stream-json`). A regression of GUI 4k.
5. **The inspector's Roles ignored the session's suite**: plain `models status`, the default suite's roles, so a bare session showed `utility: m2   (via suite duo)` under its own `Suite: none`, with the default suite's `suite` and multi-line `footprint` drawn as two more rows.

- [x] **Finding 1 -- Try again's binary is the library's** (`SessionLibraryViewModel`, `onLocated`, `adopted(_:for:)`, `binaryAdopted`): a session's own locate that finds a binary while the library has none, or another, makes it the library's at once (`found`, so every read and act runs on it from then), then asks its capabilities, reads the list and the models -- and the inspector's roles and recall, where it appeared with no binary to read with (below) -- and hands its URL up through `binaryAdopted`; `AppViewModel` answers with `connectPlaces()`, the very sequence `start()` runs, so Models, Stored weights, Downloads, Tasks, the monitor, the console, Suites, Graph, Knowledge, Training, Library, Review, Video, Compose, Voice and Settings all have it. A session that is to be known by the chat that appears (a binary before the CLI's M28) is measured against the list the adoption read -- its child has written nothing yet -- so the private fallback's close finds its own chat and its delete runs. A locate that finds the binary the library already has adopts nothing.
- [x] **The inspector's reads are owed, not lost** (`refreshInspector()`, `inspectorOwed`; found in review): the inspector reads once, as it appears, and an inspector open while nothing was installed read nothing -- so after Try again it showed no Roles and no Recall section (Forget unreachable), and the session's `session` event read nothing either, its roles never having been read. The pane's `.task` is now `refreshInspector()`: the roles, then recall, after any vocabulary ask in flight; with no binary it owes them, and they are made by the adoption (before every place is handed the binary) or at the end of `start(inView:)` -- which also closes the same gap at launch, an inspector drawn before the launch's discovery answered. An inspector that has read is owed nothing, so no read is added where it already read.
- [x] **Finding 2 -- a failed read leaves nothing of the last** (`refreshRecall()`): `.failed` clears the listing, the count line and the chosen summary, so the inspector shows the failure alone; Forget stays offered (the CLI says "nothing to forget" itself), so an earlier empty listing no longer holds it off. Forget's question comes from one function both screens call, `RecallListing.forgetQuestion(listing:countLine:unread:)` (BusinessReads): `Recall could not be read: <the CLI's words>.` in place of any earlier read's, then the command and what it keeps. Settings keeps its read's reason (`SettingsViewModel.recallUnread`) for it.
- [x] **Finding 3 -- a saved chat's compaction is a supervised job** (`compact(_:)`, `compactions`, `isCompacting(_:)`, `stopCompacting(_:)`): `chats compact <id> --yes` runs on the jobs core the library is now handed (`init(…jobs:)`, the app's `JobStarter`, so the child is in `ChildRegistry` -- the monitor sees it, quit stops it), with no read's timeout. Its row in the sidebar is busy (a small spinner in place of its date, the help naming the command) and its menu offers **Stop compacting**, the job's interrupt; Compact… is not offered for it again while it runs. When it ends the list and Details are read back and its last line is said; a failure says "Not compacted: <the CLI's words>" (the alert too), a stop "Not compacted: stopped". The open session's own Compact still goes through its session's `compact` line, untimed, as before.
- [x] **Finding 4 -- the ask is joined, the changes chained** (`checkBinary()`, `asking`; `PlaceChanges`): the vocabulary ask is held as a task every `checkBinary()` awaits before comparing the file, so nothing returns on the flags it cleared -- Settings' check included. `AppViewModel`'s route changes go through `PlaceChanges.apply`, each change awaiting the one before it, so Sessions then Tasks during a re-ask runs `cameIntoView()` then `leftView()` in that order, the session ends paused, and Tasks reads once the binary has said what it can do; `settled()` lets a test wait for every change made.
- [x] **Finding 5 -- Roles under the session's own suite** (`refreshRoles()`, `rolesFollowSuite()`): `models status --suite <name>` for the suite the session runs under (`SessionViewModel.runningSuite`: the `session` event's word, else the launch's flag), `--suite off` for none, plain `models status` only where neither says; the `suite` and `footprint` fields are left out (`notRoles`), since the Suite line says the suite. A `session` event under another suite than the roles were read under -- `/suite`, the header, another session opened -- reads them again; an earlier read landing after a later one is let go; a read that fails clears the rows an earlier one read (found in review: a move to rich whose read failed left duo's `(via suite duo)` rows under a Suite line saying rich), so the inspector shows the failure alone, as recall's does. Unread, they wait for the inspector, as before.
- [x] **Previews**: `SessionList` "A saved chat compacting: its row busy, Stop in its menu", over the module's new `PreviewJobs` (a run that works until stopped, starting nothing); `SessionsScreen` "Recall that can't be read: the failure alone, Forget still offered" and "Forgetting what recall holds when it can't be read: the question says so", over `SessionsPreview.documents(recall: false)`. Every preview library is handed `PreviewJobs`.
- [x] **The project**: `PresentationSessions` and its test bundle depend on and link `BusinessJobs` (the app already embeds it). The test fakes: `ScriptedStarter.outcome` settable (apogee installed meanwhile), `ScriptedRunner.hold(_:)`/`release()` (a binary slow to answer), `ScriptedJobs`/`ScriptedJob` (each run's argv and streaming recorded, driven to done, a failure or a stop); the app bundle's `PlaceChangesTests` has its own speaking chat, slow vocabulary and recorded jobs.
- [x] **Recorded from the branch's binary** (the build tree's `apogee`, 212311e3, over a sandbox `APOGEE_HOME` with mock backends m1-m4, suites duo -- chat m1, utility m2, the default -- and rich -- m3, m4): `models status` plain, `--suite off` and `--suite rich` as JSON (`tests/business/reads/Fixtures/roles-status-duo.json`, `-off.json`, `-rich.json`; the bare one has no `suite` or `footprint` field and `utility: (unset -- the chat's own backend)`), and `chats compact <missing id> --yes`'s refusal (`chats-compact-missing.err`, exit 1); and, from cfaa9e16's build over a copy of that sandbox with rich removed (`config delete-suite rich`), `models status --suite rich`'s refusal (`roles-status-rich-gone.err`, exit 1: `apogee models: --suite: no suite named 'rich' (configured: duo)`).
- [x] **The docs**: this file's codebase map (`sessions`, `app`), DEVELOPER.md's `BusinessReads`, `PresentationSessions`, `PresentationSettings` and `PresentationApp` rows, and the Presentation layer card.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - finding 1: a binary a session's own locate finds is adopted whenever the library has none or a different one; adopting runs `learnCapabilities`, `refresh` and `readModels`, then hands `binaryURL` to every place through one `binaryAdopted` callback, the same sequence `start()` runs; a private session's promised delete then runs on the adopted binary;
  - finding 2: a failed `chats recall` read clears the listing, the count line and the selection on both screens; the inspector shows the failure alone; Forget stays offered, its question saying recall could not be read in place of "These go: …", in one wording for both screens;
  - finding 3: a saved chat's Compact… runs as a supervised job on the jobs core -- no read timeout, registered in `ChildRegistry`, busy in its row, stopped by an interrupt -- its last line or failure toasted, the list and Details read back (a longer fixed timeout considered and rejected: no bound fits every chat and backend);
  - finding 4: the ask in flight is a task every `checkBinary` awaits; place changes apply one after another, each awaiting the one before it, so the last change made is the one in force;
  - finding 5: Roles read `models status --suite <name>`, or `--suite off` for none, the suite the session's `runningSuite`; plain `models status` only where it is unknown; read again when the session's suite changes; the `suite` and `footprint` fields not drawn as Roles rows.
- 2026-11-08 — **The adopted binary is the library's at once** *(flagged)*: `found` is set in `onLocated` itself, before the session's child opens, and the asking and reading follow in a task -- so an act, a read, or the launch's own hand-over still running sees the binary from that moment, and a launch hand-over that began before it can never hand a nil after the adoption's. "A different one" compares the whole `FoundBinary` (path, source and version): a rebuild that says another version is taken up again.
- 2026-11-08 — **The adoption's guess baseline** *(flagged)*: not in the document. A new or fallback-private session opened while no binary was found had no "listed before" set (`listedNow()` needs a binary), so on a binary before the CLI's M28 its own chat would never be identified and the fallback's delete never run. The list the adoption reads is taken as its baseline when the session is the open one, names no chat, writes something and has sent nothing. A session that names its chat (M28) needs none.
- 2026-11-08 — **Compaction words** *(flagged)*: done, the CLI's last stdout line ("compacted <id>: 4 messages into 2, by compactor", as before); refused, "Not compacted: <stderr's last line>" -- the job fold's words, which no longer append the exit as the read's `(exited with status 1)` did -- and the failure alert; stopped, "Not compacted: stopped", with no claim about the chat's state (the CLI saves only on success, but a stop landing after its save is possible); a run whose updates end with no end said, "Not compacted: it ended without saying how". One compaction per chat at a time; different chats may compact side by side.
- 2026-11-08 — **The busy row** *(flagged)*: the row's date gives way to a mini spinner (accessibility "compacting") and its help names the command; the menu's Compact… gives way to **Stop compacting**. The inspector's and the Details sheet's Compact… are hidden or disabled while it runs (`canCompact` false). Nothing else shows the job: it is not on Models › Jobs, as the graph's and Knowledge's own runs are not.
- 2026-11-08 — **The library's default jobs core**: the defaulted `init(starter:runner:preferences:now:clock:)` overload hands it a real `JobStarter()` (the app's registry), inside the module, as the Code Style's default-arguments rule asks; the app passes its own, the previews `PreviewJobs`, the compaction tests `ScriptedJobs`. Tests that never compact keep the short form.
- 2026-11-08 — **Every place change runs, in order** *(flagged)*: none is skipped as superseded -- Sessions then Tasks resumes and then pauses the session, as the guardrail pins, rather than dropping the Sessions change; the last change made is the one in force. A change waits for every change before it, so a slow place's first read (each place owns its reads, out of scope) delays the next change's.
- 2026-11-08 — **Roles re-read on the `session` event, only once read** *(flagged)*: the library compares the suite the roles were read under with `runningSuite` on each `session` event and reads again on a difference; until the inspector has read them once, nothing is read (the inspector reads on appearing, as before), so a session start with the inspector closed costs no read. A paused session moved to another suite reads them when its next child speaks. `suite` and `footprint` are dropped by name -- the deny-list the document names; Models › Roles' allow-list of the six roles is 6d's.
- 2026-11-08 — **The inspector's reads owed until a binary is there** *(flagged; found in review)*: the reads are owed only when the inspector asked with no binary, and are made by the adoption -- before `binaryAdopted`, as a launch reads before every place is handed the binary -- or at the end of `start(inView:)`, after the session is opened, so they read under its launch's suite. Paying them at launch fixes a gap that was there before this item (an inspector open at launch, drawn before discovery answered, read nothing until it or the place was shown again); it costs no read when the inspector read after discovery. `refreshInspector()` also waits for a vocabulary ask in flight, as `checkBinary()` does, so recall is not passed over on flags the ask had cleared. An inspector closed after it asked is still read for once a binary comes.
- 2026-11-08 — **A failed roles read clears them, whatever its suite** *(flagged; found in review)*: any failure, not only one under another suite than the rows were read under -- the rule recall's read follows, and the most conservative: the inspector never shows rows no read just gave.
- 2026-11-08 — **Settings' screen unchanged beyond the wording**: it keeps the failure's reason only for Forget's question (`recallUnread`) and draws nothing new, as the document's scope says; the inspector already drew the failure.
- 2026-11-08 — **The design is not drawn here** *(flagged)*: the prototype still draws a saved chat's compaction as finishing at once, with no busy row or Stop; drawing it in `lib/design/spec` is left for a design follow-up, as 6a left its states, and publishing the canvas is the user's.

**Verified.**
- **Targeted** (the `Apogee` scheme over `PresentationAppTests`, `PresentationSessionsTests`, `PresentationSettingsTests` and `ArchitectureLayeringTests` -- every view previewed, the new dependency declared): 223 cases passed, no compiler warning; the first three bundles (198 cases) then three more times, all passing. After review's two fixes, the same bundles with `BusinessReadsTests`: 329 of 329, no compiler warning. 16 new cases -- `TryAgainAdoptsTests` 5 (`tryAgainAdopts`, `inspectorBeforeTheLaunchsBinary`, `nothingOwedOnceRead`, `privateFallbackDeletedOnTheAdoptedBinary`, `sameBinaryAdoptsNothing`), `SavedChatActsTests/compactStoppedOrRefused`, `ReadsAsDocumentsTests` 2 (`failedReadClearsTheListing`, `failedReadAfterAnEmptyOne`), `CapabilitiesTests/checkWaitsForTheAskInFlight`, `SuiteInspectorTests` 3 (`rolesFollowTheLaunchsSuite`, `rolesFollowASwitch`, `failedReadAfterAMove`), `RecallSeenTests/failedReadSaysSo`, `PlaceChangesTests` 2 (`changesWaitForTheReAsk`, `lastChangeInForce`) and `BinaryAdoptedTests/everyPlaceHasIt` -- and `SavedChatActsTests`' `compactAsksThenRuns` and `compactNothingAndDismissed` moved to the job.
- **Each fix undone, the tests fail**: with all five reverted at once in the working tree (no adoption, a failed recall read keeping the listing and the old wording on both screens, the compaction back on the read's command, `checkBinary()` not joining the ask, the changes unchained, Roles plain and unfiltered), 13 cases failed, each on its finding -- the 11 new regression cases and the two moved compaction cases; `sameBinaryAdoptsNothing` and `lastChangeInForce`, which guard what already worked, passed. With the chain alone removed (the join kept), `changesWaitForTheReAsk` failed three runs of three: the join alone does not order the changes. Each source was put back from its saved copy and compared (`cmp`). Review's fixes the same way: with the owed reads unpaid (the adoption's and the launch's) and a failed roles read keeping its rows, `tryAgainAdopts` (no roles, no recall, nothing read under the session's rich), `inspectorBeforeTheLaunchsBinary` and `failedReadAfterAMove` (duo's rows kept) failed; `nothingOwedOnceRead`, which guards the cost, passed; the source put back and compared.
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1052 of 1052 (the xcresult's `totalTestCount`, 1036 before and the 16 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **The design** (above): the busy row and Stop compacting are not in the prototype or on the canvas; a design follow-up draws them, and publishing the canvas is the user's.
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build of the app was launched. Try again after installing `apogee-dev` while the app runs, a compaction past 60 s on a local backend, and a rebuild installed under the running app while switching places are the user's runs.
- **A saved chat resumed while it compacts**: opening that chat, or coming back to a paused session on it, while `chats compact` runs lets the session load the history before the compaction saves, and its next turn's save writes the uncompacted history back -- the compaction lost, nothing corrupted. That was possible within the old 60 s too; with no bound it can last longer. Holding a resume until the chat's compaction ends is left for a follow-up.
- **Out of scope, as the document says**: the CLI's own compaction speed, the graph acts' recorded 60 s bound, Settings' recall screen beyond Forget's wording, and each place's own reads on a change.

### 2026-11-08 — `installs-and-settings-one-at-a-time` (backlog item 6c): one install at a time wherever it starts, and Settings recovers, queues and says what is unset

**Why.** Four findings from the second sweep (2026-10-31), re-read at `b26550bb`, each a guard on a child the app starts from a place, checked at the wrong moment, never released, or refusing without a word:
1. **An install started without asking whether another ran**, so two `train setup` runs could share the one environment. 4f's rule ("One install at a time", [Milestone E](#milestone-e--the-audits-gui-findings)) was applied only when a refusal became a consent (`installElsewhere()` in Voice, Video and Compose), never in `install()` itself, nor when a failed install raised its rebuild (the CLI's M19, `InstallConsent(afterFailed:)`, the install sheet's rebuild of 2026-10-31), nor in Settings' `bootstrap`. A consent stays on its view-model until used or declined, so one raised while nothing installed was still live when another place's install, or the bootstrap, ran: two environment creates and two pips into one environment, or a rebuild moving the environment aside under a running clip. The CLI takes no lock on the environment (`train.cpp`'s create and rebuild path), so nothing stopped the second run.
2. **A failed `check --fix` or `bootstrap` greyed both Health buttons out until relaunch**: `fix()` cleared `fixing` only when the run did not fail, the buttons stay `.disabled(model.fixing != nil)`, the dead run's busy line stayed under them, the toast said `<args> stopped`, and no job was kept, so there was no Stop.
3. **A Settings change made while another ran was dropped without a word**: `change()` returned at `guard working == nil`, no toast, no failure, while the permission Picker stayed enabled -- so `write_file: deny` set straight after another tool's deny kept its more permissive level, on a security setting.
4. **An unset web search address showed blank, and Set took an empty field**: `config get` of an unset key prints an empty line and exits 0, which `value()` returned as `""`, so `Text(model.webSearch ?? "not set")` drew an empty row; `config set tools.search.url ''` cleared an address with no warning.

- [x] **Entry 1 -- asked when an install starts** (`AppViewModel.installing(in:)`, `usingEnvironment(in:)`; `InstallConsent.waits(installing:usingEnvironment:)`, `heldBack(by:)`): the composition root's two registry predicates now answer with the running command as the children registry labels it (`apogee train setup`, `apogee bootstrap`; `apogee video generate …`), or `nil` -- an install is a `train setup` or the bootstrap; a run on the environment is `video generate`, `video compose`, `voice say` or any `train …` -- matched on the command words, exact or followed by more. `installElsewhere` (now `() -> String?`) is handed to Video, Compose, Voice and, new, Settings; `usingEnvironment` to the three media places. Each place's `install()` asks before it starts: with another install running it starts nothing, says `<running> is already running: press Install again once it has finished` (`Rebuild` for a rebuild) and keeps the consent, so the sheet's button works once it has; a rebuild consent also waits while a run uses the environment's Python, `<run> is using Apogee's Python environment: press Rebuild again once it has finished`, where a plain install does not wait (it adds packages; it moves nothing). A failed install's rebuild is raised only when nothing else installs; otherwise `<running> is already running: once it has finished, <the rebuild> rebuilds the environment` is said and the failure stays on its card. The refusal path already in place now says the running command too (below). The wording lives once, in BusinessMedia, for the three places.
- [x] **Entry 1 -- Settings' bootstrap asks the same registry** (`SettingsViewModel.installElsewhere`, `fix(_:)`): `bootstrap` with an install running starts nothing and says `<running> is already running: run bootstrap again once it has finished`; `check --fix` installs nothing (`apply_fixes`) and never asks, and shares Health's one `fixing` slot with bootstrap as before.
- [x] **Entry 2 -- every fix ends in a state that can run again** (`fix(_:)`, `fixJob`, `stopFix()`, `canStopFix`): the fix's job is kept; when it ends `fixing` is cleared on every end, after Health's re-read, so both buttons come back; a failure keeps the CLI's words as the red line (until the next read, as before) and toasts `<args> failed: <message>`, a stop `<args> stopped`, a finish `<args> finished`. Health draws **Stop** beside the busy line (`SettingsView`, small, off once the job has ended), stopping as the media install cards do, `grace: .seconds(10)`.
- [x] **Entry 3 -- a change made during another is queued** (`change(…)`, `inTurn(_:)`, `made(…)`, `registerOne(…)`): each change waits for the one before it on a chain of tasks (the pattern of 6b's `PlaceChanges`) and runs with its own toast and read-back, in the order made; nothing is disabled anew and nothing is dropped. `register()`'s `providers register` path, which set `working` itself and returned at the same guard, takes its turn on the same chain. `working` names the change running now.
- [x] **Entry 4 -- unset reads as unset** (`value(_:_:)`, `setConfig(_:_:)`, `canSet(_:)`): an empty trimmed answer is `nil`, so the row says "not set"; `setConfig` runs nothing for an empty or blank value, and the pane's Set is disabled while the field is (`SettingsViewModel.canSet`). Clearing an address stays a console command (the CLI has no `config unset`).
- [x] **Previews** (ADR 0004): `SettingsView` "Backends after a failed check --fix: both buttons back, the CLI's words in red", over a new `PreviewFailingJobs` (a run that exits 1 with nothing on stderr, as `check --fix` exits while a row still fails, so the fold says it in its own words); "Backends: check --fix running, with Stop" (renamed from "check --fix running", now drawing Stop); "Permissions: no web search address yet, said not set, Set off while the field is empty", over `SettingsPreview.unsetAddressRunner`, which answers `config get tools.search.url` with the binary's empty line. `SettingsPreview.settings` takes a `jobs:` starter.
- [x] **Recorded from a binary** (the build tree's `apogee` 0.2.0, 07e26c6d, 2026-10-26, over a sandbox `APOGEE_HOME` and `HOME` after `config init`, 2026-11-08): `config get tools.search.url | od -c` printed `\n` alone, exit 0; `config set-permission run_command deny` then `config set-permission write_file deny` (each `permissions.<tool> = deny`, exit 0) left both `deny` in `config get permissions` -- the CLI side of entry 3 once the app sends both. (The sweep's scenario says `bash`; the CLI's permission list names it `run_command`.)
- [x] **The docs**: this file's codebase map (`media`, `video`, `compose`, `voice`, `settings`, `app`), DEVELOPER.md's `BusinessMedia`, `PresentationVideo`, `PresentationCompose`, `PresentationVoice`, `PresentationSettings` and `PresentationApp` rows, and the Business and Presentation layer cards.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - with another install running, `install()` starts nothing: the toast says `<the running command> is already running: press Install again once it has finished`, and the consent is kept so the sheet's Install works once it has;
  - a failed install's rebuild consent is raised only when nothing else installs; otherwise its command is said;
  - a rebuild consent also waits while a job in the registry runs the environment's Python (`video generate`, `video compose`, `voice say`, `train …`), refused with a toast naming it; a plain install does not wait for those;
  - Settings' `bootstrap` asks the same registry; `check --fix` does not, and still shares Health's one `fixing` slot with bootstrap;
  - a failed fix clears `fixing`, keeps the CLI's message as the red line, and toasts `<args> failed: <message>`; `<args> stopped` only for a stopped run, `<args> finished` for a done one;
  - Health keeps the fix's job and offers Stop beside its busy line, stopping as the media install cards do (`grace: .seconds(10)`);
  - a change made while another runs is queued and run in order, each with its own toast and read-back; nothing is disabled, nothing is dropped;
  - `value()` reads an empty trimmed result as `nil` (the row says "not set"); Set is disabled while the field is empty or whitespace; clearing an address stays out of the pane;
  - no CLI sibling: a lock on the environment in `train setup` is noted for a later CLI item if wanted (below); this item closes the app's paths.
- 2026-11-08 — **What runs is said by the registry's label** *(flagged)*: the toasts name the running command as the children registry and the monitor label it -- the words before its first option, `apogee train setup`, `apogee bootstrap` -- so the set an install brings is not named. The refusal path that already worked (4f) now says the same: `apogee train setup is already running: say it again once it has finished` in place of the asked command (`apogee train setup --with voice is already running`), which named the asked set as if it ran when another set's install did. Its three tests (`VideoInstallTests.installElsewhere`, `VoiceInstallTests.installElsewhere`, `ComposeConsentTests.drawnAndElsewhere`) now hand in a label and expect it.
- 2026-11-08 — **A rebuild held back drops its retry** *(flagged)*: not raising the rebuild leaves nothing waiting -- the failed install's card stays in its words, the toast names the rebuild, and the refused clip, composition or speech is not kept for later; trying it again refuses again, asks the install, and offers the rebuild then. Keeping a dormant rebuild consent to raise later was rejected: it is the stale-consent shape entry 1 is about.
- 2026-11-08 — **The wording in one place** *(flagged)*: `InstallConsent.waits(installing:usingEnvironment:)` and `heldBack(by:)` in BusinessMedia, so Voice, Video and Compose say the same words rather than three copies; the predicates themselves stay in the composition root, closures to each place (ADR 0001, as the document asks). An install running is named before a run on the environment.
- 2026-11-08 — **What counts as the environment** *(flagged)*: the document's list, matched on the command words: `apogee video generate`, `apogee video compose` (an edit's preview dry run included), `apogee voice say`, and every `apogee train …` job (a training run, a pipeline, the cycle; `train setup` is an install and already waits). Not waited for: a model conversion run as a job (`models convert --mlx` drives the environment's Python too) and a session on an MLX backend, whose server runs on it but is the session's child, not a job. Both are left for a follow-up if wanted.
- 2026-11-08 — **The queue's reach** *(flagged)*: Settings' own changes (keys, permissions, hosts, the default video, `config set`, recall's forget) and `providers register` share one chain. The controls already disabled while a change ran (Register…, Allow, Remove) stay so -- not a silent drop, and "nothing is disabled" read as "the queue adds no disabling". The Xcode pane's changes (`XcodeSettings`, its buttons disabled while its own change runs, 5a) keep their own guard and are not queued with Settings'. A permission's Picker shows the earlier level until its own queued change's read-back, since it reads `entry.level`.
- 2026-11-08 — **A fix's end** *(flagged)*: the job handle is released the moment the run ends, so Stop goes off during Health's re-read; `fixing` is cleared after that re-read, as a finished fix always was, so the buttons come back with the new Health. A run whose updates end with no end said is `<args> ended without saying how` (6b's wording). The bootstrap's waiting toast: `<running> is already running: run bootstrap again once it has finished`.
- 2026-11-08 — **Which fix fails** *(noted)*: at HEAD the CLI's `bootstrap` never exits non-zero for a skipped step ("Never fatal", `bootstrap_cmd.cpp`), so the failed-fix path is reached by `check --fix` -- which exits as its report passes, so non-zero while a row still fails -- or by a bootstrap that cannot run (an older binary's parser refusal, a signal). The tests script a bootstrap refused by an older binary's parser; the preview a `check --fix` exiting 1.
- 2026-11-08 — **Set takes the value as typed**: a blank value runs nothing; any other is passed unchanged (no trimming added).
- 2026-11-08 — **The design is not drawn here** *(flagged)*: the prototype draws Health's fix with its "working" line and no Stop, and no failed fix or unset address; drawing them in `lib/design/spec` is left for a design follow-up, as 6a and 6b left theirs, and publishing the canvas is the user's.

**Verified.**
- **Targeted** (the `Apogee` scheme over `BusinessMediaTests`, `PresentationAppTests`, `PresentationSettingsTests`, `PresentationVoiceTests`, `PresentationVideoTests`, `PresentationComposeTests` and `ArchitectureLayeringTests` -- every view previewed): 222 of 222 passed (the result bundle's count), no compiler warning. 17 new cases -- `InstallConsentErrorTests/waitsWhenItStarts`; `OneInstallTests` 3 (`predicates`, `everyPlaceAsks`, `bootstrapWaits`); `SettingsHealthTests` 3 (`failedFixRecovers`, `stopEndsTheFix`, `bootstrapAsksTheRegistry`); `SettingsViewModelTests` 3 (`changesQueue`, `unsetReadsAsUnset`, `emptySetRunsNothing`); `VoiceInstallTests` 4 (`consentWaitsForAnotherInstall`, `rebuildOfferWaits`, `rebuildWaitsForTheEnvironment`, `installBesideARun`); `VideoInstallTests` 2 (`consentWaitsForAnotherInstall`, `rebuildWaits`); `ComposeConsentTests/installsWaitWhenTheyStart` -- and the three refusal-path tests moved to the label. The test fakes: Settings' `HeldJob`/`HeldJobs` (a fix ended by hand: done, failed with its stderr, stopped with its grace), `HoldingRunner` (one change held until released, `config get` answered as the binary does) and `SettingsToasts`; the app bundle's `StartedJobs`.
- **Each fix undone, the tests fail**: with every fix neutralised at once in the working tree (no wait at an install's start, the rebuild raised beside another install, Settings not handed the registry, bootstrap not asking, a failed fix keeping `fixing`, a change dropped at `working == nil`, an empty answer read as a value, an empty Set run), 14 cases failed, each on its finding; the three that passed guard what is not a fix (`installBesideARun`, a plain install beside a run) or a new capability not undone (`stopEndsTheFix`, the predicates themselves). Each source was put back from its saved copy and compared (`cmp`).
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code, the layer cards included): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1069 of 1069 (the xcresult's `totalTestCount`, 1052 before and the 17 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build of the app was launched. Two installs from two places (a consent left up in Voice while Video installs), a failed `check --fix` with Stop, two quick permission changes, and the Web search row on a fresh config are the user's runs on `apogee-dev` once M18 lands -- among them whether the toast reads clearly beside the consent sheet it leaves up.
- **The design** (above): the Stop, the failed fix and the unset address are not in the prototype or on the canvas.
- **A CLI-side lock on the Python environment** (noted, not queued, as the document says): two terminals, or a terminal beside the app, can still run `train setup` together, and the console runs what the person types even while another install runs -- though the app's own installs now wait for a console's `train setup`, which the registry lists. A lock in the CLI's `train setup` would close those; it is for a later CLI item if wanted.
- **Out of scope, as the document says**: a Clear for the web search address, and the console's own runs of `train setup`.

### 2026-11-08 — `models-and-suites-read-right` (backlog item 6d): the Jobs tab, Suites and Roles show what the CLI did

**Why.** Four findings from the second sweep (2026-10-31), re-read at `b26550bb`, each a place where the Models or Suites place told the person something false about their store or their configuration:
1. **A failed quantization beside a same-model sibling showed its step ticked and opened the sibling's GGUF.** A store job's set-making step was done once as many sets had *landed* in its model folder as steps before it (`Download.isDone`), and Show the weights fell back to the first handle landed (`firstLanded`). Two quantizations of one F16 share a folder, so Q4_K_M's GGUF ticked Q8_0's step -- while it ran, after it failed, and on its Run again, which carries the first run's read. A regression of 4e's "What a job registers or shows is what its own run says it made".
2. **Stop did nothing while a store job's first store read ran, and the job then started.** `startStore` reads `models list --all` before it launches; the card counted as running and showed Stop, but `stop` asked the job, which did not exist yet, so the press was lost and `models convert`, `quantize` or `repair` started when the read answered. A break of 4c's "Stop always ends a job".
3. **Suites never recognised a default suite with a description.** `models status` writes `suite: <name>   (<description>)`, and the place compared that whole value to the suite's name: no badge, "Use for new sessions" still offered after it succeeded. A regression of 1k.
4. **Models › Roles drew the suite and its footprint as two more roles** whose pickers ran `config set-default-suite <backend>` (exit 1) and `config set-default-footprint <backend>` (exit 106), because `RoleAssignment.list` made a row of every field.

- [x] **Finding 1 -- a store job ticks on its own run's sets** (`DownloadsViewModel.Download.isDone`, `firstLanded`, `named`, `storedPath(_:)`, `name(_:_:)`): a quantization's step is done only once its run named its GGUF and `models info` placed it in its own model folder (`made`, identified when it ended well), and Show the weights opens `made` alone -- none when its run named none. A conversion ticks on `named`: each line of its output that is a path alone -- a GGUF, never the `-mmproj.gguf` projector beside it, or an MLX directory -- whose `models info` is a GGUF or MLX set in its own folder and not its source, each once, in order; a resume or a Run again keeps them, as the same job. `landed` is still read as before, and decides nothing.
- [x] **Finding 2 -- Stop before the child exists** (`stop(_:)`, `Download.stoppedBeforeRun`, `startStore`; `JobEnd.stoppedBeforeStart(_:)` in BusinessJobs): a Stop on a Convert…, Quantize… or Check the files card while its first store read runs ends the card at once -- stopped, "Stopped before it ran: nothing ran" (`DownloadsViewModel.stoppedBeforeRun`), nothing to resume -- and the read's answer, success or failure, is dropped: nothing launches. The card offers Run again (a fresh read, then the job) and Dismiss, as any stopped store job does.
- [x] **Finding 3 -- the default suite by its name** (`SuitesViewModel.defaultSuite(in:among:)`): the typed footprint's `suite` where `models status` carries it (the CLI's M31), else the `suite` field matched against the names `config get suites` gave -- the name alone, or the name followed by `   (`. Never `config get models.default_suite`.
- [x] **Finding 4 -- Roles shows only roles** (`RoleAssignment.resolved`, `RoleAssignment.list`, `RoleAssignment.suite(from:)`; `ModelsViewModel.rolesSuite`; `RolesView`): the list keeps the six roles `models status` resolves (chat, embedding, extraction, vision, transcription, utility), so `suite`, `footprint` and any field a later CLI adds are tolerated and never a picker; the suite they resolve under is its own value, drawn above the rows as "Roles resolve under suite duo (Suites changes it)", with no picker.
- [x] **Recorded from `apogee-dev`** (the build tree's dev-channel binary, 6dfc9ebf, over a sandbox `APOGEE_HOME` and `HOME` after `config init`, 2026-11-08): mock backends m1-m4, `config add-suite duo --chat m1 --utility m2 --description "two"`, `rich` (m3, m4), `config set-default-suite duo`. `models status --output-format json` (`suites-models-status-described-typed.json`: the field `duo   (two)`, the typed `footprint.suite` `duo`; `--suite duo` gave the same bytes), `--suite rich` (`suites-models-status-described-rich-typed.json`), `config get suites`, `suites.duo` and `suites.rich` (`suites-config-get-described.txt`, `-duo.txt`, `-rich.txt`) and `models list` (`suites-models-list-described.json`). `--suite off` gave `roles-status-off.json` byte for byte, which the tests reuse as the state before the default is set. The sweep's two probes repeated: `config set-default-suite m1` exited 1 with `no suite named 'm1' (configured: duo, rich)`, and `config set-default-footprint m1` said `A subcommand is required`.
- [x] **Previews** (ADR 0004): `RolesView` "Roles under the default suite duo, described: the six roles and the suite as a line, no Suite or Footprint row" over `ModelsPreview.describedSuiteRunner`; `SuitesScreen` "A described default suite: duo's badge, and Stop using it by default" over `SuitesPreview.described`; `DownloadsView` "A quantization stopped while the store was read first: nothing ran, Run again and Dismiss" over a new `PreviewSlowStore`, whose reads answer after three seconds. The recorded documents are copied into each module's `Previews/PreviewDocuments.swift`.
- [x] **The docs**: this file's codebase map (`jobs`, `reads`, `models`, `suites`), DEVELOPER.md's `BusinessJobs`, `BusinessReads`, `PresentationModels` and `PresentationSuites` rows, and the Business and Presentation layer cards.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - a quantization's set-making step is done only when `made` is set, and shows running while it runs; Show the weights on a quantization's card opens `made` alone and is not offered when its run named no GGUF; a Run again starts with that step not done;
  - a Stop pressed before the first store read answers ends the card stopped, "Stopped before it ran: nothing ran"; the read's answer is dropped and nothing is launched; the card offers Run again and Dismiss;
  - Suites takes the default from the typed `footprint.suite`, else the `suite` field matched against the suites just read (the name exactly, or the name followed by `   (`), never `config get models.default_suite`; the Sessions place's read is left as it is;
  - `RoleAssignment.list` keeps an allow-list of the six roles `models status` resolves, the six `about()` describes;
  - Roles shows the active suite as one line above the rows, "Roles resolve under suite duo (Suites changes it)", with no picker; the footprint stays on the Suites screen.
- 2026-11-08 — **The conversion's open call, checked: its output names each set it stores**, so a conversion ticks on those names (the default's "if it does"). Checked in the CLI's source at HEAD (`models_pull.cpp`), not by a run: a GGUF conversion prints the file it stored on a line of its own (or under `already converted:` / `already here -- these exact weights are at`), its projector on the next; a chained quantization prints its file the same way, or under `already quantized:`; an MLX conversion prints its stored directory. No conversion was run to record it -- that needs real weights and the converter's Python environment -- so the tests' output lines are hand-written from that source *(flagged)*.
- 2026-11-08 — **Stop ends the card at once** *(flagged)*: at the press, not when the read answers, so Dismiss is there immediately; `stop` and `dismiss` need no further change, and a Dismiss while the read is still out leaves a read whose answer starts nothing.
- 2026-11-08 — **The store's read stays as 4e built it** *(flagged)*: the first read before a store job (its failure still the job's failed first step) and the read-backs as it speaks are kept -- the document keeps the pre-read and builds finding 2's fix on it -- though no step now ticks on what they find (`landed`). Dropping them, and with them the pre-read's window and its seconds over a large store, is a follow-up if wanted.
- 2026-11-08 — **A conversion's named sets ride a resume and a Run again** *(flagged)*: they are its own run's, so "Run again carries what it made" (4e) stands for a conversion -- unlike a quantization, whose `made` is named again by the run that makes or finds it.
- 2026-11-08 — **Two fallbacks for the suite's name** *(flagged)*: Suites matches the field against the suites it read (the default's rule); Roles, which reads no suite list, cuts the field at the CLI's `   (` (`RoleAssignment.suite(from:)`). Both take the typed footprint first, which every binary since the CLI's M31 carries.
- 2026-11-08 — **The untyped twin is derived** *(flagged)*: `suites-models-status-described.json` is the recorded typed document with its `footprint` object removed -- the shape a binary before the CLI's M31 prints -- since only the current binary was run. Every earlier typed/untyped pair in the fixtures differs by exactly that key (checked).
- 2026-11-08 — **The Stop line is the card's outcome**, the words the CLI never printed kept apart from its log; `JobEnd.stoppedBeforeStart` is a BusinessJobs constructor beside 4e's `notStarted`, so the view-model names no Infrastructure type.
- 2026-11-08 — **The design is not drawn here** *(flagged)*: the prototype draws no Roles suite line, no card stopped before it ran, and its Suites default from an undescribed suite; drawing them in `lib/design/spec` is left for a design follow-up, as 6a-6c left theirs, and publishing the canvas is the user's.

**Verified.**
- **Targeted** (the `Apogee` scheme over `PresentationModelsTests`, `PresentationSuitesTests`, `BusinessReadsTests` and `BusinessJobsTests`): 271 of 271 passed (the result bundle's count), no compiler warning. 9 new cases (11 runs, the Stop's three arguments each) -- `JobIdentityTests/sameModelSiblings`, `stopBeforeTheFirstRead` (three arguments: convert, quantize, check); `StoreJobsTests/convertNamesOnlyItsOwn`; `SuitesViewModelTests` 3 (`describedDefault`, `useDescribedForNewSessions`, `everyRecordedDefault` -- every recorded `models status`, described or not, reading its default); `ModelsTests/rolesUnderADescribedSuite`; `ModelsViewModelTests/rolesUnderASuite` (every role assigned every backend, typed and untyped, never `set-default-suite` or `set-default-footprint`); `JobResumeTests/stoppedBeforeStart` -- and five conversion cases moved to named sets (`StoreJobsTests/convertJob`, `stopAndResume`; `JobIdentityTests/resumeKeepsTheStoreJob`, `convertTicksOnlyOnItsOwn`, `convertCountsItsOwnRegistrations`), their output lines the stored paths `models convert` prints. `ScriptedRunner.holding(_:)` holds a read until the test releases it.
- **Each fix undone, the tests fail**: with the old ticking (landed counted for both kinds, `firstLanded` from it), the old `stop` and no drop of the read's answer, the raw `suite` field and every field a role, all put back in the working tree at once, 11 cases failed: the 8 new guardrails that run there (the BusinessJobs fold, a new constructor, was not part of the run), the Stop's three arguments each, and three of the moved conversion cases (`convertJob`, `resumeKeepsTheStoreJob`, `convertCountsItsOwnRegistrations`); the other two moved ones (`stopAndResume`, `convertTicksOnlyOnItsOwn`) pass either way, since landed and named agree there. Each source was put back from its saved copy and compared (`cmp`).
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code, the layer cards included): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1078 of 1078 (the xcresult's `totalTestCount`, 1069 before and the 9 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build of the app was launched. Two quantizations of one model at once (one failing), Stop the instant a Quantize… card appears on a large store, "Use for new sessions" on a described suite, and Roles under a default suite are the user's runs on `apogee-dev` once M18 lands -- and a real conversion with `--register-with`, which would confirm its printed paths tick its steps as the source says.
- **The design** (above): the Roles suite line and the card stopped before it ran are not in the prototype or on the canvas.
- **Out of scope, as the document says**: the CLI's `models status` text and fields (unchanged), the Sessions place's `config get models.default_suite` read, and a pull, which launches at once and has no pre-read.

### 2026-11-08 — `console-matches-the-exec-line` (backlog item 6e): the console splits a line as the exec line does, and Tab edits only the line it asked about

**Why.** Two findings from the second sweep (2026-10-31), each confirmed against `ConsoleViewModel` at HEAD: the console's two halves of one promise, that a line typed there reaches the binary, and Tab edits it, exactly as the CLI's exec line (37h) does:
1. **A backslash inside double quotes was dropped before any character.** `split`'s backslash branch ran ahead of its quote branch, so inside double quotes every backslash escaped the character after it and was itself dropped; a POSIX shell, and the CLI's own splitter that the exec line runs (`cli/line_tokens`, `line_tokens.cpp:52-59`), drop it only before `"`, `\`, `$` or a backtick. `embed query docs -- "match \d+ in C:\temp"` reached the binary as `match d+ in C:temp` (the sweep's harness probe). A regression of 2b's "split as a shell splits it".
2. **A completion that landed after more typing replaced the wrong word.** `complete()` acted on whatever the input was when `apogee __complete` answered, and each Tab is its own task, so answers could land late or out of order: `models in`, Tab, then ` x` before the answer gave `models in info `. An extension of 4g's "Completion edits what was typed", which made Tab replace the word as typed but never checked it was still the one asked about.

- [x] **Finding 1 -- the CLI's quoting table, exactly** (`ConsoleViewModel.split(_:)`, `escapedInDoubleQuotes`): the split walks the line's characters with one look ahead. Inside double quotes a backslash followed by `"`, `\`, `$` or a backtick appends that character and skips both; before anything else, or at the line's end, it is an ordinary character of the word, so `"C:\temp"` and `"\d+"` keep their backslashes. Inside single quotes nothing escapes; outside quotes a backslash takes the next character, and one ending the line is no line, as before. `partialStart` is still where the word began, and `quoted`, which escapes `"` and `\`, still splits back whole. The doc comments on `Split`, `words` and `split` say which characters escape.
- [x] **Finding 2 -- an answer applies only to the line it was asked about** (`complete()`): the input asked about is kept beside its split, and once `__complete` answers, the answer -- one candidate, several, or a failure -- is dropped unless the input still equals it, before `accept` or `suggestions` is touched. The line and the offered candidates stay as they stand. The view's Tab handler is unchanged.
- [x] **Every word the exec line passes, and no other split** (found by the review, fixed in this item): the quoting table alone left three places where a line still reached the binary otherwise than from the exec line, which this item's promise and these docs call exact.
  - **An empty last word is run**: `arguments(_:)` keeps the last word whenever one was begun (`partialStart` short of the line's end), so `say ''` runs `say ""`, `config set some.key ""` runs with its empty value instead of another command, and `'' ""` runs two empty words -- `tui_child.cpp:181-189` passes all of `line_tokens(line).words`.
  - **Only the CLI's four blanks split** (`isBlank`, `line_tokens.cpp:9-11`): a space, a tab, LF and CR, never `Character.isWhitespace`, so a no-break space (⌥Space types one), U+3000 or U+2028 stays inside its word. The line is read by its Unicode scalars (`tokens(_:)`, `escapedInDoubleQuotes` a set of scalars): the CLI reads bytes, and every byte it treats specially is ASCII, which in UTF-8 is never part of another character, where Swift's characters merge CR LF -- or a combining mark -- into the blank, quote or backslash before it. `partialStart` counts scalars, and `accept` cuts the line there; `quoted` decides and escapes scalar by scalar on the four blanks.
  - **A line that does not split says why in the CLI's words** (`Unsplittable`, `line_tokens.cpp:35`, `:64`, `:71`): "A single quote is left open.", "A double quote is left open.", "A backslash ends the line with nothing to escape." -- where every case was told "A quote is left open.".
  - **The line is split as typed** (`run()`): the exec line splits the line untrimmed (`runner_view.cpp:161`), so the console does too, and `say end\ ` runs `end ` with its escaped space. The line kept in the history and shown is trimmed of the four blanks alone (`trimmed`), never of one a backslash made part of the last word, so a recalled line runs as it ran; the shown line drops a leading `apogee` only before one of the four blanks.
- [x] **The tests** (`tests/presentation/console/`): `ConsoleViewModelTests` gains the CLI's quoting table case for case, each row citing `line_tokens_test.cpp` or the splitter's own rule, checked through `arguments`, the words a run is started with -- the empty-word rows (`:30-31`) among them -- with rows for the four blanks (a no-break space, U+3000 and U+2028 inside a word, CR LF, a backslash before CR LF, a combining mark after a blank, a quote and a backslash), the three reasons a line does not split, the sweep's own line and the word being typed's start (`quotingTable`); a round trip of `quoted` for candidates holding `\d`, `C:\temp`, `$`, a backtick and quotes (`quotedRoundTrips`); `run()` started with `["say", ""]`, `["config", "set", "some.key", ""]`, `["", ""]`, a no-break space kept in its word, leading and trailing blanks dropped and an escaped last one kept, with each unsplittable line's words (`runsEveryWord`); and Tab cutting by scalars after a decomposed letter and a combining mark (`completionCountsScalars`). `edges` and `bareApogee` read the new words. `ConsoleSafetyTests` gains a stale answer of each kind dropped, with a held answer on the unchanged line still completing (`staleAnswerDropped`), and two Tabs released in both orders (`answersOutOfOrder`). The bundle's `ScriptedRunner.holding(_:)` holds a command until the test releases it, as 6d's models runner holds a read.
- [x] **The docs**: this file's codebase map (`console`), DEVELOPER.md's `PresentationConsole` row, and the Presentation layer card. No preview changed: nothing the console draws looks different.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - a stale answer is detected by comparing the current input with the one asked about -- one string kept in `complete()`, never a request counter: two Tabs on one line get the same answer, so whichever lands is right, and a line typed away and back is still the line the answer was for;
  - a dropped answer leaves the offered candidates as they stand; clearing them as the person types is not part of this fix;
  - the Swift tests carry the CLI's quoting cases as their own table, each row citing `line_tokens_test.cpp`, since the app cannot link the CLI's splitter (the machine-mode rule).
- 2026-11-08 — **A stale failure is dropped too** *(flagged)*: the check stands before the outcome is read, so a `__complete` that failed after the line changed clears no candidates, as the document's seam puts it ("before `accept` or `suggestions` is touched").
- 2026-11-08 — **The whole table** *(flagged)*: the tests carry the CLI's whole first case and its open-quote case (`line_tokens_test.cpp:23-38`, `:44-47`), not only the `:32-39` the document names, plus a backtick row citing `line_tokens.cpp:54` and the blank rows citing `line_tokens.cpp:9-11` and `:69-76`, since the CLI's own tests escape no backtick and split at no Unicode space.
- 2026-11-08 — **The empty word, the four blanks and the backslash's words, fixed here** *(flagged)*: the document's scope was the quoting table, but its core constraint is that a typed line reaches the binary as it would from the exec line, and these docs say exactly; the review found the three places where it did not, so they are fixed in this item rather than queued.
- 2026-11-08 — **Read by Unicode scalars, not characters** *(flagged)*: splitting Swift characters at the four blanks, with CR LF special-cased, would still differ from the CLI's bytes where a combining mark follows a blank, a quote or a backslash, and where a backslash precedes CR LF (the exec line keeps the CR and splits at the LF). Scalars match the bytes on every valid line, so `partialStart` counts scalars and completion cuts the line there.
- 2026-11-08 — **All three reasons in the CLI's words** *(flagged)*: the review asked for the backslash's own words; the two quotes take theirs too ("A single quote is left open.", "A double quote is left open."), in the console's sentence form, where both were "A quote is left open.".
- 2026-11-08 — **The line split as typed, kept trimmed** *(flagged; found while fixing, beyond the review's list)*: trimming before the split dropped the escaped space of `say end\ ` and refused the line, where the exec line runs it. The split now reads the input untrimmed, and the history keeps the line trimmed only of blanks whose removal leaves its words the same.

**Verified.**
- **Targeted** (the `PresentationConsole` scheme, on the final code): 17 of 17 passed (the result bundle's count), no compiler warning. 6 new cases: `ConsoleViewModelTests/quotingTable`, `quotedRoundTrips`, `runsEveryWord`, `completionCountsScalars`; `ConsoleSafetyTests/staleAnswerDropped`, `answersOutOfOrder`.
- **Each fix undone, the tests fail**: the four were written first and run against the unfixed source: 3 failed, each on the findings themselves -- `"g\h"` split as `gh`, the sweep's line as `match d+ in C:temp`, `models in` + ` x` completed to `models in info `, a stale answer of each kind clearing or replacing the candidates, and the two orders giving `models info "My Model" info ` and `models info info "My Model" `. `quotedRoundTrips` passed either way, since `quoted` doubles every backslash: it pins that the fixed rule keeps the round trip.
- **The review's fixes undone, one at a time, the tests fail** (a scratch copy of the app, the `PresentationConsole` scheme, 17 cases each): the empty last word dropped again -- `quotingTable` (`'' ""` gave `[""]`) and `runsEveryWord` (`say ''` started `["say"]`, `config set some.key ""` started `["config", "set", "some.key"]`), 2 failed; every Unicode blank splitting again -- the same two (`models list` with a no-break space gave two words), 2 failed; "A quote is left open." again -- `edges` and `runsEveryWord`, 2 failed; the line trimmed of Unicode spaces and split trimmed, as before -- `runsEveryWord` (`say end\ ` refused, the no-break space trimmed), 1 failed; Tab cutting the line by characters -- `completionCountsScalars` (`say café Bo` became `say café BBob `), 1 failed.
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code, the layer card included): green -- the CLI's 4507 of 4507 ctest cases (the usual one skipped, no `pdftotext`; no C++ changed here), and the macOS app 1084 of 1084 (the xcresult's `totalTestCount`, 1078 before and the 6 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build of the app was launched. A double-quoted regex or Windows path typed in the console, `config set <key> ""` and a ⌥Space typed inside a word, and a Tab pressed before a slow `__complete` answers, are the user's runs on `apogee-dev` once M18 lands.
- **Out of scope, as the document says**: further shell behaviour in the console (expansion, globbing, here-documents), clearing offered candidates as the person types, and the CLI's splitter and exec line, which are unchanged. The console's own leading `apogee`, dropped before a run (2b), stays the console's: the exec line has none to drop. The design is unchanged too: the console looks the same.

### 2026-11-08 — `library-editor-keeps-edits` (backlog item 6f): the Library editor keeps edits, and Play gives an image to a symphony that takes one

**Why.** Two findings from the second sweep (2026-10-31), re-read at HEAD the same day; each a place where the Library's own pages lost or blocked what the person brought:
1. **Close and Esc discarded edits without asking.** `EditorSheet`'s Close (Esc through `.cancelAction`) and both sheets' dismiss bindings ran `closeEditor()`, which was `editor = nil` and nothing else. Unsaved typing went silently. Worse, `SymphoniesViewModel.save()` writes the spec before `symphonies show` judges it, so after a refused save the refused text was on disk and the working original lived only in `DefinitionEditor.original`: Close lost it, and the symphony no longer read. The agents' editor wrote the same way and never offered a way back. Under it, `changed` compared the text with an `original` no save moved, so it stayed true after a save that stood and could not key a prompt. Neither 4h's "No save loses typing" nor its "closing mid-save leaves it closed" covered it: a gap, not a reversal.
2. **Play always failed for a symphony that takes an image.** `playIt()` never added `--image`, and nothing read `Symphony.takesImage`, so the shipped describe-answer (CLI 27q) failed the same way every time: `apogee symphonies: 'describe-answer' takes an image with its input, and none was given`, exit 1.

Probed on the branch's `apogee-dev` (`lib/src/cli/build/default/source/apogee-dev`, 6dfc9ebf), `HOME` and `APOGEE_HOME` in a sandbox, `config init` run there: `symphonies list --output-format json` gives describe-answer `"input":{"description":"A question about the image, which is given with --image.","image":true}`; its play without `--image` is refused as above (exit 1); with `--image pixel.png` (a 1×1 PNG written for the probe) it passes that check and stops at `no usable backend is configured` (exit 1, the sandbox has none); `critique-revise --image pixel.png` is refused `'critique-revise' takes no image -- its input is text alone` (exit 1). A notes-digest spec in the sandbox's `symphonies/` read by `symphonies show notes-digest --output-format json` is exactly `symphony-show.json`'s document (its path apart); the same spec with `temprature: 0.2` in its second stage is refused, recorded as `tests/business/reads/Fixtures/symphony-show-unknown-key.err` (the home written `/Users/someone/.apogee`).

- [x] **The editor knows what the file holds** (`DefinitionEditor`): `onDisk`, the text the file holds -- set at open, moved by every write that landed (`wrote`, a save or a put-back), never by a write that failed -- and `onDiskRefused`, whether apogee refused it. `unsaved` is text ≠ on disk, `rewritten` on disk ≠ original; `changed` stays text ≠ original for Save. `closeReason` is nil while a save runs (4h) or with nothing to lose, `.refusedOnDisk` when the file holds a refused text other than the original, else `.unsaved` for typing; `question` and `explanation` are the prompt's words. Its initializer is the module's own, the text defaulting to the original.
- [x] **Close asks first** (`DefinitionEditing`, the protocol `AgentsViewModel` and `SymphoniesViewModel` conform to, with its shared extension): `requestClose()` closes at once when nothing would be lost, else raises `closing` and leaves the editor open; `discardAndClose()`, `leaveAndClose()`, `keepEditing()`; `restoreAndClose()` writes the original, waits for `symphonies show`, and closes only if the file then holds the original -- a write that failed keeps the editor open with its "Not saved: …"; `closeEditor()` closes now, asking nothing (4h's mid-save test still calls it). Opening an editor clears any prompt.
- [x] **The agents' Put it back** (`AgentsViewModel.restore()`): the original written back and read back, offered once a save has rewritten the file (`offersRestore`); the symphonies' stays offered after a refused save (2e).
- [x] **Play's image** (`SymphoniesViewModel`): `image` (a path), `imageName`, `needsImage` (the symphony in view takes one and none is chosen), `canPlay` (a binary, a symphony, no play running, the input, and the image where it takes one), `imageTypes` -- the CLI's list, `png`, `jpg`, `gif`, `webp`, `bmp`. `playIt()` builds `symphonies play <name> --input <text> [--image <path>] --output-format json`, `--image` only where `takesImage`; `select` clears the image when the symphony changes, and so does a copy once it is selected.
- [x] **The views** (`LibraryScreen.swift`): `EditorSheet` is generic over `DefinitionEditing`. Close and Esc call `requestClose()`, both sheets' dismiss bindings route through it, `.interactiveDismissDisabled` holds while something would be lost, and a `confirmationDialog` draws the prompt -- Discard and Keep editing, or Put it back as it was, Leave it and Keep editing; Esc is Keep editing. The symphony page draws `ImageRow` only where `takesImage`: Choose an image… with the types named, or the file's name with Remove and Choose another…, through a `fileImporter` of the CLI's types; Play is disabled by `canPlay`, with "<name> takes an image with its input: choose one to play it." beneath it while it waits.
- [x] **Previews** (each over the module's `Previews/`: `LibraryPreview.agentEditor(typed:saved:saving:closing:)` and `refusedSymphony(closing:)`, the specs as recorded, `LibraryDocuments.symphonyShowUnknownKey` copied byte for byte): editing a prompt, saving, an agent's prompt after a save with Put it back, Close with typing unsaved, a symphony's refused save, Close after it, describe-answer waiting for its image and with one chosen, and the image row's two states. The two editor previews 4h added now build their editor through the view-model.
- [x] **The tests** (`tests/presentation/library/LibraryEditorCloseTests.swift`, 12 cases, over `Scripted.swift`, whose runner gained `clearingFailures`): unsaved typing asked, kept and discarded, for agents and symphonies, typing after a save that stood asked again; nothing to lose closing at once -- opened and closed, and after a save that stood, `changed` true there; mid-save still closing at once; the recorded refusal, then Close asked, Keep editing, and Put it back writing the original first, held open while `show` is held, closed once it answers, `show` asked once more; Leave it closing with the refused text and no further call; a put-back whose write fails staying open; a refused original closing; the agents' restore; the prompt's words; describe-answer's argv from `symphonies-list.json` (no image: no job; then exactly `--image <path>`), `image: false` never carrying it, switching and copying clearing it; and the image types.
- [x] **The design** (`lib/design/spec`): `main.html`'s editor sheet keeps `original`, `onDisk` and `onDiskRefused` as the app does (`libEditor`), Close asks through a new confirm kind `editorClose` (Discard; or Put it back as it was, Leave it, Keep editing), Put it back is offered as in the app, and a symphony editor's save is judged with the recorded refusal (`libRefusal`); the symphony page is drawn from the selected row -- critique-revise, describe-answer (added to the list) and notes-digest (Edit…) -- with the input's description, the image row where `input.image`, and Play waiting with its line; starts `library:unsaved`, `library:refused` and `library:image`; two boards, `ScreenLibraryRefused.dc.html` ("Library · a refused save, asked on Close") and `ScreenLibraryImage.dc.html` ("Library · a symphony that takes an image"), copied from `ScreenLibrarySymphonies.dc.html`, their `json/canvas.json` entries at the Library row's next slots (x 41040 and 42560, the row's heading widened to 44000) and in the order after `ScreenLibraryMCP`; README's count, 56; `BuildContract.dc.html`'s Agents and Symphonies rows name the put-back, the prompt and `--image`.
- [x] **The docs**: this file's codebase map (`library`), DEVELOPER.md's `PresentationLibrary` row and the Presentation layer card.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - the prompt keys on what is on disk, not on `changed`: opening then closing, or closing after a save that stood, closes at once with no prompt;
  - the prompt's words, in the CLI's plain voice: unsaved, "Discard your changes to <file>?" -- "What you typed isn't saved, and closing loses it." -- with Discard and Keep editing; refused on disk, "<file> holds the text apogee refused" -- "Put it back as it was writes the text it held when you opened it, and apogee reads it again. Leave it keeps the refused text in the file, and apogee can't play it until it is fixed." -- with Put it back as it was, Leave it and Keep editing; Esc on the prompt is Keep editing;
  - the agents' editor gains Put it back as it was after any save, not only a refused one; closing after a save that stood does not prompt;
  - write-then-check is kept (2e's and 4h's shape) and Close made safe; checking a copy before writing is not taken;
  - the image chooser takes the CLI's list (png, jpg, gif, webp, bmp), and the binary judges the file, a refusal said in its words as any play's failure is;
  - an image is offered only where the symphony's own document says `image: true`, so the CLI's "takes no image" refusal can't be reached from the page;
  - the design draws the two prompts and the image row in this change;
  - an image in an execute session's `/play` is out of scope.
- 2026-11-08 — **A refused text on disk is asked about before typing** *(flagged)*: when both hold (a refused save, then more typing), the prompt is the refused file's, its explanation adding "What you typed since the save is lost either way.", since Put it back is the only way to the original and Leave it or Discard would each lose it.
- 2026-11-08 — **Put it back and close closes only once the file holds the original** *(flagged)*: a write that fails (the folder gone, say) keeps the editor open, saying "Not saved: …", and Close asks again; an original apogee refuses too still closes, since the file then holds what it held when opened.
- 2026-11-08 — **A refused save whose file holds its original is not "refused on disk"** *(flagged)*: a save of the unchanged text that `show` refuses (an original already broken), or one put back, closes at once -- nothing is lost.
- 2026-11-08 — **Closing mid-save stays unprompted, as the document says** *(flagged for the record)*: so a Close pressed while `symphonies show` reads a save it then refuses still leaves the refused text on disk with the editor gone -- 4h's recorded rule, unchanged here; asking during a save would reverse it.
- 2026-11-08 — **The symphonies' Put it back keeps 2e's rule** *(flagged)*: offered after a refused save only; the document widened the agents' alone.
- 2026-11-08 — **A copy clears the image too** *(flagged)*: `copy()` selects the new symphony itself, so it clears the image as `select` does for another symphony.
- 2026-11-08 — **The image row's extras** *(flagged)*: beside the file's name and Remove, Choose another…; under Choose an image…, the types named ("png, jpg, gif, webp or bmp").
- 2026-11-08 — **Play's enabled state is `canPlay`** *(flagged)*: input of blanks and newlines alone now disables Play, as `playIt` already trimmed them, where the view trimmed only spaces.
- 2026-11-08 — **One sheet over a protocol** *(flagged)*: `EditorSheet` takes either view-model through `DefinitionEditing` instead of five closures; `closeEditor()` moved into the protocol's extension and now also clears `closing`.
- 2026-11-08 — **Recorded, not hand-made**: the refusal is the branch's `apogee-dev`'s words over a sandbox spec with an unknown key, and the tests' and previews' spec texts are the files that recording read.
- 2026-11-08 — **The prototype's choices** *(flagged)*: describe-answer's Play toasts its command line, since no play of it was recorded (the sandbox had no vision backend); a symphony editor's save is refused only for the recorded unknown key; the unsaved prompt has a start (`library:unsaved`) but no board of its own. The repository has no canvas version to bump: the canvas's version moves when the user publishes.

**Verified.**
- **Targeted** (the `PresentationLibrary` scheme, its own derived data, on the final code): 26 of 26 passed (the result bundle's `totalTestCount`, 14 before and the 12 new in `LibraryEditorCloseTests`), no compiler warning (the bundle's one build warning is xcodebuild's own, that a scratch derived data held no coverage profiles to merge); 4h's `symphonySaveKeepsTyping` (closing mid-save) and 2e's `symphonyEdit` (a refusal put back) unchanged and green.
- **Each fix undone, the tests fail** (a scratch copy of the app, the module's scheme, 26 cases each; ten plants, one at a time): `closeReason` keyed on `changed` -- `nothingToLose`; no `--image` in the argv, `--image` whatever the symphony, `canPlay` ignoring the image, and `select` keeping the image -- `playArgv` each; the refused text on disk not asked -- `refusedOnDiskPutBack`, `refusedOnDiskLeave`, `putBackThatFailsStaysOpen`; `requestClose` closing at once, the old Close -- those three and `unsavedClose`, `unsavedSymphonyClose`; Put it back closing before apogee answers -- `refusedOnDiskPutBack`, `putBackThatFailsStaysOpen`; the agents offering no restore -- `agentsRestore`; `onDisk` never moving -- five, `nothingToLose` and `agentsRestore` among them. The copy's clearing of the image was added after these plants, and is pinned by `playArgv`'s last expectation alone.
- **The design**: the start-screen check over all 57 starts, 30 ticks each -- no problems; the three new starts walked through the logic (the unsaved prompt's Keep editing and Discard; the refused prompt's Put it back -- saving, then closed once the save ends -- and Leave it; the image row's choose, play line, switch and back; notes-digest's Edit…, a refused save, Put it back offered, Close asked; an agent's save that stood offering Put it back and closing at once); the markup's tags balance. Boards, files and the canvas order agree, 56 boards.
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code, the layer card included): green -- the CLI's 4507 of 4507 ctest cases (no C++ changed here), and the macOS app 1096 of 1096 (the xcresult's `totalTestCount`, 1084 before and the 12 new), the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched. Close and Esc over typing, a refused symphony save closed and put back, an agent's prompt put back, and describe-answer played with an image (which needs a vision member in the suite), are the user's runs on `apogee-dev` once M18 lands.
- **The canvas** (the user's publish): read its `App.dc.html`, `BuildContract.dc.html` and `canvas.json` first, then publish `html/main.html` (as `project/App.dc.html`), `html/BuildContract.dc.html`, the new `html/ScreenLibraryRefused.dc.html` and `html/ScreenLibraryImage.dc.html`, and `json/canvas.json` (boards added), and read them back identical. The boards were not looked at in a browser here: the start-screen check and the logic walk ran instead.
- **Out of scope, as the document says**: editing a shipped starter or a config entry in the app (still `symphonies edit` at a prompt), any GUI-side check of an agent's or symphony's files, an image in the session window's `/play`, and every other place's sheets.

### 2026-11-08 — `tasks-screen-truthful` (backlog item 6g): the Tasks screen shows what the ledger holds

**Why.** Seven findings from the second sweep (2026-10-31), re-read at HEAD the same day; each a way the Tasks place showed something other than what `task status` and `task list` say, through two seams -- the detail preferring the app's own run over the read, and fields the read carries that nothing decoded or drew:
1. **A refused tool showed as raw JSON.** `Round.init` decoded each `denied` and `allowed` entry with `$0.stringValue ?? $0.serialized`, and the CLI writes each as an object `{tool,target,by}` (`view.cpp`'s `uses_json`), so a refusal drew `denied: {"by":"nobody","target":"report.txt","tool":"write_file"}` where `task status` says `write_file on report.txt -- nobody present to allow it`.
2. **A task resumed in the app lost its plan and earlier rounds** at the first `task_round`: `task_started` never seeded `rounds`, and the detail used the run's rounds whenever it had any, until the app quit.
3. **Once the app's run had ended, its stale reason, plan, checks, rounds and grants overrode a fresh read:** `run(for:)` had no running filter, and the detail read `run` rather than `live` for every part but the header. A task halted in the app and finished from a terminal read `done · 3 of 8 rounds` above the old "halted … after round 1" in the warning colour.
4. **The list silently dropped every task past the newest 50:** `task list` without `--all`, `total` unread.
5. **A run or resume the CLI refused before it started disappeared with no reason:** machine mode writes the refusal to stderr alone, and `follow()` had no failure path.
6. **A task's grants, and the calls they let through, never showed** once the live stream was gone: the detail drew grants only from `task_grant` events, though the read parses `policy.grants` and each turn's `allowed`.
7. **Resume stayed clickable while the app's own resume started up,** since a run was matched by the `task_id` only `task_started` sets; a second click started a second child that the task lock refused, and that run's line was never drawn.

Recorded from the branch's `apogee-dev` (`lib/src/cli/build/default/source/apogee-dev`, d6f4af3c), `HOME` and `APOGEE_HOME` in a sandbox, scripted mock backends, recall off -- the home written `/Users/someone` in the fixtures (`tests/presentation/tasks/Fixtures/`):
- `task run -m uses --tools --allow run_command --rounds 1 --require-file report.txt` whose round 1 calls `write_file report.txt` and `run_command ls`: `task status --output-format json` gives turn 1 `allowed: [{"by":"grant","target":"ls","tool":"run_command"}]`, `denied: [{"by":"nobody","target":"report.txt","tool":"write_file"}]`, `policy.grants: ["run_command"]` (`task-status-uses.json`), and the text `grants:        run_command`, `round 1: run_command on ls -- this task's grant`, `round 1: write_file on report.txt -- nobody present to allow it` (`task-status-uses.txt`); its stream emits the one `task_grant` after the round's `result` and before its `round_ended` (`task-run-uses.jsonl`, 34 lines).
- A task stalled after its plan and rounds 1-2 (`task-status-stalled.json`), then `task resume <id> --output-format stream-json`: `task_started` carrying 3 turns, `task_round` round 3 twice, `task_finished` carrying 4 (`task-resume.jsonl`, 15 lines), the read after it done in 3 of 8 rounds (`task-status-resumed.json`) -- the sweep's probe exactly.
- A run in stream-json halted by `task halt` during round 1 (`task-run-halted.jsonl`, ending `halted by 'apogee task halt' after round 1`), then finished from a terminal: its first `task resume` stalled after round 2 (the breaker), its second done in round 3 (`task-status-halted-done.json`, `updated_at` 02:13:18Z against the run's last view's 02:13:10Z).
- 56 more tasks for a ledger of 60: `task list --output-format json` gives 50 rows and `"total":60` (`task-list-newest-50.json`), `--all` the 60 (`task-list-all.json`).
- With `permissions.write_file: deny` in the config: `task run --rounds 8 --tools --allow write_file --allow edit_file --output-format stream-json -- x` (the sheet's own line with "allow writes" ticked) writes 0 bytes to stdout, exits 1, and stderr `apogee task: --allow write_file: the config says permissions.write_file: deny -- a task's grant is never wider than the config` (`task-run-refused.err`); `task resume` of a stalled task granted `write_file` (`task-status-stalled-granted.json`) writes 0 bytes, exits 1, and stderr `apogee task: task task-20261109-021236 cannot resume: --allow write_file: … (its grants are held to the config and its agent as they are now)` (`task-resume-refused.err`).

- [x] **The use decode** (`BusinessReads`, `Tasks.swift`): `TaskView.Use` -- `tool`, `target`, `by` -- read field by field, a field it does not know passed over, a bare-string entry kept as `Use(tool:)`, an entry of any other shape (a number, `null`) left out, since it names no tool. `Round.allowed` and `Round.denied` are `[Use]`.
- [x] **A run's target task** (`TasksViewModel.Run`): `resumes`, the id after `task resume` read once from its arguments (`resumedTask(in:)`), and `target`, `task_started`'s `task_id` once it arrives, else `resumes`. `run(for:)` (the newest run for the task, ended ones included) and `live` (one in flight) match on it, so a resume is live from the click and a refused resume is that task's run. `following(_:)` is a live run whose `task_started` is in; `inFlight(_:)` the row's running mark; `resuming(_:)` a resume starting up; `starting` the "Starting a task…" rows, new runs alone. The row menu's `interrupted(_:)` is the same lookup (`live(task.id) == nil`), its argument match gone.
- [x] **The detail's sources** (one answer per part): `ending(of:)` (the run's `task_finished` while it follows the task; else the last word's reason once it is not running, or the interrupted line), `plan(of:)`, `checks(of:)`, `rounds(of:)`, `allowed(of:)`, `denied(of:)`, `grants(of:)`. While the app's run follows the task its state wins; otherwise each comes from `lastView(of:)`, the newer of the read and the newest run's last view by `updated_at` (`newer(_:than:)`), the read on a tie or an unreadable stamp. `shown`, `stoppable` and `resumable` read the same sources. An ended run keeps only its Activity.
- [x] **The fold** (`TaskRunState`): `task_started` seeds `rounds` from its view's turns, keyed by round, never over a round the stream brought; `Grant` carries the event's `by`, and a round's grants are dropped once its `task_round` lands with an outcome, its `allowed` then carrying them; `refusal`, the stderr tail's last line for a run that ended without success, not stopped by its Stop, whose stream never named its task (`endLine`, shared with the Activity line).
- [x] **The list** (`refresh()`, `showAll()`, `truncation`, `listTotal`, `showingAll`): `total` read; past it, "The newest 50 of 60 tasks" with Show all, which re-reads `task list --all` and stays on it for the life of the place. `emptyText` counts the rows shown, so a refused start on an empty ledger still says there are no tasks.
- [x] **A refused start or resume** (`follow()`): after the run's read-back, `refusal` sets `failure` -- the place's "That didn't work" alert -- and `say`s it, the CLI's line with its `apogee task: ` prefix; a refused resume's line stays in that task's Activity. A refused new run leaves no row.
- [x] **The words for a use** (`TaskUseWords`, `TasksViewModel.TaskUse`): `task status`'s -- allowed by `grant` "this task's grant", `person` "the person at the terminal", `config` "the config", an unknown authority as written; denied by `config` "the config denies it", `nobody` "nobody present to allow it", `person` "refused at the prompt", an unknown one left out -- `tool on target -- authority`, a row `round 1: …` or `plan: …`. `deniedOnRow(_:)` is a Rounds row's `denied: …`.
- [x] **The views** (`TasksScreen.swift`): the Rounds row's `denied:` in those words; a **Grants** section from `policy.grants`, or "none -- with nobody present, a tool that asks is denied" for a task with tools; **Allowed** and **Denied** sections, one `task status` row per use, the round in flight's `task_grant` lines in Allowed until its round lands -- the live "Let through by its grants" section gone; the list's "The newest 50 of 60 tasks · Show all"; "Resuming…" (disabled) in place of Resume while the app's resume starts up, with the stops offered then.
- [x] **Previews** (over the module's `Previews/`: `TasksPreview.sweep(said:)`, `stream(_:prefix:)`, `ended(_:stderr:)`, `startRefused(_:)`, and eleven recorded documents copied byte for byte into `TasksDocuments`; `PreviewJob` now ends its stream when its script ends with an end): a denied round with its grants and the calls they let through; a run live with a call its grant let through, its round in flight; the list past 50 with Show all; a refused start with the CLI's words in the alert; a resume starting, Resuming… and the stops; a resumed task live with its plan and every earlier round; a refused resume's line on its page; and an ended halted run under a fresh done read.
- [x] **The tests**: `tests/business/reads/TaskReadsTests.swift` (5: the recorded uses, the grants, a bare string kept, unknown fields and shapes, a partial entry); `TasksViewModelTests.swift`'s new suite `TasksTruthTests` (16: the denied words on the row and in Denied, never a `{`; Grants and Allowed from the read with no run; each Allowed and Denied row a line of the recorded `task status` text; "none" for a task with tools, no line without; a live grant in Allowed while its round is in flight, once, then from the round; the unknown authorities' words; the resume's fold keeping the plan and rounds 1-3 through `task_finished` and after; a resume in the app keeping them during the run -- over the stalled read it outran -- and after; an ended halted run under a done read showing the read's reason, checks and rounds; a failed read keeping the run's word; `newer` by `updated_at`; the list past 50 and Show all staying on `--all`; a whole list saying nothing; a refused start's alert, toast and no row; a refused start on an empty ledger; no alert for a failure after `task_started` or a stop); `TaskResumeTests.swift`'s new suite `ResumeStartingTests` (3: one resume per click -- `resumable` false, `resuming` true, the scripted starter asked once through two Resumes and the row's; the stops while it starts, sent as `task halt` and `task cancel <id>`; a refused resume's alert and its line in the task's Activity). `Scripted.swift`'s `ScriptedJob.end` takes a stderr tail.
- [x] **The docs**: this file's codebase map (`reads`, `tasks`), DEVELOPER.md's `BusinessReads` and `PresentationTasks` rows, and the Business and Presentation layer cards; the three documents that linked this item's -- 6h's `knowledge-graph-review-screens-current.md`, v0.2.4's `every-place-against-a-server.md` and CLI Milestone AT's 57u entry -- now name it shipped, with its milestone.

Decided before building (2026-10-31, the document's): one item, since all seven findings are one screen showing other than the ledger through two seams -- the sweep's two `denied` findings merged as entry 1; the fixes the app's alone, the CLI already printing every fact in `task status` and `task list`'s `total`; and gated on the CLI's 57u, which keeps a halt or cancel sent while a resume starts up, shipped 2026-11-08 ([CLI Milestone AT](../cli/MILESTONES.md#milestone-at--the-second-sweeps-cli-findings)), so the stops are offered in that window.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - a use reads `tool on target -- authority` in `task status`'s words (the table above), an unknown authority shown as written when allowed and left out when denied, as the CLI does;
  - the page gains **Allowed** and **Denied** sections, one row per use with its round, as `task status` prints them; the **Grants** line reads `policy.grants`, or "none" with the CLI's "with nobody present, a tool that asks is denied" for a task with tools;
  - the live "Let through by its grants" section is replaced by **Allowed** from the rounds' `allowed`, a round's `task_grant` lines kept only until its `task_round` lands;
  - once a run ends the detail takes the newer of the read and the run's last view by `updated_at`, the run keeping only its Activity;
  - past `total`, "The newest 50 of 60 tasks · Show all", Show all re-reading with `--all` for the life of the place, the first read the CLI's default;
  - a refused start or resume raises the existing alert with the stderr tail's last line, `apogee task: ` kept, a refused resume's line also in that task's Activity, a refused new run leaving no row;
  - while the app's resume starts, "Resuming…" (disabled) in place of Resume, and -- 57u having shipped -- Stop after this round and Stop now offered in that window as `task halt`/`task cancel <id>`;
  - a run's target task is the id after `task resume`, read once at `follow()`, then `task_started`'s `task_id`, the row menu's argument match the same lookup.
- 2026-11-08 — **The Rounds row's `denied:` carries the full words, its own round not repeated** *(flagged)*: `denied: write_file on report.txt -- nobody present to allow it`, several joined by "; ". The default's "short `denied:` (the tools and targets)" and the acceptance criterion ("reads `write_file on report.txt -- nobody present to allow it` in the Rounds list") disagree; this reads "short" as the row not repeating `round N:`, so the criterion holds.
- 2026-11-08 — **A tie, or an unreadable stamp, goes to the read** *(flagged)*: the ledger's stamps are to the second, so a resume's read made just after its run ends ties with the run's last view; the ledger is the truth, and the run's view stands only when strictly newer -- after a failed read, say.
- 2026-11-08 — **A resume starting up draws the read until its `task_started`** *(flagged)*: the header, plan, checks and rounds stay the ledger's (it still says halted, stalled …) beside "Resuming…" and the folder line, and the run's state takes over only once its stream names the task.
- 2026-11-08 — **A refusal is a run that ended without success, not stopped by its Stop, whose stream never named its task** *(flagged)*: a run that fails after `task_started` (exhausted, stalled …) raises no alert -- its reason is the ledger's, on its page -- and one stopped by quit or a Stop raises none either. The alert is raised after the run's read-back, as halt's and cancel's are.
- 2026-11-08 — **An allowed use with no authority reads as the call alone** *(flagged)*: where `by` is empty the CLI would print a trailing ` -- `; the app drops it.
- 2026-11-08 — **A use entry of no shape it reads is left out** *(flagged)*: a bare string is kept as a tool, an object read by its fields; a number or `null` names no tool, so nothing is drawn for it.
- 2026-11-08 — **The empty line counts rows shown** *(flagged)*: `emptyText` was `tasks.isEmpty && runs.isEmpty`, so a refused start on an empty ledger left a blank list; it is now no listed row and no "Starting a task…" row.
- 2026-11-08 — **Where the sections sit** *(flagged)*: Grants after the ending line and before the plan, as `task status` prints `grants:` in its header; Allowed and Denied after Rounds, as it prints them after its turns; Denied rows in the warning colour; Show all a link-style button beside the footer, whose count is the rows read, not a fixed 50.
- 2026-11-08 — **Recorded, not hand-made, and more of it than the document named** *(flagged for the record)*: beside its three fixtures, the two refusals' stderr, the uses task's text (so the words are held to the CLI's own lines) and run stream, the stalled task before and after its resume, the granted stalled task, the halted run and its terminal finish, and the whole list -- thirteen files in all, every one from `apogee-dev` over the sandbox. The halted task's finish took two terminal resumes (the breaker stalled the first after round 2), so its read's history carries that stall; the guardrail's "a read saying done after round 3" holds.
- 2026-11-08 — **The design is not changed here** *(flagged)*: the item's seam names no design file, and the prototype's Tasks page (`lib/design/spec/html/main.html`) draws its uses and grants its own way -- its RECENT ACTIVITY rows and the permissions line -- with none of the new states (the Grants, Allowed and Denied sections, the list's footer, Resuming…, a refused start's alert). Drawing them is a design follow-up in M11's and M12's shape, the user's to queue.

**Verified.**
- **Targeted** (the shared scheme `Apogee`, `-only-testing` `BusinessReadsTests/TaskReadsTests` and `PresentationTasksTests`, its own derived data, on the final code): 45 of 45 passed (the result bundle's `totalTestCount`: the 21 tasks tests before and the 24 new -- 5 in `TaskReadsTests`, 16 in `TasksTruthTests`, 3 in `ResumeStartingTests`), no compiler warning; 4h's resume tests and M16's interrupted-row tests unchanged and green over the new lookup.
- **Each fix undone, the tests fail** (a scratch copy of the app, the same two bundles, 45 cases each; nine plants, one at a time): the uses decoded as serialized JSON -- 8, every uses test among them; `task_started` not seeding `rounds` -- the resume's fold and the resume in the app; an ended run's view always winning -- the halted-then-done test and 4h's `ownRunKilled`; a tie going to the run -- `newerByUpdatedAt` and `ownRunKilled`; no `--all` -- `listPast50`; no refusal raised -- the refused start, on an empty ledger, and the refused resume; a run's target without its resume id -- one per click, the stops while starting, the refused resume's Activity, and M16's `rowMenuResumes`; grants kept after their round lands -- the live grant test; Grants drawn only from a run -- four.
- **The previews' documents**: each of `TasksDocuments`' twenty statics checked equal to its fixture, byte for byte (the fixture's final newline apart, as every module's).
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code, the layer cards included): green -- the CLI's 4507 of 4507 ctest cases (no C++ changed here), and the macOS app 1120 of 1120 (the xcresult's `totalTestCount`, 1096 before and the 24 new), the layering check among them, the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched. A task's Denied, Allowed and Grants on a real page, a resume in the app keeping its rounds, a halted task finished from a terminal and reopened, the list past 50 with Show all, a refused "allow writes" start, a refused resume, and Resuming… with a stop sent during it are the user's runs on `apogee-dev` once M18 lands.
- **The design** (the user's call to queue): the prototype's Tasks page does not draw the Grants, Allowed and Denied sections, the list's "The newest 50 of 60 tasks · Show all", Resuming… or a refused start's alert -- a design follow-up in M11's and M12's shape, touching `lib/design/spec/html/main.html` and the contract board.
- **Out of scope, as the document says**: any CLI change (the reads and the stream carry every fact); neutralising the model's text in a task's narration (the CLI's 57p); polling the ledger for tasks started elsewhere (reads stay on coming into view); removing ended runs from `runs` (an ended run no longer overrides the read). The questions a task answered (`task status`'s `answered:`) are not drawn: the item named only the grants, the allowed and the denied.

### 2026-11-08 — `knowledge-graph-review-screens-current` (backlog item 6h): Knowledge, Graph and Review show what they were asked about

**Why.** Five findings from the second sweep (2026-10-31), re-read at HEAD the same day; each a place that pairs a selection -- a node, a collection, a branch, a skill -- with what was read for it, and lets the two come apart:
1. **A node gone after Rebuild took the whole Graph canvas.** `refresh()` -- after every supervised job, every change and every appearance -- re-explained the kept `selected`, and a failed explain set the screen-wide `failure`, which `emptyText` returns first and `GraphScreen` draws as an `EmptyState`. So a Rebuild that removed the explained node hid the search it had just re-run behind `apogee graph: no node named … -- near matches: …`, and every later refresh brought it back: nothing but a click cleared `selected`.
2. **One collection's search results showed under another after an ingest.** The ingest's completion set `selected = name` and refreshed, touching neither `results` nor `info`, so an ingest into B left A's scored lines under B's page -- and, until B's `embed info` landed, A's heading over B's selection.
3. **The Records' answers stayed filtered by a branch the picker no longer showed.** `search()` fixed the branch into the stored query; nothing observed the picker.
4. **A slow `review skills show` reply landed on another skill.** `show(skill:)` set `shownSkill` (or `failure`) with no check that the selection still stood, so security's late reply drew under the highlighted ai-ml. The bug class 4h fixed for plays and the collections search; Review's skills were a gap, not a regression.
5. **Every vectorised collection read "none -- a text index only".** `CollectionInfo` read `embed info`'s `vectors` with `.intValue`, and the CLI has always sent an object or `null`; the only fixture was the `null` one. A regression of 2c's Vectors line.

Recorded from the branch's `apogee-dev` (`lib/src/cli/build/default/source/apogee-dev`, 3c4a36c0, `make -C lib/src/cli build MODE=dev`), `HOME` and `APOGEE_HOME` in a sandbox, the home written `/Users/someone` in the fixtures (`tests/business/reads/Fixtures/`):
- a mock embedder (`config add-backend embedder --type mock --embedding-model mock-embed`, the default embedding role), three notes ingested `--retriever vector`: `embed info notes --output-format json` gives `"vectors":{"chunks":3,"dimension":8,"model":"mock-embed","widths":1}` and the text `vectors:     3 of 3 chunk(s), 8-d [mock-embed]` (`collection-info-vectors.json`);
- the same three into `mixed`, then a fourth under a second mock embedder (`mock-embed-b`): `"vectors":{"chunks":4,"dimension":8,"mixed":["mock-embed","mock-embed-b"],"widths":1}`, no `model`, and the text `[mixed: 'mock-embed' and 'mock-embed-b' -- re-ingest every source with one model]` (`collection-info-vectors-mixed.json`), with `embed list` naming both (`collections-list-vectors.json`);
- a three-file Python tree built as the code graph `demo`, its `helper` renamed and `graph update demo` run: `graph explain --graph demo -- ingest.runner.helper` exits 1, its stderr `apogee graph: no node named 'ingest.runner.helper' in graph 'demo' -- near matches: function:ingest.runner.helper_renamed (ingest/runner.py:9), …` (`graph-explain-gone.err`) -- the sweep's probe exactly;
- `review skills show ai-ml --output-format json` (`review-skill-show-ai-ml.json`); the recorded `review-skill-show.json` for security is byte for byte today's.

- [x] **Graph** (`GraphViewModel`): `explain(_:)` returns why there is no card, in the CLI's words, and never sets `failure`. `select(_:)` -- a click, a walk, a community member -- puts a refusal in the existing `problem` alert ("That didn't work"), the canvas kept and the click's highlight with it while the alert is up. The alert takes the refused node's selection with it when it goes (`refused`, the node the refusal names): its OK (`dismissProblem()`) is that refusal's Clear, dropping `selected` and `explain`, the search kept, so no node is left highlighted with no card and no Close; another act's refusal taking the alert drops it the same way; `clearSelection()` closes the refusal with the selection, and an export's or a delete's alert is neither closed by Clear nor, by its OK, a Clear. `refresh()` is `reread()` and then the line said: `reread()` re-runs the search and re-explains the selection -- passing over a node whose refusal the alert still says -- and a re-explain that fails drops `selected` and `explain` and hands back the line. After a job (`run`) or a command (`change`: export, the report, delete) the caller says its own line first and the dropped node's last, so the toast that stays says why the card went.
- [x] **Collections** (`CollectionsViewModel`): the ingest's completion, landing on another collection than the one shown, clears `info` and `results` in the same turn it sets `selected`, before `refresh()`, as `select(_:)` does, so no moment holds A's page or lines with B selected; an ingest into the collection shown keeps its results. `vectors(_:)` says the object in `embed info`'s text-mode words: `3 of 3 chunks, 8-d [mock-embed]`; `[model not recorded -- re-ingest to bind]` with none bound; `[mixed: 'a' and 'b' -- re-ingest every source with one model]` where the vectors come from several models (`spoken(_:)`, the CLI's `spoken_models`); ` -- MIXED: <w> widths` where `widths` > 1; `null` still "none -- a text index only".
- [x] **The read** (`BusinessReads`, `Knowledge.swift`): `CollectionInfo.Vectors` -- `chunks`, `dimension`, `widths`, `model?`, and `mixed` (each model, `nil` for the CLI's `null`) -- read from the object, `null`, absent or any other shape nil, a key a later CLI adds passed over (ADR 0006). No number fallback: no binary ever sent one.
- [x] **Records** (`RecordsViewModel`): `asked` (`Asked`: the question and the branch it was asked under) is the question standing, answered or being asked; `branchChanged()`, from the Branch picker's `.onChange` in `RecordsView`, asks it again under the new branch (`--status <branch>`, or `""` for every branch), the old matches cleared first, and with nothing standing does nothing, the list filtering as before. Every ask counts (`asks`), and a reply -- or its failure -- lands only while it is the latest ask and its branch is still the one picked, so one held past a second change, or past Clear, is dropped. Clear shows while a question stands.
- [x] **Review** (`ReviewViewModel.show(skill:)`): another skill's detail is cleared at the click, and the reply, or its failure, lands only while `selectedSkill` is still that skill.
- [x] **Previews** (ADR 0004, over the modules' `Previews/`, each recorded document copied byte for byte): "A vectorised collection: its vectors, their width and model" and "A collection whose vectors come from two models" (`CollectionPage` over `KnowledgeDocuments.collectionInfoVectors` and `…Mixed`); "A node's explain refused, in the CLI's words: the canvas kept" (`GraphScreen`, over `GraphDocuments.explainGone`, the graph's `PreviewRunner` now taking `readRefusals`).
- [x] **The tests**: `tests/business/reads/KnowledgeTests.swift` (2: the recorded objects read whole, the mixed one's models; `null`, absent, a later key and an unrecorded mixed model); `GraphViewModelTests.swift`'s new suite `GraphGoneNodeTests` (7: a Rebuild that removes the explained node -- `emptyText` nil, the re-run search, `selected` and `explain` nil, the rebuild's line then the CLI's said once, no later refresh or appearance explaining it again; an appearance after the node went; a click's refusal the `problem` alert, never `failure`, Clear closing it; the refusal's OK dropping the selection and its card, the search kept, no later appearance or refresh explaining it and nothing toasted; a Rebuild ending while the refusal's alert is up asking the node nothing and toasting only its own line, the OK then dropping the selection; an export's refusal taking the alert dropping the refused node's selection; an export's refusal outliving Clear, its OK leaving the card); `KnowledgeCorrectnessTests.swift`'s new suite `KnowledgeCurrentTests` (5: a Branch change re-asking the question asked, not the field's text, under every branch then `rejected`; the old matches gone at the change and a reply held past a second change dropped; no question, no ask, and Clear dropping a reply still coming; an ingest into another collection -- at the held `embed info`, `info` and `results` nil with `selected` already B -- then B's page and vectors; an ingest into the shown collection keeping its lines); `KnowledgeViewModelTests.swift` (1: the Vectors line from the recorded objects, the handmade unbound-and-two-widths case, `spoken`, the text-only one); `ReviewCorrectnessTests.swift` (2: a held security reply dropped under ai-ml -- the detail nil from each click to its reply -- and a held failure dropped, then said when asked while chosen). Review's `Scripted.swift` gains Knowledge's `Gate` and `holding(_:)`.
- [x] **The docs**: this file's codebase map (`reads`, `review`, `knowledge`, `graph`), DEVELOPER.md's `BusinessReads`, `PresentationGraph`, `PresentationKnowledge` and `PresentationReview` rows, and the Business and Presentation layer cards.

Decided before building (2026-10-31, the document's): one item, since all five are a place showing something other than what its selection was asked about, in the Knowledge, Graph and Review view-models and one Business read; and GUI-only, every CLI verb involved already saying the right thing.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - an explain's failure never sets the canvas's `failure`; a re-explain of a node the graph no longer has drops the selection and the card, keeps the re-run search, and says the CLI's line once as a toast; a click's refusal is the existing `problem` alert, the canvas kept; `clearSelection()` clears either;
  - an ingest into another collection than the one shown clears `info` and `results` before `refresh()`, as `select(_:)` does; one into the same collection keeps its results;
  - a Branch change with a question standing asks again under the new branch, the old matches cleared first; with none, the list filters as before; a reply lands only while its branch and question stand;
  - a new skill click clears `shownSkill` at once; a reply, or its failure, lands only while `selectedSkill` is its skill;
  - the Vectors line in the CLI's text-mode words, `null` or absent still "none -- a text index only", no number fallback;
  - `collection-info-vectors.json` recorded from `apogee-dev embed info` over a sandbox, `--retriever vector` on the mock embedder, its path scrubbed as `collection-info.json`'s is.
- 2026-11-08 — **Any failed re-explain drops the selection** *(flagged)*: the CLI's words are never matched; a timed-out or locked read during a refresh drops it the same way, so no refresh raises the same line twice, and a click explains it again.
- 2026-11-08 — **The dropped node's line is said last** *(flagged)*: after a Rebuild's (or an export's, a report's, a dedupe's) own line, since the shell's toast keeps the newest, so the one that stays says why the card went; on an appearance it is the only line.
- 2026-11-08 — **A clicked node whose explain was refused stays highlighted only while its alert is up** *(flagged)*: the canvas is kept with the highlight, as the default says, so the alert is seen over the node it is about. The alert's OK is that refusal's Clear: it drops the selection and the card the default's `clearSelection()` would, because no Close is drawn without a card -- as first built, the OK left the node highlighted with no way out but another click, and the next refresh asked it again and toasted the same line a second time (the review found it; fixed here). While the alert is up, a refresh -- a Rebuild or an export ending -- does not ask the refused node again, the alert already saying why; another act's refusal taking the alert's place drops the selection with the refusal it replaced. `clearSelection()` clears an explain's refusal only, never an export's or a delete's, and those alerts' OK leaves the selection and its card.
- 2026-11-08 — **The Vectors line says the CLI's 57s `mixed` too** *(flagged)*: the default named `[model]`, `[model not recorded …]` and `MIXED: <w> widths`; the CLI's text gained `[mixed: 'a' and 'b' -- re-ingest every source with one model]` in 57s (shipped earlier in this run), its document `vectors.mixed`, so the app says it as the CLI does. "chunks" is plural by the collection's count ("1 of 1 chunk").
- 2026-11-08 — **The question asked again is the one asked** *(flagged)*: not the search field's text typed since and not submitted; Clear shows while a question stands, answered or being asked, and clears it.
- 2026-11-08 — **A clicked skill re-read keeps its own detail** *(flagged)*: only another skill's detail is cleared at the click, so clicking the skill shown re-reads it without a blank panel.
- 2026-11-08 — **More recorded than the document named** *(flagged for the record)*: beside `collection-info-vectors.json`, the mixed collection's `embed info` and the sandbox's `embed list` (so an ingest test moves between two recorded collections), `graph explain`'s refusal after a real rename and update, and ai-ml's skill -- five files, every one from `apogee-dev` over the sandbox. The single-branch query replies are the recorded every-branch answer narrowed in the test to one branch's records, said so there.
- 2026-11-08 — **The design is not changed here** *(flagged)*: the item's seam names no design file; the prototype's Collections page draws its Vectors fact in its own words and none of the new states (a refused explain's alert over the canvas, a mixed collection's line). Drawing them is a design follow-up in M11's and M12's shape, the user's to queue.

**Verified.**
- **Targeted** (the shared scheme `Apogee`, `-only-testing` `BusinessReadsTests`, `PresentationGraphTests`, `PresentationKnowledgeTests`, `PresentationReviewTests`): 175 of 175 passed (the result bundle's `totalTestCount`), the 14 new among them, no compiler warning (its one build warning Xcode's coverage merge, which a partial run writes no data for); the skill test was strengthened after, and runs in the gate below. After the review's fix (a refused explain's OK dropping its selection), 178 of 178, the 17 new among them, no `warning:` line in the log.
- **Each fix undone, the tests fail** (a scratch copy of the app, the same four bundles, 175 cases each; eight plants in two runs, each run's plants touching different tests, and one re-run): an explain's failure setting `failure` again -- the three `GraphGoneNodeTests` but the export one; a refresh keeping a selection it could not explain -- the Rebuild and appearance tests; `clearSelection()` leaving the explain's refusal -- the click test; the ingest not clearing -- `ingestIntoAnotherDropsResults`; `branchChanged()` asking nothing -- `branchChangeReasks` and `heldReplyDropped`; `vectors` read as nil -- `vectorisedCollection`, `vectorsLine` and the ingest test's Vectors line; Review's selection re-check gone -- both skill tests; the detail not cleared at a click -- both skill tests, once `slowSkillReplyDropped` was strengthened to start from a shown skill (it had caught it only through the failure test). The review's fix the same way: its three tests written first, the code before it failed two (`refusalsOKClearsTheSelection`, `rebuildUnderTheRefusalAsksNothing`); then, in scratch copies over the `PresentationGraph` scheme (26 cases each), a refresh asking the refused node again under its alert failed `rebuildUnderTheRefusalAsksNothing` alone, and an export's refusal replacing the explain's without its selection failed `anExportRefusalReplacesTheExplainRefusal` alone.
- **The previews' documents**: the three new statics equal their fixtures, byte for byte (the final newline apart).
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, the layer cards included): green as first built -- the CLI's 4507 of 4507 ctest cases (no C++ changed here), and the macOS app 1134 of 1134 (the xcresult's `totalTestCount`, 1120 before and the 14 new), the layering check among them, the Release `Apogee.app` built, signed ad hoc and verified; no compiler warning in the log. On the final code, after the review's fix: the CLI's 4507 of 4507 again, and the app 1137 cases with three failures, each in a module this item does not touch, under the CLI suite's load just before (`ShellPathTests/neverAnswers` and `JobGroupTests/stopEndsTheJob`, a child's pid file not yet written; 6g's `TasksTruthTests/endedRunNeverOverridesAFreshRead`, whose check of the first two rounds runs as soon as the selection lands, before the stream's later lines are folded). Their three bundles alone passed 120 of 120 three runs running, and the app's gate re-run alone (`lib/scripts/cicd.sh --app darwin --test`) was green: 1137 of 1137 (1120 before and the 17 new), the layering check among them, the Release app built, signed ad hoc and verified, no `warning:` line.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched. A Rebuild that removes the explained node, an ingest into another collection after a search, a Branch change under a standing question, two quick skill clicks, and a vectorised collection's page are the user's runs on `apogee-dev` once M18 lands.
- **The design** (the user's call to queue): the prototype does not draw a refused explain's alert over the canvas or a mixed collection's Vectors line -- a design follow-up touching `lib/design/spec/html/main.html` and the contract board.
- **Out of scope, as the document says**: the CLI's own messages and reads (they already say the right thing); re-running a collection's search automatically after an ingest into it; a graph's near matches as clickable nodes.
- **A 6g test that races under load, not fixed here** (outside this item's files): `TasksTruthTests/endedRunNeverOverridesAFreshRead` (`tests/presentation/tasks/TasksViewModelTests.swift:337-338`) waits for the selection and then expects rounds 0 and 1 at once, so a loaded machine can fold only round 0 by then; waiting for both rounds would settle it -- the user's to queue.

### 2026-11-08 — `training-screens-follow-the-cli` (backlog item 6i): the Training screens follow the CLI's resume and status truth

**Why.** Five findings from the second sweep (2026-10-31), re-read at `b26550bb` the same day; each a place where the Training place offered a button or drew a state the CLI does not back. The CLI's parts are 57g and 57h ([CLI Milestone AT](../cli/MILESTONES.md#milestone-at--the-second-sweeps-cli-findings), shipped 2026-11-01), whose fields this item reads:
1. **Resume was offered on a cycle pass's aborted pipeline**, and that resume retrains on the spec's own dataset, not the pass's `cycle/work/merged.jsonl`, outside the cycle's dual gate: `PipelineRun.resumes` took any `aborted` or `failed` run.
2. **The Runs list never held a run from `running`**: `TrainingStatus` decoded `running` as run objects, and the CLI writes ids (`"running": [ids]`, `training_reads.h`), so each was dropped. A run still training that is older than `recent_runs`' newest five could not be listed or opened. This answers 4j's "Not done" line above, which called it harmless while the running run is among the newest five.
3. **A dead pass's `cycle.lock` held Run one pass back for good**, with the State fact `a pass is running` and nothing saying how to recover.
4. **Resume always omitted `--pipeline`**, so it failed for a named pipeline whose `name:` is not its key and for every spec-file run. The confirm named the first stage that has not passed, while the CLI resumes after the last stage that passed (the sweep's pE: `from stage 1, a`, where it trains only stage 3).
5. **An unreadable cycle history was drawn as no history**: the empty state, with Run enabled, and a halted history shown as not halted.

Recorded from the build tree's binary (`lib/src/cli/build/macos-arm64/source/apogee`, `0.2.0 (3c4a36c0, 2026-11-09)`, with 57g and 57h), copied to the scratchpad and run with `HOME` and `APOGEE_HOME` pointed at a scratch directory, on the mock trainer over a stored `tiny` set, the home written `/Users/someone` in the fixtures (`tests/business/reads/Fixtures/`). Nothing was installed, nothing trained a real model, and no `train setup` or `bootstrap` ran:
- **`nightly`** (`name: Nightly SFT`), aborted at stage 2: `spec_ref` `nightly`, `resume` `{stage 2, b, pipeline nightly}` (`train-pipeline-status-named.json`). The same run with a live process's id written into its `pipeline.lock`: `holder` `{"pid": 67959}`, `resume` still set, and the refusal `pipeline … is running now (process 67959) -- it cannot be resumed while it runs` (`…-named-held.json`, `train-pipeline-resume-held.err`).
- **A spec-file run** (`two.yaml`), aborted at stage 2: `resume.pipeline` is the file's absolute path (`…-spec-file.json`). With the file moved away, `resume.pipeline` is `null`, and the bare resume is refused `-- pass --pipeline <spec> to resume <id>` (`…-spec-file-gone.json`, `train-pipeline-resume-no-spec.err`).
- **`three --continue-on-fail`** (the sweep's pE): `resume` `{stage 3, c, pipeline three, note "stage 1, a, failed its gate and stays as it is"}` (`…-kept-failed.json`).
- **A failing `train cycle run`**: the pass's pipeline `cycle-20261109-041521`, aborted, its stage trained on `cycle/work/merged.jsonl`, `resume` `null`, and `pipeline resume` refused `is a cycle pass, and its candidate was discarded` (`…-cycle-pass.json`, `train-pipeline-resume-cycle-pass.err`). Also the sandbox's run list and its named pipelines (`…-resumes-list.json`, `train-pipeline-list-sweep.json`).
- **The cycle's lock**, written by hand after a `cycle resume`:
  - with an exited process's id: `stale_lock` the path, `active` and `cycle_active` `false`, and `cycle run` refused `another cycle is already running (lock: …). If none is, remove the file and run again` (`train-cycle-status-stale-lock.json`, `train-status-cycle-stale-lock.json`, `train-cycle-run-stale-lock.err`);
  - the same with no history yet: `cycle` null, `stale_lock` set (`train-status-stale-lock-no-history.json`);
  - with a live `sleep`'s id: `active` `true`, `stale_lock` `null` (`…-live-lock.json`).
- **`history.json`'s `runs` written as a string**: `cycle` null, `cycle_error` `…/history.json: cycle history: runs must be an array` (`train-status-cycle-unreadable.json`); `cycle status`, `run`, `halt` and `resume` each exit 1 on it (`train-cycle-status-unreadable.err`).
- **The oldest of eight runs' manifest edited to `running`**: `running` names it, and `recent_runs` holds the five newest without it (`train-status-running-older.json`).
- **A fresh scratch home**: every new field `null` (`train-status-fresh.json`).

- [x] **The reads** (`business/reads/Training.swift`):
  - `TrainingStatus.runningIDs`: each `running` entry as a string, or an object's `id`.
  - `TrainingStatus.staleLock`, `statesLockLiveness` (whether the document carries `stale_lock`, null or not) and `cycleError`.
  - `CycleHistory.staleLock` and `statesLockLiveness`.
  - `PipelineRun.resume` (`Resume`: `stage`, `name`, `pipeline`, `note`), `hasResumeField`, `specRef` and `holder`, read from the document around the manifest. The manifest alone carries none of them.
  - `PipelineRun.isCyclePass` (the CLI's `kCycleIdPrefix`, `cycle-`).
  - `TrainingRun(runningID:)` and `listedByID`.
  - `isResumable` and `resumesAt` stay, as the older binary's fallback.
- [x] **Resume** (`TrainingViewModel`):
  - **`resumePoint`** is the document's `resume` on a binary that writes it. On an older one it is today's status rule. It is never set for a cycle pass, on any binary.
  - **`resumeHold`** holds Resume in the CLI's words:
    - while 57g's `holder` is set: `This pipeline is running now (process N); a resume is refused while it runs.`;
    - where nothing finds the spec -- `resume.pipeline` null, or on an older binary a `spec_name` that is none of `pipelineSpecs` -- with `Resume needs its spec: run 'apogee train pipeline resume <id> --pipeline <spec>' in the console.`
  - **`canResume`** is both of those plus today's checks. **`requestResume`** asks the confirm only when the resume would run.
  - **`Pending.resumePipeline(id, pipeline:)`** adds `--pipeline <resume.pipeline>` whenever the document names one. The confirm's title and Resume's line name `resume.stage` and its name, and the line and the confirm carry `note` as the CLI words it.
  - **`pageLine`** replaces "gate it and promote it from Runs" on a cycle pass's page with 57h's words, its door the tab: `A cycle pass: its candidate was discarded, and no other verb resumes it -- Run one pass on the Cycle tab runs the next pass.` That line is for an aborted or failed pass, or a `running` one that no live process holds on a 57g/57h binary, as the CLI's `print_cycle_pass_line` says it. A complete pass has its own line. A pass running now has its own line too (`cyclePassRunningWords`): its manifest `running` with 57g's `holder` set, or on an older binary (no `resume`), which cannot tell a live pass from a dead one. It reads `A cycle pass, running now (process N): its candidate is the cycle's, judged by its dual gate when the pass ends -- never from Runs.` and never says discarded, because the CLI's status says the pipeline is running and offers nothing while a live process holds it. A **Show the cycle** button switches to the Cycle tab.
- [x] **The Runs list**: each running id is taken from `recent_runs` when it is there. Otherwise it is a row of its id, status `running`, whose line and page say `still training -- train status names it by its id alone, …`. Running runs come first, each once. `summary(_:)` is the row's line.
- [x] **The cycle**:
  - **`staleLock`** (the cycle's read, else `train status`'s) holds Run one pass. The hold text leads with `Stopped -- cycle.lock is left by a process that is not running; remove <path> to run again. Until then every pass refuses …`, and the path is drawn selectable with **Show in Finder**. The app never removes the file.
  - **`cycleStateWords`** (the State fact, moved from the view): `a pass is running`, `halted`, `stopped, its lock left behind` or `idle`, in 4j's order, a pass holding the cycle first. That is not the CLI's order: `train cycle status` and `train status` check halted first, so a halt kept during a live pass (M30) reads `HALTED -- <reason>` there and `a pass is running` here. The halt and its reason are said beside it in the hold text.
  - **On an older binary** (no `stale_lock` in its documents), a cycle another process holds adds the CLI's remedy: `If no pass is running, one that died left its lock: remove training/cycle/cycle.lock under your Apogee home.`
  - **`cycleError`** holds Run, Halt and Resume. `cycleErrorText` (`The cycle history could not be read: <cycle_error>`, then why the controls are held) is drawn where the history goes, in the error colour. `noHistoryText` is nil beside it. `train cycle status`, which exits 1 on it, is not asked.
- [x] **Previews** (ADR 0004), twelve new, each recorded document copied byte for byte into `PreviewDocuments.swift`. Pipelines:
  - a cycle pass's pipeline;
  - Nightly SFT's Resume naming its spec, asking first;
  - pE's Resume from stage 3, asking first;
  - a spec-file run whose file has gone;
  - a run a live process holds;
  - an older binary's run whose spec is not named.

  The cycle:
  - a dead pass's lock;
  - a dead first pass's lock with no history;
  - an unreadable history;
  - a live pass's lock as 57g says it.

  Runs:
  - a run older than the newest five, listed and open;
  - a run known by its id alone.
- [x] **The tests**, 20 new:
  - **`TrainingTests`** (1): `running`'s ids, an object by its `id`, and the id-only run.
  - **`PipelineCycleReadsTests`** (2): every new document field, an older document's absence of them, and the refusals' recorded words.
  - **The new suite `TrainingFollowsCLITests`** (17, in its own file), by entry:
    - **Entry 1:** a cycle pass never resumed, with its `resume` and without (an older binary's shape, derived in the test by stripping the 57g/57h fields), its page line, and a complete pass's; a pass running now (`cyclePassRunning`, the recorded pass derived in the test as it stands mid-pass: manifest `running`, its stage `training` and not gated) whose line says it runs and never discarded, with a live holder, a holder whose lock names no process, and an older binary's document, while a 57g/57h `running` pass with no holder keeps 57h's line; a `pipe-` twin at the same stage still resumed.
    - **Entry 2:** `train-status-pipeline-running.json` listed once and first; the older run listed first and opened with no extra read.
    - **Entry 3:** a stale lock -- Run held, path and remedy, the State stopped, Halt still offered; the same with no history; a live lock keeping today's words; an older binary's held cycle with the remedy; this place's own pass without it.
    - **Entry 4:** Nightly SFT started as `train pipeline resume <id> --pipeline nightly --output-format stream-json`; pE's confirm `from stage 3, c?` and `Stage 1, a, failed its gate and stays as it is. …`; a spec-file run passing its path, and held once its file has gone; a live holder; an older binary's unnamed spec held and a spec-keyed run resumed bare, as `PipelineCycleTests` pins.
    - **Entry 5:** `cycle_error` -- the read never asked, the line, nothing offered -- and a fresh home's empty state and controls.
  - **Four existing assertions** (`PipelineCycleTests/heldElsewhere`, three in `PipelinesHaltPullTests`) now expect the remedy beside a held cycle. Their documents were recorded before 57g.
- [x] **The docs**: this file's codebase map (`reads`, `training`), DEVELOPER.md's `BusinessReads` and `PresentationTraining` rows, the Business and Presentation layer cards, and the CLI's 57h record's "app's part" line. `ParityTable` is unchanged, since no command was added or removed.

Decided before building (2026-10-31 and 2026-11-01, the document's): one item, since all five are the Training place acting on a read of `train status`, `train pipeline status` or `train cycle status` without the CLI's answer; the CLI-side fixes are 57g's and 57h's, which this reads as they shipped; entry 2 is the app's alone, the CLI's ids being right (ADR 0006).

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - Resume is never offered on a cycle pass's pipeline, on any binary, by the `cycle-` prefix; its page says, in 57h's words, that the candidate is the cycle's and that Run one pass runs the next.
  - On a binary whose document carries `resume`, Resume is offered only when it is non-null; the line and the confirm say `Resume from stage <stage>, <name>`; `--pipeline <resume.pipeline>` is added whenever it is set (57h's record: set whenever the lookup finds the spec, passing it the same as the bare form); a kept failed stage is said in the CLI's words. On an older binary, today's status rule, minus cycle passes, with Resume held and the console line where the run's `spec_name` is none of the named pipelines.
  - A running id missing from `recent_runs` is a row of its id, status `running`, with no other facts and no other read; an object entry decodes by its `id`.
  - With `stale_lock`, the CLI's line, the path selectable with a Finder button, the State `stopped, its lock left behind`, Run held with the line as its reason; on an older binary, the CLI's remedy beside a cycle another process holds.
  - With `cycle_error`, `The cycle history could not be read: <cycle_error>` where the history is drawn, never the no-history text, Run, Halt and Resume held; on an older binary, `cycle: null` stays the empty state.
  - A pass's recorded `gate_reason` is drawn as the history keeps it: passes recorded before 57h still carry the old resume advice, made harmless by entry 1.
- 2026-11-08 — **Resume is held, with the console line, where a 57h binary's `resume.pipeline` is null** *(flagged)*: the default named the line for an older binary; on a new one a null `pipeline` means nothing finds the spec and the bare resume is refused naming `--pipeline` (`train-pipeline-resume-no-spec.err`), so the button would not run.
- 2026-11-08 — **Resume is held while 57g's `holder` is set** *(flagged)*: the 2026-11-01 decision said `canResume` can read it, and the CLI refuses then. The line is the CLI's status text's (`This pipeline is running now (process N); a resume is refused while it runs`).
- 2026-11-08 — **A crashed `running` pipeline is offered Resume on a binary that writes `resume`** *(flagged)*: with no `holder`, 57g takes a dead holder's lock over and `resume` is set, so the document's word stands over 4j's "only `aborted` or `failed`". An older binary keeps 4j's rule.
- 2026-11-08 — **The stale lock's line names the path, not the process** *(flagged)*: `stale_lock` is the path alone (57g's record), so the CLI's `left by process <pid>` reads `left by a process that is not running`.
- 2026-11-08 — **"Show in Finder", not "Reveal in Finder"** *(flagged)*: the same act, in the word the app's five other Finder buttons use.
- 2026-11-08 — **Halt and the cycle's Resume stay offered beside a stale lock** *(flagged)*: neither refuses on it (`cycle halt` writes under the history's own lock and names the stale one); only Run one pass is held. With a stale lock and no history the empty state stays, as the CLI's own text says `no cycle runs yet` and then the lock.
- 2026-11-08 — **`cycleHalted` stays a `Bool`** *(flagged)*: with `cycle_error` it reads false, but every control is held by the error and no State fact is drawn without a history, so nothing reads it as not halted. The CLI's 57h record asked that it not default to false; holding every control is how that is kept here.
- 2026-11-08 — **The remedy beside an older binary's held cycle covers today's recordings** *(flagged)*: `train-cycle-status-held.json` and `train-status-cycle-active.json` were recorded before 57g and carry no `stale_lock`, so they are an older binary's documents and now say the remedy (four existing assertions changed). The guardrail's "a live pass's lock keeps today's words" is pinned over 57g's own recording, `train-*-live-lock.json` (`stale_lock` null).
- 2026-11-08 — **A complete cycle pass has its own page line** *(flagged)*: 57h's line is for a pass that did not complete. A complete one reads `its candidate is the cycle's, judged by its dual gate -- promoted on a pass, discarded on a fail, never from Runs`. A **Show the cycle** button sits under either line.
- 2026-11-08 — **A cycle pass running now is never said discarded** *(flagged, the review's)*: 57h's line is the CLI's for a pass that is not complete and that no live process holds; while one holds it, `train pipeline status` prints `This pipeline is running now (process N); a resume is refused while it runs` and stops there. So a `running` pass with 57g's `holder` reads `A cycle pass, running now (process N): its candidate is the cycle's, judged by its dual gate when the pass ends -- never from Runs.`, with `its lock names no process it can read` for a holder of pid 0. The same holds for a pass this place started and opens from Pipelines, whose document carries the holder. On an older binary (no `resume`), whose `running` may be a live pass or a dead one, the line says `running as its manifest says` in place of the process, the conservative reading: it claims no discard the CLI did not state. A 57g/57h `running` pass with no holder died while it ran and keeps 57h's discarded line. No preview draws the running state (the review called it optional); the derived document is the test's.
- 2026-11-08 — **The State fact keeps 4j's order, not the CLI's** *(flagged, the review's)*: a pass holding the cycle is said first, where the CLI says halted first. Only the doc comment and this record were corrected. Beside a halt kept during a live pass the hold text says `Halted: <reason>. The pass running now finishes, and keeps the halt …`, so the halt is still said.
- 2026-11-08 — **The id-only run says why it has no facts** *(flagged)*, in its row and on its page. Its Gate it and Promote… stay as for any running run (out of scope).
- 2026-11-08 — **The kept-failed note leads the confirm's consequence** as a sentence (`Stage 1, a, failed its gate and stays as it is.`), before what the resume does.
- 2026-11-08 — **The recordings came from the macos-arm64 build tree's binary, not a `MODE=dev` build** *(flagged for the record)*: same source (3c4a36c0), release channel, over a scratch `HOME` and `APOGEE_HOME`, copied to the scratchpad so the gate's rebuild could not race it. The states no mock run reaches were set by hand, each then read by the binary. Those states: a lock written with a dead or live process's id; a history removed (the no-history recording, `train-status-stale-lock-no-history.json`, came from the home that had run passes, so it still carries recent runs and the cycle pass as `latest_pipeline` while `cycle` is null); a history made unreadable; a run's manifest set to `running`; a spec file moved away. The older binary's shapes are derived in the tests, never recorded.
- 2026-11-08 — **The new view-model tests live in their own file**, `tests/presentation/training/TrainingFollowsCLITests.swift`, beside 4j's and M14's suites, rather than appended to `PipelineCycleTests.swift`.
- 2026-11-08 — **The design is not changed here** *(flagged)*: the item's seam names no design file, and the prototype draws none of the new states (a held Resume's line, a cycle pass's page line, a stale lock, an unreadable history, an id-only run). Drawing them is a design follow-up in M11's shape, the user's to queue.

**Verified.**
- **Targeted** (the shared scheme `Apogee`, `-only-testing` `BusinessReadsTests` and `PresentationTrainingTests`): 182 of 182 passed at the build (the result bundle's `totalTestCount`), the 19 new among them, with no `warning:` line in the log. The new previews compiled in that Debug build. After the review's fixes: 183 of 183, `cyclePassRunning` the 20th new, again with no `warning:` line.
- **Each fix undone, the tests fail**: four mutants were planted at once in a copy-backed `TrainingViewModel.swift`, then the file was restored from its copy and the diff checked. Running `TrainingFollowsCLITests` alone, each was caught:
  - Run one pass not held by a stale lock: `staleLock`, `staleLockNoHistory`;
  - a cycle pass let through `resumePoint`: `cyclePassNotResumed`;
  - `running`'s ids ignored: `runningOlderListed`;
  - `--pipeline` dropped from the arguments: `namedResume`, `keptFailedResume`, `specFileRun`.
  - After the review, a fifth: `pageLine`'s running line removed (the earlier rule, every pass short of complete said discarded), caught by `cyclePassRunning` alone. The file was restored from its copy and compared byte for byte.
- **The previews' documents**: all 55 statics in `PreviewDocuments.swift` with a recorded fixture, the 14 new among them, equal their fixtures byte for byte (the final newline apart).
- **The full gate after the review's fixes** (`lib/scripts/cicd.sh --test`, every app, the layer cards included, nothing else running), green:
  - **The CLI**: 4507 of 4507 ctest cases passed (no C++ changed here).
  - **The macOS app**: 1157 of 1157 (the xcresult's `totalTestCount`: 1137 before and the 20 new), the layering check among them, the Release `Apogee.app` built, signed ad hoc and verified.
  - **No `warning:` line** in the log.
- **The full gate at the build**, before the review (`lib/scripts/cicd.sh --test`, every app, nothing else running):
  - **The CLI**: 4507 of 4507 ctest cases passed.
  - **The macOS app**: 1156 cases (the xcresult's `totalTestCount`: 1137 before and the 19 new), 1155 passed, with one failure in a module this item does not touch: 6g's `TasksTruthTests/endedRunNeverOverridesAFreshRead` (`model.rounds(of:)` read `[0]` where `[0, 1]` was expected). That is the race under the CLI suite's load that 6h's record names.
  - **The app's gate re-run alone** (`lib/scripts/cicd.sh --app darwin --test`) was green: 1156 of 1156, the layering check among them, the Release `Apogee.app` built, signed ad hoc and verified.
  - **No `warning:` line** in either log.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched. The user's runs on `apogee-dev` once M18 lands: Resume on a named pipeline and on a spec-file run; a failed scheduled pass's pipeline opened in Pipelines, and a pass's pipeline opened there while it runs; a pass killed mid-run, then the Cycle tab; a damaged `history.json`; and a long `train run` beside five newer runs.
- **The design** (the user's call to queue): the new states are not drawn in `lib/design/spec`. That is a follow-up touching `html/main.html` and the contract board, published by the user.
- **Out of scope, as the document says**: every CLI-side fix; a button that removes `cycle.lock`; promote for a cycle pass's stage run from Runs (`train promote cycle-<id>-sN` is not refused by the CLI either); a per-run status read for a running run's facts.
- **Seen in the probes, the CLI's to weigh**: `cycle run`'s refusal on a dead pass's lock still begins `another cycle is already running` (27h's recorded wording, kept by 57g), though every read now says the lock is stale. The app holds Run with the reads' words and never shows that refusal.
- **6g's racy test, not fixed here** (outside this item's files): `TasksTruthTests/endedRunNeverOverridesAFreshRead` failed again under the full gate's load and passed alone, as 6h's record found (it passed in the post-review gate). Waiting for both rounds before checking would settle it -- the user's to queue. (Fixed 2026-11-14 by waiting for both rounds: the entry at the end of this milestone.)

### 2026-11-08 — `compose-edit-render-honest` (backlog item 6j): an edit's Render says it plans again

**Why.** One finding from the second sweep (2026-10-31), re-verified at HEAD the same day, and a related gap found while re-verifying. Both break one promise: the diff beside Render is what Render will do.
1. **Render planned the edit again, and nothing said so.** In Compose, Edit by instruction offered Preview the changes, then Render, drawn as a preview and its commit. But the CLI's edit dry run writes nothing (its 52c, the user's recorded decision, kept here). So Render runs the same command, and every edit run that does not resume calls the planner again: `video_compose.cpp` runs `video::edit_scenes` before its `if (options.dry_run)` returns ahead of the first `save`. It draws fresh seeds for new and re-rolled scenes too. With a real LLM the rendered edit can differ from the diff the person approved, and a cloud planner is billed twice. 1n's record said "**Render** runs the same command without it": true of the argv, silent on the second planning call. Its clause now points here.
2. **A preview stayed on the sheet after the form changed.** `preview` was cleared only by a new composition, an opened edit, a timed-out or failed preview, and Render. So after a change to the instruction or a re-roll, the diff beside Render was for the earlier arguments.

Recorded from the build tree's binary (`lib/src/cli/build/macos-arm64/source/apogee`, `0.2.0 (3f466307, 2026-11-09)`), copied to the scratchpad and run with `HOME` and `APOGEE_HOME` pointed at a scratch directory. The store held stand-in sets, built as the CLI's `video_e2e.sh` builds them: a Wan pipeline's layout of two-byte shards and a Kokoro voice model's files. A mock backend `planner` answered from a scripted turns file. The fixtures (`tests/business/media/Fixtures/compose-edit-*`) write the output folder as `/Users/someone/Movies/Apogee`. Nothing rendered, nothing was installed, and no output folder held more than the parent's project after any dry run:
- **`compose-edit-parent.json`**: the brief planned on paper (`--dry-run`), the project the edits were made over.
- **`compose-edit-preview.json` and `.err`**: `video compose --from tides.mp4 --edit "make the second scene the moon" -o tides-edit.mp4 --dry-run --output-format json`, the app's preview command. `plan.backend` is `planner`, scene 2's prompt changed, and stderr says `editing … with planner: …`.
- **`compose-edit-replanned.json`**: the same command again, the planner's scripted answer changed: scene 1's narration changed, scene 2 kept. This is what Render's own planning can come to.
- **`compose-edit-redo.json` and `.err`, `compose-edit-redo-again.json`**: `--redo-scene 2` alone, twice. Neither run says `editing … with` (no planner call), yet `plan.backend` still says `planner`, inherited from the parent. Scene 2's seed differs between the runs; its words do not.
- **`compose-edit-reroll-preview.json` and `compose-edit-reroll-again.json`**: the instruction with `--redo-scene 1`, twice. Each run planned (`editing … with planner`); scene 1's seed differs, every word is the same.

- [x] **The reads** (`business/media/Projects.swift`):
  - `ProjectRecord.planner`: `plan.backend`, read additively (absent or empty is `nil`).
  - `MediaLibrary.sameChanges(_:as:)`: two edits compared scene by scene in order -- each scene's `from`, its change words and its narration -- and `removed`. Never the seeds.
- [x] **The sheet** (`ComposeViewModel`, `ComposeSheet`):
  - **`renderPlansAgain`**, under the drawn diff, for an edit with an instruction: `Render plans the edit again with planner: what renders can differ from this preview, and the planner is called a second time.` With no `plan.backend`: `Render plans the edit again: what renders can differ from this preview.`
  - **`renderHelp`**, Render's help: before a preview `Plans the edit and renders it, in one run`; with one `Plans the edit again with planner, then renders it: it can differ from this preview`; for a re-roll alone `Renders the scenes chosen again on fresh seeds; nothing is planned`.
  - **A preview stands only while the form makes its command.** `previewEdit` keeps the arguments Render would run beside the preview (`previewedArguments`). `form`'s `didSet` drops a preview whose command no longer matches, and `previewDiff` draws one only while it matches, the output name included. A preview that lands after the form changed during its run is dropped and said: `The edit changed while it was planned: preview the changes again`. One that lands once its sheet has closed (Cancel, Esc, or another sheet opened) is dropped with nothing said, since nothing changed: the toast is said only while that edit's sheet is open.
- [x] **Render** (`renderEdit`): its argv is unchanged, pinned by the existing test and by a new one over the recording. For an edit with an instruction, it keeps the preview drawn beside it, by its output, in memory for this run of the app alone (`previewedRenders`); it is never written. A new composition to the same output clears it.
- [x] **The page** (`ProjectPage`): `renderDiffers(_:)` draws `The render planned again, and its changes differ from the preview` above the edit's own diff, in the warning colour, when the two differ. It draws nothing when they match, and nothing for a project the app did not render from a drawn preview in this run.
- [x] **Previews** (ADR 0004), two new: "An edit's preview, Render's replanning said" and "A rendered edit that differs from its preview". They run over the three recorded documents copied byte for byte into `PreviewDocuments.swift` (`composeEditParent`, `composeEditPreview`, `composeEditReplanned`). The existing "An edit, its changes previewed" now shows the line without a name, since its hand-written document names no planner.
- [x] **The tests**, 17 new:
  - **`EditPlansAgainTests`** (7, in `ProjectsTests.swift`): the planner read, present, absent and empty, beside the dry run's own `with planner`; a re-roll alone naming the parent's planner with no planning line; and the comparison's cases -- same (the preview made, as its render saves it), a changed set (the recorded replan), a reorder, a removal (the scenes, and `removed` alone) and a seed-only difference (the two recorded re-rolls).
  - **`ComposeRenderPlansAgainTests`** (10, in `ComposeStudioTests.swift`): the line naming `planner`, and without a name; a re-roll alone with no line and its help; the instruction changed, and typed back, with the preview gone; a re-roll toggled; a change while planning, dropped and said; the sheet closed while planning (Cancel, or the new sheet opened), dropped with nothing said; a render whose plan came out otherwise, with Render's argv byte-identical and the page's line; a render as previewed with no line; the recorded re-rolls, whose seeds differ and words match, with no line; and a render after a dropped preview with no line.
- [x] **The design** (`lib/design/spec`): `main.html`'s edit pane draws the line under the previewed diff, before Save as and Render as a new video, for an edit with an instruction, and Render's `title` says it in brief. The prototype already dropped its preview on any change to the pane. The contract board (`BuildContract.dc.html`) has a row for it: the dry run writes nothing, so Render plans again with the preview's `plan.backend`, and the render is compared with the preview by `from`, `changes`, narration and `removed`, never the seeds. The health check passes all 57 start screens. The repository has no canvas version to bump; publishing these two files to the canvas is the user's.
- [x] **The docs**: this file's codebase map (`media`, `compose`), DEVELOPER.md's `BusinessMedia` and `PresentationCompose` rows, the Business and Presentation layer cards, and 1n's Render clause above. `ParityTable` is unchanged, since no command was added or removed.

Decided before building (2026-10-31, the document's): one item, since the stale preview and the second planning call break the same promise; the fix is the app's -- it says what the CLI does -- and the CLI's 52c ("an edit's dry run writes nothing") stands, consumed and unchanged.

Decisions taken while building (2026-11-08), each for veto:
- 2026-11-08 — **The document's defaults, taken as stated:**
  - The app-side honesty fix is the whole fix. The alternative -- an edit dry run keeping its project beside the output as `planned`, as a brief's does, so that Render renders exactly the preview (55c's `asks_kept_edit` the likely seam) -- would reverse 52c, the user's call, and is not taken. If the user wants it, it becomes a CLI sibling in track 57, and this line becomes "Render renders this plan".
  - The sheet's words, under the diff once a preview is drawn, with the planner from `plan.backend` or without it; Render's help the same in brief.
  - After a render, the page says `The render planned again, and its changes differ from the preview` above its own diff when the changes differ per scene in order (source, change words, narration); nothing extra when they match. The preview is kept in memory for the app's run alone, never written; a render the app did not start from a preview gets no line.
  - Changing the instruction or a re-roll after a preview drops it; the sheet offers Preview the changes again and draws no diff for other arguments.
- 2026-11-08 — **The line is said only for an edit with an instruction** *(flagged)*: a re-roll alone calls no planner (the CLI runs the planner only for `--edit`; the recorded re-roll says no `editing … with`), though its document still names the parent's planner in `plan.backend`. Saying "plans again" there would be untrue, so a re-roll alone shows its diff with no line, Render's help says nothing is planned, and its render keeps no preview for the page.
- 2026-11-08 — **Render's help in every state** *(flagged)*: the document named the help beside the line; before a preview and for a re-roll alone it says what that run does, in the same plain words.
- 2026-11-08 — **The comparison includes `removed`** *(flagged)*, beside each scene's source, change words and narration: the diff draws the scenes left out, and a removal is one of the document's guardrail cases. It does not include the prompt text or `moved`: the diff draws neither (`moved` follows from the sources' order).
- 2026-11-08 — **The page's line is drawn once the rendered project's document is read, not only once it is `done`** *(flagged)*: the CLI records each scene's source and changes before its first save, so the comparison holds through the render, and a stopped render's page says it too. Its Resume renders the kept project, 55c, and plans nothing more.
- 2026-11-08 — **A preview stands for the whole command Render would run** *(flagged)*: the instruction, the re-rolls and the free output name. Typing an instruction back never brings a dropped preview back; Preview the changes plans it again.
- 2026-11-08 — **A preview that lands after the form changed during its run is dropped, with a toast** *(flagged)*: the plan is the earlier words', and saying so beats a preview that silently never appears. The toast is said only while the sheet of the edit it was started from is open (an edit sheet with the same `from`). A plan that lands once that sheet has closed -- Cancel, Esc, or another sheet opened -- is dropped with nothing said, since the person put the edit away and nothing changed (found in review: the closed sheet's output name made every such plan look changed). Cancel still leaves the dry run running to its end or its limit, as it has since 4f; the sheet's Stop stops it. Not changed here.
- 2026-11-08 — **The page's line is in the warning colour with a triangle; the sheet's in secondary text with a cycle glyph** *(flagged)*.
- 2026-11-08 — **The prototype colours a billed planner's line in `model.api`** *(flagged)*, the planner fact's colour, with the app's words unchanged: the design marks what is billed, and the app's line cannot know billing from `plan.backend`. The prototype's Render still renders its preview's canned, deterministic plan, so its page never reaches the "differs" state: drawing that needs a canned second plan, a design follow-up.
- 2026-11-08 — **The recorded parent was planned on paper and marked done by hand** *(flagged for the record)*: rendering it needs a runtime, and the edit's dry run reads only its document. The tests and previews mark their copy done the same way. A rendered edit's document is derived from its dry run's, made done with its scenes spoken and rendered: the CLI saves the same scenes' sources and changes on its first save as its dry run prints.

**Verified.**
- **Targeted** (the shared scheme `Apogee`, `-only-testing` `BusinessMediaTests` and `PresentationComposeTests`): 70 of 70 passed (the result bundle's `totalTestCount`), the 17 new among them, with no `warning:` line in the log. The two new previews compiled in that Debug build.
- **Each fix undone, the tests fail**: five mutants, four behaviors, were planted at once in `ComposeViewModel.swift` and `Projects.swift`, then both files were restored from copies taken first and compared byte for byte. Each was caught:
  - the stale preview kept (no drop, no gate on `previewDiff`): `instructionChangeDropsThePreview`, `redoToggleDropsThePreview`, `changedWhilePlanning`;
  - every edit said to plan again: `redoAloneSaysNoReplan`;
  - the page's line never drawn: `pageSaysTheRenderDiffers`;
  - the seeds compared: `EditPlansAgainTests/seedOnly`;
  - the closed sheet not checked (the review's fix, its test written first and run against the code before it): `closedWhilePlanning` failed on the false toast, 36 of 37 in `PresentationComposeTests`, then passed with the fix.
- **The previews' documents**: all 14 statics in `PreviewDocuments.swift` with a recorded fixture, the 3 new among them, equal their fixtures byte for byte (the final newline apart).
- **The design**: the prototype's health check, 57 start screens, no problems; `compose:edit` draws the line naming its planner, and typing into the instruction drops the preview and the line.
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, the layer cards included, nothing else running):
  - **The CLI**: 4507 of 4507 ctest cases passed (no C++ changed here).
  - **The macOS app**: 1174 of 1174 passed (the xcresult's `totalTestCount`: 1157 before and the 17 new), the layering check among them, the Release `Apogee.app` built, signed ad hoc and verified. This is the gate after the review's fix.
  - **Before the fix**, the same gate counted 1173 cases with 1172 passed. The one failure was in a module this item does not touch: 6g's `TasksTruthTests/endedRunNeverOverridesAFreshRead` (`model.rounds(of:)` read `[0]` where `[0, 1]` was expected), the race under the CLI suite's load that 6h's and 6i's records name. The app's gate re-run alone was then green, 1173 of 1173. It passed in the gate after the fix.
  - **No `warning:` line** in any of the logs.

**Not done.**
- **No live pass**: GUI [M18](#2026-11-21--app-dev-channel-maintenance-item-m18-a-development-build-of-the-app-runs-on-the-dev-channel) has not shipped, so no development build was launched. The user's run on `apogee-dev` once M18 lands: an edit previewed and rendered against a real planner, the line read beside Render, and the page after a render whose plan came out otherwise.
- **The canvas**: `main.html` and `BuildContract.dc.html` changed in the repository only; publishing them to the claude.ai canvas is the user's.
- **The prototype's "differs" page state** is not drawn (see the decisions): a design follow-up, the user's to queue.
- **Out of scope, as the document says**: keeping the edit's plan on the CLI side so that Render renders exactly the preview (it would reverse 52c, the user's call); avoiding the second planner call; storing the preview on disk; comparing seeds.
- **6g's racy test, again not fixed here** (outside this item's files): `TasksTruthTests/endedRunNeverOverridesAFreshRead` failed under the first full gate's load and passed in the app's gate alone and in the gate after the review's fix, as 6i's record found -- the user's to queue. (Fixed 2026-11-14: the next entry.)

### 2026-11-14 — three app tests wait for what they check

**Why.** Three tests failed now and then under the full gate's load and passed when run alone. 6g's `TasksTruthTests/endedRunNeverOverridesAFreshRead` failed in the 6h, 6i and 6j gates, reading `[0]` where `[0, 1]` was expected. The older `ShellPathTests/neverAnswers` failed in the 57m and 6h gates ("`shell.pid` couldn't be opened"). `JobGroupTests/stopEndsTheJob` failed in the 57l gate, two 57m gates and the 6h gate (a grandchild's pid file not seen within 2 s). In every failing run the app did the right thing: each test assumed timing that a busy machine doesn't give. Only the three test files change, not the app's code or the project file.

- [x] **`TasksTruthTests/endedRunNeverOverridesAFreshRead`**: the stream's 2nd line, `task_started`, selects the task, and round 1 arrives on the 13th. The view-model folds one line per hop on the main actor, so the test's wait for the selection could end between the two. It now waits for the rounds to read `[0, 1]`, then makes the same two checks as before.
- [x] **`ShellPathTests/neverAnswers`**: under the gate's load a freshly written script took 3 to 4 s to start, while the system's own `/bin/sh` started at once. So the shell was cut off at its 2 s deadline before it wrote `shell.pid`. A run where the script never reached its background job says nothing about the group, so the test asks again with the deadline doubled (2, 4, then 8 s), each run held to its own deadline and its own fallback wording. The run that got that far makes the original checks: the shell and its background job are gone, and children get the fallback. If no run gets that far, the test fails, so a shell killed too early still fails it. A normal run still takes 2 s. It holds up to an 8 s start delay; going further would mean the test holding the product's deadline clock, which is not worth a product change.
- [x] **`JobGroupTests/stopEndsTheJob`**: Stop is asked first and the grandchild's pid read after. Stop waits for the job's first event, which the fake prints only after starting the grandchild and writing its pid, so the file is there on the first read however late the script started. The checks are the same. The cost: a fake that printed no event at all would wait for the suite's 1-minute limit rather than fail at 2 s.

**Decisions made** (2026-11-14): applied on the user's word as its own commit on v0.2.1, outside the group run's one commit per item. The group run's closing pass diagnosed the three races and tested the patch on a scratch copy of the app; the same patch, unchanged, is what landed.

**Verified.**
- On the scratch copy, before the fix: under 32 CPU hogs plus 16 loops writing and starting fresh scripts, `endedRunNeverOverridesAFreshRead` failed 5 of 20 iterations with the gate's message. Load alone could not reproduce the slow script start for the other two, so a 3 s sleep was put in front of each test script's first line (throwaway copies only; the fix does not contain it). With it, both failed 5 of 5 without load and 10 of 10 under it, with the gates' messages, and both passed the same runs after the fix. Under the load, the three tests then passed 60 of 60 iterations (1,980 runs).
- In this checkout, after the patch: the app's gate (`lib/scripts/cicd.sh --app darwin --test`, run straight after a CLI gate) passed 1,174 of 1,174 (the xcresult's `totalTestCount`), no `warning:` line; `neverAnswers` took 2.0 s. The three tests' bundles (`InfrastructureProcessTests`, `BusinessJobsTests`, `PresentationTasksTests`) over 10 iterations: 120 tests, 1,230 of 1,230 runs passed, no `warning:` line.

**Not done:** the CI runners' own load is the next proof; nothing else changed.

---

## Milestone H — The app's logo

**Goal.** Track 11 (opened 2026-11-14, the user's call): `lib/design/assets/Logo.png` becomes the macOS app's icon and Apogee's official logo. The app shipped with macOS's generic icon, and neither the README nor the design showed the logo.

### 2026-11-18 — `apogee-logo-as-the-app-icon` (backlog item 11a): the rocket is the app's icon

**Why.** Measured 2026-11-14: `lib/src/darwin` had no asset catalog and the project named no icon, so `Apogee.app`, in every release since GUI M17, showed the generic icon in the Dock, Finder, the app switcher and the About panel. The logo, a 2048-pixel PNG committed in v0.2.0, was used nowhere.

- [x] **The icon set** (`source/main/Assets.xcassets/AppIcon.appiconset`, 760 KB, committed): the ten macOS sizes, 16 to 512 points at 1x and 2x (16 to 1024 pixels), each at the density the catalog expects. The application target's synchronized folder compiles the catalog, and `ASSETCATALOG_COMPILER_APPICON_NAME = AppIcon` names it in Debug and Release; no framework changed.
- [x] **The script** (`scripts/icon.sh` and `scripts/icon-small.swift`, new). `generate` first refuses a master that is cut short, damaged, not square or not 2048 pixels (`sips` reads a truncated PNG and stretches a wide one, without complaint). It then makes every copy in a temporary folder, with `sips` and, for the three smallest images, `scripts/icon-small.swift` (compiled and run by the script; Core Image), replacing nothing until all are made: the set, `lib/design/assets/Logo-320.png` for the README, and the design board with its embedded copy. It records the master's SHA-256 and each image's in the set's `Contents.json`. A second run writes identical bytes. `verify <app>` confirms a bundle's `Info.plist` names `AppIcon` and its `Assets.car` holds it as an icon at all ten sizes (`assetutil --info`).
- [x] **The build** (`scripts/build.sh`): `build` and `package` each run `icon.sh verify`, and neither regenerates anything, so `package` refuses a bundle without the icon.
- [x] **The check** (`tests/architecture/layering/IconSetCheck.swift`, `IconSetTests.swift`; `ModuleMap` now reads each target's `appIconNames`): every size macOS asks for is declared, every declared size is a PNG of exactly its pixels, the recorded master is the master on disk, each image matches the hash the script recorded, and both configurations name the icon. The records catch a set that has drifted, not one whose records were edited to match. A changed master fails naming the stale set and the command to run.
- [x] **The pipeline** (`lib/scripts/changed.sh`): `gui-darwin` now counts `lib/design/assets/Logo.png`, so a master changed alone runs the app's pipeline, whose suite then fails until the set is regenerated.
- [x] **The README**: the logo over the title, 160 wide.
- [x] **The design** (`lib/design/spec`, in the old prototype's files, per the design's interim rule): `html/Logo.dc.html`, a Foundations board with the artwork and how it appears as the icon, its `canvas.json` entry and its README row; `CLAUDE.md`'s "What a change touches" gains the logo.
- [x] **The docs**: the codebase map, DEVELOPER.md (the tree, the app's row, **The app's icon** with how to change the logo, `build.sh`, what the app is built from), the CLI's `changed.sh` line, and the design docs that named this item as pending.

Decisions taken while building (2026-11-18), each for veto:
- **The document's defaults, taken as stated:** the artwork full bleed, with macOS's icon shape framing it and no layered Liquid Glass file; the generated sizes committed and the check catching staleness; the README's logo a reduced PNG from the same script at 160 wide.
- **The small sizes are the rocket alone, its outline thickened** (the user's call, 2026-11-18, from a comparison drawn as macOS draws them): the document's default was the whole artwork, or a rocket-only crop if that read poorly, and it counted on the white outline to hold. That outline is about 12 pixels wide on the 2048-pixel master, so about a quarter of a pixel at 32: the whole artwork was a dim smear and a crop barely better. `scripts/icon-small.swift` keeps the bright outline, which drops the gray glyphs, thickens it (40 master pixels for the 16-pixel image, 22 for the 32-pixel ones), crops to the rocket and scales. This is the one change to the artwork the item otherwise ruled out, confined to the three images of 32 pixels or fewer; 64 pixels and up are the artwork as drawn.
- **macOS frames the full-bleed artwork, measured:** in scratch bundles and fresh copies of the build, `NSWorkspace` drew a full-bleed square in the rounded icon shape with its margin, so the first default's premise holds.
- **The logo gets its own board, not the window's header** *(flagged)*: the document named the window's header, "and the About board if the canvas draws one". The prototype draws no identity in its header (the window controls and three buttons) and has no About board, and the app's window draws none either, so a logo there would have the design ask for something the app doesn't draw, which the item's seam (the app target only, no framework) rules out. The Foundations board shows the logo without implying app chrome.
- **What this item handed on went into the items that own it:** M18 (the "Apogee Dev" icon), 8a and 8b (the iOS and iPadOS icon), and in the design queue 1q (a Logo page), 1c and 1s (one more board to capture and judge) and 1t (the script's board step).
- **The README's file is 320 pixels, shown at 160**, so it stays sharp on a Retina display (68 KB against the master's 723 KB).
- **`verify` lives in `icon.sh`, with `build.sh` calling it**, so the suite can run the refusals on planted bundles.
- **Additions to the guardrails:** each image's hash is recorded, so a hand-replaced image of the right size fails, and the check requires all ten sizes rather than only those the set declares.
- **`changed.sh` counts the master.** The document didn't name it, but without it the check could not fire on the pull request that changes the logo alone.
- **The design's "CI never reads it" holds for `lib/design/spec`.** The suite reads only the master under `lib/design/assets/`, as the document asks; the board's copy is refreshed by `generate` and not checked. `assistant/design/CLAUDE.md` says so.

**Verified.**
- **The full gate** (`lib/scripts/cicd.sh --test`, every app, on the final code): green. The CLI's 4,554 of 4,554 ctest cases (the usual `pdftotext` case skipped; `changed.sh` is the CLI pipeline's only touched input), 713 s; the macOS app's 1,205 of 1,205 tests by the result bundle's count, built without a warning.
- **The new checks**: `ArchitectureLayeringTests` is 56 cases, 32 of them new. They were red before the set, the script and each review fix existed. Twenty-five faults planted in `IconSetCheck` and `icon.sh`, one at a time, are each caught by a named test; four survived at first, and gained a test or a simpler branch.
- **The real scripts on planted bundles**: `build.sh package` refused a signed bundle whose `Info.plist` names no icon, and one whose `Assets.car` holds only another icon. It passed the real build, as did `build.sh build`.
- **As macOS draws it**: `NSWorkspace` on fresh copies of the Release app, and on scratch apps with a square, a tile and a small circle, in this Mac's Clear Dark icon style. The comparison of the small sizes was made the same way.
- **The design**: the start-screen check over all 78 starts, 30 ticks each, no problems, and the board opened from `html/` over http. `cli.version_check` passes with the changed `changed.sh`.
- **Three review passes**: one independent reviewer, then spec, code and docs reviews with a skeptic on each finding. Their findings are fixed: a truncated or non-square master was accepted, `generate` could stop half applied, `verify` accepted an image or a partial icon, and later items had lost what this one handed them.
- `required-checks.py --verify`: **not in force**, "there is no 'Stable: CI must pass' ruleset". It needs the user's `required-checks.py --pr 11 --apply`.

**Not done.**
- **The user's look** (the first acceptance criterion): the rocket in Finder, the Dock, the app switcher and the About panel, and which small-size treatment to keep. GUI M18 has not shipped, so no development build was launched: it would drive the production `apogee` and share the installed app's settings. Finder can be judged without launching.
- **One unexplained render**: `NSWorkspace` on `build/macos-arm64/Apogee.app` itself returned the unframed square, while every fresh copy of the same bundle was framed. A stale system record for that path is the likely cause, not proven.
- **The canvas** was published (the board and its `canvas.json` entry) but not seen there: the browser pane is not signed in to claude.ai. Its copy of the board differs from the repository's by one line, `LOGO`, because the canvas takes an uploaded image rather than an embedded one. The canvas was already 13 boards behind the repository, and that catch-up was left alone.
- **Not run**: CI's rows (the `xcode-27` runner included), which wait for a push.

---

## Milestone I — The Mac as a client

**Goal.** Track 7 (opened 2026-11-07 from the Apple-platforms brainstorm, on the user's vision): the Mac app reaches its CLI over its pipes, as it always has, or, as an add-on the person opts into, over an authenticated connection to their own `apogee serve` on another machine. With no server paired the app is exactly what it was.

### 2026-12-07 — `app-connection-local-or-server` (backlog item 7a): the app reaches its CLI over its pipes or your own server

**Why.** Measured 2026-11-07 (the item's W8): every capability of the app was a spawned `apogee`, through one seam, `ChildSpawner.spawn(_:) -> RunningChild`; the seam's types were local by construction (a file URL, a process id, an exit that was `exited` or `signalled`), and the composition handed every place one binary from one window. The CLI's 59a, 59b and 59d (v0.2.3) gave the server pairing, the machine mode over a WebSocket and the reads and commands over HTTP; this is the app's half.

- [x] **The seam** (`InfrastructureProcess`). `ChildExit.Reason.disconnected` ("lost its connection to the server"), so a dropped connection is never drawn as a crash or a success; `RunningChild.processIdentifier` is `Int32?`, a remote run having none. `ChildRegistry`, the monitor's mapping, the console's ending ("Lost the connection to the server.") and the tests follow.
- [x] **`InfrastructureKeychain`** (new): `CredentialStore` (`save`, `credential(for:)`, `delete(for:)`), `ServerCredential` (token and pin, its description, debug description and mirror hiding the token), `KeychainStore` over `SecItem` (generic passwords, the service the bundle identifier's `.servers`, `kSecAttrSynchronizable` false, `AfterFirstUnlockThisDeviceOnly`), and `MemoryCredentialStore` for tests and previews.
- [x] **`InfrastructureConnection`** (new): `ServerEndpoint` and `ServerIdentity`; `CertificatePin` (`sha256//` and base64 of the SubjectPublicKeyInfo's SHA-256, read by a DER walk, pinned against RSA and EC vectors; `firstGroups` for the pair sheet); `PairingProof` (59a's `HMAC-SHA256(sha256hex(normal form of the code), pin)`, pinned against the CLI's vector); `ConnectionTransport` with `URLSessionTransport` (ephemeral sessions, a delegate that accepts only the pinned key -- no CA, no host-name check -- and in its probe records the presented identity and cancels; the device token as the bearer header and nowhere else); `RemoteChild` and `RemoteSpawner`; `LocalAddresses` (`getifaddrs`, the host's names); `QRCodeReader` (Vision's barcode request over an image).
- [x] **`RemoteChild`**, a `RunningChild` over the connection, in three shapes chosen by `RemotePlan` from the argv: a session (`chat`/`execute` with `--input-format`) on `GET /v1/harness/machine`, its flags mapped into `net_connect` (`-m`, `--suite`, `--private`, `--resume`) or a `set` line after it (`-s`, `--think`, `--effort`, `-t`), any other flag refused in words; a read on `POST /v1/harness/run`, sent when the input closes, falling back to a job on `409 runs_as_job`; a streaming job on `POST /v1/harness/jobs` and its SSE events after a cursor, a relay's notices drawn as lines (the `apogee `-prefixed ones as its notes) and `net_exit` its end. Each line a session writes carries a `line_id`; a drop keeps what was unconfirmed and sends it again after `net_connect {session, after}` reattaches from the last `seq` held, a replayed `seq` dropped. Interrupt is `cancel` (a job's `DELETE`), closing the input is `net_end`, terminate and kill are `net_leave` -- the session runs on at the server. Reconnects are bounded (5 tries, backoff); then the run ends `disconnected`, its tail naming the server and why. A wrong pin and a refused device are never retried.
- [x] **`DataConnections`** (new): `PairedServer` (name, host, addresses, port, channel, this Mac's device name, when; no secret), `ActiveConnection` (This Mac, or `server:<id>`), `PairingCode` (59a's typed `XXXXX-XXXXX` with the address and port, Crockford-normalized, and the QR code's JSON), `ConnectionsStore` over `Preferences` (`pairedServers`, `activeConnection`).
- [x] **`BusinessConnections`** (new): `RoutingSpawner` (a file URL to this Mac's `ProcessSpawner`, an `apogee-server://<id>` handle to that server's `RemoteSpawner`, any other handle failing closed); `ServerDiscovery` (the server's `version` and channel over the connection, standing in for `BinaryDiscovery`, its outcome `.found` with the handle or `.unreachable`); `Connections` (servers, the one in use, choose, forget, test, locate, the router, and pairing: the server identified first -- this Mac refused by loopback, its interface addresses and host names; a QR code's pin checked against what is presented -- then 59a's exchange, then the version and channel read with the new token, and only then the credential in the Keychain and the record in the store). No transport is made until a server is asked.
- [x] **Settings › Connections** (`PresentationSettings`, the second pane): This Mac and each paired server with Use, Test, New Window and Forget… (asked first, naming the Keychain token and `apogee devices revoke`); Pair… opens the pair sheet -- Code (the code, the address, the port) or QR code (an image chosen or dropped) -- then shows the server's name and the pin's first groups to compare with the server's start line before Pair. Refusals are said in the sheet in the CLI's or the item's words. `ConnectionsSettings` is the view-model; Backends & keys says a key is "On this Mac only for now" while a server is in use, and its add and remove do nothing there.
- [x] **The shell** (`PresentationShell`): `ConnectionState` and the toolbar indicator (laptop, server, or the warning triangle with "— unreachable"), shown only once a server is paired; its menu chooses This Mac or a server, opens "New Window on <server>" and Settings › Connections. A server in use that cannot be reached puts a banner over the place with Try again and Use this Mac, never falling back. Video (with Compose) and Voice say "On this Mac only for now" while a server is in use. The session header says "on <server>".
- [x] **The composition** (`PresentationApp`): `Connections` over the bundle's Keychain service and `URLSessionTransport`; one `RoutingSpawner` under the reads, the jobs and the client; `ApogeeClient` gains a `locate` seam (`BusinessSession`), so the library finds the server's binary handle or nothing -- never this Mac's in its place -- and the existing `connect(binary:)` fan-out hands it to every place. Choosing a connection ends the session and starts again over it; the window title is "Apogee — <server>". **"New Window on <server>"** is a `WindowGroup` keyed by the server's id, each its own `AppViewModel` with its connection fixed, its window state in memory, the app's connections and children registry shared; the one-window rule stays the main window's. `Info.plist` gains `NSLocalNetworkUsageDescription`.
- [x] **The design first** (`lib/design/prototype/`, by a design pass in the same item; `lib/design/main.html` rebuilt by `npm run build`): the Connections pane, its empty state, the pair sheet's code, QR, confirm and refusal states, the indicator, the unreachable banner, the session's "on <server>" and Video's "On this Mac only for now", as presets and gallery entries; its gate (`npm run check`, 2,034 unit tests, 220 end-to-end) green.
- [x] **The docs**: the layer cards (infrastructure `connection` and `keychain`, data and business `connections`, Security, CryptoKit, Vision and ImageIO allowed below Presentation), the codebase map and the machine-mode-client rule in the GUI `CLAUDE.md`, `DEVELOPER.md`'s module rows, ROADMAP, the indexes, the overview, and every document that waited on this one.

Decisions taken (2026-12-07), each for veto:
- **The item's `[default]`s, taken as stated:** pairing by the typed code with the server's address, the pin's first groups compared, or by a QR code read from an image through Vision; M18 had shipped (2026-11-21), so a dev build's servers, defaults and Keychain items are its own; the connection is chosen app-wide from Settings and the indicator, and "New Window on <server>" keeps its route and session in memory; a lost connection never falls back to this Mac nor moves to another server, reconnecting first and then saying unreachable with Try again and Use this Mac; loopback and this Mac's own addresses are refused at pairing; a dev app pairs only with a `channel: dev` server and the release app only with `channel: release`, anything else refused naming the channel; a place whose work is this Mac's own says so while a server is in use; the token and pin are this device's Keychain items, never synchronized.
- **`devices` keeps its classification** *(flagged)*: the item's default carved it out beside `serve`, but 2026-11-30's parity entry (from CLI 59a, 59f, 59g) already gave `devices` and `apps` their places with their `pair` verbs refused, and 10b amends it again. Nothing was changed; the parity fixture, refreshed from the build tree's binary, is unchanged. *Amended 2026-12-08 by [10d](#2026-12-08--server-window-devices-and-apps-backlog-item-10d-devices-and-apps-in-the-apogee-server-window): `devices` and `apps` are the Apogee Server window's screens, never carved out; `devices pair` and `apps pair` stay refused at the console.*
- **The session path is `/v1/harness/machine`**, the CLI's real route; the item named `/v1/machine`.
- **A remote run works in the server's first workspace**: `RemoteSpawner` ignores the working directory (a Mac folder means nothing on the server; 7b offers the Mac's files). Variables set for this Mac are refused, and so are launch flags the connection cannot carry (`--orchestrate`, `--no-recall`, `--force` and the like), in words.
- **The model, thinking, effort and tools flags travel as a `set` line after `net_connect`**, which takes only model, suite, private and the session.
- **This Mac is recognized by loopback, its interface addresses and its host names**, not by comparing the server's identity with a local install's.
- **The channel is checked after the pair exchange, with the new token**: 59a's `POST /v1/pair` says no channel. A wrong channel keeps nothing and tells the person to revoke this Mac on the server.
- **The legacy file Keychain** *(flagged)*: `ThisDeviceOnly` is honoured fully only by the data-protection keychain, which needs an entitlement an ad-hoc build lacks. Whether an ad-hoc build reads its items back after an update without a prompt is **unmeasured** -- the app was not launched (below); pairing again is the remedy.
- **Reconnects: 5 tries with backoff** at the transport; then `disconnected`.
- **Remote children have no process id**, so the monitor's memory shows this Mac's children only.
- **Unreachable is what the search over the server finds** at launch, on a switch and on Try again; a session that loses its connection mid-turn ends `disconnected` in its own words.
- **A server window's sessions are left on quit, not waited on**: `Termination` waits on the main window's session and stops every job in the shared registry; a remote session runs on at the server.
- **The places marked "On this Mac only for now" are the design's set**: Video (with Compose), Voice, and Backends & keys' keys. The Library's editor, save and open panels and the monitor's memory are not marked; they act on this Mac's files as before, and 7c classifies each.
- **`net_answered` closing a card is left to 7c** *(flagged)*: it needs a question's `seq`, which the session's view-model does not keep; until then a card answered on another device stays open, and an answer sent from it is the server's to refuse.
- **New Window opens from the view's `openWindow`**, not through a view-model, so `ConnectionsSettings` stays SwiftUI-free.
- **The design pass's own calls:** the indicator shows only while a server is paired; Pair stays disabled after a refusal until something is edited; the prototype computes no HMAC; the parity baseline's difference got no verdict; the session's model chip still says "local · this Mac" (7c); sample names `studio.local`, `192.168.1.20:8080`, `laptop`, `K7M2Q-8XR4T`.
- **The general builder brief was missing** (`group/BRIEF.md`); the run followed the apps addendum and the skills.

**Verified.**
- **The gate** (`xcodebuild … -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,464 of 1,464** by the result bundle's `totalTestCount`, none skipped; 64 of them in 7a's suites (InfrastructureConnection 18, InfrastructureKeychain 3, DataConnections 7, BusinessConnections 13, Settings › Connections 13, the shell's connection 3, the app's connection 5, the client's locate seam 2). The layering check is green with the four new modules. `scripts/build.sh build` built and verified the Release app.
- **Test-first:** the lower layers' suites were red before their code (compile failures, then a reattach that crashed on a cleared resend list and a job fallback stopped as a run -- both fixed); the pane, shell and app suites failed until their code existed (the pane list, a title set only after the restart).
- **The recorded fixture** `mock-actor.jsonl`, replayed over the scripted connection, decodes exactly as over the pipe.
- **No server paired:** no transport is made (pinned in the business and app suites), the indicator is absent and the title is the build's.
- **The parity fixture**, refreshed from `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4, `b59bd9c8`) under `env -i` in a scratch home: unchanged.

**Not done.**
- **The real-binary pass was skipped**: `RealBinaryTests` drives the installed `~/.local/bin/apogee`, which this run may not run.
- **The app was not launched** (no Xcode Run, no `build.sh open`): Previews and the view-model suites are the proof. The Local Network question, the Keychain re-read after an update and the live pass against `apogee-dev serve` on another machine (the optional acceptance criterion) wait for the user.
- **Not run:** CI's rows, which wait for a push.

### 2026-12-08 — `mac-offers-its-files-and-shell` (backlog item 7b): the Mac offers its own files and shell to a server session

**Why.** Measured 2026-11-07 (the item's W6): no driver line returned a tool result, the server refused tools from a client, and nothing recorded a folder offered to anyone, so a Mac pointed at the person's server could not let the server's model touch the Mac's files. The CLI's 60b (2026-12-05) made device tools a protocol -- a served session announces `capabilities.device_tools`, sends `tool_request` and `tool_cancel`, and takes a device's `tools`, `tool_progress` and `tool_result`; a device runs them through `apogee __device-tools --grant <folder>` -- and this is the Mac's side of it. With no server paired nothing changes.

- [x] **The wire** (`DataProtocol`): `Capabilities.deviceTools` and `Question.callID` decoded; `DriverLine` gains `tools`, `tool_progress`, `tool_result`, `tool_request` and `tool_cancel`, byte-stable; `DeviceLines` reads a device call (its id, the device, the tool, its arguments, its turn and its target), a cancel, the child's declaration, progress and result from the events the decoder already keeps as unknown -- no new event kind, so an older app ignores them as before. Pinned against two recordings from the build tree's binary by the new `scripts/capture-device-fixture.sh` (`device-child.jsonl`: the declaration, a read, an edit asked with its diff, a command denied; `device-session.jsonl`: a served session announcing device tools and asking a device's `read_file`).
- [x] **Grants** (`DataPreferences`): `deviceGrants`, one a line -- server, ISO 8601 date, folder -- keyed by server and folder, a dev build's in its own domain (M18).
- [x] **`BusinessDevice`** (new): `DeviceToolHost` wraps the client's `ChatStarting`; a session whose binary is a server's handle becomes a `DeviceSession`, any other is handed on as it opened. When the server's session event announces device tools and the session opened in a folder, a grant held is used, else the person is asked (`GrantAsking`, `GrantRequest`), with `GrantRule` refusing the root, the home folder and a folder that is or holds an Apogee home, in one line each. Granted, it finds this Mac's own binary on the build's channel (none: a notice naming the install line), spawns `__device-tools --grant <folder> --device <name>` in the folder as a pipe child of `ProcessSpawner`, registered as a job, and relays: the child's declaration as the offer (`grant` the folder's name), each call to the child, the child's questions to the window as cards marked on this Mac, its progress and result to the server. A read is asked by the relay itself -- its file would leave for the server -- with yes, session and no; `always` is answered as `session`. A call with no offer, a revoked grant or an unknown tool is refused unrun in one line. `DeviceGrantBook` keeps the grants and tells every watching session of a Revoke at once: the calls cancelled, the child stopped, the offer withdrawn (`tools` with none), a notice that closes this Mac's standing cards. The session's end ends its child.
- [x] **The reconnect** (`InfrastructureConnection`): `RemoteChild` remembers the last `tools` line and declares it again after `net_connect` reattaches, since the server withdraws a dropped device's tools.
- [x] **The session window** (`PresentationSession`): the grant sheet ("Let <server> work in <folder> on this Mac?", Not now and Allow, a refused folder saying why with no Allow); the permission card labelled **On this Mac**, its `always` hidden; this Mac's tool lines marked "— on this Mac"; a revoke's notice closing a standing card unanswered. Previews: the sheet, its refusal, the card for a read, an edit with its diff and a command, and a card closed by a revoke.
- [x] **Settings › This Mac** (`PresentationSettings`): each grant -- the folder, its server, the day -- with Revoke, at once; the pane is listed only while a server is paired or a grant is held. Previews: nothing granted, two folders, a grant revoked.
- [x] **The composition** (`PresentationApp`): one `DeviceGrantBook` over the app's preferences, shared with every server window; the client wrapped in `DeviceToolHost` with `ProcessSpawner`, the paired server read from the binary's handle, this Mac's own `BinaryDiscovery` on the channel, the Apogee homes and the children registry.
- [x] **Parity**: `__device-tools` is plumbing in `ParityTable` (the census's fifth); the fixture, refreshed from the build tree's binary, is unchanged.
- [x] **The docs**: the Business layer card (`device`), the Data, Infrastructure and Presentation cards' lines, the codebase map and the machine-mode-client rule's state of play in the GUI `CLAUDE.md`, `DEVELOPER.md`'s module rows and trying device tools on the dev channel, ROADMAP, the indexes and the overview.

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`s, taken as stated**: this Mac's own binary only, no offer without one and the install line said; every call asked, reads included, with yes, session and no; the grant asked in a sheet per server and folder, a session without one running on the server's tools; the refused folders; Revoke at once; one child per granted session; nothing for iPhone and iPad; a grant kept as its path.
- **Reads are asked by the relay** *(flagged)*: 60b's device child asks only edits and commands; since a read sends its file to the server, the app asks each read on the On this Mac card, outbound, before relaying it.
- **The offer's `grant` is the folder's name, and the definitions are the CLI's words** *(flagged)*: 60b's tool descriptions name the absolute folder ("Access is restricted to …"); the app relays them unchanged rather than rewriting the CLI's one definition, so the server's model sees the Mac's path.
- **`__device-tools` is plumbing, not a carve-out** *(flagged)*: the verb is hidden from `__complete ""`, and the parity law holds every row but plumbing to the listed words, so a carve-out row would fail it.
- **A local session is never wrapped** *(flagged)*: nothing relays on a pipe session, so a stray call there cannot run; the CLI never sends one over a pipe.
- **The offer is declared again after a reconnect**, by `RemoteChild`; **the device child is a job** in the registry; **no new event kinds**; **a new capture script** rather than extending `capture-fixture.sh`.
- **Nothing was drawn in the design app first** *(flagged)*: the design's guide names the items that draw there first, and 7b is not one; the named previews are the drawing.
- **This Mac is listed only while a server is paired or a grant held; Revoke asks no second question; a server window shares the main window's grant book.**

**Verified.**
- **The gate** (`xcodebuild … -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,500 of 1,500** by the result bundle's `totalTestCount`, none skipped; 36 of them 7b's (the device lines 5, the grants 3, a device line written 1, the host 13, the grant rule and book 3, the cards 3, the sheet 3, This Mac 3, the reattach 1, the composition 1). The layering check is green with `BusinessDevice`. `scripts/build.sh build` built and verified the Release app.
- **Test-first:** each suite failed before its code (compile failures first; then a date that lost its fraction on the way through ISO 8601, a request raced ahead of the declaration in a test, and a reattach that never declared again -- each fixed).
- **The recordings** came from `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4, `1ddeb899`) under `env -i` in a scratch home on the mock backend, its sandbox path replaced by `/Users/me/project`; the parity fixture, refreshed from the same binary, is unchanged.
- **No server paired:** sessions open through the host unchanged, Settings lists no This Mac pane, and no grant is kept (pinned in the host's and the app's suites).

**Not verified.**
- **The real-binary pass was skipped**: `RealBinaryTests` drives the installed `~/.local/bin/apogee`, which this run may not run.
- **The app was not launched** (no Xcode Run, no `build.sh open`): the previews and the view-model suites are the proof. The live pass -- an Apogee Dev app against an `apogee-dev serve` on another machine editing a granted project on the Mac after a yes on the card (the optional acceptance criterion) -- waits for the user.
- **Not run:** CI's rows, which wait for a push.

### 2026-12-08 — `every-place-against-a-server` (backlog item 7c): every place works against a server

**Why.** Measured 2026-11-07 (the item's evidence): every place was tied to the local binary and this Mac's disk -- 13 open panels handing the CLI a path on this Mac, 5 Show in Finder buttons, 3 save panels writing through the CLI's `-o`, the Library's editor reading the person's files off this disk, the monitor's memory read by process id -- and the parity table classified each command once, for a local binary. 7a (2026-12-07) made the binary handed to every place the connection and marked Video, Voice and the keys "On this Mac only for now"; this item makes every place work over it.

- [x] **Where a place runs** (`BusinessReads`): `Reach` (`thisMac` or `server`, from the binary handed in: a non-file URL is a server) and `NotOnServer`, the one line for an act a server cannot do -- its reason and, where that is the reason, the server's version. Every place asks `Reach`, never the transport. The binary stays the hand-off (`connect(binary:)`), so on This Mac every place runs the argv it ran before, byte for byte.
- [x] **The one note and the server's paths** (`PresentationStyles`): `NotOnServerNote`, `ServerPathField` (a path on the server, typed) and `PathChoice` (a sheet's optional path: chosen here, typed for a server), each with previews.
- [x] **The parity table's remote column** (`PresentationShell`): every row a `RemoteMeaning` -- `onServer`, `onServerAndHere(here:)` (graph, video, voice, version) or `notRemote(reason:)` (tui, complete, serve, acp, reset, uninstall, update and three plumbing verbs). The console refuses those on a server, the carve-outs naming the server, and `auth add`, said "Not run on the server: …". The column is held to the server's own word: `Fixtures/server-commands.json`, 203 leaves and their doors from `GET /v1/harness/commands`, recorded by the new `scripts/capture-server-fixture.sh` (a build-tree binary's loopback server in a sandbox, one device paired, the list read with its token). The law fails an empty list, a family the server lists with no row, and a row said to run there whose every leaf the server refuses. ADR 0003 gains the column.
- [x] **The local-only gate is gone**: `ConnectionState.thisMacOnly` and the shell's `LocalOnlyView`; every place is mounted over a server.
- [x] **Video, Compose and Voice**: on a server the list says the server doesn't list its media yet (with its version); generate, compose and say run there as jobs, writing `MediaLibrary.serverName` -- `<stem>-yyyyMMdd-HHmmss.<ext>` in the server's own folder -- said "Made/Composed/Spoke X on the server"; seed image, assets and music are typed paths; Add a folder and Show in Finder are not offered; Compose's disk poll is skipped.
- [x] **Tasks**: a task starts in a folder on the server, typed, a folder on this Mac said not offered with its two ways (a server session opened in it, or the task on This Mac). `RemoteChild` follows a served task (59e's `harness.task` answer) with `net_attach` on the machine connection from its last `seq`, again after a drop (bounded as a session's), its stream's end the run's exit 0, a follow it cannot get back `disconnected` with the task running on; Stop and quit leave the follow (`net_leave`). A running task is followed again on a fresh read. A door's run and job now carry the folder they run in (`cwd`).
- [x] **Graph and Knowledge**: an export (`-o -`), the graph's report (no `--out`) and the knowledge export (no `-o`) are printed by the server and saved on this device where the person picked; a file this device cannot write is said in its words. A new graph's folder and an ingest's path are typed for the server.
- [x] **Library, Training, Models**: a definition's file is not edited on a server, said, its lists and plays still run there; Prepare's file and an adapter are typed paths; Show in Finder (Models, the store, a dead pass's lock) is not offered.
- [x] **Settings**: Backends & keys, Video & voice and Permissions name the server they read and write; a key is added at the server itself (never sent from here), a stored one cleared there (`auth clear`, the server's administer door); the binary and Xcode's pane are This Mac's, said.
- [x] **The monitor**: on a server the system read is the server's, said, and a child with no process id is listed with "runs on the server", no memory.
- [x] **The session**: a card keeps its question's `seq`; `net_answered` closes the standing card whose question had `question_seq` and says "Answered on <device>, by <person>." once; a card answered here draws nothing more. **Sessions** offers no vendor CLI's entry to chat on a server. **Suites**' estimate never prices a server's adapters off this disk: such a member is unknown.
- [x] **The design's chip**: the prototype's session model tag says `local · <server>` on a server (the Swift app has no such chip: its header says "on <server>" since 7a); `main.html` rebuilt.
- [x] **The docs**: the four layer cards, the codebase map and the state of play in the GUI `CLAUDE.md`, `DEVELOPER.md`'s module rows and the new script, ADR 0003, ROADMAP, the indexes and the overview.

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`s, taken as stated**, with the deviations below: the remote column; the media places saying the server lists no media yet and still running there; save panels saving here; paths on a server typed; the Library's editor not offered; Settings split by owner; the monitor the server's; a connection change re-reading as 7a's restart does; a vendor CLI never a chat choice on a server; the not-on-server state naming the server's version.
- **`tui` and `complete` are `notRemote`** *(flagged)*: the default made them `onServer`; the server's own list refuses both from a device, so the law would fail them. **`devices`, `apps`, `people`, `audit`, `usage` are `onServer`**, their refusals the server's word; `__capabilities` and `__device-tools` `notRemote`.
- **The binary stays the hand-off** *(flagged)*: the item planned `connect(_ connection:)`; 7a had already made the binary URL the connection, so places ask `Reach` and no place's signature changed.
- **No CLI sibling was queued** *(flagged)* for the media records' read or a definition's text read and write; 59d carries neither. The places say so; queuing them is the user's call.
- **No playback or Save to this device for a server's media** *(flagged)*: with no list, there is no record to play; the connection carries no file fetch.
- **Path completion through the server's `__complete` is not offered** in the typed path fields *(flagged)*.
- **A run on a server writes a bare dated name** in the server's own folder; **a door's run and job carry `cwd`** (7a ignored the working directory; the server resolves it under its workspaces).
- **`auth clear` runs on a server** (Remove shown), refused there in the server's words where the device may not administer it; never while a server is in use but not yet handed in.
- **Xcode's pane is This Mac's** on a server (Xcode's agents spawn this Mac's apogee).
- **The server's running jobs are not listed** in the monitor: only this device's own children (59d lists no jobs to a device).
- **An older server's state is said where a place reads one** (the media note carries the version); no general schema check at connect was added.
- **The fixture is one document**, `{"data": [...]}` a row a line, since the design's decode guard reads every recorded `.json`.
- **Tests were written alongside the code**, not every one seen red first: the lower layers' and the new places' suites failed to compile before their code; two ran red on found bugs (a renamed path that called itself, a toast raced by a status).

**Verified.**
- **The gate** (`xcodebuild … -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,548 of 1,548** by the result bundle's `totalTestCount`, none skipped; 49 of them 7c's (the column 6, the reach 3, the media name 1, the task follow 4, the console 2, each place's on-server suite 32, the vendor filter 1), one 7a case removed with the gate. The layering check is green. `scripts/build.sh build` built and verified the Release app.
- **The design gate**: `npm run typecheck`, `test` (2,204), `layering`, `build`, `stale` green.
- **The fixture** recorded twice from `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i` in a scratch home on the mock backend, byte-identical.
- **No server paired:** every existing suite passes unedited but for the removed this-Mac-only marking (two expectations) and the monitor's optional pid.

**Not verified.**
- **The real-binary pass was skipped**: `RealBinaryTests` drives the installed `~/.local/bin/apogee`, which this run may not run.
- **The app was not launched** (no Xcode Run, no `build.sh open`): previews and the view-model suites are the proof. The live pass against an `apogee-dev serve` on another machine -- each place over it, a task followed across a drop, a card answered on another device -- waits for the user.
- **Not run:** CI's rows, which wait for a push.

### 2026-12-08 — `apogeekit-swift-package` (backlog item 7d): the client core as a Swift package

**Why.** Measured 2026-11-14 (the item's W6): the Mac app's client core existed only as Xcode framework targets, and the layering check forbade a Swift package outright, so another app -- Taylor'd Portfolio first -- could not depend on Apogee's protocol, transports, sessions, reads and jobs without copying them. The user's call that day: Apogee ships a Swift package other apps embed, and the Mac app depends on it too. This revises 2026-10-20's "An Xcode project, not a Swift package" ([Milestone A](#2026-10-20--darwin-scaffold-backlog-item-1a-a-buildable-four-layer-app-from-day-one)) for the lower layers only.

- [x] **ApogeeKit** (`Package.swift` at the repository root): tools 6.2, Swift 6, macOS 27 and iOS 27, no dependencies. Eleven targets over the folders and names their framework targets had -- `InfrastructureProcess`, `InfrastructureConnection`, `InfrastructureKeychain`, `DataProtocol`, `DataDiscovery`, `DataConnections`, `BusinessReads`, `BusinessJobs`, `BusinessMedia`, `BusinessSession`, `BusinessConnections` -- each with its test target over its `tests/` folder; one automatic product per module and the umbrella `ApogeeKit`.
- [x] **The Mac app on it** (`Apogee.xcodeproj`): the eleven framework targets, their test bundles, groups and links removed; one `XCLocalSwiftPackageReference` (`../../..`) and each remaining target linking the products it imports. `DataPreferences`, `BusinessDevice`, the Presentation modules and the app stay. The task fixtures the reads' tests read moved down to `tests/business/reads/Fixtures/`.
- [x] **Free of the app**: `ApogeeClient` takes the binary override as `@Sendable () -> URL?`, read at each locate, and `ClientIdentity` names no default; `DataConnections` stores through `ConnectionsStorage`, which `Preferences` conforms to in `DataPreferences`. The Mac-only sites are `+macOS` files (8a's rule): `ProcessSpawner`, `LoginShell`, `ProcessMemory`, `ShellPath`'s ask, and the convenience initializers of `ApogeeClient`, `ReadRunner`, `JobStarter` and `BinaryDiscovery`. The package builds for the iOS Simulator.
- [x] **The typed calls**, each over its CLI half's wire: app pairing, `Connections.pairApp` (59f; an `apa_` token under the embedder's Keychain service, `PairedServer` holding no secret); `CapabilityDocument` and `capabilities(binary:)` (59g); `DriverLine.user`'s `schema`, `TurnResult.verdict`, `MachineSession.send(user:schema:)` and `complete(_:instructions:backend:schema:as:binary:)` (59h); `ClientTool` and `ClientToolHost`, declaring, answering and cancelling an app's own tools, names checked by 60c's rule before anything is sent (60c). `ApogeeKit.schema` is 2026-12-05; a call an older binary lacks fails as `KitUnavailable`, naming the date it needs.
- [x] **The sample** (`samples/apogee-kit-sample/`): a package of its own depending on the kit by path, importing only its modules and Foundation; it prints the version line, the `models list` rows and one streamed turn, and has a hermetic test of its options. `build.sh test` builds and tests it and runs it against the branch CLI on the mock backend where one is built.
- [x] **The layering check reads both maps**: the manifest through `swift package dump-package` (memoized per process; a missing toolchain fails, naming it), one local package and no other, no dependency, plugin, binary target, `unsafeFlags` or `linkerSettings`, every package target below Presentation in its own folder and never `DataPreferences`, edges down across both maps, no UI import, no folder built twice, no listening call, the app linking the per-module products and never the umbrella beside them, the sample importing only the kit -- each pinned on a planted miniature (`LayeringPackageTests`).
- [x] **Scripts**: `build.sh test` runs the root's `ApogeeKit-Package` scheme into `kit-tests.xcresult`, the iOS build, the sample's build, tests and run; `changed.sh gui-darwin` declares `Package.swift`; `cicd.sh`'s help says the kit's tests run.
- [x] **The docs**: the three lower layer cards, the GUI `CLAUDE.md` (Build, the codebase map, the enforcement sentence, the shared-core question answered for the Apple apps), `DEVELOPER.md`, the new [reference/darwin/apogeekit.md](../../reference/darwin/apogeekit.md), the GUI SPEC, ROADMAP, the indexes and the overview; 7e and CLI 60d unblocked.

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`s, taken as stated**, with the deviations below: the manifest at the root; the app by local reference, embedders by git URL; `BusinessMedia` and 7a's four modules in; macOS 27 and iOS 27, the iOS split done here; `InfrastructureProcess` one module; the public interface as it was plus the typed calls; all four typed calls built, every CLI half having shipped; `dump-package`; the sample's place; `RealBinaryTests` moving with `BusinessSession`.
- **Automatic products, not `.dynamic`** *(flagged)*: Xcode refuses a `.dynamic` product named as its own target when several targets link it; linked automatically, Xcode builds each shared target once as a framework and embeds it once. `nm -U` on the built app found `ChildRegistry.app` and `ShellPath.app` defined once, and `OneCopyTests` holds the monitor's registry to the one `BusinessJobs` registers into.
- **Two result bundles, not one** *(flagged)*: xcodebuild cannot run a referenced package's test targets from the project's scheme (tried as testables, by `container:` and through a test plan), so the kit's tests run through the root's own scheme. `cicd.sh` gained no step; it calls `build.sh`, which runs them.
- **`ConnectionsStorage`** carries the active connection for an embedder (`MemoryConnectionsStorage`) and for the app (`Preferences`); **the package names no default Keychain service** -- the app passes its bundle identifier's `.servers`, an embedder its own.
- **`CapabilityDocument` is read over `JSONValue`**, as the protocol's other types are, rather than by `Decodable`; a test holds the keys it reads to the recorded `$defs/capability_document`.
- **`pairApp` asks no channel** (an app's scope may grant no command) and sends no `requested_scope`, the scope being approved on the server's terminal.
- **The sample's chat is not private**, so the CLI logs its `hello`; it saves its chat in the `APOGEE_HOME` it runs under.
- **60d's `JobMatchEngine` is not written here**: its content is 60d's; the sample package is where it lands.
- **A derived-data folder that built the old framework targets shadows the package's** (`Symbol not found` loading a test bundle): delete its `Build/Products` once (`DEVELOPER.md`).
- **Tests were written alongside the code**, not each seen red first; the client-tool exchange ran red on a found bug -- `try await session.sendDevice(_:)` resolves to `ChatSession`'s async default, which refuses, so the host writes through `offerClientTools` and `answerClientCall`.

**Verified.**
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,169 of 1,169** by the result bundle's `totalTestCount`, and the kit's (`xcodebuild -scheme ApogeeKit-Package … test -skip-testing:BusinessSessionTests/RealBinaryTests` at the root): **418 of 418** -- together **1,587**, none skipped, against 1,548 before the move.
- **The package alone**: `swift build --build-tests` at the root warning-free in Swift 6, and its tests passing; the iOS Simulator build (`-scheme ApogeeKit -destination 'generic/platform=iOS Simulator'`) with no error or warning; the sample's `swift build` and `swift test`.
- **`build.sh build`**: the Release app built, signed and verified; in it `ChildRegistry.app` is defined only in `BusinessJobs.framework` and `ShellPath.app` only in `InfrastructureProcess.framework` (`nm -U`).
- **The resolved build settings** of the targets that stay, compared before and after the move: identical for all 44 targets in both configurations (one `-showBuildSettings -alltargets` per configuration against the per-target record taken before the move); the package-product dependencies are links, not settings.
- **The sample's run** on `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i`, a scratch `APOGEE_HOME` and the mock backend: the version line, the `models list` row, `mock response`, and the CLI's log `hello from apogee-kit-sample 1.0`. The recorded `__capabilities`, `__machine-schema` and `complete --json-schema` documents came from the same binary and home.

**Not verified.**
- **The real-binary pass was skipped** in the gate: `RealBinaryTests` drives the installed `~/.local/bin/apogee`, which this run may not run. One unfiltered `swift test` at the root did run it once, against that binary on its mock backend in a throwaway `APOGEE_HOME`, before the run was filtered; its result was not read.
- **The app was not launched** (no Xcode Run, no `build.sh open`). The optional live pass -- ApogeeKit added by git URL to a scratch app driving `apogee-dev` -- is the user's.
- **Not run:** `build.sh test` whole (it runs `RealBinaryTests`) and CI's rows, which wait for a push.

### 2026-12-08 — `maintaining-apogeekit` (backlog item 7e): the package's law, written and held

**Why.** [7d](#2026-12-08--apogeekit-swift-package-backlog-item-7d-the-client-core-as-a-swift-package) made the client core **ApogeeKit**, but nothing stopped it drifting: a public type renamed in a refactor of the app breaks every embedder while the app stays green, a UI import or a view-model helper can creep into it, and a convenience written in the app grows a second client core. The user's call, 2026-11-14: *"Make sure there is a task to update adrs / claude documentation about how to maintain this integration."* This is the package's half; the CLI's 60e is the harness's.

- [x] **[ADR 0005](../../adrs/darwin/apogeekit.md)**, "ApogeeKit is the one client core, and its public interface only grows" (`adrs/darwin/apogeekit.md`, in darwin's index; the GUI index's shared-series line names it): what the package holds and never holds, the Mac's own modules (`DataPreferences`, `BusinessDevice`, `BusinessServer`), the app depending on it, the additive interface with deprecation a release before removal, versioned with the protocol's schema date, and the per-change duties. It took 0005, the next free number; 8a (v0.2.5's then, v0.3.0's since 2026-12-09) now plans ADR 0006 (its ticket and the ROADMAP line renumbered, a Decision-log row on it).
- [x] **The layering check's package rules** (`LayeringCheck.swift`): with ApogeeKit referenced, a project framework below Presentation that is not one of `macOwnModules` fails by name and folder ("a module below Presentation is a target of ApogeeKit, the one client core"); a UI framework imported by a package module fails in the package's words, naming the file and the framework. 7d's rules -- placement, names, no dependency or plugin, one copy by folder and name, the per-module products, no listening call -- stand; `LayeringOnThisProjectTests` already required the project to reference the package by its local path.
- [x] **The public-interface check** (`PublicInterface.swift`, `PublicInterfaceTests`): `xcrun swift package dump-symbol-graph --skip-synthesized-members` at the root into `lib/src/darwin/build/apogeekit-interface/` (kept; about 12 s cold, seconds after), each public or open symbol a line -- module, kind, path, declaration without attributes, precise identifier -- with each public type's conformances but the compiler's inferred markers. Compared with the committed baseline `tests/architecture/layering/Fixtures/apogeekit-interface.txt` (2,725 symbols): a symbol gone fails, naming it and its file or module folder, unless marked `deprecated <release>` before `lib/release/VERSION` (then its line must go); a new symbol fails until the baseline has it; an unmarked deprecation, a stale mark, or a deprecation [ApogeeKit's changelog](#apogeekits-changelog) does not name, fails. Pinned on planted miniatures and on the real dump with `ReadRunner` renamed.
- [x] **The refresh** (`scripts/refresh-apogeekit-interface.sh`): compiles `PublicInterface.swift` beside `scripts/apogeekit-interface.swift` (one implementation for the check and the refresh), dumps, keeps each deprecation's first release, writes the baseline and prints each line added and dropped. Two cold runs wrote byte-identical baselines.
- [x] **The ADR index check** (`AdrIndexCheck.swift`, `AdrIndexTests`): `adrs/gui/` and `adrs/darwin/` (with its platform folders) each record listed in its folder's index under its number, every listed record present, each with its title, status line and four sections, no number used twice across the series.
- [x] **The docs**: the darwin `CLAUDE.md` (the section [ApogeeKit](CLAUDE.md#apogeekit), three checklist lines in Implementing a Feature, the map's ADR and tests rows), `DEVELOPER.md` (the tree, the kit's tests alone without the installed binary, ApogeeKit's law and the recipe [Adding to ApogeeKit's public interface](DEVELOPER.md#adding-to-apogeekits-public-interface), renames in two releases), [reference/darwin/apogeekit.md](../../reference/darwin/apogeekit.md) (What stays stable), the three lower layer cards, the ROADMAP, the indexes and the overview, CLI 60e's sibling links; and [ApogeeKit's changelog](#apogeekits-changelog), opened below.

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`s, taken as their answers.** The check compares against a committed baseline in the darwin suite; deprecation ships at least one release before a removal, said in the package's changelog section here.
- **A symbol-graph dump, not `swift-api-digester`** *(flagged)*: the default named api-digester first. SwiftPM's own `dump-symbol-graph` needs no hand-assembled module search paths, gives each symbol's precise identifier, declaration, file and deprecation as JSON, and runs the same in the test and the refresh. The default's fallback, taken first.
- **What makes a symbol the same** is its module, precise identifier and declaration with attributes left out: a property's identifier does not encode its type, so the declaration must count; attributes (`@MainActor`, `@discardableResult`) and the inferred marker conformances (`Copyable`, `Escapable`, `SendableMetatype`, `BitwiseCopyable`) are what a toolchain is likeliest to print differently.
- **The file is named, never compared**: a moved declaration is not a change to the interface.
- **The baseline is the macOS build's**; iOS's is that minus the `+macOS` files.
- **The Mac's own modules are a named list** in the check (`macOwnModules`), and adding one revises ADR 0005.
- **`lib/scripts/changed.sh` was not changed**: the check reads `lib/release/VERSION` (declared) and, for deprecations and the ADR indexes, docs outside `lib/src/darwin` (not declared), so a docs-only change to an ADR index is checked on the next darwin change, not its own PR.
- **The deprecation's changelog is enforced**: a marked symbol must be named in this file's changelog section as `` `Module.Path` ``.
- **Tests were seen red where the code existed**: the two layering tests and the on-this-package interface test failed before their code and baseline; the new check types were written beside their tests.

**Verified.**
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,306 of 1,306** (18 new: 9 public-interface check, 2 on this package, 6 ADR index, 1 layering) by the result bundle's `totalTestCount`, and the kit's (`-scheme ApogeeKit-Package`, the same skip): **418 of 418** -- together **1,724**, none skipped.
- **`build.sh build`**: the Release `Apogee.app` 0.2.4 built, signed ad hoc and verified, its icon checked.
- The ArchitectureLayeringTests bundle alone: 121 of 121, the dump run from inside `xcodebuild test`.

**Not verified.**
- **The real-binary pass was skipped** (`RealBinaryTests` drives the installed binary, which this run may not run); **the app was not launched** (nothing here draws).
- **CI's toolchain**: the baseline was written with Swift 6.4.2 (Xcode 27.2). If the `xcode-27` image's Swift prints a declaration differently, the check fails there until the baseline is refreshed on that toolchain; attributes and inferred markers were left out to make that unlikely.
- **No deprecation has been through a release**: the two-release path is proven on planted baselines only.

## Milestone J — The server window

**Goal.** Track 10 (opened 2026-11-14 from the admin-mode and people spike): on the Mac that serves, a separate **Apogee Server** window drives the local CLI over pipes, never the port, and administers the person's own server -- its status and service, the devices and apps paired to it, what they are doing, what changed, and the people who use it. It is drawn first in the design app (10a), then built (10b) and given its People place (10c).

### 2026-12-07 — `design-the-server-window` (backlog item 10a): the Apogee Server window drawn before it is built

**Why.** The Mac that runs the person's Apogee server had no admin surface, and nothing of one was drawn (A9). The CLI's tracks 62 and 63 (v0.2.4) gave the words: `serve status`, reload, `serve.*` config, the background service, activity, the audit log, remote administering, the local admin reads, and people with their access and usage. This item draws the whole window in the design app, every part against the CLI words it maps to, so 10b and 10c build from boards that already exist. Its design record is [design 10a](../design/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built).

- [x] **The `server` module** (`lib/design/prototype/source/presentation/server/`, 10b's `PresentationServer` drawn first): `ServerWindowViewModel` over the `ReadRunner` and the clock, `ServerKeys` (⌘1–⌘6 in the window, ⌥⌘S from the Apogee menu), the window, its six places (Server, Devices, Apps, Activity, Audit, People), the pairing, scope and member sheets, the confirms, and the Apogee menu drawn on a Mac that serves and one that doesn't. `business/reads/Server.ts` types the documents. Every view has its preview (25 exports); 32 new unit tests (14 reads, 18 view-model).
- [x] **Thirteen presets**, `server:menu` … `server:older`, each opening the window at its state over the stand-in CLI (`app/Previews/Presets.ts`, `AppViewModel.applyStart`), and thirteen gallery entries keyed by them, `noOldBoard: true`, titled `Server · <state>`, on a new Build row headed "Screens — the server window, on the Mac that serves".
- [x] **The documents it reads**: 21 hand-made files in the CLI's shapes from 62a–63c's records (`*-handmade*`, plus the empty `*-none` reads and `config-get-serve.json`), with made-up names (`studio.local`, `192.168.1.20`, "Sam’s laptop"); no recording, since a real `serve` would need a listener and a service.
- [x] **The Build pages**: the contract's SERVER WINDOW part (14 rows, 12 ready, 2 the app's own), gaps G33–G42 each naming the CLI item that closed it and the fallback drawn against an older apogee, and five decisions; the layout page's second window (regions, sizes, states) and its two key rows; Settings › Keyboard's ⌥⌘S line; two native-control rows (a `Window` scene, `CIQRCodeGenerator`); the processes page's launchd starting `apogee serve` outside the app's children, the window on pipes beside the harness window, nothing from the app to the port.
- [x] **The rules held, in tests**: no code or secret outside the pairing sheet (and no `apogee_pair` anywhere drawn), metadata only with the honesty line on Activity, Audit and People, billed backends marked, the word "role" absent from the module.

Decisions taken (2026-12-07), each for veto:
- **The item's `[default]`s, taken as stated:** drawn in the design app as one module shown by the `server…` presets; the way in "Apogee Server…" on ⌥⌘S, present only when the local CLI says this Mac serves; ⌘1–⌘6 the window's own keys; the place names Server, Devices, Apps, Activity, Audit and People, members "people" with their "access", never "role"; Server's status, service and restart-pending; Devices with pending pairings and the pair sheet (code, QR, addresses, port, pin, expiry); Apps with each scope beside what it asked for and Grant what it asked; Activity's metadata and billed marks; Audit newest first, filtered, 90 days, read-only; People with the owner first and members by preset (Full, Family, Limited), a member's page with their limit; no new color token; `server:older` drawing each place's fallback from the CLI's own refusal.
- **The gaps are recorded Closed** *(supersedes a default)*: the "when" chips were to name v0.2.4, but every closing item (59a and 59f in 0.2.3; 62a–62h and 63a–63g in 0.2.4) had shipped by now, so G33–G42 are Closed, each note naming its item and the older-apogee fallback; `GapWhen` gained no value.
- **⌥⌘S is listed, not bound, in the harness**: the design app has one browser window, so the key opens the window only by its presets; Settings › Keyboard and the layout page list it.
- **The QR is a labelled frame**, "QR code drawn by the Mac", with the payload never shown; the app draws it with `CIQRCodeGenerator` (the native-controls row).
- **The pairing still frame shows waiting**, turning paired after five clock ticks in the view-model test.
- **`server:older` draws every place's fallback** in the Server place, once each, so one frame shows them all.
- **No new icons or tokens**: the shell's icons and `status.*`/`model.api` are reused.
- **The processes page grew** to 1,232 px with a side-by-side link (launchd to `apogee serve`).
- **Parity's `noOldSide`** *(flagged)*: pairs whose preset the old prototype cannot draw are skipped -- the thirteen `server…` presets and 7a's seven `settings:connections`/`pair-*` presets, whose old side drew support.js's error box and stopped every run.
- **Parity's debts left as they were** *(flagged)*: the run reports differences from 7a (the Connections button on every Settings pane, the on-server presets) and GUI M22 (the with-a-note presets, two contract rows) that no verdict classes and that were already there before 10a; 10a classes only its own.

**Verified.** See [design 10a](../design/MILESTONES.md#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built)'s record for the gate and parity totals. `lib/src/darwin` is unchanged, so the app's gate was not run.

**Not done.**
- **The app was not launched**; the window is not built (10b) and People is not built (10c).
- **Contrast** was checked by eye in Graphite Dark and Graphite Light screenshots and through the tokens, not measured per frame.

### 2026-12-08 — `server-window-and-server-place` (backlog item 10b): the Apogee Server window, its way in, and Server

**Why.** The Mac that runs the person's Apogee server had nowhere in the app to administer it: the app's windows were the harness's, its keys were spent, and `serve` was carved out whole (the admin-mode spike, 2026-11-14). 10a drew the window; this, the first of the three parts 10b was split into on 2026-12-08 (the user's call), builds it with its first place. Devices and Apps are 10d, Activity and Audit 10e.

- [x] **`BusinessServer`** (`source/business/server/`, a project framework target as `BusinessDevice` is, linking the kit's `InfrastructureProcess`, `DataProtocol` and `BusinessReads`): `ServeStatus` (62a's document, with 62b's drift and last reload), `ServeService` (62d), `ServeSettings` and `ServeKey` (62c), `ServerVerbs` (every argv the window runs), and `ServerOffer`, `ServerReader` and `ServerRead` -- whether this Mac serves, and an older binary's exit-109 refusal kept apart from a failure.
- [x] **`PresentationServer`** (`source/presentation/server/`, its own shared scheme): `ServerPlace` and `ServerKeyMap` (the window's own route, Server on ⌘1, the way in "Apogee Server…" on ⌥⌘S), `ServerWindowViewModel` (the reads over this Mac's binary, a 2 s poll only while open and visible, `serve`'s verbs asked once per binary, every change queued and read back, Stop, Restart and Remove asked first), `ServerFaces` (10a's words and fallback lines), `ServerWindowView`, `ServerPlaceView`, `ServerCommands`; previews for running, stopped, a change waiting for a restart, an older apogee, and the offer gone while open, over the recorded documents.
- [x] **The app** (`PresentationApp`): the third scene, `Window("Apogee Server", id: "server")`, never opened at launch nor restored, the one-window comment revised (the rule is about sessions); `AppViewModel.server` over its own `ReadRunner` on `ProcessSpawner`, never the router; the offer read after the launch's own reads, on becoming active and after each command; `Preferences.serverRoute`; `WindowCommands` routing the menus by the key window; `Termination` letting a server change finish and stopping nothing of the server.
- [x] **The keys**: `ShellCommands(active:)` and `KeyMap.live(_:active:)` -- the harness's keys off while the server window is key, so ⌘1 moves one window's place, never the other's; `KeyMap.reference` ends with 10a's ⌥⌘S line (24).
- [x] **Parity below the top level** ([ADR 0003](../../adrs/gui/parity.md), amended): `serve status`, `serve reload` and `serve service` are `PresentationServer` screens, `serve activity` queued for 10e, bare `serve` refused exactly as the CLI's exec line refuses it (`Refusal.exact`); `scripts/refresh-parity-fixture.sh` also records `command-verbs.txt`, held by `violations(verbs:)`. The census: 27 screens, 1 gap, 7 console, 5 carve-outs, 5 plumbing.
- [x] **The layering check**: `pipesOnly` -- the window's modules never depend on or import `BusinessConnections` or `InfrastructureConnection`, nor name `Network`, `URLSession` or a listening call -- pinned on the planted miniature; both modules on their layer cards.
- [x] **`scripts/refresh-server-fixtures.sh`** records the window's documents from the built binary in a throwaway home on the mock, `serve --bind 127.0.0.1 --port 0` killed after, the service through a stub `APOGEE_LAUNCHCTL`; it never runs `launchctl`.

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`s, taken as stated:** a single `Window`; the offer read at launch after the harness's reads, on becoming active and after each command, the window staying open and saying so when the offer goes, nothing said against an older binary; what `serve` offers asked from `__complete serve ""` once per binary identity (path and `BinaryFingerprint`); one Presentation module for the window's chrome; `BusinessServer` outside ApogeeKit; keys by `focusedSceneValue`; the place in view polled every 2 s only while the window is visible; changes queued, never dropped; the title "Apogee Server", the subtitle the binary's version line; the window's commands never in the console's history; the sidebar the places built.
- **The offer reads as far as it must** *(flagged)*: `serve status` first; only when it shows no server, `serve service status`; only when no service is installed, `config get serve`. On a Mac that does not serve that is three local reads after the launch's, not the one the item's anti-goal sentence names; each creates nothing, and against an older binary the first refusal ends it -- one read.
- **The window's runs are `ReadRunner`'s reads and commands**, not the jobs core: each verb is short and ends, so nothing is supervised, nothing lands in the console's history, and quit waits only for a change in flight, within its backstop.
- **The window's binary**: the library's own on This Mac; while the harness works over a server, `BinaryDiscovery` on the build's channel, found again only when its file changes.
- **`serve activity` is a queued verb row** (10e): an exact refusal lets only classified verbs through, so every verb of a split family is classified.
- **The service-installed documents and the older refusal are hand-made** (`-handmade`): recording an installed service would install one, and the CLI's 62d tests keep no recorded installed document; the absent service was recorded through the stub.
- **The confirms say "Anything connected now is dropped."** until 10e's Activity read gives 62e's count.
- **A setting's line is read from the status after it**: applied now, needs a restart (with the CLI's why), held by a flag, or -- where the binary has no drift -- applies when the server restarts; nothing running, when it starts.
- **`SessionCommands` keeps its keys while the server window is key** (⌘N and the rest collide with none of the window's); only the shell's -- the places, the sidebar, the monitor and the console -- step aside.
- **`server:menu` has no preview**: it is a menu item, a `Commands` body, not a view; `ServerOfferAtLaunchTests` and `ServerWindowTests.offer` hold it.

**Verified.**
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,221 of 1,221** by the result bundle's `totalTestCount` (52 new: 13 `BusinessServerTests`, 26 `PresentationServerTests`, 6 app, 5 shell, 1 preferences, 1 layering), and the kit's (`-scheme ApogeeKit-Package`, the same skip): **418 of 418** -- together **1,639**, none skipped.
- **`build.sh build`**: the Release app built, signed ad hoc and its signature verified, `BusinessServer.framework` and `PresentationServer.framework` embedded; no compiler warning in either build.
- **The fixtures**: `refresh-server-fixtures.sh` ran clean on `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i` with a scratch `HOME` and `APOGEE_HOME`, no server left behind; `refresh-parity-fixture.sh` on the same binary left `command-words.txt` unchanged and wrote the four `serve` verbs.

**Not verified.**
- **The real-binary pass was skipped** (`RealBinaryTests` drives the installed binary).
- **The app was not launched**: the window, its keys, the occlusion watcher and the menu item were not seen drawn or pressed; the previews were not rendered.
- **No real launchd**: install, start, stop, restart and remove were proved against a scripted runner only; the window's locate over a server connection (discovery on the channel) is not exercised by a test, since it would run an installed binary.

**CI fix (2026-12-08).** PR #15's `build darwin` failed `ServerOfferAtLaunchTests/doesNotServe()`: two launches' harness reads differed by `auth list` and `config get models.default_video` changing places. Video's `connect` started its models read in a task of its own that nobody awaited, so on a slow runner its two reads landed among Settings' and could even land after the offer's read. `VideoViewModel.connect` now returns that read's task, and `AppViewModel.connectPlaces` awaits it, so every place's launch reads finish before the launch does and the offer is read after all of them. New case: `slowLaunchReadBeforeTheOffer`, which fails on the old code every time.

### 2026-12-08 — `server-window-devices-and-apps` (backlog item 10d): Devices and Apps in the Apogee Server window

**Why.** The Mac that serves had no screen for the devices and apps paired to its server: `devices` and `apps` were typed at the console, and their `pair` verbs refused there, so a device could be paired only at a prompt. This, the second of the three parts 10b was split into (2026-12-08, the user's call), builds the window's Devices and Apps as [10a](#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew them and makes `devices` and `apps` screens of the window.

- [x] **`BusinessServer`**: `PairedDevices` types `devices list` (`PairedDevice`, with 62g's `admin`, its app rows grouped by device), `apps list` (`PairedApp`: its `AppScope` by part, what it asked for, what it asks beyond) and `devices pending` (`PendingPairing`, never a code); `PairingTicket` is `devices pair --output-format json`'s offer, not `Codable`, its description, debug description and mirror withholding the code. `ServerReader` gains `devices()`, `apps()`, `pending()` and `pair()` -- which drops the document the code came in -- and `ServerVerbs` every Devices and Apps change, each name after `--`.
- [x] **`PresentationServer`**: `ServerPlace` gains Devices (⌘2) and Apps (⌘3). `DevicesViewModel` and `AppsViewModel` hold the rows, Pair…, Rename…, Revoke… (asked first, a device's naming its apps), 62g's mark (on asked first, off at once), a waiting code's Cancel and each scope in plain words; each control is drawn only where `__complete devices ""` or `__complete apps ""` offers its verb, else its fallback line naming the release. `PairingViewModel` is the one place a code lives, for the sheet's life: `devices pair`, then `devices pending` every second until the code is redeemed, ends or expires, a code still waiting withdrawn when the sheet closes. `ScopeEditorViewModel` adds and removes an app's items and grants what it asked for. `ServerConfirm` gains the revokes and the mark; `ServerSheet` the pairing, scope and rename sheets; the window's queue is generalized (`change(_:words:readBack:)`). `PairingQRCode` draws the payload with Core Image. Views: `DevicesView`, `AppsView`, `ServerSheets`; a preview per state over the recorded documents.
- [x] **Parity** ([ADR 0003](../../adrs/gui/parity.md), amended): `devices` and `apps` are `PresentationServer` screens, `remote: .onServer` kept; `devices pair` and `apps pair` stay refused at the console. The census: 29 screens, 1 gap, 5 console, 5 carve-outs, 5 plumbing. 7a's default and 2026-11-30's parity entry are marked amended.
- [x] **Names** (GUI M23): `ServerNamesTests` holds every Devices and Apps line built with `-x`, `-h` and `--graph` to the binary's verdicts (36 rows added to `argv-name-verdicts.txt`). It found `apps scope --allow` and `--deny` eating a `--`; both are now `Argv.endOfOptionsEaters` (four rows added to `argv-end-of-options-verdicts.txt`).
- [x] **`scripts/refresh-server-fixtures.sh`** records the Devices and Apps documents too, over a world it pairs by token in a throwaway home; an offer's code and secret are rewritten to a placeholder and its addresses to documentation addresses as it is recorded (`tests/business/server/Fixtures/README.md`).

Decisions taken (2026-12-08), each for veto:
- **The item's `[default]`, taken as stated:** the pairing sheet reads `devices pending` every second while open, up to the CLI's expiry.
- **Closing the pairing sheet withdraws a code still waiting** *(flagged)* with `devices pending cancel`, and a code minted after the sheet closed is withdrawn at once: nobody can see it again.
- **Only devices pair from the window** *(flagged)*: 10a draws no app pairing sheet and `apps pair` can print a token; an app pairs at a prompt, as Apps' empty line says.
- **The mark: on asked first, off at once** *(flagged)*; a binary without 62g says a fallback line in 10a's manner naming apogee 0.2.4.
- **A pairing ends as paired on `redeemed` or `paired`**: the CLI says the first, 10a's board the second.
- **`apps scope --allow|--deny` put `--output-format text`** -- the verb's default -- between the item and `--`: each option collects several items and eats a `--` directly after it (exit 106, recorded).
- **Hand-made fixtures** (`-handmade`): a redeemed pairing and an app asking beyond its scope, since recording either needs a device to redeem a code.
- **The re-recorded name verdicts keep their committed rows**: refreshing on today's build tree reworded 36 older rows (none a parse refusal); only the 36 new rows were taken.

**Verified.**
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,266 of 1,266** (45 new) by the result bundle's `totalTestCount`, and the kit's (`-scheme ApogeeKit-Package`, the same skip): **418 of 418** -- together **1,684**, none skipped.
- **`build.sh build`**: the Release app built, signed ad hoc and its signature verified; no compiler warning.
- **The secrets**: after the sheet closes, no dump of the window's view-models holds the code; no fixture or preview holds anything but the placeholder; the server modules have no logger, print or `UserDefaults`; the QR drawn decodes (`CIDetector`) back to the payload.
- **The fixtures**: `refresh-server-fixtures.sh` ran clean on `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i` with a scratch `HOME` and `APOGEE_HOME`, no server left behind; `refresh-argv-name-verdicts.sh` on the same binary, in a sandbox.

**Not verified.**
- **The real-binary pass was skipped** (`RealBinaryTests` drives the installed binary).
- **The app was not launched**: the places, the sheets and the QR were not seen drawn, and the previews were not rendered.
- **No real redemption**: a device redeeming a code was not driven; the redeemed state is a hand-made fixture.

### 2026-12-08 — `server-window-activity-and-audit` (backlog item 10e): Activity and Audit in the Apogee Server window

**Why.** The Mac that serves had no screen for what its server is doing or what changed on it: the CLI's 62e (`serve activity`) and 62f (`audit list`) were read only at a prompt -- `serve activity` a gap queued for this item, `audit` a console row. This, the third of the three parts 10b was split into (2026-12-08, the user's call), builds the window's Activity and Audit as [10a](#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew them, and completes the window but its People place (10c).

- [x] **`BusinessServer`**: `ServeActivity` types `serve activity --output-format json` (`ActivityRow` -- its key, kind, name, `revoked`, addresses, `connected`, in flight (`Call`, with a queued request's place), live sessions, requests by outcome, use per backend with the server's estimate kept apart from the reported tokens (`BackendUse`), tools by name, and `anonymous (others)`'s `folded`), and reads the list the CLI prints for an install with several servers as one; `AuditLog` types `audit list` (`AuditEntry`, `AuditActor` with 63a's person, the keep, the oldest and newest day, `skipped`, `truncated`), with `AuditFilter` over `AuditWho` (the CLI's `--actor`) and `AuditKind` (its `--door`). `ServerVerbs.activity` and `ServerVerbs.audit(_:)`, built by `Argv.line`; `ServerReader.activity()` and `audit(_:)`. Neither type has a field for a message, an answer, an argument or a secret.
- [x] **`PresentationServer`**: `ServerPlace` gains Activity (⌘4) and Audit (⌘5). `ActivityViewModel` -- the honesty line, every credential connected first in 10a's words (Device, App, This Mac for the admin token, Unpaired by its address), what each is running (a live session's backend, turns and state; a request running, waiting or queued with its place -- a machine-session link left out, as 10a draws it), requests by outcome, use per backend with an estimate said "about …, estimated"; nobody yet; no server running in the CLI's words; the fallback where `__complete serve ""` lacks `activity`, nothing run. `AuditViewModel` -- newest first as the CLI lists them, when, who (You, at this Mac; Device …; App …; The admin token; an unadmitted caller by its peer), what (the action and its targets, a collapsed flood's count) and how it ended, a refusal in the warning tone; filtered by who (Everyone, This Mac, Devices, Apps) and by kind (Everything, At a prompt, Administering, Answers, Sessions, Commands), each the CLI's own flag, a reply for a filter no longer chosen dropped; what the log keeps; where the list stops (`truncated`, `skipped`); read-only. Both are read as the place in view, every two seconds while the window is visible (`ServerWindowViewModel.pollInterval`). Stop, Restart and Remove now name who is connected from Activity's read, made as the question is asked -- "2 connected now are dropped: …", "Nothing is connected now." -- and still say "Anything connected now is dropped." until a read lands. `ServerTime` reads the audit's milliseconds. Views: `ActivityView` (with `HonestyLine`), `AuditView`; a preview per state over the recorded documents.
- [x] **Parity** ([ADR 0003](../../adrs/gui/parity.md), amended): `serve activity` and `audit` are `PresentationServer` screens, their remote meanings kept (`notRemote`, `onServer`); the console still runs both; bare `serve` still refused. The census: 31 screens, no gap, 4 console, 5 carve-outs, 5 plumbing. The parity fixture, refreshed from the build tree's binary, is unchanged.
- [x] **`scripts/refresh-server-fixtures.sh`** records `serve activity` with no server (`serve-activity-none.err`) and while one runs -- after the paired phone asked for two answers and a caller with no token was refused, over loopback with `curl`, the device's token held in a variable alone -- and `audit list`, all and the devices' alone; an audit entry's local `user` is written `someone`. Hand-made: a busy activity (an app queued, a device answering with a session, a revoked device, the folded anonymous) and an idle one.

Decisions taken (2026-12-08), each for veto:
- **The item's consumed decisions, taken as stated:** 62e's and 62f's documents in their words; 10a's look, keys (⌘4, ⌘5), honesty line and fallback lines; 7c's remote meanings; 10b's polling (the place in view, every 2 s, only while visible).
- **"By kind" is the act's door** *(flagged)*: 10a drew only the Who filter; the ticket asks for kind too, and the CLI's own `--door` is the kind of act it records. The `task` door is declared and not yet written by the CLI, so not offered.
- **The filters are the CLI's flags, not a filter over the read** *(flagged)*: `--actor` and `--door`, so the 200 newest listed are the newest that match.
- **No billed marks yet** *(flagged)*: 10a marks a billed backend from 63c's `usage`, which is 10c's read; Activity and Audit read nothing else. 10c can add the mark.
- **Tools by name are typed, not drawn**: 10a draws no tools line.
- **The confirms' count leaves out the admin token's row**: this window's own reads keep it connected; an unpaired caller is named by its address.
- **Several servers on one install** are read as one activity, every row, since the earliest start; such a list over 4 KiB is said as not one document (`ReadRunner` keeps 4 KiB of what does not decode).
- **Audit is polled with the place in view**, as 10b's default polls every place; the CLI's read of the day files is local and bounded.
- **The recorded fixtures 10b and 10d keep their committed rows**: a refresh rewrote their times and ids; only this part's new documents were taken.

**Verified.**
- **Red first**: the business suite failed to compile without `ServeActivity` and `AuditLog`; two mutations -- the audit's stale-reply guard removed, the confirms' count dropped -- each failed their test (`AuditTests/filters`, `ActivityTests/confirmsCount`) and were restored.
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,288 of 1,288** (22 new: 9 `BusinessServerTests`, 12 `PresentationServerTests`, 1 shell) by the result bundle's `totalTestCount`, and the kit's (`-scheme ApogeeKit-Package`, the same skip): **418 of 418** -- together **1,706**, none skipped. The first run failed one older test, `ServerOfferAtLaunchTests/route`, which used `activity` as its not-yet-built place; it and the window's own route test now use `people` (10c), and the rerun passed.
- **`build.sh build`**: the Release app built, signed ad hoc and its signature verified; no compiler warning in either build.
- **The fixtures**: `refresh-server-fixtures.sh` ran clean on `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i` with a scratch `HOME` and `TMPDIR`, no server left behind; no fixture holds a token, a prompt or the recording account.

**Not verified.**
- **The real-binary pass was skipped** (`RealBinaryTests` drives the installed binary, which this run may not run).
- **The app was not launched**: Activity, Audit, their filters and the confirms' count were not seen drawn, and the previews were not rendered.
- **A busy server** (a queued request, a live session, a revoked device, several servers on one install) is a hand-made document, not a recording.

### 2026-12-08 — `server-window-people` (backlog item 10c): People in the Apogee Server window

**Why.** The CLI's track 63 gave a server people -- an owner and members, each with an access, a household key granted with a limit, use counted per person -- but the Mac that serves could manage them only at a prompt (`people` and `usage` were console rows). This, the last of track 10, builds the window's People place as [10a](#2026-12-07--design-the-server-window-backlog-item-10a-the-apogee-server-window-drawn-before-it-is-built) drew it, over 10d's Devices and Apps and the CLI's 63h dry run, and completes the window.

- [x] **`BusinessServer`** (`People.swift`, `PeopleVerbs.swift`): `People` types `people list` (`Person` -- id, preset, `edited`, access as `AppScope` (`nil` for the owner), `keeps`, devices, apps, 63c's `cloud` (`nil` before it) and `PersonLimit`, 63f's `PersonKept`, 63a's drift as `presetAdds`); `PersonPreview` 63h's dry run (`words`, `disk`, `changed`); `UsageReport` `usage` (`PersonUsage` with the limit, `remaining`, `over`; `BackendUsage` with `metered`); `StoredKeys` `auth list` (providers and dates, never a key); `PersonGrants` `people grants` (tool names, a count of websites); `ToolPermissions` the `allow`s of `config get permissions`; `TaskLimitKey` the four `tasks.*` keys, read by `config get` as text. `AccessChange` is one `people access` line, `PeopleVerbs` every line People runs, each name after `--`; `ServerReader` gains the reads, `pair(for:)` among them; `PairedApp` gains 63a's `beyond`. None of these types has a field for anything a member said.
- [x] **`BusinessReads`** (ApogeeKit): `Argv.endOfOptionsEaters` learns that `people add`'s `--allow` and `--deny` and `people access`'s `--allow`, `--deny` and `--cloud` eat a `--` (exit 106), recorded from the build tree's binary (10 rows in `argv-end-of-options-verdicts.txt`). A value change; the public interface is unchanged.
- [x] **`PresentationServer`**: `ServerPlace` gains People (⌘6). `PeopleViewModel` -- the owner first ("Owner · this Mac's account", Rename and no Remove), then each member with their preset ("Family, edited"), devices and apps, this period's use against their limit from `usage`, billed marked, and 63a's drift note with its `--preset` button; the honesty line; the empty line; 10b's fallback line against a binary without `people`. A member's page in 10a's six parts: access part by part; the standing answers beside the tools everyone may use, forgotten asked first; their devices and apps, an app's scope beyond their access struck through; the stored keys and the household key's grant and limit, revoked asked first; use by backend over a day, a week or a month, estimates said; what is kept as counts and the collections handed out, a guest's "Nothing kept"; the task limits, set by `config set` and read back. Each part the binary lacks is one line naming the release. `AddPersonViewModel` shows `people add --dry-run`'s words and disk sentence before Add writes, then opens the page; `AccessEditorViewModel` makes toggles one `people access` with every `--allow` and `--deny`, previewed (a reply for a change since made dropped), a metered backend refused in the CLI's words, narrowing saying what it closes now from Activity's rows; `KeyGrantViewModel` grants with `--cloud` and `--limit`, previewed, and adds a key by `auth add --stdin`, the field cleared before it is sent. Remove names every device and app it revokes; Rename renames the owner by `owner`; Pair a device for them opens 10d's sheet `--for` them; an app's scope editor says its person's access as its ceiling and what it holds beyond. Activity marks a metered backend's use billed from `usage`, read once. The window's one change queue now hands back the command's outcome and takes standard input. Views: `PeopleView`, `MemberPage`, `PeopleSheets`; previews for the owner alone, a household, a team of eight, an older binary, a failure, each member's page, bob at his limit, a page against a binary without grants or task limits, and each sheet, over `Previews/PeopleDocuments.swift`.
- [x] **Parity** ([ADR 0003](../../adrs/gui/parity.md)): `people` and `usage` are `PresentationServer` screens, their remote meaning kept (`onServer`); the console still runs both. The census: 33 screens, no gap, 2 console, 5 carve-outs, 5 plumbing. The parity fixture, refreshed from the build tree's binary, is unchanged.
- [x] **`scripts/refresh-server-fixtures.sh`** records a household (the Fixtures `README.md`): bob, carol, dave and erin added -- bob previewed first --, three `people access` refusals and a widening previewed, bob's phone and app paired `--for` him, the household key granted with a limit, his metered use over loopback by `curl` (the token in a variable alone) for `usage` and at his limit, the task limits, a removal; an unknown word's refusal as the older binary's. The standing answers are hand-made.

Decisions taken (2026-12-08), each for veto:
- **The ticket's `[default]` answers, taken as stated**: the list's order and rows, the page's six parts, the access editor, the household key's sheet, Usage, Add, Rename and Remove, the guest, one UI for a household and a team; the plain words from the CLI's `--dry-run` (63h) from the start.
- **The typed reads live in `BusinessServer`, not ApogeeKit** *(flagged)*: as 10d's and 10e's do -- the Mac that serves' own -- so the kit's interface does not grow.
- **Undrawn states built without drawing them first** *(flagged, against the design's law)*: 10a's boards draw the list and a member's page; the add sheet, the access editor, the household key's sheet, the per-backend use, the standing answers and the task limits were built in 10a's vocabulary without a preset in the design app. A design follow-up should draw them.
- **Remove is a confirmation dialog** naming the devices and apps it revokes and saying "their saved data stays on this Mac" where the binary says nothing more, not a sheet of its own.
- **An app is not paired for a member from the window** *(flagged)*: 10d offers only device pairing (an app's pairing is a live credential said once at a prompt); a member's app is paired at the server Mac's prompt with `apps pair --for`, and its scope editor is capped at their access.
- **No chat or task counts** *(flagged)*: the CLI reports what is kept (63f's counts) but no count of a member's chats or tasks (63b), so the page says so in one line rather than adding anything up.
- **The task limits are read key by key** (`config get tasks.<key>`, text): `config get tasks` is refused by the binary; a key it lacks is the older line.
- **`config get permissions` is read** so a standing answer for a tool everyone may use says so (63d).
- **Activity's billed marks** come from `usage`, read once when Activity opens, its metered backends marked " · billed" (10e left the mark to this item).
- **An access change is written in text and an add in JSON**: the text says when the change applies; the JSON gives the new person's words.
- **`people-older.err` is an unknown word's refusal**, recorded and written as `people`, since no older binary may be run here.
- **`PeopleVerbs.personGrants`**, not `grants`: the layering check's argv rule reads every public name built by `Argv.line` across the tree, and `grants` collided with a set of the same name in Tasks.

**Verified.**
- **The gate** (`xcodebuild … -scheme Apogee -configuration Debug test -skip-testing:BusinessSessionTests/RealBinaryTests`): **1,342 of 1,342** by the result bundle's `totalTestCount`, and the kit's (`-scheme ApogeeKit-Package`, the same skip): **418 of 418** -- together **1,760**, none skipped. New: `BusinessServerTests/PeopleTests` (11), `PresentationServerTests` -- `PeopleViewModelTests` (23) and `PeopleNamesTests` (2) --, and the parity census; the tests that held People unbuilt (the window's route and keys, Activity's and Devices' local-only lists, the app's remembered route) now hold it built.
- **Mutations**: the key left in the grant sheet after it is sent, and the access editor's stale-reply guard removed, each failed their test and were restored. (The tests were written after the code, so these stand in for red first.)
- **Every People line with `-x`, `-h` and `--graph`** -- 33 lines -- recorded by `refresh-argv-name-verdicts.sh` on the build tree's binary: each reaches its verb, none the parser's refusal; only the new rows were kept.
- **`build.sh build`**: the Release app built, signed ad hoc and its signature verified.
- **The fixtures**: `refresh-server-fixtures.sh` ran clean on `lib/src/cli/build/macos-arm64/source/apogee` (0.2.4) under `env -i` with a scratch `HOME`; the dummy key appears in no fixture; the earlier fixtures keep their committed rows.

**Not verified.**
- **The real-binary pass was skipped** (`RealBinaryTests` drives the installed binary, which this run may not run).
- **The app was not launched**: People, its page and sheets were not seen drawn, and the previews were not rendered.
- **The optional live pass** (a test member added, paired, narrowed and removed against `apogee-dev serve`) was not run.
- **A standing answer** is a hand-made document, not a recording.

## ApogeeKit's changelog

What changed in ApogeeKit's public interface, release by release ([ADR 0005](../../adrs/darwin/apogeekit.md)): every deprecation the release it ships, named as `` `Module.Path` `` (the public-interface check fails a deprecated symbol not named here), and every removal the release it lands. Additions are the baseline's diff (`lib/src/darwin/tests/architecture/layering/Fixtures/apogeekit-interface.txt`) and are not listed.

- **0.2.4** (7d, 7e): the package's first release, 2,725 public symbols, `ApogeeKit.schema` 2026-12-05. Nothing deprecated, nothing removed.
