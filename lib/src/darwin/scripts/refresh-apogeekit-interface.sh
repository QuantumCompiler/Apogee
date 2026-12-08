#!/usr/bin/env bash
# refresh-apogeekit-interface.sh -- rewrite ApogeeKit's public-interface
# baseline (GUI 7e, ADR 0005), deliberately, in the change that grows the
# interface or marks a deprecation.
#
#   refresh-apogeekit-interface.sh
#
# Writes tests/architecture/layering/Fixtures/apogeekit-interface.txt: every
# public symbol of the repository root's package, as `swift package
# dump-symbol-graph` states it on macOS, a line each. PublicInterfaceTests
# holds the package to it: a symbol gone from the package fails, naming it,
# unless the baseline marked it deprecated in an earlier release
# (lib/release/VERSION), and a new one fails until this is run. A deprecation
# is stamped with the release it is first written in, and kept from then on.
#
# The package builds under build/apogeekit-interface (kept, so a second run is
# incremental). Nothing runs but SwiftPM and the compiler: no binary, no home.
set -euo pipefail

app_dir="$(cd "$(dirname "$0")/.." && pwd)"
root="$(cd "${app_dir}/../../.." && pwd)"
release="$(tr -d '[:space:]' <"${root}/lib/release/VERSION")"
[[ -n "$release" ]] || { echo "refresh-apogeekit-interface.sh: lib/release/VERSION is empty" >&2; exit 1; }
tool_dir="$(mktemp -d "${TMPDIR:-/tmp}/apogeekit-interface.XXXXXX")"
trap 'rm -rf "$tool_dir"' EXIT

xcrun swiftc -parse-as-library -O \
    "${app_dir}/tests/architecture/layering/PublicInterface.swift" \
    "${app_dir}/scripts/apogeekit-interface.swift" \
    -o "${tool_dir}/apogeekit-interface"
"${tool_dir}/apogeekit-interface" "$root" "${app_dir}/build/apogeekit-interface" \
    "${app_dir}/tests/architecture/layering/Fixtures/apogeekit-interface.txt" "$release"
