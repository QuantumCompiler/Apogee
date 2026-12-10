# ApogeeKit: the client core as a Swift package

*Since GUI 7d (2026-12-08).* ApogeeKit is the Swift package another app embeds to use Apogee as its AI back end: the protocol, the transports, the sessions, the reads and the jobs the Mac app itself runs on. The Mac app links the same package, so an embedder and the app run one implementation, tested by Apogee. It adds no capability of its own: every capability is the CLI's, reached by the CLI's words ([machine-mode.md](../cli/machine-mode.md)).

## Getting it

The manifest is the repository root's `Package.swift`, so the repository is the package.

```swift
// By git URL, at a release tag -- a merged release's vX.Y.Z tag is a SwiftPM version.
.package(url: "https://github.com/QuantumCompiler/Apogee", from: "0.2.4")

// While developing, by local path to a checkout.
.package(name: "ApogeeKit", path: "../Apogee")
```

Then depend on the umbrella product and import the modules you use:

```swift
.target(name: "MyApp", dependencies: [.product(name: "ApogeeKit", package: "ApogeeKit")])
```

```swift
import BusinessSession   // ApogeeClient, MachineSession, ClientTool
import BusinessReads     // ReadRunner, the typed reads
import DataProtocol      // the events, lines and documents as types
```

There is no umbrella module: your imports name the layers you reach. The package has no version of its own beyond Apogee's release (`lib/release/VERSION`). Which version requirement to write is said by the app builders' guide ([apps.md → The compatibility promise](../cli/apps.md#12-the-compatibility-promise), CLI 60d): depend on a release tag, and know that which binaries it works with is decided by `ApogeeKit.schema`, the schema date, not the package's number. The guide's worked example, `JobMatchEngine`, sits beside the sample ([The sample](#the-sample)).

A git dependency clones the whole repository (about 96 MB of history); SwiftPM finds a manifest only at a repository's root, which is why the manifest sits there.

## What stays stable

*Since GUI 7e (2026-12-08), [ADR 0005](../../adrs/darwin/apogeekit.md).* The package's public interface grows only by addition. A public type, member or conformance is never removed, renamed or given another declaration in place: a removal or rename is deprecated (`@available(*, deprecated, …)`, naming the replacement) at least one release before it goes, and said in [ApogeeKit's changelog](../../assistant/darwin/MILESTONES.md#apogeekits-changelog). Apogee's own suite holds this: it compares the package's symbol graphs with a committed baseline of every public symbol, so a change that would break your code fails before it merges. What a binary speaks is still decided by the schema date ([`ApogeeKit.schema`](#apogeekitschema)); a breaking change is a `protocol_version` 2 and a major release, never a quiet one. The interface is the macOS build's; on iOS the `+macOS` symbols (starting a process) are absent.

## Platforms

macOS 27 and iOS 27, Swift 6 language mode, tools version 6.2. Starting a process is macOS-only: `ProcessSpawner`, the login shell's `PATH`, a process's memory and the convenience initializers built on them are `+macOS` files, compiled out on iOS, where a session reaches a paired server over the connection instead. The package declares no dependencies, plugins, binary targets, `unsafeFlags` or `linkerSettings`.

## Products and modules

| Product | What it is |
|---|---|
| `ApogeeKit` | Every module below: what an embedder takes. |
| One per module, named for it | What the Mac app links, so Xcode builds each module once and embeds it once. |

| Module | Layer | What it carries |
|---|---|---|
| `InfrastructureProcess` | Infrastructure | A child process held by its pipes (`ChildCommand`, `RunningChild`, `ChildSpawner`, `ProcessSpawner` on macOS), stdout framed into lines, stderr a bounded tail. |
| `InfrastructureConnection` | Infrastructure | The connection to a paired `apogee serve`: TLS held to the pin, the token as its bearer header, a session's WebSocket and a read's run as a child (`RemoteSpawner`). Outbound only. |
| `InfrastructureKeychain` | Infrastructure | The pairing credential and the server's pin, in the Keychain for this device only, under a service you name (`KeychainStore(service:)`; the Mac app's is its bundle identifier's `.servers`), so no app reads another's. |
| `DataProtocol` | Data | The machine mode as types: `ProtocolEvent`, `EventDecoder`, `DriverLine`, `ReadDocument`, `MachineSchema`, `CapabilityDocument`, `ApogeeKit.schema`. Unknown events, fields and lines are kept, never dropped. |
| `DataDiscovery` | Data | Finding the binary: an override, then `~/.local/bin/apogee` (or `apogee-dev` on the dev channel), each verified by `apogee version`. |
| `DataConnections` | Data | The paired servers' records (`PairedServer`, which holds no secret) and the connection in use, kept through `ConnectionsStorage` (`MemoryConnectionsStorage`, or your own). |
| `BusinessReads` | Business | One read, `apogee <read> --output-format json`, typed (`ReadRunner`, `CommandRunning`), the reads' row types, and the typed calls below. |
| `BusinessJobs` | Business | The supervisor of a long run (`JobStarter`, `SupervisedJob`) and the process-wide registry of children (`ChildRegistry`). |
| `BusinessMedia` | Business | The CLI's video, voice and compose records and commands, over folders you hand in. |
| `BusinessSession` | Business | `ApogeeClient` (find the binary, start a chat), `MachineSession` (one session's events and lines), `ClientTool` and `ClientToolHost`. |
| `BusinessConnections` | Business | Pairing, testing and routing to paired servers (`Connections`), never built while nothing is paired. |

## The two doors

- **Local, over stdio** (the default, and complete): `ApogeeClient` starts `apogee chat` as your app's child and speaks the machine mode over its pipes. No server, no network, no pairing, no account.
- **Remote, over a paired connection** (an add-on): `Connections` pairs with a person's `apogee serve` and routes the same runs over it. Nothing opens a connection or builds a transport until a server is paired and a run asks for one.

Either way, the package never listens: no source in it calls `listen`, `accept` or `bind` or uses `NWListener`.

## Naming yourself

`ClientIdentity(name:version:)` has no default name. Name your app: the `hello` line carries it, and the CLI logs `hello from <name> <version>`.

```swift
let client = ApogeeClient(
    identity: ClientIdentity(name: "portfolio", version: "1.0"), spawner: ProcessSpawner(),
    binaryOverride: { nil }, home: FileManager.default.homeDirectoryForCurrentUser)
```

## `ApogeeKit.schema`

The machine-schema date this package speaks: `2026-12-05`. A binary announces its own through `apogee __machine-schema` (`ReadRunner().machineSchema(binary:)`) and on every session's `capabilities.schema`. A binary that announces an older date still works for everything it has. A typed call it lacks fails before it runs with `KitUnavailable`, naming the date it needs and the date the binary announced:

| Feature (`KitFeature`) | Needs | The CLI item |
|---|---|---|
| `capabilities` | 2026-11-30 | 59g |
| `structuredOutput` | 2026-11-30 | 59h |
| `clientTools` | 2026-12-05 | 60c |

## The typed calls

**Pairing an app** (the CLI's [59f](../cli/http-api.md#apps-and-their-scopes)). The person runs `apogee apps pair --name NAME` on the server and approves the app's scope there; the app identifies the server from the code (`Connections.identify`) and pairs (`Connections.pairApp(_:appName:)`). The proof is bound to the server's pin, the server answers an `apa_` token, and the token and pin go to your Keychain service alone. You keep a `PairedServer`, which has no token field. The server's channel is not asked, because an app's scope may grant no command.

**Capabilities** (59g). `try await ReadRunner().capabilities(binary:)` runs `apogee __capabilities` and answers a `CapabilityDocument`: the caller, and the backends, collections, graphs, tools, MCP servers, recipes, agents and commands it may use. Every list is read tolerantly; what a scope does not name is absent, never denied.

**Structured output** (59h). One-shot:

```swift
struct Posting: Decodable { let title: String; let company: String? }
let posting = try await ReadRunner().complete(
    "Extract the posting: …", instructions: "Answer as JSON.", backend: "claude",
    schema: postingSchema, as: Posting.self, binary: binary)
```

It runs `apogee complete --json-schema … --output-format json`. Apogee checks the answer and corrects it once; an answer that never conforms throws `KitCallError.nonConforming` with the validator's errors and the raw text, never a guess. In a session, `MachineSession.send(user:schema:)` holds one turn to a schema, and its `result` carries `TurnResult.verdict` (`json`, `conforms`, `attempts`, `errors`).

**Your own tools** (60c). Implement `ClientTool` (a name, a description, an input schema, and `call(_:)`), start the chat with tools on, then:

```swift
let host = try await ClientToolHost.serve([SearchPostings()], on: session)
for await event in host.events { … }   // read the host's events, not the session's
```

The host checks every name by 60c's rule before anything is sent (`^[A-Za-z0-9_-]{1,64}$`; not `ask_user` or `find_tools`; no `mcp__`, `device__` or `app__` prefix; no duplicates; at most 128; at most 64 KB a definition), declares the tools on the `tools` line, answers each `tool_request` with your tool's `tool_result`, and cancels your call's work on `tool_cancel`. Apogee never runs them; what they return is data the model reads.

**What a turn's tools did** (APG-34). In a session with tools, each turn's `TurnResult.tools` is Apogee's own count -- `ran`, `failed`, `filesChanged`, `commands` -- never the answer's word for it: show it beside the answer, so a turn that claims edits with `noneRan` true can be seen for what it is. It is `nil` from a binary older than this, and on a session with no tools that change anything.

## The sample

`lib/src/darwin/samples/apogee-kit-sample/` is the smallest embedder: a package of its own that depends on the kit by path and imports only its modules and Foundation.

```bash
cd lib/src/darwin/samples/apogee-kit-sample
swift run apogee-kit-sample --binary PATH --backend NAME [--prompt TEXT]
```

It prints the binary's version line, its `models list` rows and one streamed turn.

Beside it in the same package, the CLI's 60d worked example: `JobMatchEngine` (`Sources/JobMatchEngine/`), a job hunter's engine over the kit -- typed `extractPosting` and `rank` through structured output, `generateApplication` grounded in a collection, `searchJobs` run as a task -- which [apps.md → The Swift package](../cli/apps.md#9-the-swift-package) quotes byte for byte. Its test (`Tests/JobMatchEngineTests/`) runs it against a scripted runner every time, and against a real binary on the mock backend in a throwaway home where one is at hand: `APOGEE_EXAMPLE_BINARY`, else an install in `~/.local/bin`, skipped and said where there is none.

## Secrets

The package carries no provider key: the protocol has no key field. Its one secret is a pairing credential and the server's pin, kept in your Keychain service. No public type holds the token, so your code cannot log it, put it in a URL or show it. It travels only as the `Authorization: Bearer` header over TLS held to the pin.
