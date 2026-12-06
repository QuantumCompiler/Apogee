# CLI-63g · Private at every writer, and training reads only the owner's chats

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | Personal data, third part: every personal writer private by its own code (writer half, no gate), and session-sourced training held to the owner's chats unless a consenting member's are named (training half, gated on 63b) |
| **Labels** | `people` `privacy` `training` |
| **Epic** | Track 63 · people and access |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The admin-mode and people spike (2026-11-14), wall P2 |
| **Created** | 2026-11-14 |

---

## Summary

Personal files are not always written private: a transcript, a note and an analysis are written at the umask's mode, and only `check --fix` tightens their folders. And training reads every chat on the install behind one install-wide consent switch. This item, the third of the three parts of 63b's split (2026-12-05), has two halves. **The writer half** makes transcripts, notes, analyses, ledgers, the line history and `config.json` written `0600`, and every private folder created `0700`, by the code that writes it; it carries no gate and may land first. **The training half** makes session-sourced datasets and the cycle read the owner's chats only, unless a member's are named and that member has recorded their consent; it is gated on [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs), whose per-person store makes "the owner's chats" a folder.

## Description

### User story

**As** a member of a household or small team using the owner's Apogee server,
**I want** every file that holds my data written so only the server's account can read it, and my chats kept out of the owner's training unless I say yes,
**so that** no other OS user on the Mac reads my files, and the owner never reads my conversations through a dataset.

### Background

The user's calls of 2026-11-14 make `serve` a server for **people**: an owner and members, each with "their own private data (chats, recall, notes, decisions, tasks)", and "the owner sees members' activity and metadata, never their chat contents" ([SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4, "Revised again 2026-11-14"). A dataset built from a member's chats is their text, which the owner could then read, so training is where "never contents" needs the member's own consent. And a promise that a member's files are theirs means little if they are written world-readable.

The writer half is upkeep that holds with or without people: it carries 57e's "private before the first byte" to every personal writer. The training half reads [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)'s per-person store: after 63b, `logger::list_sessions()` is the owner's sessions by construction.

It closes the P2.5 findings of the admin-mode and people spike (2026-11-14) other than the task ledger's starter, which is 63b's; [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) and [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs) close the rest of P2.

### Evidence

Evidence re-checked 2026-11-14 at HEAD (`4acf4a2b`), and the spike's central probe re-run the same day on the branch binary (`apogee 0.2.0 (b37b0a9f)`), in a scratch `APOGEE_HOME` under the scratchpad, with one `mock` backend, under `serve --port 0` on loopback, killed after.

1. **P2.5 — Personal files are not always written private (the writer half).**
   - A transcript is written at the umask's mode, `harness::write_file_atomically(path, serialize(stamped))` with no `private_mode` (`session.cpp:617`). On the probe it was `-rw-r--r--`, inside a `sessions/` that `check --fix` had made `0700`. The spike's home, made by `config init` then `serve`, had `sessions/` itself at `drwxr-xr-x`.
   - A note is written with `create_directories` and a plain `ofstream` (`business/tools/notes.cpp:80-81`).
   - An analysis is saved under `home / "analyses"`, derived beside the layout rather than through `analyses_dir()` (`presentation/cli/analyze.cpp:335`), and written at the umask's mode (`:358-366`). (The save folder is [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs)'s.)
   - `notes` and `analyses` are not private (`layout.cpp:37,41`), and on the probe home both were `drwxr-xr-x`.
2. **P2.5 — Training reads every chat (the training half).**
   - A dataset built from sessions reads `logger::list_sessions()` whole (`presentation/operations/dataset_core.cpp:22-25`).
   - The cycle's `sessions` source loads the same `load_session_views()` (`presentation/cli/train.cpp:3791`), and `collect_sessions` mines all of it behind one install-wide `log_consent` switch (`business/training/cycle.cpp:335-364`).
   - `SessionFilter` narrows by backend and date only (`business/training/datasets.h:113-119`).

## Acceptance criteria

- [ ] (writer half) **Given** `umask 022`, **when** a chat, a served session, a note and an analysis are written, **then** no file under any personal row is readable beyond the owner, `notes/` and `analyses/` are `0700`, and `config.json` is `0600`.
- [ ] (training half) **Given** a home with members, **when** `apogee datasets create --from-sessions` runs, **then** it holds only the owner's chats; `--person bob` is refused naming `datasets consent`, and after bob's consent it includes his.
- [ ] **Given** an install with no members, **when** every existing suite runs, **then** each passes unchanged; `chat`, `complete`, `execute` and `task run` are byte-identical, and a fresh install has no `people/`. The full suite is green on all five targets.

## Constraints

- **Remote use is an add-on (the anti-goal).** Nothing here may make standalone use need a server, a network, an account or a person. An install with no members behaves byte for byte as today, apart from the modes of the files it writes. A session-sourced dataset on an install with no members holds every chat, as today. `people/` is never seeded, so a fresh install's tree is unchanged and `cli.install_parity` stays green.
- **Never contents to the owner.** A member's chats join a dataset only with that member's own recorded consent, because a dataset is their text, which the owner could then read. **Said honestly in the docs and the people screen:** these files sit on the server Mac's disk, under the owner's OS account. Whoever controls that Mac can read them with any tool. The promise is that Apogee never shows them, not that it encrypts them.
- **One layout declaration** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → One layout declaration). Which rows are private is the `private_mode` column of the one table; `notes` and `analyses` change there, and no writer keeps a second list.
- **One config mutation path.** A member's consent is never an entry in the shared config. It is a file under their personal root. `config.json` is written `0600` by the one config editor and by `config init`.
- **Additive** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). `datasets create --from-sessions --person`, the cycle's `person:` source field, `datasets consent` and `SessionFilter`'s `person` are additions.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md); [ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md)). `--person` and `datasets consent` are classified for the shell and for 59d's door, where `--person` is owner-only and `datasets consent` runs as the member.
- **Never listens; serving = server.** All of this is file writing and filtering in socket-free code. `httpserver/serve.cpp` stays the one object that may reference `listen`/`accept`.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). Each writer is made private in its own layer, through `platform::create_private_directory` and `write_file_atomically(…, true)`. `SessionFilter` sits in `training` (Business). The doors stay in `cli`.
- **The dev channel** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel)). Probes and tests use a temporary `APOGEE_HOME` and the mock backend.

## Technical approach

**The writer half (no gate; may land first).**

| File | Change |
|---|---|
| `logger/session.cpp:617` and `:714` | Write with `private_mode`. |
| `tools/notes.cpp:80-81` | Uses `platform::create_private_directory` and `write_file_atomically(…, true)`. |
| `cli/analyze.cpp:358-366` | Does the same. |
| `tasks/ledger.cpp:114,209` | The ledger's writes are private. |
| Recall's index folder | Created private. |
| `views/line_reader.cpp:211-213` | Its `chat_history` is written `0600`. |
| The config editor and `config init` | `config.json` is written `0600` by both. |
| `layout.cpp:37,41` | `notes` and `analyses` become `private_mode`. |

**The training half (gated on [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)).**

| File | Change |
|---|---|
| The per-chat prompt cache (`cache/prompt/chats/`) | A member's chat's prompt-cache files are written under `person_home(id)/cache/prompt/chats/`, disposable as today and removed with the person. (It needs 63b's `person_home`, so it lands with this half.) |
| `operations/dataset_core.cpp:22-25` (and through it the cycle's `train.cpp:3791` and `training/cycle.cpp:335-364`) | Reads `logger::list_sessions()`, which is the owner's sessions, by 63b. |
| `datasets create --from-sessions --person NAME` and the cycle's `sessions` source with `person:` | Reads that member's sessions only when their consent file under `person_home(id)` is present. The member gives or withdraws consent themselves, as `datasets consent on\|off`, run as them through 59d's door. |
| `SessionFilter` | Gains `person`. |

**Reference.**

- In-house precedents:
  - The knowledge layer's raw archive, already written `0600` (`business/knowledge/store.cpp:44`), and 57e's "private before the first byte", which this item carries to every personal writer.
  - The one layout table's `private_mode` column, which `check --fix` already reads.
- Siblings:
  - [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs), the per-person store that makes `list_sessions()` the owner's; the training half is gated on it.
  - [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs), which moves notes and analyses under the person's root.
  - [63a](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person), the people a `--person` names.
  - [59d](../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands), the door a member's `datasets consent` runs through.
  - [61a](../v0.2.6/sessions-as-training-data.md): exported sessions, held to this item's consent.
  - darwin [10c](../../darwin/macos/v0.2.4/people-screens.md): the people screen, which says the disk sentence.

**Docs when it ships:**

- The commands reference: `datasets consent` and `datasets create --from-sessions --person`.
- CLI CLAUDE.md's layout invariant: `notes` and `analyses` private.
- DEVELOPER.md: the file rows.

## Testing

Probes and tests use a temporary `APOGEE_HOME` and the mock backend (Constraints, the dev channel).

- **A mode census, the writer half's guardrail.** Under `umask 022`, a hermetic run writes a chat, a served session, a note, an analysis, a task ledger, a capture and a recall summary. A walk of every personal row (the owner's, and a member's once 63b has landed) then finds no file readable or folder enterable beyond the owner, using 57e's watch of temporary files.
- **`dataset_core_test`** (the training half) — with a member present, a sessions dataset holds only the owner's; `--person bob` is refused without bob's consent and includes his chats with it.
- **The anti-goal** — `chat`, `complete`, `execute` and `task run` with no people configured behave byte for byte as before, apart from file modes, and no `people/` appears.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Whose chats does training read? | `[default]` | Only the owner's. A member's chats join a dataset only when the owner names the member (`--person NAME`) **and** that member has turned on `datasets consent` themselves. The user's call says a member's chats are read when "named", and a dataset is their text, which the owner could then read. So the member's own consent is what keeps "never contents" true. 61a's export follows the same rule. |
| Where do the line editor's history and the prompt-cache files live? | `[default]` | The line editor's `chat_history` stays the owner's at the root (only the owner types at the server's terminal), written `0600`. A member's per-chat prompt-cache files go under their root. |
| The per-person store, `person_home`, and `list_sessions()` reading the caller's own | `(consumed decision)` | [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) |
| Where notes and analyses are saved for a member | `(consumed decision)` | [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs) |

No `[user]` call blocks this item.

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Specced from the admin-mode and people spike, as part of 63b's whole design. The user's calls that shape this item: the people are a household or a small team; the owner sees members' metadata, never chat contents, and whoever controls the server Mac can still read its disk, and that is said honestly; the standing law: remote use is an add-on, and the CLI alone and the Mac app over pipes stay complete with no server ([SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4, "Revised again 2026-11-14"; the full list of the day's calls is in [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)'s Decision log). | the user |
| 2026-11-14 | Placement: people and access is CLI track 63, v0.2.4; 63b was gated on 63a and **split first** into three documents, this part's writer half carrying no gate. | the user |
| 2026-11-14 | The model comes from the prior art (the agent's default, from the spike's summary). The owner is implicit, as the OS account owning `APOGEE_HOME` on the server Mac. Members each have an allowance in 59f's `AppScope` shape, with presets (Full, Family, Limited) and a guest as a member on Limited with nothing kept. The owner's data stays where it is today, so an owner-only install is untouched. | default |
| 2026-11-18 | 63b moved here from v0.2.7, when the releases were merged; the id was unchanged. | the user |
| 2026-12-05 | Split from 63b's whole design (`personal-data-has-an-owner.md`, retired) as the third of the three documents its "Split first" listed, with the id 63g. Its writer half carries no gate and may land first; its training half is gated on [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs). The index row and the header carry 63b as the one gate, with the writer half's freedom said beside it. | the user |
| 2026-12-05 | The per-chat prompt-cache row, listed under the parent's third part, goes with the training half: it writes under 63b's `person_home(id)`, so it cannot land before 63b. | default |

## Out of scope

- The people registry (63a).
- Sessions, attachments, recall, the task ledger's person and the personal root ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)).
- Notes, knowledge and collections per person ([63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs)).
- Encrypting a member's data at rest. The owner's OS account can read the disk, and that is said, not solved.
- Moving existing owner data.
- Several OS accounts on one server Mac, which is already a separate install each.

## Links

- **Blocked by:** — (63b shipped 2026-12-06, [Milestone AY](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)): the per-person store the training half reads · **Blocks:** —
- **Relates to:** [63a](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person), [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs), [59d](../../../assistant/cli/MILESTONES.md#2026-11-30--reads-and-commands-over-the-network-backlog-item-59d-a-paired-device-runs-the-servers-own-commands), [61a](../v0.2.6/sessions-as-training-data.md), darwin [10c](../../darwin/macos/v0.2.4/people-screens.md); [SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4; ADRs [0001](../../../adrs/cli/layer-enforcement.md), [0002](../../../adrs/cli/mode-parity.md), [0006](../../../adrs/cli/backwards-compatibility.md), [0008](../../../adrs/cli/module-map.md), [0010](../../../adrs/cli/the-shell-is-a-mode.md).
- **Closes:** wall P2.5 of the admin-mode and people spike (2026-11-14), except the task ledger's starter ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)); 63b and [63f](../../../assistant/cli/MILESTONES.md#2026-12-06--notes-knowledge-and-collections-per-person-backlog-item-63f-a-members-notes-records-and-collections-are-theirs) close the rest of P2.
