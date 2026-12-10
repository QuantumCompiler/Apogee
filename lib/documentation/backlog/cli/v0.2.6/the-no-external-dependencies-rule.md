# CLI-66h · The rule: no external dependencies, MIT kept

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.6 |
| **Component** | A new ADR (`adrs/cli/`), a component manifest and notices asset compiled into the binary, a new `apogee licenses` verb, the release packaging (`package.sh`, the Mac app's and the mod's zips), and three whole-tree checks in `lib/src/cli/tests` (licences, build-time fetches, programs started) |
| **Labels** | `licence` `one-executable` `build-checks` `release-packaging` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | — |
| **Blocks** | [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md) |
| **Reporter** | the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-09 |

---

## Summary

By the user's call of 2026-12-09 Apogee stays MIT and depends on nothing outside its own executable, as a hard rule. Nothing in the repository states that rule or holds a change to it today: the build fetches 24 source trees from the network, the source starts a dozen outside programs by name, and the binary says nothing about the third-party code inside it. This item writes the rule down as an ADR, carries a notice for every third-party component still inside the binary (compiled in, printed by a new `apogee licenses`, shipped in every archive), and adds three checks that fail the build when a licence, a network fetch or a program name breaks the rule.

## Description

### User story

**As** the person who owns and ships Apogee, **I want** the no-external-dependencies rule written once and enforced by the build, with every bundled component's licence carried and printed by the binary, **so that** Apogee stays MIT, nothing with a copyleft or source-offer duty can slip in, no new outside program or build-time download appears unnoticed, and each later replacement (66c, 66d, 66e, 66k) is judged against one stated rule.

### Background

On 2026-12-05 a spike ("one executable") ended with the user choosing to relicense Apogee from MIT to GPLv3 so ffmpeg, poppler and libgit2 could be linked in; 66a ([relicense-to-gplv3.md](relicense-to-gplv3.md)) was written on that. On 2026-12-09 the user reversed it: *"I want us to not be dependent upon any external dependencies for this project, and this is a hard rule in the future. I want to do whatever is needed to keep this licensed with MIT... All of the software that is in this executable should be owned by me."* 66a is cancelled and this item replaces it as the track's enabler.

The rule has five parts, and the ADR states all five:

1. **Apogee is MIT, and stays MIT.** The licence is not changed anywhere; the mod's manifests keep `"MIT"`.
2. **Nothing outside the executable**, except the programs on a named exceptions list. The list's content is [66j](the-exceptions-list.md)'s; this item builds the check that reads it.
3. **A licence allowlist** for third-party code still inside: MIT, BSD, Apache-2.0, Boost, zlib-style, public domain. Never GPL, LGPL, AGPL, or anything else that carries a source-offer duty.
4. **The standing direction.** Every third-party component is replaced by Apogee's own code over time. Bundling permissive code is the stopgap, not the end state.
5. **The method.** A GPL program (git, poppler's `pdftotext`, ffmpeg with x264 and libass) is replaced from public specifications and documented formats, with the real program used only as a test oracle on its output. Its source is never read or copied, and binary reverse-engineering tools are not used. A permissively licensed library's source may be read while writing its replacement; nothing is copied without its notice. The vendor CLIs are never reverse engineered.

The notices half is **reused from 66a**: its evidence about where the licence is stated, what archives carry, the compiled-in asset precedent, the parity tables and Windows' static curl closure was re-verified on 2026-12-09 and is carried below with corrected line numbers. Everything about GPLv3, the SPDX change, the legal-notice line on `apogee version` and the source archive is dropped: MIT asks only that the copyright and permission notice travel with copies, and the bundled permissive licences ask the same of theirs.

The three checks are whole-tree scans in the house style: a `cmake -P` script registered as a CTest case, refusing to pass on an empty input, with a planted-fixture twin proving it fails and names the site.

### Evidence

Read-only, 2026-12-09, sources at HEAD of branch `v0.2.5` (`a480e0f7`); fetched sources read under `lib/src/cli/build/macos-arm64/_deps/*-src`. Nothing was built or run. Paths under `lib/src/cli/` unless they start elsewhere.

**Where the licence is stated, and what ships**

1. **MIT is stated in five places and pinned by one test.** `LICENSE:1-3` (`MIT License`, `Copyright (c) 2026 QuantumCompiler`); `README.md:122-124` (`## License`, `[MIT](LICENSE).`; 66a cited `:121-123`, drifted by one); `lib/src/mod/.claude-plugin/plugin.json:6`, `lib/src/mod/claude-code/.claude-plugin/plugin.json:6` and `lib/src/mod/claude-code/dev/.claude-plugin/plugin.json:6` (`"license": "MIT"`); `lib/src/mod/tests/claude-code/plugin.test.mjs:125` asserts it. `lib/src/mod/package.json` and the root `.claude-plugin/marketplace.json` have no licence field. **None of these change.**
2. **SPEC.md records both revisions.** [SPEC.md](../../../assistant/cli/SPEC.md) → Background carries the 2026-12-05 revision (every feature inside, GPLv3) and, after it, the 2026-12-09 revision that reverses the licence call and states this rule. The SPEC is already correct; this item writes the ADR that the revision points to and changes no SPEC text. ROADMAP.md's track-66 section was rewritten the same day.
3. **A CLI archive carries no licence.** `lib/scripts/package.sh:72-77` stages the binary, the completion stubs and `machine-schema.json`; `:80-83` packs them; `:85-88` writes the `.source` record (a commit and a tree, for the release script). No LICENSE, no notices. The print-then-check precedent is `:76-77` (the staged binary prints its schema) and `:105-112` (the packed copy is compared byte for byte with what the binary prints).
4. **The Mac app's zip and the mod's zip carry no licence.** `lib/src/darwin/scripts/build.sh:239` writes the zip's only extra file, `README.txt`, which names neither a licence nor the source. A search of `lib/src/darwin` for `licen` and `acknowledg` finds nothing. `lib/src/mod/scripts/package.mjs:6-16` lists what the mod's zip holds (`.claude-plugin/plugin.json`, `hooks/`, `src/`, `types/`, `web/`) and what it leaves out; LICENSE is not in it.

**What is inside the binary, and under which licence**

5. **Everything is linked statically.** `CMakeLists.txt:98` (`BUILD_SHARED_LIBS OFF … "Apogee links everything statically; the executable ships alone"`).
6. **Twenty-four fetch declarations, twenty-three trees on this machine.** `cmake/ApogeeDependencies.cmake:236-413` declares ten (nlohmann/json `:236`, CLI11 `:244`, yaml-cpp `:252`, replxx `:263`, FTXUI `:279`, json-schema-validator `:299`, cpp-httplib `:320`, mbedTLS `:354`, qrcodegen `:374`, Catch2 `:408`); `third_party/CMakeLists.txt:27-28` SQLite and `:78-80` llama.cpp; `third_party/tree-sitter/CMakeLists.txt:48-57` is the macro and `:59-152` its twelve calls (the runtime and eleven grammar repositories; the TypeScript one carries TSX). The spike's brief gave `ApogeeDependencies.cmake:236-409` and `third_party/CMakeLists.txt:28,79` and did not name the tree-sitter file; the count of 23 is the trees present under `_deps`, because nlohmann/json was not fetched here: `FIND_PACKAGE_ARGS` (`:241`) let a system copy win. Every declaration except SQLite, llama.cpp, FTXUI, cpp-httplib, mbedTLS, qrcodegen and the tree-sitter set carries `FIND_PACKAGE_ARGS`, so on another machine a different copy than the pin can be compiled in.
7. **Each fetched tree's licence, read from its own files.** MIT: llama.cpp (`LICENSE`), tree-sitter and all eleven grammar trees (`LICENSE` each), FTXUI, cpp-httplib, json-schema-validator, yaml-cpp, nlohmann/json (not fetched here; from its pin), qrcodegen. BSD: CLI11 (`LICENSE`), replxx (`LICENSE.md`). Apache-2.0: mbedTLS. Boost: Catch2 (`LICENSE.txt`, tests only). Public domain: SQLite. No GPL-only or LGPL tree.
8. **Three trees a naive "read LICENSE" generator gets wrong.**
   - **qrcodegen has no licence file.** Its MIT text is in `Readme.markdown:69-82` of the fetched tree.
   - **SQLite's amalgamation has no licence file.** The public-domain dedication is the header comment of `sqlite3.c` (`:35`).
   - **mbedTLS is dual-licensed.** Its `LICENSE:1-3` says "Apache-2.0 OR GPL-2.0-or-later", the user's choice. The allowlist must judge a dual licence by the choice taken (Apache-2.0), and record that choice.
9. **Components nest.** llama.cpp's tree carries its own third-party code under `vendor/` (`cpp-httplib`, `miniaudio`, `nlohmann`, `sheredom`, `stb`, `hash`) and a `licenses/` folder holding only `LICENSE-jsonhpp`. Which of these reach Apogee's link was not measured (25b cut llama.cpp's vendored httplib from the link, per the comment at `tests/CMakeLists.txt:700-703`); their licences are permissive or public domain from general knowledge, not measured. The manifest needs a row for each one that is compiled in, and working that out is part of this item.
10. **The vendored converter.** `third_party/llama.cpp-convert/` (MIT per its `README.md`, `LICENSE` and `gguf-py/LICENSE` vendored beside it) is compiled in as an asset, not linked.
11. **W1 — Windows' static curl closure is whatever the runner's pkg-config answers, and on CI it is believed to hold LGPL code.** `cmake/ApogeeDependencies.cmake:191-204` reads the closure from pkg-config and its comment names it on MSYS2: zlib, brotli, zstd, nghttp2, libpsl, libidn2, libssh2. These are linked into `apogee.exe`. libidn2 is LGPL-3.0-or-later OR GPL-2.0-or-later, and it brings libunistring and libiconv (LGPL), from general knowledge, not measured. If so, the Windows releases already break part 3 of the rule. The local cross build shows the closure need not be that: `build/windows-x64/CMakeCache.txt:1525` records `APOGEE_CURL_PC_STATIC_LIBRARIES` as `curl;ws2_32;bcrypt;advapi32;crypt32`, a curl built with only Windows' own libraries. The licence scan must read the closure at configure time on each runner, and the first thing it does on CI is confirm or clear this wall.
12. **macOS and Linux load curl and zlib from the system.** `cmake/ApogeeDependencies.cmake:140` (`find_package(CURL REQUIRED)`), found, never fetched. On macOS they are parts of the operating system. On Linux they are distribution packages until [66b](linux-ships-alone.md) links them in.

**Precedents the notices and the verb build on**

13. **A printed text is a compiled-in, generated, drift-checked asset.** `source/data/contracts/assets_video.cpp:7-11` (the GENERATED header: "byte-identical, and tests/data/contracts/assets_test.cpp fails the build the moment they drift"); the generators are `scripts/generate_*_assets.py` (six of them).
14. **Every leaf is a row in three tables.** `source/presentation/cli/remote_parity.cpp:46` (`kRows`), `version` a `Command` row at `:230` (66a cited `:130`, drifted); `source/presentation/cli/tui_parity.cpp:27` (`version` a `View` under Home); `cli.bare_help` pins the root help (`tests/CMakeLists.txt:746-752`, `tests/fixtures/cli/root_help.txt`; 66a cited `:704-709`, drifted). A new verb changes all three.
15. **`apogee version`'s text** is built at `source/presentation/cli/version_command.cpp:13-27`. This item leaves it unchanged.

**How the source starts other programs**

16. **One seam, two calls.** `source/infrastructure/platform/child_process.h:35-37` (`struct ChildCommand`, `std::string program`), with `start_child` (`:160`), `run_foreground` (`:202`), `find_on_path` (`:208`) and `run_captured` (`:242`). The only `posix_spawn` calls in `source/` are `child_process.cpp:575` and `:751`. There is no `fork`, `exec*`, `popen`, `CreateProcess` or `ShellExecute` anywhere in `source/`; on Windows the seam refuses (`child_process.cpp:526-544`).
17. **One call goes around the seam.** `source/presentation/cli/check.cpp:201` runs `xattr -p com.apple.quarantine …` through `std::system`, the only `std::system` call in `source/`. The spike's pointer was right.
18. **Program names reach the seam in four shapes** (56 sites set `.program` or call `find_on_path`):
    - *A literal:* `"git"` (`business/tools/git.cpp:1007`, `data/embedstore/folder_listing.cpp:42`, `presentation/cli/complete_sources.cpp:295`; the brief's `complete_sources.cpp:1234-1238` is not where the name is set), `"pdftotext"` (`data/embedstore/ingest.cpp:51`), `"ffmpeg"` and `"ffprobe"` (`infrastructure/platform/ffmpeg.cpp:90,94`), `"xcode-select"` and `"xcrun"` (`infrastructure/platform/xcode.cpp:104,133,147`), `/bin/launchctl` (`infrastructure/platform/launchd.cpp:24`), `"python3"` (`presentation/operations/code_exec_server.cpp:56`), `"brew"` and `"nvidia-smi"` probed with `find_on_path` (`presentation/cli/bootstrap_cmd.cpp:72`, `business/training/trainer.cpp:57`).
    - *A literal inside an argv list:* `{"brew", "install", "ffmpeg-full"}` at `presentation/cli/check.cpp:4134-4136`, started through `bootstrap_cmd.cpp:303` (`command.program = argv.front()`).
    - *A configured name with a built-in default:* the vendor CLIs (`data/backends/claude_cli.h:115`, `codex_cli.h:68`, `gemini_cli.h:123`, `ollama_cli.h:70`), `gh` and `glab` (`business/forge/gh_transport.cpp:55`, `glab_transport.cpp:114`).
    - *The person's own program, known only at run time:* `$EDITOR`, `vi` when unset (`presentation/cli/agents_cmd.cpp:268-271`, `symphonies_cmd.cpp:431`), the shell (`business/tools/shell.cpp:24`), an MCP server's command (`business/mcp/transport.cpp:164`), a Python interpreter path (`business/training/python_env.cpp:870,909,921,1049` and others), and Apogee's own binary (`presentation/cli/tui_child.cpp:56`).
19. **Not every `.program =` is a child.** `harness::SuggestedCommand` has a `program` field too, for a command that is printed, never started: `data/tls/identity.cpp:306` (`chmod`), `presentation/cli/check.cpp:484` (`chmod`), `presentation/cli/update_cmd.cpp:194` (`make`). The scan must tell the two apart.
20. **The Python assets start children too.** `assets/training/train_mlx.py:125` (`subprocess.Popen`, the mlx_lm tools) and `assets/mcp/code_exec_server.py:355,514` (the person's code under Python, and `taskkill` on Windows).

**Where whole-tree checks live**

21. **The model for all three checks.** Each is a `cmake -P` script under `tests/scripts/cmake/`, registered in `tests/CMakeLists.txt`:
    - `harness.layering` (`:620-625`): the module map held to the includes; its data is one declaration file, `cmake/modules.cmake` ([ADR 0008](../../../adrs/cli/module-map.md)). The model for "a check with its list as data".
    - `harness.layer_context` (`:630-636`): among other things, the ADR index is whole. `tests/scripts/cmake/layer_context.cmake:164-196` requires every indexed ADR to exist, be numbered in order, be titled `# ADR NNNN — `, and carry a `**Status:**` and `**Date:**` line; every ADR file must be indexed. The new ADR is held to this.
    - `cli.no_listen_symbols` (`:737-742`), fed by `apogee_collect_static_archives` (`:674-724`): a walk of the link graph, "so a new in-process dependency is covered without anyone remembering to list it". The model for "the component list is what the link carries".
    - `cli.no_vendor_credentials` (`:776-780`; `no_vendor_credentials.cmake:16-24` is the refuse-to-pass-vacuously guard), and `cli.no_stdout_notes` with its planted twin (`:835-847`, fixture folder `tests/fixtures/no_stdout_notes/`): a source scan that names file and line, and a twin that passes only when the scan fails on planted violations.
22. **Nothing forbids a fetch today.** The only FetchContent switch set is `FETCHCONTENT_QUIET OFF` (`cmake/ApogeeDependencies.cmake:90`). DEVELOPER.md → Dependencies states the opposite strategy ("FetchContent … so a system-installed copy wins and the network fetch is the fallback").

## Acceptance criteria

- [ ] **Given** `lib/documentation/adrs/cli/`, **when** it is listed, **then** ADR 0014 (`no-external-dependencies.md`) exists with Status, Date, Context, Decision, Consequences and Enforcement, states the five parts of the rule, names the three checks under Enforcement, is a row in the ADR index, and `harness.layer_context` passes.
- [ ] **Given** the repository, **when** it is searched for Apogee's licence, **then** every place in Evidence 1 still says MIT, byte for byte as before.
- [ ] **Given** a build on any of the five targets, **when** `apogee licenses` runs, **then** it lists one row per component inside that target's binary (Apogee itself, every linked library, each nested component that is compiled in, the vendored converter, and on Windows curl, zlib and each library of curl's static closure) with name, version or pin, SPDX licence and upstream URL. `apogee licenses <name>` prints that component's licence text; `--full` prints every text; `--output-format json` answers `{"object":"list","data":[…]}`, each entry with its `text`. An unknown name is refused with the names offered.
- [ ] **Given** the notices asset, **when** a pin changes, a component is added to the link, or a licence file's text changes, **then** the build fails until the manifest and the notices are regenerated. Licence texts are read from the pinned sources, never retyped.
- [ ] **Given** a release archive for any target, **when** it is unpacked, **then** it holds `LICENSE` and `NOTICES.txt` beside the binary, `NOTICES.txt` is byte for byte what that binary's `apogee licenses --full` prints, `package.sh` checks this as it checks `machine-schema.json`, and every file the archive held before is at its old path.
- [ ] **Given** the Mac app's zip and the mod's zip, **when** they are unpacked, **then** each carries `LICENSE`.
- [ ] **Given** a third-party component whose licence is not on the allowlist, or a third-party directory with no manifest row, **when** the suite runs, **then** `cli.licence_allowlist` fails naming the component and its licence. Its planted twin proves this with a GPL-licensed and an unlisted fixture component.
- [ ] **Given** a new `FetchContent_Declare` with a URL or repository, an `ExternalProject_Add`, or a `file(DOWNLOAD` under `lib/src/cli` (the build trees excluded), **when** the suite runs, **then** `cli.no_build_fetch` fails naming file and line. The 24 declarations of Evidence 6 are a recorded baseline that only shrinks; when [66i](dependency-sources-in-the-repo.md) empties it the check has no baseline left and every fetch fails.
- [ ] **Given** a program name started by the source that is not in the exceptions data, a spawn primitive outside `child_process.cpp`, or a run-time program name at a site the data does not name, **when** the suite runs, **then** `cli.outside_programs` fails naming file and line. `check.cpp:201` no longer calls `std::system`.
- [ ] `cli.bare_help`'s golden, the remote door's table and the shell's table carry `licenses`, and the full suite is green on all five targets.

## Constraints

- **The licence is the user's call, stated once.** MIT, kept (2026-12-09). This item changes no licence statement.
- **The allowlist is closed.** MIT, BSD (2- and 3-clause), Apache-2.0, Boost (BSL-1.0), zlib-style, public domain. Adding a licence to it is a new ADR, not an edit to a data file.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). `apogee licenses` has its JSON face. The network door runs it as a `Command` row in `remote_parity.cpp` ([ADR 0013](../../../adrs/cli/apps-as-clients.md)), and the shell classifies it in `tui_parity.cpp` ([ADR 0010](../../../adrs/cli/the-shell-is-a-mode.md)). No admin-plane route; that skip is named in the change's record, per ADR 0002's "skipped and said".
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). `apogee version`'s text is unchanged. The archives gain two files and keep every existing one at its path, since `install.sh`, `install.ps1` and `apogee update` extract by name.
- **Installs are unchanged** ([ADR 0005](../../../adrs/cli/install-mode-stability.md)). Nothing new is installed; LICENSE and NOTICES.txt stay in the archive.
- **Nothing third-party is edited** (`lib/src/cli/third_party/README.md`). Notices are read from the pinned sources. The checks read third-party trees and never change them.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0003](../../../adrs/cli/granular-modules.md)). The notices live in Data's contracts beside the other assets; the verb is Presentation; the `xattr` call moves to the Infrastructure seam. No new module, no new link.
- **Tests mirror the architecture and stay hermetic** ([ADR 0004](../../../adrs/cli/tests-mirror-architecture.md); CLAUDE.md → the checklist). The three checks read files only: no network, no child started, no home touched.
- **Interactive never listens** (SPEC.md → Principles). Unaffected; `cli.no_listen_symbols`'s walk is reused, not changed.
- **A check must be able to fail.** Each new scan refuses an empty input and has a planted twin, as `cli.no_stdout_notes` does.
- **This item does not wait on its siblings.** The exceptions data ships holding today's programs, the fetch baseline holds today's 24 declarations. 66j, 66i and the replacements shrink them.

## Technical approach

Paths under `lib/`.

| File | Change |
|---|---|
| `documentation/adrs/cli/no-external-dependencies.md` (new), `documentation/adrs/cli/README.md` | ADR 0014 and its index row ("Nothing outside the executable; MIT kept"). Context: Evidence 6-12 and 16-18. Decision: the five parts. Enforcement: the three checks, the notices drift test, `package.sh`. |
| `src/cli/third_party/components.cmake` (new) | The component manifest, one declaration read by everything below, as `cmake/modules.cmake` is for the layers. One row per third-party component: name, where its source is (a fetch name today, a repository path after 66i), the file and line range that holds its licence text (so qrcodegen's README and SQLite's header fit), its SPDX id, the choice taken when it is dual-licensed, a hash of the licence text, its parent when nested, and whether it ships or is tests-only. |
| `src/cli/scripts/generate_notices.py` (new) | Reads the manifest and each licence text from the configured build's sources; for Windows, the static curl closure recorded at configure time. Writes `assets_notices.cpp`. |
| `src/cli/source/data/contracts/assets_notices.cpp` (generated), `assets.h` | The notices as rows (`name`, `version`, `spdx`, `url`, `text`), per target where the set differs. |
| `src/cli/source/presentation/cli/licenses_cmd.h/.cpp` (new), `registry.cpp` | `apogee licenses [name] [--full] [--output-format json]`. The name completes from the rows ([ADR 0007](../../../adrs/cli/tab-completion.md)). |
| `src/cli/source/presentation/cli/remote_parity.cpp`, `tui_parity.cpp`, `src/cli/tests/fixtures/cli/root_help.txt` | `licenses` as a `Command` row; in the shell a view under Home or a named skip; the root help. |
| `src/cli/tests/scripts/cmake/licence_allowlist.cmake` (new), `tests/CMakeLists.txt` | **`cli.licence_allowlist`.** Every third-party source directory (the fetched trees, `third_party/`, and after 66i the in-repo ones) has a manifest row; every row's SPDX choice is on the allowlist; every row's licence text hashes to the recorded value; every archive the link walk reaches (`apogee_collect_static_archives`) belongs to Apogee or to a row. On Windows the closure's libraries are rows too. Plus `cli.licence_allowlist_planted` over `tests/fixtures/licence_allowlist/`. |
| `src/cli/tests/scripts/cmake/no_build_fetch.cmake` (new), `src/cli/cmake/fetch_baseline.cmake` (new) | **`cli.no_build_fetch`.** Scans every `CMakeLists.txt` and `*.cmake` under `src/cli` (not `build/`), the Makefile and `scripts/cicd.sh`'s build stages for `FetchContent_Declare` with `URL` or `GIT_REPOSITORY`, `ExternalProject_Add`, `file(DOWNLOAD`, and `FIND_PACKAGE_ARGS` on a third-party declaration. A site in the baseline is reported; any other fails. A baseline row with no matching site fails too, so the baseline can only shrink. Plus a planted twin. |
| `src/cli/tests/scripts/cmake/outside_programs.cmake` (new), `src/cli/cmake/outside_programs.cmake` (new) | **`cli.outside_programs`.** The data file lists each allowed program name with a reason, and each run-time site (file and what it starts: the editor, the shell, an MCP server, an interpreter, Apogee itself). The scan fails on a spawn primitive (`posix_spawn`, `fork`, `exec*`, `popen`, `std::system`, `CreateProcess`, `ShellExecute`, `_spawn*`) outside `infrastructure/platform/child_process.cpp`; on a literal program name (on a `ChildCommand`, in `find_on_path`, or first in an argv list handed to the seam) that is not in the data; and on a non-literal `program` at a site the data does not name. `SuggestedCommand` initialisers are skipped by shape (Evidence 19). A second pass covers `subprocess` calls in `assets/**/*.py`. Plus a planted twin. |
| `src/cli/source/presentation/cli/check.cpp` (`:194-205`), `source/infrastructure/platform/` | The quarantine probe leaves `std::system`: it reads the attribute in-process with `getxattr`, in a small platform function, so `xattr` is not started at all. |
| `scripts/package.sh` (`:72-77`, after `:112`) | Stage `LICENSE` and `NOTICES.txt` (printed by the staged binary) and check the packed `NOTICES.txt` byte for byte. |
| `src/darwin/scripts/build.sh` (`:228-245`), `src/mod/scripts/package.mjs`, `src/mod/scripts/validate-package.mjs` | Each zip carries `LICENSE`; the mod's validation expects it. |

**How each check lands without waiting.**
- *Licences:* failing from day one on macOS and Linux, where every component is already on the allowlist (Evidence 7). On Windows it runs on the runner's real closure; if W1 is confirmed, the offending libraries are recorded as a dated, named exception in the manifest that the check prints on every run, and the fix is its own item (see Open questions).
- *Fetches:* a ratchet. It fails on any new fetch at once and reports the 24 known ones; [66i](dependency-sources-in-the-repo.md) removes baseline rows as it moves each source into the repository, and deletes the baseline file last. From then the presets also set `FETCHCONTENT_FULLY_DISCONNECTED ON`, so a configure cannot reach the network even if a scan missed something.
- *Programs:* failing from day one against data that holds today's truth: git, pdftotext, ffmpeg, ffprobe, brew and python3 each marked with the item that removes it (66e, 66d, 66c, 66f), beside the names 66j will confirm. [66j](the-exceptions-list.md) owns the data's content from then on; each replacement deletes its row in the same change that deletes the call.

**The ADR's Decision, in outline.** (1) MIT, kept. (2) What ships is one executable; the only programs it starts are those in `cmake/outside_programs.cmake`. (3) The allowlist, and how a dual licence is judged. (4) Third-party code inside is a stopgap with a named replacement track; a new third-party component needs a new ADR or an amendment naming why Apogee cannot write it yet. (5) The method rule for GPL programs, for permissive libraries, and for vendor CLIs. (6) Scope: what ships to users and the CLI's build; the design app's npm packages and the mod's TypeScript are development tools outside it; the operating system's own libraries and frameworks are the platform, not a dependency.

**Reference.** In-house: the module map as one declaration two checks read (ADR 0008); `package.sh`'s print-then-check; the generated assets and their drift test; the planted-twin pattern. External: the MIT licence's one condition (the notice travels with copies); Apache-2.0 §4 (the licence text and any NOTICE file travel with copies), which is why mbedTLS's row must also carry a NOTICE file if its tree has one.

**Docs when it ships:** [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies (a Licence column; the strategy paragraph says fetching is being retired by 66i; "Adding a dependency" gains the manifest row, the notices and the ADR); [CLAUDE.md](../../../assistant/cli/CLAUDE.md) (the rule among the invariants, the three checks beside `cli.no_listen_symbols`, what ships gains LICENSE and NOTICES.txt); [SPEC.md](../../../assistant/cli/SPEC.md) → Background (a revision dated 2026-12-09: no external dependencies, MIT kept); the README's License section (one line pointing at `apogee licenses`); the commands reference; [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network, no child process, no real home. The generator and the scans read the configured build's own sources and the repository's files.

- **`tests/data/contracts/assets_test.cpp`.** The notices literal equals the generator's output; every row has a non-empty text and an SPDX id; the row set equals the manifest's shipping rows for this target.
- **`tests/presentation/cli/licenses_cmd_test.cpp`** (new). The rows, one component, `--full`, the JSON document, an unknown name refused with the names offered.
- **`remote_parity_test`, the shell's parity test, `cli.bare_help`.** The new leaf is in every table.
- **`cli.licence_allowlist` and its planted twin.** The twin's fixture holds a GPL-3.0 component, an LGPL one, a component with no row and one whose licence text no longer matches its hash; the twin passes only when the failure names all four.
- **`cli.no_build_fetch` and its planted twin.** The fixture holds one of each fetch shape and a stale baseline row.
- **`cli.outside_programs` and its planted twin.** The fixture holds an unlisted literal, an unlisted argv-first literal, a `std::system` call, a run-time program at an unnamed site, and a `SuggestedCommand` that must not be flagged.
- **`harness.layer_context`.** ADR 0014 is indexed, titled and dated.
- **`check`'s tests.** The quarantine row reads the same with the in-process probe (attribute present, absent).
- **`package.sh` on every CI target.** LICENSE and NOTICES.txt present; NOTICES.txt equal to what the binary prints. The mod's package validation expects LICENSE.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`; `npm run check` in `lib/src/mod`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| What happens if CI confirms W1 (LGPL libraries inside the Windows binary)? | `[default]` | This item records them as a dated, printed exception so the scan can land, and raises a new track-66 item at once: Windows' curl built from pinned in-repo source with only Windows' own libraries (Schannel, WinIDN), the shape the local cross build already has (Evidence 11). It fits beside 66b and 66i; whoever grooms the track places it. The exception is removed by that item, never left standing. |
| Is a dual-licensed component allowed when one of its choices is on the allowlist? | `[default]` | Yes, and the manifest records the choice (mbedTLS: Apache-2.0). A component whose only choices are off the list fails. |
| Are the operating system's own libraries (macOS's libcurl and libz, Windows' Schannel) external dependencies? | `[default]` | No: they are the platform, the same reading the user's media decision takes for AVFoundation and Media Foundation. They get no notice row because Apogee does not ship them. Linux's system curl and zlib are a dependency until 66b. |
| Is Catch2 in the manifest and the notices? | `[default]` | In the manifest (tests-only) so the licence scan covers it; not in the notices, which list what ships. |
| Do nested components (llama.cpp's `vendor/`) get their own rows? | `[default]` | Yes, each one that is compiled into the binary, with its parent named. Which ones are is worked out from the link walk and the object list during the build. |
| Does the quarantine probe keep starting `xattr`? | `[default]` | No. Reading the attribute in-process removes a program instead of listing it. 66j's list then need not name `xattr`. |
| Do the Mac app's and the mod's zips get LICENSE in this item? | `[default]` | Yes: one file each, and MIT's notice should travel with every copy. A licences screen in the app is a later APP item. |
| Does `apogee version` gain a line pointing at `apogee licenses`? | `[default]` | No. 66a added it for GPLv3's legal-notice clause, which no longer applies; the text stays byte for byte. |
| Does `apogee licenses` get an admin-plane route? | `[default]` | No. The network door runs it as a command and its JSON face is its machine twin. |
| Which programs are on the exceptions list? | `(consumed decision)` | [66j](the-exceptions-list.md). This item ships the data file holding what the source starts today. |
| When do the fetch baseline's rows go? | `(consumed decision)` | [66i](dependency-sources-in-the-repo.md), one row per source moved in. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-09 | Apogee stays MIT. No external dependencies, a hard rule from now on. The GPLv3 relicensing (66a) is cancelled; this item replaces it. | the user |
| 2026-12-09 | Direction: everything in the executable becomes Apogee's own code eventually. Start with the outside programs and the small linked libraries; the big engines stay bundled permissive code for now, each a future track. | the user |
| 2026-12-09 | Method: GPL programs are replaced from public specifications, checked against the real program's output; their source is never read or copied and no binary reverse-engineering tools are used. Permissive libraries' source may be read; nothing is copied without its notice. | the user |
| 2026-12-09 | Programs that cannot be bundled or owned are a named exceptions list. The vendor CLIs are never reverse engineered. | the user |
| 2026-12-09 | Scope: what ships to users, plus the CLI build fetching nothing from the network. The design app's npm packages and the mod's TypeScript stay development tools. | the user |
| 2026-12-09 | Placement: v0.2.6, CLI track 66. This item is 66h, gating 66c, 66d, 66e, 66j and 66k. | the user |
| 2026-12-09 | The notices half of 66a is reused here (generated from pinned sources, compiled in, drift-checked, `apogee licenses`, LICENSE and NOTICES.txt in every archive). The SPDX change, the `version` line and the source archive are dropped. | the spike |
| 2026-12-09 | One manifest feeds the notices generator and the licence scan, so they cannot disagree. | the spike |
| 2026-12-09 | The checks land without waiting on siblings: the fetch check as a shrinking baseline, the program check against data holding today's programs. | the spike |
| 2026-12-05 | The notices are generated from the pinned sources' own licence files, never hand-kept; Windows' static curl closure is read at configure time. (Carried from 66a; still holds.) | the spike |

## Out of scope

- The exceptions list's content, and its documentation for users ([66j](the-exceptions-list.md)).
- Moving any dependency's source into the repository, Catch2 included ([66i](dependency-sources-in-the-repo.md)).
- Replacing the small linked libraries with Apogee's own code ([66k](small-libraries-first-party.md)).
- Replacing the outside programs: ffmpeg ([66c](media-in-process.md)), pdftotext ([66d](pdfs-in-process.md)), git ([66e](git-in-process.md)).
- The Linux static link ([66b](linux-ships-alone.md)) and the bundled Python ([66f](bundled-python-runtime.md), [66g](bundled-python-packages.md)). Each adds its components to the manifest through this item's generator.
- The future replacement tracks, none opened here: llama.cpp; SQLite; tree-sitter and its grammars; mbedTLS and curl; the Python stack (CPython and its packages).
- A fix for W1, if confirmed (its own item, per Open questions).
- A licences screen in the Mac app or the mod's pane.
- Any licence change, in any file.

## Links

- **Blocked by:** — · **Blocks:** [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md)
- **Sibling:** [66b](linux-ships-alone.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66i](dependency-sources-in-the-repo.md): the rest of track 66.
- **Reverses:** [66a](relicense-to-gplv3.md) (cancelled 2026-12-09), whose notices work this item carries.
- **Follows from:** the no-external-dependencies spike (2026-12-09) and the one-executable spike (2026-12-05).
- **Follow-on:** the replacement tracks for llama.cpp, SQLite, tree-sitter, mbedTLS and curl, and the Python stack; a Windows curl item if W1 is confirmed.
