# CLI-63f · Notes, decisions and collections: personal by default, shared libraries handed out per person

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.4 |
| **Component** | Personal data, second part: notes, analyses, the served file tools' folder, knowledge records, collections and graphs, and the one visibility rule retrieval reads through |
| **Labels** | `people` `privacy` `knowledge` |
| **Epic** | Track 63 · people and access |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The admin-mode and people spike (2026-11-14), wall P2 |
| **Created** | 2026-11-14 |

---

## Summary

On a server with several people, notes, analyses, knowledge records, collections and graphs have no owner: one notes folder serves every request, every record goes into one collection, and every collection and graph is one namespace. This item, the second of the three parts of 63b's split (2026-12-05), makes them **personal by default**: a member's notes, analyses, files and knowledge live under their own root, and collections and graphs gain a visibility, either a shared library a member reaches only when their allowance hands it out, or a member's own private one. Every reader of a collection goes through one visibility rule. The owner sees a member's own collections as a count and a size, never their contents.

## Description

### User story

**As** a member of a household or small team using the owner's Apogee server,
**I want** my notes and saved decisions to be mine alone, with shared libraries reaching me only when the owner hands them out,
**so that** no other member reads them, retrieval never brings another person's knowledge into my turn, and the owner sees only that I have them.

### Background

The user's calls of 2026-11-14 make `serve` a server for **people**: an owner and members, in a household or a small team, each with "their own private data (chats, recall, notes, decisions, tasks)" ([SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4, "Revised again 2026-11-14"). Among them: "collections are shared libraries handed out per person, plus private ones of a member's own; notes and saved decisions are personal by default". [63a](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person) gives every credential a person, and [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) gives every member a personal root (`person_home(id)`), the layout's scope column, and the personal accessors (`notes_dir`, `analyses_dir`, `knowledge_raw_dir`) that resolve through it. This item puts notes, knowledge and collections under that root and behind one visibility rule.

63a hands this item a member's own folder for the served file tools ([people-on-one-server.md](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person), Open questions, "What does each preset hold?": "A folder of a person's own is 63f's").

It closes wall **P2.4** of the admin-mode and people spike (2026-11-14), with [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) and [63g](private-at-every-writer.md) closing the rest of P2.

### Evidence

Evidence re-checked 2026-11-14 at HEAD (`4acf4a2b`), and the spike's central probe re-run the same day on the branch binary (`apogee 0.2.0 (b37b0a9f)`), in a scratch `APOGEE_HOME` under the scratchpad, with one `mock` backend, under `serve --port 0` on loopback, killed after.

1. **P2.4 — Notes, analyses, knowledge, collections and graphs have no owner.**
   - Served tools register the notes toolset once, over the one `notes/` folder (`presentation/cli/serve_cmd.cpp:358-375`; `business/tools/toolsets.cpp:91-94`).
   - `notes` and `analyses` are not private (`layout.cpp:37,41`), and on the probe home both were `drwxr-xr-x`. (Marking them private is [63g](private-at-every-writer.md)'s.)
   - A knowledge `Record` has no author or audience (`business/knowledge/record.h:64-85`), and every record goes into one collection, `knowledge` by default (`config.h:863-876`).
   - Collections are `embeddings/<name>.db` (`presentation/operations/collections.cpp:11-13`; `business/tools/rag_query.cpp:19-21`), and graphs are `embeddings/graphs/<name>.db` (`business/agentloop/graph_context.cpp:157-159`), all one namespace.
   - The knowledge admin routes (`mux.cpp:183-213`) and `GET /v1/admin/tasks*` (`:386-393`) answer the whole install. (The task routes are [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)'s.)
2. **P2.5 — An analysis is saved beside the layout.** An analysis is saved under `home / "analyses"`, derived beside the layout rather than through `analyses_dir()` (`presentation/cli/analyze.cpp:335`), so it would not follow the person. (Its write at the umask's mode, `:358-366`, is [63g](private-at-every-writer.md)'s.)
3. **P2.2 — The personal rows.** The spike classified `notes`, `analyses` and `knowledge` (raw conversations) among the 7 personal rows, and `embeddings` among the 8 shared ones ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs), Evidence 3). A member's own collections therefore need a folder of their own under their root, which 63b's `seed_person` creates.

## Acceptance criteria

- [ ] **Given** alice's served requests, **when** her model writes a note and a record is auto-captured, **then** the note lands in `people/alice/notes/` and bob's model cannot read it; alice's auto-captured record goes into her own `knowledge` collection; `knowledge share` copies it into a shared collection her allowance lets her write, with `person` set; and a file tool under alice's request works in `people/alice/files/`.
- [ ] **Given** a shared collection outside bob's allowance, one handed to him, and alice's own collection, **when** retrieval runs for bob, **then** the one outside his allowance is not retrieved for him by `--rag`, `auto_rag`, `rag_query`, recalled decisions or the graph tools; the one handed to him is retrieved; and alice's own collection is never retrieved for bob or the owner.
- [ ] **Given** an install with no members, **when** every existing suite runs, **then** each passes unchanged; `chat`, `complete`, `execute` and `task run` are byte-identical, and a fresh install has no `people/`. The full suite is green on all five targets.
- [ ] Optional live pass, said when skipped: the user runs `apogee-dev serve`, pairs two members' devices from 63a, and sees each one's notes only their own, and the server window's people screen showing a member's own collections as counts without contents.

## Constraints

- **Remote use is an add-on (the anti-goal).** Nothing here may make standalone use need a server, a network, an account or a person. An install with no members behaves byte for byte as today. `chat`, `complete`, `execute`, `task`, `acp`, `mcp serve` and the Mac app over pipes run as the owner, and the owner's notes, analyses, knowledge and collections stay where they are, with no migration. A record with no `person` reads as the owner's. `people/` is never seeded, so a fresh install's tree is unchanged and `cli.install_parity` stays green.
- **Never contents to the owner.** The owner's reads of a member's data are metadata: ids, counts, sizes and times. They never include a note's text, a record's fields, or a collection's chunks, and a member's own collection's names are shown as a count and a size. This holds on every surface: the CLI, the admin plane, the server window, logs and bus events. **Said honestly in the docs and the people screen:** these files sit on the server Mac's disk, under the owner's OS account. Whoever controls that Mac can read them with any tool. The promise is that Apogee never shows them, not that it encrypts them.
- **One layout declaration** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → One layout declaration). A person's `files/` and `embeddings/` are declared in `layout.h` beside `person_home` and created by `seed_person`, and no second list of personal folders exists anywhere.
- **One config mutation path.** A member's own things (their collections, their notes) are never entries in the shared config. They live in files under their personal root. Owner changes still go through `contracts/config_edit.h`.
- **Secrets are unleakable by construction.** Nothing here carries a key. A person id is not a credential. The owner's views of a member's collections are types with no field for contents.
- **Additive** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). `Record`'s `person`, `knowledge share`, the per-person paths and the visibility rule are additions. A stock OpenAI client with no Apogee credential gets the same routes, bodies and errors.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md); [ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md)). One per-person store and one visibility rule serve the CLI, the inference plane, the harness plane (59b, 59d, 59e) and the admin plane. `knowledge share` is classified for the shell and for 59d's door.
- **Never listens; serving = server.** All of this is file layout and filtering in socket-free code. `httpserver/serve.cpp` stays the one object that may reference `listen`/`accept`.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The person's folders sit in `contracts` (Data). The person on a record sits in `knowledge`. The visibility rule extends 59f's Business `scope` module. The doors stay in `httpserver` and `cli`.
- **The dev channel** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md#development-runs-on-the-dev-channel)). Probes and tests use a temporary `APOGEE_HOME` and the mock backend. A live pass runs `apogee-dev serve` over `~/.apogee-dev`, never the release `apogee`.

## Technical approach

| File | Change |
|---|---|
| `business/tools/notes.h/.cpp`, `toolsets.cpp:91-94` | The notes tools read their folder at call time from the request's person. They use the per-request binding the todo board already uses on `serve` (`serve_cmd.cpp:370-372`), so one served registry serves every person. |
| `presentation/cli/analyze.cpp:330-336` | The default save folder is `analyses_dir()`, the layout's accessor, so it follows the person. |
| The served file tools (`layout.h`, `seed_person`) | A member's request takes `person_home(id)/files/` as its folder, declared in `layout.h` beside `person_home` and created `0700` by `seed_person` (63b). It is bound per request as the notes tools are. The owner's requests keep `tools.fs_root`, as today. |
| `business/knowledge/`, `presentation/cli/knowledge.cpp` | A member's default collection is their own `knowledge` under `person_home(id)/embeddings/`. Auto-capture writes there, and raw conversations go to their `knowledge/raw`. `Record` gains `person`, additive; it is set when a record is shared, so a shared library says whose it was. `knowledge share ID --into COLLECTION` copies one of the caller's own records into a shared collection their allowance lets them write. |
| 59f's Business `scope` module | The visibility rule: `visible_collections(person, config, allowance)` returns the shared collections the person's allowance hands out (63a's `collections` field) plus the person's own. The owner sees every shared one and their own. `collection_path` and `graph_db_path` (`operations/collections.cpp:11-13`, `tools/rag_query.cpp:19-21`, `agentloop/graph_context.cpp:157-159`) resolve a name through it: the person's own first, then a visible shared one. A named multi-collection graph is visible only when every member collection is. `rag_query`, `auto_rag`, `--rag`, the recalled decisions, the graph toolset, graph expansion and 59g's discovery all call it. 59f's `narrow_config` gains the person's own collections. |
| The knowledge admin routes (`mux.cpp:183-213`) and the `embed`/`graph` admin twins | Answer the owner's and the shared collections only. A member's own appear in the owner's views as a count and a size. |

**Reference.**

- In-house precedents:
  - The todo board bound per request on `serve` (41d), which the notes tools copy.
  - 59f's `narrow_config` and its collection scope, which the visibility rule extends.
- Siblings:
  - [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs), the personal root, `seed_person` and the personal accessors; this item is gated on it.
  - [63a](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person), the people and the allowance's `collections` field.
  - [63c](allowances-keys-and-usage.md), the allowance whose `collections` hands out shared libraries, and which shows the notes root in a person's access.
  - [63g](private-at-every-writer.md), which writes the notes and analyses this item moves `0600` in `0700` folders.
  - [59f](../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves) and [59g](../../../assistant/cli/MILESTONES.md#2026-11-30--capability-discovery-backlog-item-59g-an-app-asks-once-what-its-scope-lets-it-use): the scope module and the discovery that read through the visibility rule.
  - darwin [10c](../../darwin/macos/v0.2.4/people-screens.md): the people screen that shows a member's notes count and the collections handed out to them.
- External prior art (the spike's reading of their official docs, 2026-11-14): Jellyfin's per-user library access, and Plex's libraries shared per person with its managed and invited home members. Both are the shape of "shared libraries handed out per person". The deliberate divergence is that the owner here never sees a member's own collections' contents, and the docs say plainly that disk access is the limit of that promise.

**Docs when it ships:**

- The commands reference: `knowledge share`, and the notes and file tools' per-person folders.
- DEVELOPER.md: the file rows.

## Testing

Probes and tests use a temporary `APOGEE_HOME` and the mock backend (Constraints, the dev channel).

- **`notes_test` and a served-tools case** — bob's `read_note` of alice's key is not found, and a note written under bob's request lands in bob's root. A file tool under bob's request reads `people/bob/files/`, never `tools.fs_root` or alice's folder.
- **`scope_test`** gains `visible_collections`' table: shared handed out or not, a member's own, the owner, a spanning graph withheld, a name clash refused.
- **The contents watch** ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)'s `leak_test` twin) gains a distinctive string planted in a member's note, record and collection. Every owner listing, admin response, `check` row, log line (with `-v`) and bus event is then searched for it, and none may carry it.
- **The anti-goal** — `chat`, `complete`, `execute` and `task run` with no people configured behave byte for byte as before. A record with no `person` reads as the owner's, and no `people/` appears.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Where do a member's served file tools work? | `[default]` | Under their own `people/<id>/files/` (`0700`), never the owner's `tools.fs_root`, so a Family member's `read` class reads their own files and not the launch folder. Said honestly in the approval line and the people screen: the shell (59f's `write` class) runs as the server Mac's OS account, so a `write` grant reaches whatever that account can. Its folder is where it starts, not a wall, and only the Full preset grants it (63a). |
| How are collection names kept apart, and where do a member's collections live? | `[default]` | A collection's name is unique between the install's shared collections and one person's own. Creating either is refused on a clash, naming the other. A member's own collections and their graphs are files under their root, never config entries. Named multi-collection graphs stay the owner's (config) in this item. |
| Who may share a record into a shared collection? | `[default]` | Sharing a record is its person's act, `knowledge share ID --into COLLECTION`, allowed where their allowance lets them write that shared collection. The owner shares their own records the same way. The owner never marks a member's record shared, because that would need reading it. |
| What does a guest keep? | `[default]` | A guest (a member on Limited with nothing kept) gets no personal root at all. Their sessions run as private chats ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)), and notes, analyses, captures and tasks are refused naming the preset. |
| The personal root, `seed_person`, the personal accessors, and the owner's metadata view of a member's data | `(consumed decision)` | [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) |
| What an allowance's `collections` grants, and whether it grants writing | `(consumed decision)` | 63c |
| The allowance's `collections` field and its presets | `(consumed decision)` | 63a |
| How the people screen shows a member's data | `(consumed decision)` | darwin 10c |

No `[user]` call blocks this item.

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-14 | Specced from the admin-mode and people spike, as part of 63b's whole design. The user's calls that shape this item: the people are a household or a small team, so the design serves both; the owner sees members' metadata, never contents, and whoever controls the server Mac can still read its disk, and that is said honestly; collections are shared libraries handed out per person, plus private ones of a member's own; notes and saved decisions are personal by default; the standing law: remote use is an add-on, and the CLI alone and the Mac app over pipes stay complete with no server ([SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4, "Revised again 2026-11-14"; the full list of the day's calls is in [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)'s Decision log). | the user |
| 2026-11-14 | Placement: people and access is CLI track 63, v0.2.4; 63b was gated on 63a and **split first** into three documents. | the user |
| 2026-11-14 | The model comes from the prior art (the agent's default, from the spike's summary). The owner is implicit, as the OS account owning `APOGEE_HOME` on the server Mac. Members each have an allowance in 59f's `AppScope` shape, with presets (Full, Family, Limited) and a guest as a member on Limited with nothing kept. The owner's data stays where it is today, so an owner-only install is untouched. | default |
| 2026-11-18 | 63b moved here from v0.2.7, when the releases were merged; the id was unchanged. | the user |
| 2026-12-05 | Split from 63b's whole design (`personal-data-has-an-owner.md`, retired) as the second of the three documents its "Split first" listed, with the id 63f. Gated on [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs), whose personal root, `seed_person` and accessors it builds on. 63a's hand-over of a member's own folder for the served file tools lands here. | the user |

## Out of scope

- The people registry, allowances and presets (63a).
- Whose keys pay, usage, and what an allowance's `collections` grants (63c).
- Sessions, attachments, recall, the task ledger and the personal root ([63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)).
- Writing notes and analyses private, and marking their rows private ([63g](private-at-every-writer.md)).
- Encrypting a member's data at rest. The owner's OS account can read the disk, and that is said, not solved.
- Confining the shell beneath the server's OS account. A member's shell starts in their own folder, and that is said, not enforced.
- A member's own named multi-collection graphs.
- Moving existing owner data.
- Several OS accounts on one server Mac, which is already a separate install each.

## Links

- **Blocked by:** — (63b shipped 2026-12-06, [Milestone AY](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs)): the personal root, `seed_person` and the personal accessors · **Blocks:** —
- **Relates to:** [63a](../../../assistant/cli/MILESTONES.md#2026-12-06--people-on-one-server-backlog-item-63a-every-credential-belongs-to-a-person), [63c](allowances-keys-and-usage.md), [63g](private-at-every-writer.md), [62f](../../../assistant/cli/MILESTONES.md#2026-12-05--audit-log-backlog-item-62f-who-changed-approved-or-used-what), [59f](../../../assistant/cli/MILESTONES.md#2026-11-30--paired-apps-with-scopes-backlog-item-59f-an-app-pairs-like-a-device-and-is-held-to-the-scope-the-person-approves), [59g](../../../assistant/cli/MILESTONES.md#2026-11-30--capability-discovery-backlog-item-59g-an-app-asks-once-what-its-scope-lets-it-use), darwin [10c](../../darwin/macos/v0.2.4/people-screens.md); [SPEC.md](../../../assistant/cli/SPEC.md) → Core surfaces 4; ADRs [0001](../../../adrs/cli/layer-enforcement.md), [0002](../../../adrs/cli/mode-parity.md), [0006](../../../adrs/cli/backwards-compatibility.md), [0008](../../../adrs/cli/module-map.md), [0010](../../../adrs/cli/the-shell-is-a-mode.md).
- **Closes:** wall P2.4 of the admin-mode and people spike (2026-11-14); [63b](../../../assistant/cli/MILESTONES.md#2026-12-06--sessions-and-tasks-have-a-person-backlog-item-63b-a-members-chats-recall-and-tasks-are-theirs) and [63g](private-at-every-writer.md) close the rest of P2.
