# ADR 0003 — Every CLI capability has a classified place in the GUI

**Status:** Accepted · **Date:** 2026-10-20

*2026-10-25: the console refuses what the TUI's exec line refuses -- the carve-outs, the doors and the two `edit` verbs -- by the command path the binary would run, after its root options (4g).*

*2026-11-08: a fourth carve-out, `acp` (GUI 5a): the CLI's 56a carved it out of the shell -- an agent host such as Xcode starts it over its own stdio -- and its exec line refuses it by word prefix, so 56d's `acp registration` is refused with it. The app mirrors that row; the registration's fields are drawn in Settings › Xcode, read through `acp registration --output-format json`. The refusal set is now also read from `tui_parity.cpp`'s `kRefusals` itself (`refusalSetIsTheExecLines`).*

*2026-11-28: a fifth carve-out, `update` (from the CLI's 64a): it replaces the binary the app runs and repairs the install it stands on, and the CLI carved it out of the shell the same day. The app mirrors that row -- the app never updates the binary it runs; the person updates at a prompt, with the app closed -- so the carve-outs below are five, and the refusals end `reset`, `uninstall`, `update`.*

*2026-12-08: a remote column (GUI 7c). Every row also says what it means on a server: `onServer` (it runs there, on the server's data), `onServerAndHere(here:)` (it runs there and a named part happens on this device: graph's export saved here, a clip or speech played here, the app's own version beside the server's), or `notRemote(reason:)` (not offered on a server, said with its reason). On a server the console refuses the `notRemote` rows, the carve-outs with reasons naming the server, and the one verb the server refuses a device, `auth add` -- a key is added at the server itself. The column is held to the server's own word, `GET /v1/harness/commands` as a paired device reads it (every leaf and its door), recorded by `scripts/capture-server-fixture.sh` from a build-tree binary's loopback server: an empty list fails; a family the server lists that has no row fails; a row said to run on a server whose every leaf the server refuses fails (`remoteViolations`, `RemoteParityTests`). `tui` and `complete` are `notRemote` (the server refuses both from a device), `devices`, `apps`, `people`, `audit` and `usage` `onServer` (their own refusals the server's word).*

## Context

The user's first hands-on run of the built app, 2026-10-20, found the structural hole. The GUI covered the design's 29 screens, but nothing held it to the CLI's whole surface. An audit against the TUI's own classification (`lib/src/cli/source/presentation/cli/tui_parity.cpp`, the CLI's ADR 0010) measured **8 whole command families with no GUI place**: `knowledge`, `embed`, `symphonies`, `train`, `datasets`, `agents`, `mcp` and `review`. It also found partials (execute sessions, prose graphs, task recipes, `analyze`) and no recorded carve-outs.

The TUI never drifted this way because ADR 0010 made its coverage mechanical: one table, a test against the binary's own commands, a refusal for every carve-out. The user's mandate the same day, that "the GUI is meant to be able to do everything and anything that the CLI and TUI does", became the GUI SPEC's **Full parity** principle. This record is its teeth.

## Decision

**Every top-level command the CLI offers a person has a classified place in the GUI, in one table:** `ParityTable` (`lib/src/darwin/source/presentation/shell/ViewModels/Parity.swift`), the GUI's `tui_parity`. Each command is exactly one of:

- **a screen**, named by the module that draws it;
- **the console** (2b), where the command runs as typed;
- **a gap**, named by its queued backlog item, never "later";
- **a carve-out**, with the reason the console refuses it by;
- **plumbing**, a protocol other programs speak and never a person's page.

**The carve-outs** are the TUI's four, each with the GUI's own reason:
- `serve`: a daemon the app would orphan;
- `acp` (since 5a, 2026-11-08): it speaks the Agent Client Protocol to the agent host that starts it over its own stdio, such as Xcode, and the app never starts it -- the fields Xcode's Add an Agent takes are in Settings › Xcode, and `acp registration` with it is refused by its prefix;
- `reset`: it deletes the data directory the running app stands on;
- `uninstall`: it removes Apogee and its data directory, and the app never uninstalls the binary it drives.

**The console's refusals are the TUI exec line's, in the same table** (since 4g, 2026-10-25). Besides the four carve-outs:
- **the doors**, `chat`, `execute` and `tui`, each pointing at the app's own place: a conversation is New session (⌘N), an execute session New execute session (⌥⌘N), and the full-screen shell is the terminal's;
- **the two-word `agents edit` and `symphonies edit`**, whose `$EDITOR` needs a terminal the console doesn't have.

The console matches them on the command path the binary would run: past every root option before the command (and the value `--config` or `--custom` takes), so `--release serve` is refused as `serve` is. One list, `ParityTable.refusals`, never a second one in the console.

**The table is held to the binary's own word list**: the top-level words `apogee __complete ""` answers, recorded as a fixture by `scripts/refresh-parity-fixture.sh` and refreshed deliberately, never fetched live by a test (hermetic, like the protocol fixture).

## Consequences

- A command a new CLI adds fails the app's suite the day the fixture is refreshed against that CLI, until it is classified. One the CLI drops fails it too.
- A gap row names its item, and the test holds that item to the backlog index. When the item ships and its row leaves the index, the test fails until the table names the screen that now draws it. The table cannot claim a gap is queued once it isn't.
- A screen row names a real module, so the table cannot point at a screen that was never built (the CLI's ADR 0012, doors reachable, adopted).
- The classification is top-level; only a refusal may name two words. A command's verbs inside a covered family, such as `models convert` under Models, are each screen item's own scope (2h and 2i found that gap). The console, which runs any verb as typed, is what guarantees reach in the meantime.

## Enforcement

`lib/src/darwin/tests/presentation/shell/ParityTests.swift`, in the shared scheme:
- every fixture word is placed;
- an unclassified word fails by name, as does a classified one the binary no longer has;
- an empty word list never passes;
- every screen's module has its folder;
- every queued item is a row of the GUI backlog's index;
- the census is pinned;
- the refusal set is the TUI exec line's, each refusal of a command the binary has and with a reason (`refusalSet`, `refusalLaw`) -- since 5a read from `tui_parity.cpp`'s `kRefusals` as a set too (`refusalSetIsTheExecLines`) -- and the console refuses each behind every root option (`ConsoleSafetyTests`).

The GUI's CLAUDE.md checklist carries the rule: a change that adds or removes a CLI command classifies it here in the same change.
