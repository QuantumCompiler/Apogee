#!/usr/bin/env bash
# changed.sh -- has a deliverable's source changed between two commits?
#
#   changed.sh <deliverable> <from> <to>   answer on the last line: <deliverable>=true|false
#   changed.sh --paths <deliverable>       the paths it is built from, one per line
#
# Each deliverable the repository ships has a PIPELINE -- the jobs that build,
# test and package it -- and that pipeline runs only when what the deliverable
# is built from has changed (user decision, 2026-09-25). When it has not, the
# deliverable is copied from the latest release instead of built again:
# CI copies it into the run's artifacts, and a merge's release publishes the
# copy. This file declares, once, what each deliverable is built from: the
# CLI, the macOS application (gui-darwin) and the mod, the Claude plugin (mod).
# A further application adds its own entry here, and its own pipeline asks this
# script the same question.
#
# CI asks it with <from> the latest release's commit and <to> the pull
# request's test merge -- so the question is "does what would merge differ
# from what was last released?", which is the question that decides whether a
# copy of the release is still true. An empty <from> (nothing released yet),
# or a commit this repository does not have, answers true: when in doubt,
# build.
#
# On a runner the answer is also appended to $GITHUB_OUTPUT, and a line to
# the run's summary.
set -euo pipefail

usage() {
    sed -n '4,5p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

# What each deliverable is built from, as git pathspecs: a directory with its
# trailing slash, a file by its path.
paths_of() {
    case "$1" in
        cli)
            # The CLI's own tree: source, tests, build, pins, assets and
            # completions.
            echo "lib/src/cli/"
            # The scripts that build, package, release and install it.
            echo "lib/scripts/"
            # Its pipeline's own definition -- a change to how the CLI is
            # built must be exercised by building it.
            echo ".github/workflows/ci.yml"
            echo ".github/actions/package/"
            # Line endings on checkout: the CLI's embedded assets are pinned
            # byte for byte to their files (it broke Windows once, 2026-09-20).
            echo ".gitattributes"
            # Read by cli.apps_guide_conformance (60d): the app builders'
            # guide, and the sample it holds its Swift example to byte for byte.
            echo "lib/documentation/reference/cli/apps.md"
            echo "lib/src/darwin/samples/apogee-kit-sample/"
            ;;
        gui-darwin)
            # The macOS application's own tree: its package, sources, tests
            # and build scripts.
            echo "lib/src/darwin/"
            # ApogeeKit's manifest (GUI 7d): the client core's package sits at
            # the repository root, its targets in lib/src/darwin/.
            echo "Package.swift"
            # The entry point every build of it goes through, and this
            # declaration.
            echo "lib/scripts/cicd.sh"
            echo "lib/scripts/changed.sh"
            # The release name, which the bundle reports as its version.
            echo "lib/release/VERSION"
            # The logo its icon is made from: the suite holds the committed
            # icon set to it.
            echo "lib/design/assets/Logo.png"
            # Read by the app's parity tests, which hold its table to them
            # (2026-11-22): the CLI's refusals and the Apple apps' backlog
            # index, where every gap is queued.
            echo "lib/src/cli/source/presentation/cli/tui_parity.cpp"
            echo "lib/documentation/backlog/darwin/README.md"
            # Read by the layering suite (GUI 7e): the GUI's ADR series, whose
            # indexes it checks, and ApogeeKit's changelog in the darwin
            # MILESTONES, which the public-interface check holds it to.
            echo "lib/documentation/adrs/gui/"
            echo "lib/documentation/adrs/darwin/"
            echo "lib/documentation/assistant/darwin/MILESTONES.md"
            # Its pipeline's own definition.
            echo ".github/workflows/darwin.yml"
            ;;
        mod)
            # The Claude plugin's own tree: its manifest, hooks module and
            # layers, its contract, tests and checks, and the npm pins they
            # run with -- and the Claude Code plugin in its claude-code/.
            echo "lib/src/mod/"
            # Read by the Claude Code plugin's check (2026-11-28, the mod's
            # 2a): the repository's marketplace that serves it, and the
            # release name its manifest's version is held to.
            echo ".claude-plugin/marketplace.json"
            echo "lib/release/VERSION"
            # This declaration.
            echo "lib/scripts/changed.sh"
            # Its pipeline's own definition.
            echo ".github/workflows/mod.yml"
            ;;
        *)
            printf 'changed.sh: no deliverable named %s (known: cli, gui-darwin, mod)\n' "$1" >&2
            exit 2
            ;;
    esac
}

answer() {  # answer <deliverable> <true|false> <why>
    printf '%s\n' "$3"
    printf '%s=%s\n' "$1" "$2"
    if [ -n "${GITHUB_OUTPUT:-}" ]; then
        printf '%s=%s\n' "$1" "$2" >>"$GITHUB_OUTPUT"
    fi
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        printf '**%s:** %s\n\n' "$1" "$3" >>"$GITHUB_STEP_SUMMARY"
    fi
    exit 0
}

case "${1:-}" in
    --paths)
        [ $# -eq 2 ] || usage
        paths_of "$2"
        exit 0
        ;;
    "" | -h | --help) usage ;;
esac
[ $# -eq 3 ] || usage
name="$1"
from="$2"
to="$3"

# Through a variable, not `< <(...)`: an unknown name must stop the script,
# not leave an empty list that diffs the whole tree.
specs="$(paths_of "$name")"
pathspecs=()
while IFS= read -r spec; do
    pathspecs+=("$spec")
done <<<"$specs"

[ -n "$from" ] || answer "$name" true "nothing released yet: the $name pipeline runs"
for commit in "$from" "$to"; do
    git cat-file -e "$commit^{commit}" 2>/dev/null ||
        answer "$name" true "commit $commit is not in this repository: the $name pipeline runs"
done

changed="$(git diff --name-only "$from" "$to" -- "${pathspecs[@]}")"
if [ -z "$changed" ]; then
    answer "$name" false "unchanged since ${from:0:12}: the $name pipeline builds nothing, and its deliverables are copied from the release"
fi
count="$(printf '%s\n' "$changed" | wc -l | tr -d ' ')"
# The first few, so a log says what made this a change. Not `printf | head`:
# under pipefail, `head` leaving after ten lines while printf still writes a
# long list fails the pipeline -- "printf: write error: Broken pipe", which
# stopped v0.1.3's first CI run (790 files) before anything was built.
sed -n '1,10s/^/changed: /p' <<<"$changed"
answer "$name" true "$count of its files changed since ${from:0:12}: the $name pipeline runs"
