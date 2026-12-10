# CLI-66d · PDFs read in-process by Apogee's own text extractor

| Field | Value |
|---|---|
| **Type** | ✨ Feature |
| **Project** | CLI |
| **Status** | 🔒 Blocked on 66h |
| **Fix version** | v0.2.6 |
| **Component** | A new Data module `pdf` (Apogee's own PDF text extractor); `embedstore` ingestion's PDF path, and through it `embed ingest`, knowledge capture and chat attachments; `check`'s PDF row |
| **Labels** | `one-executable` `pdf` `own-code` `split-first` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66h](the-no-external-dependencies-rule.md) |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05; rewritten from the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

Apogee reads a PDF by starting poppler's `pdftotext`, a GPL program found on `PATH`. Without it every PDF in an ingested folder or a chat attachment is skipped with "needs pdftotext, which is not installed". This item replaces that one child with **Apogee's own PDF text extractor**, written from the published PDF standard (ISO 32000-1 and -2), giving text with page breaks and nothing else: no rendering, no images, no forms. `pdftotext` is used only as a test oracle on a developer's machine. Its source is never read, and it is never started by Apogee or by a test.

## Description

### User story

**As** someone who ingests a folder of documents or attaches a PDF to a chat, **I want** Apogee to read PDFs with its own code, **so that** they are never missing from answers on a machine where poppler was never installed, and nothing in the executable belongs to anyone else's licence.

### Background

PDF support has been an optional outside program since the chunk store landed. [`ingest.h`](../../../../src/cli/source/data/embedstore/ingest.h) calls it "Apogee's one optional external binary … not bundled, not installed, and not required".

On 2026-12-05 the user chose to bring every feature inside Apogee, and this item was written to link poppler, which needed Apogee relicensed to GPLv3 (66a). On 2026-12-09 the user reversed that: Apogee stays MIT, external dependencies are forbidden from now on, and what the outside GPL programs do is rewritten as Apogee's own code from public specifications, checked against the real program's output and never against its source ([66h](the-no-external-dependencies-rule.md)). A permissively licensed PDF library (pdfium) would satisfy the licence but not the direction: the user's decision is that everything in the executable becomes Apogee's own.

What Apogee needs from a PDF is narrow, which is what makes its own extractor practical: the text of each page, in reading order, with a form feed between pages. It never draws a page, decodes an image, fills a form or runs a script.

The hard part is not the file structure, which the standard specifies exactly. It is turning the numbers a page draws with into characters: a PDF stores glyph codes, and the map back to Unicode lives in the font's dictionaries in several different shapes. Most PDFs made in the last fifteen years carry a `ToUnicode` map that gives the answer directly, so that path is built first and the older shapes after it.

### Evidence

Measured, not guessed (2026-12-09, read-only): sources read at `a480e0f7` on branch `v0.2.5`; `pdftotext` 26.06.0 (Homebrew) run against four PDFs generated in a scratch directory. The 2026-12-05 ticket's line numbers were re-read; where they drifted the new number is given.

1. **The one call site.**
   - `run_pdftotext` (`lib/src/cli/source/data/embedstore/ingest.cpp:45-78`) starts `pdftotext -q <path> -` (`:51`, `:54`) and collects its stdout. It answers true only when the exit status is 0 and the output is not empty (`:77`).
   - `pdftotext_available()` is `supports_child_processes() && find_on_path("pdftotext")` (`:94-96`).
   - `read_as_text` (`:98-113`) is the only caller. Without the program the reason is `needs pdftotext, which is not installed` (`:104`); on a failed run it is `pdftotext could not read it` (`:109`).
   - A PDF is recognised by its extension alone (`is_pdf`, `:87-92`), never by its first bytes.
2. **Two readers reach it, and no others.**
   - Ingestion: `ingest_files` calls `read_as_text` for each walked file (`ingest.cpp:177`) and records a skip as `<filename>: <reason>`. This is `embed ingest` and everything built on it (knowledge capture, a refresh of recorded sources).
   - Chat attachments: `read_attachment_text` (`business/agentloop/attachments.cpp:353-358`) calls the same function and names the reader `"pdftotext"` (`:358`).
   - `fetch_url` refuses a PDF by name and never reads one (`business/agent/fetch_url.cpp:112-114`). No other code under `lib/src/cli/source` touches a PDF (a case-insensitive search for `pdf`, 2026-12-09).
3. **How the output is consumed.**
   - **Page breaks are form feeds.** `chunk_file` treats a read whose reader is `"pdftotext"` as paged (`attachments.cpp:245`), numbers each chunk's pages by counting `\f` before it (`:247`, `:257`; `PositionIndex`, `data/embedstore/chunk.h:55-56`), and replaces each `\f` with a newline in the stored text (`:258`).
   - **Encoding is UTF-8**, taken as given: nothing transcodes the child's output.
   - **Ingestion does not use page numbers.** `ingest_files` chunks the text as it arrives; only attachments record `pages`.
   - **The reader's name is stored**: in each attachment chunk's metadata (`attachments.cpp:253`) and in the session log (`data/logger/session.h:92`: "`text`, `pdftotext` or `html`"; `session.cpp:483`, `:674`).
4. **What `pdftotext` writes (measured 2026-12-09 on the scratch PDFs).**
   - Three one-line pages give `The first page.\n\n\fThe second page.\n\n\fThe third page.\n\n\f`: each page's text ends with a blank line, and **every page, the last included, ends with one form feed**.
   - A page with no text gives a bare `\f` (`One.\n\n\f\fThree.\n\n\f`), so page numbers after it stay right.
   - WinAnsi bytes `\351`, `\357`, `\223`, `\224` come out as UTF-8 `é`, `ï`, `“`, `”`.
   - A file that is not a PDF exits 1 with no output.
5. **A PDF with no text is accepted today and stores nothing.** A one-page PDF with an empty page gives the single byte `\f` and exit 0 (measured), which passes the `!out.empty()` test at `ingest.cpp:77`. So a scanned PDF is counted as read and contributes no chunk, with no word to the person. The new reader names this case.
6. **No limit of any kind today.**
   - The read loop (`ingest.cpp:63-75`) continues on every `Timeout` until the child closes stdout; the 5-second `wait_for_exit` (`:76`) only comes after. A PDF that makes `pdftotext` spin hangs ingestion.
   - The output grows in one `std::string` with no cap, and nothing checks the file's size first.
   - The run cannot be cancelled between pages.
7. **A path read from the source, not reproduced.** The child is given `path.string()` (`ingest.cpp:54`), the narrow form, while the same file has `utf8_of` for stored names (`:24-27`). On Windows a PDF whose name is outside the active code page may not reach `pdftotext` by that name. In-process, the file is opened through the path itself.
8. **How `check` and `embed ingest` report it.**
   - `check`'s Attachments section has a row named `pdftotext`, always `ok`: `found -- attached PDFs are read` or `not installed -- an attached PDF is skipped with that reason (install poppler)` (`presentation/cli/check.cpp:2583-2586`; the earlier ticket's `:2148-2151` has drifted).
   - `embed ingest` prints `(install poppler for PDF support -- it provides pdftotext)` after its skips when the program is absent (`presentation/cli/embed.cpp:400-401`).
   - `bootstrap` has no PDF step, and no install script installs poppler (searched 2026-12-09).
   - Recorded `check` documents that carry the row live in the Mac app's fixtures and previews, the design prototype's fixtures and the mod's test support. They are recordings of older binaries and stay valid as such.
9. **The tests depend on the host, and the child is never faked.**
   - `tests/business/agentloop/attachments_test.cpp:319-343` runs only when `pdftotext` is installed, and `:345-351` only when it is not. On one machine one of them always `SKIP`s.
   - `tests/data/embedstore/ingest_test.cpp:171-190` accepts either reason by looking for the word `pdftotext` in the skip.
   - `tests/presentation/cli/check_test.cpp:2005-2008` checks only that the row exists and is `ok`.
   - The reader's name appears as a literal in `tests/data/logger/session_test.cpp:516`, `:931` and `tests/presentation/cli/chat_history_test.cpp:92`.
   - **There is no PDF fixture file in the repository.** The only PDF is built in a test: `build_pdf` (`attachments_test.cpp:78-115`), one Helvetica line per page with a classic cross-reference table. It is the seed of this item's fixture generator.
10. **An inflater is linked on every target, but it is the system's zlib and it sits above where the reader lives.**
    - `find_package(ZLIB REQUIRED)` at `cmake/ApogeeDependencies.cmake:153`: "found, never fetched" (`:142`), the SDK's on macOS, the system's `zlib1g` on Linux, MSYS2's static archive on Windows (`:145-149`).
    - Its one user is `apogee update`'s unpacker, in Business (`source/business/CMakeLists.txt:235`; `business/releases/unpack.cpp:375`, `:467`).
    - `embedstore` links only `platform` (`cmake/modules.cmake:47`).
    - llama.cpp and the other fetched libraries were not found to carry a second inflater that Apogee calls.
    - So zlib is a library found on the machine, not owned and not pinned, which is what [66h](the-no-external-dependencies-rule.md) rules out and [66i](dependency-sources-in-the-repo.md) and [66b](linux-ships-alone.md) deal with. The reader does not add a second user of it (Open questions).
11. **What the linked mbedTLS offers for encrypted PDFs.**
    - mbedTLS 3.6.8 is fetched and linked static (`cmake/ApogeeDependencies.cmake:344-368`). Its default configuration, read in the build tree (`build/macos-arm64/_deps/mbedtls-src/include/mbedtls/mbedtls_config.h`), enables AES (`:2471`), CBC mode (`:664`), MD5 (`:3071`), SHA-256 (`:3489`), SHA-384 (`:3587`) and SHA-512 (`:3602`). Apogee's user config changes only the socket module (`cmake/mbedtls_user_config.h`).
    - **It has no RC4**: there is no `arc4.h` among its headers (measured). RC4 was removed from mbedTLS in 3.0 (from general knowledge, not measured). The older PDF encryption revisions use RC4, so that cipher has to be Apogee's own either way.
    - Only `tls`, `httpserver` and `cli` link mbedTLS (`source/data/CMakeLists.txt:314-320`, `source/presentation/CMakeLists.txt:230-231`).
    - Apogee already owns a SHA-256 (`source/data/contracts/sha256.h:9-17`, "Why ours rather than a library"), the precedent for small, fully specified algorithms with published test vectors.
12. **Not measured, from general knowledge.** How common each PDF feature is in the wild (cross-reference streams and `ToUnicode` maps in most modern files; empty-password encryption on many bank statements and publisher PDFs); that `pdftotext` keeps invisible text (the text layer under a scanned page). The developer-side differential run (Acceptance criteria) is where these are checked against real documents.

### What the extractor has to implement

A checklist the builder tests piece by piece. Section numbers are ISO 32000-1's (from general knowledge; the builder confirms each against the standard, and ISO 32000-2 where it differs). ✅ is in this item; ⏭ is skipped by design; ❌ is refused with a named reason.

**A. The file's structure**

| # | Piece | In plain words | |
|---|---|---|---|
| A1 | Lexer and objects (§7.2, §7.3) | Numbers, names with `#xx` escapes, literal strings with nesting and octal escapes, hex strings, arrays, dictionaries, streams, `null`, booleans, indirect references `n g R`, comments | ✅ |
| A2 | Header and `startxref` (§7.5.2, §7.5.5) | Find `%PDF-` within the first 1024 bytes and the last `startxref` near the end | ✅ |
| A3 | Cross-reference **tables** and trailers (§7.5.4, §7.5.5) | The classic table of object offsets, with its subsections | ✅ |
| A4 | Cross-reference **streams** (§7.5.8) | The compressed form of the same table (PDF 1.5 and later), with `/W` field widths, `/Index`, and PNG predictors on the Flate data | ✅ |
| A5 | Object streams (§7.5.7) | Many small objects packed into one compressed stream, found through type-2 cross-reference entries | ✅ |
| A6 | Incremental updates and hybrid files (§7.5.6, §7.5.8.4) | Follow the `/Prev` chain, newest entry winning; honour `/XRefStm` | ✅ |
| A7 | Repair | When the table is missing or wrong, scan the file for `n g obj` and rebuild it, then find the catalog | ✅ |
| A8 | The page tree (§7.7.3) | Walk `/Pages` → `/Kids` in order; `/Resources` inherited from a parent when a page has none; `/Contents` one stream or an array of them, read as one | ✅ |
| A9 | Form XObjects (§8.10) | The `Do` operator on a form runs that form's content with its own resources and matrix: letterheads and whole pages are often drawn this way | ✅ |
| A10 | Linearized files, outlines, annotations, forms (AcroForm, XFA), attachments, JavaScript | Not text on a page. A linearized file reads through its ordinary table | ⏭ |

**B. Stream filters (§7.4)**

| # | Filter | | |
|---|---|---|---|
| B1 | `FlateDecode` | zlib wrapper over deflate, with the PNG and TIFF predictors (§7.4.4.4) | ✅ |
| B2 | `LZWDecode` | With `EarlyChange` and the same predictors | ✅ |
| B3 | `ASCII85Decode`, `ASCIIHexDecode`, `RunLengthDecode` | Small, exact | ✅ |
| B4 | Filter chains and `/DecodeParms` arrays | Filters applied in the order listed | ✅ |
| B5 | `DCTDecode`, `JBIG2Decode`, `JPXDecode`, `CCITTFaxDecode` | Image data only. A stream using one is never decoded; inline images (`BI … ID … EI`) are stepped over | ⏭ |
| B6 | `Crypt` | Only as the encryption in D | ✅ |

**C. Page content: the text operators (§9.3, §9.4)**

| # | Piece | | |
|---|---|---|---|
| C1 | Text objects and state | `BT`/`ET`; `Tf` (font and size), `Tc`, `Tw`, `Tz`, `TL`, `Ts`, `Tr` | ✅ |
| C2 | Positioning | `Td`, `TD`, `Tm`, `T*`; the graphics state `q`/`Q`/`cm`, because positions are in the page's transformed space | ✅ |
| C3 | Showing | `Tj`, `TJ` (with its kerning numbers), `'`, `"` | ✅ |
| C4 | Glyph widths | `/Widths`, `/FirstChar`, `/MissingWidth` for simple fonts; `/W` and `/DW` for CID fonts; the 14 standard fonts' average width when a font gives none. Widths are what tell a space from kerning | ✅ |
| C5 | Words, lines and paragraphs from positions | A gap wider than a fraction of the font size is a space; a baseline change is a new line; a larger vertical gap is a blank line. Runs are ordered top to bottom, left to right, within a simple column test (Open questions) | ✅ |
| C6 | Invisible text (`Tr` 3) | Kept: it is the text layer of a scanned-and-recognised page | ✅ |
| C7 | Page rotation (`/Rotate`) | 90, 180 and 270 turn the positions before ordering | ✅ |
| C8 | Every other operator (paths, colour, shading, images, marked content) | Parsed for its operands and ignored | ⏭ |

**D. Fonts and encodings: codes to Unicode (§9.6–§9.10)**. Tried in this order for every font:

| # | Piece | In plain words | |
|---|---|---|---|
| D1 | `ToUnicode` CMap (§9.10.3) | The font's own table from codes to Unicode: `begincodespacerange`, `beginbfchar`, `beginbfrange` (both forms), one code to several characters (ligatures). **First, because it covers most modern PDFs** | ✅ |
| D2 | Simple fonts' encodings (§9.6.6, Annex D) | `StandardEncoding`, `WinAnsiEncoding`, `MacRomanEncoding`, `MacExpertEncoding`, and a `/Differences` array naming glyphs per code | ✅ |
| D3 | Glyph names to Unicode | The names in the standard's Annex D tables, plus the algorithmic forms `uniXXXX` and `uXXXXXX`, plus a small table Apogee types for the common extras (Open questions on the full glyph list) | ✅ |
| D4 | `Symbol` and `ZapfDingbats` | Their built-in encodings, from Annex D | ✅ |
| D5 | Type 0 (composite) fonts with `Identity-H`/`Identity-V` (§9.7) | Two-byte codes; with D1 the text is exact. Without D1, see D7 | ✅ |
| D6 | Predefined CMaps whose codes are Unicode already (`UniJIS-UTF16-H`, `UniGB-UCS2-H`, and the other `Uni…-UCS2`/`UTF16` names) | The code is the character: no table needed | ✅ |
| D7 | Predefined CMaps over legacy character sets (`90ms-RKSJ-H`, `GBK-EUC-H`, `ETen-B5-H`, …) and Identity fonts with no `ToUnicode` | These need Adobe's character-collection tables, megabytes of data Apogee does not carry. The page's text is reported as not decodable, never guessed | ❌ `uses a character map Apogee does not carry` |
| D8 | Type 3 fonts | Glyphs drawn by content streams; their text comes through D1 or D2 like any simple font, with widths scaled by `/FontMatrix` | ✅ |
| D9 | Reading the embedded font program (TrueType `cmap`, CFF charset) to recover a missing map | A second parser family. Left out; the differential run says whether it is needed | ⏭ follow-on |
| D10 | `/ActualText` in marked content | Replacement text an author supplies | ⏭ follow-on |

**E. Encryption (§7.6)**

| # | Piece | | |
|---|---|---|---|
| E1 | Standard security handler, revisions 2–4, **empty user password** | RC4 at 40 to 128 bits and AES-128 in CBC, the key derived with MD5. Common in the wild: the file opens for anyone and only forbids printing or copying | ✅ |
| E2 | Revisions 5 and 6 (AES-256), empty user password | Key derived with SHA-256, and for revision 6 the SHA-256/384/512 loop of ISO 32000-2 | ✅ |
| E3 | A document that needs a real password | Refused. Apogee never asks for one | ❌ `encrypted with a password` |
| E4 | Public-key handlers, any other `/Filter` | Refused | ❌ `encrypted in a way Apogee does not read` |
| E5 | `/EncryptMetadata`, per-stream `Crypt` filters, `Identity` crypt filter | Honoured so that strings and streams decode | ✅ |

A document with the copy permission cleared is still read: the person has the file and can open it, and Apogee reads it for them on their own machine (Open questions).

**F. What is explicitly not done**

- **Scanned PDFs with no text layer.** There is no OCR. When every page yields no text, the file is skipped with `no text layer (a scanned PDF)`; when some pages do, those are read and the empty ones keep their page break.
- **Right-to-left and vertical text** beyond one simple pass: a run whose characters are all right-to-left is reversed into reading order; vertical writing (`Identity-V`, `/WMode 1`) is read in stream order. No bidirectional algorithm.
- **Layout mode**: `pdftotext -layout`'s column-preserving output, tables rebuilt as grids, hyphenation joined across lines.
- Rendering, images, form fields, annotations, bookmarks, embedded files, signatures.

### Split first

`[default]`, from the sizing below: **split first**, into four documents in this folder, built in this order. One commit per item is the house rule, and this is four separable pieces of work, each with its own test suite and each reviewable alone.

Sizing (an estimate from the checklist, not measured): A and B are about 2,000 lines with the inflater; C about 900; D about 1,200 plus encoding tables; E about 700 with the ciphers; the fixture generator and tests about as much again. Roughly 5,000 lines of new parser reading untrusted files is too much to land and review as one commit.

1. **66d1 — the file's structure and filters** (🔒 66h). The `pdf` module and its `modules.cmake` row; A1–A9, B1–B5; every hard limit (Constraints); the fixture generator. Its surface is "the decoded content streams and resources of each page", tested directly. Nothing calls it yet.
2. **66d2 — text from a page** (🔒 66d1). C1–C8, D1–D6, D8. Its surface is the text of the document with form feeds. The differential tool lands here.
3. **66d3 — encrypted documents and hostile files** (🔒 66d2). E1–E5 with Apogee's own RC4, MD5, AES and SHA-512; the malformed-input corpus and the sanitizer run; the D7 and "no text layer" reasons.
4. **66d4 — the switch** (🔒 66d3). `ingest.cpp` calls the module; the `pdftotext` child, `pdftotext_available()`, the `check` row and the install hint go; the host-dependent tests become unconditional; the docs. The differential bar is met before this ships.

Until 66d4 the child stays, so no PDF that reads today stops reading part-way through the work.

## Acceptance criteria

The item is done when 66d4 ships. Each sub-document restates the criteria it owns.

- [ ] **Given** an install on any of the five targets with no `pdftotext` on `PATH`, **when** a folder holding a PDF is ingested and the same PDF is attached to a chat, **then** its text is read, chunked and stored, the attachment's chunks carry page ranges, and nothing is skipped.
- [ ] **Given** a `PATH` holding a `pdftotext`, **when** a PDF is read, **then** that program is never started (a recording stub stays unlaunched), and no symbol or string naming it is left in the reader.
- [ ] **Given** the fixture corpus (below), **when** each file is read, **then** the text equals the text the generator wrote into it, with one `\f` after every page, the last included, and a bare `\f` for a page with no text. The output is valid UTF-8.
- [ ] **The fixture corpus** is made by a generator in the repository, from text the generator knows. It holds at least one file for every ✅ row of the checklist: a classic table; a cross-reference stream with a predictor; object streams; an incremental update that replaces a page; a hybrid file; a damaged table (repair); inherited resources; a contents array; a form XObject; each filter and a two-filter chain; each text operator; `TJ` kerning versus a real space; two columns; a rotated page; `ToUnicode` with a range and a ligature; each standard encoding; a `/Differences` array; Symbol; an `Identity-H` font with `ToUnicode`; a `Uni…-UTF16` CMap; a Type 3 font; RC4-40, RC4-128, AES-128 and AES-256 with an empty user password; an invisible-text page. No third-party PDF is copied into the repository unless its licence allows it and the licence is recorded beside it.
- [ ] **Given** an encrypted PDF that needs a password, a public-key-encrypted PDF, a PDF over a legacy character map, a scanned PDF with no text layer, and a file that is not a PDF despite its extension, **when** each is read, **then** it is skipped with its named reason (`encrypted with a password`, `encrypted in a way Apogee does not read`, `uses a character map Apogee does not carry`, `no text layer (a scanned PDF)`, `not a readable PDF`) and the rest of the folder ingests.
- [ ] **Given** the malformed corpus (truncated at every structural boundary; a `/Prev` loop; a page tree that points at itself; a reference chain that never ends; an object stream claiming a billion objects; a Flate stream that expands a few kilobytes into gigabytes; a `/Length` larger than the file; nesting ten thousand deep; a form that draws itself; random byte flips of every fixture), **when** each is read under AddressSanitizer and UndefinedBehaviorSanitizer, **then** nothing crashes, hangs or reads out of bounds, every file ends in text or a named reason inside the limits, and memory stays under the stated cap.
- [ ] **Given** a PDF whose extraction runs long, **when** the run is cancelled (Ctrl-C, a stopped job), **then** extraction stops within a second, and the per-file deadline ends a PDF that never finishes with `took longer than 60 seconds`.
- [ ] **The differential run** (developer-side, never in CI or the test suite): `lib/scripts/pdf-differential.sh <folder>` reads each of the person's own PDFs with Apogee's reader and with the `pdftotext` on that machine, and prints per file and in total: the page count of each; **word recall** (the share of `pdftotext`'s words, compared per page as a bag of words after Unicode normalisation and whitespace folding, that Apogee also gives); and **order agreement** (the longest common subsequence of the two word sequences over the longer one). The bar on a folder of at least 200 documents the person chooses: page counts equal for every file both read; median word recall ≥ 99% and order agreement ≥ 95%; no file under 90% recall without a named reason from the checklist; no file Apogee crashes or times out on. The numbers and the reasons for every miss are recorded in MILESTONES when 66d4 ships; the documents never leave the machine.
- [ ] **Given** `apogee check --output-format json`, **when** it is read, **then** the Attachments section has an `ok` row for PDFs saying they are read by the built-in reader, and `embed ingest` no longer prints the install hint.
- [ ] **Given** a session log or attachment index written before this item with reader `"pdftotext"`, **when** it is read, **then** it reads as before, page ranges included.
- [ ] Both `attachments_test` PDF cases run on every machine. The full suite is green on all five targets.

## Constraints

- **No external dependency, and nothing GPL is read** ([66h](the-no-external-dependencies-rule.md), the user's decisions 1–3, 2026-12-09). The extractor is written from ISO 32000-1/-2 and the documents it cites (RFC 1950/1951 for deflate; the published descriptions of RC4, MD5, AES and SHA-2). poppler's source, Xpdf's source and any other GPL PDF reader's source are never opened. `pdftotext`'s **output** is the oracle. No binary reverse-engineering tool is used.
- **The oracle stays outside the build.** No test, CI job, build step or shipped code starts `pdftotext`. The differential script is a developer tool that says so in its first line.
- **This parser reads untrusted files; the hard limits are part of the design.** They live in one `Limits` struct in the module's header, each checked where the count is taken, each ending the file with a named reason, never an exception or a crash:

  | Limit | `[default]` value | Checked in |
  |---|---|---|
  | File size | 512 MiB | before the file is read |
  | Decoded size of one stream | 128 MiB | the filter pipeline, as bytes are produced (never from a declared length) |
  | Decoded bytes for the whole document | 1 GiB | the same counter, summed |
  | Extracted text | 64 MiB | the text sink |
  | Objects in the cross-reference table | 8,000,000, and never more than the file's size in bytes | the table builder |
  | `/Prev` chain | 1,024 sections, each offset visited once | the table builder |
  | Nesting of arrays and dictionaries | 100 | the object parser (an explicit depth count, no unbounded recursion) |
  | Indirect-reference chain | 32, each object visited once per resolution | the resolver |
  | Page-tree depth and pages | 64 deep; 100,000 pages; each node visited once | the page walk |
  | Form XObject depth | 12, a form never entered while already open | the content interpreter |
  | Operand stack | 512 operands | the content interpreter |
  | Time per file | 60 seconds, checked every page and every few thousand operators, with cancellation | the page loop and the interpreter |

  Every offset and length read from the file is range-checked against the buffer before use; arithmetic on them is checked for overflow.
- **The same shape as today's text** (Evidence 4): UTF-8; lines end `\n`; one `\f` after every page, the last included; a page with no text is a bare `\f`. Chunk page numbers therefore need no change in `chunk_file`.
- **Text is UTF-8 where it enters** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → ⚠ Text is UTF-8 where it enters, so no JSON dump can throw on it). The module never emits an invalid sequence: an unmapped code becomes U+FFFD, and surrogate pairs from a `ToUnicode` map are joined.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). Sessions and attachment indexes that record reader `"pdftotext"` read as before. Stored chunks are not rewritten: a PDF's chunks change only when the file is ingested or attached again, and they may then differ from poppler's wording of the same page.
- **Every mode** ([ADR 0002](../../../adrs/cli/mode-parity.md)). The reader sits under `read_as_text`, the one function both ingestion and attachments call, so the terminal, the shell, machine mode, `serve` and a paired device change together. No door gets its own PDF path.
- **The layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0008](../../../adrs/cli/module-map.md)). The extractor is a new **Data** module, `pdf`, linked by `embedstore`. Data is "how state and the outside world are reached", which a file-format reader is; Infrastructure is what everything stands on (the platform, events, ANSI, the version), and a document format is not that. It also uses Data's own SHA-256 (`contracts/sha256.h`), which an Infrastructure module could not reach. The new module is a row in `cmake/modules.cmake` and a name in ADR 0008's successor table in the same change (`harness.layer_context` fails on either alone).
- **No outside program, no terminal noise** (CLAUDE.md → ⚠ A child's stderr is captured, never inherited, kept in spirit). The module writes nothing to stdout or stderr; what went wrong is the returned reason.
- **Interactive turns never open a listening socket.** The module opens one file for reading and nothing else: no network, no temporary file, no child.
- **Smart pointers, never owning raw pointers** (CLAUDE.md → the invariant of that name), and the file's bytes are viewed through `std::span`/`std::string_view` with checked access.
- **Nothing third-party is edited**, and nothing third-party is added: no new entry in `cmake/ApogeeDependencies.cmake`.

## Technical approach

Paths under `lib/src/cli/`. The split's sub-documents own the detail; this is the shape they share.

| File | Change |
|---|---|
| `cmake/modules.cmake` (`:28`, `:47`) | `pdf` joins the Data layer with `APOGEE_LINKS_pdf contracts platform`; `embedstore` links `pdf platform`. |
| `source/data/CMakeLists.txt` | The `pdf` module's sources. No third-party library. |
| `source/data/pdf/pdf.h` | The whole public surface: `Limits`, `Extraction { text, pages, reason }`, and `extract_text(path, limits, should_stop)`. `should_stop` is a callable, so the module needs no cancellation type from above. |
| `source/data/pdf/lexer.*`, `objects.*` | A1: tokens and objects over a bounded view of the file. |
| `source/data/pdf/xref.*` | A2–A7: tables, streams, object streams, the `/Prev` chain, repair. |
| `source/data/pdf/filters.*`, `inflate.*`, `lzw.*` | B1–B5. `inflate` is Apogee's own, from RFC 1950/1951, streaming into a capped sink. |
| `source/data/pdf/pages.*` | A8, A9: the page walk and resource inheritance. |
| `source/data/pdf/content.*`, `text_layout.*` | C1–C8: the interpreter, and positions to lines. |
| `source/data/pdf/fonts.*`, `cmap.*`, `encodings.*` | D1–D8. The encoding tables are typed from the standard's Annex D. |
| `source/data/pdf/crypt.*`, `rc4.*`, `md5.*`, `aes.*`, `sha512.*` | E1–E5. Each primitive is checked against its published test vectors. |
| `source/data/embedstore/ingest.cpp` (`:45-78`, `:94-113`) | `run_pdftotext` and the `find_on_path` go; `read_as_text` calls `pdf::extract_text`. A file with the `.pdf` extension whose bytes do not begin with a PDF header is `not a readable PDF`. |
| `source/data/embedstore/ingest.h` (`:102-109`) | `pdftotext_available()` is removed and the "one optional external binary" comment is replaced by the reader's contract. |
| `source/business/agentloop/attachments.cpp` (`:245`, `:358`), `attachments.h` (`:83`, `:96-97`) | New reads record reader `"pdf"`; `paged` is true for `"pdf"` and for `"pdftotext"`. |
| `source/data/logger/session.h` (`:92`), `source/data/embedstore/chunk.h` (`:55-56`) | Comments: the reader's names, and whose form feed it is. |
| `source/presentation/cli/embed.cpp` (`:400-401`) | The install hint goes. |
| `source/presentation/cli/check.cpp` (`:2583-2586`, and the comments at `:2575`, `:3111`) | The row becomes `pdf`, `ok`, `built in -- PDFs are read by Apogee's own reader`. |
| `tests/support/pdf_builder.h` (new) | The fixture generator, grown from `build_pdf` (`tests/business/agentloop/attachments_test.cpp:78-115`): it writes each checklist feature from known text, including compressed, object-stream and encrypted files. It uses its own deflate **writer** (stored blocks are enough) and the module's ciphers. |
| `lib/scripts/pdf-differential.sh` (new, outside `src/cli`) | The developer-side comparison against the machine's `pdftotext`. Never called by `cicd.sh` or a test. |

**The interface, sketched.**

```cpp
namespace apogee::pdf {

struct Limits { /* the table under Constraints, each a named field with its default */ };

struct Extraction {
    std::string text;      // UTF-8, '\f' after every page
    std::size_t pages = 0;
    std::string reason;    // empty when read; else the named reason
};

[[nodiscard]] Extraction extract_text(const std::filesystem::path& file, const Limits& limits = {},
                                      const std::function<bool()>& should_stop = {});

}  // namespace apogee::pdf
```

**Spacing and line breaks from positions (C5), in plain words.** Each shown string becomes a run with a start point, an end point, a font size and a direction, in page space. Runs on one baseline (within a fraction of the font size) join into a line, left to right; between two runs a gap wider than about a fifth of the font size is one space, and less is kerning. Lines are ordered top to bottom. A gap of more than about one and a half line heights adds a blank line. Two blocks side by side with a clear vertical gutter between them are read one after the other, the left first. The thresholds are named constants tuned against the differential run, not guesses frozen in advance.

**Reference.**
- In-house: `build_pdf` in the attachments test; the skip-with-a-reason rule (`ingest.cpp:101-104`); Apogee's own SHA-256 and its test against published vectors (`contracts/sha256.h`); `apogee update`'s streaming unpacker (`business/releases/unpack.cpp`) for the shape of a capped, streaming decoder.
- External: ISO 32000-1:2008 (published free of charge by Adobe as PDF 32000-1:2008) and ISO 32000-2:2020 (available at no cost through the PDF Association) — both from general knowledge, the builder confirms where each is obtained; RFC 1950 and RFC 1951; FIPS 197 (AES), FIPS 180-4 (SHA-2), RFC 1321 (MD5).
- Deliberately not consulted: any GPL PDF reader's source.

**Docs when it ships** (66d4):
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Codebase Map (the attachments sentence that says "PDF through `pdftotext`") and the Data layer's module list.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md): the `embedstore/` and `attachments` rows, the test tables, and a row for the `pdf` module with its limits.
- [SPEC.md](../../../assistant/cli/SPEC.md) → Background: "PDFs … are read in-process" stays true; the wording about linking is 66h's to revise.
- [ADR 0008](../../../adrs/cli/module-map.md)'s table, by a superseding record or its dated revision as that ADR requires.
- `reference/cli/machine-mode.md`'s `check` paragraph ("optional, as pdftotext is").
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md), with the differential run's numbers.

## Testing

Hermetic: no network, no real weights, no outside program. Every fixture is generated in the test from text the test knows; `pdftotext` is never run.

- **`tests/data/pdf/`** (new, mirroring the module): one suite per checklist group. Lexer and objects; cross-reference tables, streams, object streams, updates and repair; each filter against vectors, the inflater against stored, fixed-Huffman and dynamic-Huffman streams and the predictors; the page walk; each text operator; each encoding path; `ToUnicode` ranges and ligatures; each encryption revision with an empty password, and the refusals. Each case names the checklist row it proves.
- **The primitives**: RC4, MD5, AES-128/256 CBC and SHA-384/512 against their published test vectors, as `sha256_test.cpp` does.
- **The limits**: one case per row of the limits table, each a generated file that crosses that limit and ends in its reason, with peak allocation asserted through a counting sink.
- **The malformed corpus**: generated in the test by truncating and flipping bytes of every fixture with a fixed seed, plus the hand-built hostile shapes of the acceptance criterion. Run in the ordinary suite, and under AddressSanitizer and UndefinedBehaviorSanitizer in a sanitizer build (the sub-document names the preset, adding one if none exists).
- **`tests/data/embedstore/ingest_test.cpp`** (`:171-190`): a folder with a readable PDF ingests it with a recording `pdftotext` stub on `PATH` left unlaunched; the unreadable one is skipped as `not a readable PDF`.
- **`tests/business/agentloop/attachments_test.cpp`** (`:319-351`): the two host-dependent cases become one unconditional case with page ranges and reader `"pdf"`, and one for an old index that says `"pdftotext"`.
- **`tests/data/logger/session_test.cpp`**, **`chat_history_test.cpp`**: an old session's `"pdftotext"` still round-trips.
- **`tests/presentation/cli/check_test.cpp`** (`:2005-2008`), **`embed`'s tests**: the row and the absent hint.
- **`harness.layering`, `harness.layer_context`, `cli.no_listen_symbols`**: green with the new module.
- **The differential run**: by hand, on the developer's machine, its numbers recorded (Acceptance criteria).
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| One item or split first? | `[default]` | Split first, four documents (Description → Split first): about 5,000 lines of parser over untrusted input, in four pieces that test alone. The index row and the overview gain the `split-first` mark in the grooming pass. |
| Flate: the zlib already linked, or Apogee's own inflater? | `[default]` | Apogee's own, in the `pdf` module. zlib is found on the machine and not pinned (Evidence 10), its one user is in Business above the reader, and the direction is Apogee's own code. Inflate is small and exactly specified (RFC 1951). `apogee update`'s unpacker moving onto it is [66k](small-libraries-first-party.md)'s or [66b](linux-ships-alone.md)'s call, not this item's. |
| Encryption primitives: mbedTLS's, or Apogee's own? | `[default]` | Apogee's own. RC4 has to be written regardless (Evidence 11), mbedTLS is linked only by the TLS modules and is itself bundled code to be replaced later, and Apogee already owns a SHA-256. These decrypt a document whose password is empty, so nothing secret depends on them being constant-time. |
| Encrypted documents: which are read? | `[default]` | Those that open with an empty user password, revisions 2–6. Anything needing a password or a public key is refused by name. No password prompt and no `--password` flag. |
| A document that opens freely but forbids copying text: read it? | `[default]` | Yes. The person holds the file and any viewer shows it to them; Apogee reads it on their own machine for their own use. `pdftotext` does the same by default (from general knowledge, checked in the differential run). |
| The full glyph-name list and Adobe's character-collection tables? | `[default]` | Not carried. Names come from the standard's own Annex D tables, the algorithmic `uniXXXX` forms and a small table Apogee types. The differential run counts the documents that miss because of this (rows D7, D9); if the count matters, a follow-on item decides how the data is obtained under [66h](the-no-external-dependencies-rule.md), since those tables are Adobe's published data under their own notice (from general knowledge). |
| Where does the parser live? | `[default]` | A new Data module `pdf` (Constraints → The layers). Inside `embedstore` it would bury 5,000 lines in a retrieval module; in Infrastructure it could not reach `contracts`. |
| The reader's recorded name? | `[default]` | New reads record `"pdf"`: the text is no longer poppler's, and a log should say what read the file. `"pdftotext"` in older sessions and indexes reads as before (ADR 0006). |
| The `check` row's name? | `[default]` | `pdf`, in Attachments, always `ok`. A row named after a program Apogee no longer uses would mislead. Recorded `check` documents in the apps' fixtures are recordings and are not rewritten here; [66j](the-exceptions-list.md) owns how `check` lists the outside programs that remain. |
| The limits' values? | `[default]` | The table under Constraints. The differential run reports any real document that hits one. |
| A PDF fetched by `fetch_url`? | `[default]` | Still refused (Evidence 2). Reading fetched PDFs is a separate decision about untrusted bytes from the network, a follow-on. |
| In-process, or the binary's own code as a child for crash isolation? | `[default]` | In-process: the limits and the sanitizer-run corpus are the protection. If the corpus finds a class of crash the design cannot bound, the fallback is the same reader run as a child of Apogee's own binary, decided in 66d3. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Every feature ships inside Apogee; PDFs are read in-process (SPEC.md → Background, revised 2026-12-05). **Still holds.** | the user |
| 2026-12-05 | Apogee is relicensed from MIT to GPLv3 so poppler can be linked; this item waits on 66a. **Reversed 2026-12-09.** | the user |
| 2026-12-05 | poppler over pdfium, for output parity with today's `pdftotext`. **Reversed 2026-12-09** with the decision it rested on. | the spike |
| 2026-12-05 | Placement: v0.2.6, CLI track 66, item 66d. **Still holds**; the gate is now 66h. | the user |
| 2026-12-09 | Re-targeted from v0.2.7 to v0.2.6, when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. | the user |
| 2026-12-09 | **Linking poppler is reversed.** Apogee stays MIT with no external dependencies, a hard rule from now on; the GPLv3 relicensing (66a) is cancelled. This document was rewritten on that day. | the user |
| 2026-12-09 | A permissively licensed third-party reader (pdfium) was considered and **not taken**: the direction is that everything in the executable becomes Apogee's own code, starting with the outside programs. | the user |
| 2026-12-09 | The method: written from the public PDF standard, checked against `pdftotext`'s output as an oracle; its source is never read or copied, and no binary reverse-engineering tool is used. | the user |
| 2026-12-09 | Scope is text with page breaks only: no rendering, images, forms or OCR. | the spike |

## Out of scope

- OCR of scanned PDFs (named as `no text layer`, never read).
- Rendering PDF pages to images for vision models.
- Layout-preserving output, table reconstruction, a full bidirectional algorithm, vertical-writing reordering.
- Password prompts; public-key encryption.
- Legacy CJK character maps and embedded-font-program parsing (checklist D7, D9), and `/ActualText` (D10): follow-ons if the differential run shows the need.
- Other document formats (Word, EPUB): still refused by name.
- `fetch_url` reading PDFs.
- Moving `apogee update`'s unpacker off zlib ([66k](small-libraries-first-party.md), [66b](linux-ships-alone.md)).
- Media ([66c](media-in-process.md)) and git ([66e](git-in-process.md)).

## Links

- **Blocked by:** [66h](the-no-external-dependencies-rule.md) · **Blocks:** —
- **Sibling:** [66c](media-in-process.md), [66e](git-in-process.md) (the same method: own code from public formats, the real program as an oracle), [66b](linux-ships-alone.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66i](dependency-sources-in-the-repo.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md).
- **Reverses:** the 2026-12-05 plan to link poppler under [66a](relicense-to-gplv3.md) (cancelled 2026-12-09).
