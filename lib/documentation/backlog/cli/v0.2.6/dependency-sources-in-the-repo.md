# CLI-66i · Every dependency's source lives in the repo

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.6 |
| **Component** | The CLI build's dependency acquisition: `cmake/ApogeeDependencies.cmake`, `third_party/`, the import script and its pin manifest, and the CI stages that read a pin |
| **Labels** | `one-executable` `no-external-dependencies` `build` `third-party` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | — |
| **Blocks** | [66b](linux-ships-alone.md) |
| **Reporter** | the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-09 |

---

## Summary

The CLI build downloads 24 source trees from GitHub and sqlite.org every time a fresh build directory is configured, and for six of them it silently prefers whatever copy the build machine has installed. This item copies each tree into the repository at its pin, trimmed to what the build compiles, with a manifest and a script that re-imports and verifies it. The build then reads only the checkout: no download, and no "use a system copy if found".

## Description

### User story

**As** the owner of Apogee, **I want** every line of third-party source the CLI compiles to sit in my repository at a recorded pin, **so that** a clean checkout builds with the network unplugged, the same bytes are compiled on every machine, and no upstream repository going away or changing a tag can break or alter a build.

### Background

On 2026-08-24 the project chose FetchContent with `FIND_PACKAGE_ARGS` "so a system-installed copy is preferred and the network fetch is only the fallback" (`lib/src/cli/cmake/ApogeeDependencies.cmake:3-6`). Later dependencies dropped the system-copy half one by one, each for the same reason: a system copy is some packager's build of some other version (cpp-httplib `:40-48`, mbedTLS `:58-66`, tree-sitter `:72-77`, FTXUI `:78-86`, SQLite in `third_party/CMakeLists.txt:8-21`).

The user's decision 6 of 2026-12-09 ends the other half too: the rule's scope is what ships to users **plus the CLI build fetching nothing from the network**, every dependency's source pinned in the repo, Catch2 included. [66h](the-no-external-dependencies-rule.md) states the rule and owns its standing check; this item makes the check pass for source trees.

These trees stay third-party code under their own permissive licences (the user's decision 2: the big engines are bundled for now, and the small libraries become Apogee's own in [66k](small-libraries-first-party.md)). Copying them in changes where the build reads them from, and nothing about what they are.

`third_party/` already holds one copied tree: llama.cpp's converter, vendored verbatim by a script with its licence beside it (`third_party/llama.cpp-convert/README.md`). This item extends that precedent to everything the build compiles.

### Evidence

Measured 2026-12-09, read-only, at HEAD of branch `v0.2.5` (`a480e0f7`): the CMake and CI sources read; the already-configured build tree `lib/src/cli/build/macos-arm64` measured with `du`, its compiler dependency files (`*.d`) parsed for the files each compile actually read, and `tar | gzip -6 | wc -c` as a stand-in for what git would store. No cmake, build or download was run. Anything marked *general knowledge* was not measured.

1. **24 trees are declared for fetching, in three files** (paths under `lib/src/cli/`). The spike's brief said 23 at `ApogeeDependencies.cmake:236-409` and `third_party/CMakeLists.txt:28,79`; the count is 24, the two `third_party` lines are `:27` and `:78`, and twelve of the 24 are in a third file the brief did not name.

   | Name | Pin | From | Declared at | Takes a system copy |
   |---|---|---|---|---|
   | nlohmann/json | tag `v3.11.3` | github.com/nlohmann/json.git | `cmake/ApogeeDependencies.cmake:236` | **yes** (`:241`) |
   | CLI11 | tag `v2.4.2` | github.com/CLIUtils/CLI11.git | `:244` | **yes** (`:249`) |
   | yaml-cpp | tag `0.8.0` | github.com/jbeder/yaml-cpp.git | `:252` | **yes** (`:257`) |
   | replxx | tag `release-0.0.4` | github.com/AmokHuginnsson/replxx.git | `:263` | **yes** (`:268`) |
   | FTXUI | commit `f921fad2` (v7.0.3), SHA-256 | github.com/ArthurSonzogni/FTXUI archive | `:279` | no |
   | json-schema-validator | tag `2.3.0` | github.com/pboettch/json-schema-validator.git | `:299` | **yes** (`:304`) |
   | cpp-httplib | tag `v0.56.0` | github.com/yhirose/cpp-httplib.git | `:320` | no |
   | mbedTLS | release `3.6.8`, SHA-256 | github.com/Mbed-TLS/mbedtls release archive | `:354` | no |
   | QR Code generator | commit `720f62bd` (v1.8.0), SHA-256 | github.com/nayuki/QR-Code-generator archive | `:374` | no |
   | Catch2 (tests only) | tag `v3.7.1` | github.com/catchorg/Catch2.git | `:408` | **yes** (`:413`) |
   | SQLite | amalgamation `3530400`, SHA-256 | sqlite.org/2026 zip | `third_party/CMakeLists.txt:27` | no |
   | llama.cpp | commit `bd4f514d` (b11151) | github.com/ggml-org/llama.cpp | `third_party/CMakeLists.txt:78` | no |
   | tree-sitter runtime | commit `6070dbfe` (v0.27.0), SHA-256 | github.com/tree-sitter/tree-sitter archive | `third_party/tree-sitter/CMakeLists.txt:59` | no |
   | 11 grammar repositories (c, cpp, python, javascript, typescript, go, rust, java, c-sharp, ruby, bash) | one commit each, SHA-256 | github.com/tree-sitter/tree-sitter-* archives | `third_party/tree-sitter/CMakeLists.txt:91`, `:97`, `:103`, `:109`, `:115`, `:122`, `:128`, `:134`, `:140`, `:146`, `:152` (macro `:48-55`) | no |

   Seven of the 24 are pinned by a git tag name alone, which upstream can move; the other 17 carry a commit or a content hash. There is no `ExternalProject` and no `file(DOWNLOAD)` anywhere under `lib/src/cli/` outside `build/`.
2. **The system-copy path changes what is compiled, today, on this machine.** Six declarations carry `FIND_PACKAGE_ARGS` (the table). In `build/macos-arm64/CMakeCache.txt`, `nlohmann_json_DIR` is `/opt/homebrew/share/cmake/nlohmann_json`, whose version file says **3.12.0**. The pin is 3.11.3. So 23 trees were fetched here, and the macOS build compiles a JSON library the repository does not name. The path has also broken builds before: `source/CMakeLists.txt:160-166` records that `make install` once installed replxx's package config, the next configure preferred it, and every later build failed (2026-09-06).
3. **Other lookups that reach outside the checkout** (named here; see Out of scope and Open questions for who owns each):
   - `find_package(CURL REQUIRED)` at `cmake/ApogeeDependencies.cmake:140`, `find_package(ZLIB REQUIRED)` at `:153`, with MinGW's static zlib at `:136-139` and its pkg-config closure at `:197-204`.
   - Linux takes both from apt: `libcurl4-openssl-dev zlib1g-dev` (`.github/workflows/ci.yml:461`, `:547`; `lib/scripts/linux-ci.Dockerfile:10`).
   - Windows CI takes MSYS2's `curl-winssl` package, and zlib as its dependency (`ci.yml:470-475`, `:568`), linked statically into `apogee.exe`.
   - macOS uses the SDK's curl and zlib, parts of macOS.
   - The local Windows cross-build clones two more trees at build time: curl `curl-8_11_1` and zlib `v1.3.1` from GitHub (`lib/scripts/cross-windows.sh:27-28`, `:96`, `:115`). These are not in the 24.
   - `find_package(Python3 COMPONENTS Interpreter)` at `tests/CMakeLists.txt:1470`, a tool for tests.
4. **CI caches nothing and has a job that exists only because the source is remote.** `ci.yml` uses three actions (`actions/checkout@v5`, `msys2/setup-msys2@v2`, `actions/download-artifact@v8`) and no cache, so every unit-test and build job downloads its trees again. Stage one, `clone llama.cpp` (`ci.yml:383-398`), runs `cicd.sh --clone-llama`, which reads the pin out of the `FetchContent_Declare` with `awk` and fetches that one commit to "prove the pin resolves" (`lib/scripts/cicd.sh:240-262`); the builds wait on it (`ci.yml:513`), and `pr-ci.sh:306` rehearses it. `make pr-ci` builds in two fresh worktrees, each fetching everything again.
5. **What the fetched trees weigh, and how little of them the build reads.** `build/macos-arm64/_deps` is 1.6 GB (the whole build directory is 7.9 GB; the brief's "the build tree is 1.6 GB" is this subdirectory). Its 23 source trees are 857 MB, of which 467 MB is upstream git history (llama.cpp's `.git` alone is 446 MB). nlohmann/json was measured in `build/linux-arm64/_deps`. "Read" is the bytes of every file a compile on macOS arm64 opened, tests included.

   | Tree | On disk, no `.git` | Read by the build | What the rest is |
   |---|---|---|---|
   | llama.cpp | 174 MB, 3,629 files | 17.1 MB, 466 files | `models/` 75 MB (test vocabularies), `docs/` 38 MB, `tools/` 13 MB of which the build uses `tools/mtmd` (2.5 MB), `tests/`, `benches/`, `examples/`, the converter |
   | mbedTLS | 51 MB | 7.7 MB | `tests/` 31 MB, `framework/` 6.9 MB, `programs/`, `docs/` |
   | 11 grammar repositories | 115 MB | 110.8 MB | bindings, tests, queries. The generated `parser.c` files are the bulk: C# 29.7 MB, C++ 17.3 MB, Ruby 15.3 MB |
   | SQLite | 11 MB | 10.2 MB | `shell.c` |
   | Catch2 | 9.4 MB | 0.9 MB (+ `extras/` 1.0 MB for `catch_discover_tests`) | `tests/` 5.6 MB, `docs/` |
   | cpp-httplib | 11 MB | 0.8 MB (one header) | `test/` 7.8 MB, docs, benchmark |
   | tree-sitter runtime | 5.8 MB | 0.7 MB | the Rust crates, docs, tests |
   | yaml-cpp | 5.6 MB | 0.3 MB | `test/` 4.9 MB |
   | nlohmann/json | 16 MB | about 1.0 MB (`include/`) | tests and docs |
   | CLI11, FTXUI, replxx, json-schema-validator, QR Code generator | 6.9 MB together | 1.6 MB together | tests, examples, docs, other languages' ports |
   | **All 24** | **406 MB** | **150 MB** | |

6. **What the repository would grow by.** Today it tracks 4,558 files, about 68 MB checked out, in a 75.5 MiB pack.
   - *Everything, untrimmed:* +406 MB checked out, about +70 MB stored (measured: 69.7 MB gzipped).
   - *Trimmed by whole directories* (the keep lists in the Technical approach): **+186 MB checked out, about +18.5 MB stored** (measured: 18.49 MB gzipped). The grammars' 110 MB of parse tables compress to 5.5 MB; trimmed llama.cpp is 39 MB and compresses to 7.1 MB.
   - So the trimmed import nearly quadruples the checkout and adds about a quarter to what a clone downloads. Each later pin move adds the moved tree's stored size again, forever: about 7 MB per llama.cpp move.
   - The largest single file is 29.7 MB. *General knowledge:* GitHub warns at 50 MB and refuses at 100 MB per file, so nothing needs Git LFS.
7. **Three things in the repository that would silently alter an imported tree.**
   - `.gitattributes:14` is `* text=auto eol=lf`. Two files in the kept directories have CRLF line endings; git would rewrite them and the tree would no longer match its recorded hash.
   - `.gitignore` ignores any directory named `build/`, `Testing/`, `.cache/` or `__pycache__/` at any depth. None exists in the kept directories at today's pins (checked), but an upstream that adds one would have it dropped without a word.
   - An upstream's own build files read the directories a trim removes. mbedTLS's `CMakeLists.txt:423-430` stops if `framework/CMakeLists.txt` is missing, and llama.cpp's `common/CMakeLists.txt:11-12` looks for `.git` to stamp a build number. A trim is therefore by whole directories that the dependency's unedited build files do not need.
8. **How `third_party/` is organised today.** It holds 1.9 MB: `CMakeLists.txt` (SQLite and llama.cpp fetched, `:27`, `:78`), `tree-sitter/CMakeLists.txt` (fetches only), `README.md`, and `llama.cpp-convert/` (the copied converter, 107 files). The README's rule: "Nothing here is edited in-tree"; a wrong library is fixed upstream and the pin moved, or wrapped in first-party code (`third_party/README.md:3-8`, restated at `third_party/CMakeLists.txt:1-3` and [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). A pin move is "its own commit" saying what changed upstream (`README.md:41-43`). The converter is re-copied by `scripts/vendor_llama_convert.py --from build/<preset>/_deps/llama_cpp-src`, which records the outgoing files' digests so installs can tell an old shipped copy from a person's edit (`llama.cpp-convert/README.md`). That script reads the fetched tree this item removes, and the converter's files are among those a trimmed llama.cpp would drop.
9. **The README's link for that rule is dead.** `third_party/README.md:5` links `../../../documentation/assistant/CLAUDE.md`, which does not exist (the file is `assistant/cli/CLAUDE.md`), and no line of that CLAUDE.md states the rule. The rule is real but lives only in the README, the CMake comment and DEVELOPER.md.

## Acceptance criteria

- [ ] **Given** a clean checkout and a machine with no network (CI: a job run with outbound network blocked, or in a container started with `--network none`), **when** the CLI is configured and built with tests for the host, **then** it configures, builds and the suite passes, and the configure log contains no download or clone.
- [ ] **Given** the tree, **when** the fetch check runs, **then** no `FetchContent_Declare`, `FetchContent_MakeAvailable`, `ExternalProject_Add`, `file(DOWNLOAD`, `GIT_REPOSITORY` or `URL ` remains in any `CMakeLists.txt` or `*.cmake` file under `lib/src/cli/` outside `third_party/<name>/` trees and `build/`, and no `FIND_PACKAGE_ARGS` remains anywhere. (66h's standing check asserts this; this item makes it pass.)
- [ ] **Given** a machine with Homebrew's or a distribution's nlohmann/json, CLI11, yaml-cpp, replxx, json-schema-validator or Catch2 installed, **when** the CLI is configured, **then** the build compiles the repository's copy of each and the cache names no path outside the checkout for them.
- [ ] **Given** the manifest, **when** `vendor_dependency.py --verify` runs (offline, as a ctest case), **then** every imported tree's content digest, computed from the files git tracks, equals the manifest's; one changed, added, missing or ignored file fails it, naming the file.
- [ ] **Given** a developer with network, **when** `vendor_dependency.py --verify-upstream <name>` runs, **then** it downloads the pinned archive, checks its SHA-256, applies the keep list and reports the tree identical to the repository's.
- [ ] **Given** each of the 24 trees, **then** its licence file is in its directory and the manifest names its licence, upstream URL, version and commit.
- [ ] **Given** the five targets, **when** CI runs, **then** every row is green, `cli.no_listen_symbols` and the link policy pass unchanged, and `apogee version`'s output and the release archives' layout are what they were.
- [ ] `clone llama.cpp` no longer exists as a stage that reaches the network; `make pr-ci` rehearses the same graph CI runs.

## Constraints

- **Nothing third-party is edited** (`third_party/README.md`; [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). Every file kept is byte-identical to upstream's at the pin. A trim removes whole directories and never touches a kept file, including upstream's own build files. This item makes the rule checkable for the first time (`--verify`).
- **The same code is compiled as today.** Same pins, same options (`ApogeeDependencies.cmake:259-367`, `third_party/CMakeLists.txt:89-118`), same targets. The one intended difference: a machine that was picking up a system copy now compiles the pinned one.
- **Interactive turns never open a listening socket** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → the invariant). `cmake/mbedtls_user_config.h` still compiles mbedTLS's socket module out, llama-common still loses its cpp-httplib link (`third_party/CMakeLists.txt:181-188`), and `cli.no_listen_symbols` scans the same libraries. No allow-list entry.
- **Layers and the link policy hold** ([ADR 0001](../../../adrs/cli/layer-enforcement.md); `cmake/ApogeeLinkPolicy.cmake`). Which module may link which library does not change; `third_party/` stays outside the layers.
- **No command, flag or output changes** ([ADR 0002](../../../adrs/cli/mode-parity.md)): nothing to place in any door. **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)): the binary's behaviour, the archive names and the converter's seeding with `retired-digests.txt` are untouched.
- **Every CI compiler builds without a warning of ours** (CLAUDE.md → Code Style). Third-party targets keep exactly the quieting they have: `apogee_quiet_third_party`, `SYSTEM` where it is set today and not where it is not (llama.cpp is not). Lint and format scope stay `source/` and `tests/`.
- **MIT kept** (the user's decision 1). Every imported tree is MIT, BSD, Apache-2.0, Boost or public domain (the spike's licence reading); each keeps its notice.
- **The build never runs the import script.** Only a developer moving a pin does, and that is the only step in this item that uses the network.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `third_party/<name>/` (24 new directories) | Each tree at its present pin, trimmed to its keep list, with its licence file. Names are upstream's: `llama.cpp/`, `sqlite/`, `mbedtls/`, `tree-sitter/runtime/` and `tree-sitter/<grammar>/`, `catch2/`, `nlohmann-json/`, and so on. |
| `third_party/pins.json` (new) | The manifest, one entry per tree: name, upstream URL, version, commit, the archive's URL and SHA-256, licence and licence file, the keep list (directories and top-level files), and the imported tree's digest (SHA-256 over the sorted list of path and file hash). The one place a pin is written. |
| `scripts/vendor_dependency.py` (new) | `<name> --version <tag>`: download the archive, check or record its SHA-256, unpack, keep only the keep list, replace `third_party/<name>/`, write the manifest entry. `--verify`: offline, recompute every digest from `git ls-files`. `--verify-upstream`: re-download and compare. Standard library only. For llama.cpp it also runs the converter copy from the same unpacked archive, so both move together. |
| `scripts/vendor_llama_convert.py`, `third_party/llama.cpp-convert/README.md` | `--from` takes the unpacked upstream archive the import script hands it, since the trimmed tree no longer has the converter's files. Its digests and seeding contract are unchanged. |
| `cmake/ApogeeDependencies.cmake` (`:1-120`, `:233-424`) | `include(FetchContent)` and every declaration go. `apogee_make_available` becomes `apogee_add_vendored(<name>)`: `add_subdirectory` of the repository's tree with the same policy floor and quieting, setting `<name>_SOURCE_DIR` as before (`:380-381` and `:421-423` read it). No `FIND_PACKAGE_ARGS`. The header comment records the 2026-12-09 revision of the 2026-08-24 strategy. |
| `third_party/CMakeLists.txt` (`:25-31`, `:69-81`, `:120`, `:135-144`), `third_party/tree-sitter/CMakeLists.txt` (`:45-55` and each call) | The same: paths into the repository in place of fetches. The pin comments point at `pins.json`. |
| `source/CMakeLists.txt` (`:160-166`) | The comment's `FIND_PACKAGE_ARGS` story is put in the past tense; `COMPONENT apogee` stays. |
| `../../../.gitattributes` | `lib/src/cli/third_party/** -text`, so no line ending is rewritten, and `linguist-vendored` so the repository's language statistics stay Apogee's. |
| `../../../.gitignore` | A negation for `lib/src/cli/third_party/**`, so no upstream directory named `build` or `Testing` is dropped. |
| `tests/CMakeLists.txt` | `cli.third_party_matches_pins`: runs `--verify`. |
| `../../scripts/cicd.sh` (`:29`, `:98`, `:220`, `:240-262`), `../../../.github/workflows/ci.yml` (`:129`, `:383-398`, `:513`), `../../scripts/pr-ci.sh` (`:19`, `:298-343`), `../../scripts/required-checks.py` | `--clone-llama` and its job become `--verify-pins`: the manifest check alone, no network. The builds wait on it in the same place. The required-check list follows the job's new name. |
| `../../scripts/cross-windows.sh` (`:27-28`, `:96`, `:115`) | Per the open question: reads curl and zlib from `third_party/` once those trees exist. |
| `third_party/README.md` | Rewritten: what lives here is everything; the roster table gains every tree; "Updating a pin" names the script and the two verifies; the dead link at `:5` is fixed. |

**The keep lists** (from Evidence 5 and 7, each proved by the offline build on all five targets, not by the macOS reading alone, since other platforms compile other files):
- llama.cpp: `CMakeLists.txt`, `LICENSE`, `licenses/`, `cmake/`, `include/`, `src/`, `common/`, `ggml/`, `vendor/`, `tools/mtmd/`. 39 MB of 174.
- mbedTLS: `library/`, `include/`, `3rdparty/`, `framework/` (its build stops without it), `cmake/`, `pkgconfig/`, the top-level build and licence files. `tests/` and `programs/` go only if the unedited build configures without them; otherwise they stay.
- Grammars: `src/` (and `common/` for TypeScript), `LICENSE`. Runtime: `lib/`, `LICENSE`.
- SQLite: `sqlite3.c`, `sqlite3.h`, `sqlite3ext.h`. Header-only libraries: their include directory and licence. The rest: `src/`, `include/`, `cmake/`, top-level build and licence files; Catch2 also `extras/`.

**Reference.**
- In-house precedent: `vendor_llama_convert.py` and `llama.cpp-convert/` (a verbatim copy made by a script, licence beside it); the `URL_HASH` pins already on 17 trees.
- External: this is plain vendoring, as SQLite's own amalgamation is meant to be used.
- Deliberate divergence from the 2026-08-24 decision (`ApogeeDependencies.cmake:3-6`): no fetch and no system copy, by the user's decision 6.

**Docs when it ships:**
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment (`:29`, `:30`): "FetchContent … `FIND_PACKAGE_ARGS`" becomes "sources in `third_party/`, pinned in `pins.json`"; the third-party rule gains a line there, since none states it today.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies and Adding a dependency: the strategy paragraph, each row's "fetched" wording, and the four steps.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network in any test or build step.

- **`cli.third_party_matches_pins`** (new). Every tree's digest equals the manifest's. A unit test of the script over a temporary tree: a changed byte, an added file, a missing file and a git-ignored file each fail, naming the path.
- **The fetch check** (66h's standing check). The grep in the acceptance criteria. This item adds nothing that would fail it.
- **The offline build.** One CI job (Linux x64) configures with `FETCHCONTENT_FULLY_DISCONNECTED=ON` set as a belt, builds and runs the suite in a container with no network. A leftover fetch fails at configure.
- **The system-copy probe.** A configure with a decoy package directory on `CMAKE_PREFIX_PATH` holding a `nlohmann_jsonConfig.cmake` that fails if included; the configure must pass.
- **The whole suite** on all five targets, with `cli.no_listen_symbols`, the link policy and `cli.install_is_ours_only` unchanged.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci` with the machine's network off.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| Copied directories, `git subtree`, or git submodules? | `[default]` | **Copied directories with the manifest.** Submodules fail the rule outright: a submodule is a pointer, the source stays on GitHub, and a clean checkout still clones 24 repositories, any of which can vanish. `git subtree` puts the source in the repository but either drags in upstream's history (llama.cpp's is 446 MB) or, squashed, is a plain copy with extra merge commits; it cannot trim, and it cannot import the four trees that are release archives and not git commits (SQLite's zip, mbedTLS's release tarball with its generated sources, and the archive pins). |
| Trim the trees, or copy them whole? | `[default]` | **Trim, by whole directories, from a keep list in the manifest.** Whole costs +406 MB checked out and about +70 MB stored; trimmed costs +186 MB and about +18.5 MB (Evidence 6). What is dropped is tests, docs, examples and model files nobody compiles, and the script can show it is only that. Kept files are never altered. |
| Git LFS for the large files? | `[default]` | **No.** LFS fetches from a server at checkout, which is the dependency this item removes. The largest file is 29.7 MB, under GitHub's limits (general knowledge; the push proves it). |
| How is a pin moved? | `[default]` | `vendor_dependency.py <name> --version <tag>` in its own commit, the message saying what changed upstream and why (the README's existing rule). The reviewer runs `--verify-upstream <name>`; CI runs `--verify`. Each move adds the tree's stored size to history for good (about 7 MB for llama.cpp), so moves stay deliberate. |
| Are the seven tag-only pins re-resolved? | `[default]` | Yes: the import records each tag's commit and the archive's SHA-256 at import, so every tree ends with a commit and a hash. |
| What replaces the `clone llama.cpp` job? | `[default]` | A `verify pins` job in the same place: offline, seconds. Keeping the old name for a job that clones nothing would mislead. If branch protection must be changed by hand for the new name, the build says so and `required-checks.py --verify` proves the result. |
| curl and zlib: the local cross-build clones them (`cross-windows.sh:96`, `:115`). | `[default]` | This item imports curl `8.11.1` and zlib `1.3.1`, the versions that script already pins, so `make pr-ci` needs no network; [66b](linux-ships-alone.md) then builds Linux's curl and zlib from the same trees (and moves their pins if it needs to). Their sizes are not measured; the import reports them. |
| Windows CI links MSYS2's prebuilt `curl-winssl` and zlib into `apogee.exe`: third-party code in the executable whose source is not in the repository. | `[default]` | Not changed here. It is recorded in [66h](the-no-external-dependencies-rule.md)'s list as a known remaining outside input, with a follow-on proposed: Windows builds the repository's curl (over Schannel) and zlib, as the cross-build already does. macOS's curl and zlib are parts of the operating system and stay. |
| Where the rule's wording and the standing check live. | `(consumed decision)` | [66h](the-no-external-dependencies-rule.md). |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-08-24 | FetchContent with `FIND_PACKAGE_ARGS`: a system copy preferred, the network the fallback (`ApogeeDependencies.cmake:3-6`). Revised by the 2026-12-09 rows below. | the spec |
| 2026-12-09 | Apogee stays MIT; no external dependencies is a hard rule from now on. | the user |
| 2026-12-09 | The rule covers what ships plus the CLI build fetching nothing from the network: every dependency's source pinned in the repo, Catch2 included. The design app's npm packages and the mod's TypeScript stay ordinary development tools. | the user |
| 2026-12-09 | The big engines (llama.cpp, SQLite, tree-sitter and its grammars, mbedTLS, curl) stay bundled permissive third-party code for now; copying them into the repository does not make them Apogee's own. | the user |
| 2026-12-09 | Placement: v0.2.6, CLI track 66, item 66i, gated on nothing, gating 66b. | the user |
| 2026-12-09 | The count is 24 declared trees in three files, 23 fetched on the spike's Mac because Homebrew's nlohmann/json 3.12.0 was taken in place of the pinned 3.11.3; the brief's "23" and its two `third_party` line numbers are corrected in Evidence 1. | the spike |

## Out of scope

- **The Python runtime and the wheels** ([66f](bundled-python-runtime.md), [66g](bundled-python-packages.md)). They are binaries per platform and far larger; those items decide how they are carried.
- **Compiler toolchains and build tools:** the compilers, CMake, Ninja, make, pkg-config, git, the Python that runs test scripts, MSYS2's toolchain packages, the CI runner images and the GitHub Actions the workflows use. They build Apogee and are not in it.
- **Making any of these libraries Apogee's own** ([66k](small-libraries-first-party.md) for the small ones; later tracks for the engines).
- **Linux's curl, zlib and C++ runtime linked statically** ([66b](linux-ships-alone.md)), and Windows CI's MSYS2 curl (the open question's follow-on).
- **Moving any pin.** Every tree is imported at the version built today.
- **The Mac app, the design app and the mod.** The Mac app has no remote packages; the other two are development tools by the user's decision 6.
- **The notices file and `apogee licenses`**, if 66h keeps them: this item only keeps each licence beside its tree.

## Links

- **Blocked by:** — · **Blocks:** [66b](linux-ships-alone.md)
- **Sibling:** [66h](the-no-external-dependencies-rule.md) (the rule and its standing check), [66k](small-libraries-first-party.md) (replaces some of these trees later), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66j](the-exceptions-list.md).
- **Revises:** the 2026-08-24 dependency strategy (`lib/src/cli/cmake/ApogeeDependencies.cmake:3-6`; [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies).
