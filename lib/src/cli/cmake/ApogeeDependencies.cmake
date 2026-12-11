# Dependency acquisition for Apogee.
#
# Strategy, decided 2026-08-24: FetchContent, with FIND_PACKAGE_ARGS on every
# declaration so a system-installed copy is preferred and the network fetch is
# only the fallback. That keeps offline and packaged builds working without a
# second dependency mechanism.
#
# Adding a dependency:
#   1. Declare it here with a PINNED GIT_TAG (never a branch) + FIND_PACKAGE_ARGS.
#   2. apogee_make_available it here (below) -- never FetchContent_MakeAvailable
#      directly, or it builds with its warnings on and its own policy floor.
#   3. target_link_libraries against it in the consuming target's CMakeLists.
#   4. Record the pick in DEVELOPER.md -> Dependencies.
#
# The standardized picks (decided once, project-wide -- downstream work consumes
# these rather than reopening them):
#   JSON        nlohmann/json   -- wired below
#   YAML        yaml-cpp        -- wired below. READ PATH ONLY: the config
#                                  engine never serializes through it, because
#                                  marshaling a struct back to YAML strips
#                                  comments and reorders keys. Writes go
#                                  through the text-surgery helpers in
#                                  contracts/config_edit.h. See config-engine.
#   CLI parsing CLI11           -- wired below
#   Line editing replxx         -- wired below. Used ONLY by the chat REPL's
#                                  interactive path; a non-TTY run never
#                                  constructs it. GNU readline was ruled out on
#                                  licence grounds (GPL).
#   JSON Schema json-schema-validator -- wired below (arrived with analyze-agents).
#                                  Draft-07 validation of structured agent
#                                  output; sits on nlohmann/json.
#   Tests       Catch2 v3       -- wired below (only when APOGEE_BUILD_TESTS)
#   HTTP client libcurl         -- wired below (arrived with anthropic-backend).
#                                  Found, never fetched: curl is a system
#                                  library everywhere Apogee ships, and it is
#                                  built against the platform's own TLS stack
#                                  (Secure Transport / OpenSSL / Schannel),
#                                  which is what makes the system trust store
#                                  work without a bundled CA list.
#   HTTP server cpp-httplib     -- wired below (arrived with serve-public-plane).
#                                  Header-only, FETCHED NEVER FOUND: a system
#                                  copy is a compiled library built with
#                                  whatever TLS and compression options its
#                                  packager chose, and `apogee serve` must not
#                                  gain a TLS stack on one machine and not
#                                  another. Every optional feature is switched
#                                  off explicitly, so the binary's dependency
#                                  set is the same on all five targets. Plain
#                                  HTTP only until 59a (2026-11-29): a
#                                  deployment terminated TLS in front of it.
#                                  Revised then, for the person's own paired
#                                  devices (SPEC Core surfaces 4): a
#                                  non-loopback bind speaks TLS by default,
#                                  through httplib's mbedTLS backend and the
#                                  one mbedTLS below -- the same TLS stack on
#                                  all five targets -- and `--tls off` keeps
#                                  the old shape for a proxy in front.
#   TLS         mbedTLS 3.6 LTS -- wired below (arrived with paired devices,
#                                  59a). FETCHED NEVER FOUND, the release
#                                  archive at an exact tag with its hash, for
#                                  the reason httplib is: a system copy is
#                                  built with whatever its packager enabled,
#                                  and its socket module (MBEDTLS_NET_C, whose
#                                  net_sockets.c calls listen and accept) must
#                                  be compiled out, never allow-listed --
#                                  cmake/mbedtls_user_config.h. Linked by the
#                                  `tls` module and serve.cpp's httplib alone.
#   QR code     Nayuki's QR Code generator -- wired below (59a): its C++
#                                  version's one file, MIT, at an exact commit
#                                  with its hash, linked by the `cli` module
#                                  alone for `devices pair`'s terminal QR.
#   Code parsing tree-sitter    -- third_party/tree-sitter/ (arrived with the
#                                  code graph, 27k). The runtime and each
#                                  grammar fetched at its own exact commit and
#                                  compiled as plain C there: FETCHED NEVER
#                                  FOUND, since the graph's goldens pin the
#                                  tree a grammar of one version produces.
#   Full-screen TUI FTXUI      -- wired below (arrived with the TUI shell,
#                                  32b). The shell's compositor, linked by the
#                                  `tui` module alone (the link policy holds
#                                  it). FETCHED NEVER FOUND, at an exact commit
#                                  with its hash, as tree-sitter is: the
#                                  shell's headless frame goldens pin what one
#                                  version renders, and a system copy of another
#                                  -- v6 named its loop's class differently --
#                                  would build a different screen.

include(FetchContent)

set(FETCHCONTENT_QUIET OFF)

# Every dependency this project compiles is made available through here, for
# two reasons that both belong to the dependency rather than to Apogee:
#
#   A policy floor of 3.10. CMake warns on every cmake_minimum_required below
#   3.10 ("Compatibility with CMake < 3.10 will be removed from a future
#   version") -- CLI11 2.4.2, replxx 0.0.4 and yaml-cpp 0.8.0 all ask for less
#   -- and since 4.0 refuses anything below 3.5 outright, which is how yaml-cpp
#   first broke the configure. CMAKE_POLICY_VERSION_MINIMUM is CMake's own
#   remedy: the subproject configures as if it had asked for 3.10, so the
#   warning goes AND the future removal cannot break the build. Raised for the
#   call only, then restored, so Apogee's own policy settings are untouched.
#
#   Warnings off, through apogee_quiet_third_party (ApogeeWarnings.cmake).
#
# A macro, not a function: FetchContent_MakeAvailable publishes
# <name>_SOURCE_DIR in the calling scope, and later code reads it.
macro(apogee_make_available)
    set(_apogee_saved_policy_minimum "${CMAKE_POLICY_VERSION_MINIMUM}")
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
    FetchContent_MakeAvailable(${ARGN})
    set(CMAKE_POLICY_VERSION_MINIMUM "${_apogee_saved_policy_minimum}")
    foreach(_apogee_dependency IN ITEMS ${ARGN})
        string(TOLOWER "${_apogee_dependency}" _apogee_dependency)
        # Unset when find_package satisfied it: a system copy is already built.
        if(${_apogee_dependency}_SOURCE_DIR)
            apogee_quiet_third_party("${${_apogee_dependency}_SOURCE_DIR}")
        endif()
    endforeach()
endmacro()

# libcurl: found on the system, never fetched.
#
# Building curl from source would mean choosing and building a TLS stack too,
# and the whole point of the platform-trust-store decision (2026-08-25) is to
# use the one the OS already manages -- an administrator's cert policy applies,
# and revocations arrive without an Apogee release. Every target ships curl:
# macOS and Linux have it, and Windows has had it in-box since 1803 -- though
# the in-box copy is the tool alone, so a Windows BUILD takes MSYS2's
# `curl-winssl` package (curl on Schannel, the OS trust store) and links it
# statically, which is what lets the executable ship by itself.
#
# zlib on MinGW is pinned to its static archive first (below), because the
# first search for zlib -- curl's own CURLConfig.cmake may make it -- caches
# its answer for every later one.
if(MINGW)
    set(ZLIB_USE_STATIC_LIBS ON)
    find_library(ZLIB_LIBRARY NAMES libz.a libzs.a)
endif()
find_package(CURL REQUIRED)

# zlib: found, never fetched -- the inflater libcurl already links (64a).
#
# `apogee update` unpacks a release archive in the binary -- the `.tar.gz`'s
# gzip stream and a `.zip`'s deflated entry -- and takes the zlib curl itself
# is built against on every target rather than a library of its own: the
# SDK's on macOS, the system's on Linux (zlib1g, beside libcurl4), and on
# MSYS2 the zlib package curl-winssl depends on. On MinGW it is taken static,
# as curl is, so the executable still ships alone. Setting ZLIB_USE_STATIC_LIBS
# here, after curl, was not enough: the v0.2.2 pull request's build
# (2026-11-29) found `ucrt64/lib/libz.dll.a`, the DLL's import library, and
# its apogee.exe needed zlib1.dll to start, so packaging could not run it.
find_package(ZLIB REQUIRED)
if(MINGW)
    # Whichever search made ZLIB::ZLIB, an import library in it is refused
    # here rather than shipped.
    set(_apogee_zlib_files ${ZLIB_LIBRARIES})
    foreach(_apogee_zlib_property IMPORTED_LOCATION IMPORTED_LOCATION_RELEASE
                                  IMPORTED_LOCATION_DEBUG)
        get_target_property(_apogee_zlib_file ZLIB::ZLIB ${_apogee_zlib_property})
        if(_apogee_zlib_file)
            list(APPEND _apogee_zlib_files "${_apogee_zlib_file}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _apogee_zlib_files)
    foreach(_apogee_zlib_file IN LISTS _apogee_zlib_files)
        if(_apogee_zlib_file MATCHES "\\.dll\\.a$")
            message(FATAL_ERROR
                "zlib resolved to ${_apogee_zlib_file}, a DLL's import library: apogee.exe "
                "would need zlib1.dll to start. Install the static archive (MSYS2's zlib "
                "package holds libz.a), configure a fresh build directory, or pass "
                "-DZLIB_LIBRARY=<path to libz.a>.")
        endif()
    endforeach()
    message(STATUS "Apogee: zlib on MinGW links ${_apogee_zlib_files}")
endif()

# The adjustments below set properties on curl's imported target, and
# CURL::libcurl is not always that target: curl's own CURLConfig.cmake (a curl
# built with CMake, which some packagers ship) makes it an ALIAS of
# CURL::libcurl_static or CURL::libcurl_shared, and an alias cannot carry
# properties. Resolve it once, here.
set(_apogee_curl_target CURL::libcurl)
if(TARGET CURL::libcurl)
    get_target_property(_apogee_curl_aliased CURL::libcurl ALIASED_TARGET)
    if(_apogee_curl_aliased)
        set(_apogee_curl_target "${_apogee_curl_aliased}")
    endif()
endif()

# A static libcurl drags its own dependencies behind it (on MSYS2: zlib,
# brotli, zstd, nghttp2, libpsl, libidn2, libssh2, and the Win32 libraries
# Schannel and Winsock live in), and FindCURL's imported target names only the
# library itself -- it fills the transitive list from pkg-config's SHARED
# answer, and on the MinGW side adds nothing at all. The `--static` answer is
# the closure, so read that one and put it on the target.
if(MINGW AND CURL_USE_STATIC_LIBS AND TARGET CURL::libcurl)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(APOGEE_CURL_PC REQUIRED libcurl)
    set_target_properties(${_apogee_curl_target} PROPERTIES
        INTERFACE_LINK_LIBRARIES   "${APOGEE_CURL_PC_STATIC_LIBRARIES}"
        INTERFACE_LINK_DIRECTORIES "${APOGEE_CURL_PC_STATIC_LIBRARY_DIRS}")
    message(STATUS "Apogee: static libcurl on MinGW links ${APOGEE_CURL_PC_STATIC_LIBRARIES}")
endif()

# Drop a redundant system include directory from curl's and zlib's imported
# targets.
#
# On macOS, CURL_INCLUDE_DIRS and ZLIB_INCLUDE_DIRS are the SDK's own
# /usr/include -- already searched implicitly. Propagating it as an explicit
# -isystem is not merely redundant: it places the SDK's C headers AHEAD of the
# headers that must come first. Two failures have been seen:
#
#   - A toolchain whose stddef.h lives elsewhere (Homebrew LLVM, which is what
#     `make lint` runs) never defines size_t, and every system header that uses
#     it fails to parse: hundreds of "unknown type name 'size_t'" errors inside
#     Apple's _stdio.h, pointing nowhere near the cause.
#   - Apple clang itself, when the SDK moved under a build tree: CMake drops an
#     include directory it recognises as one of the compiler's implicit ones,
#     and that list is recorded once, at the tree's first configure. A tree
#     first configured against one SDK (the Command Line Tools' MacOSX26.sdk)
#     and later finding zlib in another (Xcode's MacOSX27.2.sdk) no longer
#     recognises the folder, emits it as -isystem ahead of libc++'s c++/v1, and
#     every <cstring> fails: "tried including <string.h> but didn't find
#     libc++'s <string.h> header" (build/default, 2026-12-10).
#
# So the folder is stripped by name, whatever the compiler's cached list says.
# On Linux /usr/include is implicit too, so nothing is lost there. An imported
# target named through an ALIAS cannot carry properties: pass the resolved one.
function(_apogee_drop_usr_include target)
    if(NOT TARGET ${target})
        return()
    endif()
    get_target_property(_includes ${target} INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT _includes)
        return()
    endif()
    set(_kept "")
    foreach(dir IN LISTS _includes)
        if(NOT dir MATCHES "/usr/include/?$")
            list(APPEND _kept "${dir}")
        endif()
    endforeach()
    set_target_properties(${target} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_kept}")
endfunction()

_apogee_drop_usr_include(${_apogee_curl_target})
set(_apogee_zlib_target ZLIB::ZLIB)
if(TARGET ZLIB::ZLIB)
    get_target_property(_apogee_zlib_aliased ZLIB::ZLIB ALIASED_TARGET)
    if(_apogee_zlib_aliased)
        set(_apogee_zlib_target "${_apogee_zlib_aliased}")
    endif()
endif()
_apogee_drop_usr_include(${_apogee_zlib_target})

# SYSTEM on every declaration: third-party headers are included by our
# translation units, and Apogee's warning bar (-Wconversion, -Wold-style-cast,
# ...) is ours to meet, not theirs.
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS NAMES nlohmann_json
)

FetchContent_Declare(CLI11
    GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
    GIT_TAG        v2.4.2
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS NAMES CLI11
)

FetchContent_Declare(yaml-cpp
    GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
    GIT_TAG        0.8.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS NAMES yaml-cpp
)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_FORMAT_SOURCE OFF CACHE BOOL "" FORCE)

FetchContent_Declare(replxx
    GIT_REPOSITORY https://github.com/AmokHuginnsson/replxx.git
    GIT_TAG        release-0.0.4
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS NAMES replxx
)
set(REPLXX_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(REPLXX_BUILD_PACKAGE OFF CACHE BOOL "" FORCE)

apogee_make_available(nlohmann_json CLI11 replxx)

# FTXUI v7.0.3 (MIT): the archive of that tag's commit, its hash checked.
# Everything optional off -- no docs, examples, tests, C++ modules, install
# rules or ccache launcher of its own -- so it adds three static libraries
# (screen, dom, component) and nothing else.
FetchContent_Declare(ftxui
    URL      https://github.com/ArthurSonzogni/FTXUI/archive/f921fad208912747c17d129a8ef75ec7624b6eec.tar.gz
    URL_HASH SHA256=00e1426f5b13d7748af44925768cca3bc4f64aa3b02e4c82567fd85716911a5b
    SYSTEM
)
set(FTXUI_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(FTXUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FTXUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FTXUI_BUILD_MODULES OFF CACHE BOOL "" FORCE)
set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(FTXUI_ENABLE_CCACHE OFF CACHE BOOL "" FORCE)
set(FTXUI_QUIET ON CACHE BOOL "" FORCE)
apogee_make_available(ftxui)

# JSON Schema validation (draft-07), for structured agent output: a report is
# validated client-side on EVERY provider, whatever native mode the wire also
# asked for. pboettch's validator sits on nlohmann/json -- the project's JSON
# library -- which is why it was picked over a second JSON stack; a hand-rolled
# validator would be a second implementation of draft-07 (decided 2026-09-13).
# Pinned and fetched, with FIND_PACKAGE_ARGS so a packaged copy is preferred.
FetchContent_Declare(json_schema_validator
    GIT_REPOSITORY https://github.com/pboettch/json-schema-validator.git
    GIT_TAG        2.3.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS NAMES nlohmann_json_schema_validator
)
set(JSON_VALIDATOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(JSON_VALIDATOR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(JSON_VALIDATOR_INSTALL OFF CACHE BOOL "" FORCE)
set(JSON_VALIDATOR_SHARED_LIBS OFF CACHE BOOL "" FORCE)
apogee_make_available(json_schema_validator)
if(NOT TARGET nlohmann_json_schema_validator::validator)
    add_library(nlohmann_json_schema_validator::validator ALIAS nlohmann_json_schema_validator)
endif()

# cpp-httplib: the `apogee serve` listener. Deliberately WITHOUT
# FIND_PACKAGE_ARGS -- see the note at the top of this file -- and with every
# optional integration off, so that including it changes nothing about what
# the binary links. The library's own CMake target would otherwise probe for
# OpenSSL, zlib, brotli and zstd and quietly link whichever it found.
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.56.0
    GIT_SHALLOW    TRUE
    SYSTEM
)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_REQUIRE_OPENSSL OFF CACHE BOOL "" FORCE)
set(HTTPLIB_COMPILE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
set(HTTPLIB_TEST OFF CACHE BOOL "" FORCE)
# The non-blocking resolver is a per-platform code path (CFHost on macOS,
# GetAddrInfoEx with overlapped I/O on Windows), and on Windows it calls
# GetAddrInfoExCancel, which the MinGW-w64 headers do not declare -- the
# header does not compile there. It only matters to httplib's CLIENT, and
# Apogee's HTTP client is curl; `apogee serve` binds, it never resolves a
# name. Off everywhere, so the header compiles to the same thing on all five
# targets, which is the stance of everything else in this block.
set(HTTPLIB_USE_NON_BLOCKING_GETADDRINFO OFF CACHE BOOL "" FORCE)
apogee_make_available(httplib)

# mbedTLS 3.6 LTS (Apache-2.0): the TLS behind `apogee serve` on a
# non-loopback bind and the self-signed identity it pins (59a). The release
# archive, not the git tag: it carries the generated sources, so nothing runs
# Python at configure time (GEN_FILES off). Fetched never found -- see the
# note at the top of this file -- and built static, with its programs, tests,
# install rules and fatal warnings off. Its user config file compiles the
# socket module out: httplib's mbedTLS backend wires its own send and receive
# callbacks (`mbedtls_ssl_set_bio`), so `net_sockets.c` -- which calls
# listen() and accept() -- is never needed, and `cli.no_listen_symbols`
# scans these libraries like every other the binary links.
FetchContent_Declare(mbedtls
    URL      https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
    URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
    SYSTEM
)
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(GEN_FILES OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
set(MBEDTLS_USER_CONFIG_FILE "${CMAKE_CURRENT_LIST_DIR}/mbedtls_user_config.h"
    CACHE FILEPATH "" FORCE)
apogee_make_available(mbedtls)

# Nayuki's QR Code generator v1.8.0 (MIT): the C++ version's one source file,
# compiled here as a static library -- upstream ships no CMake project -- at
# the tag's commit with its hash. `devices pair` draws the pairing payload
# with it on a terminal (59a).
FetchContent_Declare(qrcodegen
    URL           https://github.com/nayuki/QR-Code-generator/archive/720f62bddb7226106071d4728c292cb1df519ceb.tar.gz
    URL_HASH      SHA256=d80795686f3e58448c7b76830bb5c40847b7eaae1996c28f0422a029b66c2bb0
    SOURCE_SUBDIR apogee-populate-only
)
FetchContent_MakeAvailable(qrcodegen)
add_library(apogee_qrcodegen STATIC "${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp")
target_include_directories(apogee_qrcodegen SYSTEM PUBLIC "${qrcodegen_SOURCE_DIR}/cpp")
if(MSVC)
    target_compile_options(apogee_qrcodegen PRIVATE /w)
else()
    target_compile_options(apogee_qrcodegen PRIVATE -w)
endif()

# yaml-cpp 0.8.0 (the newest release; tagged 2023) opens with
# cmake_minimum_required(VERSION 3.4), which CMake >= 4.0 refuses outright --
# the policy floor in apogee_make_available is what lets it configure at all.
#
# Revisit when yaml-cpp cuts a release past 0.8.0 -- the fix is already on its
# master branch. Pinning a master SHA instead was rejected: a pinned release
# with the floor is easier to reason about than an unreleased commit.
apogee_make_available(yaml-cpp)

# The same release's other age mark: emitterutils.cpp uses uint16_t without
# including <cstdint>, which libstdc++ 13+ no longer pulls in transitively --
# GCC 15/16, the MinGW-w64 compilers, stop on it (also fixed on yaml-cpp's
# master, same revisit). Only when this build compiled yaml-cpp itself: a
# found package is already built.
if(yaml-cpp_SOURCE_DIR AND TARGET yaml-cpp)
    target_compile_options(yaml-cpp PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-include$<SEMICOLON>cstdint>)
endif()

if(APOGEE_BUILD_TESTS)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v3.7.1
        GIT_SHALLOW    TRUE
        SYSTEM
        FIND_PACKAGE_ARGS NAMES Catch2 CONFIG
    )
    apogee_make_available(Catch2)

    # catch_discover_tests() ships in Catch2's extras/ directory, which is only
    # on the module path automatically when Catch2 came from find_package.
    # This file is include()d, so the append lands in the top-level scope and
    # reaches every subdirectory.
    if(catch2_SOURCE_DIR)
        list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
    endif()
endif()
