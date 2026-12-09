# CLI-66d · PDFs read in-process

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked |
| **Fix version** | v0.2.6 |
| **Component** | `embedstore` ingestion's PDF reader, and through it `embed ingest`, knowledge capture and chat attachments; `check`'s `pdftotext` row |
| **Labels** | `one-executable` `pdf` `gpl` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66a](relicense-to-gplv3.md) |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Apogee reads a PDF by running poppler's `pdftotext` found on `PATH`. Without it, every PDF in an ingested folder or a chat attachment is skipped with "needs pdftotext, which is not installed" (the spike's wall **W2**). This item links poppler's text extraction into the binary and drives it the way `pdftotext` does, so a PDF gives the same text it gives today, page breaks included, with nothing installed. poppler is GPL, so this waits on [66a](relicense-to-gplv3.md).

## Description

### User story

**As** someone who ingests a folder of documents or attaches a PDF to a chat, **I want** Apogee to read PDFs by itself, **so that** they are never silently missing from answers on a machine where poppler was never installed.

### Background

PDF support has been an optional outside program since the chunk store landed. [`ingest.h`](../../../../src/cli/source/data/embedstore/ingest.h) calls it "Apogee's one optional external binary … not bundled, not installed, and not required", and the reason was the licence: poppler is GPL and Apogee was MIT. The user's calls of 2026-12-05 change both: every feature ships inside Apogee, and Apogee becomes GPLv3 (SPEC.md → Background, revised 2026-12-05: "PDFs … are read in-process").

The spike's split chose poppler over pdfium as the recorded default: poppler's text is what Apogee's stores already hold, so a re-ingest after this item gives the same chunks. pdfium (BSD/Apache) would need no licence gate, but its text layout differs.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): `apogee 0.2.4 (4a36f5de, 2026-12-05)` in a scratch `APOGEE_HOME`, Homebrew's poppler on the development Mac; sources read at `4a36f5de`.

1. **W2 — PDFs go through a child.**
   - `run_pdftotext` (`lib/src/cli/source/data/embedstore/ingest.cpp:45-79`) starts `pdftotext -q <file> -` (`:51`) and reads its stdout.
   - `pdftotext_available()` is `find_on_path("pdftotext")` (`:94-95`).
   - `read_as_text` skips a PDF with `needs pdftotext, which is not installed` (`:100-104`) or `pdftotext could not read it` (`:108-109`).
2. **The child has no deadline while it writes.** The read loop at `ingest.cpp:63-75` keeps going on every `Timeout` until the child closes stdout; the 5-second `wait_for_exit` (`:76`) comes only after. A PDF that makes `pdftotext` spin hangs ingestion. In-process, the page loop can be cancelled.
3. **Blast radius beyond ingest.**
   - Chat attachments read through the same function and record the reader as `"pdftotext"` (`business/agentloop/attachments.cpp:358`). A chunk's page numbers depend on that name (`:245-260`: `paged` when the reader is `pdftotext`, pages split on `\f`).
   - The reader's name is written into session logs (`data/logger/session.h:91`, tests at `tests/data/logger/session_test.cpp:515`, `:930`).
   - `embed ingest` prints `(install poppler for PDF support -- it provides pdftotext)` (`presentation/cli/embed.cpp:400-401`).
   - `check`'s Attachments row `pdftotext` says `found -- attached PDFs are read` or `not installed -- … (install poppler)` (`presentation/cli/check.cpp:2148-2151`). On the probe Mac it read `ok pdftotext found -- attached PDFs are read` (the spike's `check.txt:60`).
4. **The tests depend on the host.** `tests/business/agentloop/attachments_test.cpp:319-351` has one case that `SKIP`s when `pdftotext` is absent and one that `SKIP`s when it is present. On a given machine only one runs, and CI's runners decide which. The suite already builds a small PDF in the test (`:79`, "small enough to build here, real enough for `pdftotext`").
5. **Size** (measured, Homebrew): poppler is 33 MB with 44 dependencies. **Estimate:** poppler's core library without rendering (no Splash or Cairo output, no Qt/GLib/C++ frontends, no JPEG2000, LCMS or NSS) adds a few MB statically. The build measures it.
6. **Licences** (to be read from each project's licence file at its pin, by 66a's generator): poppler is GPL (version 2 or 3, per its files) and needs FreeType. FreeType is dual FTL or GPL-2.0; zlib is the binary's own.

## Acceptance criteria

- [ ] **Given** a fresh install on any of the five targets with no `pdftotext` on `PATH`, **when** a folder holding a PDF is ingested and the same PDF is attached to a chat, **then** its text is read, chunked and stored, the attachment's chunks carry page ranges, and nothing is skipped.
- [ ] **Given** the fixture PDFs (text, multi-column, several pages, an embedded font, a damaged cross-reference table, an empty page), **when** they are read, **then** each answer equals byte for byte the golden recorded from `pdftotext -q <file> -` at the same poppler pin. Page breaks (`\f`) are kept, and a page with no text keeps its break.
- [ ] **Given** a `PATH` holding another `pdftotext`, **when** a PDF is read, **then** that program is never started (a recording stub stays unlaunched).
- [ ] **Given** an encrypted PDF without a password, or a file that is not a PDF despite its extension, **when** it is read, **then** it is skipped with a named reason (`encrypted`, `not a readable PDF`) and the rest of the folder ingests.
- [ ] **Given** a PDF whose extraction runs long, **when** the run is cancelled (Ctrl-C, a stopped job), **then** extraction stops between pages within a second, and a per-file deadline bounds a PDF that never finishes.
- [ ] **Given** `apogee check --output-format json`, **when** it is read, **then** the Attachments row `pdftotext` is present by name, `ok`, its detail saying PDFs are read by the built-in reader. `embed ingest` no longer prints the install hint.
- [ ] **Given** a session log or a store written before this item with reader `"pdftotext"`, **when** it is read, **then** it reads as before, and new reads record the same name.
- [ ] `apogee licenses` lists poppler and FreeType. Both `attachments_test` PDF cases run unconditionally. The full suite is green on all five targets.

## Constraints

- **GPL code waits for the licence** ([66a](relicense-to-gplv3.md)).
- **The same text as today.** The extraction is poppler's own `TextOutputDev` with `pdftotext`'s defaults (physical layout off, raw order off, page end `\f`), so stored chunks and their page numbers do not move on re-ingest.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The reader's recorded name stays `"pdftotext"`: it names the text's form, sessions and chunk metadata already carry it, and `attachments.cpp:245` branches on it. The `check` row keeps its name and section.
- **No outside program, no stdout noise.** poppler's error callback (`setErrorCallback`) feeds a bounded tail that becomes a skip reason. Nothing reaches the terminal ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → ⚠ A child's stderr is captured, never inherited, kept in spirit in-process).
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md)). The reader stays in Data's `embedstore`, and poppler's headers are included by one boundary file. C++ objects poppler hands out are owned by `std::unique_ptr` (CLAUDE.md → Code Style).
- **Pinned and fetched** ([DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). poppler and FreeType are release archives with their SHA-256, built static with every optional frontend and output device off, never edited in-tree. FreeType's pin is shared with [66c](ffmpeg-in-process.md)'s libass, whichever lands first owning it.
- **Interactive turns never open a listening socket** (`cli.no_listen_symbols` scans poppler and FreeType like every other library).

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `cmake/ApogeeDependencies.cmake` | FreeType (if 66c has not landed it) and poppler. poppler's options: `BUILD_SHARED_LIBS OFF`, every frontend off (`ENABLE_CPP`, `ENABLE_GLIB`, `ENABLE_QT5`, `ENABLE_QT6`), `ENABLE_UTILS OFF`, `ENABLE_LIBOPENJPEG none`, `ENABLE_DCTDECODER none` or `unmaintained` (no libjpeg), `ENABLE_LCMS OFF`, `ENABLE_LIBCURL OFF`, `ENABLE_NSS3 OFF`, `ENABLE_GPGME OFF`, `ENABLE_LIBTIFF OFF`, `ENABLE_BOOST OFF`, `ENABLE_SPLASH`/Cairo off where the pinned release allows, and `FONT_CONFIGURATION` set to the setting that needs no fontconfig (text extraction renders no glyphs). The exact switch names are confirmed against the pinned release's `CMakeLists.txt`. |
| `cmake/ApogeeLinkPolicy.cmake` | Only `apogee_data_embedstore` (or a boundary library under it) links poppler. |
| `source/data/embedstore/pdf_text.h/.cpp` (new) | `read_pdf_text(path, cancellation, deadline, text, reason)`: `PDFDoc` from the path, `TextOutputDev` (to a string sink) with pdftotext's defaults, `displayPages` per page with an abort check reading the cancellation and the deadline, and `\f` after each page as `pdftotext` writes it. Encrypted or broken files answer a reason. The poppler error callback goes to a bounded tail. |
| `source/data/embedstore/ingest.cpp` (`:45-79`, `:94-110`) | `run_pdftotext` and the `find_on_path` go; `read_as_text` calls `read_pdf_text`. `pdftotext_available()` is removed, or answers `true` for one release if a caller outside the CLI needs it (none found). |
| `source/data/embedstore/ingest.h` (`:102-109`) | The "one optional external binary" comment is replaced by the built-in reader's contract. |
| `source/business/agentloop/attachments.cpp` (`:358`) | Unchanged: the reader stays `"pdftotext"`. |
| `source/presentation/cli/embed.cpp` (`:400-401`) | The install hint goes. |
| `source/presentation/cli/check.cpp` (`:2148-2151`) | The row: `ok`, `built in -- attached PDFs are read`. |
| `tests/fixtures/pdf/` (new) | A handful of small PDFs written by a generator script in the repository (no third-party documents), with each `pdftotext` golden recorded once at the pin by that script. A test never runs `pdftotext`. |

**Reference.**
- In-house: the attachments test's built-in PDF (`attachments_test.cpp:79`); the ingestion's skip-with-a-reason rule (`ingest.cpp:100-104`).
- External: poppler's `utils/pdftotext.cc` (the defaults this item reproduces) and `TextOutputDev`'s `TextOutputFunc` sink.

**Docs when it ships:**
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Key dependencies.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies.
- The install docs and any page that says to install poppler.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network, no real weights, no outside program. Fixtures and goldens are checked in and produced by a script in the repository.

- **`tests/data/embedstore/pdf_text_test.cpp`** (new): each fixture equals its golden byte for byte; an encrypted and a non-PDF file give their reasons; a cancellation and a deadline stop between pages; poppler's error output never reaches stdout or stderr (descriptors 1 and 2 read around the call, as `xcode_test` does).
- **`tests/data/embedstore/ingest_test.cpp`**: a folder with a PDF ingests it with no `pdftotext` on `PATH`; a recording stub on `PATH` is never launched.
- **`tests/business/agentloop/attachments_test.cpp`** (`:319-351`): the two host-dependent cases become one unconditional case with page ranges, and the skip case becomes the encrypted-file case.
- **`tests/presentation/cli/check_test.cpp`**, **`embed`'s tests**: the row and the hint.
- **`cli.no_listen_symbols`**: green with poppler and FreeType scanned.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| poppler or pdfium? | `[default]` | poppler: its text is what `pdftotext` gives today, so stores and page numbers do not move. pdfium's licence would need no gate, but its layout differs and every PDF chunk would change on re-ingest. |
| Does the reader's recorded name change to something like `pdf`? | `[default]` | No: `"pdftotext"` stays (ADR 0006; it names the text's form, and session logs and chunk metadata already carry it). |
| A per-file deadline: how long? | `[default]` | 60 seconds per PDF, the skip reason naming it. Today there is none (Evidence 2). |
| In-process, or the binary's own code as a child for crash isolation? | `[default]` | In-process, the user's words, as in [66c](ffmpeg-in-process.md); the same fallback (`apogee __pdf`, 57i's pattern) if the damaged-file fixtures find a crash poppler does not contain. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Every feature ships inside Apogee; PDFs are read in-process (SPEC.md → Background, revised 2026-12-05). | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 so poppler can be linked; this item waits on 66a. | the user |
| 2026-12-05 | Placement: v0.2.6, CLI track 66, item 66d, gated on 66a. | the user |
| 2026-12-05 | poppler over pdfium, for output parity with today's `pdftotext`. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |

## Out of scope

- OCR of scanned PDFs (an image-only page still gives no text, as today).
- Other document formats (Word, EPUB).
- Rendering PDF pages to images for vision models.
- ffmpeg ([66c](ffmpeg-in-process.md)) and git ([66e](git-in-process.md)).

## Links

- **Blocked by:** [66a](relicense-to-gplv3.md) · **Blocks:** —
- **Sibling:** [66c](ffmpeg-in-process.md) (shares the FreeType pin), [66b](linux-ships-alone.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md).
