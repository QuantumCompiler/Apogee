# CLI-66g · The requirement sets come from Apogee

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked |
| **Fix version** | v0.2.6 |
| **Component** | `training/python_env` (`PythonEnv::install`), `train setup`, `bootstrap`, the release pipeline's per-target builds, `check`'s Training rows |
| **Labels** | `one-executable` `python-runtime` `offline-install` `split-first` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66f](bundled-python-runtime.md) |
| **Blocks** | — |
| **Reporter** | The one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Every requirement set (`prepare`, `mlx`, `peft`, `convert`, `mlx-vlm`, `video`, `voice`, `mlx-embeddings`, and the opt-in `mlx-video` and `mlx-audio`) is installed today by pip from the Python package index, at floors that resolve to whatever is newest that day, and `mlx-video` is built by pip with git from a GitHub commit. This item makes Apogee the source: per-target wheel bundles resolved, pinned and built in CI, installed offline (`pip install --no-index`) into the environment [66f](bundled-python-runtime.md) makes, with `mlx-video` carried as a wheel built from its pinned commit. It closes the packages half of the spike's wall **W6**. One **[user]** question blocks it: whether the bundles ride inside one very large executable or come as Apogee-published runtime packs.

## Description

### User story

**As** someone installing Apogee on a machine with no internet access to the package index (or no wish to depend on it),
**I want** every Python feature's packages to come from Apogee itself, at the versions Apogee's release tested,
**so that** training, MLX, video and voice install the same way every time, offline, with nothing fetched from a third party.

### Background

The user asked on 2026-12-05 to bundle every dependency into Apogee, and called it (Decision log): every feature ships inside Apogee; v0.2.6, track 66. [SPEC.md](../../../assistant/cli/SPEC.md):22 (Revised 2026-12-05): "the Python runtime and its requirement sets come from Apogee itself instead of the system Python and pip, still run as a captured child".

The shape: CI resolves each set per target into an exact lock (every package and transitive dependency, by version and hash), downloads or builds the wheels, and publishes them as one wheelhouse per target (and per accelerator on Linux). `PythonEnv::install` stops naming floors to the index and runs `pip install --no-index --find-links <wheelhouse> --require-hashes -r <set's lock>`. The floors stay in the source as the minimum the lock must meet; the lock is the release's.

The open question is only where the wheelhouse lives: inside the binary, or in packs that Apogee publishes on its own GitHub release and `apogee bootstrap` fetches and verifies. Either way the packages come from Apogee, not from the package index.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe) unless marked an estimate: the source read at `4a36f5de`, `check` in a scratch `APOGEE_HOME`, Homebrew sizes on this Mac.

1. **W6 — the sets come from the package index.** `PythonEnv::install` (`lib/src/cli/source/business/training/python_env.cpp:881-…`) runs `<venv>/bin/python -m pip install --disable-pip-version-check <packages>` (`:908-913`), reinstalling a pinned source off its pin (`:902-907`, `:919-935`).
2. **The sets** (`python_env.cpp:95-189`): `prepare` (`datasets>=3.0`), `mlx` (`mlx-lm>=0.21`), `peft` (`torch>=2.6`, `transformers>=4.46`, `peft>=0.13`, `bitsandbytes>=0.44`, `accelerate>=1.0`; NVIDIA hosts), `convert` (`torch>=2.11`, `transformers>=4.57`, `gguf>=0.19`, `numpy>=2.2`, `sentencepiece>=0.2`, `protobuf>=4.21`), `mlx-vlm` (`>=0.6.1`), `video` (`torch`, `diffusers>=0.35`, `transformers`, `accelerate`, `ftfy`, `sentencepiece`, `peft`), `voice` (`torch`, `kokoro>=0.9.4`, `misaki[en]>=0.9.4`), `mlx-embeddings` (`>=0.1.0`), opt-in `mlx-video` (`git+https://github.com/Blaizzy/mlx-video.git@87db56a5…`, `:159-176`) and opt-in `mlx-audio` (`>=0.4.0`, `misaki[en]`, `torch`). Where each runs: `kSetHosts` (`:42-45`): `mlx`, `mlx-vlm`, `mlx-embeddings`, `mlx-video`, `mlx-audio` on Apple silicon; `peft` on NVIDIA; the rest anywhere.
3. **pip needs git for `mlx-video`.** `python_env.cpp:892-900`: without git on `PATH` the set refuses ("which pip fetches with git, and git is not on PATH -- install git …").
4. **Bootstrap installs every host set unasked except the opt-in ones** (`presentation/cli/bootstrap_cmd.cpp:103-128`), skippable with `--minimal` / `APOGEE_MINIMAL_INSTALL` and non-fatal offline ([SPEC.md](../../../assistant/cli/SPEC.md):69).
5. **The sandbox** (`check.txt`): every set row `skip … not set up`, each with its `run: apogee train setup --with <set>`.
6. **Sizes (estimates, not measured).** An Apple-silicon bootstrap environment (`prepare`, `mlx`, `convert`, `mlx-vlm`, `video`, `voice`, `mlx-embeddings`): about 1.5–2.5 GB. A Linux NVIDIA environment with `peft` and CUDA `torch`: about 4–6 GB, most of it the CUDA libraries `torch` pulls as wheels.
7. **The release host's limit** (found writing this ticket): GitHub Releases takes assets under 2 GiB each. At the estimated sizes, a single executable carrying the wheelhouse could not be one release asset on any target, and a Linux NVIDIA pack must be published in parts.
8. **Windows starts no child** (`infrastructure/platform/child_process.cpp:334-340`), so no set runs there; [66f](bundled-python-runtime.md) carries no interpreter on Windows.

### Split first

The grooming produces these documents (one per set family), each 🔒 on the one before only where it reuses its mechanism:

1. **66g1 — the mechanism, with `prepare` and `convert`.** The CI job that resolves a set into a hashed lock per target and builds the wheelhouse; the wheelhouse's format, version and hash compiled into the binary; `PythonEnv::install` offline (`--no-index --find-links --require-hashes`); `check`'s rows naming the carried lock; delivery per the **[user]** answer. `prepare` (small) and `convert` (CPU `torch`) prove it on every POSIX target.
2. **66g2 — the Apple-silicon MLX family:** `mlx`, `mlx-vlm`, `mlx-embeddings`, opt-in `mlx-audio`, and opt-in `mlx-video` as a wheel CI builds from commit `87db56a5…` (`pip wheel`), retiring `python_env.cpp:892-900`'s git requirement.
3. **66g3 — the `torch` media family:** `video` and `voice`, CPU/MPS `torch`, including every runtime fetch those packages make on their own (to be probed in the split: for example, whether `misaki[en]` downloads a language model at first use — from memory, not verified).
4. **66g4 — the NVIDIA family on Linux:** `peft` and the CUDA builds of `torch` for `convert`, `video` and `voice` on NVIDIA hosts, with the CUDA libraries' redistribution terms read first (Open questions).

## Acceptance criteria

- [ ] **Given** a sandbox with no network (the index unreachable) and the carried wheelhouse, **when** `apogee train setup --with <set>` runs for every set the host can install, **then** each installs, `pip` is never pointed at an index, and the installed versions equal the release's lock.
- [ ] **Given** the opt-in `mlx-video` set on Apple silicon with no git on `PATH`, **when** it is installed, **then** it installs from its wheel at the pinned commit, and the git refusal is gone.
- [ ] **Given** a wheelhouse altered by one byte, **when** a set installs, **then** the hash check refuses it, nothing is installed, and the words say the carried packages failed verification.
- [ ] **Given** a fresh home, **when** `apogee bootstrap` runs, **then** the host's sets install from Apogee (inside the binary, or from Apogee's own release, per the **[user]** answer) and nothing is fetched from the package index or any other third party; `--minimal` still skips it whole.
- [ ] **Given** an environment installed from the index before this ships, **when** `check` runs, **then** each set reads as installed, with a note where its versions differ from the release's lock, and `train setup --with <set>` moves it onto the lock.
- [ ] **Given** a release, **when** its archives are published, **then** every wheelhouse's lock and the licences of every package in it are recorded beside it (and in [66h](the-no-external-dependencies-rule.md)'s notices).
- [ ] The full suite is green on all five targets.

## Constraints

- **Still a captured child** ([SPEC.md](../../../assistant/cli/SPEC.md):9, :22). Packages are installed into the environment Apogee owns and run there; nothing is linked.
- **Nothing from a third party** (the user's call, 2026-12-05). No install reaches the package index, GitHub source archives or any host other than Apogee's own release (and only under the packs answer).
- **No model downloads** ([SPEC.md](../../../assistant/cli/SPEC.md) → No bundled models). The wheelhouse carries code, never weights; a package that fetches a model at first use is caught in its sub-item and either carried (when it is code or data the package itself needs, not a user's model) or named as a limit.
- **Verified before install.** Every wheel by hash (`--require-hashes`), the wheelhouse by a hash compiled into the binary.
- **Air-gapped and minimal installs** ([SPEC.md](../../../assistant/cli/SPEC.md):69): `--minimal` skips it; offline is non-fatal under the packs answer and fully working under the executable answer.
- **One install layout** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Invariants): any unpacked wheelhouse lives at a named path in `layout.h`.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)): `train setup --with`, the set names and their records are unchanged.

## Technical approach

Paths under `lib/src/cli/` unless rooted.

| File | Change |
|---|---|
| `source/business/training/python_env.cpp` (`:881-950`) | `install` runs pip with `--no-index --find-links <wheelhouse> --require-hashes -r <lock>`; the off-pin reinstall reads the lock; `:892-900`'s git check goes (66g2). The floors (`:95-189`) stay as the lock's minimum, asserted by a test. |
| `source/data/contracts/layout.h`, `layout.cpp` | The wheelhouse's path under the home (unpacked or fetched). |
| `source/data/contracts/assets_*` (new, under the executable answer) or a pack manifest (under the packs answer) | The lock per set, the wheelhouse's version and SHA-256. |
| `source/presentation/cli/bootstrap_cmd.cpp`, `train.cpp` | Under the packs answer: fetch the target's pack from Apogee's own release, verify, unpack, then the set steps as today; under the executable answer: unpack from the binary. |
| `source/presentation/cli/check.cpp` | Set rows name the carried lock's version and any drift from it. |
| `lib/scripts/` (new script) and `.github/workflows/ci.yml` | Per target (and per accelerator on Linux): resolve each set to a hashed lock on the bundled 3.12, `pip download`/`pip wheel`, build `mlx-video` from its commit, publish the wheelhouse (in parts under 2 GiB where needed). |
| `lib/scripts/package.sh`, `.github/actions/package/action.yml` | The archives (or the packs) carry the locks and the packages' licences. |

**Reference.**
- In-house precedents: `mlx-video`'s pinned commit and its review date (`python_env.cpp:159-176`); the release pipeline publishing per-target archives (`ci.yml`'s `tag and release`).
- Prior art: pip's offline install (`--no-index --find-links`) and hash-checking mode.

**Docs when it ships:**
- [training.md](../../../reference/cli/training.md): the sets come from Apogee, offline; the lock per release.
- [SPEC.md](../../../assistant/cli/SPEC.md):69, the bootstrap paragraph: the sets' source.
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Release and Install: the wheelhouse (or packs) in the release.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) records the change.

## Testing

Hermetic: a temporary `APOGEE_HOME`, a tiny fake wheelhouse (one pure-Python wheel built in the test) through the same install seam, no network, real weights never, no model downloads.

- **`tests/business/training/python_env_test.cpp`** — the pip command line is offline and hash-checked; a tampered wheel refused; the floors meet the lock; `mlx-video` installs with no git (66g2).
- **`tests/presentation/cli/bootstrap_cmd_test.cpp`**, **`train_test.cpp`**, **`check_test.cpp`** — the steps, the verification words, the drift note.
- **CI's wheelhouse job** — each target's lock resolves on the bundled interpreter and installs offline into a scratch environment, with an import smoke of each set's top-level packages (no weights).
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

| Question | Status | Answer |
|---|---|---|
| Where do the wheel bundles live: inside one multi-gigabyte executable per target (about 1.5–2.5 GB on macOS, 4–6 GB on Linux with NVIDIA, **estimates**), or a core binary plus Apogee-published runtime packs that `apogee bootstrap` fetches from Apogee's own release (not a third party)? | `[user]` | Recommendation: **the packs**. A multi-gigabyte executable cannot be one GitHub release asset (each under 2 GiB, Evidence 7), would make every update re-download every set, and carries NVIDIA libraries to Macs. Packs keep the binary small, install only the host's sets, and are verified by a hash compiled into the binary. The cost: a first install needs Apogee's release reachable once (or a pack copied in by hand for air-gapped machines). |
| Linux torch: one pack, or CPU and CUDA packs? | `[default]` | Two per Linux architecture: CPU `torch` for hosts without an NVIDIA GPU, CUDA `torch` with `peft` for hosts with one, chosen by the existing host detection (`detect_host`). |
| May the CUDA libraries be redistributed in Apogee's pack? | `[default]` | 66g4 reads NVIDIA's terms for the runtime libraries `torch` pulls before building; those its redistribution list covers are carried with their licence in the notices. If any is not covered, 66g4 stops and returns to the user. |
| Does a set's lock move between releases? | `[default]` | Only deliberately: each release re-resolves, and the lock's diff is reviewed like a dependency bump; the floors' review dates stay as today. |
| Do the pinned CPython build and the wheels live in the repository, as the CLI's C++ sources do under [66i](dependency-sources-in-the-repo.md)? | `[default]` | No. They are gigabytes of prebuilt files per target, too large for the repository. The release pipeline takes them at packaging time by pinned version and recorded hash, refusing any mismatch, and a user's machine never downloads them. They are named in [66h](the-no-external-dependencies-rule.md)'s rule as the one packaging-time input, and the user may veto this. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Scope: every feature ships inside Apogee, not only the everyday ones. | the user |
| 2026-12-05 | Placement: a new later release, v0.2.6, CLI track 66. | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 ([66a](relicense-to-gplv3.md)); recorded in [SPEC.md](../../../assistant/cli/SPEC.md) (Revised 2026-12-05). | the user |
| 2026-12-05 | Blocked by 66f: the locks resolve and install on the interpreter Apogee carries. | the spike |
| 2026-12-05 | Split first, one sub-item per set family. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |
| 2026-12-09 | **Kept** (the no-external-dependencies spike). The relicensing above is cancelled: Apogee stays MIT. Python and its packages still come inside Apogee now (the user's call the same day); they are permissive third-party code, the stopgap, and replacing each Python feature with Apogee's own native code is later spikes. The notices are [66h](the-no-external-dependencies-rule.md)'s. | the user |

## Out of scope

- Model weights of any kind (No bundled models).
- Windows (no child processes; see [66f](bundled-python-runtime.md)).
- The person's own `training.python` environments made outside Apogee.

## Links

- **Blocked by:** [66f](bundled-python-runtime.md) · **Blocks:** —
- **Follows from:** [66f](bundled-python-runtime.md).
- **Relates to:**
  - [66e](git-in-process.md): git in-process; this item retires the last git need (pip's, for `mlx-video`).
  - [66h](the-no-external-dependencies-rule.md): the notices list every carried package.
  - [66b](linux-ships-alone.md), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66i](dependency-sources-in-the-repo.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md): the track's other items. Cancelled: [66a](relicense-to-gplv3.md).
