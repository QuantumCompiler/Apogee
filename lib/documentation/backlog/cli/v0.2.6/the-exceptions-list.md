# CLI-66j · The exceptions list: the only outside programs

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | 🔒 Blocked on 66h |
| **Fix version** | v0.2.6 |
| **Component** | The list of outside programs: its data file, its table in the binary, the SPEC's record of it, and `apogee check`'s rows for it |
| **Labels** | `one-executable` `no-external-dependencies` `outside-programs` `check` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66h](the-no-external-dependencies-rule.md) |
| **Blocks** | — |
| **Reporter** | the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-09 |

---

## Summary

The rule of 2026-12-09 says Apogee depends on nothing outside itself, with one named set of exceptions: programs that cannot be bundled or owned. Today that set exists only as a sentence in the SPEC. This item writes the list down in full, from a measured inventory of every place the CLI starts a program, with the reason each one stays outside. The list becomes a data file that 66h's check reads ("every program started is on the list"), and `apogee check` reports each program on it as present or absent, and as an exception by rule, never as a missing dependency.

## Description

### User story

**As** the owner of Apogee, **I want** one complete, written list of the only outside programs Apogee may start, each with the reason it cannot be bundled or owned, **so that** "no external dependencies" is a rule a build check can hold, and a person running `apogee check` can tell an exception that is theirs to install from a dependency Apogee failed to bring.

### Background

On 2026-12-09 the user reversed the GPLv3 plan: Apogee stays MIT, and everything that ships becomes Apogee's own code over time ([66h](the-no-external-dependencies-rule.md) records the rule). The outside programs Apogee leans on for its own work (git, pdftotext, ffmpeg) are replaced by Apogee's own code in [66e](git-in-process.md), [66d](pdfs-in-process.md) and [66c](media-in-process.md), and Python comes inside Apogee in [66f](bundled-python-runtime.md) and [66g](bundled-python-packages.md).

What is left are programs Apogee starts but can never own. They fall into four kinds:

- **A vendor's own program under the person's own login** (claude, codex, gemini, ollama). Bundling one would turn "the person runs their vendor's CLI" into "a third-party product routes subscription credentials", which the SPEC forbids.
- **The person's own forge login** (gh, glab). Apogee posts a review as the person, through the login they already hold.
- **Part of the operating system or of Apple's developer tools** (xcrun, xcode-select, launchctl, xattr, the shell). These come with the machine, and several of them are the only door to what they do.
- **The person's own choice by nature** (`$EDITOR`, their MCP servers, the commands a shell tool call runs). There is nothing to bundle: which program runs is the person's decision each time.

The SPEC already carries the rule's one sentence ([SPEC.md](../../../assistant/cli/SPEC.md) `:22`, the 2026-12-09 revision): the programs that stay outside are "a **named exceptions list**, the only ones Apogee may start". This item turns the sentence into a table with every row measured, and gives the list a second section, dated and temporary, for the programs track 66 is removing, so the check can be switched on before those items ship.

The list is the CLI's. The Mac app and the mod start a few programs of their own (Evidence 7 and 8); they are recorded here as findings and are not rows.

### Evidence

Measured 2026-12-09, read-only, at HEAD of branch `v0.2.5` (`a480e0f7`). Method: `grep` across `lib/src/cli/source` for `std::system`, `popen`, `posix_spawn`, `exec*`, `fork`, `CreateProcess`, `ShellExecute`, `_spawn`, `WinExec`, then every caller of the spawning seam's four functions, then the Python scripts under `lib/src/cli/assets` for `subprocess`. Paths below are under `lib/src/cli/source/` unless they start with `lib/`.

1. **There are exactly two ways the CLI starts a program.**
   - **The seam**, `infrastructure/platform/child_process.cpp`: `run_foreground` (`:554`, its `posix_spawn` at `:575`), `start_child` (`:596`, its `posix_spawn` at `:751`), and `run_captured` (declared `child_process.h:242`) built on them. `find_on_path` (`child_process.h:208`) resolves a bare name on `PATH`. No other file calls `posix_spawn`, `fork`, `exec*` or `popen`.
   - **One `std::system` call** outside the seam: `presentation/cli/check.cpp:201` (Evidence 3, row `xattr`).
   - **On Windows nothing is started at all.** `start_child` and `run_foreground` refuse with "this build cannot start other programs on Windows yet" (`child_process.cpp:526-544`), `supports_child_processes()` returns false (`:334-339`), and the `std::system` call is inside `#if defined(__APPLE__)` (`check.cpp:193-208`). So every row below is macOS and Linux today; the list must still name Windows programs for when the seam grows a Windows half.

2. **The programs that stay: the exceptions.** One row per program, each verified at the lines given.

   | Program | Where it is started | What needs it | Platform | Kind |
   |---|---|---|---|---|
   | `claude` | `data/backends/claude_cli.cpp:254-255`, `:408-409` (default name `claude_cli.h:115`); version probe `data/backends/provider_probe.cpp:33-37` | The Anthropic subscription backend | macOS, Linux | Vendor CLI |
   | `codex` | `data/backends/codex_cli.cpp:212-213`, `:317-318` (default `codex_cli.h:68`); probe as above, and `codex login status` (`provider_table.cpp:26`) | The OpenAI subscription backend | macOS, Linux | Vendor CLI |
   | `gemini` | `data/backends/gemini_cli.cpp:266-267`, `:464-465` (default `gemini_cli.h:123`); probe as above | The Google subscription backend | macOS, Linux | Vendor CLI |
   | `ollama` | `data/backends/ollama_cli.cpp:179-180` (default `ollama_cli.h:70`); probe as above | The Ollama subscription backend | macOS, Linux | Vendor CLI |
   | `gh` | `business/forge/gh_transport.cpp:55` names it; started at `business/forge/cli_call.cpp:28-33`, resolved at `business/forge/cli_forge.cpp:74-75` | `apogee review` on GitHub, as the person | macOS, Linux | The person's forge login |
   | `glab` | `business/forge/glab_transport.cpp:114` names it; started as `gh` is | `apogee review` on GitLab, as the person | macOS, Linux | The person's forge login |
   | `xcode-select` | `infrastructure/platform/xcode.cpp:104` (`xcode-select -p`) | `check`'s Xcode rows; Apogee in Xcode (track 56) | macOS | Apple's developer tools |
   | `xcrun` | `infrastructure/platform/xcode.cpp:133` (`xcrun xcodebuild -version`), `:147` (`xcrun --find mcpbridge`); and as an MCP server command, `xcrun mcpbridge`, registered at `presentation/operations/mcp_presets.cpp:140-145` | The same; Xcode's own tools offered to Apogee | macOS | Apple's developer tools |
   | `/bin/launchctl` | `infrastructure/platform/launchd.cpp:24` (the path), `:489-495` (the run); callers `presentation/cli/serve_service_cmd.cpp:193`, `uninstall.cpp:285`, `reset.cpp:294` | `apogee serve service` (the server at login), and removing it on uninstall and reset | macOS | Operating system |
   | `xattr` | `presentation/cli/check.cpp:199-201`, through `std::system` (so through `/bin/sh` too) | `check`'s quarantine row | macOS | Operating system |
   | `/bin/sh` | `business/tools/shell.cpp:22-35` (`shell_command`), name at `:159-165`; run at `:197` | The shell tool: a command the model or the person asked for | macOS, Linux | The person's shell |
   | `cmd` | `business/tools/shell.cpp:161` (the name only; never started, Evidence 1) | The shell tool on Windows, when the seam can start programs there | Windows | The person's shell |
   | `$EDITOR`, else `vi` | `presentation/cli/agents_cmd.cpp:267-277`, `presentation/cli/symphonies_cmd.cpp:430-439`, both through `run_foreground` | `agents edit`, `symphonies edit` | macOS, Linux | The person's choice |
   | The person's MCP servers | `business/mcp/transport.cpp:159-174` (`spawn_stdio`: any `mcp_servers.<name>.command`) | Tools from servers the person registered | macOS, Linux | The person's choice |
   | Whatever a shell tool call runs | under `/bin/sh` above | The same | macOS, Linux | The person's choice |
   | `apogee` itself | `presentation/cli/tui_child.cpp:53-56` (`self_command`), used by `acp_cmd.cpp:161`, `serve_cmd.cpp:931`, `:1034`, `bootstrap_cmd.cpp:298`, `update_cmd.cpp:469`; the quantizer child `presentation/cli/models_pull.cpp:3087-3093` | Sessions as children, jobs, bootstrap steps, the update's hand-over | all | Not outside: Apogee's own binary |

3. **Programs the 2026-12-09 spike's list did not name.** Each is small; each needs a row or a recorded reason it has none.
   - **`vi`.** When `EDITOR` is unset or empty, both edit verbs start `vi` (`agents_cmd.cpp:268`, `symphonies_cmd.cpp:431`). It is the system's editor, and belongs on the `$EDITOR` row as its stated fallback.
   - **`cmd`.** Named for Windows at `shell.cpp:161`, never started today.
   - **`taskkill`.** The code-execution server (Python, shipped as an asset) runs `taskkill /F /T /PID` on Windows to stop a run and everything it started: `lib/src/cli/assets/mcp/code_exec_server.py:514`. A Windows system program, started by Apogee's own script, not through the C++ seam. A check that reads only the C++ seam would miss it.
   - **`xcrun mcpbridge` as a server.** `xcrun` is on the spike's list for its probes; it is also the command of the pre-set Xcode MCP server (`mcp_presets.cpp:140-145`), so `xcrun` runs for a session's whole life, not only for a probe.
   - **`git`, started by pip, not by Apogee.** One requirement set installs a package from a pinned commit, and pip fetches it with `git`; Apogee checks for `git` on `PATH` first and says so (`business/training/python_env.cpp:891-900`). This is a program a child starts in turn. It leaves with [66g](bundled-python-packages.md), where no package is installed by pip.
   - **`nvidia-smi` is looked for, never started.** `business/training/trainer.cpp:57` asks only whether it is on `PATH`, to tell an NVIDIA host. A lookup, not a start; it needs a sentence in the list, not a row. `make`, `chmod`, `apt`, `winget` and `brew install ffmpeg` appear only in printed advice (`update_cmd.cpp:194`, `check.cpp:484`, `:3098`), never started.
   - **SearXNG is not a program Apogee starts.** The spike's list names it. Measured: it is a URL in the config (`tools.search`, remedy text at `check.cpp:2071`) that Apogee calls over HTTP; nothing in `business/agent/web_search.cpp` starts a process. It is an outside *service* the person runs, not an outside *program* Apogee starts. The SPEC sentence (`:22`) lists it among "the only ones Apogee may start", which is loose wording.

4. **The programs that leave: track 66 removes them.** None of these may be on the final list.

   | Program | Where it is started | What needs it | Leaves with |
   |---|---|---|---|
   | `git` | `business/tools/git.cpp:1005-1007` (every git tool; hardening flags `:43-54`; the review `fetch` at `:1173`), `data/embedstore/folder_listing.cpp:41-46`, `presentation/cli/complete_sources.cpp:293-298` (called at `:1238`); looked for at `check.cpp:2095`, `:2588` | The git tools, an attached folder's ignore rules, tab completion of refs | [66e](git-in-process.md) |
   | `pdftotext` | `data/embedstore/ingest.cpp:50-57` (`pdftotext -q <path> -`); looked for at `:95` | Reading an attached or ingested PDF | [66d](pdfs-in-process.md) |
   | `ffmpeg`, `ffprobe` | `infrastructure/platform/ffmpeg.cpp:28-34` (the one run), `ffprobe` at `:101`, `ffmpeg` at `:192`–`:1025`; looked for at `:90`, `:94` | Attached audio and video, video and voice output, the composer | [66c](media-in-process.md) |
   | `brew` | `presentation/cli/bootstrap_cmd.cpp:212-214`, `:300-305`, running `check.cpp:4133-4137` (`brew install ffmpeg-full`, `unlink`, `link`); looked for at `bootstrap_cmd.cpp:72` | The bootstrap's captions step, which only installs ffmpeg | [66c](media-in-process.md) |
   | `python3` / `python` from `PATH` | Looked for at `business/training/python_env.cpp:1036`, `:1062-1070`, `presentation/operations/code_exec_server.cpp:55-56`; started at `python_env.cpp:869-871` (`-m venv`) and `:1048-1050` (version probe) | Creating the training environment; running the code-execution server with no environment | [66f](bundled-python-runtime.md) |
   | `pip`, inside the environment | `business/training/python_env.cpp:908-910`, `:920-927` (`python -m pip install`) | Installing the runtime sets | [66g](bundled-python-packages.md) |
   | The environment's own `python` | `business/training/script_runner.cpp:83-84` (every driver), `data/backends/mlx_local.cpp:1166-1167`, `data/backends/mlx_embed.cpp:323-324` | Training, MLX inference, video, voice | Stays a child process; after [66f](bundled-python-runtime.md) it is Apogee's own bundled Python, so it is not an outside program |

   The spike's pointer for git's completion call was `complete_sources.cpp:1234-1238`; the program is set at `:293-295` and `:1238` is one of its callers.

5. **What the SPEC already says about the vendor CLIs.**
   - [SPEC.md](../../../assistant/cli/SPEC.md) `:80`, the principle "A vendor CLI is spawned, never opened": Apogee "never reads that CLI's credentials", and "never modifies or bundles the vendor binary: it is resolved from `PATH` (or an explicit config path), the user installs and logs in themselves".
   - `:51`: "the harness never reads a CLI's credentials or session files, and never causes a vendor's server to start".
   - `:22` (2026-12-09): "the vendor CLIs (never bundled, never reverse engineered)".
   - `:56`: reviews post "through the user's own `gh` or `glab` login — never a token Apogee reads".
   - Held by a build check already: `cli.no_vendor_credentials` (`lib/src/cli/tests/CMakeLists.txt:776-779`, `tests/scripts/cmake/no_vendor_credentials.cmake`).

6. **How `apogee check` reports outside programs today.** There is no one place; each feature has its own row, in its own words, and some programs have none (`presentation/cli/check.cpp`).

   | Program | Row today | Lines | What it says when absent |
   |---|---|---|---|
   | Vendor CLIs | `Providers` › `backend: <name>` | `:887-952` | Warn, with the vendor's install-and-login remedy (`provider_table.cpp:30-40`) |
   | `git` | `Tools` › `git`, and `Attachments` › `git` | `:2089-2101`, `:2587-2590` | Warn "the git tools will fail"; and Ok "walked without its .gitignore" |
   | `pdftotext` | `Attachments` › `pdftotext` | `:2583-2586` | Ok, "not installed ... (install poppler)" |
   | `ffmpeg`, `ffprobe` | `Attachments` › `ffmpeg`; `Video` › `ffmpeg captions`, `ffmpeg h264` | `:2577-2581`, `:3114-3160` | Ok "attached audio and video are refused"; Warn with a `brew`/`apt`/`winget` remedy |
   | The person's MCP servers | `MCP` › `server: <name>` | `:2162-2206` | Fail "command not found on PATH" |
   | `xcrun`, `xcode-select` | `Xcode` rows | `:2223-2310` | Skipped "could not ask Xcode's command-line tools" |
   | `launchctl` | none by name; `Server` › `Background service` reads the agent file | `:1926-1947` | — |
   | `xattr` | `Version` › `quarantine` (it is the probe, not the subject) | `:193-208` | Reads as "not quarantined": a missing `xattr` and a clean binary give the same exit |
   | `gh`, `glab` | **no row** | — | Said only when `apogee review` runs (`cli_forge.cpp:76-82`) |
   | `$EDITOR` | **no row** | — | Said only when an edit verb runs |

   - Tests: `lib/src/cli/tests/presentation/cli/check_test.cpp`: the ffmpeg row `:2031-2062`, the Providers section `:2972-3144`, the ffmpeg abilities `:3256-3309`. **No test names the quarantine row** (`grep quarantine lib/src/cli/tests` is empty): the `std::system` call has no seam to fake.
   - The JSON document's row shape is `section`, `name`, `status`, `detail` and an optional `remedy` (`check.cpp:3902-3912`).

7. **Finding: what the Mac app starts** (`lib/src/darwin/source`). Besides `apogee` itself (`infrastructure/process/ProcessSpawner+macOS.swift:57-100`), one program: **the person's login shell**, `$SHELL` or `/bin/zsh`, run once as `-ilc` to learn the `PATH` a terminal would have (`infrastructure/process/ShellPath.swift:78`, `:118`; `ShellPath+macOS.swift:35`; `LoginShell+macOS.swift:155`). Links and "Show in Finder" go through `NSWorkspace` (`presentation/styles/Components/MarkdownText.swift:53`), which asks macOS to open something and starts no program itself.

8. **Finding: what the mod starts** (`lib/src/mod/src`). Besides `apogee` (`infrastructure/runner/runner.ts:36`, `:54`): **the person's `python3`** for the browser UI's server, from the plugin's option, then `/opt/homebrew/bin/python3`, then `/usr/bin/python3` (`infrastructure/web/python.ts:16-17`), and **`/usr/bin/xcode-select -p`** before the system's Python is asked (`python.ts:20`). The mod's Python is not covered by 66f, which bundles Python inside the CLI.

## Acceptance criteria

- [ ] **Given** the repository, **when** the list's data file is read, **then** it has one entry for each program in Evidence 2 and 3 that Apogee starts (`claude`, `codex`, `gemini`, `ollama`, `gh`, `glab`, `xcode-select`, `xcrun`, `launchctl`, the shell per platform, the editor with its `vi` fallback, `taskkill`), each with its kind, its platforms, the feature that needs it, and one plain sentence saying why it cannot be bundled or owned. `xattr` has no entry: [66h](the-no-external-dependencies-rule.md) reads the quarantine attribute in-process, so that program is no longer started.
- [ ] **Given** the data file, **when** it is read, **then** the two open-ended entries are stated as classes, not names: "a command the person registered as an MCP server" and "a command run through the shell tool", each tied to the one seam that may start it (`business/mcp/transport.cpp`, `business/tools/shell.cpp`).
- [ ] **Given** the data file, **when** it is read, **then** a separate, dated **leaving** section holds `git`, `pdftotext`, `ffmpeg`, `ffprobe`, `brew`, `python3`/`python` from `PATH`, and `pip`, each naming the item that removes it (Evidence 4). No entry there has a "why it cannot be bundled" sentence, because each can be.
- [ ] **Given** an item in Evidence 4 ships, **when** its change lands, **then** its rows leave the leaving section in the same change, and 66h's check fails if the program is still started anywhere.
- [ ] **Given** 66h's check ("every program started is on the list"), **when** it runs against the tree, **then** it passes reading this file, and a new `command.program = "<name>"` whose name is in neither section fails it, naming the file and line.
- [ ] **Given** [SPEC.md](../../../assistant/cli/SPEC.md), **when** it is read after this item, **then** it holds the list as a table (program, kind, why outside), says SearXNG is a service the person runs and not a program Apogee starts, and says the vendor CLIs are never bundled and never reverse engineered.
- [ ] **Given** a machine with none of the listed programs installed, **when** `apogee check` runs, **then** a section named `Outside programs` has one row per listed program for this platform, each `ok` in status (never `warn` or `fail` for absence alone), each detail saying `present` with its resolved path or `absent`, and each saying it is an exception by rule: the person's to install, never something Apogee should have brought.
- [ ] **Given** a configured feature that needs an absent program (a `claude-cli` backend with no `claude`; an enabled MCP server whose command is missing), **when** `apogee check` runs, **then** the feature's own row still warns or fails as it does today (Evidence 6). The new section adds; it replaces no existing row.
- [ ] **Given** `apogee check --json`, **when** the document is read, **then** the new rows carry the same fields as every other row (`section`, `name`, `status`, `detail`, optional `remedy`), and no existing row changes.
- [ ] **Given** a program still in the leaving section, **when** `apogee check` runs, **then** its existing rows (`Tools` › `git`, `Attachments` › `ffmpeg`, `pdftotext`) are unchanged, and it has no row under `Outside programs`.
- [ ] **Given** macOS, **when** `check` runs its quarantine row, **then** no `xattr` program is started (66h's in-process read is in place; if 66h left it for this item, this item makes the same change), and a failed read says "could not ask", not "not quarantined".
- [ ] The full suite is green on all five targets, and every door that carries `check` (the terminal, `--json`, the TUI, machine mode, the network door) shows the new section.

## Constraints

- **A vendor CLI is spawned, never opened; never bundled; never reverse engineered.** ([SPEC.md](../../../assistant/cli/SPEC.md) `:80`, `:51`, `:22`; the user's call, 2026-12-09.) The list names the four vendor CLIs and nothing in this item reads their files, their protocol beyond what each documents, or their binary. `cli.no_vendor_credentials` stays green; the new table gets no exemption from it.
- **The list is closed.** A program not on it is not started. Adding a row is a decision of the user's, recorded with its date in the SPEC and the data file together; an agent never adds one to make a build pass.
- **Absence is never a fault of Apogee's.** A listed program that is not installed is reported as absent, plainly, and only a configured feature that needs it may warn. This keeps the rule honest: Apogee itself needs none of them to run.
- **Probes stay off hot paths** (`cli.no_provider_probes`, `lib/src/cli/tests/CMakeLists.txt:825-828`). The new rows ask only whether a file is on `PATH` (`find_on_path`); they start nothing. A vendor CLI's version still comes from the provider cache.
- **A child's stderr is captured, never inherited** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → the invariant of that name). The quarantine probe starts no child after 66h; `$EDITOR` stays the one documented exception (`run_foreground`).
- **Layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The table lives in the Data layer's contracts, as the provider table lives in `data/backends`; `check` (Presentation) reads it downward. Infrastructure does not learn of it.
- **Mode parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). The section is part of `check`'s one report, so every door that shows `check` shows it, with no door-specific wording.
- **Backwards compatibility** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). No existing `check` row is renamed, moved or removed, and the JSON document only gains rows. A script reading `Providers` or `Attachments` rows keeps working.
- **Interactive turns never open a listening socket** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → the invariant). Nothing here listens; a row never contacts a service (SearXNG's reachability is not probed).
- **Nothing third-party is edited.** The list describes programs; it changes none of them and wraps none of them.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `outside_programs.json` (new) | The list, as data: `exceptions` (name or class, kind, platforms, needed by, why outside, the seam files allowed to start it) and `leaving` (name, the item that removes it, the date the row was written). The one file 66h's check reads. |
| `source/data/contracts/outside_programs.h`, `.cpp` (new) | The same list as a `constexpr` table the binary carries, for `check`. Names, kinds, platforms and reasons only. |
| `tests/data/contracts/outside_programs_test.cpp` (new) | The table and the data file agree, entry for entry, so neither drifts. |
| `source/presentation/cli/check.cpp` | A `check_outside_programs` pass: one row per exception for this host, `present` (the resolved path) or `absent`, with the "exception by rule" wording. The quarantine probe (`:199-201`) no longer starts `xattr`: 66h reads the attribute in-process (a consumed decision; see the Decision log). |
| `tests/presentation/cli/check_test.cpp` | The section's rows with a fake `find_on_path`; absence is `ok`; an existing feature row still warns; the quarantine row with a fake probe, including "could not ask". |
| `source/presentation/cli/agents_cmd.cpp`, `symphonies_cmd.cpp` | No behaviour change. The `vi` fallback gets one named constant shared by both, so the list's row points at one place. |
| `lib/documentation/assistant/cli/SPEC.md` | The list as a table under the 2026-12-09 revision; SearXNG's wording corrected; the leaving section's rule in one sentence. |

The data file, sketched:

```json
{
  "exceptions": [
    {"program": "claude", "kind": "vendor-cli", "platforms": ["macos", "linux", "windows"],
     "needed_by": "the claude-cli backend",
     "why_outside": "Anthropic's own program under the person's own login; never bundled, never reverse engineered",
     "started_from": ["source/data/backends/claude_cli.cpp", "source/data/backends/provider_probe.cpp"]},
    {"class": "mcp-server", "kind": "the-persons-choice",
     "why_outside": "whichever command the person registered",
     "started_from": ["source/business/mcp/transport.cpp"]}
  ],
  "leaving": [
    {"program": "git", "removed_by": "66e", "written": "2026-12-09"}
  ]
}
```

A `check` row, as it would read:

```
Outside programs
  ok  gh      absent -- an exception by rule: your own GitHub login, never bundled; needed only for 'apogee review'
  ok  xcrun   present (/usr/bin/xcrun) -- an exception by rule: part of Apple's developer tools
```

**Reference.** `data/backends/provider_table.cpp` is the precedent for a small fact table that a build check holds to a rule (`cli.no_vendor_credentials`). `tests/scripts/cmake/no_provider_probes.cmake` is the precedent for a structural check with an allowed-files list, the shape 66h's check takes over this file.

**Docs when it ships:** [SPEC.md](../../../assistant/cli/SPEC.md) (the table), [CLAUDE.md](../../../assistant/cli/CLAUDE.md) (the Codebase Map's new files, and a line under the child-process invariant naming the list), [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) (a recipe: "starting a program that is not on the list" answers "you do not; ask the user"), [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no test starts a listed program or reads the host's `PATH`. Every lookup goes through a fake.

- **`outside_programs_test`.** The compiled table equals the data file; every exception has a non-empty reason; no name is in both sections; every `removed_by` names an item whose document exists in the backlog, or the row is gone.
- **`check_test`.** `Outside programs` rows for a macOS, a Linux and a Windows host target; absence never raises the report's failure count; `--json` rows have the standard fields; the existing `Providers`, `Tools`, `Attachments`, `MCP` and `Xcode` assertions pass unchanged.
- **The quarantine row.** Present, absent, and "could not ask", through the new seam. This row has no test today (Evidence 6).
- **66h's check, read against this file** (owned by 66h): passes on the tree; a planted `command.program = "curl"` fails it.
- **Gate:** `make pr-ci` green, and `ctest -R 'check|outside_programs'` in `lib/src/cli/build/<preset>`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Is the list the CLI's only, or does it also cover the Mac app and the mod? | `[default]` | The CLI's. The Mac app's login shell (`$SHELL`, else `/bin/zsh`) and the mod's `python3` and `xcode-select` (Evidence 7, 8) are recorded here as findings; each app gets its own short list in its own queue when 66h's rule is extended to it. The mod's `python3` is the one that matters: nothing in track 66 brings a Python to the mod. |
| How does the list treat the programs track 66 removes, before their items ship? | `[default]` | A dated `leaving` section, one row per program, each naming its item. 66h's check accepts a program in either section. A row leaves in the change that ships its item. The section is empty when track 66 is done, and stays as an empty array so the next removal has a place. |
| Is SearXNG on the list? | `[default]` | No. It is a service the person runs and Apogee calls over HTTP; Apogee starts no SearXNG program (Evidence 3). The SPEC says so in one sentence next to the list, alongside "any server the person configured". |
| `taskkill` on Windows is started by the Python code-execution server, not by the C++ seam. Row or rewrite? | `[default]` | A row (kind: operating system, Windows), with the script named as its `started_from`. 66h's check is told to read the asset scripts' `subprocess` calls too; if 66h scopes its check to C++ only, this row carries a note that it is held by review. |
| `vi` when `EDITOR` is unset: keep the fallback? | `[default]` | Keep. It is on the `$EDITOR` row as its stated fallback, named by one shared constant. |
| Where does the data file live, and in what format? | `[default]` | `lib/src/cli/outside_programs.json`, read by CMake's `string(JSON ...)` in 66h's script and compared with the compiled table by a unit test. 66h may ask for another path. |
| What does 66h's check match: `command.program` assignments, or every string that reaches the seam? | `(consumed decision)` | [66h](the-no-external-dependencies-rule.md) owns the check. This item supplies `started_from` per row so the check can hold "this program, from these files only". |
| Should `check` warn when a listed program is absent and no configured feature needs it? | `[default]` | No: `ok`, with `absent`. Only a configured feature's own row warns. |
| Row names for Windows (`cmd`, `taskkill`) while Windows starts nothing? | `[default]` | Listed in the data file with platform `windows`; `check` on Windows shows one row saying this build starts no other program yet, as `Tools` › `git` does today (`check.cpp:2090-2094`). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-09 | Apogee stays MIT with no external dependencies, a hard rule; the GPLv3 relicensing is cancelled. | the user |
| 2026-12-09 | Programs that cannot be bundled or owned are a named exceptions list: the vendor CLIs (claude, codex, gemini, ollama), gh and glab, Apple's tools (xcrun, xcode-select, launchctl, xattr), the person's shell, `$EDITOR`, the person's MCP servers, SearXNG. | the user |
| 2026-12-09 | The vendor CLIs are never reverse engineered. | the user |
| 2026-12-09 | git, pdftotext and ffmpeg are replaced by Apogee's own code (66e, 66d, 66c); Python is bundled (66f, 66g). None of them is an exception. | the user |
| 2026-12-09 | The inventory found the two start paths are one seam and one `std::system` call, and that Windows starts nothing; the list is written against that. | the spike |
| 2026-12-09 | Found beyond the user's list and proposed as rows or notes: `vi`, `cmd`, `taskkill`, `xcrun mcpbridge` as a server, pip's `git`, `brew`; SearXNG is a service, not a started program. | the spike |
| 2026-12-09 | `xattr` is not on the list. Evidence 3 records it as started today; [66h](the-no-external-dependencies-rule.md) replaces the `std::system` call with an in-process read of the attribute, which removes a program instead of listing one. Where this document's evidence tables show `xattr`, they describe today's tree. | the spike |

## Out of scope

- Removing any program in Evidence 4: that is [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md) and [66g](bundled-python-packages.md).
- The check that holds the list ([66h](the-no-external-dependencies-rule.md)).
- A Windows half of the spawning seam.
- Lists for the Mac app and the mod, and a bundled Python for the mod.
- Any change to how a vendor CLI, `gh` or `glab` is driven, found or advised.
- Probing whether SearXNG or any other service the person configured is reachable.
- The linked libraries ([66k](small-libraries-first-party.md), [66i](dependency-sources-in-the-repo.md)).

## Links

- **Blocked by:** [66h](the-no-external-dependencies-rule.md) · **Blocks:** —
- **Sibling:** [66c](media-in-process.md) · [66d](pdfs-in-process.md) · [66e](git-in-process.md) · [66f](bundled-python-runtime.md) · [66g](bundled-python-packages.md) · [66i](dependency-sources-in-the-repo.md) · [66k](small-libraries-first-party.md) · [66b](linux-ships-alone.md)
- **Relates to:** [SPEC.md](../../../assistant/cli/SPEC.md) → the 2026-12-09 revision, and the principle "A vendor CLI is spawned, never opened"
- **Follows from:** the no-external-dependencies spike, 2026-12-09
