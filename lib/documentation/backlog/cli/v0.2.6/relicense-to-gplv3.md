# CLI-66a · Apogee relicensed from MIT to GPLv3

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | ❌ Cancelled |
| **Fix version** | v0.2.6 |
| **Component** | The repository's licence (LICENSE, README, the mod's manifests), a notices asset compiled into the binary, a new `apogee licenses` verb, and the release packaging (`package.sh`, the package action, the release script, the Mac app's and the mod's zips) |
| **Labels** | `licence` `one-executable` `release-packaging` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | — |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

**Cancelled 2026-12-09 (the user's call).** Apogee stays MIT and depends on nothing outside itself; no GPL code is linked. The rule that replaces this item is [66h](the-no-external-dependencies-rule.md), which also takes over the notices and `apogee licenses` described below. The rest of this document is kept as the record of the 2026-12-05 plan; nothing in it is to be built.

Apogee is MIT-licensed today, which keeps GPL code (ffmpeg built with x264 and libass, poppler) out of the binary. By the user's call of 2026-12-05 Apogee becomes GPLv3. This item changes the licence everywhere it is stated, carries a notice for every component linked or shipped inside the binary (compiled in and printed by a new `apogee licenses`), and makes every release archive carry the licence, the notices and the source offer GPLv3 requires. It is the enabler of track 66: 66c and 66d link GPL code and wait on it.

## Description

### User story

**As** the person who ships Apogee, **I want** the project licensed under GPLv3, with every bundled component's licence carried and printed by the binary itself, **so that** ffmpeg and poppler can be linked into the one executable lawfully, and anyone who receives a release knows what is in it, under what terms, and where its source is.

### Background

The user asked on 2026-12-05 for every dependency to ship inside Apogee as one executable. The spike found that the remaining outside programs are mostly GPL: ffmpeg as Apogee uses it (`--enable-gpl --enable-version3` with x264 and libass, so GPLv3), poppler's `pdftotext` and git (GPL-2). An MIT program cannot link them and stay MIT. The user's call the same day: **Apogee is relicensed from MIT to GPLv3**, recorded in [SPEC.md](../../../assistant/cli/SPEC.md) → Background as the revision dated 2026-12-05.

The relicensing is a change of text and packaging, not of behaviour. It touches four kinds of place:

1. **Where the licence is stated.** The root LICENSE, the README's License section, the mod's three plugin manifests and the test that asserts one of them.
2. **What the binary carries.** A notices asset (one entry per component, with its licence text) compiled in like every other asset, and a verb that prints it. Today nothing in the binary names its components or their licences.
3. **What a release carries.** Every archive gets LICENSE and the notices beside the binary, and the release gets the corresponding source GPLv3 §6 asks for. That includes the fetched components' sources at their pins, which the tag's own source archive does not contain.
4. **Where the GPL stance is recorded.** The DEVELOPER.md dependency table gains a licence column, and the note that GNU readline "was ruled out on licence grounds (GPL)" becomes history. replxx stays: nothing here replaces it.

Releases up to and including the last MIT one stay MIT for anyone who has them; a licence cannot be withdrawn from copies already given. The change applies from the first release that carries it.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): the newest macOS build `apogee 0.2.4 (4a36f5de, 2026-12-05)`, 60,927,000 bytes, read with `otool -L`; sources read at `4a36f5de`.

1. **Where MIT is stated today.**
   - `LICENSE:1` `MIT License`, `Copyright (c) 2026 QuantumCompiler`.
   - `README.md:121-123`: `## License`, then `[MIT](LICENSE).`
   - `lib/src/mod/.claude-plugin/plugin.json:6` `"license": "MIT"`.
   - `lib/src/mod/claude-code/.claude-plugin/plugin.json:6` `"license": "MIT"`.
   - `lib/src/mod/claude-code/dev/.claude-plugin/plugin.json:6` `"license": "MIT"`: the dev channel's manifest, which the spike's split did not list.
   - `lib/src/mod/tests/claude-code/plugin.test.mjs:125` `assert.equal(manifest.license, 'MIT')`: a test pins the old licence.
   - `lib/src/mod/package.json` has **no** `license` field (it is `"private": true` and only runs the mod's checks).
   - `.claude-plugin/marketplace.json` (the repository root) has no licence field.
2. **The Apple app has no about box or notices.** No licence or acknowledgements text anywhere under `lib/src/darwin` (searched for `licen`, `acknowledg`, `notice`). Its release zip is `Apogee.app` plus a `README.txt` written by `lib/src/darwin/scripts/build.sh:228-243`. The README names neither a licence nor the source.
3. **What a CLI archive carries.** `lib/scripts/package.sh:76-83`: the binary, the four completion stubs and `machine-schema.json`, and nothing else. No LICENSE, no notices. The `.source` record (`package.sh:85-88`) is a commit and a tree for the release script. It is not a source offer. `release-from-pr.sh:523` publishes the archives with `gh release create … --generate-notes`.
4. **The mod's zip** (`lib/src/mod/scripts/package.mjs`, header comment) holds `.claude-plugin/plugin.json`, `hooks/`, `src/` and `types/` and deliberately leaves out everything else. No LICENSE.
5. **What the binary links or carries, by target** (the notices' inventory).
   - Everything static (`lib/src/cli/CMakeLists.txt:98`, `BUILD_SHARED_LIBS OFF … "Apogee links everything statically; the executable ships alone"`).
   - llama.cpp `b11151` (ggml, mtmd, llama-common), SQLite 3.53.4 with FTS5, tree-sitter `v0.27.0` and twelve grammars, FTXUI 7.0.3, nlohmann/json 3.11.3, CLI11 2.4.2, yaml-cpp 0.8.0, replxx 0.0.4, json-schema-validator 2.3.0, cpp-httplib 0.56.0, mbedTLS 3.6.8 (`cmake/ApogeeDependencies.cmake:236-375`).
   - Nayuki's QR Code generator `v1.8.0` (MIT), at `ApogeeDependencies.cmake:370-380`. The spike's list missed it; [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies records it.
   - Compiled-in assets: Apogee's own prompts, schemas, recipes, kits and Python drivers, and the vendored llama.cpp converter (114 files, `gguf-py` included, MIT per `third_party/llama.cpp-convert/README.md:14`).
   - **Windows only:** curl-winssl and zlib, static, *and curl's static closure*. `ApogeeDependencies.cmake:191-204` reads it from pkg-config (on MSYS2: brotli, zstd, nghttp2, libpsl, libidn2, libssh2). These ship inside `apogee.exe`, so they need notices too, and libidn2's terms differ from the rest. The exact closure is whatever pkg-config answers on the runner, so the notices for Windows are read at build time, never written by hand.
   - **macOS:** `otool -L` lists only parts of macOS (`/usr/lib/libz.1.dylib`, `/usr/lib/libcurl.4.dylib`, libc++, libSystem, libobjc, Accelerate, Foundation, Metal, MetalKit, CoreFoundation), which the system provides and Apogee does not ship.
   - **Linux** loads libcurl4, zlib1g and libstdc++ from the system today (W1). [66b](linux-ships-alone.md) links them in, and its notices join this inventory.
6. **Each component's licence is in its own source tree at its pin.** Examples: `third_party/llama.cpp-convert/LICENSE` (MIT), mbedTLS's `LICENSE` (Apache-2.0 OR GPL-2.0-or-later), the tree-sitter pins (all MIT, MILESTONES.md → the code graph's pin table). A generator can read every one from the fetched sources rather than from a hand-kept list.
7. **The precedent for a compiled-in text.** `lib/src/cli/source/data/contracts/assets_*.cpp` are generated from files by `lib/src/cli/scripts/generate_*_assets.py`. `tests/data/contracts/assets_test.cpp` fails the build when a literal drifts from its file (header of `assets_video.cpp:7-12`).
8. **Every leaf is a row in the doors' tables.** `presentation/cli/remote_parity.cpp` (`kRows`: "every leaf of `apogee`", `version` a `Command` row at `:130`) and `presentation/cli/tui_parity.cpp` (`version` a `View` under Home at `:27`). `cli.bare_help` pins the root help (`tests/CMakeLists.txt:704-709`, `fixtures/cli/root_help.txt`). A new verb changes all three.
9. **`apogee version`'s text is several lines already** (`presentation/cli/version_command.cpp:13-27`: the version, `channel:`, `root:`, `config:`). `release-from-pr.sh:306` reads it only to compare the version. A line added at the end breaks no reader found in the repository.

## Acceptance criteria

- [ ] **Given** the repository, **when** it is searched for the old licence, **then** LICENSE is the GPLv3 text (with the project's copyright line), README's License section says GPLv3 and links LICENSE, every `plugin.json` under `lib/src/mod` (all three) says the new SPDX id, `plugin.test.mjs` asserts it, and no file outside third-party sources and history (MILESTONES.md, release notes) still calls Apogee MIT.
- [ ] **Given** a build on any of the five targets, **when** `apogee licenses` runs, **then** it lists one row per component linked into or shipped inside that target's binary: Apogee itself, every fetched library, the vendored converter, and on Windows curl and each library of its static closure. Each row has its name, version or pin, SPDX licence and upstream URL. `apogee licenses <name>` prints that component's full licence text, and `--output-format json` answers the same rows as a document (`{"object":"list","data":[…]}`, each entry with its `text`).
- [ ] **Given** the notices asset, **when** a fetched component's pin changes or a component is added to the link, **then** the build fails until the notices are regenerated. The generator reads the licence files from the fetched sources; nothing is kept by hand.
- [ ] **Given** a release archive for any target, **when** it is unpacked, **then** it holds `LICENSE` and `NOTICES.txt` beside the binary. `NOTICES.txt` is byte for byte what that binary's `apogee licenses --full` prints, and `package.sh` checks this the way it checks `machine-schema.json`.
- [ ] **Given** a published release, **when** its assets are listed, **then** it carries the corresponding source: Apogee's tree at the tag, plus every fetched component's source archive at its pin (one `apogee-<version>-source.tar.gz`). `apogee licenses` and the README name where it is.
- [ ] **Given** the Mac app's zip and the mod's zip, **when** they are unpacked, **then** each carries LICENSE, and the app's README.txt names the licence and the source.
- [ ] **Given** `apogee version`, **when** it runs, **then** its text ends with one line naming the licence, that there is no warranty, and `apogee licenses`; its earlier lines are unchanged.
- [ ] `cli.bare_help`'s golden, the remote door's table and the shell's table carry `licenses`, and the full suite is green on all five targets.

## Constraints

- **The licence is the user's call, stated once.** GPLv3 (SPEC.md → Background, revised 2026-12-05). Every place that states Apogee's licence says the same SPDX id.
- **Parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). `apogee licenses` has its JSON face (`--output-format json`). The network door runs it as a `Command` row in `remote_parity.cpp`, and the shell lists it in `tui_parity.cpp` as a view or a named skip. There is no admin-plane route; that skip is named in the change's record, per the ADR's "skipped and said".
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). `version`'s text gains a final line and nothing else. The archives gain files and keep every existing one at its path, since `install.sh`, `install.ps1` and `apogee update` extract the binary and completions by name.
- **Nothing third-party is edited** (`lib/src/cli/third_party/README.md`). Notices are read from the pinned sources, never retyped.
- **A printed text is a compiled-in asset** generated from files and drift-checked, like the existing `assets_*.cpp` ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Codebase Map; Evidence 7).
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The notices live in Data's contracts beside the other assets, and the verb is Presentation. No new module, no new link.
- **What ships is what CI tested** (CLAUDE.md → Release and Install Infrastructure). The source archive is built in the same run as the binaries, from the same fetched sources, and checked against the tree the release script already verifies.

## Technical approach

Paths under `lib/`.

| File | Change |
|---|---|
| `../LICENSE` | The GPLv3 text, its copyright line kept. |
| `../README.md` (`:121-123`) | License: GPLv3, LICENSE, `apogee licenses` for the bundled components, and where a release's source is. |
| `src/mod/.claude-plugin/plugin.json`, `src/mod/claude-code/.claude-plugin/plugin.json`, `src/mod/claude-code/dev/.claude-plugin/plugin.json` (`:6` each) | `"license"` becomes the new SPDX id. |
| `src/mod/tests/claude-code/plugin.test.mjs` (`:125`) | Asserts the new id; a sibling assertion added for the mod's own manifest. |
| `src/mod/scripts/package.mjs`, `src/mod/scripts/validate-package.mjs` | The mod's zip carries LICENSE at its top, and the validation expects it. |
| `src/darwin/scripts/build.sh` (`:211-259`) | The app's zip carries LICENSE, and README.txt names the licence and the release's source. |
| `src/cli/third_party/notices/` (new) | Apogee's own notice header and the per-component overrides a generator cannot infer (a display name, an SPDX id where the file states none). It holds no licence texts. |
| `src/cli/scripts/generate_notices.py` (new) | Reads each component's licence file from the configured build's fetched sources (`_deps/<name>-src`) and `third_party/`, plus Windows' static curl closure from the configure step's recorded list. It writes `source/data/contracts/assets_notices.cpp`. Run by a CMake custom target so a changed pin regenerates it; the drift test fails a stale copy. |
| `src/cli/source/data/contracts/assets_notices.cpp` (generated), `assets.h` | The notices as rows (`name`, `version`, `spdx`, `url`, `text`), per target where the closure differs. |
| `src/cli/source/presentation/cli/licenses_cmd.h/.cpp` (new), `registry.cpp` | `apogee licenses [name] [--full] [--output-format json]`: the rows, one text, or every text. |
| `src/cli/source/presentation/cli/version_command.cpp` (`:13-27`) | One final line: the licence, no warranty, `apogee licenses`. |
| `src/cli/source/presentation/cli/remote_parity.cpp`, `tui_parity.cpp` | `licenses` as a `Command` row; in the shell, a view under Home or a named skip. |
| `src/cli/tests/fixtures/cli/root_help.txt` | The root help with `licenses`. |
| `scripts/package.sh` (`:76-83`, after `:112`) | Stage `LICENSE` and `NOTICES.txt` (printed by the staged binary, as `machine-schema.json` is) and check the packed copy byte for byte. |
| `scripts/package-source.sh` (new) or a `package.sh` mode | `apogee-<version>-source.tar.gz`: `git archive` of the tree plus each fetched component's source at its pin, from the build's own `_deps`, with a manifest of pins and hashes. |
| `../.github/actions/package/action.yml`, `../.github/workflows/ci.yml`, `scripts/release-from-pr.sh` (`:523`) | The source archive is built once per run, kept as an artifact, and published with the release on both paths (merge and re-cut). The script refuses a release without it, as it refuses one missing an archive. |

**SPDX id.** `GPL-3.0-only` by default (the user's words were "GPLv3"; see Open questions).

**Reference.** In-house: `__machine-schema`'s print-then-check in `package.sh:103-112`, and the generated assets with their drift test. External: GPLv3 §4 (a copy of the licence with each conveyed copy), §6(d) (object code offered from a designated place, with equivalent access to the Corresponding Source "in the same way through the same place"), and §0's "Appropriate Legal Notices" for an interactive interface.

**Docs when it ships:**
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies: a Licence column; the readline note made history; "Adding a dependency" gains "regenerate the notices".
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Release and Install Infrastructure: what ships gains LICENSE, NOTICES.txt and the source archive.
- [SPEC.md](../../../assistant/cli/SPEC.md): no change (the revision is recorded).
- The README; [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network. The notices generator runs over the configured build's own fetched sources; the archive checks run over a staged directory.

- **`tests/data/contracts/assets_test.cpp`**: the notices literal equals the generator's output, every row has a non-empty `text` and an SPDX id, and the row set equals the link's component list for this target. That list comes from the same walk `cli.no_listen_symbols` uses (`tests/CMakeLists.txt:660-690`), so a library linked without a notice fails.
- **`tests/presentation/cli/licenses_cmd_test.cpp`** (new): the three faces (rows, one component, `--full`), the JSON document, an unknown name refused with the names offered, and `version`'s last line.
- **`tests/presentation/cli/remote_parity_test.cpp`**, the shell's parity test, and **`cli.bare_help`**: the new leaf is in every table.
- **`plugin.test.mjs`** and the mod's package validation: the new id, and LICENSE in the zip.
- **`package.sh` on every CI target**: LICENSE and NOTICES.txt present, NOTICES.txt equal to what the binary prints. **`release-from-pr.sh`'s own tests** (if present, else a dry run in `make pr-ci`): a release without the source archive is refused.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`; `npm run check` in `lib/src/mod`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| `GPL-3.0-only` or `GPL-3.0-or-later`? | `[default]` | `GPL-3.0-only`, the user's words ("GPLv3"). Moving to "or later" later is a one-line change while the project has one copyright holder. |
| Does the whole repository change licence (the Mac app, the mod, the design app), or only the CLI? | `[default]` | The whole repository. It has one LICENSE today, and a split licence would need per-folder notices for no gain. The mod and the app link no GPL code, but they are one project with the CLI. |
| How is the corresponding source offered? | `[default]` | As a release asset beside the binaries (GPLv3 §6(d), "the same place"): Apogee's tree plus every fetched component at its pin. A link to upstream alone is not enough, because §6(d) makes the distributor answer for a third-party server staying up. |
| Does `apogee licenses` get an admin-plane route? | `[default]` | No. The network door already runs it as a command, and its JSON face is its machine twin. The route's skip is named in the change's record (ADR 0002). |
| Where does an interactive interface show the legal notice (§0)? | `[default]` | `apogee version`'s last line and the root help's footer. The full-screen shell's Home shows the same line. The Mac app draws `apogee licenses` in a later APP item, out of scope here. |
| Is Catch2 (tests only) listed? | `[default]` | No: it is never linked into the shipped binary. The notices list what ships, per target. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | The spike's question: "take all of the dependencies for this project and make them not a dependency — bundle everything together in the application as one executable instead of relying on third-party dependencies." Every feature ships inside Apogee, not only the everyday ones. | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3, so ffmpeg, git and poppler-class GPL code can be linked in; recorded in SPEC.md → Background (revised 2026-12-05). | the user |
| 2026-12-05 | Placement: a new later release, v0.2.6, CLI track 66. This item is 66a, the enabler, gating 66c and 66d. | the user |
| 2026-12-05 | The notices are generated from the pinned sources' own licence files and drift-checked, never hand-kept; Windows' static curl closure is read at configure time because it is whatever MSYS2's pkg-config answers. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |
| 2026-12-09 | **Cancelled.** The no-external-dependencies spike reversed the relicensing: Apogee stays MIT, no GPL or LGPL code is linked or copied in, and what ffmpeg, poppler and git did is done by Apogee's own code written from public specifications. Recorded in SPEC.md → Background (revised 2026-12-09). The notices asset, `apogee licenses`, and LICENSE and NOTICES.txt in the archives move to [66h](the-no-external-dependencies-rule.md); the licence change and the source offer are dropped. | the user |

## Out of scope

- Linking any GPL component (66c, 66d) and the Linux static link (66b). Each adds its own notices through this item's generator.
- A licences screen in the Mac app (a later APP item) or in the mod's pane.
- Replacing replxx with GNU readline now that GPL is allowed.
- Code signing, notarization, or any change to how releases are signed (none today).
- Relicensing past releases: they stay MIT for whoever has them.

## Links

- **Blocked by:** — · **Blocks:** —
- **Replaced by:** [66h](the-no-external-dependencies-rule.md), the rule: no external dependencies, MIT kept.
- **Sibling:** [66b](linux-ships-alone.md), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66i](dependency-sources-in-the-repo.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md): track 66 as rewritten 2026-12-09.
- **Follows from:** the one-executable spike (2026-12-05); reversed by the no-external-dependencies spike (2026-12-09); [SPEC.md](../../../assistant/cli/SPEC.md) → Background, the revisions dated 2026-12-05 and 2026-12-09.
