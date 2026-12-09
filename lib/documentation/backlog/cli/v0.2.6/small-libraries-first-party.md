# CLI-66k · The small libraries become Apogee's own

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | 🔒 Blocked on 66h |
| **Fix version** | v0.2.6 |
| **Component** | The eight small linked libraries and the Apogee code that calls them: argument parsing (`presentation/cli`), line editing (`presentation/views`), the terminal UI (`presentation/tui`), the `serve` listener (`presentation/httpserver`), YAML reading (`data/contracts`, `business/tasks`, `business/training`), JSON (every layer), JSON Schema (`business/agentloop`), QR codes (`presentation/cli`) |
| **Labels** | `one-executable` `no-external-dependencies` `first-party` `split-first` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66h](the-no-external-dependencies-rule.md) |
| **Blocks** | — |
| **Reporter** | the no-external-dependencies spike, 2026-12-09 (the user's request) |
| **Created** | 2026-12-09 |

---

## Summary

Eight small MIT and BSD libraries are linked into `apogee`: CLI11, replxx, yaml-cpp, nlohmann/json, json-schema-validator, cpp-httplib, qrcodegen and FTXUI. Under the rule of 2026-12-09 each is replaced by Apogee's own code, one sub-document per library. This item is **split first**: it holds the measurements, the order, what each replacement must keep byte-for-byte and the proof method, so the grooming pass can write the eight sub-documents without measuring again.

## Description

### User story

**As** the owner of Apogee, **I want** the argument parser, the line editor, the YAML reader, the JSON library, the schema validator, the HTTP listener, the QR encoder and the terminal UI to be Apogee's own code, **so that** everything small in the executable is mine, the build fetches eight fewer source trees, and nobody using Apogee sees any difference.

### Background

On 2026-12-09 the user set a hard rule: no external dependencies, Apogee stays MIT, and everything in the executable becomes Apogee's own code over time ([66h](the-no-external-dependencies-rule.md)). The work starts with the outside programs (66c, 66d, 66e) and the small linked libraries (this item). The big engines (llama.cpp, SQLite, tree-sitter and its grammars, mbedTLS, curl, CPython and its packages) stay bundled third-party code for now, each a future track.

These eight are permissively licensed, so **their source may be read** while writing a replacement. That is different from the GPL programs, whose source is never read. Nothing is copied without its notice: the default is a rewrite, and a piece that is copied keeps its copyright line as a third-party notice in 66h's notices.

None of this is user-visible. Every sub-item is a 🛠️ Task whose "done" is that the same suite passes, the same bytes are written, and one library is gone from the build.

Catch2 (Boost licence) is test tooling. It never ships and stays; its source moves into the repo under [66i](dependency-sources-in-the-repo.md).

### Evidence

Measured 2026-12-09, read-only, at `a480e0f7` (branch `v0.2.5`). Pins read from `lib/src/cli/cmake/ApogeeDependencies.cmake`; licences and library sizes from the fetched trees under `lib/src/cli/build/macos-arm64/_deps/<name>-src`; Apogee's use by `grep` over `lib/src/cli/source` (963 `.cpp`/`.h` files, 323,338 lines) and `lib/src/cli/tests` (490 files, 231,989 lines). Paths below are under `lib/src/cli/` unless they start with `lib/`. "Files" counts files that include the library's header; "lines" is `wc -l` over the library's own `include` and `src`. Nothing was built or run.

1. **The eight, side by side.**

   | Library | Pin (`ApogeeDependencies.cmake`) | Licence | Its own lines | Apogee source files | Apogee test files | Seam today |
   |---|---|---|---|---|---|---|
   | qrcodegen | commit `720f62bd…` with SHA-256, `:374-376` | MIT | 1,379 (`qrcodegen.cpp` + `.hpp`) | 1 | 0 | One call site |
   | json-schema-validator | `2.3.0`, `:299-301` | MIT | 3,410 | 1 | 0 | One file, guarded by a test |
   | replxx | `release-0.0.4`, `:263-265` | BSD 3-clause | 8,967 | 1 | 0 | One file behind an interface |
   | cpp-httplib | `v0.56.0`, `:320-322` | MIT | 22,875 (one header) | 1 | 0 | One file that translates to Apogee's own request and response types |
   | yaml-cpp | `0.8.0`, `:252-254` | MIT | 11,389 | 6 | 0 | None; six files, read path only |
   | FTXUI | commit `f921fad2…` (v7.0.3) with SHA-256, `:279-281` | MIT | 23,635 without its tests (34,358 with) | 12 | 0 | One module, held by the link policy |
   | CLI11 | `v2.4.2`, `:244-246` | BSD 3-clause | 11,725 | 62 | 21 | None; it is the command interface |
   | nlohmann/json | `v3.11.3`, `:236-238` | MIT | 25,378 (the 3.12.0 copy this Mac built against) | 290 include it, 356 name `nlohmann::` | 214 include it, 225 name it | None; used in every layer |

   Catch2 for comparison: `v3.7.1` (`:408-410`), Boost licence, 28,257 lines, 438 test files, no source file.

2. **qrcodegen: one call.** `source/presentation/cli/devices_cmd.cpp:9` includes it; `:122-123` calls `QrCode::encodeText(text, Ecc::MEDIUM)`; the loop under it reads `getSize()` and `getModule(x, y)` and draws half-block characters. The text encoded is a small JSON document (`:112-119`). The library is compiled as `apogee_qrcodegen` from one `.cpp` (`ApogeeDependencies.cmake:380`) and linked by `presentation/cli` alone (`source/presentation/CMakeLists.txt:477`). `tests/presentation/cli/devices_cmd_test.cpp:87` renders a code through `render_qr`.

3. **json-schema-validator: one file, already guarded.**
   - Only `source/business/agentloop/structured.cpp` includes it (`:3`) and it constructs a validator in three places (`:63`, `:72`, `:86`). The interface, `structured.h:39-43`, is Apogee's: `validate_against(schema, instance)` and `validate_schema(schema)`, each returning a list of `pointer: message` lines.
   - The ctest case `cli.one_validator` (`tests/CMakeLists.txt:791`, `tests/scripts/cmake/one_validator.cmake:46`) fails the build if any other file names the validator.
   - Draft: draft-07, with the library's built-in draft-07 meta-schema and its default string `format` checker (`structured.cpp:63-65`). Fifteen shipped `$schema` lines name draft-07; one names 2020-12.
   - Keywords in the schemas Apogee ships (a `grep` over the embedded asset sources, so approximate): `type` 303, `description` 208, `properties` 56, `required` 52, `additionalProperties` 41, `enum` 34, `items` 32, `title` 20, `pattern` 4, `maxItems` 4. No `$ref`, `oneOf`, `anyOf`, `allOf`, `if` or `format` was found in them.
   - **The shipped schemas are not the whole input.** A caller may pass their own schema (a flag, a driver line or a request body, up to 64 KB: `structured.h:58-60`), so the replacement must validate any draft-07 schema, not only the ten keywords above.
   - It sits on nlohmann/json: its interface takes `nlohmann::json` and a `nlohmann::json::json_pointer` (`structured.cpp:19`). Nlohmann cannot leave Apogee's code while this library is still linked.

4. **replxx: one file behind an interface.**
   - Only `source/presentation/views/line_reader.cpp` includes it (`:7`); the editor object is a private member (`:243`); `presentation/views` links it privately (`source/presentation/CMakeLists.txt:47`). Callers see `line_reader.h`, which names no replxx type.
   - Calls made: `input`, `set_prompt`, `bind_key` (7), `invoke` (2), `get_state`/`set_state`, `emulate_key_press`, `set_completion_callback`, `set_hint_callback`, `set_max_hint_rows`, `set_max_history_size`, `history_load`, `history_sync`, `history_add`.
   - Features used: in-line editing and recall; a history file per user (`line_reader.h:152-160`, set at `source/presentation/cli/chat_session.cpp:2353` and `analyze.cpp:912`); Tab completion through a callback; live suggestion rows drawn as replxx "hints" in grey (`line_reader.cpp:319-320`); custom bindings for Tab, Shift-Tab, Enter, Ctrl-C and Ctrl-Up/Down (`:269-376`); waking a blocked read from another thread (`:418`).
   - `tests/presentation/views/line_reader_test.cpp` has 19 cases.
   - Windows: replxx supplies the Windows console code. `source/infrastructure/platform/platform.h:460` already holds Apogee's own check for whether the console renders escape sequences.

5. **cpp-httplib: one file, server only.**
   - Only `source/presentation/httpserver/serve.cpp` includes it (`:3`). It translates each request into Apogee's `HttpRequest` (`:65-76`) and each `HttpResponse` back (`:80-102`); the other 87 files of `httpserver/` never see an httplib type.
   - Used: the server (`:444`); TLS through httplib's mbedTLS backend with an in-memory certificate and key (`:429-437`, compile definition at `source/presentation/CMakeLists.txt:238`); a streamed chunked response body, which is how server-sent events leave (`:91-92`); WebSocket with ping and missed-pong limits (`:240-256`); a custom task queue over httplib's thread pool (`:263-306`, `:453`); a pre-routing hook (`:225`); catch-all routes for five methods (`:473-477`); error, exception and log hooks (`:481-505`); a socket-option hook (`:514`); bind, listen and stop (`:520-578`, `:368-369`); a payload size limit (`:447`).
   - **Not used:** the HTTP client (Apogee's client is libcurl, `data/transport`), multipart parsing, compression (all switched off at `ApogeeDependencies.cmake:326-333`), OpenSSL.
   - It is the one object allowed to reference `listen` and `accept` (`tests/CMakeLists.txt:672-673`).

6. **yaml-cpp: six files, reading only.**
   - Includes: `source/data/contracts/config.cpp:5` (118 mentions), `config_migrate.cpp:5` (29), `config_yaml.cpp:5` (10), `review_skill.cpp:5` (9), `source/business/training/kit.cpp:5` (16), `source/business/tasks/recipe.cpp:5` (12). `config_edit.cpp` and `config_edit.h` mention `YAML::` in 8 lines without including the header (not examined further). Three targets link it privately (`source/data/CMakeLists.txt:80`, `source/business/CMakeLists.txt:284`, `:312`).
   - Surface: `YAML::Load` on a string (11), `YAML::Node` (144), `NodeType` (18), `YAML::Exception` (16), and on a node `IsDefined`, `IsNull`, `IsMap`, `IsSequence`, `IsScalar`, `Scalar()`, iteration, `size()`, `as<T>` for string, int, int64, double and bool (9 in all), `Mark()` for a line number (2), `Style()` (1).
   - **Nothing is emitted through it.** No `YAML::Emitter` or `Dump` call exists. Writing is Apogee's own: the line editor (`config_edit.cpp`, 4,697 lines) and `yaml_of_json` (`config_yaml.h:20-24`). The decision is recorded at `ApogeeDependencies.cmake:18-23`.
   - What is read: the legacy YAML config that the compatibility read still loads (new configs are JSONC, read by Apogee's own `jsonc.h`); task recipes and training kits in `.yaml`/`.yml` files (`recipe.cpp:120-129`, `kit.cpp:213`); the front matter of a review skill (`review_skill.cpp:208-212`). All four are files a person wrote, so the reader must accept what yaml-cpp accepts in them.

7. **FTXUI: one module.**
   - 12 files include it and 15 name `ftxui::`, all in `source/presentation/tui/` (28 files, 4,858 lines). Five of them are headers (`view_body.h`, `completion_menu.h`, `runner_view_state.h`, `shell_state.h`, `paint.h`); no file outside `tui/` includes any of the five.
   - The link policy lets only `apogee_presentation_tui` link it (`cmake/ApogeeLinkPolicy.cmake:212-214`; linked at `source/presentation/CMakeLists.txt:274`). No test file includes it.
   - Surface: the application loop (`App::FullscreenAlternateScreen`, `Loop`, `Post`, `PostEvent`, `Exit`, `ForceHandleCtrlC`, `TrackMouse`: `pump.cpp:87-154`); key events (Return, Escape, Tab and reverse Tab, the arrows, Home/End, PageUp/PageDown, Backspace, Delete, F-keys, Ctrl-A/C/D/E/G/U, a character, a custom event); components `Renderer` (5), `CatchEvent` (4), `Container::Tab` (1); layout and style elements `text` (63), `vbox` (15), `hbox` (13), `color` (about 21), `bold` (11), `flex` (6), `separator` (6), `window` (4), `yframe` (4), `dim` (4), `focus` (3), `inverted`, `size`, `filler`, `border`, `center`, `dbox`, `clear_under`, `underlined`, `italic`, `strikethrough`, `hyperlink`; nine named colours; one custom node (`paint.cpp:76-93`); `string_width` (7); `Terminal::Size` (`shell.cpp:318`); an off-screen render to a fixed-size screen (`shell.cpp:524-526`), which the frame tests use.
   - No mouse, no canvas, table, gauge, input box, menu or button component of FTXUI's.
   - The pin comment says the frame goldens pin what one version renders (`ApogeeDependencies.cmake:78-86`). `cli.no_listen_symbols` scans FTXUI's component library (`tests/CMakeLists.txt:734`).

8. **CLI11: the command interface itself.**
   - 62 source files, all in `source/presentation/cli/` (of 197 there), and 21 test files include `<CLI/CLI.hpp>`. `CLI::` appears 730 times in source and 60 in tests.
   - The command interface takes it by name: `virtual void bind(CLI::App& root, const RootContext& context)` (`source/presentation/cli/command.h:414`), and `presentation/cli` links it publicly (`source/presentation/CMakeLists.txt:475`).
   - Surface, by count in source: `add_option` 504, `add_subcommand` 216, `add_flag` 187, flag and option callbacks 20, subcommand callbacks 189, `->required()` 127, description and type-name setters 348, `->check`/`->transform` 46 with `IsMember` 26, `Range` 7, `ExistingFile` 2, `NonNegativeNumber` 2; `expected`/multi-option policies 69; `require_subcommand` 28; option groups and hidden groups 17 + 19; `needs`/`excludes` 8; `prefix_command` (`complete_protocol.cpp:693`); `set_help_flag` (6); one environment-variable option.
   - Errors: `CLI::RuntimeError` 150 times (how a command returns an exit code, `command.h:394`), `ValidationError` 12, and the exit path `app_->exit(e)` at `root.cpp:375`.
   - Help: a subclass of `CLI::Formatter` re-sorts two lists and removes one blank line (`root.cpp:59-106`), and the root help is a golden file (`tests/fixtures/cli/root_help.txt`, checked at `tests/CMakeLists.txt:749`).
   - Introspection of the built command tree (`get_subcommands`, `get_options`, names, descriptions, groups): `complete_protocol.cpp` (9), `root.cpp` (7), `remote_parity.cpp` (4), `acp_cmd.cpp` (4), `tui_parity.cpp` (2), `audit_scope.cpp` (2). Tab completion and the mode-parity checks read the tree this way.
   - **Not used:** CLI11's config-file reading, its version flag (`root.cpp:119-122` says why).

9. **nlohmann/json: everywhere.**
   - 290 source files include it (58 of them through `json_fwd.hpp`) and 356 name `nlohmann::` (3,704 times); 214 test files include it and 225 name it (3,529 times). 31 targets link it across all four layers (`source/infrastructure/CMakeLists.txt:44`; 9 lines in `data`, 15 in `business`, 6 in `presentation`), most of them publicly, so it is in their headers.
   - By module, source files that include it: `presentation/cli` 68, `presentation/httpserver` 41, `presentation/operations` 25, `data/backends` 22, `business/training` 21, `data/contracts` 16, then 25 more modules with 10 or fewer.
   - Features used, source files / occurrences: parsing a string, 125 / 226, of which 212 are the non-throwing form checked with `is_discarded` (95 files); `dump()` 109 / 159, of which `dump()` 106, `dump(2)` 46, and the "replace bad bytes" form 28 (`error_handler_t::replace`, 35 mentions, never `ignore`); `value(key, default)` 93 / 627; `contains` 114 / 253; `get<T>` 88 / 273; type tests (`is_object` and the rest) 162 / 780; `items()` 26 / 119; `json::array()`/`json::object()` 139 / 476; `ordered_json` 16 / 69 (plus 6 test files); hand-written `to_json`/`from_json` pairs, 42 definitions in 6 files; exceptions caught at 17 sites (`json::exception` 16, `parse_error` 1); a JSON pointer in 2 places (`business/agentloop/structured.cpp:19`, `presentation/cli/datasets.cpp:237`).
   - **Not found in use:** the SAX interface, parser callbacks, binary formats (CBOR, MessagePack, BSON, UBJSON), `flatten`, the serializer macros (`NLOHMANN_DEFINE_TYPE_…`), `adl_serializer` specialisations, comment-skipping in the parser. The `_json` literal appears 7 times in one test file. One test file matched a `patch`/`diff` search and was not examined.
   - An invariant already depends on its behaviour: a strict `dump()` throws on text that is not UTF-8, and machine mode's writer uses the replacing form (`lib/documentation/assistant/cli/CLAUDE.md` → "Text is UTF-8 where it enters, so no JSON dump can throw on it").
   - Apogee already owns a JSON-with-comments reader and in-place editor (`source/data/contracts/jsonc.h`), which returns `nlohmann::ordered_json` (`:65-68`).
   - **This Mac does not build against the pin.** The pin is `v3.11.3` with `FIND_PACKAGE_ARGS` (`ApogeeDependencies.cmake:236-241`), and the configure found Homebrew's 3.12.0 (`build/macos-arm64/CMakeCache.txt:1500`, `/opt/homebrew/share/cmake/nlohmann_json`), so no `nlohmann_json-src` was fetched. The spike's note is confirmed.

10. **What a staying engine still needs.** Searched: llama.cpp's `CMakeLists.txt`, `common/`, `vendor/`, `src/`, `ggml/`, `include/` and `tools/mtmd`, and the CMake files of mbedTLS, tree-sitter and SQLite.

    | Library | Needed by a staying engine? | What that means |
    |---|---|---|
    | nlohmann/json | **Yes.** llama.cpp carries its own copy (`vendor/nlohmann/json.hpp`, 3.12.0, 25,526 lines) and its chat layer is built on it: `common/json.h` and `common/json.cpp` wrap it and `common/CMakeLists.txt:137` links it publicly. Apogee links that chat layer (`source/data/CMakeLists.txt:299-304`). | **It cannot leave the executable while llama.cpp's chat layer stays.** 66k removes it from Apogee's own code only. It stays in the binary as part of llama.cpp, and stays in the notices. |
    | cpp-httplib | Partly. llama.cpp carries its own copy (`vendor/cpp-httplib`, 0.57.1) for its model downloader (`common/download.cpp`, `common/hf-cache.cpp`; `common/CMakeLists.txt:152`). Apogee already cuts it off the link line (`third_party/CMakeLists.txt:186-188`), and the comment at `:170-180` says a spike's link map showed none of it in the executable. | After 66k no httplib code is in the executable. Its source still sits inside llama.cpp's tree, which 66i brings into the repo. Whether llama.cpp still compiles that copy during the build was not checked. |
    | json-schema-validator, yaml-cpp, CLI11, replxx, FTXUI, qrcodegen | No mention found in any staying engine. | Each can be removed completely. |

    Apogee already keeps the two JSON copies apart: only `source/data/backends/llama_chat.cpp` sees llama.cpp's headers, behind an interface of strings and vectors, because the two copies share an include guard (`source/data/backends/llama_chat.h:22-29`). That seam stays and makes Apogee's own JSON type safe to introduce.

11. **What is pinned by tests and files today** (the "must not change" list each sub-document starts from). `tests/fixtures` holds 136 files: 25 `.json`, 21 `.jsonl`, 16 `.golden`, 4 `.yaml` and others. Named here because a library decides their bytes: `tests/fixtures/cli/root_help.txt` (CLI11's help layout); `tests/fixtures/config/*.yaml` with their `.json` pairs (what the YAML reader makes of a legacy config); the `.golden` session and pipeline transcripts under `tests/fixtures/cli`; the TUI's frame expectations in `tests/presentation/tui/` (5 files).

### Split first

The grooming produces eight documents, `66k1` to `66k8`, in this order: from the most isolated to the most pervasive, as the table in Evidence 1 measured. Each is 🛠️ Task, v0.2.6, Epic Track 66. Each is gated on the one before only where the table says so.

| Id | Title | Replaces | Gate | Why here |
|---|---|---|---|---|
| 66k1 | QR codes drawn by Apogee's own encoder | qrcodegen | 66h | One call, 1,379 lines, a public standard (ISO/IEC 18004). It also proves the method (differential test, then delete) on the smallest case. |
| 66k2 | JSON Schema checked by Apogee's own validator | json-schema-validator | 66h | One file, already guarded by `cli.one_validator`. It must go before JSON does, since the library is tied to nlohmann's types. |
| 66k3 | YAML read by Apogee's own reader | yaml-cpp | 66h | Six files, reading only, no emitting. |
| 66k4 | The chat line editor is Apogee's own | replxx | 66h | One file behind an interface. It builds the terminal input layer (raw mode, key decoding, cell widths, the Windows console) that 66k5 reuses. |
| 66k5 | The terminal UI is drawn by Apogee's own compositor | FTXUI | 66k4 | One module of 28 files. Larger than its file count: layout, a screen diff, and the event loop. |
| 66k6 | `apogee serve` listens through Apogee's own HTTP server | cpp-httplib | 66h | One file, but the only network-facing parser Apogee has: HTTP/1.1, TLS over mbedTLS, chunked streaming, WebSocket. Placed late for the review it needs, not for its reach. |
| 66k7 | Arguments parsed by Apogee's own parser | CLI11 | 66h | 62 source files and 21 test files; the command interface names it. |
| 66k8 | JSON is Apogee's own | nlohmann/json | 66k2, 66k3, 66k7 | 356 source files and 225 test files. Last, so the other seven are not rewritten twice, and after the libraries that hand it values. |

**What every sub-document carries**, taken from this item:

- The library's row and numbered evidence above, re-verified at its own date.
- **A seam first, where there is none** (yaml-cpp, CLI11, nlohmann/json): one Apogee header that the callers use, landed with the old library still behind it and no behaviour change. Then the replacement arrives behind that header. The four with a seam already (qrcodegen, json-schema-validator, replxx, cpp-httplib) skip this step, and FTXUI's module is its seam.
- **The proof:** the existing suite unchanged and green; plus a differential test that runs the old library and the new code on the same inputs and compares results, while both are linked; then the old library, its `FetchContent_Declare`, its link lines and the differential test's old half are deleted in the same item. The differential corpus is the fixtures, every shipped asset, and generated cases.
- **What must stay byte-for-byte**, per library:

  | Sub-item | Must not change |
  |---|---|
  | 66k1 | A code that scans to the same text at error-correction level Medium. Default: the same module matrix as qrcodegen for the test corpus, since both follow the standard's mask choice; if a case differs, the sub-item says why and proves the code scans. |
  | 66k2 | The verdict (conforms or not) for every schema and instance in the corpus, for any draft-07 schema; the `pointer: message` line shape and the pointer; a schema that is itself invalid is reported, not thrown. Message wording stays where a test quotes it. |
  | 66k3 | The value read from every YAML file a person may already have: legacy configs, recipes, kits, review-skill front matter (`tests/fixtures/config/*.yaml` and their `.json` pairs). Error messages keep the line number. Nothing is written through the reader. |
  | 66k4 | The history file: an existing one is read, and what is written stays readable by an older Apogee. Every key binding, the suggestion rows, the prompt, and the Ctrl-C and end-of-input results of `line_reader.h`. |
  | 66k5 | Every frame the TUI tests expect, cell for cell; every key; the alternate screen entered and left cleanly; no listening socket. |
  | 66k6 | Every response as a client sees it: status, headers, body, chunked framing, the WebSocket handshake and close codes, TLS with the same certificate inputs; one listener per port; the payload limit. The Mac app and every other client of `serve` are the oracle. |
  | 66k7 | Every flag, subcommand and positional accepted today; `--help` text (`tests/fixtures/cli/root_help.txt` and every subcommand's); error text and exit codes for bad arguments; what tab completion and the parity checks read from the command tree. |
  | 66k8 | Every JSON document Apogee writes: `--output-format json` and `stream-json`, machine-mode events, session files, ledgers, the model catalogue, request bodies to providers, MCP and ACP frames. That means key order (sorted for the plain type, insertion order for the ordered type), number text, string escaping, the layout of `dump(2)`, and U+FFFD under the replacing form. Every JSON document Apogee reads today still reads. |

- **The engine caveat** from Evidence 10, stated in 66k8 and 66k6: after 66k8 nlohmann/json is still in the executable inside llama.cpp, and still in the notices.
- **Read, do not copy.** The library's source may be read. If a piece is copied, the sub-document names it and adds its notice to 66h's notices; otherwise the library's notice is removed when the library is.

## Acceptance criteria

This item is done when it has been split. The criteria on the result are carried by the sub-documents.

- [ ] **Given** this document, **when** the grooming pass runs, **then** eight documents `66k1`–`66k8` exist in `v0.2.6/` in the order above, each with its evidence re-verified, its seam step (where the table calls for one), its byte-for-byte list and its differential test, and the index and overview list them under Track 66.
- [ ] **Given** any one sub-item shipped, **when** `apogee` is built, **then** that library's `FetchContent_Declare` and every link line for it are gone, no Apogee source or test file includes its header, and the full suite is green on all five targets with no test weakened.
- [ ] **Given** any one sub-item in progress, **when** its differential test runs, **then** the old library and the new code agree on the whole corpus, or each difference is listed in the sub-document as a decision.
- [ ] **Given** all eight shipped, **when** the notices are read, **then** CLI11, replxx, yaml-cpp, json-schema-validator, cpp-httplib (Apogee's pin), qrcodegen and FTXUI are absent, and nlohmann/json is listed only as part of llama.cpp.
- [ ] **Given** all eight shipped, **when** the installed binary of the previous release and the new one are run on the same config, session files and commands, **then** their outputs match byte for byte wherever the tables above say they must.

## Constraints

- **The rule and the licence** ([66h](the-no-external-dependencies-rule.md), the user's decisions of 2026-12-09). Apogee stays MIT. A replacement is written, not copied; a copied piece keeps its notice. No new dependency is added to remove an old one.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). Config files, session files, history files, flags and output documents written or accepted by an earlier release behave the same. This is why each sub-item has a byte-for-byte list.
- **Mode parity** ([ADR 0002](../../../adrs/cli/mode-parity.md)) and **tab completion** ([ADR](../../../adrs/cli/tab-completion.md)). Both are derived from the command tree CLI11 holds today; 66k7 keeps what they read, and their checks stay green unchanged.
- **Layers** ([ADR 0001](../../../adrs/cli/layer-enforcement.md), `cmake/modules.cmake`). Each replacement is a module in the lowest layer that uses it: JSON in Infrastructure (the `events` module there already links it); the terminal layer, the argument parser and the HTTP server in Presentation. `harness.layering` and `apogee_assert_link_policy()` stay green.
- **Interactive turns never open a listening socket** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → the invariant). Apogee's own HTTP server is the one object allowed to reference `listen` and `accept`, by name, as `serve.cpp` is today; the HTTP client is not rebuilt here.
- **Text is UTF-8 where it enters, so no JSON dump can throw on it** (CLAUDE.md → the invariant). 66k8 keeps both forms: the strict dump that refuses text that is not UTF-8, and the replacing dump machine mode's writer uses.
- **One config mutation path** (CLAUDE.md → the invariant). 66k3 is a reader only. Writes stay with the line editor and `jsonc::patch`.
- **Nothing third-party is edited in-tree** ([DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). llama.cpp's vendored nlohmann/json and cpp-httplib are left exactly as upstream ships them.
- **The one-validator guard stays** (`cli.one_validator`), re-pointed at Apogee's validator.
- **Every CI compiler builds without a warning of ours** (CLAUDE.md → Code Style). The replacements are Apogee's code, so they are held to it; the libraries were not.

## Technical approach

Paths under `lib/src/cli/`. This table is the map for the split; each sub-document owns its own file table.

| File | Change |
|---|---|
| `cmake/ApogeeDependencies.cmake` (`:236-342`, `:374-405`) | Each sub-item deletes its library's `FetchContent_Declare`, options and `apogee_make_available` entry, and its line in the header comment (`:17-86`). |
| `source/presentation/cli/devices_cmd.cpp` (`:9`, `:122-123`) | 66k1: calls Apogee's encoder. |
| `source/business/agentloop/structured.cpp` (`:3`, `:17-26`, `:63-90`) | 66k2: the validator behind `structured.h` becomes Apogee's. `tests/scripts/cmake/one_validator.cmake` is re-pointed. |
| `source/data/contracts/config.cpp`, `config_migrate.cpp`, `config_yaml.cpp`, `review_skill.cpp`, `source/business/training/kit.cpp`, `source/business/tasks/recipe.cpp` | 66k3: read through one Apogee YAML reader header instead of `yaml-cpp/yaml.h`. |
| `source/presentation/views/line_reader.cpp` | 66k4: the editor behind `line_reader.h` becomes Apogee's. |
| `source/presentation/tui/` (12 including files) and `cmake/ApogeeLinkPolicy.cmake` (`:212-214`) | 66k5: the compositor becomes Apogee's; the scoped-dependency rule for FTXUI is removed or re-pointed. |
| `source/presentation/httpserver/serve.cpp`, `source/presentation/CMakeLists.txt` (`:229-240`) | 66k6: the listener behind `HttpRequest`/`HttpResponse` becomes Apogee's, over the mbedTLS already linked. |
| `source/presentation/cli/command.h` (`:414`) and the 62 files that bind commands; `root.cpp` (`:59-122`, `:375`) | 66k7: `bind` takes Apogee's parser type. |
| Every module's `CMakeLists.txt` line linking `nlohmann_json::nlohmann_json` (31) and the 581 files that name it | 66k8: Apogee's JSON type. `source/data/backends/llama_chat.cpp` is untouched. |
| `tests/` | Each sub-item adds its differential test while both are linked, and removes the old half when the library goes. |

**Reference.**
- In-house precedents for writing a format reader instead of taking a library: `source/data/contracts/jsonc.h` (JSON with comments, edited in place) and `config_edit.cpp` (YAML text edited in place); for a seam around a library, `source/data/backends/llama_chat.h` and `source/presentation/views/line_reader.h`.
- External: the public standards (RFC 8259 for JSON, the YAML 1.2 specification, JSON Schema draft-07, RFC 9110/9112 for HTTP/1.1, RFC 6455 for WebSocket, ISO/IEC 18004 for QR codes) and the eight libraries' own source, which may be read.
- Statements above about what nlohmann/json or yaml-cpp does in a corner case (number text, escaping, duplicate keys, YAML's implicit typing) come from general knowledge of those libraries, not from a measurement. The differential test is what establishes each one.

**Docs when it ships:** each sub-item updates [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies and the module table, [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment, the notices 66h owns, and [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic, as today: no network, no real model.

- **The existing suite**, unchanged. A sub-item that has to edit an expectation says so in its Decision log.
- **A differential test per library** (new, removed with the library). Old and new on the same inputs: every fixture, every shipped schema, config template, recipe and kit, plus generated inputs (random JSON values and texts; argument vectors built from the real command tree; byte streams of key presses; HTTP requests including malformed ones).
- **For 66k6**, malformed and oversized requests against the new listener, since it faces the network.
- **`cli.one_validator`, `cli.no_listen_symbols`, `harness.layering`, the link policy and the root-help golden** stay green throughout.
- **Gate:** `lib/scripts/cicd.sh --test`, then `make -C lib/src/cli pr-ci`, for each sub-item.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| The order of the eight. | `[default]` | As in Split first: qrcodegen, json-schema-validator, yaml-cpp, replxx, FTXUI, cpp-httplib, CLI11, nlohmann/json. Most isolated first, JSON last. |
| Does a replacement land behind a seam first? | `[default]` | Yes where none exists (yaml-cpp, CLI11, nlohmann/json): one Apogee header first with the old library behind it, then the swap. The other five already have one. |
| Does Apogee's JSON keep nlohmann's API shape? | `[default]` | Yes: the same member names and call forms for the surface measured in Evidence 9 (parse with a discarded result, `dump` in its three forms, `value`, `contains`, `get<T>`, the type tests, `items`, `array`/`object`, a sorted and an ordered type, `to_json`/`from_json`, a pointer, one exception base). Nothing unused is built. The change across 581 files is then a rename, and can be reviewed as one. |
| Does Apogee's argument parser keep CLI11's call shape? | `[default]` | Yes, for the same reason: 730 call sites. Only the surface in Evidence 8. |
| Must 66k2 support all of draft-07? | `[default]` | Yes. Callers pass their own schemas. `format` keeps the checks the current default checker makes. |
| Does 66k3 read all of YAML 1.2? | `[default]` | No: what yaml-cpp 0.8.0 reads from the four kinds of file Apogee reads, proven by the differential test. Anything the reader refuses that yaml-cpp accepted is an error naming the line, and the sub-item lists each such construct. |
| Do 66k4 and 66k5 share one terminal layer? | `[default]` | Yes: one module for raw mode, key decoding, cell widths and the Windows console, built in 66k4, used by 66k5. |
| Error-message wording (JSON parse errors, YAML errors, validator messages, argument errors). | `[default]` | Kept wherever a test or a golden pins it. Elsewhere the position (line, column, pointer) is kept and the wording may be Apogee's own. Argument errors and help are kept exactly. |
| Where the notices for the removed libraries go. | `(consumed decision)` | [66h](the-no-external-dependencies-rule.md) owns the notices. |
| Where each library's source lives until its sub-item ships. | `(consumed decision)` | [66i](dependency-sources-in-the-repo.md): pinned in the repo, which also ends this Mac building against Homebrew's nlohmann/json. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-09 | Apogee stays MIT; no external dependencies, a hard rule from now on. | the user |
| 2026-12-09 | Everything in the executable becomes Apogee's own code over time. The small linked libraries start now; the big engines stay bundled for now, each a future track. | the user |
| 2026-12-09 | The small libraries are MIT/BSD, so their source may be read while writing replacements; nothing is copied without its notice. | the user |
| 2026-12-09 | Placement: v0.2.6, CLI track 66, item 66k, marked split first, gated on 66h. | the user |
| 2026-12-09 | Catch2 is test tooling and stays; it is in 66i's scope, not this item's. | the spike |
| 2026-12-09 | nlohmann/json is removed from Apogee's own code only: llama.cpp's chat layer needs its own vendored copy, so it stays in the executable until llama.cpp is replaced. | the spike |

## Out of scope

- Catch2.
- The big engines: llama.cpp (with everything under its `vendor/`: nlohmann/json, cpp-httplib, stb_image, miniaudio, subprocess.h), SQLite, tree-sitter and its grammars, mbedTLS, curl, zlib, CPython and its packages. Each is a future track.
- The HTTP client. It is libcurl and stays.
- TLS itself. 66k6 keeps using mbedTLS.
- New features in any of the eight areas. Each replacement does what Apogee uses today and nothing more.
- The outside programs (66c, 66d, 66e) and the exceptions list (66j).

## Links

- **Blocked by:** [66h](the-no-external-dependencies-rule.md) · **Blocks:** —
- **Sibling:** [66b](linux-ships-alone.md), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66i](dependency-sources-in-the-repo.md), [66j](the-exceptions-list.md).
- **Relates to:** [ADR 0001](../../../adrs/cli/layer-enforcement.md), [ADR 0002](../../../adrs/cli/mode-parity.md), [ADR 0006](../../../adrs/cli/backwards-compatibility.md), [tab completion](../../../adrs/cli/tab-completion.md).
- **Follows from:** the no-external-dependencies spike, 2026-12-09. **Replaces (with 66h):** [66a](relicense-to-gplv3.md), cancelled 2026-12-09.
