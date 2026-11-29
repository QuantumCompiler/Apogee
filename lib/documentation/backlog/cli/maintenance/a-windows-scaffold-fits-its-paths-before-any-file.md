# CLI-M65 · A Windows scaffold fits its paths before any file

| Field | Value |
|---|---|
| **Type** | 🐞 Bug |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | Maintenance (any time) |
| **Component** | Scaffolds › `agents create` and `mcp create` on Windows (`business/scaffold/agent`, `business/scaffold/mcp_server`), and their HTTP twins |
| **Labels** | `windows` `scaffold` `path-limit` |
| **Epic** | — (maintenance has no track) |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | v0.2.2's pull-request run ([#13](https://github.com/QuantumCompiler/Apogee/pull/13), 2026-11-29), its two Windows rows |
| **Created** | 2026-11-29 |

---

## Summary

CLI-M52's dry run caps a new agent or scaffolded MCP server name at 200 bytes, so each file it writes fits NAME_MAX's 255 bytes per name. Windows does not bound each name. It bounds the whole path at 260 characters (MAX_PATH), and the Windows binary declares no long-path awareness. So the dry run accepts a name whose files cannot be written. Under a common Windows home, an agent's prompt is then written and its schema fails, which is the very failure M52 was built to end. This item measures every path a scaffold will write against Windows' limits in the dry run, refuses before any file, and names the files the scaffold does write in Windows' own spelling.

## Description

### User story

**As** a Windows user creating an agent or an MCP server scaffold, **I want** a name whose files this home cannot hold to be refused before anything is written, naming the limit and the longest name that fits, and the files that are written named as Windows spells a path, **so that** a refusal never leaves half a scaffold behind, and a path I copy from the output reads like every other path on the machine.

### Steps to reproduce

1. On the PR's Windows rows (run 46298654786, at 2aa9f1b6), `scaffold/agent_test`'s "a new name past 200 bytes is refused before any file; 200 is created": `create_agent` with a 200-byte name under the runner's temporary folder.
2. The same run's `scaffold/mcp_server_test` "a missing or broken config, a collision and the cap make no scaffold folder": `create_mcp_server` with a 200-byte name.
3. On a Windows home `C:\Users\alexandra\.apogee`, `apogee agents create` with a 200-byte name. This step is worked from the code's path shapes (Evidence 3); there is no Windows host here to run it.
4. On Windows, `apogee agents create late`, then read its `prompt:` line.

### Actual result

1. `D:\a\_temp\msys64\tmp\apogee-test-scaffold-agent-1911849375-1852\prompts\nnn…nnn.txt.tmp.3510427536: cannot write temporary file: cannot create it`, after the dry run had accepted the name. Nothing was left, because the first write failed.
2. `could not create D:\a\_temp\msys64\tmp\apogee-test-scaffold-mcp-3864399117-1860\mcp\mmm…mmm: No such file or directory`.
3. The prompt's temporary file is 254 characters and is written. The schema's is 262 and fails. So the prompt is left behind, and the refusal names it: `… (the prompt was written to …; run it again with --force to replace it)`.
4. `prompt: C:\Users\…\.apogee\prompts/late.txt`, with both separators in one path.

### Expected result

1–3. Each name is refused by the dry run, before any file, the config's bytes unchanged, in one line naming Windows' limit, the path that would pass it, by how many characters, and the longest name this home holds. Every name that fits is created as today.
4. `prompt: C:\Users\…\.apogee\prompts\late.txt`, and the same spelling in every line naming a scaffold's file.

### Background

[CLI-M52](../../../assistant/cli/MILESTONES.md#2026-11-27--a-refused-scaffold-writes-nothing-maintenance-item-m52-a-refused-agent-or-mcp-scaffold-writes-nothing) (2026-11-27) made both scaffolds refuse before the first byte. It reads the config as the edit will, caps a new name at 200 bytes, and runs the very add its locked edit runs. Its cap was [CLI-M46](../../../assistant/cli/MILESTONES.md#2026-11-27--a-collection-the-config-cannot-hold-is-refused-before-it-is-written-maintenance-item-m46-a-collection-the-config-cannot-hold-is-refused-before-it-is-written)'s, which recorded that "Windows' path limit was not measured, so new names keep a margin". M52 left "the 201-byte names … in the unit cases" to CI's Windows rows. That run happened on the v0.2.2 pull request: the 201-byte refusal held, and every 200-byte create failed. [The run's fix](../../../assistant/cli/MILESTONES.md#2026-11-29--v022s-pull-request-run-one-rendering-fix-and-the-tests-held-to-every-build) (commit 371635ca) guarded the four creates off Windows and named this item's gap under **Not done**.

The Windows binary carries a manifest since [57j](../../../assistant/cli/MILESTONES.md#2026-11-01--windows-text-and-console-backlog-item-57j-on-windows-non-ascii-names-and-text-work-ctrl-c-takes-three-presses-and-a-classic-console-shows-plain-text) (`source/apogee.manifest`), which sets the UTF-8 code page. It does not declare `longPathAware`, so Windows holds every file call this process makes to MAX_PATH whatever the machine's registry says.

### Evidence

1. **The run** (2026-11-29, PR #13, run 46298654786; `unit tests windows-x64` and `unit tests windows-arm64` failed the same four cases):
   - `scaffold/agent_test.cpp:373` (200 bytes created) and `:435` (a 210-byte hand-written entry replaced under `--force`): `… prompts\<name>.txt.tmp.<n>: cannot write temporary file: cannot create it`. The paths, counted from the log, are 292 characters for the 200-byte prompt.
   - `scaffold/mcp_server_test.cpp:195` and `:258`: `could not create …\mcp\<name>: No such file or directory`. The 200-byte directory is 267 characters.
   - The macOS and both Linux rows created all four: NAME_MAX holds there.
2. **Root cause** (2026-11-29, read in `lib/src/cli/source/`):
   - **The cap's reason is NAME_MAX.** `business/scaffold/agent.h:57-61` states it: "the schema's temporary file, `<name>-output.json.tmp.<10 digits>`, then fits NAME_MAX's 255". `mcp_server.h:38-41` takes the same cap, and `data/contracts/collection_name.h:61-65` records Windows as unmeasured.
   - **The dry run never measures a path.**
     - `agent.cpp:166-178` checks the cap and the add.
     - The paths are built after it: `agent.cpp:186` `result.prompt_path = home / prompt_relative` and `:193` the schema's.
     - The prompt is written first, then the schema (`agent.cpp:211-218`), and a failure after the first write leaves what it wrote and names it (`:232-241`).
     - `mcp_server.cpp:302` sets the directory, `:315` checks the cap, `:331` creates the directory, and `:341-343` writes `server.py`, `test_server.py` and `README.md`.
   - **Every write adds up to 15 characters.** `data/contracts/config_edit.cpp:4464-4466` writes each file through a sibling `<file>.tmp.<std::random_device()>`: `.tmp.` and up to ten digits.
   - **MAX_PATH binds.** `source/apogee.manifest` has no `longPathAware` element. Microsoft documents MAX_PATH as 260 including the terminating NUL, so 259 characters, and 248 for `CreateDirectoryW` (room for an 8.3 name). Both count UTF-16 code units.
   - **The mixed separators.** `harness::bundled_prompt_relative_path` returns `prompts/<name>.txt` (`data/contracts/assets.cpp:40-46`): the config's own relative spelling, with `/`. `std::filesystem`'s `/` on Windows joins with `\` and keeps the `/` inside the operand. So `result.prompt_path.string()` is `…\.apogee\prompts/late.txt`, which `presentation/cli/agents_cmd.cpp:193-195` prints and the lock's words carry. The run's `agent_test.cpp:391` and `:393` failed on exactly that spelling. 371635ca now expects the core's join.
3. **Blast radius** (2026-11-29, arithmetic over the code's path shapes; the home is `%USERPROFILE%\.apogee\`, `C:\Users\<user>\.apogee\`):

   | User name | Home | Longest agent name that fits | Longest MCP server name that fits |
   |---|---|---|---|
   | `t` (1) | 19 | 205 | 206 |
   | `taylor` (6) | 24 | 200 | 201 |
   | `alexandra` (9) | 27 | 197 | 198 |
   | `firstname.lastname` (18) | 36 | 188 | 189 |

   The agent's bound is the schema's temporary file (`schemas\<name>-output.json.tmp.<10>`). The MCP server's is `test_server.py`'s temporary file. From a 7-character user name up, some names the cap accepts fail. Between the prompt's bound and the schema's (8 characters), the prompt is written and left. A longer `APOGEE_HOME` narrows it further.
4. **What already works:**
   - On macOS and Linux, NAME_MAX is the bound and the cap holds; the 200-byte creates pass.
   - The 201-byte refusal holds on every row.
   - In the runner's four cases nothing was left, because the first write failed.
   - `POST /v1/admin/agents`' view names the files with `generic_string()` (`presentation/httpserver/admin_agents.cpp:161-162`), so `/` throughout.
   - The MCP scaffold joins its directory a component at a time, so `\` throughout.

## Acceptance criteria

- [ ] **Given** a Windows home where a new agent's or MCP server's longest written path, its temporary suffix included, passes Windows' limit, **when** `agents create`, `mcp create` or their HTTP twins run, **then** they are refused before any file in one line naming the limit, the path, the excess and the longest name this home holds, and the config's bytes and the home's files are unchanged.
- [ ] **Given** the four cases 371635ca guarded off Windows (`agent_test` 200 bytes and 210 bytes under `--force`, `mcp_server_test` the same), **when** they run on the Windows rows, **then** each expects that refusal with nothing written, and each still creates on macOS and Linux; the `#if !defined(_WIN32)` guards are gone.
- [ ] **Given** a home whose length lets an agent's prompt fit and its schema not (the `alexandra` row's 197–200 bytes), **when** the agent is created, **then** it is refused by the dry run and no prompt is ever written.
- [ ] **Given** an entry already in the config whose files cannot fit, **when** it is replaced under `--force`, **then** it is refused before any file too: the cap exempts an existing name, the path limit cannot.
- [ ] **Given** Windows, **when** `agents create late` runs, **then** its `prompt:` and `schema:` lines, and every refusal naming a scaffold's file, spell each path with `\` throughout.
- [ ] **Given** macOS or Linux, **when** any scaffold runs, **then** every output byte and every accepted name is as today.

## Constraints

- **Before any file** ([CLI-M52](../../../assistant/cli/MILESTONES.md#2026-11-27--a-refused-scaffold-writes-nothing-maintenance-item-m52-a-refused-agent-or-mcp-scaffold-writes-nothing)): the measure is part of the dry run, after the add's check and before the first write.
- **One rule, two scaffolds** ([ADR 0002](../../../adrs/cli/mode-parity.md)): both cores ask the same function, and the HTTP twins reach it through the cores.
- **Windows' units:** a path is measured as Windows counts it, in UTF-16 code units of the native path (`std::filesystem::path::native().size()` on Windows), so an accented home is counted right.
- **The writer's suffix, not a copy of it:** the temporary suffix's widest form is declared where `write_file_atomically` makes it, and read from there.
- **The cap stays** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)): 200 bytes for a new name everywhere, an existing longer entry still loading. The path limit is an additional rule, on Windows only.
- **The house voice:** the refusal is the run's last stderr line (`apogee agents: …`, `apogee mcp: …`), one line, the path written as Windows spells it.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `source/infrastructure/platform/platform.h/.cpp` | `struct PathLimits { std::size_t file; std::size_t directory; }`; `native_path_limits()`, which returns 259 and 247 on Windows and no limit elsewhere; and `path_length_excess(path, is_directory, limits)`, the characters by which the native path passes its limit, or 0 |
| `source/data/contracts/config_edit.h/.cpp` | `kAtomicTempSuffixMax`, the widest `.tmp.<n>` `write_file_atomically` appends (15), next to where it builds the name |
| `source/business/scaffold/agent.cpp` | After the dry run's add: measure `home / prompt_relative` and, with a schema, `home / schema_relative`, each plus the suffix, and refuse with the excess and the longest name that fits; build `result.prompt_path` and `result.schema_path` with `.make_preferred()` |
| `source/business/scaffold/mcp_server.cpp` | The same for the directory (against the directory limit) and each of its three files plus the suffix |
| `source/business/scaffold/agent.h`, `mcp_server.h` | Each create takes the limits (defaulting to `platform::native_path_limits()`), so a test can apply Windows' on any host; the cap's comment names both bounds |
| `tests/business/scaffold/agent_test.cpp`, `mcp_server_test.cpp` | The guards gone; the cases as Testing says |
| `tests/infrastructure/platform/platform_test.cpp` | The rule at its boundaries |

The refusal, for an agent: `agent name '<name>' needs <path> (<n> characters), past the <limit> Windows holds a path to -- a name of at most <k> bytes fits this home`, where `k` is the name's length less the excess. The excess is counted in UTF-16 units, and `k` is then the largest UTF-8 length that fits: for an ASCII name, one byte per unit. An MCP server's says `MCP server name '<name>'`. A directory's limit is said as the directory limit.

The longest name that fits is worked from the same shapes, so the words and the check cannot disagree. Nothing changes off Windows: `native_path_limits()` imposes none there, and `make_preferred()` does nothing on POSIX.

**Reference.** CLI-M52's dry run is the precedent this extends. The suffix comes from `write_file_atomically`. 57j's manifest is the element this item deliberately does not change (Open questions).

**Docs when it ships:**
- MILESTONES: the item's entry, and a revision line on M52's cap.
- CLAUDE.md: if the "refused before any file" rule is recorded there, it names the path limit.
- tools.md: unchanged.

## Testing

Hermetic, as every scaffold test: a temporary home of the test's own, no network.

- **`platform_test`:**
  - `path_length_excess` with Windows' limits on every host: a 259-character file fits and 260 passes by 1; a 247-character directory fits and 248 passes;
  - a home holding `é` and an emoji is counted in UTF-16 units, where the native path is wide;
  - `native_path_limits()` imposes nothing off Windows.
- **`scaffold/agent_test`, `mcp_server_test`** (`[M65]`, the regression fixture):
  - the four cases 371635ca guarded, unguarded: on Windows, the runner's temporary folder makes each a refusal, with `files_besides_config` empty and the config's bytes kept; elsewhere each creates;
  - on every host, with Windows' limits passed in and the home padded to pass them by a known count: the refusal's words exactly, the longest name that fits, and that name then created;
  - a home padded so the prompt fits and the schema does not: no prompt written;
  - `--force` over a long existing entry refused the same way.
- **`agents_test`** (CLI): on Windows, `agents create late`'s `prompt:` and `schema:` lines end `prompts\late.txt` and `schemas\late-output.json`; elsewhere byte for byte as today.
- **Gate:** `lib/scripts/cicd.sh --app cli --test`, then the pull request's Windows rows, which run the Windows halves.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Are the limits 259 for a file and 247 for a directory? | `[default]` | Yes, from Microsoft's documentation of MAX_PATH (260, the NUL included) and `CreateDirectoryW` (248). The Windows rows confirm them: each boundary case is built to land on the limit. |
| Should the manifest declare `longPathAware` instead, or as well? | `[default]` | No, not in this item. It lifts the limit only where the machine's `LongPathsEnabled` registry value is set, which Apogee cannot treat as a promise. It also reaches every file call the process makes, SQLite's, llama.cpp's and the Python children's among them, each of which would need proving. If wanted, it is its own item, and this rule then reads the effective limit. |
| Do collections, graphs, datasets and symphonies get the same measure? | `[default]` | Not here. Their shapes are shorter (`embeddings\<name>.db-journal` is the longest, 11 characters past the name), they were not measured, and none failed on the run. Out of scope names them for their own item. |
| Is the `--force` replacement of an existing long entry refused too? | `[default]` | Yes, before any file: the cap exempts an existing name (ADR 0006), and the path limit cannot be exempted. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-11-29 | Diagnosed from the PR's Windows rows and the code: the cap is NAME_MAX's, while Windows bounds the whole path at MAX_PATH; the binary declares no long-path awareness; under a 9-character user name the agent's prompt is written before its schema fails | the investigation |
| 2026-11-29 | The path limit and the mixed separators are one item: both are the paths the scaffold computes for its files (`agent.cpp:186`, `:193`), measured and named in one place | the investigation |
| 2026-11-29 | The four creates 371635ca guarded off Windows are this item's regression fixture, unguarded when it ships | the investigation |
| 2026-11-29 | Specced as a CLI Maintenance item, M65 | the user ("Do this task here", from the card that named the CLI's Maintenance queue) |

## Out of scope

- Declaring `longPathAware` in the manifest (Open questions).
- The same measure for collections, named graphs, datasets and symphonies on Windows.
- Every other print of a config-relative path joined to the home on Windows. `check`'s Agents rows print the relative path alone.
- macOS and Linux, where NAME_MAX is the bound and the cap holds.

## Links

- **Blocked by:** — · **Blocks:** —
- **Sibling:** [CLI-M66](graph-build-finds-a-listed-tree-however-it-is-spelled.md), the other path-spelling finding from the same run.
- **Follows from:**
  - [v0.2.2's pull-request run](../../../assistant/cli/MILESTONES.md#2026-11-29--v022s-pull-request-run-one-rendering-fix-and-the-tests-held-to-every-build) (commit 371635ca), its **Not done**;
  - [CLI-M52](../../../assistant/cli/MILESTONES.md#2026-11-27--a-refused-scaffold-writes-nothing-maintenance-item-m52-a-refused-agent-or-mcp-scaffold-writes-nothing), whose guarantee this restores on Windows;
  - [CLI-M46](../../../assistant/cli/MILESTONES.md#2026-11-27--a-collection-the-config-cannot-hold-is-refused-before-it-is-written-maintenance-item-m46-a-collection-the-config-cannot-hold-is-refused-before-it-is-written), the cap's origin.
- **Relates to:** [57j](../../../assistant/cli/MILESTONES.md#2026-11-01--windows-text-and-console-backlog-item-57j-on-windows-non-ascii-names-and-text-work-ctrl-c-takes-three-presses-and-a-classic-console-shows-plain-text), the Windows manifest.
