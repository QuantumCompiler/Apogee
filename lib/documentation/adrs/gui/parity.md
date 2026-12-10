# ADR 0003 — Every CLI capability has a classified place in the GUI

**Status:** Accepted · **Date:** 2026-10-20

*2026-10-25: the console refuses what the TUI's exec line refuses -- the carve-outs, the doors and the two `edit` verbs -- by the command path the binary would run, after its root options (4g).*

*2026-11-08: a fourth carve-out, `acp` (GUI 5a): the CLI's 56a carved it out of the shell -- an agent host such as Xcode starts it over its own stdio -- and its exec line refuses it by word prefix, so 56d's `acp registration` is refused with it. The app mirrors that row; the registration's fields are drawn in Settings › Xcode, read through `acp registration --output-format json`. The refusal set is now also read from `tui_parity.cpp`'s `kRefusals` itself (`refusalSetIsTheExecLines`).*

*2026-11-28: a fifth carve-out, `update` (from the CLI's 64a): it replaces the binary the app runs and repairs the install it stands on, and the CLI carved it out of the shell the same day. The app mirrors that row -- the app never updates the binary it runs; the person updates at a prompt, with the app closed -- so the carve-outs below are five, and the refusals end `reset`, `uninstall`, `update`.*

*2026-12-08: a remote column (GUI 7c). Every row also says what it means on a server: `onServer` (it runs there, on the server's data), `onServerAndHere(here:)` (it runs there and a named part happens on this device: graph's export saved here, a clip or speech played here, the app's own version beside the server's), or `notRemote(reason:)` (not offered on a server, said with its reason). On a server the console refuses the `notRemote` rows, the carve-outs with reasons naming the server, and the one verb the server refuses a device, `auth add` -- a key is added at the server itself. The column is held to the server's own word, `GET /v1/harness/commands` as a paired device reads it (every leaf and its door), recorded by `scripts/capture-server-fixture.sh` from a build-tree binary's loopback server: an empty list fails; a family the server lists that has no row fails; a row said to run on a server whose every leaf the server refuses fails (`remoteViolations`, `RemoteParityTests`). `tui` and `complete` are `notRemote` (the server refuses both from a device), `devices`, `apps`, `people`, `audit` and `usage` `onServer` (their own refusals the server's word).*

*2026-12-08: below the top level for a family split by verb (GUI 10b). A row may name `<family> <verb>` -- `serve status`, `serve reload` and `serve service` are the Apogee Server window's screens (`PresentationServer`), `serve activity` a gap queued for 10e -- while the family's own row stays: `serve` is still the carve-out, refused **exactly**, as the CLI's exec line refuses it (62a's `exact`): bare `serve`, or `serve` with any word that is not a classified verb -- a flag included -- is refused; `serve status` runs. Because an exact refusal lets only classified verbs through, every verb of a split family is classified. The verbs are held to the binary's own: `scripts/refresh-parity-fixture.sh` also records `Fixtures/command-verbs.txt`, `apogee __complete <family> ""` for each family the table splits, flags dropped; a verb with no row fails by name, a verb row the binary no longer has fails, and a split family with no verbs recorded never passes (`violations(verbs:)`, `ParityVerbTests`). Verb rows stay out of the top-level word law and of the remote refusals, which refuse the whole family on a server (`serve` and its verbs are `notRemote`: this Mac's own server). The census is 27 screens, 1 gap, 7 console, 5 carve-outs and 5 plumbing over 45 rows.*

*2026-12-08: `devices` and `apps` are the Apogee Server window's screens (GUI 10d), Devices and Apps in `PresentationServer`, no longer console rows; 7a's default that would have carved `devices` out beside `serve` is amended. Their remote meaning stays `onServer`, and the console still runs their verbs as typed -- `devices list`, `apps scope` -- but `devices pair` and `apps pair` stay refused there: a pairing code is minted only in the window's pairing sheet, which shows it and nothing else does. The census is 29 screens, 1 gap, 5 console, 5 carve-outs and 5 plumbing over 45 rows.*

*2026-12-08: `serve activity` and `audit` are the Apogee Server window's screens (GUI 10e), Activity and Audit in `PresentationServer`: `serve activity` no longer a gap queued for 10e, `audit` no longer a console row. Their remote meanings stay -- `serve activity` `notRemote` with the rest of `serve`, `audit` `onServer` -- and the console still runs both as typed (`audit list --actor device`); bare `serve` is still refused exactly. The census is 31 screens, no gap, 4 console, 5 carve-outs and 5 plumbing over 45 rows.*

## Context

The user's first hands-on run of the built app, 2026-10-20, found the structural hole. The GUI covered the design's 29 screens, but nothing held it to the CLI's whole surface. An audit against the TUI's own classification (`lib/src/cli/source/presentation/cli/tui_parity.cpp`, the CLI's ADR 0010) measured **8 whole command families with no GUI place**: `knowledge`, `embed`, `symphonies`, `train`, `datasets`, `agents`, `mcp` and `review`. It also found partials (execute sessions, prose graphs, task recipes, `analyze`) and no recorded carve-outs.

The TUI never drifted this way because ADR 0010 made its coverage mechanical: one table, a test against the binary's own commands, a refusal for every carve-out. The user's mandate the same day, that "the GUI is meant to be able to do everything and anything that the CLI and TUI does", became the GUI SPEC's **Full parity** principle. This record is its teeth.

## Decision

**Every top-level command the CLI offers a person has a classified place in the GUI, in one table:** `ParityTable` (`lib/src/darwin/source/presentation/shell/ViewModels/Parity.swift`), the GUI's `tui_parity`. Each command is exactly one of:

- **a screen**, named by the module that draws it;
- **the console** (2b), where the command runs as typed;
- **a gap**, named by its queued ticket's Jira key, never "later";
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
- A gap row names its item by its Jira key (`APG-<n>`), and the test holds the key's shape. Until 2026-12-10 the test also held the item to the markdown backlog index, failing once the item shipped; the queue moved to Jira that day (the user's call), which a hermetic test cannot read, so flipping a shipped gap's row to its screen is now part of shipping the ticket.
- A screen row names a real module, so the table cannot point at a screen that was never built (the CLI's ADR 0012, doors reachable, adopted).
- The classification is top-level, but for a family split by verb (since 10b, 2026-12-08: `serve`); otherwise only a refusal may name two words. A command's verbs inside a covered family, such as `models convert` under Models, are each screen item's own scope (2h and 2i found that gap). The console, which runs any verb as typed, is what guarantees reach in the meantime.

## Enforcement

`lib/src/darwin/tests/presentation/shell/ParityTests.swift`, in the shared scheme:
- every fixture word is placed;
- an unclassified word fails by name, as does a classified one the binary no longer has;
- an empty word list never passes;
- every screen's module has its folder;
- every queued item is named by a Jira key (`APG-<n>`);
- the census is pinned;
- a family split by verb has every verb the binary answers classified, and no verb row it no longer has (`ParityVerbTests`, since 10b);
- the refusal set is the TUI exec line's, each refusal of a command the binary has and with a reason (`refusalSet`, `refusalLaw`) -- since 5a read from `tui_parity.cpp`'s `kRefusals` as a set too (`refusalSetIsTheExecLines`) -- and the console refuses each behind every root option (`ConsoleSafetyTests`).

The GUI's CLAUDE.md checklist carries the rule: a change that adds or removes a CLI command classifies it here in the same change.
