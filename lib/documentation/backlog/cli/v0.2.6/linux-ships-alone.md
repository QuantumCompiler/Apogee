# CLI-66b · Linux ships alone too

| Field | Value |
|---|---|
| **Type** | 🛠️ Task |
| **Project** | CLI |
| **Status** | 🔒 Blocked |
| **Fix version** | v0.2.6 |
| **Component** | The Linux build: curl and zlib fetched and linked statically, the C++ runtime static, the HTTP transport's certificate bundle, and a packaging check on the Linux archives |
| **Labels** | `one-executable` `linux` `tls` `release-packaging` |
| **Epic** | Track 66 · one executable |
| **Blocked by** | [66i](dependency-sources-in-the-repo.md) |
| **Blocks** | — |
| **Reporter** | the one-executable spike, 2026-12-05 (the user's request) |
| **Created** | 2026-12-05 |

---

## Summary

On Windows and macOS the `apogee` binary already ships alone. On Linux it loads libcurl (and through it a TLS library), zlib and libstdc++ from the system, so an install needs `libcurl4` and `zlib1g` present (the spike's wall **W1**). This item builds curl from source, statically, over the mbedTLS already in the binary, reading the system's certificate bundle. It also links zlib and the C++ runtime statically, and adds a packaging check that the Linux binary needs nothing beyond glibc and its loader.

## Description

### User story

**As** someone installing Apogee on a Linux machine, **I want** the one file in the release archive to run with nothing else installed beyond the C library, **so that** a minimal image, a container or a fresh server runs Apogee without a package manager step and without a distribution's curl deciding how Apogee speaks HTTPS.

### Background

On 2026-08-25 the project decided that libcurl is "found on the system, never fetched, so it uses the platform's own TLS stack and trust store" ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment, `:30`). The reasons: an administrator's certificate policy applies, and revocations arrive without an Apogee release. Windows already departs from it in form: the build links MSYS2's `curl-winssl` statically, though over Schannel, the OS's own stack.

The user's call of 2026-12-05 revises it **for Linux only**. curl links statically over the mbedTLS 3.6.8 already in the binary (fetched for `apogee serve`'s TLS, 59a), and reads **the system's certificate bundle**, so the trust store is still the administrator's. macOS keeps the system's curl (part of macOS) and Windows its static Schannel curl. Recorded in [SPEC.md](../../../assistant/cli/SPEC.md) → Background, the revision dated 2026-12-05.

glibc and the dynamic loader stay dynamic. Static glibc breaks name resolution through NSS (`getaddrinfo` against `/etc/nsswitch.conf`) and is not a supported way to ship. Every Linux has them, so "nothing beyond glibc/ld-linux" is the bar.

### Evidence

Measured, not guessed (2026-12-05, sandboxed probe): the macOS build `apogee 0.2.4 (4a36f5de, 2026-12-05)` read with `otool -L`, and the CMake dependency setup read at `4a36f5de`. **The Linux shape is inferred from the CMake and CI, not measured on a Linux build.**

1. **W1: Linux loads curl, zlib and the C++ runtime from the system.**
   - `find_package(CURL REQUIRED)` at `lib/src/cli/cmake/ApogeeDependencies.cmake:140` and `find_package(ZLIB REQUIRED)` at `:153`. Only MinGW pins either one static (`:136-139`, `:154-176`). The comment at `:147-149` names "the system's on Linux (zlib1g, beside libcurl4)".
   - The Linux presets (`lib/src/cli/CMakePresets.json:33-41`) only inherit `base`. Unlike `windows-mingw` (`:49`, `"CMAKE_EXE_LINKER_FLAGS": "-static"`), they set no static runtime.
   - CI installs `libcurl4-openssl-dev zlib1g-dev` on `ubuntu-24.04` and `ubuntu-24.04-arm` (`.github/workflows/ci.yml:459-461`, `:545-547`), as does the local container (`lib/scripts/linux-ci.Dockerfile:6-10`). So the Linux binary links libcurl's OpenSSL flavour and its closure (OpenSSL, nghttp2, libidn2, libpsl, brotli, zstd, …) dynamically.
2. **What already ships alone.**
   - `lib/src/cli/CMakeLists.txt:98`: `BUILD_SHARED_LIBS OFF … "Apogee links everything statically; the executable ships alone"`.
   - Windows links `-static`, refusing a DLL import library for zlib at configure (`ApogeeDependencies.cmake:154-176`).
   - macOS links only parts of macOS (`otool -L`: `/usr/lib/libz.1.dylib`, `/usr/lib/libcurl.4.dylib`, libc++, libSystem, libobjc and system frameworks).
   - llama.cpp builds with `GGML_OPENMP OFF` (`third_party/CMakeLists.txt:107`, `:115`), so there is no libgomp to carry.
3. **mbedTLS is already in the binary**, static, at 3.6.8 with its SHA-256 (`ApogeeDependencies.cmake:345-368`). Its user config compiles the socket module out (`cmake/mbedtls_user_config.h`, `#undef MBEDTLS_NET_C`). curl's mbedTLS backend does its own socket I/O through `mbedtls_ssl_set_bio`, as httplib's does, so that stays as it is.
4. **The listen gate will scan curl.**
   - `cli.no_listen_symbols` scans every library *this build produces* for `listen`/`accept` (`tests/CMakeLists.txt:694-698`).
   - It skips imported system libraries only because "libcurl legitimately calls accept() for FTP" (`tests/scripts/cmake/no_listen_symbols.cmake:43`).
   - A curl built here is scanned, so it must be built without the protocols that listen (FTP's active mode). It must never be allow-listed.
5. **How the transport uses curl today.** `data/transport/http_client.cpp:246-258`: `CURLOPT_SSL_VERIFYPEER 1`, `CURLOPT_SSL_VERIFYHOST 2`, `CURLOPT_ACCEPT_ENCODING ""` (every encoding the curl was built with), no `CURLOPT_HTTP_VERSION`, no `CURLOPT_CAINFO`. `curl_global_init(CURL_GLOBAL_DEFAULT)` is at `:163`. The header's comment (`http_client.h:142-147`) says curl is "built against Secure Transport on macOS, OpenSSL on Linux, and Schannel on Windows", which this item makes untrue for Linux.
6. **zlib has two users.** curl, and `apogee update`'s archive inflater (`business/releases/unpack.cpp`, 64a). Both take the one zlib.

## Acceptance criteria

- [ ] **Given** a `linux-x64` or `linux-arm64` release build, **when** `readelf -d` reads the packaged binary, **then** its `NEEDED` entries are only glibc's (`libc.so.6`, `libm.so.6`, and where the toolchain still names them `libpthread.so.0`, `libdl.so.2`, `librt.so.1`) and its interpreter is `ld-linux-*`. `package.sh` fails the archive otherwise, naming the extra library.
- [ ] **Given** that binary in a container with no `libcurl4`, `zlib1g` or `libstdc++6` installed (a bare `debian:stable-slim` or equivalent, its `ca-certificates` present), **when** `apogee version`, `apogee check --fix` and `apogee check` run, **then** each starts and exits 0.
- [ ] **Given** a Linux host whose bundle is at any of the standard paths (Debian/Ubuntu `/etc/ssl/certs/ca-certificates.crt`, Fedora/RHEL `/etc/pki/tls/certs/ca-bundle.crt`, openSUSE `/etc/ssl/ca-bundle.pem`, Alpine `/etc/ssl/cert.pem`), **when** Apogee makes an HTTPS request, **then** it verifies the peer against that bundle. `SSL_CERT_FILE` or `SSL_CERT_DIR` set in the environment overrides the search.
- [ ] **Given** a Linux host with no certificate bundle at any standard path and no override, **when** an HTTPS request is made, **then** it fails with a message naming the paths searched and the override, and `apogee check` has a row saying the same. Verification is never turned off.
- [ ] **Given** a server presenting a certificate not in the bundle (a self-signed fixture), **when** the transport requests it, **then** the request fails as a TLS failure, as it does today.
- [ ] **Given** the build, **when** `cli.no_listen_symbols` runs, **then** it passes with curl's and zlib's archives scanned and no allow-list entry added.
- [ ] **Given** macOS and Windows builds, **when** they are built, **then** nothing changes: the system curl on macOS, static Schannel curl on Windows, and the same configure output for both.
- [ ] `apogee licenses` (66h's) on Linux lists curl and zlib. The full suite is green on all five targets.

## Constraints

- **The trust store stays the administrator's.** No CA list ships in the binary or the archive. The bundle is read from the system at run time, so a revocation or a corporate root arrives without an Apogee release, which was the reason for the 2026-08-25 decision. This item changes the TLS library, not where trust comes from.
- **Linux only** (the user's call, 2026-12-05). macOS keeps the system curl and Windows its static Schannel curl. The CMake branch is `if(CMAKE_SYSTEM_NAME STREQUAL "Linux")`, never "not Apple and not MinGW".
- **Interactive turns never open a listening socket** ([CLAUDE.md](../../../assistant/cli/CLAUDE.md) → the invariant; `cli.no_listen_symbols`). curl is configured so no object of it references `listen` or `accept`. An allow-list entry is never the fix.
- **Pinned and fetched like everything else** ([DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Adding a dependency). curl and zlib are each a release archive with its SHA-256 through `apogee_make_available`, never a branch and never edited in-tree.
- **Every CI compiler builds without a warning of ours** (CLAUDE.md → Code Style). Third-party code compiles quietly through `SYSTEM`.
- **Older versions keep working** ([ADR 0006](../../../adrs/cli/backwards-compatibility.md)). The archive's layout and file names are unchanged; `install.sh` and `apogee update` see the same archive.

## Technical approach

Paths under `lib/src/cli/`.

| File | Change |
|---|---|
| `cmake/ApogeeDependencies.cmake` (`:120-176`) | On Linux: zlib fetched (release archive and SHA-256), static, made `ZLIB::ZLIB`, ahead of curl. curl fetched (release archive and SHA-256) with `BUILD_SHARED_LIBS OFF`, `BUILD_CURL_EXE OFF`, `CURL_USE_MBEDTLS ON` against the in-tree mbedTLS targets, `CURL_USE_OPENSSL OFF`, `HTTP_ONLY ON` (no FTP, so nothing listens), `CURL_USE_LIBPSL OFF`, `USE_LIBIDN2 OFF`, `CURL_USE_LIBSSH2 OFF`, `CURL_BROTLI OFF`, `CURL_ZSTD OFF`, `USE_NGHTTP2` per the open question, `CURL_ZLIB ON`, and `CURL_CA_BUNDLE`/`CURL_CA_PATH` set to none so no build-host path is baked in. It is made available as `CURL::libcurl`, so no consumer changes. macOS and MinGW keep the `find_package` path untouched. The block's comment records the 2026-12-05 revision. |
| `cmake/mbedtls_user_config.h` | Unchanged unless curl needs a client feature it compiles out; the build says so. `MBEDTLS_NET_C` stays undefined. |
| `CMakePresets.json` (`:33-41`) | The Linux presets add `-static-libstdc++ -static-libgcc` to `CMAKE_EXE_LINKER_FLAGS` (or `linux-*` inherit a hidden `linux-static` preset holding them). |
| `source/data/transport/ca_bundle.h/.cpp` (new) | `resolve_ca_bundle()`: `SSL_CERT_FILE`, then `SSL_CERT_DIR`, then the standard paths in order. The first readable one wins. An empty answer carries the paths searched. Compiled on Linux only; elsewhere it answers "the platform's". |
| `source/data/transport/http_client.cpp` (`:246-258`), `http_client.h` (`:142-147`) | On Linux, `CURLOPT_CAINFO` or `CURLOPT_CAPATH` from `resolve_ca_bundle()`, resolved once per process. No bundle is a transport error naming the paths. The header comment is rewritten: Secure Transport on macOS, mbedTLS over the system bundle on Linux, Schannel on Windows. |
| `source/presentation/cli/check.cpp` | A Linux-only row naming the certificate bundle found (or the paths searched and the override). |
| `../../scripts/package.sh` (after `:96-101`) | For `linux-*`: `readelf -d` of the staged binary, and the archive refused if any `NEEDED` entry is outside glibc's set. The interpreter is checked as `ld-linux-*`. |
| `../../../.github/workflows/ci.yml` (`:459-461`, `:545-547`), `../../scripts/linux-ci.Dockerfile` | `libcurl4-openssl-dev` and `zlib1g-dev` leave the Linux build's installs. Only the toolchain and `ca-certificates` stay (for the tests that reach a local TLS fixture). |
| `tests/CMakeLists.txt` | A `cli.linux_runs_alone` case on Linux: the `readelf` check over the built binary, so it runs in `cicd.sh --test` as well as packaging. |

**Reference.**
- In-house precedents: Windows' static curl and its import-library refusal (`ApogeeDependencies.cmake:154-176`); mbedTLS's own fetch (`:345-368`); `package.sh`'s run-the-binary proof (`:90-101`).
- External: curl's `CURL_USE_MBEDTLS` backend; the OpenSSL-convention environment variables `SSL_CERT_FILE`/`SSL_CERT_DIR`, which Go and Python's `ssl` also read.
- The deliberate divergence from the 2026-08-25 decision is the TLS library on Linux; the trust store is kept.

**Docs when it ships:**
- [CLAUDE.md](../../../assistant/cli/CLAUDE.md) `:30`: libcurl "found on the system" gains the dated Linux revision.
- [DEVELOPER.md](../../../assistant/cli/DEVELOPER.md) → Dependencies: the HTTP client and Archive inflate rows per platform; Linux build prerequisites lose libcurl and zlib.
- The install docs: Linux needs nothing installed.
- [MILESTONES.md](../../../assistant/cli/MILESTONES.md).

## Testing

Hermetic: no network. TLS is tested against a loopback fixture with its own CA written in the test.

- **`tests/data/transport/ca_bundle_test.cpp`** (new): resolution order over a temporary root (the environment override, then each standard path); none found names every path searched; an unreadable file is skipped.
- **`tests/data/transport/http_client_test.cpp`**: on Linux, a request to a loopback TLS server whose CA is in a temporary bundle succeeds through `SSL_CERT_FILE`; the same server without its CA fails as a TLS error; with no bundle, the message names the paths. The fixture server uses the in-tree mbedTLS through httplib, as `serve`'s TLS tests do.
- **`tests/presentation/cli/check_test.cpp`**: the Linux row in both states.
- **`cli.no_listen_symbols`**: green with curl and zlib scanned.
- **`cli.linux_runs_alone`** (new, Linux): `readelf -d` of the built binary lists only glibc's libraries.
- **`package.sh`** on `linux-x64` and `linux-arm64` in CI: the `NEEDED` check, then the existing run proof.
- **Gate:** `lib/scripts/cicd.sh --test` on a Linux host (or `make pr-ci`'s colima container), then `make -C lib/src/cli pr-ci`.

## Open questions

No **[user]** call blocks this item.

| Question | Status | Answer |
|---|---|---|
| HTTP/2: build nghttp2 in too? | `[default]` | No, HTTP/1.1 only on Linux. The transport sets no HTTP version (`http_client.cpp`), the cloud APIs and their streams all serve HTTP/1.1, and nghttp2 is another pin to carry. A later item can add it if a provider needs it. |
| Which response encodings? | `[default]` | gzip and deflate (zlib) only. `CURLOPT_ACCEPT_ENCODING ""` advertises what the build has, so dropping brotli and zstd changes only what the server may pick. |
| The override's name: `SSL_CERT_FILE`/`SSL_CERT_DIR`, an `APOGEE_` variable, or a config key? | `[default]` | `SSL_CERT_FILE`/`SSL_CERT_DIR`, the convention OpenSSL-linked programs on Linux already honour. An administrator who set them for the system gets the same behaviour from Apogee. No config key. |
| Is the bundle read once or per request? | `[default]` | Once per process, the first time a transport is made. |
| A bundle with certificates mbedTLS cannot parse? | `[default]` | Parsed certificates are kept and unparseable ones skipped; the bundle fails only if none parse. The build's test proves curl's mbedTLS backend behaves this way on the pinned versions, and records it if not. |

## Decision log

| Date | Decision | Whose call |
|---|---|---|
| 2026-12-05 | Every feature ships inside Apogee; the spike's W1 (Linux's system curl, zlib and C++ runtime) is in scope. | the user |
| 2026-12-05 | Linux TLS: Linux only, curl links statically over the mbedTLS already in the binary and reads the system's certificate bundle; revises CLAUDE.md `:30`'s 2026-08-25 "platform's own TLS stack" decision for Linux; macOS keeps the system curl, Windows its static Schannel curl. Recorded in SPEC.md → Background (revised 2026-12-05). | the user |
| 2026-12-05 | Placement: v0.2.6, CLI track 66, item 66b, gated on nothing (curl, zlib and mbedTLS are not GPL). | the user |
| 2026-12-05 | glibc and its loader stay dynamic: static glibc breaks NSS name resolution, and every Linux has them. | the spike |
| 2026-12-09 | **Re-targeted from v0.2.7 to v0.2.6** (the user's call), when track 61 moved from v0.2.6 to v0.2.5 and the Apple platforms from v0.2.5 to v0.3.0. The id and the gates are unchanged. | the user |
| 2026-12-09 | **Kept, and gated on [66i](dependency-sources-in-the-repo.md)** (the no-external-dependencies spike). Apogee stays MIT; curl (an MIT-style licence), zlib and mbedTLS (Apache-2.0) all fit the rule's licence allowlist. The build fetches nothing from the network from now on, so curl's and zlib's sources are pinned in the repository the way 66i sets out, never fetched; wherever this document says "fetched", read "in the repository". Their notices are [66h](the-no-external-dependencies-rule.md)'s. Replacing curl and mbedTLS with Apogee's own code is a future track, not this item. | the user |

## Out of scope

- The glibc version floor (the binary needs a glibc at least as new as the CI runner's). It is unchanged by this item.
- A musl or fully static Linux build.
- macOS's and Windows' curl.
- Media, PDFs, git and Python on Linux (66c–66g).

## Links

- **Blocked by:** [66i](dependency-sources-in-the-repo.md) · **Blocks:** —
- **Sibling:** [66h](the-no-external-dependencies-rule.md) (its notices list curl and zlib on Linux), [66c](media-in-process.md), [66d](pdfs-in-process.md), [66e](git-in-process.md), [66f](bundled-python-runtime.md), [66g](bundled-python-packages.md), [66j](the-exceptions-list.md), [66k](small-libraries-first-party.md). Cancelled: [66a](relicense-to-gplv3.md).
- **Revises:** [CLAUDE.md](../../../assistant/cli/CLAUDE.md) → Stack & environment, libcurl "found on the system, never fetched" (2026-08-25), for Linux.
