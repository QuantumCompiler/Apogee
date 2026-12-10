# CLI-66c · Media in-process, no ffmpeg

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked on 66h |
| **Fix version** | v0.2.6 |
| **Component** | `platform/ffmpeg` (replaced by a media seam with three back ends) and its callers: attachments (`agentloop/media`), `video generate`, `video compose`, voice, burned-in captions; `check`'s ffmpeg rows and `bootstrap`'s Homebrew step |
| **Labels** | `split-first` `one-executable` `media` `no-external-dependencies` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66h](the-no-external-dependencies-rule.md) |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05; rewritten by the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Every media feature in Apogee starts an `ffmpeg` or `ffprobe` found on `PATH`: reading attached audio and video, assembling generated video, composing, mixing voice and music, and burning captions. This item does all of that inside the executable with **no ffmpeg code at all**: on macOS through Apple's own frameworks, on Windows through Media Foundation, and on Linux through Apogee's own code plus, as a stated stopgap under [66h](the-no-external-dependencies-rule.md)'s licence allowlist, a few permissively licensed codecs pinned in the repo. The Homebrew step in `bootstrap` and the checks that ask a host ffmpeg what it can do are retired. **Split first**: seven sub-documents below.

## Description

### User story

**As** someone who attaches a clip to a chat, generates a video or composes one with captions, **I want** Apogee to read and write media by itself, **so that** these features work the moment Apogee is installed, with no Homebrew step, no system ffmpeg whose build decides what works, and nothing in the executable that is not Apogee's own or the operating system's.

### Background

Since 26e Apogee has decoded attachments through one seam, `infrastructure/platform/ffmpeg`, which runs `ffmpeg` and `ffprobe` as bounded children. Since 49b and 50a the same seam assembles generated video and voice. Since 52e it burns captions with ffmpeg's `subtitles` filter, which needs an ffmpeg built with libass; Homebrew's plain `ffmpeg` lacks it, so since 2026-10-21 `bootstrap` installs `ffmpeg-full` on a Mac.

On 2026-12-05 the plan was to link a static GPL ffmpeg (with x264 and libass) into the binary, after relicensing Apogee to GPLv3. **On 2026-12-09 the user reversed that**: Apogee stays MIT, nothing external is depended on, and everything in the executable is to be Apogee's own. ffmpeg, x264 and libass are GPL or LGPL, so none of their code may be linked, read or copied. The replacement is written from public standards and checked against the real ffmpeg's *output*, used as a test oracle on a developer machine only.

The shape, per the user's decision 7 of 2026-12-09:

- **macOS** uses AVFoundation, VideoToolbox, AudioToolbox and ImageIO. Apple's encoders write H.264 and AAC, so Apogee ships no encoder of its own there.
- **Windows** uses Media Foundation and the Windows Imaging Component (WIC), the same way.
- **Linux** has no such system layer, so Apogee's own code reads the containers and the simple formats, and a short list of permissively licensed codecs is pinned in the repo where writing one from the standard is out of reach for now. Linux **drops** inputs with no permissive decoder (WMA, WMV, HEVC/HEIC) and **writes WebM** (VP9 or AV1 picture, Opus sound) instead of H.264 MP4 with AAC.

The format list therefore differs per platform, and is stated rather than hidden: `check` says what this platform reads and writes, and a refused file is refused by name with the reason.

**Patents, in plain words.** On macOS and Windows the operating system's own encoders are used, so Apogee ships no H.264 or AAC encoder. On Linux none is shipped at all: the output is a patent-free format. (From general knowledge, not measured; verifying it is part of sub-document 1.)

The seam is already narrow, which is what makes this feasible. Callers ask `platform/ffmpeg.h` for facts and files and never see an argument list. The work is behind that header: ten argument-list shapes become calls into three back ends, and the editing arithmetic that ffmpeg's filters did (scaling, crossfades, mixing, ducking, caption drawing) becomes Apogee's own code over raw frames and raw samples, **shared by all three platforms**, so only decoding and encoding differ per platform.

### Evidence

Measured, not guessed, unless marked. Read-only, 2026-12-09, sources at `a480e0f7` (branch `v0.2.5`); paths under `lib/src/cli/`. The 2026-12-05 document's line numbers into `check.cpp` had drifted and are corrected here. Nothing was built or run.

1. **W1 — every media operation is an outside program.** `ffmpeg_path()` and `ffprobe_path()` are `find_on_path("ffmpeg")` and `find_on_path("ffprobe")` (`source/infrastructure/platform/ffmpeg.cpp:89-95`). Every operation goes through one function, `run(program, arguments, limits)` (`:28-35`), over `run_captured`. (The 2026-12-09 spike pointed at `:32-34`; the function spans `:28-35`.)

2. **The inventory: ten invocation shapes, two of them with a retry.** All in `source/infrastructure/platform/ffmpeg.cpp`.

   | # | Shape (where) | Exact arguments | Used by | What it needs, in plain terms |
   |---|---|---|---|---|
   | 1 | **Probe** (`:101-106`) | `ffprobe -v error -show_entries format=duration:stream=codec_type,codec_name,width,height,r_frame_rate,sample_rate,channels -of default <file>` | Attachments: `agentloop/media.cpp:295`, `:348`, `:849`. Compose: `business/video/compose.h:161`. Inside the seam before every join, mix and burn (`probe_all`, `:508-523`) | Open any accepted container and report: length in seconds, whether it has picture and sound, the first picture stream's codec name, size and frame rate, the first sound stream's codec name, rate and channel count. No decoding |
   | 2 | **Frames** (`:173-183`, run `:192`; retried with `-vsync` for an ffmpeg older than 5.1, `:195`) | `ffmpeg -nostdin -hide_banner -nostats -loglevel info [-ss S] [-t L] -i <file> -an -vf <filter> -fps_mode vfr [-frames:v N] -q:v 3 <dir>/f%05d.jpg`. The filter (`:56-74`) is either `fps=<n>` or `select='isnan(prev_selected_t)+gte(t-prev_selected_t,<every>)+gt(scene,<scene>)'`, then `scale='min(<side>,iw)':'min(<side>,ih)':force_original_aspect_ratio=decrease,showinfo`. Each frame's time is read back from `showinfo`'s `pts_time:` lines on stderr (`:389-410`) | Three callers. **Video timeline for a vision helper**: one frame every `max(5 s, length/240)`, plus any scene change above 0.3, at most 960 extracted then thinned to 240 (`agentloop/media.cpp:366`; constants `media.h:41-45`, `media.cpp:39`). **A clip handed to a local vision model as its frames**: one frame a second, 640 px longest side, first 60 s (`media.cpp:809`; `media.h:37`, `:47-48`). **A still the vendors do not take** (HEIC, HEIF, TIFF) turned into one JPEG at up to 2048 px (`media.cpp:147-173`) | Decode picture from any accepted video container and codec, or from a HEIC or TIFF still; seek to a start; pick frames by time and by a scene-change score; scale down keeping the aspect; write JPEG; report each frame's time |
   | 3 | **Frames to a clip** (`:220-237`, run `:238`; fallback `:247`) | `ffmpeg -nostdin -hide_banner -loglevel error -y -framerate <fps> -start_number 1 -i <dir>/f%05d.png -vf scale=trunc(iw/2)*2:trunc(ih/2)*2 -c:v libx264 -pix_fmt yuv420p -movflags +faststart <out.mp4>`; when the host ffmpeg has no libx264, the same with `-c:v mpeg4 -q:v 2` | `video generate`: `business/video/generation.cpp:141` (the Python drivers write the PNGs and never run ffmpeg themselves: `assets/video/video_generate.py:9`, `video_generate_mlx.py:12`) | Decode a numbered PNG sequence; trim to even sides; encode video (today H.264, 4:2:0) into an MP4 whose index sits at the front |
   | 4 | **Last frame** (`:257-264`, run `:265`; retried without the seek for a clip under a second, `:270`) | `ffmpeg -nostdin -hide_banner -loglevel error -y [-sseof -1] -i <clip> -an -update 1 <out.png>` | `video generate`'s chaining of one clip into the next: `presentation/cli/video_cmd.cpp:150-156` | Decode the final picture of a clip Apogee itself wrote; write PNG |
   | 5 | **Sound to raw samples** (`:285-291`) | `ffmpeg -nostdin -hide_banner -loglevel error [-ss S] [-t L] -i <file> -vn -ac 1 -ar <rate> -f s16le -` (the WAV header is then written by Apogee, `:299`) | Attachments: transcription in 30-second windows at the model's own rate, 16 kHz by default (`agentloop/media.cpp:215`; `media.h:39`, `media.cpp:36`); a recording handed to a model that hears, first 60 s (`:796`); a clip's sound beside its frames (`:829`) | Decode sound from any accepted audio or video container and codec; seek and cut; mix down to one channel; resample; 16-bit samples |
   | 6 | **Join by copying** (`:705-711`, run `:736`) | `ffmpeg -nostdin -hide_banner -loglevel error -y -f concat -safe 0 -i <list.txt> -c copy -movflags +faststart <out>` | `video compose` when every clip has the same codec, size, rate and sound format and no crossfade is asked (`concat_can_copy`, `:576-595`) | Read compressed packets from several MP4s and write them into one, no decoding |
   | 7 | **Join by re-encoding, with crossfades** (`:679-703`, filter `:609-677`, run through `run_encode` `:529-546` from `:746`) | `ffmpeg … -i <clip>… -filter_complex <graph> -map [vout] [-map [aout]] -c:v libx264 -preset medium -crf 20 -pix_fmt yuv420p -c:a aac -b:a 192k -ar 48000 -movflags +faststart <out>` (fallback `-c:v mpeg4 -q:v 2`). The graph per clip: `scale=W:H:force_original_aspect_ratio=decrease,pad=W:H:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=<fps>,format=yuv420p`; sound `aformat=sample_rates=48000:channel_layouts=stereo,apad,atrim=duration=<len>`, or `anullsrc` silence for a clip with none; then `xfade=transition=fade:duration=<d>:offset=<t>` and `acrossfade=d=<d>` between neighbours, or `concat=n=<N>:v=1:a=<0\|1>` for a plain cut | `video compose`: `business/video/compose.h:165`. The crossfade default is 0.5 s (`ffmpeg.h:187`) | Decode several clips; fit each to the first clip's size with bars; bring them to one frame rate; fade picture and sound across each join; encode picture and stereo 48 kHz sound into MP4 |
   | 8 | **Mix voice and music, with ducking** (`:848-866`, filter `:784-846`, run `:892`) | `ffmpeg … -i <video> -i <piece>… [-stream_loop -1 -i <bed>] -filter_complex <graph> -map 0:v:0 -map [aout] -c:v copy -c:a aac -b:a 192k -ar 48000 -movflags +faststart <out>`. The graph: each narration piece `aformat…,adelay=<ms>\|<ms>`; pieces summed `amix=inputs=N:duration=longest:normalize=0`; the bed `aformat…,volume=0.300,atrim=duration=<len>`; ducking `sidechaincompress=threshold=0.03:ratio=8:attack=20:release=400` keyed by the voice (`ffmpeg.h:257-261`); all summed and padded or cut to the video's length | `video compose`: `compose.h:169`; narration WAVs come from voice (`business/video/voice.cpp`) | Decode WAV narration and a music file in any accepted audio format; delay, loop, scale, sum and compress raw samples; encode stereo sound; copy the picture's packets untouched into a new MP4 |
   | 9 | **Burn captions** (`:917-928`, run through `run_encode` from `:947`) | `ffmpeg … -i <video> -vf subtitles=filename=<escaped srt> -c:v libx264 -preset medium -crf 20 -pix_fmt yuv420p -c:a copy -movflags +faststart <out>` (fallback `mpeg4`) | `video compose`: `compose.h:173`, called at `business/video/compose.cpp:512`. The SRT is written by Apogee's own writer (`data/contracts/captions.h:28`, `compose.cpp:466-468`) | Decode the picture; draw timed text onto each frame (today libass does this, with the host's fonts); re-encode the picture; copy the sound's packets |
   | 10 | **Ask ffmpeg what it can do** (`:992-995` and `:1023-1031`) | `ffmpeg -hide_banner -filters`; `ffmpeg -hide_banner -encoders` | Whether captions can burn: `presentation/cli/video_cmd.cpp:352`. `check`'s Video rows: `presentation/cli/check.cpp:3134`, `:3147`. `bootstrap`: `presentation/cli/bootstrap_cmd.cpp:73-78` | Nothing once the abilities are built in: the answer is a constant per platform |

3. **Where "is it installed?" is asked.** `ffmpeg_path()`/`ffprobe_path()` are read at `business/agentloop/media.cpp:139` (attachments refuse audio and video without both), `business/video/runtime.cpp:248` (video readiness; the "install ffmpeg" hard stops at `:305-308` and `:520-523`), `presentation/cli/check.cpp:2577` and `:3119`, and `presentation/cli/bootstrap_cmd.cpp:73`.

4. **The encode profile.** `kFinalRender` (`ffmpeg.h:174-184`): `libx264`, preset `medium`, crf 20, fallback `mpeg4` at quality 2, `aac` at 192k, 48 000 Hz, 24 frames a second. The `Assembled.codec` strings callers and documents see are `h264`, `mpeg4` and `copy` (`ffmpeg.cpp:743`, `:755`, `:909`, `:961`).

5. **What a person may attach today** (`business/agentloop/media.cpp:542-563`). Images: `.png .jpg .jpeg .gif .webp .bmp .tif .tiff .heic .heif`. Audio: `.wav .mp3 .m4a .aac .flac .ogg .oga .opus .aiff .aif .wma`. Video: `.mp4 .mov .m4v .mkv .webm .avi .wmv .mpg .mpeg`. The six image types the vendors take are sent as their own bytes with no decoding (`:565-584`); only HEIC, HEIF and TIFF go through ffmpeg (Evidence 2, shape 2).

6. **What is already in-process.**
   - **WAV reading and writing are Apogee's own**: `read_wav` (`ffmpeg.cpp:309-357`) and `wav_file` (`:359-387`), used by voice (`business/video/voice.cpp:222`, `:258`, `:271`). They stay as they are.
   - **SRT writing is Apogee's own** (`data/contracts/captions.h:28`).
   - **Still images for a local vision model are decoded in-process by llama.cpp's mtmd**, through its vendored `stb_image` (`tools/mtmd/mtmd-helper.cpp:36`, in the pinned llama.cpp tree at `build/default/_deps/llama_cpp-src`), reached from `data/backends/llama_real.cpp:707`. The same file decodes sound in-process with its vendored `miniaudio` (`mtmd-helper.cpp:33`, `:328-345`). These are llama.cpp's copies, not Apogee's; Apogee calls neither directly.

7. **W2 — a second road to ffmpeg, inside llama.cpp, that the seam does not cover.** llama.cpp's mtmd is built here with its `MTMD_VIDEO` option on (`build/default/CMakeCache.txt:1303`, `MTMD_VIDEO:BOOL=ON`; the option's own help text is "requires ffmpeg binary in PATH", `tools/mtmd/CMakeLists.txt:3-5`). With it on, mtmd's helper starts `ffmpeg` itself for a WebP image, because `stb_image` cannot read WebP (`mtmd-helper.cpp:420-422`), and for anything it takes for a video. Apogee already frees and refuses a video result (`llama_real.cpp:703-713`), but a WebP still reaches that helper as its own bytes (Evidence 5). Read from the source and the build cache of the developer build; **not confirmed by a run**. "No ffmpeg" therefore also means turning that build option off (a build setting, not an edit of llama.cpp) and decoding WebP on Apogee's side before the bytes reach mtmd.

8. **W3 — bootstrap changes a package outside Apogee, and `check` prints install lines for ffmpeg.**
   - `macos_captions_remedy()` is `brew install ffmpeg-full`, `brew unlink ffmpeg`, `brew link --force ffmpeg-full` (`presentation/cli/check.cpp:4133-4136`).
   - `bootstrap` probes the host's ffmpeg for `subtitles` (`presentation/cli/bootstrap_cmd.cpp:72-78`) and runs the remedy as its step `ffmpeg with captions` (`:148-167`).
   - `ffmpeg_remedy` prints `brew install ffmpeg`, `winget install Gyan.FFmpeg` or `sudo apt install ffmpeg` (`check.cpp:3094-3104`).
   - [machine-mode.md](../../../reference/cli/machine-mode.md) documents the step (`:1999-2001`), the attachments rule "Audio and video need `ffmpeg` on the child's `PATH`" (`:996`), the captions fallback (`:2045`, `:2066`) and the two Video rows (`:2549-2554`).

9. **The `check` rows today.**
   - Attachments row `ffmpeg`: `found -- attached audio and video are decoded`, or `not installed -- …` (`check.cpp:2577-2581`); the `audio` and `video` rows append ` -- but ffmpeg is not installed` (`:2540`, `:2558`, `:2571`).
   - Video rows `ffmpeg captions` and `ffmpeg h264` (`check_ffmpeg_abilities`, `:3114-3159`): `ok … libass -- a composition burns its captions into the frames` and `ok … libx264 -- clips and compositions encode as H.264`, or skipped with a remedy.

10. **The Mac app reads one of those rows by name.** `lib/src/darwin/source/business/media/CaptionsAbility.swift:12` is `row = "ffmpeg captions"`; `status == "ok"` means captions burn in (`:5`). The row must keep its name and stay `ok` for app builds already installed.

11. **The CLI build compiles no Objective-C++ of Apogee's own.** `project(… LANGUAGES CXX C)` (`CMakeLists.txt:34-40`), with `RC` added on Windows only (`:48`). There is no `.mm` or `.m` file in Apogee's sources. The only Objective-C compiled is llama.cpp's Metal back end, two `.m` files (`ggml/src/ggml-metal/CMakeLists.txt:9`, `:12`). Apogee's own Apple-specific code is plain C++ over C headers (`<mach/mach.h>`, `<sys/sysctl.h>` in `infrastructure/platform/system_info.cpp:23-24`; `<mach-o/dyld.h>` in `platform.cpp:26`). So an Apple back end that uses AVFoundation, which has no C interface, would be the first Objective-C++ in the CLI.

12. **The invariants and gates it touches.**
    - [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → ⚠ A child's stderr is captured, never inherited. `cli.ffmpeg_stays_off_the_terminal` (`tests/CMakeLists.txt:1496-1501`, `tests/scripts/py/pty_ffmpeg_check.py`) runs a fake `ffmpeg` that narrates on stderr under a pseudo-terminal.
    - `cli.no_listen_symbols` (`tests/CMakeLists.txt:737-741`) scans every library this build produces for `listen`/`accept`.
    - Every run is bounded today: a deadline, a cap on stdout and a stop callback (`ffmpeg.h:46-49`, `FfmpegLimits = CapturedLimits`).
    - The tests drive shell-script fakes on `PATH`: `tests/support/fake_ffmpeg.h` (POSIX only, by its own comment at `:12-17`), named in `media_test.cpp`, `compose_test.cpp`, `chat_attachments_test.cpp`, `ffmpeg_test.cpp`, `ffmpeg_assembly_test.cpp` and `support/media_fakes.h`; 30 files under `tests/` mention ffmpeg.

13. **From general knowledge, not measured** — each line is a claim sub-document 1 must verify from the vendor's own documentation and a probe on the real system before anything is built on it.
    - *Apple.* AVFoundation reads MP4, MOV and M4V and has no C interface (it is Objective-C and Swift). VideoToolbox, AudioToolbox, CoreMedia, CoreVideo, ImageIO, CoreGraphics and CoreText are C interfaces. VideoToolbox decodes and encodes H.264 and HEVC; AudioToolbox decodes MP3, AAC, ALAC, FLAC, Opus, WAV and AIFF and encodes AAC; ImageIO reads PNG, JPEG, GIF, BMP, TIFF, HEIC and WebP and writes PNG and JPEG. Apple's frameworks are **not** believed to read Matroska, WebM, AVI, Ogg, WMA or WMV. That last point contradicts the working assumption that WMA and WMV "work on macOS and Windows"; see Open questions.
    - *Windows.* Media Foundation's source reader and sink writer read MP4, MOV, AVI, WMV, WMA, MP3, AAC, FLAC and (on current Windows) Matroska, and encode H.264 and AAC into MP4. HEVC, HEIC, AV1 and VP9 decoding depend on optional extensions from the Microsoft Store that a machine may not have. WIC reads PNG, JPEG, GIF, BMP and TIFF. DirectWrite draws text. MinGW's headers are believed to carry all of these; unverified for both Windows compilers CI uses.
    - *Licences.* FFmpeg is LGPL or GPL, x264 GPL, libass ISC but dependent on LGPL pieces in practice. Permissive decoders and encoders exist for VP8/VP9 (libvpx, BSD), AV1 (dav1d, BSD-2, decode; libaom, BSD-2, encode), Opus (libopus, BSD), Vorbis and MP3 (public-domain single-file decoders), FLAC (xiph's, BSD), WebP (libwebp, BSD), H.264 decode (OpenH264, BSD-2). No permissive decoder is known for WMA, WMV or HEVC.
    - *Patents.* VP9, AV1, Opus, Vorbis, FLAC, PNG and baseline JPEG are royalty-free. MP3's and MPEG-1/2's patents have expired. H.264 and AAC still carry patents in some countries.

### Split first

Groom into seven sub-documents before anyone builds. Each is a ticket in this folder. While they land, the ffmpeg child stays as a **fourth, transitional back end** behind the same interface, so every platform keeps working; sub-document 7 removes it.

| # | Sub-document | Gated on | What it must prove |
|---|---|---|---|
| 1 | **The media seam, and probing and decoding on macOS** | 66h | The interface below exists and every caller uses it, with the child as one back end and Apple's frameworks as the other. **Verifies Evidence 13 first** and records the per-platform format table as measured fact. Decides Objective-C++ versus C-only (Open questions). Sets up the oracle harness. On macOS: probe, sound to mono samples, frames with scene detection, stills, with no child started |
| 2 | **Probing and decoding on Windows** | 1 | The same four operations on Media Foundation and WIC, on both Windows targets and both CI compilers; the files Windows cannot read without an optional extension are refused by name |
| 3 | **Probing and decoding on Linux, with the stated format list** | 1 | Apogee's own container readers and the decoders named in the table under Technical approach; WMA, WMV and HEVC/HEIC refused by name with the reason; every pinned codec admitted under 66h's allowlist, its source in the repo ([66i](dependency-sources-in-the-repo.md)) |
| 4 | **Joining, crossfading, mixing and ducking as Apogee's own sample and frame code** | 1 | The arithmetic of Evidence 2's shapes 7 and 8 (fit and pad, frame-rate conversion, picture and sound crossfade, delay, loop, level, sum, the ducking compressor, resampling) as pure functions over raw frames and raw samples, with no codec and no platform code, identical on all five targets |
| 5 | **Encoding and writing files, per platform** | 2, 3, 4 | Frames to a clip, last frame, joined and mixed output written: H.264 and AAC in MP4 by the OS encoders on macOS and Windows; VP9 or AV1 with Opus in WebM on Linux. Packets copied untouched where today's shapes copy (6, 8's picture, 9's sound) |
| 6 | **Captions drawn by Apogee** | 5 | An SRT renderer of Apogee's own: timing, line breaking, placement and outline in shared code; glyphs from CoreText on macOS, DirectWrite on Windows, and on Linux a small rasteriser with one bundled open-licensed font |
| 7 | **The child, Homebrew and the checks retired** | 2, 3, 5, 6 | Nothing starts `ffmpeg` or `ffprobe` anywhere, mtmd's `MTMD_VIDEO` included; `bootstrap` runs no `brew`; `check` states what this platform reads and writes; the fakes are gone |

**How each one proves itself.**

- **Golden outputs, compared structurally.** A decoder is right when the facts match, not the bytes: the probe's fields exactly; frame times within one frame; decoded sound's length within a few samples and its level within a small tolerance; decoded pictures by a similarity score; an encoded file by probing it back (codec, size, rate, length) and decoding it again. Sub-document 1 fixes the tolerances.
- **The real ffmpeg is a test oracle on a developer machine only.** It is run by hand, once per fixture, to record the expected facts as small text files in the repo. It is never run in CI, never shipped, never looked for by the product, and its source is never read (the user's decision 3).
- **Fixtures.** A few tiny synthetic files per input format (colour bars, a tone, a spoken word), made once and checked in with a note of how; everything else is written by Apogee's own encoder in the test and read back.
- **No child.** A stub `ffmpeg` and `ffprobe` on `PATH` that record being started stay unstarted through each sub-document's suites on the platforms it covers.

## Acceptance criteria

- [ ] **Given** a fresh install on any of the five targets with no `ffmpeg` or `ffprobe` on `PATH`, **when** an audio file and a video file in a format this platform lists are attached to a chat, **then** they are probed, framed and transcribed as today, with frame times and sound matching the recorded oracle facts within the tolerances sub-document 1 fixes.
- [ ] **Given** a `PATH` that holds an `ffmpeg` and an `ffprobe`, **when** any media feature runs, including a WebP image sent to a local vision model, **then** neither program is started (stubs that record a launch stay unlaunched).
- [ ] **Given** macOS or Windows, **when** `video generate` and `video compose` run with narration, music and captions, **then** the result is H.264 and AAC in an MP4 written by the operating system's encoders, the music is quieter while the narration speaks, and the captions are in the frames.
- [ ] **Given** Linux, **when** the same commands run, **then** the result is a WebM file (VP9 or AV1 with Opus) with the same ducking and captions, and every document and message names the format actually written.
- [ ] **Given** Linux, **when** a `.wma`, `.wmv`, `.heic` or HEVC file is attached, **then** it is refused by name with one line saying this platform has no decoder for it, and the rest of the turn proceeds.
- [ ] **Given** `apogee check --output-format json` on each platform, **when** it is read, **then** the `Attachments` row `ffmpeg` and the `Video` rows `ffmpeg captions` and `ffmpeg h264` are present by name with `status: "ok"`, each detail saying built in and what this platform reads or writes, and no remedy line names a package manager.
- [ ] **Given** `apogee bootstrap` on a Mac with Homebrew, **when** it runs, **then** it runs no `brew` command; the `ffmpeg with captions` step is reported `skipped` with the reason `built in -- nothing to install` and `command: null`.
- [ ] **Given** a truncated or corrupt attachment decoded under a pseudo-terminal, **when** it fails, **then** nothing reaches the terminal but Apogee's own one-line error, and a deadline or Ctrl-C stops the decode within the bound.
- [ ] **Given** the finished build, **when** its sources and link line are read, **then** no ffmpeg, x264 or libass code is present, every codec not written by Apogee is on 66h's allowlist with its notice in `apogee licenses`, and `cli.no_listen_symbols` passes with no new allow-list entry.
- [ ] The full suite is green on all five targets, with the real ffmpeg installed on none of the CI runners.

## Constraints

- **No external dependencies; MIT kept** ([66h](the-no-external-dependencies-rule.md), the user's decisions 1–3 of 2026-12-09). No GPL or LGPL code is linked, read or copied. ffmpeg, x264 and libass are replaced from public standards and checked against the real program's output only. Anything third-party that stays (a Linux codec) is permissively licensed, admitted by 66h's allowlist, a stated stopgap with a future ticket to own it, and its source is pinned in the repo ([66i](dependency-sources-in-the-repo.md)).
- **Nothing third-party is edited** ([DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): `third_party/` is "never edited in-tree"). Turning llama.cpp's `MTMD_VIDEO` off is a build option, not an edit. A pinned codec is configured, never patched.
- **Layers hold** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The media interface and all three back ends are Infrastructure. Platform `#ifdef`s, OS headers and any Objective-C++ live under `infrastructure/platform/` only ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment); no OS or codec type crosses the interface. Business and Presentation callers see facts, frames and samples.
- **Mode parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)). Interactive, one-shot, machine mode and `serve` reach media through the same interface, so a format a platform reads is read in every mode, and a refusal is worded the same in each.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The `check` rows keep their names and sections (Evidence 10); `bootstrap` keeps its step name; the media facts (`MediaInfo`, frames, WAV) keep their shapes; a clip or composition written by an older Apogee (H.264 MP4) still opens on every platform that lists H.264. Where Linux's output format changes, the documents say `webm`, `vp9` or `av1`, and `opus` truthfully rather than keeping `h264`.
- **Interactive turns never open a listening socket** (CLAUDE.md → that invariant). Apogee's own media code has no network code at all: inputs are files and memory. A pinned codec is built without any network or tool part; `cli.no_listen_symbols` scans it.
- **A child's stderr is captured, never inherited** (CLAUDE.md → that invariant) becomes, in-process, **nothing a decoder or an OS framework logs reaches the terminal**. Errors come back as values; any library log callback feeds a bounded tail.
- **Deadlines and cancellation hold** (today's `FfmpegLimits`). Every decode, encode and mix loop checks the deadline and the stop callback between frames or blocks.
- **Hostile files.** Attachments come from anywhere. Apogee's own readers bound every length and offset they read and never trust a size field; this is tested with truncated and corrupt inputs on every format.
- **Smart pointers, never owning raw pointers** (CLAUDE.md → that invariant). OS handles (CoreFoundation references, COM interfaces) are wrapped in owning types with custom deleters inside the back end.
- **Every CI compiler builds without a warning of ours** (CLAUDE.md → Code Style), including any Objective-C++ under Apple clang and the Media Foundation code under MinGW GCC and the arm64 Clang.
- **The build fetches nothing** (the user's decision 6, [66i](dependency-sources-in-the-repo.md)). OS frameworks are linked from the system SDK; nothing else is downloaded.

## Technical approach

Paths under `lib/src/cli/`. Each sub-document refines its rows; names are proposals.

**The interface.** One header, `source/infrastructure/platform/media.h`, replacing `ffmpeg.h`. Callers stop building or seeing argument lists, filter strings or codec names of a particular tool. The operations:

| Operation | Replaces (Evidence 2) | In | Out |
|---|---|---|---|
| `probe` | 1 | a file | `MediaInfo`, unchanged |
| `decode_audio` | 5 | a file, a rate, a start and length | mono 16-bit samples (the WAV header stays Apogee's) |
| `extract_frames` | 2 | a file, `FrameOptions` unchanged (every, scene, fps, max side, max frames, span) | JPEG files with their times |
| `decode_still` | 2's still case, and WebP for mtmd (Evidence 7) | an image file or bytes | one picture, as JPEG or raw pixels |
| `encode_sequence` | 3 | a folder of numbered PNGs, a frame rate | a clip in this platform's output format |
| `last_frame` | 4 | a clip | a PNG |
| `concat` | 6, 7 | clips, a crossfade | one clip; copied when nothing needs decoding |
| `mix` | 8 | a clip, narration pieces with offsets, a music bed | the clip with new sound, picture copied |
| `burn_captions` | 9 | a clip, an SRT | the clip with the text in its frames, sound copied |
| `abilities` | 10, and Evidence 3's PATH checks | — | what this platform reads and writes, as constants |

**Three layers behind it**, so that only the bottom one differs per platform:

1. **Shared editing code** (sub-documents 4 and 6), pure C++ over raw frames and raw samples: scale and pad, frame-rate conversion, the scene-change score, picture crossfade, resampling, channel mixing, delay, loop, level, sum, the ducking compressor, sound crossfade, caption layout. ffmpeg's filters were doing this; none of it needs a codec. The ducking compressor is written from what its four published parameters mean and matched to the oracle's output within a tolerance, not sample for sample.
2. **A reader and a writer per back end**: "give me the next decoded frame or block of samples, or the next compressed packet" and "take this frame, block or packet".
3. **The back end**:

| | macOS | Windows | Linux |
|---|---|---|---|
| Containers and codecs, reading | AVFoundation, VideoToolbox, AudioToolbox | Media Foundation source reader | Apogee's own readers for MP4/MOV, Matroska/WebM, AVI, Ogg, MPEG, WAV, AIFF, FLAC and MP3 framing; decoders per the list below |
| Stills | ImageIO | WIC | Apogee's own PNG, baseline JPEG, GIF, BMP and TIFF; WebP by a pinned permissive decoder |
| Encoding and writing | VideoToolbox H.264, AudioToolbox AAC, MP4 | Media Foundation sink writer, H.264 and AAC, MP4 | VP9 or AV1 with Opus by pinned permissive encoders; Apogee's own WebM writer |
| Caption glyphs | CoreText | DirectWrite | a small rasteriser and one bundled font |
| JPEG and PNG writing | ImageIO | WIC | Apogee's own |

**Linux's stated format list** (all from general knowledge until sub-document 1 verifies it; the list is the proposal sub-document 3 fixes).

| Input | On Linux | How |
|---|---|---|
| WAV, AIFF | read | Apogee's own (WAV already is) |
| FLAC, MP3, Ogg Vorbis, Opus | read | written from the public standards where small (FLAC, MP3), else a pinned permissive decoder as the stopgap |
| WebM/Matroska with VP8, VP9 or AV1 | read | pinned permissive decoders |
| MP4/MOV/M4A with H.264 and AAC | read (see Open questions) | H.264 by a pinned permissive decoder; AAC written from the standard |
| MPEG-1/2 (`.mpg`, `.mpeg`), Motion JPEG in AVI | read | Apogee's own |
| PNG, JPEG, GIF, BMP, TIFF, WebP stills | read | as in the table above |
| **WMA, WMV, HEVC, HEIC/HEIF** | **refused by name** | no permissive decoder exists (the user's decision 7) |
| Output | **WebM**: VP9 or AV1, Opus | instead of H.264 MP4 with AAC (the user's decision 7) |

**The Apple back end and Objective-C++.** AVFoundation has no C interface. Two ways to build the macOS back end, decided in sub-document 1:

- *Objective-C++*: a few `.mm` files under `infrastructure/platform/`, compiled only on Apple, using `AVAssetReader` and `AVAssetWriter`. It needs `enable_language(OBJCXX)` in `CMakeLists.txt`, which the build has never had (Evidence 11), the warning set extended to it, and clang-format and clang-tidy taught about `.mm`.
- *C only*: Apogee's own MP4/MOV reader and writer (which Linux needs anyway) feeding VideoToolbox and AudioToolbox, which are C. No new language; more of Apogee's own code runs on macOS, and files in containers AVFoundation does not read (Matroska, WebM, AVI) could be opened there too.

**Captions without libass.** Today `subtitles=` hands the SRT to libass, which lays out and draws the text with the host's fonts. The replacement is Apogee's own SRT renderer: parse the cues (the writer already exists, `data/contracts/captions.h`), break lines to the frame's width, place them at the bottom with a margin, and draw white text with a dark outline. Layout is shared code; only turning a string into pixels differs: CoreText on macOS, DirectWrite on Windows. Linux has no system text layer Apogee may depend on, so it needs a font rasteriser and a font: a small public-domain TrueType rasteriser of the `stb_truetype` class pinned in the repo, with one bundled open-licensed font, as a stopgap (from general knowledge; 66h's allowlist admits it or not). Right-to-left and complex scripts, which libass shaped through other libraries, are not shaped by a simple rasteriser; see Open questions.

**Files.**

| File | Change |
|---|---|
| `source/infrastructure/platform/media.h` (new) | The interface above; `MediaInfo`, `FrameOptions`, `ExtractedFrame`, `AudioMix`, `Assembled`, `WavAudio`, `read_wav`, `wav_file` move here unchanged. |
| `source/infrastructure/platform/ffmpeg.h`, `ffmpeg.cpp` | Become the transitional child back end in sub-document 1; deleted in sub-document 7 with `ffmpeg_path`, `ffprobe_path`, the argument builders, `filter_listed`, `encoder_listed`, `ffmpeg_listing`, `ffmpeg_has_filter`, `showinfo_times`, `filter_path`. The checks that do not depend on ffmpeg (`concat_problem`, `mix_problem`, `concat_can_copy`) move to the shared code. |
| `source/infrastructure/platform/media_apple.{mm\|cpp}`, `media_windows.cpp`, `media_own.cpp` (new) | The three back ends, one compiled per target. |
| `source/infrastructure/platform/media_pcm.*`, `media_frames.*`, `media_captions.*` (new) | The shared editing code (sub-documents 4 and 6). Whether this is a module of its own is sub-document 1's call under [granular modules](../../../adrs/cli/granular-modules.md). |
| `source/infrastructure/CMakeLists.txt` (`:12-13`), `CMakeLists.txt` (`:34-48`) | The new sources per platform; the Apple frameworks and the Windows libraries linked; `OBJCXX` only if that route is taken. |
| `third_party/CMakeLists.txt` | `MTMD_VIDEO` off (Evidence 7). The Linux codec pins, as 66i places them. |
| `source/business/agentloop/media.cpp` (`:138-145`, `:147-173`, `:542-563`, `:791-794`) | `ffmpeg_missing()` goes; the accepted-format lists ask `abilities`, so Linux refuses what it cannot read by name; stills use `decode_still`. |
| `source/data/backends/llama_real.cpp` (`:700-713`) | A WebP still is decoded by Apogee before mtmd sees it. |
| `source/business/video/runtime.h` (`:83`, `:115-116`, `:145`), `runtime.cpp` (`:224`, `:248`, `:305-310`, `:520-525`) | The "no ffmpeg" rung and field leave the readiness ladder. |
| `source/business/video/generation.cpp` (`:136-141`), `generation.h` (`:128-137`), `compose.h` (`:150-176`), `compose.cpp` | Call the new operations; `can_burn` is true; output names and the codec words follow the platform's format. |
| `source/presentation/cli/video_cmd.cpp` (`:150-156`, `:352`), `video_compose.cpp` (`:244`, `:488`), `video_generate.cpp` (`:576`) | No capability probe; messages stop saying "this ffmpeg". |
| `source/presentation/cli/check.cpp` (`:2540-2581`, `:3092-3159`, `:4133-4136`) | Rows by the same names, `ok`, saying built in and what this platform reads and writes; `ffmpeg_remedy` and `macos_captions_remedy` go. |
| `source/presentation/cli/bootstrap_cmd.cpp` (`:64-78`, `:148-167`) | No host probe; the step is `skipped`, `built in -- nothing to install`. |
| `tests/support/fake_ffmpeg.h`, `support/media_fakes.h` and their suites | The shell-script fakes go; suites run on the real in-process code over fixtures, which also brings them to Windows for the first time. |
| `tests/scripts/py/pty_ffmpeg_check.py` | Rewritten over a corrupt file decoded under a pseudo-terminal; the test is renamed. |

**Reference.**
- In-house: 26e's seam and its "never mtmd's helper" rule; 56d's `run_captured` bounds, which the in-process loops must match; Apogee's own WAV code as the model for a reader that trusts no size field; 57i's `apogee __quantize` as the precedent if decoding ever has to move into a child of the binary itself.
- External, all public: ISO/IEC 14496-12 and -14 (MP4), Apple's QuickTime File Format, the Matroska and WebM specifications, RFC 9639 (FLAC), RFC 6716 and RFC 7845 (Opus in Ogg), RFC 3533 (Ogg), ISO/IEC 11172 and 13818 (MPEG audio and video), the PNG and JPEG standards, the SubRip format as commonly described; Apple's and Microsoft's framework documentation. **Deliberate divergence from ffmpeg:** outputs are equivalent, never byte-identical, and ffmpeg's source is not a reference.

**Docs when it ships:**
- [SPEC.md](../../../assistant/cli/SPEC.md): the Non-goals amendment's ffmpeg-full step retired, dated; the per-platform format list stated.
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md): the stderr invariant's ffmpeg paragraph; Stack & environment (Objective-C++, if taken); Key dependencies.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): the module tables, Dependencies, and how a fixture's oracle facts are recorded.
- [machine-mode.md](../../../reference/cli/machine-mode.md) `:996`, `:1999-2001`, `:2045`, `:2066`, `:2549-2554`.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md) and [ROADMAP.md](../../../assistant/cli/ROADMAP.md).

## Testing

Hermetic: no network, no real weights, and **no ffmpeg on any CI runner**. The real ffmpeg is used only by hand on a developer machine to record expected facts.

- **The shared editing code** (`tests/infrastructure/platform/media_pcm_test.cpp`, `media_frames_test.cpp`): exact arithmetic on synthetic frames and samples: a crossfade's midpoint is the average; a ducked bed falls and recovers within the attack and release; a fitted frame has the right bars; a resampled tone keeps its pitch and length. Identical expected values on all five targets.
- **Each back end's decoding** (`media_decode_test.cpp`, per platform): every listed format's fixture probed and decoded against its recorded oracle facts within the tolerances; every unlisted format refused by name; truncated and corrupt copies of each fixture fail with one line and no crash, under the sanitizers.
- **Each back end's encoding**: a clip written, probed back and decoded again; the platform's stated format is what the file holds; a file written by one platform is read by the others that list its format.
- **Captions** (`media_captions_test.cpp`): cue timing to the frame; pixels change where the caption sits and nowhere else; long lines wrap; an empty SRT changes nothing.
- **The callers** (`tests/business/agentloop/media_test.cpp`, `tests/business/video/*_test.cpp`, `tests/presentation/cli/{chat_attachments,video_compose,video_generate,voice_say}_test.cpp`): as today, over the in-process code; recording stubs of `ffmpeg` and `ffprobe` on `PATH` are never started.
- **`check_test.cpp`, `bootstrap_cmd_test.cpp`**: the rows by name and status on each platform; the step skipped with its reason and no `brew` arguments.
- **`cli.no_listen_symbols`**, **`cli.machine_schema_conformance`**, the layering check (`tests/scripts/cmake/layering.cmake`), and the rewritten terminal check.
- **The Mac app's `CaptionsAbility` tests** keep passing over a `check` document recorded from the new binary.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`; the binary's size measured per target in each sub-document that adds code.

## Open questions

No **[user]** call blocks grooming. One assumption in the user's decision 7 may not hold (the second row); it is the first thing sub-document 1 checks, and it returns to the user only if the check confirms it.

| Question | Status | Answer |
|---|---|---|
| Are the framework facts in Evidence 13 true on the systems Apogee targets? | `[default]` | Unknown until measured. Sub-document 1 verifies each from the vendor's documentation and a probe on macOS 27 and on Windows, and replaces Evidence 13 with a measured table before any other sub-document starts. |
| WMA and WMV on macOS: Apple's frameworks are not believed to read them, although decision 7 lists them as working on macOS and Windows. | `[default]` | If sub-document 1 confirms it, WMA and WMV are **Windows only**, refused by name on macOS as on Linux, and the user is told at that point. The same check covers Matroska, WebM, AVI and Ogg on macOS, which Apple's frameworks are also not believed to read; for those the default is Apogee's own container readers on macOS too (they exist for Linux), with VideoToolbox and AudioToolbox doing the decoding where they can. |
| Objective-C++ `.mm` files, or C only with Apogee's own MP4 reader on macOS? | `[default]` | C only, if sub-document 1's probe shows VideoToolbox and AudioToolbox cover the codecs: no new language in the build, and one container reader shared by macOS and Linux. Otherwise `.mm`, confined to `infrastructure/platform/`. |
| H.264 and AAC **input** on Linux: nearly every phone video is one, and Apogee's own macOS and Windows output is too. Read them on Linux? | `[default]` | Yes: decision 7 drops only formats with no permissive decoder, and one exists for H.264. AAC is written from the standard. Sub-document 1 verifies the licence and patent position of shipping these decoders in an MIT program; if it finds an obstacle, the question goes to the user with what was found. |
| Linux output: VP9 or AV1? | `[default]` | VP9 with Opus: from general knowledge it plays in more places and encodes faster in software. Sub-document 5 measures encode time and size on a generated clip for both before fixing it. |
| Which Linux codecs are written by Apogee now, and which are pinned as a stopgap? | `(consumed decision)` | [66h](the-no-external-dependencies-rule.md) owns the allowlist and the rule for a stopgap. This item's default: the containers, PNG, JPEG, GIF, BMP, TIFF, WAV, AIFF, FLAC, MP3, MPEG-1/2 and AAC are Apogee's own; VP8/VP9, AV1, Opus, Vorbis, WebP and H.264 decoding, and the VP9 or AV1 and Opus encoders, are pinned permissive code, each with a future ticket to own it. |
| The Linux caption font and rasteriser. | `[default]` | A small public-domain TrueType rasteriser pinned in the repo and one bundled open-licensed sans font, as a stopgap (from general knowledge). The font's notice joins `apogee licenses`. |
| Captions in right-to-left or complex scripts (Arabic, Hebrew, Indic), which a simple rasteriser does not shape. | `[default]` | macOS and Windows shape them through CoreText and DirectWrite. On Linux they are drawn unshaped in this item and said so in `check`; shaping is a follow-on. |
| In-process, or the binary's own code run as a child (`apogee __media`) so a hostile file's crash cannot take a chat down? | `[default]` | In-process, with every read bounded and corrupt inputs tested under the sanitizers. If sub-document 3's corrupt-input tests find a crash those bounds cannot hold, the same code moves behind `apogee __media`; that stays inside the one executable and needs no new call. |
| Do the `check` rows named `ffmpeg…` keep their names once there is no ffmpeg? | `[default]` | Yes for now: the installed Mac app reads `ffmpeg captions` by name (Evidence 10, ADR 0006). They read `ok`, built in. A later release may rename them with a dated revision once no supported app build reads the old name. |
| Does `bootstrap`'s step leave the document? | `[default]` | No: it stays as `skipped` with `built in -- nothing to install`, so readers keyed on its name keep working. |
| Does Linux still name its outputs `.mp4`? | `[default]` | No. A WebM file is named `.webm`; every path and document field says what was written. |
| The MPEG-4 fallback (`mpeg4` when the host ffmpeg had no x264). | `[default]` | Gone: each platform has exactly one output format, always present. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Every feature ships inside Apogee; media needs nothing on `PATH`. **Still holds.** | the user |
| 2026-12-05 | Media is done by linking a static GPL ffmpeg with x264 and libass, after relicensing Apogee to GPLv3 (66a). **Reversed 2026-12-09 by the user**, see below. | the user |
| 2026-12-05 | Placement: v0.2.6, CLI track 66, item 66c, split first. **Still holds**; the gate changed from 66a to 66h and the split from three sub-documents to seven. | the user |
| 2026-12-05 | The `check` rows keep their names and turn `ok … built in`, because the Mac app reads `ffmpeg captions` by name. **Still holds.** | the spike |
| 2026-12-09 | Re-targeted from v0.2.7 to v0.2.6 when track 61 moved to v0.2.5. | the user |
| 2026-12-09 | **Apogee stays MIT; no external dependencies, a hard rule.** The GPLv3 relicensing is cancelled, so no ffmpeg, x264 or libass code is linked. This document was rewritten on that date; its title changed from "ffmpeg linked in". | the user |
| 2026-12-09 | The replacement is written from public standards and checked against the real ffmpeg's output as a test oracle; ffmpeg's source is never read or copied; no binary reverse-engineering. | the user |
| 2026-12-09 | macOS and Windows use the operating system's media frameworks. Media on Linux may differ, stated per platform: formats with no permissive decoder (WMA, WMV, HEVC/HEIC) are not read there, and Linux writes WebM (VP9 or AV1 with Opus) instead of H.264 MP4. | the user |
| 2026-12-09 | Third-party code that stays for now is permissively licensed, a stated stopgap, its source pinned in the repo; owning it is future work. | the user |
| 2026-12-09 | The editing arithmetic (fit, crossfade, mix, ducking, caption layout) is Apogee's own code shared by every platform, so only decoding and encoding differ; the ffmpeg child stays as a transitional back end until the last sub-document removes it. | the spike |
| 2026-12-09 | llama.cpp's `MTMD_VIDEO` build option is turned off as part of this item, because with it on mtmd starts ffmpeg itself for a WebP image (Evidence 7). | the spike |

## Out of scope

- Owning the pinned Linux codecs (VP9, AV1, Opus and the rest): each is a later ticket under 66h's rule.
- New media features, new accepted formats, or new encode settings beyond what the platform split forces.
- Hardware-specific tuning of the OS encoders.
- Python libraries in the training environment that may use media code of their own; [66g](bundled-python-packages.md) owns that environment.
- llama.cpp's own vendored `stb_image` and `miniaudio` (Evidence 6): they are part of llama.cpp, a bundled engine under the user's decision 2.
- PDFs ([66d](pdfs-in-process.md)) and git ([66e](git-in-process.md)).

## Links

- **Blocked by:** [66h](the-no-external-dependencies-rule.md) · **Blocks:** —
- **Sibling:** [66i](dependency-sources-in-the-repo.md) (where the pinned Linux codecs' sources live), [66k](small-libraries-first-party.md), [66j](the-exceptions-list.md) (ffmpeg and brew are **not** on it), [66b](linux-ships-alone.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md).
- **Reverses:** this document's own 2026-12-05 plan, which followed from [66a](relicense-to-gplv3.md) (cancelled 2026-12-09).
- **Retires:** [SPEC.md](../../../assistant/cli/SPEC.md) → Non-goals, the 2026-10-21 amendment's ffmpeg-full step.
