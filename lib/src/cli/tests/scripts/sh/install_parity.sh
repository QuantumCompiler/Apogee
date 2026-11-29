#!/usr/bin/env bash
#
# The install-parity gate.
#
# *Silent install drift* is the bug class this guards against: `make install`
# seeds one tree, the install script another, and nothing fails -- a fresh
# install simply lacks a directory some command needs months later. The fix
# adopted here is structural (one layout declaration, in source/data/contracts/layout.h)
# and this is the check that keeps it honest.
#
# It installs twice, by two different paths, into two throwaway roots, and
# requires the sorted directory listings to be IDENTICAL. Not "compatible", not
# "close" -- identical, because every exception is where the next drift hides.
#
# Path A: the developer path -- `apogee check --fix`, which is what `make
#         install` ends with.
# Path B: the installer path -- what install.sh ends with, invoked the same way
#         a downloaded binary would be.
#
# Both paths deliberately go through the BINARY rather than through a list
# written in shell. A shell script that created directories itself would be a
# second declaration of the layout, which is the thing being prevented.
#
# Path C (M10): a channel install -- the dev build `make install MODE=dev`
#         makes, given as the optional third argument -- run with no
#         APOGEE_HOME and no flag, so its baked root is the one it seeds. The
#         same tree, under its own root, never the release one, by a binary
#         under its suffixed name. A channel changes the root, never the
#         contents -- and the channel's uninstall takes its own root and
#         nothing of the release install's, whatever flag is on the line.
#
# Path D (64a): the third install path, `apogee update` -- a scratch prefix
#         holding the build under test as the installed binary, updated BY
#         that binary from a release archive packed here as package.sh packs
#         one, served by a folder standing in for GitHub (the hidden
#         `--release-folder`). The tree it leaves -- the new binary's own
#         `check --fix` -- is path A's. A planted archive whose digest
#         differs leaves the installed binary byte for byte. Nothing here
#         reaches the network: the host is a folder, and every proxy variable
#         points at a closed local port besides.
#
# POSIX only: `install.ps1` has no runner job any more (CI is the builds
# alone, user decision 2026-09-19); the guarantee it shares -- the binary,
# not a script, owns the layout -- is what `cli.install_is_ours_only` and
# this case pin on every POSIX build. Recorded per-item skip on Windows for
# THIS script, not for the guarantee.
set -euo pipefail

usage="usage: install_parity.sh <apogee-binary> <work-dir> [<channel-binary>]"
APOGEE_BIN="${1:?$usage}"
WORK="${2:?$usage}"
CHANNEL_BIN="${3:-}"

. "$(dirname "$0")/sandbox.sh"
WORK="$(sandbox_dir "$WORK")"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/a" "$WORK/b"

listing() {
    # Directories only, relative, sorted. Modes are compared separately below:
    # folding them in here would make a mode difference read as a missing
    # directory, and the two failures want different fixes.
    (cd "$1" && find . -type d | LC_ALL=C sort)
}

# BSD stat (macOS) takes -f FORMAT; GNU stat (Linux) reads -f as "file system"
# and FORMAT as a file to report on, so ask which one this is first. The
# earlier `a || b && c` form ran the GNU branch on macOS too -- `&&` binds
# after `||` in the shell -- and printed its usage error once per directory.
modes() {
    if stat -f '%Sp' "$1" >/dev/null 2>&1; then
        (cd "$1" && find . -type d -exec stat -f '%Sp %N' {} \;) | LC_ALL=C sort
    else
        (cd "$1" && find . -type d -exec stat -c '%A %n' {} \;) | LC_ALL=C sort
    fi
}

# --- Path A ------------------------------------------------------------------
APOGEE_HOME="$WORK/a" "$APOGEE_BIN" check --fix >/dev/null 2>&1

# --- Path B ------------------------------------------------------------------
# A second, independent run into a fresh root. If the binary ever grew a
# code path that seeded differently depending on what already existed, this
# would catch it -- both roots start empty and must end identical.
APOGEE_HOME="$WORK/b" "$APOGEE_BIN" check --fix >/dev/null 2>&1

# --- The bootstrap, minimal (51) --------------------------------------------
# Every install path runs `apogee bootstrap` right after `check --fix`; under
# APOGEE_MINIMAL_INSTALL (always, in a test: never the network) it skips
# whole, said identically on both paths, and the trees compared below are
# the ones it left.
for path in a b; do
    APOGEE_HOME="$WORK/$path" APOGEE_MINIMAL_INSTALL=1 "$APOGEE_BIN" bootstrap \
        >"$WORK/bootstrap-$path.txt" 2>&1 </dev/null
done
if ! diff "$WORK/bootstrap-a.txt" "$WORK/bootstrap-b.txt"; then
    echo "INSTALL PARITY VIOLATED: the two install paths bootstrap differently" >&2
    exit 1
fi
if ! grep -q "bootstrap skipped: a minimal install (APOGEE_MINIMAL_INSTALL) -- 'apogee bootstrap'" \
        "$WORK/bootstrap-a.txt"; then
    echo "INSTALL PARITY: a minimal bootstrap did not skip whole, naming its door:" >&2
    cat "$WORK/bootstrap-a.txt" >&2
    exit 1
fi
# ...and every path runs it at the same point: after its `check --fix`. The
# scripts are read, not run: a line invoking each, a comment never.
SCRIPTS="$(cd "$(dirname "$0")/../../../../../scripts" && pwd)"
MAKEFILE="$(cd "$(dirname "$0")/../../.." && pwd)/Makefile"
first_call() {  # first_call <file> <verb...>: the first line invoking it
    grep -n -E "[\"')] $2( |\$)" "$1" | grep -v -E '^[0-9]+:[[:space:]]*#' | sed -n 1p | cut -d: -f1
}
for installer in "$SCRIPTS/install.sh" "$SCRIPTS/install.ps1" "$MAKEFILE"; do
    fix="$(first_call "$installer" "check --fix")"
    boot="$(first_call "$installer" "bootstrap")"
    if [ -z "$fix" ] || [ -z "$boot" ] || [ "$boot" -le "$fix" ]; then
        echo "INSTALL PARITY VIOLATED: $installer does not run 'apogee bootstrap' right after" \
             "'check --fix' (check --fix at line ${fix:-none}, bootstrap at ${boot:-none})" >&2
        exit 1
    fi
done

if ! diff <(listing "$WORK/a") <(listing "$WORK/b"); then
    echo "INSTALL PARITY VIOLATED: the two install paths produce different trees" >&2
    exit 1
fi

if ! diff <(modes "$WORK/a" | sed "s|$WORK/a||") <(modes "$WORK/b" | sed "s|$WORK/b||"); then
    echo "INSTALL PARITY VIOLATED: the two install paths produce different modes" >&2
    exit 1
fi

# --- The shipped symphonies, identical on every path (27q) ----------------------
# A starter is a seeded file, not a directory, so the listings above cannot see
# it: each must be on both paths, byte for byte the repository's asset, and no
# path may seed one that does not ship.
SYMPHONY_ASSETS="$(cd "$(dirname "$0")/../../../assets/symphonies" && pwd)"
same_starters() {  # same_starters <root> <what seeded it>
    if ! diff <(ls "$SYMPHONY_ASSETS") <(ls "$1/symphonies"); then
        echo "INSTALL PARITY VIOLATED: $2 seeds a different set of symphony starters" >&2
        exit 1
    fi
    for starter in "$SYMPHONY_ASSETS"/*.yaml; do
        if ! cmp -s "$starter" "$1/symphonies/$(basename "$starter")"; then
            echo "INSTALL PARITY VIOLATED: $2 seeds symphonies/$(basename "$starter")" \
                 "unlike the shipped asset" >&2
            exit 1
        fi
    done
}
same_starters "$WORK/a" "path A"
same_starters "$WORK/b" "path B"

# --- The layout is non-empty -------------------------------------------------
# A gate that passes because both sides created nothing is worse than no gate.
# This is the same "cannot pass vacuously" rule the layering check follows.
count="$(listing "$WORK/a" | wc -l | tr -d ' ')"
if [ "$count" -lt 5 ]; then
    echo "INSTALL PARITY: only $count directories seeded -- the check would pass vacuously" >&2
    exit 1
fi

# --- A seeded install passes its own doctor ----------------------------------
# The install contract is not just "the directories match" but "the result is
# usable". A fresh install with no keys and no models must report zero failures.
if ! APOGEE_HOME="$WORK/a" "$APOGEE_BIN" check >/dev/null 2>&1; then
    echo "INSTALL PARITY: a freshly seeded install does not pass 'apogee check'" >&2
    APOGEE_HOME="$WORK/a" "$APOGEE_BIN" check >&2 || true
    exit 1
fi
# ...and with ZERO warnings (M11): --fix seeded the starter config, and the
# opt-in rows (the training env, the MLX runtime) are skips -- so a fresh
# install leaves nothing for the user to resolve, and any future feature
# that re-warns on a fresh install fails here rather than shipping.
if ! APOGEE_HOME="$WORK/a" "$APOGEE_BIN" check --output-format json 2>/dev/null \
        | grep '"warnings":0' >/dev/null; then
    echo "INSTALL PARITY: a freshly seeded install reports warnings -- installs end green (M11)" >&2
    APOGEE_HOME="$WORK/a" "$APOGEE_BIN" check >&2 || true
    exit 1
fi

# --- Path C: a channel install, under its own root ---------------------------
# Everything here runs with APOGEE_HOME unset and HOME pointed into the work
# directory: the baked root is derived from the home directory, and the real
# one is never touched.

# `apogee` is the release build; `apogee-<channel>` the others.
channel_of() {
    local name
    name="$(basename "$1")"
    case "$name" in
        apogee) echo release ;;
        apogee-*) echo "${name#apogee-}" ;;
        *) echo "INSTALL PARITY: '$name' is no channel's binary name" >&2; exit 1 ;;
    esac
}
root_name() {
    if [ "$1" = release ]; then echo .apogee; else echo ".apogee-$1"; fi
}

# The tree at $1 is path A's, directories and modes alike.
same_tree() {
    if ! diff <(listing "$WORK/a") <(listing "$1"); then
        echo "INSTALL PARITY VIOLATED: $2 seeds a different tree" >&2
        exit 1
    fi
    if ! diff <(modes "$WORK/a" | sed "s|$WORK/a||") <(modes "$1" | sed "s|$1||"); then
        echo "INSTALL PARITY VIOLATED: $2 seeds different modes" >&2
        exit 1
    fi
    same_starters "$1" "$2"
}

if [ -n "$CHANNEL_BIN" ]; then
    channel="$(channel_of "$CHANNEL_BIN")"
    release="$(channel_of "$APOGEE_BIN")"
    if [ "$channel" = "$release" ]; then
        echo "INSTALL PARITY: the channel build ($channel) is the build under test's own channel" >&2
        exit 1
    fi

    user="$WORK/home-$channel"
    mkdir -p "$user"
    env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" check --fix >/dev/null 2>&1
    # The channel's bootstrap, minimal, says what the release's does (51) --
    # each command it prints naming its own binary (CLI-M49), which is read
    # back as the release's name before the two are compared.
    env -u APOGEE_HOME HOME="$user" APOGEE_MINIMAL_INSTALL=1 "$CHANNEL_BIN" bootstrap \
        >"$WORK/bootstrap-$channel-said.txt" 2>&1 </dev/null
    sed -e "s/'$(basename "$CHANNEL_BIN") /'$(basename "$APOGEE_BIN") /g" \
        -e "s/ $(basename "$CHANNEL_BIN") / $(basename "$APOGEE_BIN") /g" \
        "$WORK/bootstrap-$channel-said.txt" >"$WORK/bootstrap-$channel.txt"
    if ! grep -qF "'$(basename "$CHANNEL_BIN") " "$WORK/bootstrap-$channel-said.txt"; then
        echo "INSTALL PARITY: the $channel channel's bootstrap names no command of its own:" >&2
        cat "$WORK/bootstrap-$channel-said.txt" >&2
        exit 1
    fi
    if ! diff "$WORK/bootstrap-a.txt" "$WORK/bootstrap-$channel.txt"; then
        echo "INSTALL PARITY VIOLATED: the $channel channel bootstraps differently" >&2
        exit 1
    fi
    root="$user/$(root_name "$channel")"
    if [ ! -d "$root" ]; then
        echo "INSTALL PARITY: the $channel build seeded nothing at its own root, $root" >&2
        exit 1
    fi
    if [ -e "$user/$(root_name "$release")" ]; then
        echo "INSTALL PARITY: the $channel build touched the $release root" >&2
        exit 1
    fi
    same_tree "$root" "the $channel channel's install"
    if ! env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" check >/dev/null 2>&1; then
        echo "INSTALL PARITY: a fresh $channel install does not pass its own 'check'" >&2
        env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" check >&2 || true
        exit 1
    fi
    # Zero warnings here too (M11): every channel's fresh install ends green.
    if ! env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" check --output-format json 2>/dev/null \
            | grep '"warnings":0' >/dev/null; then
        echo "INSTALL PARITY: a fresh $channel install reports warnings -- installs end green (M11)" >&2
        env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" check >&2 || true
        exit 1
    fi

    # It says which Apogee it is: the channel, the root, and why.
    said="$(env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" version </dev/null)"
    for line in "channel: $channel" \
                "root: $root (the $channel channel's own root, baked into this build)"; do
        if ! printf '%s\n' "$said" | grep -qxF "$line"; then
            echo "INSTALL PARITY: '$(basename "$CHANNEL_BIN") version' does not say '$line':" >&2
            printf '%s\n' "$said" >&2
            exit 1
        fi
    done

    # And it names itself in the commands it prints (CLI-M49): pasted, a
    # remedy runs this channel's binary over this root, never the release's.
    said="$(env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" embed list </dev/null 2>&1)"
    door="'$(basename "$CHANNEL_BIN") embed ingest <name> <path>'"
    if ! printf '%s\n' "$said" | grep -qF "$door"; then
        echo "INSTALL PARITY: '$(basename "$CHANNEL_BIN") embed list' does not name $door:" >&2
        printf '%s\n' "$said" >&2
        exit 1
    fi

    # Its uninstall removes its own install and nothing of the other's -- with
    # the other channel's flag in the air, which uninstall ignores. Run from a
    # copy, so the binary that removes itself is the sandbox's; and only after
    # `version` above has said its root is the sandbox's, the interlock that
    # keeps this away from a real install.
    env -u APOGEE_HOME HOME="$user" "$APOGEE_BIN" check --fix >/dev/null 2>&1
    stub="$user/.local/share/bash-completion/completions/apogee"
    mkdir -p "$(dirname "$stub")"
    echo "# the release install's stub" >"$stub"
    mkdir -p "$WORK/prefix/bin"
    copy="$WORK/prefix/bin/$(basename "$CHANNEL_BIN")"
    cp "$CHANNEL_BIN" "$copy"
    env -u APOGEE_HOME HOME="$user" "$copy" "--$release" uninstall --yes </dev/null >/dev/null
    for gone in "$root" "$copy"; do
        if [ -e "$gone" ]; then
            echo "INSTALL PARITY: the $channel uninstall left $gone behind" >&2
            exit 1
        fi
    done
    for kept in "$user/$(root_name "$release")" "$stub"; do
        if [ ! -e "$kept" ]; then
            echo "INSTALL PARITY: the $channel uninstall took $kept, the $release install's" >&2
            exit 1
        fi
    done

    # The other way round: the build under test, pointed at that channel's
    # root by its flag for one run, seeds the same tree there -- the flag
    # re-roots the whole layout -- and its own root stays untouched.
    user="$WORK/home-flag"
    mkdir -p "$user"
    env -u APOGEE_HOME HOME="$user" "$APOGEE_BIN" "--$channel" check --fix >/dev/null 2>&1
    same_tree "$user/$(root_name "$channel")" "'$(basename "$APOGEE_BIN") --$channel'"
    if [ -e "$user/$(root_name "$release")" ]; then
        echo "INSTALL PARITY: '--$channel' also seeded the $release root" >&2
        exit 1
    fi
    # Its printed commands carry the flag, so pasted they reach that root too.
    said="$(env -u APOGEE_HOME HOME="$user" "$APOGEE_BIN" "--$channel" embed list </dev/null 2>&1)"
    door="'$(basename "$APOGEE_BIN") --$channel embed ingest <name> <path>'"
    if ! printf '%s\n' "$said" | grep -qF "$door"; then
        echo "INSTALL PARITY: '$(basename "$APOGEE_BIN") --$channel embed list' does not name $door:" >&2
        printf '%s\n' "$said" >&2
        exit 1
    fi
    # Its update is its source's (64a): refused naming `make install
    # MODE=<channel>`, before any release is looked up -- the folder named
    # does not even exist.
    if env -u APOGEE_HOME HOME="$user" "$CHANNEL_BIN" update --release-folder "$WORK/no-host" \
            </dev/null >"$WORK/channel-update.txt" 2>&1 ||
        ! grep -qF "install MODE=$channel" "$WORK/channel-update.txt"; then
        echo "INSTALL PARITY: the $channel build's update is not refused naming its own way:" >&2
        cat "$WORK/channel-update.txt" >&2
        exit 1
    fi
    echo "install parity: the $channel channel seeds the same tree at $(root_name "$channel")," \
         "and its uninstall takes only its own - OK"
fi

# --- Path D: an update, from the previous release's archive (64a) -----------
# Everything in the work directory: the prefix, the home its stubs sit in, the
# root the new binary seeds, the folder standing in for GitHub, and the
# temporary folder the staging falls back to -- never a real install, and,
# with the proxies on a closed port, never the network.
up="$WORK/update"
mkdir -p "$up/prefix/bin" "$up/home" "$up/tmp" "$up/stage/completions" "$up/host/releases"
installed="$up/prefix/bin/apogee"
cp "$APOGEE_BIN" "$installed"
COMPLETIONS="$(cd "$(dirname "$0")/../../../completions" && pwd)"
case "$(uname -s)" in
    Darwin) os=macos ;;
    *) os=linux ;;
esac
case "$(uname -m)" in
    arm64 | aarch64) arch=arm64 ;;
    *) arch=x64 ;;
esac
archive="apogee-$os-$arch.tar.gz"
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}
# publish <tag> <digest-or-empty>: the folder's latest release, with this
# target's archive (already packed under download/<tag>/) and its digest.
publish() {
    local file="$up/host/download/$1/$archive" digest="$2"
    [ -n "$digest" ] || digest="$(sha256_of "$file")"
    printf '{"tag_name":"%s","draft":false,"assets":[{"name":"%s","size":%s,"digest":"sha256:%s","browser_download_url":"https://github.com/QuantumCompiler/Apogee/releases/download/%s/%s"}]}\n' \
        "$1" "$archive" "$(wc -c <"$file" | tr -d ' ')" "$digest" "$1" "$archive" \
        >"$up/host/releases/latest"
}
# The archive as package.sh packs it: the binary, the four stubs.
cp "$APOGEE_BIN" "$up/stage/apogee"
cp "$COMPLETIONS"/* "$up/stage/completions/"
mkdir -p "$up/host/download/v99.0.0"
tar -czf "$up/host/download/v99.0.0/$archive" -C "$up/stage" .
publish v99.0.0 ""
# An older install's bash stub, where install.sh puts it; no other shell's.
stub="$up/home/.local/share/bash-completion/completions/apogee"
mkdir -p "$(dirname "$stub")"
echo "# the older release's stub" >"$stub"

offline_update() {  # offline_update <out-file> <args...>
    local out="$1"
    shift
    env -u APOGEE_CONFIG HOME="$up/home" APOGEE_HOME="$WORK/d" TMPDIR="$up/tmp" \
        APOGEE_MINIMAL_INSTALL=1 APOGEE_NO_UPDATE_CHECK=1 \
        https_proxy=http://127.0.0.1:9 HTTPS_PROXY=http://127.0.0.1:9 \
        http_proxy=http://127.0.0.1:9 HTTP_PROXY=http://127.0.0.1:9 \
        ALL_PROXY=http://127.0.0.1:9 all_proxy=http://127.0.0.1:9 no_proxy= NO_PROXY= \
        "$installed" update --release-folder "$up/host" "$@" </dev/null >"$out" 2>&1
}

# The interlock before any replacement: the binary under test says the root
# it would seed is the work directory's.
said="$(env HOME="$up/home" APOGEE_HOME="$WORK/d" "$installed" version </dev/null)"
if ! printf '%s\n' "$said" | grep -qF "root: $WORK/d"; then
    echo "INSTALL PARITY: the update's binary does not run over the work directory's root:" >&2
    printf '%s\n' "$said" >&2
    exit 1
fi

if ! offline_update "$up/said.txt"; then
    echo "INSTALL PARITY: 'apogee update' from the previous release's archive failed:" >&2
    cat "$up/said.txt" >&2
    exit 1
fi
for line in "to 99.0.0, the latest release:" \
            "checked its sha256: $(sha256_of "$up/host/download/v99.0.0/$archive")" \
            "installed $installed" "refreshed $stub" \
            "bootstrap skipped: a minimal install (APOGEE_MINIMAL_INSTALL)" \
            "Apogee 99.0.0 is installed."; do
    if ! grep -qF "$line" "$up/said.txt"; then
        echo "INSTALL PARITY: the update did not say '$line':" >&2
        cat "$up/said.txt" >&2
        exit 1
    fi
done
# The binary is the archive's, whole and executable, and nothing is left
# beside it; the stub an installer put down is the release's; no other
# shell's was made; the staging is gone.
if ! cmp -s "$installed" "$up/stage/apogee" || [ ! -x "$installed" ]; then
    echo "INSTALL PARITY: the updated binary is not the archive's, executable" >&2
    exit 1
fi
if [ "$(ls -A "$up/prefix/bin")" != "apogee" ]; then
    echo "INSTALL PARITY: the update left something beside the binary:" >&2
    ls -A "$up/prefix/bin" >&2
    exit 1
fi
if ! cmp -s "$stub" "$COMPLETIONS/apogee.bash"; then
    echo "INSTALL PARITY: the update did not refresh the installed bash stub" >&2
    exit 1
fi
for absent in "$up/home/.config/fish" "$up/home/.zfunc" "$up/home/.local/share/zsh"; do
    if [ -e "$absent" ]; then
        echo "INSTALL PARITY: the update made $absent, a stub for a shell that had none" >&2
        exit 1
    fi
done
if [ -n "$(ls -A "$up/tmp")" ]; then
    echo "INSTALL PARITY: the update left its staging behind:" >&2
    ls -A "$up/tmp" >&2
    exit 1
fi
# The tree is a fresh install's: the new binary's own check --fix made it.
same_tree "$WORK/d" "the update's install"

# A planted archive whose digest differs: refused, naming both values, and the
# installed binary byte for byte as it was -- though the archive holds another.
cp "$installed" "$up/before"
mkdir -p "$up/tampered/completions" "$up/host/download/v99.0.1"
printf '#!/bin/sh\necho tampered\n' >"$up/tampered/apogee"
tar -czf "$up/host/download/v99.0.1/$archive" -C "$up/tampered" .
publish v99.0.1 "$(printf '%064d' 0)"
if offline_update "$up/refused.txt"; then
    echo "INSTALL PARITY: an archive whose digest differs was installed:" >&2
    cat "$up/refused.txt" >&2
    exit 1
fi
if ! grep -qF "but the release publishes $(printf '%064d' 0) -- nothing was replaced" \
        "$up/refused.txt" ||
    ! grep -qF "$archive's sha256 is $(sha256_of "$up/host/download/v99.0.1/$archive")" \
        "$up/refused.txt"; then
    echo "INSTALL PARITY: the digest refusal does not name the archive and both values:" >&2
    cat "$up/refused.txt" >&2
    exit 1
fi
if ! cmp -s "$installed" "$up/before" || [ "$(ls -A "$up/prefix/bin")" != "apogee" ] ||
    [ -n "$(ls -A "$up/tmp")" ]; then
    echo "INSTALL PARITY: a refused update changed the installed binary or left staging" >&2
    exit 1
fi
echo "install parity: an update from the previous release's archive leaves a fresh install's" \
     "tree, and a digest that differs leaves the binary as it was - OK"

echo "install parity: $count directories, identical across both paths - OK"
