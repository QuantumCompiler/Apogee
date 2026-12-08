#!/usr/bin/env bash
# build.sh -- the Apogee macOS application's one build entry point.
#
#   build.sh build  [--channel C] [--target T] [--jobs N]   the app, signed ad hoc (release)
#   build.sh test   [--target T] [--jobs N]   the whole suite (the scheme's tests and
#                                             ApogeeKit's), the kit's iOS build and its sample
#   build.sh open   [--channel C] [--target T] [--jobs N]   build, then open the app (dev)
#   build.sh package [--target T]             the built release app zipped with its README
#   build.sh clean  [--target T]              remove build/<T>/
#
# The channel (GUI M18; the CLI's install channels) is the CLI the app drives,
# one per build, decided when it is built. `release` -- the Release
# configuration, Apogee.app, com.quantumcompiler.apogee -- is what CI and a
# release carry, as it always was, and what `build` and `package` make unless
# told otherwise. `dev` -- the Debug configuration, "Apogee Dev.app",
# com.quantumcompiler.apogee.dev, the amber icon -- drives apogee-dev alone and
# keeps its own settings, so trying a branch never touches the installed app,
# the release apogee or ~/.apogee; it is what `open` makes, and what Xcode's
# Run makes. `package` makes what a release carries, so it packages the
# release channel alone: a dev build is tried where it is built.
#
# The application is an Xcode project, Apogee.xcodeproj beside this directory,
# that owns its whole build -- the repo's one-application-one-build rule --
# and xcodebuild drives it through the shared scheme `Apogee`. lib/scripts/
# cicd.sh calls this script and knows nothing else about how the app
# compiles; CI calls cicd.sh. One build path, everywhere. Opening the project
# in Xcode builds the same targets with the same settings.
#
# The only target is macos-arm64 (macOS 27 or later on Apple silicon, the
# CLI's macOS target), built on such a Mac and nowhere else: cicd.sh never
# asks for it on another host, so a call from one is refused here too.
#
# Everything lands under build/<target>/, which the repository ignores:
#
#   build/<target>/xcode/       xcodebuild's derived data, both configurations
#   build/<target>/Apogee.app   the release build's bundle, its identity, its
#                               signature and its icon verified (scripts/icon.sh)
#   build/<target>/Apogee Dev.app
#                               the dev build's, verified the same way
#   build/<target>/apogee-gui-darwin.zip
#                               `package`'s: Apogee-<version>/ holding the app
#                               and a README -- what CI keeps as its artifact,
#                               and what a release carries (GUI M17)
#   build/<target>/apogee-gui-darwin.source
#                               the commit and the source TREE it was built
#                               from, as the CLI's archives record theirs --
#                               how the release after a merge proves the app
#                               is the merged source (release-from-pr.sh)
#
# Signing is ad hoc (CODE_SIGN_IDENTITY "-" in the project): the user's call,
# 2026-10-20 -- no Developer ID and no notarization for now, so no signing
# secret exists anywhere. The cost, said plainly: Gatekeeper does not trust an
# ad-hoc signature, so on any Mac but the one that built it the first launch
# is right-click -> Open (or System Settings -> Privacy & Security -> Open
# Anyway). The version is stamped here, from the release's lib/release/VERSION;
# a build from Xcode carries none and says it is a development build.
#
# ApogeeKit (GUI 7d), the client core the app links, is the Swift package at
# the repository root (Package.swift), its targets in this tree. Xcode cannot
# run a referenced package's tests from the project's scheme, so `test` runs
# them through the root's own scheme, ApogeeKit-Package, into a second result
# bundle -- the two bundles' counts together are the suite's -- then builds
# the package for the iOS Simulator (its platform split) and builds and tests
# the sample, samples/apogee-kit-sample/, a package of its own that depends on
# the kit by path as an embedder does.
#
# The suite needs no network, no `apogee` binary and no window: every test
# bundle is hosted by nothing, every test drives scripted fakes, and the
# view-models are SwiftUI-free.
set -euo pipefail

TARGETS=(macos-arm64)

log() { printf '[darwin] %s\n' "$*"; }
die() {
    printf '[darwin] error: %s\n' "$*" >&2
    [[ -n "${GITHUB_ACTIONS:-}" ]] && printf '::error title=darwin build.sh::%s\n' "$*"
    exit 1
}

usage() {
    sed -n '4,8p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

[[ $# -ge 1 ]] || usage
command="$1"
shift
case "$command" in
    build | test | open | package | clean) ;;
    -h | --help) usage ;;
    *) die "unknown command '${command}' (build, test, open, package, clean)" ;;
esac

target="macos-arm64"
jobs="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
channel=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --channel)
            [[ $# -ge 2 ]] || die "--channel needs release or dev"
            channel="$2"
            shift
            ;;
        --target)
            [[ $# -ge 2 ]] || die "--target needs a target"
            target="$2"
            shift
            ;;
        --jobs)
            [[ $# -ge 2 ]] || die "--jobs needs a number"
            jobs="$2"
            shift
            ;;
        -h | --help) usage ;;
        *) die "unknown option: $1" ;;
    esac
    shift
done

# The channel: what each command makes unless told, and what a channel is
# built as -- its configuration, its bundle's name and its identifier.
case "$command" in
    build | package) channel="${channel:-release}" ;;
    open) channel="${channel:-dev}" ;;
    *) [[ -z "$channel" ]] || die "--channel is for build, open and package" ;;
esac
case "$channel" in
    "") ;;
    release)
        configuration=Release
        app_name="Apogee"
        identifier="com.quantumcompiler.apogee"
        ;;
    dev)
        configuration=Debug
        app_name="Apogee Dev"
        identifier="com.quantumcompiler.apogee.dev"
        ;;
    *) die "unknown channel '${channel}' (release, dev)" ;;
esac
[[ "$command" != package || "$channel" == release ]] ||
    die "package makes what a release carries, the release channel: try a dev build with '$0 open'"

known=0
for t in "${TARGETS[@]}"; do [[ "$t" == "$target" ]] && known=1; done
[[ $known -eq 1 ]] || die "the macOS application builds only for ${TARGETS[*]} (asked for ${target})"

app_dir="$(cd "$(dirname "$0")/.." && pwd)"
build_dir="${app_dir}/build/${target}"
derived="${build_dir}/xcode"
repo_root="$(cd "${app_dir}/../../.." && pwd)"
bundle="${build_dir}/${app_name:-Apogee}.app"

if [[ "$command" == "clean" ]]; then
    log "cleaning ${build_dir}/"
    rm -rf "$build_dir"
    exit 0
fi

[[ "$(uname -s)" == "Darwin" && "$(uname -m)" == "arm64" ]] ||
    die "the macOS application builds on an Apple-silicon Mac only (this is $(uname -s) $(uname -m))"

# One line naming the toolchain before anything can fail on it: on a runner,
# the log is all there is.
log "toolchain: $(xcodebuild -version 2>/dev/null | tr '\n' ' ' || echo 'xcodebuild: none'); $(xcrun swift --version 2>/dev/null | head -n 1 || echo 'swift: none'); SDK $(xcrun --show-sdk-version 2>/dev/null || echo none)"

# The release this build belongs to, for the bundle's version: the repo's one
# release name (lib/release/VERSION), so the app reports what it ships in.
release_version() {
    local file="${app_dir}/../../release/VERSION" version
    version="$(tr -d ' \r\n' <"$file" 2>/dev/null)" || true
    [[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "${file} must hold the release as x.y.z (got '${version}')"
    printf '%s' "$version"
}

# xcodebuild over the shared scheme, for this Mac's architecture, its derived
# data under build/<target>/. -quiet keeps the log to warnings, errors and
# the tests' own output.
xcodebuild_app() {
    xcodebuild -project "${app_dir}/Apogee.xcodeproj" -scheme Apogee \
        -destination "platform=macOS,arch=arm64" -derivedDataPath "$derived" \
        -jobs "$jobs" -quiet "$@"
}

# The bundle is the channel's: its identifier, its name and the channel its
# Info.plist names, each read back -- so a release build that would move the
# installed app's identity, or a dev build that would share it, stops here.
verify_identity() {
    local plist="${bundle}/Contents/Info.plist" key wanted said
    [[ -f "$plist" ]] || die "${bundle} has no Contents/Info.plist"
    for key in CFBundleIdentifier CFBundleName ApogeeChannel; do
        case "$key" in
            CFBundleIdentifier) wanted="$identifier" ;;
            CFBundleName) wanted="$app_name" ;;
            ApogeeChannel) wanted="$channel" ;;
        esac
        said="$(plutil -extract "$key" raw "$plist" 2>/dev/null)" || said="nothing"
        [[ "$said" == "$wanted" ]] ||
            die "${bundle##*/}'s ${key} is ${said}: the ${channel} channel's is ${wanted}"
    done
}

build_app() {
    local version
    version="$(release_version)"
    log "[${target}] building ${app_name}.app ${version} (the ${channel} channel: ${configuration}, ${jobs} jobs)"
    xcodebuild_app -configuration "$configuration" \
        MARKETING_VERSION="$version" CURRENT_PROJECT_VERSION="$version" build
    local built="${derived}/Build/Products/${configuration}/${app_name}.app"
    [[ -d "$built" ]] || die "xcodebuild reported success but built no ${built}"
    rm -rf "$bundle"
    ditto "$built" "$bundle"
    verify_identity
    local said
    said="$(codesign --verify --deep --strict --verbose=1 "$bundle" 2>&1)" ||
        die "the signature does not verify: ${said}"
    "${app_dir}/scripts/icon.sh" verify "$bundle"
    log "[${target}] ${bundle}: ${app_name} ${version} (${identifier}), signed ad hoc, signature verified"
}

# The built app, zipped with a README that says what it is and what its
# ad-hoc signature costs, and the zip proven: unpacked again, the app's
# signature must still verify.
package_app() {
    [[ -d "$bundle" ]] || die "no ${bundle} -- run '$0 build' first"
    local said version stage zip check record
    verify_identity
    said="$(codesign --verify --deep --strict "$bundle" 2>&1)" || die "the signature does not verify: ${said}"
    "${app_dir}/scripts/icon.sh" verify "$bundle"
    version="$(plutil -extract CFBundleShortVersionString raw "${bundle}/Contents/Info.plist" 2>/dev/null)" ||
        die "${bundle} carries no version: build it with '$0 build'"
    stage="${build_dir}/package/Apogee-${version}"
    zip="${build_dir}/apogee-gui-darwin.zip"
    record="${build_dir}/apogee-gui-darwin.source"
    rm -rf "${build_dir}/package" "$zip" "$record"
    mkdir -p "$stage"
    ditto "$bundle" "${stage}/Apogee.app"
    cat >"${stage}/README.txt" <<README
Apogee ${version} for macOS -- the desktop app, in development

Apogee.app drives the apogee command-line tool, which it looks for in
~/.local/bin. Install that first:

  curl -fsSL https://raw.githubusercontent.com/QuantumCompiler/Apogee/stable/lib/scripts/install.sh | bash

This build is signed ad hoc -- not with an Apple Developer ID -- and is not
notarized, so macOS will not open it with a double-click the first time:
right-click Apogee.app, choose Open, then Open again (or System Settings ->
Privacy & Security -> Open Anyway).

Needs macOS 27 or later on Apple silicon.
Built from $(git -C "$app_dir" rev-parse --short HEAD 2>/dev/null || echo "an unknown commit").
README
    ditto -c -k --keepParent "$stage" "$zip"
    check="$(mktemp -d "${TMPDIR:-/tmp}/apogee-package.XXXXXX")"
    ditto -x -k "$zip" "$check"
    said="$(codesign --verify --deep --strict "${check}/Apogee-${version}/Apogee.app" 2>&1)" || {
        rm -rf "$check"
        die "the packaged app's signature does not verify: ${said}"
    }
    rm -rf "$check"
    # The tree, not the commit, is the identity: CI builds a pull request's
    # test merge, and the merge GitHub then makes is another commit with the
    # same tree.
    {
        echo "commit $(git -C "$app_dir" rev-parse HEAD)"
        echo "tree $(git -C "$app_dir" rev-parse 'HEAD^{tree}')"
    } >"$record" || die "could not record what ${zip} was built from"
    log "[${target}] ${zip}: Apogee ${version}, the app and its README, its signature verified once unpacked; its source in ${record}"
}

# ApogeeKit's own checks (GUI 7d): its tests through the root's scheme, its
# iOS build, and the sample's build and tests -- each with its derived data
# under build/<target>/.
test_kit() {
    local results="${build_dir}/kit-tests.xcresult"
    rm -rf "$results"
    log "[${target}] running ApogeeKit's tests (the root's ApogeeKit-Package scheme)"
    if ! (cd "$repo_root" && xcodebuild -scheme ApogeeKit-Package -destination "platform=macOS,arch=arm64"         -derivedDataPath "${build_dir}/kit-xcode" -jobs "$jobs" -quiet -resultBundlePath "$results" test); then
        report_failures "$results"
        die "ApogeeKit's tests failed (results: ${results})"
    fi
    log "[${target}] building ApogeeKit for the iOS Simulator"
    (cd "$repo_root" && xcodebuild -scheme ApogeeKit -destination "generic/platform=iOS Simulator"         -derivedDataPath "${build_dir}/kit-ios" -jobs "$jobs" -quiet build) ||
        die "ApogeeKit did not build for iOS"
    log "[${target}] building and testing the sample (samples/apogee-kit-sample)"
    (cd "${app_dir}/samples/apogee-kit-sample" && swift build --scratch-path "${build_dir}/sample" &&
        swift test --scratch-path "${build_dir}/sample") || die "the sample failed"
    run_sample
}

# The sample run against the branch's own CLI build, where one is at hand: on
# the mock backend, in a throwaway APOGEE_HOME, with nothing but this
# script's PATH -- never the installed apogee or ~/.apogee. Skipped, and
# said, where the branch's CLI is not built.
run_sample() {
    local cli="${repo_root}/lib/src/cli/build/${target}/source/apogee"
    if [[ ! -x "$cli" ]]; then
        log "[${target}] the sample's run skipped: no branch CLI at ${cli}"
        return 0
    fi
    local home
    home="$(mktemp -d "${TMPDIR:-/tmp}/apogee-kit-sample.XXXXXX")"
    mkdir -p "${home}/apogee/config"
    printf '%s\n' '{"models": {"default": "mock"}, "backends": {"mock": {"type": "mock"}}}' >"${home}/apogee/config/config.json"
    local said
    said="$(env -i PATH=/usr/bin:/bin HOME="$home" APOGEE_HOME="${home}/apogee" APOGEE_NO_UPDATE_CHECK=1 \
        "${build_dir}/sample/debug/apogee-kit-sample" --binary "$cli" --backend mock </dev/null)" ||
        { rm -rf "$home"; die "the sample's run failed"; }
    local hello
    hello="$(grep -rh "hello from apogee-kit-sample" "${home}/apogee" 2>/dev/null | head -n 1)"
    rm -rf "$home"
    [[ "$said" == *"mock response"* && -n "$hello" ]] ||
        die "the sample's run did not stream mock response and log its hello: ${said}"
    log "[${target}] the sample ran on the branch CLI: ${hello##*INFO }"
}

# Each failed test and its messages, from a result bundle.
report_failures() {
    xcrun xcresulttool get test-results tests --path "$1" 2>/dev/null | python3 -I -c '
import json, sys
def walk(node):
    if node.get("nodeType") == "Test Case" and node.get("result") == "Failed":
        print("[darwin] FAILED " + node.get("nodeIdentifier", "?"))
        def messages(child):
            if child.get("nodeType") == "Failure Message":
                print("    " + child.get("name", "").replace("\n", "\n    "))
            for grandchild in child.get("children", []):
                messages(grandchild)
        messages(node)
    for child in node.get("children", []):
        walk(child)
for node in json.load(sys.stdin).get("testNodes", []):
    walk(node)
' || log "the result bundle could not be read: ${1}"
}

case "$command" in
    build)
        build_app
        ;;
    open)
        build_app
        log "opening ${bundle}"
        open "$bundle"
        ;;
    package)
        package_app
        ;;
    test)
        log "[${target}] running the suite (Debug, ${jobs} jobs)"
        results="${build_dir}/tests.xcresult"
        rm -rf "$results"
        if ! xcodebuild_app -configuration Debug -resultBundlePath "$results" test; then
            # -quiet names a failed test but not why: the result bundle has
            # each failure's own message, and on a runner the log is all
            # there is.
            report_failures "$results"
            die "the suite failed (results: ${results})"
        fi
        test_kit
        log "[${target}] suite done"
        ;;
esac
