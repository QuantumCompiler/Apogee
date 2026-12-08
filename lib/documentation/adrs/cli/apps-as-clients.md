# ADR 0013 — Every capability reaches an outside app through both doors, inside its scope

**Status:** Accepted · **Date:** 2026-12-08

**Scope.** The CLI's harness and its server, `lib/src/cli`. The client core other apps embed, ApogeeKit, has its own record, the darwin series' [ADR 0005](../darwin/apogeekit.md). This record extends [ADR 0002](mode-parity.md) (a change reaches every mode) and [ADR 0006](backwards-compatibility.md) (older versions keep working) to apps. It edits neither.

## Context

The apps-as-clients spike (2026-11-14) drove the branch binary as an outside app would, Taylor'd Portfolio first, and found the walls between an app and Apogee as its AI back end:

- **Nothing held a credential to anything** (its W1 and W2). The server's clients were the person's own devices, and a paired credential reached the whole harness.
- **An app could not ask what it may use** (W3). It learned by trying.
- **`response_format` was silently ignored** on the OpenAI plane (W4), and **an app's own tools were refused** ("client-side tools are not supported").
- **There was no package** to depend on (W6): the Mac app's client core had no `Package.swift`.
- **Nothing told an app builder** which door to pick, what they may reach or what stays stable (W7).

The user's calls that day: the **full harness**; **both doors**, the OpenAI-compatible one and Apogee's own protocol; a **scope per app**; a **Swift package** from the app's own code; standard function-calling on the OpenAI door; and the integration's upkeep written down: *"Make sure there is a task to update adrs / claude documentation about how to maintain this integration."*

Tracks 59 and 60 and darwin's track 7 built each piece:
- [59f](../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves): an app pairs like a device and is held to the scope the person approves, at every door;
- [59g](../../assistant/cli/MILESTONES.md#2026-11-30--capability-discovery-backlog-item-59g-an-app-asks-once-what-its-scope-lets-it-use): one capability document says what the caller may use;
- [59h](../../assistant/cli/MILESTONES.md#2026-11-30--structured-output-on-every-door-backlog-item-59h-every-door-holds-an-answer-to-a-schema-and-refuses-one-it-cannot): every door holds an answer to a schema, or refuses one it cannot;
- [60c](../../assistant/cli/MILESTONES.md#2026-12-05--app-tools-on-every-door-backlog-item-60c-an-apps-own-tools-on-every-door): an app's own tools on every door, which Apogee never runs;
- darwin [7d](../../assistant/darwin/MILESTONES.md#2026-12-08--apogeekit-swift-package-backlog-item-7d-the-client-core-as-a-swift-package): ApogeeKit;
- [60d](../../assistant/cli/MILESTONES.md#2026-12-08--building-an-app-on-apogee-backlog-item-60d-the-guide-for-app-builders-and-the-compatibility-promise): the guide for app builders, [reference/cli/apps.md](../../reference/cli/apps.md), and its compatibility promise.

Each built its part, but none made the integration a rule that later changes keep. A new verb, read, tool or backend kind added after v0.2.4 would compile and pass its own tests, yet never reach an outside app: no scope class would name it, discovery would not list it, one door would carry it and the other not, and the package would not know it. The repo's other standing laws have one shape: an ADR, a classification table, a test against the registered commands. The shell's is [ADR 0010](the-shell-is-a-mode.md) with `cli/tui_parity.cpp`, and the network door's is `cli/remote_parity.cpp`. This record gives the integration that shape.

## Decision

### 1. Every capability is classified for apps

A capability a person can use is classified for apps when it is added or changed, in the same change:

- **Its scope class** (59f): the part of an app's scope that grants it -- `backend:NAME`, `collection:NAME`, `tools:CLASS` (`client` for an app's own tools), `command:WORDS`, `task:goal|recipe:NAME|agent:NAME` -- or the reason it is withheld from every app (it decides who may do what, administers the server, or is refused at the network door).
- **Its discovery entry** (59g): what the capability document lists for a caller whose scope grants it, and leaves out, never lists as denied, for one whose scope does not.
- **Its doors**: the OpenAI plane and Apogee's protocol (stdio locally, the harness plane remotely). Both carry it, or the classification records why one does not. A command runs through the command door alone, since the OpenAI plane carries model calls only. A session reaches both.
- **Its support in ApogeeKit** (7d), in the same release, as darwin's ADR 0005 §4 holds it.

### 2. Every request is checked against the app's scope, at every door

An app's scope is applied by the one narrowing (`business/scope`) at each door: the OpenAI plane, the harness plane's sessions, the command door, served tasks and every tool registry. No door keeps its own idea of a scope. A scope never widens past the config, or past the app's person's access (63a).

### 3. What an app reads grows only by addition

Within `protocol_version` 1, both doors, the capability document, the structured-output contract and the tools served to an app grow only by addition. That is ADR 0006 restated for outside apps, as chapter 12 of the guide promises it. Nothing is removed or given another meaning in place. A breaking change is a `protocol_version` 2, with a dated revision and a migration. ApogeeKit's public interface follows the same rule under darwin's ADR 0005.

### 4. The integration is an add-on

Nothing in it may make the CLI or the Mac app need a server, a network or an account (the user's call, 2026-11-07). Standalone use, the CLI and the Mac app over pipes, never reads a scope.

### 5. One home per fact

- **The how** for integrators stays in the guide, [reference/cli/apps.md](../../reference/cli/apps.md).
- **The rule** is this record.
- **The per-change duty** is in the [CLI contributor guide](../../assistant/cli/CLAUDE.md#other-apps-are-clients-too) and [DEVELOPER.md's recipe](../../assistant/cli/DEVELOPER.md#adding-a-capability-an-app-can-use).

Each points at the others.

## Consequences

- **A capability added later reaches apps the day it ships**, or the reason it does not is written down beside it.
- **An app builder can trust the guide's promise**: a change that would break it fails a check before it merges.
- **The cost:**
  - every new command needs a statement for apps in the HTTP parity table, beside its twin, backfill or carve-out;
  - a capability that should reach apps needs its scope class, discovery entry, both doors and ApogeeKit's support in one release;
  - a change to the doors' shape updates the guide in the same change.
- **A classification that the doors contradict is a failure, never a note.** The census states what is true today, so widening what an app may reach is a deliberate change to the scope law (`business/scope`, `cli/remote_parity.cpp`), then to its census row, and never the reverse.

## Enforcement

- **The census** (60e): `tests/presentation/httpserver/parity_test.cpp`.
  - Every row of the HTTP parity table states how an app reaches the command: `by_command`, `by_session` or `by_task`, or why it is withheld: `never_an_apps`, `administers` or `door_refused`.
  - "every command is classified for apps, as the doors and discovery reach it" holds each statement to what the command door (`commands_for`), the scope (`scope::command_refusal`, `scope::never_an_apps_families`) and discovery (`capability_leaves`) do for an app granted it and for one not.
  - A command with no statement fails naming it, and so do a statement the doors contradict and a row for a command that is gone. The census is pinned on a planted unclassified command.
  - `apps_routes()` states what holds an app at every served route outside the admin plane, and fails on a route without a row or a row without a route.
- **The scope at every door** (59f): `scope_test`, `app_scope_test`, the handler's, the relay's and the command door's app cases, `cli.apps_scope`.
- **Discovery** (59g): `capabilities_route_test`, and `cli.machine_schema_conformance` against `$defs/capability_document`.
- **Structured output and an app's own tools** (59h, 60c): their handler, loop and relay cases, `cli.client_tools`.
- **The guide** (60d): `cli.apps_guide_conformance` runs every example in [apps.md](../../reference/cli/apps.md), on both doors.
- **The network door** (59d): `remote_parity_test`, which the census reads.
- **The package** (7d, 7e): the darwin series' [ADR 0005](../darwin/apogeekit.md) Enforcement.
- **This record**: the ADR index (`harness.layer_context` and the docs-pass skill's validation).

The rule also reaches the docs that new work follows:
- the CLI's [CLAUDE.md](../../assistant/cli/CLAUDE.md#other-apps-are-clients-too): "Other apps are clients too", and its checklist line in Implementing a Feature;
- [DEVELOPER.md](../../assistant/cli/DEVELOPER.md#adding-a-capability-an-app-can-use): "Adding a capability an app can use";
- the docs-pass skill (`.claude/skills/apogee-maintenance-update-documents/SKILL.md`), which audits it whenever a branch touches a command, a read, a tool or the protocol.
