# ADR 0005 — ApogeeKit is the one client core, and its public interface only grows

**Status:** Accepted · **Date:** 2026-12-08

**Scope.** The Apple apps' Swift code (`lib/src/darwin`) and the package at the repository root, `Package.swift`. A Linux or Windows app's client core, when one is built, gets its own record.

## Context

The 2026-11-14 spike measured the Mac app's client core (its W6): the layers below Presentation were 8 modules, 56 files and about 8,300 lines, none importing a UI framework, and there was no `Package.swift`. Another app could not depend on Apogee's protocol, transports, sessions and reads without copying them. The user's call that day: Apogee ships a Swift package other apps embed, and the Mac app depends on it too. [7d](../../assistant/darwin/MILESTONES.md#2026-12-08--apogeekit-swift-package-backlog-item-7d-the-client-core-as-a-swift-package) built it on 2026-12-08: **ApogeeKit**, eleven modules over the app's folders, which the app links one product per module and other apps take whole ([reference/darwin/apogeekit.md](../../reference/darwin/apogeekit.md)).

Once the package exists, three things can drift without anyone noticing:

- **What it publishes.** A public type renamed in a refactor of the Mac app breaks every outside app that depends on it, while the app's own build and tests stay green.
- **What lives in it.** A Business change that imports SwiftUI, or a view-model helper that drifts into the package, makes it depend on a UI framework, which an embedding app should never take.
- **Whether it is the only copy.** A convenience written in the app instead of the package grows a second client core: the drift the GUI's machine-mode-client rule exists to prevent.

The user's call, 2026-11-14: *"Make sure there is a task to update adrs / claude documentation about how to maintain this integration."* This record is the package's half (7e); the CLI's [60e](../../assistant/cli/MILESTONES.md#2026-12-08--maintaining-the-app-integration-backlog-item-60e-the-integrations-law-written-and-held) writes the integration's law on the harness side.

## Decision

### 1. What the package holds

- **ApogeeKit holds the client core**: every module below Presentation that is not the Mac's own -- the protocol, the transports (the child process and a paired server's connection), the sessions, the reads, the jobs, the media records, the connections. A module is a target of the root `Package.swift` building `lib/src/darwin/source/<layer>/<package>/`, named `<Layer><Package>`, with its test target at `tests/<layer>/<package>/`, one product of its own name, and a place in the umbrella product `ApogeeKit`.
- **It never holds** Presentation, any UI framework, or `DataPreferences` (the app's own settings; an embedder keeps its own). It depends on no package, and declares no plugin, binary target, `unsafeFlags` or `linkerSettings`. It never listens.
- **The Mac's own modules stay in the project**, and only these: `DataPreferences`; `BusinessDevice`, this Mac's files and shell offered to a server session (GUI 7b); and `BusinessServer`, the server window's reads of this Mac's own server (GUI 10b). A new module below Presentation is a package target unless it is the Mac's own in the same sense, and adding one to this list is a revision of this record.
- **The anti-goal holds**: nothing here makes the Mac app need a server. The child-process transport stays in the package for macOS.

### 2. The Mac app depends on it

The project references the package locally (`../../..`) and links one product per module it imports. The app never builds a second copy of a module the package holds, and a change below Presentation lands in the package, not beside it.

### 3. Its public interface only grows

The CLI's [ADR 0006](../cli/backwards-compatibility.md) applied to the package, as [CLI 60d's compatibility promise](../../reference/cli/apps.md#12-the-compatibility-promise) states it for apps:

- **Additive.** A public symbol is added; it is never removed, renamed, or given another declaration (another type, label or effect) in place. A changed member is a new member beside the old.
- **Deprecation first.** A removal or a rename ships its deprecation (`@available(*, deprecated, …)`, naming the replacement) at least one release before the removal. The deprecation is said in **ApogeeKit's changelog**, the section of the darwin [MILESTONES](../../assistant/darwin/MILESTONES.md#apogeekits-changelog), the release it ships.
- **Versioned with the protocol.** The package has no version of its own beyond Apogee's release. What it speaks is `ApogeeKit.schema`, the machine schema's date: a feature a binary lacks fails as `KitUnavailable`, naming the date it needs. A breaking change is a `protocol_version` 2 and a major release, never a quiet one.
- **The interface is the macOS build's**, as the symbol graph states it. The `+macOS` files compile out on iOS, so iOS sees a subset; nothing else differs by platform.

### 4. Each change carries its duty

- A capability the CLI adds for apps (CLI 60e's census) gets the package's support in the same release.
- An addition to the public interface updates the baseline in the same change; a deprecation marks it there.

## Consequences

- **An embedder can depend on a release tag** and trust that its code keeps compiling across releases, until a deprecation it was warned of a release earlier.
- **The interface is reviewed as a diff.** Every public addition shows up as lines added to the baseline, so a reviewer sees what the package newly promises.
- **The cost:**
  - a public change runs `scripts/refresh-apogeekit-interface.sh` and commits the baseline;
  - a rename is two releases' work: the new name and the old deprecated, then the old removed;
  - the layering check runs `swift package dump-symbol-graph`, about 12 seconds cold and seconds after, under `lib/src/darwin/build/apogeekit-interface/`.
- **Nothing in the public interface is free to tidy.** A type made public for the app's convenience is a promise; keep what an embedder does not need `internal` or `package`.

## Enforcement

In the darwin suite, each rule verified against a planted violation:

- **The layering check** (`lib/src/darwin/tests/architecture/layering/LayeringCheck.swift`, since 7d; this record's rules since 7e) reads the project and the package's manifest (`swift package dump-package`) and fails:
  - a package target outside `source/<layer>/<package>/`, misnamed, in Presentation, or `DataPreferences`; a dependency, plugin, binary target, `unsafeFlags` or `linkerSettings`; a module without its product or left out of the umbrella;
  - a UI framework imported in a package module, naming the file and the framework ("imports no UI framework, so an app embedding it takes none");
  - a folder built by both maps, a module that is a target of both, and -- since 7e -- a project framework below Presentation that is not the Mac's own (`macOwnModules`), naming it;
  - the app linking the umbrella, or not the products it needs; a listening call in a package source.
  `LayeringOnThisProjectTests` requires the project to reference the package, by its local path, once.
- **The public-interface check** (`PublicInterface.swift`, `PublicInterfaceTests`) dumps the package's symbol graphs (`swift package dump-symbol-graph`) and compares them with the committed baseline, `tests/architecture/layering/Fixtures/apogeekit-interface.txt`. A symbol gone from the package fails, naming the symbol and its file or module folder, unless the baseline marks it deprecated in an earlier release (`lib/release/VERSION`); a new one fails until the baseline has it; a deprecation the baseline does not mark, or that ApogeeKit's changelog does not name, fails. The baseline is written by `lib/src/darwin/scripts/refresh-apogeekit-interface.sh`, never by hand.
- **The ADR index check** (`AdrIndexCheck.swift`) holds this record, and every record of the GUI's series, to its index.

The rule also reaches the docs that new work follows:
- the GUI's [CLAUDE.md](../../assistant/darwin/CLAUDE.md#apogeekit): the section "ApogeeKit" and the checklist lines in Implementing a Feature;
- [DEVELOPER.md](../../assistant/darwin/DEVELOPER.md): building and testing the package alone, and the recipe "Adding to ApogeeKit's public interface";
- the Infrastructure, Data and Business layer cards' "Enforced by".
