# CLI-66e · git read in-process

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.6 |
| **Component** | The git toolset (`git_status`, `git_log`, `git_diff`, `git_show` and the review fetch), the folder listing's `.gitignore`, branch and remote completions, `check`'s git rows |
| **Labels** | `one-executable` `libgit2` `git-tools` `split-first` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | The one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Every git read Apogee makes today starts the `git` found on `PATH`: the git toolset, an attached folder's `.gitignore` and the shell's branch and remote completions. Without git the tools fail and an attached folder is walked whole. This item links libgit2 (GPLv2 with a linking exception) into the binary and reads repositories in-process, keeping every guard the `-c` hardening and the review fetch's host gate give today, each pinned by today's tests. It closes the spike's wall **W5**.

## Description

### User story

**As** someone who installs Apogee on a machine that has no git, or a different git than the one the tests ran against,
**I want** the git tools, an attached folder's ignore rules and the completions to work from Apogee alone,
**so that** nothing about reading a repository depends on a program I installed separately, or on its version.

### Background

The user asked on 2026-12-05 to "take all of the dependencies for this project and make them not a dependency — bundle everything together in the application as one executable". The spike found the binary already ships alone for everything but a handful of external programs, and git is one of them. The user's calls (Decision log): every feature ships inside Apogee; the work is v0.2.6, track 66.

libgit2's linking exception means this item needs no licence change, so it is not gated on [66a](relicense-to-gplv3.md).

The design's shape: one new Data-layer module wraps libgit2 (open a repository, status, log, diff, show, ignore checks, refs and remotes, the one fetch) and every caller asks it instead of building a `git` command line. A large share of today's hardening exists because the git program runs other programs (hooks, `core.fsmonitor`, external diff and textconv drivers, filter drivers, `gpg.program`, lazy fetches from a promisor remote, a submodule's own git). libgit2 runs none of these. That makes the guards true by construction rather than by flag, but the tests that prove them stay and keep passing: each is a behaviour the model's reads must keep, not a git flag.

What does not go away: the root confinement (a repository the model names must be inside the file tools' root, and links out of it are refused), the review fetch's judgement of the remote before anything is sent (the host gate, the fetch-setting refusals, the transport fence, the folder-remote path checks), and the person's own settings outside the root still being read.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): `otool -L` on `apogee 0.2.4 (4a36f5de, 2026-12-05)` (60,927,000 bytes), `check` and `check --fix` in a scratch `APOGEE_HOME`, and the source read at `4a36f5de`.

1. **W5 — git is a child, found on PATH.** The toolset builds every command at `lib/src/cli/source/business/tools/git.cpp:1004-1034` (`invoke`: `command.program = "git"` at `:1007`, `GIT_NO_LAZY_FETCH=1` at `:1009-1018`, `GIT_CONFIG` dropped for `config` reads at `:1019-1026`), with the hardening `-c` list `kGitHardening` at `:43-53` (its rationale in the comment above it) and `kDiffHardening` at `:62-63`. The four tools are registered at `:2092` (`git_status` `:2130`, `git_log` `:2145`, `git_diff` `:2209`, `git_show` `:2319`).
2. **The review fetch's host gate (57x).** `ReviewFetch::fetch` (`git.cpp:1125-1182`) judges the remote before git runs: the host asked about once (`:1136-1146`, `host_refusal` `:1072-1077`), only the judged transport allowed (`:1148-1163`, `fetch_fence_transports`), `fetch.uriProtocols=` empty (`:1165-1173`), the repository's own fetch settings refused (`:1202-1241`), folder remotes resolved and split-checked (`:1281-1360`, `local_path_host_split` `:1091`).
3. **The folder listing.** `lib/src/cli/source/data/embedstore/folder_listing.cpp:36-47` (`run_git`, which answers nothing when `find_on_path("git")` is empty, `:38`) runs `rev-parse --is-inside-work-tree` (`:75`), `check-ignore -q .` (`:81`), `ls-files -z --cached --others --exclude-standard` (`:111`) and `ls-files -z --others --ignored …` (`:196`).
4. **Completions.** `lib/src/cli/source/presentation/cli/complete_sources.cpp:289-303` (`git_lines`, `command.program = "git"` at `:291`), used for branches (`for-each-ref … refs/heads`, `:1183`) and remotes (`remote`, `:1187`).
5. **Sites the spike's inventory did not list** (found writing this ticket, source read 2026-12-05):
   - `check`'s Tools row, `presentation/cli/check.cpp:1654-1667` (`found on PATH`, or `not found on PATH -- the git tools will fail` with `install git, or add git to tools.disabled`), and its Attachments row, `check.cpp:2152-2155`.
   - The toolset is offered only where the build can start programs (`business/tools/toolsets.cpp:76-90`, `options.child_processes`), and `platform::supports_child_processes()` is `false` on Windows (`infrastructure/platform/child_process.cpp:334-340`): **the git tools are not offered on Windows today**, and `check` says so (`check.cpp:1655-1659`).
   - `business/training/python_env.cpp:892-900`: pip needs git to build the opt-in `mlx-video` set from its pinned commit. That is pip's git, not Apogee's; [66g](bundled-python-packages.md) retires it with a pinned wheel.
6. **In the sandbox** (`check.txt`): `ok git found on PATH` (Tools) and `ok git found -- an attached folder inside a repository leaves out what git ignores` (Attachments), from this Mac's git.
7. **Size.** git's Homebrew Cellar: 63 MB (measured). libgit2 linked statically: about 1.5–3 MB on the binary (**estimate**, not measured).
8. **Licence.** git is GPL-2.0-only; libgit2 is GPLv2 with a linking exception, which permits linking into a program under any licence.
9. **The tests that pin today's behaviour.** `lib/src/cli/tests/business/tools/git_test.cpp` (4,006 lines, 56 cases), among them: `"no git tool writes the index or runs a hook, where plain git diff does both"` (`:973`), `"only the repository's own filter drivers are switched off, each by name"` (`:505`), `"git_diff never diffs inside a submodule, so the submodule's own config runs nothing"` (`:824`), `"a repository the model names must be inside the root, and one outside is never read"` (`:328`), `"a network remote is asked about by its host, once, before anything is sent"` (`:1687`), `"no git tool fetches a missing object from a promisor remote by its name"` (`:2216`), `"the repository's own fetch settings are named, the person's left alone"` (`:2506`), `"the review fetch's protocol fence names every transport the installed git ships"` (`:2859`), `"a file git_status reads, linked to any outside file, is refused and never shown"` (`:3064`), `"hooks, lfs and annex linked out, links landing inside and a loop of them still read"` (`:3285`).

### Split first

The grooming produces two documents before anything is built:

1. **66e1 — the toolset on libgit2.** libgit2 pinned and built static (`cmake/ApogeeDependencies.cmake`), the new Data module and its `modules.cmake` row, the four tools and the review fetch moved onto it, `check`'s Tools row. Every case in `git_test.cpp` kept or replaced by a case that proves the same behaviour against the in-process reader; the cases that prove a git flag rather than a behaviour (the transport fence "every transport the installed git ships") rewritten against what libgit2 is built with.
2. **66e2 — the listing and completions on the same module** (🔒 66e1). `folder_listing.cpp` and `complete_sources.cpp` ask the module; `check`'s Attachments row says built in.

## Acceptance criteria

- [ ] **Given** a sandbox with no `git` on `PATH` (an empty `PATH` dir for the run), **when** a chat uses `git_status`, `git_log`, `git_diff` and `git_show` on a fixture repository, **then** each answers as it does today with git present, and no process named `git` is started (the child-process seam records none).
- [ ] **Given** a fixture repository with a hook, `core.fsmonitor`, a filter driver, an external diff and a textconv driver configured, a submodule with its own such config, and a partial clone missing an object, **when** every git tool runs, **then** no program is started, the index's bytes and mtime are unchanged, and the missing object is reported missing, never fetched.
- [ ] **Given** a review with a network remote, **when** the fetch runs, **then** the host is asked about once before anything is sent; a refused host sends nothing and the note is `Not fetched: permission to reach <host> was not given, …` as today; a repository whose local config sets the fetch settings refused today is refused with today's words.
- [ ] **Given** a repository outside the file tools' root, or a file or ref linked out of it, **when** a tool names it, **then** it is refused with today's words and nothing outside is shown.
- [ ] **Given** an attached folder inside a repository and no `git` on `PATH`, **when** it is listed, **then** what git would ignore (`.gitignore`, `.git/info/exclude`, the person's `core.excludesFile`) is left out, the same file set today's `ls-files … --exclude-standard` gives on the fixture.
- [ ] **Given** a shell in a repository with no `git` on `PATH`, **when** a branch or remote is completed, **then** the candidates are today's.
- [ ] **Given** a fresh home, **when** `apogee check` runs, **then** the git rows say built in (with libgit2's version), and no row tells the person to install git.
- [ ] **Given** a Windows build, **when** the toolsets are registered, **then** the four read tools are offered (they start no program), and `check` no longer says they are not offered; a fetch that would need a child (an `ssh` remote) is `Not fetched` with the reason.
- [ ] `cli.no_listen_symbols` stays green with libgit2 linked, and the full suite is green on all five targets.

## Constraints

- **The binary ships alone** ([SPEC.md](../../../assistant/cli/SPEC.md), Revised 2026-12-05; `CMakeLists.txt:98`). libgit2 and the libraries it needs (its bundled zlib or the binary's, its own regex and HTTP parser) link statically; no shared library is added to `otool -L` or `ldd`.
- **Every guard stays, each pinned by today's tests.** A test may change how it proves a behaviour; it may not drop the behaviour. In particular: no read writes the index or runs a program; the root confinement and every link-out refusal; the review fetch's judgement before anything is sent, its host asked about once per call, and the person's own settings outside the root still read.
- **No listener** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants; `cli.no_listen_symbols`). libgit2 is built with no server-side code, and the symbol scan covers it like every other linked library.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The wrapper is one Data-layer module; Business (`tools`), Data (`embedstore`) and Presentation (`cli`) link it. libgit2's headers do not leak past it.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). The tools answer the same over every door that offers them; nothing about a door changes.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The tools' names, parameters and result shape are unchanged; `tools.disabled: [git]` still switches the toolset off.
- **Platform `#ifdef`s only in `infrastructure/platform/`** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Platforms).

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `cmake/ApogeeDependencies.cmake` | `FetchContent_Declare(libgit2 …)` at a pinned release archive with its `URL_HASH`, `SYSTEM`, static, `BUILD_TESTS`/`BUILD_CLI` off, `USE_SSH=exec` (the person's own `ssh`, as git uses it today), HTTPS per platform as the open question below records, no server code. |
| `cmake/modules.cmake` | A new Data module (working name `gitrepo`) in `APOGEE_LAYER_data`, `set(APOGEE_LINKS_gitrepo platform)`; `tools`, `embedstore` and `cli` gain it. |
| `source/data/gitrepo/` (new) | The wrapper: open a repository (with today's discovery from a subfolder, a linked worktree or a submodule), status, log, diff (rename detection on, as git's default), show, ignore checks, branches, remotes, and the one fetch with a transport and certificate callback the review fetch judges through. |
| `source/business/tools/git.cpp` (`:1004-1034` and every caller of `invoke`) | The four tools and `ReviewFetch` (`:1125-1374`) read through the module; `kGitHardening`, `kDiffHardening` and the `GIT_NO_LAZY_FETCH`/`GIT_CONFIG` handling go, their comments replaced by one stating why each guard holds by construction; `confine_submodules`, the root checks and the fetch's judgement stay. |
| `source/business/tools/toolsets.cpp` (`:76-90`) | The git toolset no longer needs `child_processes`. |
| `source/data/embedstore/folder_listing.cpp` (`:36-120`, `:196`) | 66e2: the listing asks the module (status with untracked and ignored, ignore checks). |
| `source/presentation/cli/complete_sources.cpp` (`:289-303`, `:1183-1187`) | 66e2: branches and remotes from the module, discovered from the working directory as `git` was. |
| `source/presentation/cli/check.cpp` (`:1654-1667`, `:2152-2155`) | The rows say built in, with libgit2's version; the `install git` remedy and the Windows "not offered" sentence go. |
| `tests/business/tools/git_test.cpp` | Every case kept against the in-process reader; fixtures built through the module (or the test helpers over it), never the `git` program, so the suite runs on a host without git. |
| `tests/data/gitrepo/` (new) | The module's own cases. |

**Reference.**
- In-house precedents: mbedTLS and cpp-httplib fetched, pinned and linked static in `cmake/ApogeeDependencies.cmake:320-375`; `cli.no_listen_symbols` over every linked library.
- Prior art: libgit2 (the library behind several Git GUIs and hosted services). Deliberate divergence: none of git's program-starting extension points (hooks, drivers, helpers other than the one credential callback below) is wired.

**Docs when it ships:**
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Key dependencies: libgit2 joins the statically linked list.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): the new module, its row in the module map, the dependency.
- [tools.md](../../../reference/cli/tools.md): the git tools need no git installed, and are offered on Windows.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) records the change.

## Testing

Hermetic: fixture repositories under a temporary directory, no network (network remotes are judged and refused before any send, as today), real weights never.

- **`tests/business/tools/git_test.cpp`** — all 56 cases green against the in-process reader with `PATH` holding no `git`; the ten named in Evidence 9 in particular.
- **No child is started.** The child-process seam's recorder (or a `PATH` with a `git` that fails loudly when run) proves no `git`, hook, driver or `gpg` runs during any tool call.
- **The index is untouched.** Its bytes and mtime before and after every read tool on a dirty work tree.
- **Folder listing** — `tests/data/embedstore/` (folder listing cases): the file set equals today's on a fixture with `.gitignore`, `info/exclude`, a global excludes file, a nested repository and an ignored directory (66e2).
- **Completions** — `tests/presentation/cli/complete_sources_test.cpp`: branches and remotes from a fixture (66e2).
- **`check`** — `tests/presentation/cli/check_test.cpp`: the rows say built in.
- **Static and no-listen** — the packaging check's dependency listing shows no new shared library; `cli.no_listen_symbols` green.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| Which TLS does libgit2's HTTPS fetch use? | `[default]` | The same as curl after [66b](linux-ships-alone.md): on Linux the mbedTLS already in the binary over the system certificate bundle; on macOS the system's; on Windows the system's (WinHTTP). No second TLS library is linked. |
| How does an `ssh` remote fetch? | `[default]` | `USE_SSH=exec`: libgit2 runs the person's own `ssh`, so their config, agent and `known_hosts` apply exactly as with git today. The person's `ssh` stays theirs, as their `gh`/`glab` logins do. Where no child can start (Windows today), an `ssh` remote is `Not fetched` with that reason. |
| A private `https` remote whose credentials git found through a credential helper: what happens? | `[default]` | libgit2 runs no helper on its own. The fetch's credential callback speaks git's credential-helper protocol to the helper the person's **global** config names (never a repository-local `credential.` key, which the gate already refuses); with none, the remote is `Not fetched` naming why. Public `https`, `ssh`, `git` and folder remotes are unaffected. |
| Must the tools' text match git's byte for byte? | `[default]` | Where today's tests pin text, yes; elsewhere the shape (headers, hunks, one commit per entry) matches and any difference is listed in the item's MILESTONES entry. The tools' contract is their parameters and result shape, not git's porcelain. |
| Which libgit2 release? | `[default]` | The newest release on the build day, pinned by archive hash; a later one is a deliberate bump, as llama.cpp's is. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: every feature ships inside Apogee, not only the everyday ones. | the user |
| 2026-12-05 | Placement: a new later release, v0.2.6, CLI track 66. | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 ([66a](relicense-to-gplv3.md)); recorded in [SPEC.md](../../../assistant/cli/SPEC.md) (Revised 2026-12-05). This item does not wait on it: libgit2's linking exception needs no licence change. | the user |
| 2026-12-05 | libgit2 rather than linking git itself: git has no supported library form, and libgit2's exception keeps this item ungated. | the spike |
| 2026-12-05 | Split first: the toolset (66e1), then the listing and completions (66e2). | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |

## Out of scope

- pip's use of git to build `mlx-video` (`python_env.cpp:892-900`): [66g](bundled-python-packages.md) retires it with a pinned wheel.
- The person's `gh`/`glab` logins for `apogee review` ([SPEC.md](../../../assistant/cli/SPEC.md) → Code review): theirs, unchanged.
- Any git write (commit, push, checkout): the toolset reads, and stays a reader.
- The shell toolset on Windows: it still needs a child.

## Links

- **Blocked by:** — · **Blocks:** —
- **Relates to:**
  - [66a](relicense-to-gplv3.md): the relicence and the third-party notices, which list libgit2 and its licence.
  - [66b](linux-ships-alone.md): Linux's TLS, which the fetch shares.
  - [66c](ffmpeg-in-process.md), [66d](pdfs-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md): the track's other walls.
