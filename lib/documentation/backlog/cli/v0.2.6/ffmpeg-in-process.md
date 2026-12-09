# CLI-66c · ffmpeg linked in

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked |
| **Fix version** | v0.2.6 |
| **Component** | `platform/ffmpeg` and its callers: attachments (`agentloop/media`), `video generate`, `video compose`, voice, burned-in captions; `check`'s ffmpeg rows and `bootstrap`'s Homebrew step |
| **Labels** | `split-first` `one-executable` `media` `gpl` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66a](relicense-to-gplv3.md) |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Every media feature in Apogee runs `ffmpeg` and `ffprobe` found on `PATH`: decoding attached audio and video, assembling generated video, composing, voice, and burning captions. On macOS, `bootstrap` brings them by `brew install ffmpeg-full`, whose dependency closure is about 1.0 GB. This item links a static GPL ffmpeg (libavformat, libavcodec, libavfilter, libswscale, libswresample, x264 and libass) into the binary, so every media feature works on a fresh install with nothing on `PATH`. It retires the child path, `find_on_path("ffmpeg")` and bootstrap's Homebrew step. Linking GPL code needs [66a](relicense-to-gplv3.md) first. **Split first**: three sub-documents below.

## Description

### User story

**As** someone who attaches a clip to a chat, generates a video or composes one with captions, **I want** Apogee to decode and encode media by itself, **so that** these features work the moment Apogee is installed, on every platform, with no Homebrew step and no system ffmpeg whose build decides what works.

### Background

Since 26e Apogee has decoded attachments through its own ffmpeg seam, `infrastructure/platform/ffmpeg`. It never uses mtmd's video helper, which would spawn ffmpeg from code Apogee does not control. Since 49b and 50a the same seam assembles generated video and voice. Since 52e it burns captions with the `subtitles` filter, which needs an ffmpeg built with libass. Homebrew's plain `ffmpeg` lacks it, so on 2026-10-21 `bootstrap` began installing `ffmpeg-full` and relinking it over `ffmpeg`. [SPEC.md](../../../assistant/cli/SPEC.md) → Non-goals (`:69`) records this as "the one step that changes a package outside Apogee's own environment".

The user's calls of 2026-12-05: every feature ships inside Apogee, and Apogee becomes GPLv3 so ffmpeg can be linked in (SPEC.md → Background, revised 2026-12-05: "media decoding, video encoding and captions link ffmpeg in-process").

The seam is already narrow. Callers ask `platform/ffmpeg.h` for facts and files: `probe_media`, `extract_frames`, `decode_audio_wav`, `encode_video`, `extract_last_frame`, `concat_clips`, `mix_audio`, `burn_captions`, `ffmpeg_has_filter`, `ffmpeg_listing`. They never see argv. Behind the header, an argv to a child becomes calls into libav*. Above it, very little changes.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): `apogee 0.2.4 (4a36f5de, 2026-12-05)` in a scratch `APOGEE_HOME`; Homebrew's formulas on the development Mac; sources read at `4a36f5de`.

1. **W3 — ffmpeg and ffprobe are outside programs.**
   - `ffmpeg_path()` and `ffprobe_path()` are `find_on_path("ffmpeg")` and `find_on_path("ffprobe")` (`source/infrastructure/platform/ffmpeg.cpp:89-95`).
   - Every operation is a `run("ffprobe"|"ffmpeg", argv, limits)` over `run_captured`: `:101` probe, `:192`/`:195` frames (`-fps_mode`, falling back to `-vsync`), `:238`/`:247` encode (libx264, falling back to mpeg4), `:265`/`:270` last frame, `:291` raw PCM, `:534`/`:538` re-encode, `:736` concat copy, `:892` audio mix, `:993` and `:1025` the filter and encoder listings.
2. **Who calls it.**
   - `business/agentloop/media.cpp` decides whether audio and video can be attached (`:139`) and calls `probe_media` (`:295`, `:348`, `:849`), `extract_frames` (`:170`, `:366`, `:809`) and `decode_audio_wav` (`:215`, `:796`, `:829`).
   - `business/video/generation.cpp:141` calls `encode_video`.
   - `business/video/compose.h:160-173` holds the seams `probe`, `join`, `mix` and `burn`.
   - `business/video/runtime.cpp:248` reads `ffmpeg_path()`.
   - `business/video/voice.cpp:222`, `:258` and `:271` handle WAV.
   - `presentation/cli/video_cmd.cpp:152-155` calls `extract_last_frame`, and `:352` decides `can_burn` from `ffmpeg_has_filter("subtitles")`.
   - The Python drivers (`assets/video/video_generate*.py`, `assets/mlx/mlx_generate.py:27`, `:747`) say frames are assembled and media decoded "by Apogee's one ffmpeg". They never run it themselves.
3. **W4 — bootstrap changes a package outside Apogee.**
   - `macos_captions_remedy()` (`presentation/cli/check.cpp:3625-3629`) is `brew install ffmpeg-full`, `brew unlink ffmpeg`, `brew link --force ffmpeg-full`.
   - `bootstrap` probes the host's ffmpeg for `subtitles` (`presentation/cli/bootstrap_cmd.cpp:72-79`) and runs the remedy as its last step, "ffmpeg with captions" (`:148-170`).
   - [machine-mode.md](../../../reference/cli/machine-mode.md) documents that step (`:1693-1698`).
4. **The checks.**
   - `check`'s Attachments row `ffmpeg` (`check.cpp:2142-2146`: `found -- attached audio and video are decoded`, or `not installed -- … (install ffmpeg, with its ffprobe)`), and the per-format readers after it (`:2105-2136`).
   - The Video rows `ffmpeg captions` and `ffmpeg h264` (`check_ffmpeg_abilities`, `:2679-2722`), with the remedy `ffmpeg_remedy` (`:2659-2668`).
   - On the probe Mac they read `ok ffmpeg captions libass -- a composition burns its captions into the frames` and `ok ffmpeg h264 libx264 -- clips and compositions encode as H.264` (the spike's `check.txt:56`, `:107-108`).
5. **The Mac app reads those rows by name.** `lib/src/darwin/source/business/media/CaptionsAbility.swift` finds the `Video` row named `ffmpeg captions` in `check --output-format json` and treats `status == "ok"` as "captions burn in". `ComposeViewModel.swift:79-239` and `SettingsViewModel.swift:161-168` draw from it. **The rows must stay, by name, `ok`.**
6. **What Homebrew's build is** (measured, Homebrew on the development Mac).
   - `ffmpeg-full` is built `--enable-gpl --enable-version3 --enable-libx264 --enable-libass`, so it is GPLv3.
   - The binary is 57 MB, and its dependency closure is 102 formulas, about 1.0 GB.
   - Most of that closure is codecs, devices and network protocols Apogee never uses.
7. **What Apogee uses of ffmpeg**, read from `ffmpeg.cpp` and `ffmpeg.h`.
   - Filters: `select`, `showinfo`, `fps`, `scale`, `format`, `trim`, `concat`, `xfade`, `acrossfade`, `amix`, `anullsrc`, `apad`, `aformat`, `volume`, `subtitles`.
   - Encoders: `libx264`, `mpeg4` (fallback), `aac` (`kFinalRender`, `ffmpeg.h:174-185`), raw `s16le`/WAV.
   - Stream copy for concat.
   - Decoders: whatever a person attaches. The readers named in the code are `h264`, `hevc`, `mpeg4`, `av1`, `aac`, `mp3`, `alac` (`ffmpeg.cpp:477`).
   - Inputs and outputs are files and pipes only; no URL is ever handed to ffmpeg.
8. **The listen gate.** `cli.no_listen_symbols` scans every library this build produces for `listen`/`accept` (`tests/CMakeLists.txt:694-698`). libavformat's network protocols (`tcp` with `listen=1`, `rtmp`, the HTTP server) reference them. A linked ffmpeg must be configured without network protocols, which Apogee never uses (Evidence 7).
9. **The invariants it touches.**
   - [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → ⚠ A child's stderr is captured, never inherited. Since 26e ffmpeg's stderr has been a bounded tail. `cli.ffmpeg_stays_off_the_terminal` (`tests/scripts/py/pty_ffmpeg_check.py`) runs a fake `ffmpeg` that narrates on stderr under a pseudo-terminal. Since 56d the bounded run is `platform::run_captured`: a deadline, stdin closed, stderr an 8 KiB tail.
   - The tests drive fakes on `PATH`: `tests/support/fake_ffmpeg.h:12-37`, used by about twenty suites (`media_test`, `compose_test`, `voice_test`, `video_generate_test`, `check_test`, `bootstrap_cmd_test`, `chat_attachments_test`, …).
10. **Sizes.** Homebrew's ffmpeg-full is 57 MB for the binary and about 1.0 GB for its closure (measured). **Estimate:** a static ffmpeg trimmed to Evidence 7, with x264, libass, freetype, fribidi and harfbuzz, adds roughly 15–30 MB per target to today's 60.9 MB macOS binary. Sub-document (1) measures it.

### Split first

Groom into three sub-documents before anyone builds. Each is a ticket in this folder, gated in this order:

1. **A static GPL ffmpeg, built pinned per target in CI.** FFmpeg, x264, libass, freetype, fribidi and harfbuzz, each a release archive with its SHA-256. FFmpeg and x264 use autotools/`configure`, built through `ExternalProject` from CMake on all five targets, MSYS2's shell on Windows. It is configured to Evidence 7: `--enable-gpl --enable-version3 --disable-network --disable-autodetect --disable-programs --disable-doc --disable-everything`, then the listed demuxers, muxers, decoders, encoders, parsers, filters and the `file` and `pipe` protocols. Linked into a boundary library under `infrastructure/platform/` that nothing else includes (the `cmake/ApogeeLinkPolicy.cmake` pattern FTXUI uses). `cli.no_listen_symbols` is green with it scanned. 66a's notices list each component. The binary's size is measured on every target. Nothing calls it yet.
2. **Attachments decoded in-process.** `probe_media`, `extract_frames` and `decode_audio_wav` behind the same header, on libavformat, libavcodec, libswscale and libswresample. `agentloop/media` and the mlx backend's WAV path are unchanged above the header. The `ffmpeg` attachments row reads `built in`. Deadlines and cancellation move from killing a child to an `AVIOInterruptCB` plus a per-frame check. `av_log` goes to the seam's bounded tail, never the terminal. `cli.ffmpeg_stays_off_the_terminal` is rewritten over a damaged input that makes the decoder log.
3. **Video encode, compose, voice and captions in-process; the child retired.** `encode_video`, `extract_last_frame`, `concat_clips`, `mix_audio`, `burn_captions` and the listings on libavfilter graphs and the x264 and aac encoders, with libass's font provider (see Open questions). Then the removals:
   - `ffmpeg_path`, `ffprobe_path`, `find_on_path("ffmpeg")`, and the `run("ffmpeg"…)` paths;
   - `macos_captions_remedy` and `ffmpeg_remedy`;
   - bootstrap's step body;
   - `fake_ffmpeg.h`, its suites moved to in-process fixtures.

   `check`'s `ffmpeg captions` and `ffmpeg h264` rows stay, by name, `ok … built in`. [SPEC.md](../../../assistant/cli/SPEC.md) `:69`'s exception is retired with a dated revision.

## Acceptance criteria

- [ ] **Given** a fresh install on any of the five targets with no `ffmpeg` or `ffprobe` on `PATH`, **when** an audio clip and a video clip are attached to a chat, **then** they are probed, framed and decoded as today, and the turn sees the same frames and WAV that today's ffmpeg gives for the same file, within the tolerances the sub-document fixes.
- [ ] **Given** the same install, **when** `video compose` runs with captions, **then** the output is H.264 and AAC in MP4 with the captions burned into the frames, and `video generate`'s assembly and voice's mix succeed.
- [ ] **Given** a `PATH` that holds a different `ffmpeg`, **when** any media feature runs, **then** that program is never started (a stub that records its launch stays unlaunched).
- [ ] **Given** `apogee check --output-format json`, **when** it is read, **then** the `Attachments` row `ffmpeg` and the `Video` rows `ffmpeg captions` and `ffmpeg h264` are present by name with `status: "ok"` and a detail saying built in, and the Mac app's `CaptionsAbility` reads `burns == true`.
- [ ] **Given** `apogee bootstrap` on a Mac with Homebrew, **when** it runs, **then** it runs no `brew` command. Its `ffmpeg with captions` step is reported `skipped` with the reason `built in -- nothing to install` and `command: null`.
- [ ] **Given** an attachment that is truncated or corrupt, **when** it is decoded under a pseudo-terminal, **then** nothing ffmpeg logs reaches the terminal. A failure carries the log's last line, and a deadline or Ctrl-C stops the decode within the bound.
- [ ] **Given** the build, **when** `cli.no_listen_symbols` runs, **then** it passes with every ffmpeg library scanned and no allow-list entry.
- [ ] `apogee licenses` lists FFmpeg, x264, libass, FreeType, FriBidi and HarfBuzz (and any font carried). The full suite is green on all five targets.

## Constraints

- **GPL code waits for the licence** ([66a](relicense-to-gplv3.md)). Nothing GPL is linked before Apogee is GPLv3 and its notices and source offer are in the release.
- **One seam** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment: platform `#ifdef`s and outside programs live under `infrastructure/platform/`). libav* is included by the boundary files only, and its types never cross `ffmpeg.h`. C handles are wrapped in `std::unique_ptr` with custom deleters (CLAUDE.md → Code Style).
- **A child's stderr is captured, never inherited** (CLAUDE.md → that invariant): in-process, it means **ffmpeg's log never reaches the terminal**. `av_log_set_callback` feeds the same bounded tail, `--verbose` routes it to stderr as today, and the PTY check keeps holding it.
- **Interactive turns never open a listening socket** (`cli.no_listen_symbols`). FFmpeg is built with `--disable-network`.
- **Deadlines and cancellation hold** (56d's `run_captured` bounds). Every decode and encode loop checks the cancellation and the deadline. Blocking I/O is interruptible through `AVIOInterruptCB`.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The `check` rows keep their names and sections (the Mac app reads them); bootstrap keeps its step name in the document; the media facts (`MediaInfo`, frames, WAV) keep their shapes; machine-mode documents change only in a row's detail and a step's reason.
- **Reproducible pins** ([DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). Every component is a release archive with its SHA-256, never a branch and never edited in-tree.
- **Every CI compiler builds without a warning of ours.** Third-party code compiles quietly.

## Technical approach

Paths under `lib/src/cli/`. Each sub-document refines its rows.

| File | Change |
|---|---|
| `cmake/ApogeeFfmpeg.cmake` (new), `cmake/ApogeeDependencies.cmake` | The pins and the `ExternalProject` builds (sub-document 1). freetype is shared with [66d](pdfs-in-process.md)'s poppler, whichever lands first owning the pin. zlib is the one the binary already links (system on macOS, static on Windows, and on Linux [66b](linux-ships-alone.md)'s). |
| `cmake/ApogeeLinkPolicy.cmake` | Only the `platform/ffmpeg` boundary library may link the ffmpeg targets. |
| `source/infrastructure/platform/ffmpeg.h` (`:52-328`) | Unchanged signatures except `ffmpeg_path`/`ffprobe_path` (removed) and the listings (answered from the linked build's registry). |
| `source/infrastructure/platform/ffmpeg.cpp` (`:89-1033`) | The argv builders become libav* calls; the pure helpers (`concat_problem`, `concat_filter`, `mix_filter`, `filter_path`, `showinfo_times`) keep their tests where a filter graph still reads them. |
| `source/infrastructure/platform/ffmpeg_log.h/.cpp` (new) | The `av_log` callback into the seam's bounded tail. |
| `source/business/agentloop/media.cpp` (`:139`) | Audio and video are always attachable; the "not installed" branch goes. |
| `source/business/video/runtime.cpp` (`:248`), `presentation/cli/video_cmd.cpp` (`:352`) | No `PATH` lookup; `can_burn` is true. |
| `source/presentation/cli/check.cpp` (`:2105-2146`, `:2657-2722`, `:3625-3629`) | The rows say built in; `ffmpeg_remedy` and `macos_captions_remedy` go. |
| `source/presentation/cli/bootstrap_cmd.cpp` (`:72-79`, `:148-170`) | No host probe; the step is `skipped`, `built in -- nothing to install`. |
| `tests/support/fake_ffmpeg.h` and its suites | Replaced by fixtures the tests write with the linked encoder (a few frames of a solid colour, a sine), so no file is checked in that a decoder must trust. |
| `tests/scripts/py/pty_ffmpeg_check.py` | Rewritten over a damaged clip that makes the decoder log. |

**Reference.**
- In-house: 26e's seam and its "never mtmd's helper" rule; 56d's `run_captured` bounds; FTXUI's link policy for a library only one target may link; 57i's `apogee __quantize`, the binary running its own code as a child, as the recorded fallback below.
- External: FFmpeg's `doc/examples` (`demux_decode`, `transcode`, `filtering_video`) for the API shapes; FFmpeg's licence notes for `--enable-gpl --enable-version3`.

**Docs when it ships:**
- [SPEC.md](../../../assistant/cli/SPEC.md) `:69`: the bootstrap exception retired, dated.
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md): the stderr invariant's ffmpeg paragraph, and Key dependencies.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies.
- [machine-mode.md](../../../reference/cli/machine-mode.md) `:916` ("Audio and video need `ffmpeg` on the child's `PATH`") and `:1693-1698` (the bootstrap step).
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network and no real weights. Media fixtures are written in the test by the linked encoder, and nothing on `PATH` is consulted.

- **`tests/infrastructure/platform/ffmpeg_test.cpp`, `ffmpeg_assembly_test.cpp`**: each operation over generated fixtures (probe facts, frame times, WAV length and rate, encode codec, concat with and without crossfade, mix, burned captions changing the frame's pixels where the caption sits); a corrupt input fails with the log's last line; a deadline and a cancellation stop a long decode within the bound.
- **`tests/business/agentloop/media_test.cpp`, `tests/business/video/*_test.cpp`, `tests/presentation/cli/{chat_attachments,video_compose,video_generate,voice_say,models_voice}_test.cpp`**: as today, on the in-process seam instead of fakes; a recording stub `ffmpeg` on `PATH` is never launched.
- **`tests/presentation/cli/check_test.cpp`, `bootstrap_cmd_test.cpp`**: the rows by name and status; the step skipped with its reason and no `brew` argv.
- **`cli.ffmpeg_stays_off_the_terminal`** (rewritten), **`cli.no_listen_symbols`**, **`cli.machine_schema_conformance`**.
- **The Mac app's `CaptionsAbility` tests** keep passing over a recorded `check` document from the new binary (the fixture refreshed with `lib/src/darwin/scripts/capture-fixture.sh`).
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`; the size measured per target in sub-document 1.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| In-process, or the binary's own code run as a child (`apogee __media`, as 57i runs `__quantize`) so a hostile file's crash cannot take a chat down with it? | `[default]` | In-process, the user's words (SPEC.md, "link ffmpeg in-process"). The decoders are trimmed to Evidence 7, the protocols to `file` and `pipe`, and every loop is bounded. If sub-document 2's corrupt-input tests find a crash those limits cannot hold, the same linked code moves behind `apogee __media`. That move stays inside the one executable and needs no new call. |
| Which font does libass burn captions with when the host offers none (Linux without fontconfig, a minimal Windows)? | `[default]` | One OFL-licensed sans font compiled in as an asset, handed to libass as its default. macOS uses libass's CoreText provider and Windows DirectWrite, falling back to the compiled-in font. Linux uses the compiled-in font with no fontconfig linked. The font's licence joins 66a's notices. |
| AV1 attachments: add dav1d? | `[default]` | Yes, if sub-document 1 finds the native decoder cannot decode software AV1 on the pinned FFmpeg. dav1d is BSD-2. The `av1` reader is named today (`ffmpeg.cpp:477`), so it must keep working. |
| Hardware encoders (VideoToolbox, NVENC)? | `[default]` | No. x264 everywhere, as the encode profile names today. |
| Does bootstrap's step leave the document? | `[default]` | No, it stays as `skipped` with `built in -- nothing to install`, so readers keyed on its name keep working (ADR 0006). A later release may drop it with a dated revision. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Every feature ships inside Apogee; media decoding, video encoding and captions link ffmpeg in-process (SPEC.md → Background, revised 2026-12-05). | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 so ffmpeg can be linked; this item waits on 66a. | the user |
| 2026-12-05 | Placement: v0.2.6, CLI track 66, item 66c, gated on 66a, split first into the build, the decode and the encode with the child's retirement. | the user |
| 2026-12-05 | The `check` rows keep their names and turn `ok … built in` rather than leaving, because the Mac app reads `ffmpeg captions` by name. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |

## Out of scope

- Python libraries in the training environment that may call an `ffmpeg` of their own; [66g](bundled-python-packages.md) owns the environment's contents.
- mtmd's own video helper (still never used).
- New media features, formats or encode profiles.
- PDFs ([66d](pdfs-in-process.md)) and git ([66e](git-in-process.md)).

## Links

- **Blocked by:** [66a](relicense-to-gplv3.md) · **Blocks:** —
- **Sibling:** [66b](linux-ships-alone.md) (the zlib this build uses on Linux), [66d](pdfs-in-process.md) (shares the freetype pin), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md).
- **Retires:** [SPEC.md](../../../assistant/cli/SPEC.md) → Non-goals, the 2026-10-21 amendment's ffmpeg-full step.
