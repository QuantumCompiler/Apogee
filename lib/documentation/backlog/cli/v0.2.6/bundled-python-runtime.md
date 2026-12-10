# CLI-66f · A Python runtime carried in Apogee

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🟢 Ready |
| **Fix version** | v0.2.6 |
| **Component** | `training/python_env` (the environment's base Python), `train setup`, `bootstrap`, the code-execution server's registration, `check`'s Training rows, the home layout |
| **Labels** | `one-executable` `python-runtime` `training` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | — |
| **Blocks** | [66g](bundled-python-packages.md) |
| **Reporter** | The one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

The Python environment Apogee owns (`training/venv`) is made today from whichever `python3.<minor>` on `PATH` every requirement set runs on, and the code-execution server falls back to `python3` on `PATH`. Without a fitting system Python, training, the MLX backend, video, voice and code execution cannot start. This item carries a standalone CPython 3.12 inside Apogee, pinned with its hash, unpacks and verifies it under `APOGEE_HOME` on first use, and builds the environment and the code-execution server on it. It is still a captured child. It closes the interpreter half of the spike's wall **W6**; [66g](bundled-python-packages.md) closes the packages half.

## Description

### User story

**As** someone who installs Apogee on a machine with no Python, or with a Python too new for one of the sets,
**I want** Apogee to bring the interpreter its own Python features run on,
**so that** training, MLX, video, voice and code execution work without my installing or choosing a Python.

### Background

The user asked on 2026-12-05 to bundle every dependency into Apogee as one executable, and called it (Decision log): every feature ships inside Apogee, v0.2.6, track 66. The Python boundary itself is unchanged: [SPEC.md](../../../assistant/cli/SPEC.md):9 keeps "every heavy runtime a captured child", and SPEC.md:22 (Revised 2026-12-05) says the Python runtime comes from Apogee "still run as a captured child". What changes is where the interpreter comes from: Apogee, never the system.

The shape: the release build embeds one python-build-standalone archive for its target (a relocatable CPython that runs from any directory), with its SHA-256 compiled in. The first thing that needs Python (`train setup`, `bootstrap`, the mlx backend, the code-execution server's registration, `check --fix`) unpacks it under `APOGEE_HOME`, verifies it, and names it as the base Python. `python -m venv` then runs on it exactly as today, so the environment's layout, record and every reader of `training/venv` stay as they are.

Why 3.12: the picker today takes "the newest Python every set runs on". The sets' ranges (Evidence 3) meet only at 3.11 and 3.12: `mlx`, `mlx-video` need ≥3.11, `voice` and `mlx-audio` need <3.13. 3.12 is the newer of the two.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): `apogee 0.2.4 (4a36f5de, 2026-12-05)`, `check` and `check --fix` in a scratch `APOGEE_HOME`, the source read at `4a36f5de`.

1. **W6 — the base Python is the system's.** `locate_base_python` (`lib/src/cli/source/business/training/python_env.cpp:1015-1044`) takes a configured path or the first `python3`/`python` on `PATH` (`:1036-1041`), else `no python3 on PATH -- install Python 3, or set training.python in the config`. `python_candidates` (`:1060-…`) scans `python3.<minor>`, `python3`, `python` on `PATH`; `choose_base_python` (`:1138-1200`) picks the newest every host set runs on, explains what it passed over (`passed_over`, `:1108-1134`) and otherwise says `install one, such as 'brew install python@3.12'`. `PythonEnv::create` runs `<base> -m venv <dir>` (`:858-879`, `-m venv` at `:871`). `train setup` reaches the picker at `presentation/cli/train.cpp:2219` and `:2263-2264` (`--python` or `training.python`).
2. **The code-execution server** registers under the training environment's interpreter when it exists, else `python3` on `PATH` (`presentation/operations/code_exec_server.cpp:43-66`, `find_on_path("python3")` at `:56`). `code_exec_server.py` imports only the standard library (`lib/src/cli/assets/mcp/code_exec_server.py:49-59`), so it runs on the bare interpreter with no environment. In the sandbox: `skip code-exec … not registered -- it would run under /opt/homebrew/bin/python3 (python3 on PATH)`.
3. **The sets' Python ranges** (`python_env.cpp:82-93`, `kRangesReviewed` 2026-10-21; names at `:35-37`): `prepare` ≥3.10, `mlx` ≥3.11, `peft` ≥3.10, `convert` ≥3.10, `mlx-vlm` ≥3.10, `video` ≥3.10, `voice` ≥3.10 <3.13, `mlx-embeddings` ≥3.10, `mlx-video` ≥3.11, `mlx-audio` ≥3.10 <3.13. Their intersection is 3.11–3.12.
4. **Who runs the interpreter** (each a captured child, unchanged): `business/training/script_runner.cpp:84`, `data/backends/mlx_local.cpp:1167` (the environment's `bin/python`, `:156`, `:877`), `data/backends/mlx_embed.cpp:324`, the video and voice runtimes (`business/video/runtime.cpp:57`, `:461`, `:588`).
5. **Bootstrap** installs each host set through `train setup --with <set>` (`presentation/cli/bootstrap_cmd.cpp:103-128`), then registers the code-execution server "after the runtimes so it runs under the environment they made" (`:129-…`).
6. **The home** holds the environment at `<APOGEE_HOME>/training/venv` (`data/contracts/layout.cpp:175`, `layout.h:120`).
7. **In the sandbox** (`check.txt`): `skip python env not set up -- only 'datasets prepare' and the trainers need it (never the system Python)`, with `run: apogee train setup`; every Python row optional.
8. **Sizes.** A base Python on this Mac: 63–187 MB per Homebrew Cellar version (measured). The python-build-standalone `install_only_stripped` archive for one target: about 20–35 MB compressed, about 70–110 MB unpacked (**estimates**, not measured; the pin records the real figures).
9. **Windows starts no child** (found writing this ticket): `platform::supports_child_processes()` is `false` on Windows (`infrastructure/platform/child_process.cpp:334-340`), so no Python feature runs there today, with or without an interpreter.

## Acceptance criteria

- [ ] **Given** a macOS or Linux sandbox whose `PATH` holds no `python3`/`python`, **when** `apogee train setup` runs, **then** the bundled CPython 3.12 is unpacked under the home, verified, and the environment is made from it; `train setup`'s words name it ("the Python Apogee carries, 3.12.x"), not a `PATH` search.
- [ ] **Given** the archive unpacked earlier and one file in it altered, **when** anything needs the interpreter, **then** the verification fails, the tree is replaced from the copy in the binary, and the run continues; an unpack that cannot complete (disk full) leaves no half tree and says why.
- [ ] **Given** two `apogee` processes needing the interpreter at once on a fresh home, **when** both run, **then** one unpacks, the other waits on the lock and uses the result; neither sees a partial tree.
- [ ] **Given** a fresh home, **when** `apogee bootstrap` runs (and `--minimal` does not), **then** the code-execution server is registered under the training environment's interpreter, or under the bundled interpreter when no environment exists, never `python3` on `PATH`.
- [ ] **Given** an environment made earlier from a system Python, **when** `apogee check` runs, **then** it keeps working and `check` says it was made from a Python outside Apogee, with `apogee train setup --rebuild` as the way onto the bundled one; nothing is rebuilt unasked.
- [ ] **Given** `training.python` or `--python` naming an interpreter, **when** `train setup` runs, **then** that interpreter is used as today (the open question's default).
- [ ] **Given** the bundled version, **when** the suite runs, **then** a test asserts it lies inside every set's range, so a range or version change cannot silently leave a set unrunnable.
- [ ] `check` rows: the interpreter row says `carried in Apogee (CPython 3.12.x)`, and no row tells the person to install Python.
- [ ] The full suite is green on all five targets; the release archives' binaries for macOS and Linux carry the archive and its hash.

## Constraints

- **Every heavy runtime a captured child** ([SPEC.md](../../../assistant/cli/SPEC.md):9, :22). The interpreter is never linked or embedded as a library; it runs as a child over pipes, as today.
- **Never the system Python** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md):30, "installed into that environment on demand … never linked"; the existing rule for the environment). This item extends it to the base interpreter.
- **One install layout** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants: all install paths produce an identical layout). The unpack directory is a named path in `data/contracts/layout.h`, the same for every install mode.
- **Verified before use.** The archive's SHA-256 is compiled into the binary; the unpacked tree carries a marker recording it and is checked before each first use in a process.
- **No network.** Unpacking needs nothing outside the binary; an air-gapped machine gets the interpreter.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)): an existing environment, its record and `training.python` keep their meaning.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The embedded archive is a Data-layer asset (`contracts/assets_*`, as the converter's files are); the unpack lives with `training/python_env`.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `cmake/ApogeeDependencies.cmake` (or a new `cmake/ApogeePythonRuntime.cmake`) | Per target, the python-build-standalone `install_only_stripped` archive for CPython 3.12.x at a pinned release, by URL and `URL_HASH SHA256`, fetched at configure like every other dependency; embedded as a compiled-in asset. Windows: none (open question). |
| `source/data/contracts/assets_python.cpp` (new), `assets.h` | The archive's bytes, its version and hash. |
| `source/data/contracts/layout.h`, `layout.cpp` | `python_runtime_dir()`: `<APOGEE_HOME>/runtime/python-3.12.x` (working name). |
| `source/business/training/python_env.cpp`, `.h` | `ensure_bundled_python()` unpacks under a file lock into a temporary sibling, verifies, renames into place, writes the marker; `locate_base_python` (`:1015-1044`) and `choose_base_python` (`:1138-1200`) answer it when nothing is configured; `python_candidates` (`:1060`) and the `PATH` scan go; `passed_over` and the `brew install python@3.12` words go. |
| `source/presentation/cli/train.cpp` (`:2219`, `:2263-2264`, `:2318`, `:2391`) | `train setup` names the bundled interpreter; `--python` stays as the override. |
| `source/presentation/operations/code_exec_server.cpp` (`:43-66`) | The fallback is the bundled interpreter, not `python3` on `PATH`. |
| `source/presentation/cli/bootstrap_cmd.cpp` | No step change; its runtime steps now never fail for lack of a Python. |
| `source/presentation/cli/check.cpp` | The Training rows: the interpreter row, the environment's origin, the code-exec row's interpreter. |
| `lib/scripts/package.sh`, `.github/actions/package/action.yml` | Nothing to add to the archive (the interpreter is in the binary); the packaging check records the binary's growth. |

**Reference.**
- In-house precedents: the vendored converter's 114 files compiled in and seeded under the home (`assets_converter.cpp`); the training scripts seeded by `check --fix` and checked against the shipped copy.
- Prior art: python-build-standalone (the relocatable CPython builds that uv and others install from). Deliberate divergence: Apogee carries the archive in its binary instead of downloading it.

**Docs when it ships:**
- [training.md](../../../reference/cli/training.md) → The Python boundary and "Which Python": the bundled interpreter replaces the `PATH` picker; `--python`/`training.python` remain the override.
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Key dependencies, and [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): the carried runtime, the home's new directory.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) records the change.

## Testing

Hermetic: a temporary `APOGEE_HOME`, a `PATH` with no Python, no network, real weights never, no model downloads. Unit tests use a small fake archive through the same unpack seam; one `cli.*` case unpacks the real one.

- **`tests/business/training/python_env_test.cpp`** — unpack, verify, re-unpack on a tampered tree, the lock between two unpackers, an unpack interrupted (no partial tree), the bundled version inside every set's range, the override still honoured.
- **`tests/presentation/cli/train_test.cpp`** — `train setup` with no Python on `PATH` makes the environment (with the mock runner for pip) and names the bundled interpreter.
- **`tests/presentation/cli/mcp_presets_cmd_test.cpp`**, **`bootstrap_cmd_test.cpp`** — the code-execution server's interpreter is the environment's or the bundled one.
- **`tests/presentation/cli/check_test.cpp`** — the rows, including an environment made from a system Python.
- **`cli.*` against the real binary** — on a fresh home with an empty `PATH`, the bundled interpreter unpacks and `python -c 'import sys; print(sys.version)'` through it says 3.12.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| Does `--python` / `training.python` survive? | `[default]` | Yes, as an explicit override only: a person who names an interpreter gets it, as today. Nothing searches `PATH`. |
| Windows? | `[default]` | Not carried on Windows while it starts no child (Evidence 9): an interpreter there could not run. The Windows archive says so in `check`; the day Windows gains child processes, its python-build-standalone archive joins under this item's mechanism. |
| An environment made from a system Python before this ships? | `[default]` | Kept and used; `check` names its origin and `train setup --rebuild` as the way onto the bundled one. Rebuilding unasked would re-install gigabytes. |
| Embedded in the binary, or unpacked from a file beside it? | `[default]` | Embedded: the binary ships alone (the user's call). Growth about 20–35 MB per target (estimate). |
| Which 3.12 patch? | `[default]` | The newest python-build-standalone release of 3.12 on the build day, pinned by hash; a later one is a deliberate bump. |
| Do the pinned CPython build and the wheels live in the repository, as the CLI's C++ sources do under [66i](dependency-sources-in-the-repo.md)? | `[default]` | No. They are gigabytes of prebuilt files per target, too large for the repository. The release pipeline takes them at packaging time by pinned version and recorded hash, refusing any mismatch, and a user's machine never downloads them. They are named in [66h](the-no-external-dependencies-rule.md)'s rule as the one packaging-time input, and the user may veto this. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: every feature ships inside Apogee, not only the everyday ones. | the user |
| 2026-12-05 | Placement: a new later release, v0.2.6, CLI track 66. | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 ([66a](relicense-to-gplv3.md)); recorded in [SPEC.md](../../../assistant/cli/SPEC.md) (Revised 2026-12-05). CPython's PSF licence needs no change, so this item is not gated on it. | the user |
| 2026-12-05 | CPython 3.12: the newest version inside every set's range (3.11–3.12). | the spike |
| 2026-12-05 | python-build-standalone: relocatable, published per target, the interpreter uv and others install. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |
| 2026-12-09 | **Kept** (the no-external-dependencies spike). The relicensing above is cancelled: Apogee stays MIT. Python and its packages still come inside Apogee now (the user's call the same day); they are permissive third-party code, the stopgap, and replacing each Python feature with Apogee's own native code is later spikes. The notices are [66h](the-no-external-dependencies-rule.md)'s. | the user |

## Out of scope

- The requirement sets' packages, still installed by pip from the index until [66g](bundled-python-packages.md).
- Linking Python into the binary: the interpreter stays a child.
- Windows Python features (Open questions).

## Links

- **Blocked by:** — · **Blocks:** [66g](bundled-python-packages.md)
- **Relates to:**
  - [66h](the-no-external-dependencies-rule.md): the third-party notices list CPython and the libraries its build carries.
  - [66e](git-in-process.md), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66b](linux-ships-alone.md), [66i](dependency-sources-in-the-repo.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md): the track's other items. Cancelled: [66a](relicense-to-gplv3.md).
