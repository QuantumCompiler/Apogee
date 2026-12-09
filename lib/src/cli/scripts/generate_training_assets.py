#!/usr/bin/env python3
"""Regenerate the compiled-in Python assets: the training track's, the MLX
backend's, the code-execution server's and the video driver's.

    python3 scripts/generate_training_assets.py        # run from lib/src/cli

Reads the shipped files and rewrites the four generated translation units:

    assets/training/kits/*.yaml                -> source/data/contracts/assets_training.cpp
    assets/training/regimes/*.yaml             -> (the same unit, 42a)
    assets/training/suites/*.jsonl             -> (the same unit, 61b)
    assets/training/*.py                       -> source/data/contracts/assets_training.cpp
    third_party/llama.cpp-convert/**           -> source/data/contracts/assets_converter.cpp
    assets/mlx/*.py                            -> source/data/contracts/assets_mlx.cpp
    assets/mcp/*.py                            -> source/data/contracts/assets_mcp.cpp
    assets/video/*.py                          -> source/data/contracts/assets_video.cpp
    assets/retired-scripts.txt                 -> bundled_scripts_retired(), in assets_training.cpp

Before writing, every driver (assets/training/*.py, assets/mlx/*.py,
assets/mcp/*.py, assets/video/*.py) that
differs from its committed copy has that copy's digest appended to
assets/retired-scripts.txt: seeding is skip-if-present, so without it an
install keeps the driver an earlier Apogee seeded, and `check --fix` brings a
copy matching a recorded digest up to this build's (27c; the converter tree's
retired-digests.txt is the precedent).

The FILES are the source of truth: edit them (or move the converter's pin),
run this, and commit both. tests/data/contracts/assets_test.cpp fails the build
the moment a literal and its file differ.

Every file is emitted as a list of raw-string chunks under 15 000 bytes,
split on line boundaries, and joined at first use. MSVC refuses a single
string literal over 16 380 bytes and a concatenation over 65 535, so one
literal per file would not build on two of the six release targets.
"""

from __future__ import annotations

import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets" / "training"
CONVERTER = ROOT / "third_party" / "llama.cpp-convert"
RETIRED = CONVERTER / "retired-digests.txt"
OUT_TRAINING = ROOT / "source" / "data" / "contracts" / "assets_training.cpp"
OUT_CONVERTER = ROOT / "source" / "data" / "contracts" / "assets_converter.cpp"
MLX = ROOT / "assets" / "mlx"
OUT_MLX = ROOT / "source" / "data" / "contracts" / "assets_mlx.cpp"
MCP = ROOT / "assets" / "mcp"
OUT_MCP = ROOT / "source" / "data" / "contracts" / "assets_mcp.cpp"
VIDEO = ROOT / "assets" / "video"
OUT_VIDEO = ROOT / "source" / "data" / "contracts" / "assets_video.cpp"
RETIRED_SCRIPTS = ROOT / "assets" / "retired-scripts.txt"

CHUNK_BYTES = 15_000

# Generated code is never reformatted: the long symbol names and the
# one-line table rows would be reflowed by clang-format, and then a
# regeneration would fail format-check until someone ran the formatter.
JOIN_HELPER = """// clang-format off
namespace {

/// The chunks of one file, joined once. A file is stored as several raw
/// string literals (see the generator's docstring) and read as one text.
[[nodiscard]] std::string join(std::span<const std::string_view> chunks) {
    std::string out;
    for (const std::string_view chunk : chunks) {
        out.append(chunk);
    }
    return out;
}
"""


def chunks_of(text: str) -> list[str]:
    """Splits on line boundaries so every chunk stays under the limit."""
    pieces: list[str] = []
    current = ""
    for line in text.splitlines(keepends=True):
        if len((current + line).encode("utf-8")) > CHUNK_BYTES and current:
            pieces.append(current)
            current = ""
        current += line
    if current or not pieces:
        pieces.append(current)
    return pieces


def literal_array(symbol: str, text: str, delimiter: str) -> str:
    if f"){delimiter}\"" in text:
        raise SystemExit(f"{symbol}: the text contains the raw-string terminator ){delimiter}\"")
    pieces = chunks_of(text)
    lines = [f"constexpr std::array<std::string_view, {len(pieces)}> {symbol}{{{{"]
    for piece in pieces:
        lines.append(f'    R"{delimiter}({piece}){delimiter}",')
    lines.append("}};")
    return "\n".join(lines) + "\n"


def accessor(name: str, symbol: str) -> str:
    return (
        f"const std::string& {name}() {{\n"
        f"    static const std::string text = join({symbol});\n"
        f"    return text;\n"
        f"}}\n"
    )


def identifier(path: str) -> str:
    """A snake_case identifier for a path: runs of non-alphanumerics become
    one underscore, so `conversion/__init__.py` is `conversion_init_py`
    (a double underscore anywhere is a reserved identifier in C++)."""
    words = [w.lower() for w in re.split(r"[^0-9A-Za-z]+", path) if w]
    return "_".join(words)


def constant(path: str) -> str:
    """The `kCamelCase` spelling the project's naming rule wants for a
    global constant."""
    return "k" + "".join(w[:1].upper() + w[1:] for w in identifier(path).split("_"))


def drivers() -> list[Path]:
    """Every seeded driver: the trainers', the mlx backend's, the
    code-execution server's (47b) and the video driver (49b), seeded by name
    side by side under training/scripts/."""
    return (sorted(ASSETS.glob("*.py")) + sorted(MLX.glob("*.py")) + sorted(MCP.glob("*.py"))
            + sorted(VIDEO.glob("*.py")))


def record_retired_scripts() -> int:
    """Appends the committed copy's digest of every driver the working tree
    changes. What an earlier Apogee shipped is what was committed; an
    uncommitted intermediate never shipped. Without git (a source tarball)
    nothing is recorded, and the list is used as it stands."""
    lines = RETIRED_SCRIPTS.read_text(encoding="utf-8").splitlines() if RETIRED_SCRIPTS.exists() else []
    known = {line.strip() for line in lines if line.strip() and not line.startswith("#")}
    added = []
    for path in drivers():
        relative = path.relative_to(ROOT.parent.parent.parent).as_posix()
        try:
            committed = subprocess.run(
                ["git", "show", f"HEAD:{relative}"], cwd=ROOT, capture_output=True, check=False
            )
        except OSError:
            return 0
        if committed.returncode != 0 or committed.stdout == path.read_bytes():
            continue
        entry = f"{path.name} {hashlib.sha256(committed.stdout).hexdigest()}"
        if entry not in known:
            known.add(entry)
            added.append(entry)
    if added:
        with RETIRED_SCRIPTS.open("a", encoding="utf-8") as out:
            for entry in added:
                out.write(entry + "\n")
    return len(added)


def retired_scripts() -> list[str]:
    """The recorded digests, less any this build ships unchanged, sorted."""
    current = {f"{path.name} {hashlib.sha256(path.read_bytes()).hexdigest()}" for path in drivers()}
    if not RETIRED_SCRIPTS.exists():
        return []
    return sorted(
        {line.strip() for line in RETIRED_SCRIPTS.read_text(encoding="utf-8").splitlines()
         if line.strip() and not line.startswith("#")} - current
    )


def generate_training() -> str:
    kits = sorted(ASSETS.glob("kits/*.yaml"))
    regimes = sorted(ASSETS.glob("regimes/*.yaml"))
    suites = sorted(ASSETS.glob("suites/*.jsonl"))
    scripts = sorted(ASSETS.glob("*.py"))
    if not kits or not scripts:
        raise SystemExit("no kits or scripts found under assets/training")
    out = [
        "#include <array>",
        "#include <span>",
        "#include <string>",
        "#include <string_view>",
        "",
        '#include "contracts/assets.h"',
        "",
        "// GENERATED by scripts/generate_training_assets.py from",
        "// lib/src/cli/assets/training/kits/*.yaml, assets/training/regimes/*.yaml,",
        "// assets/training/suites/*.jsonl and assets/training/*.py. The",
        "// shipped files and these literals are byte-identical, and",
        "// tests/data/contracts/assets_test.cpp fails the build the moment they drift -- the",
        "// same contract the config template and the bundled agents keep. Edit the",
        "// FILES, then regenerate; never edit a literal here.",
        "",
        "namespace apogee::harness {",
        JOIN_HELPER,
    ]
    kit_names = []
    for kit in kits:
        name = kit.stem
        symbol = constant("kit_" + name)
        out.append(literal_array(symbol, kit.read_text(encoding="utf-8"), "KIT"))
        out.append(accessor("kit_" + identifier(name), symbol))
        kit_names.append(name)
    regime_names = []
    for regime in regimes:
        name = regime.stem
        symbol = constant("regime_" + name)
        out.append(literal_array(symbol, regime.read_text(encoding="utf-8"), "REGIME"))
        out.append(accessor("regime_" + identifier(name), symbol))
        regime_names.append(name)
    suite_names = []
    for suite in suites:
        name = suite.stem
        symbol = constant("suite_" + name)
        text = suite.read_text(encoding="utf-8")
        for number, line in enumerate(text.splitlines(), start=1):
            if len(line.encode("utf-8")) >= CHUNK_BYTES:
                raise SystemExit(f"{suite.name}:{number}: a line of {CHUNK_BYTES} bytes or more "
                                 "cannot be one literal chunk")
        out.append(literal_array(symbol, text, "SUITE"))
        out.append(accessor("suite_" + identifier(name), symbol))
        suite_names.append(name)
    script_names = []
    for script in scripts:
        name = script.name
        symbol = constant("script_" + name)
        out.append(literal_array(symbol, script.read_text(encoding="utf-8"), "PY"))
        out.append(accessor("script_" + identifier(name), symbol))
        script_names.append(name)
    out.append("}  // namespace")
    out.append("")
    out.append("std::span<const BundledKit> bundled_kits() {")
    out.append(f"    static const std::array<BundledKit, {len(kit_names)}> kits{{{{")
    for name in kit_names:
        out.append(f'        {{.name = "{name}", .text = kit_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return kits;")
    out.append("}")
    out.append("")
    out.append("std::span<const BundledRegime> bundled_regimes() {")
    out.append(f"    static const std::array<BundledRegime, {len(regime_names)}> regimes{{{{")
    for name in regime_names:
        out.append(f'        {{.name = "{name}", .text = regime_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return regimes;")
    out.append("}")
    out.append("")
    out.append("std::span<const BundledSuite> bundled_protocol_suites() {")
    out.append(f"    static const std::array<BundledSuite, {len(suite_names)}> suites{{{{")
    for name in suite_names:
        out.append(f'        {{.name = "{name}", .text = suite_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return suites;")
    out.append("}")
    out.append("")
    out.append("std::span<const BundledScript> bundled_training_scripts() {")
    out.append(f"    static const std::array<BundledScript, {len(script_names)}> scripts{{{{")
    for name in script_names:
        out.append(f'        {{.name = "{name}", .text = script_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return scripts;")
    out.append("}")
    out.append("")
    # The drivers' earlier versions (assets/retired-scripts.txt), the trainers'
    # and the mlx backend's alike: they seed side by side under training/scripts/.
    retired = retired_scripts()
    out.append("std::span<const std::string_view> bundled_scripts_retired() {")
    out.append(f"    static constexpr std::array<std::string_view, {len(retired)}> retired{{{{")
    for line in retired:
        out.append(f'        "{line}",')
    out.append("    }};")
    out.append("    return retired;")
    out.append("}")
    out.append("")
    out.append("// clang-format on")
    out.append("")
    out.append("}  // namespace apogee::harness")
    return "\n".join(out) + "\n"


def generate_converter() -> str:
    files = sorted(
        p for p in CONVERTER.rglob("*") if p.is_file() and p.suffix in {".py", ".jinja"}
    )
    if not files:
        raise SystemExit("no converter files found under third_party/llama.cpp-convert")
    out = [
        "#include <array>",
        "#include <span>",
        "#include <string>",
        "#include <string_view>",
        "",
        '#include "contracts/assets.h"',
        "",
        "// GENERATED by scripts/generate_training_assets.py from",
        "// lib/src/cli/third_party/llama.cpp-convert/** -- llama.cpp's",
        "// `convert_hf_to_gguf.py` and `convert_lora_to_gguf.py` (53b), the",
        "// `conversion/` package both use, the `gguf` package they import and the",
        "// chat templates the first consults, vendored at the pinned",
        "// revision (see that directory's README). Never edited: a fix goes upstream",
        "// and moves the pin. Seeded under training/scripts/convert/ by the one",
        "// seeding path; the doctor's `converter` row shows the drift.",
        "",
        "namespace apogee::harness {",
        JOIN_HELPER,
    ]
    names = []
    for path in files:
        relative = path.relative_to(CONVERTER).as_posix()
        symbol = constant("convert_" + relative)
        out.append(literal_array(symbol, path.read_text(encoding="utf-8"), "CONV"))
        out.append(accessor("convert_" + identifier(relative), symbol))
        names.append(relative)
    out.append("}  // namespace")
    out.append("")
    # The versions earlier Apogees shipped (retired-digests.txt, written by
    # scripts/vendor_llama_convert.py), less any this build ships unchanged.
    current = {
        f"convert/{path.relative_to(CONVERTER).as_posix()} "
        f"{hashlib.sha256(path.read_bytes()).hexdigest()}"
        for path in files
    }
    retired = []
    if RETIRED.exists():
        retired = sorted(
            {line.strip() for line in RETIRED.read_text(encoding="utf-8").splitlines()
             if line.strip() and not line.startswith("#")} - current
        )
    out.append("std::span<const std::string_view> bundled_converter_retired() {")
    out.append(f"    static constexpr std::array<std::string_view, {len(retired)}> retired{{{{")
    for line in retired:
        out.append(f'        "{line}",')
    out.append("    }};")
    out.append("    return retired;")
    out.append("}")
    out.append("")
    out.append("std::span<const BundledScript> bundled_converter_files() {")
    out.append(f"    static const std::array<BundledScript, {len(names)}> files{{{{")
    for relative in names:
        out.append(f'        {{.name = "convert/{relative}", .text = convert_{identifier(relative)}()}},')
    out.append("    }};")
    out.append("    return files;")
    out.append("}")
    out.append("")
    out.append("// clang-format on")
    out.append("")
    out.append("}  // namespace apogee::harness")
    return "\n".join(out) + "\n"


def generate_mlx() -> str:
    """The MLX backend's driver (27a): the same chunked literals, seeded
    beside the trainers under training/scripts/, since it runs under the
    same Python environment."""
    scripts = sorted(MLX.glob("*.py"))
    if not scripts:
        raise SystemExit("no driver found under assets/mlx")
    out = [
        "#include <array>",
        "#include <span>",
        "#include <string>",
        "#include <string_view>",
        "",
        '#include "contracts/assets.h"',
        "",
        "// GENERATED by scripts/generate_training_assets.py from",
        "// lib/src/cli/assets/mlx/*.py -- the mlx backend's driver. The shipped file",
        "// and this literal are byte-identical, and tests/data/contracts/assets_test.cpp",
        "// fails the build the moment they drift. Edit the FILE, then regenerate; never",
        "// edit a literal here.",
        "",
        "namespace apogee::harness {",
        JOIN_HELPER,
    ]
    names = []
    for script in scripts:
        name = script.name
        symbol = constant("mlx_" + name)
        out.append(literal_array(symbol, script.read_text(encoding="utf-8"), "PY"))
        out.append(accessor("mlx_" + identifier(name), symbol))
        names.append(name)
    out.append("}  // namespace")
    out.append("")
    out.append("std::span<const BundledScript> bundled_mlx_scripts() {")
    out.append(f"    static const std::array<BundledScript, {len(names)}> scripts{{{{")
    for name in names:
        out.append(f'        {{.name = "{name}", .text = mlx_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return scripts;")
    out.append("}")
    out.append("")
    out.append("// clang-format on")
    out.append("")
    out.append("}  // namespace apogee::harness")
    return "\n".join(out) + "\n"


def generate_video() -> str:
    """The video driver (49b): `video_generate.py`, seeded beside the drivers
    under training/scripts/ -- it runs under the same Python environment, and
    its stale copies refresh by the same retired digests."""
    scripts = sorted(VIDEO.glob("*.py"))
    if not scripts:
        raise SystemExit("no driver found under assets/video")
    out = [
        "#include <array>",
        "#include <span>",
        "#include <string>",
        "#include <string_view>",
        "",
        '#include "contracts/assets.h"',
        "",
        "// GENERATED by scripts/generate_training_assets.py from",
        "// lib/src/cli/assets/video/*.py -- the video driver. The shipped file and",
        "// this literal are byte-identical, and tests/data/contracts/assets_test.cpp",
        "// fails the build the moment they drift. Edit the FILE, then regenerate; never",
        "// edit a literal here.",
        "",
        "namespace apogee::harness {",
        JOIN_HELPER,
    ]
    names = []
    for script in scripts:
        name = script.name
        symbol = constant("video_" + name)
        out.append(literal_array(symbol, script.read_text(encoding="utf-8"), "PY"))
        out.append(accessor("video_" + identifier(name), symbol))
        names.append(name)
    out.append("}  // namespace")
    out.append("")
    out.append("std::span<const BundledScript> bundled_video_scripts() {")
    out.append(f"    static const std::array<BundledScript, {len(names)}> scripts{{{{")
    for name in names:
        out.append(f'        {{.name = "{name}", .text = video_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return scripts;")
    out.append("}")
    out.append("")
    out.append("// clang-format on")
    out.append("")
    out.append("}  // namespace apogee::harness")
    return "\n".join(out) + "\n"


def generate_mcp() -> str:
    """The code-execution server (47b): an MCP server on stdio, seeded beside
    the drivers under training/scripts/ -- it runs under the same Python
    environment when there is one, and its stale copies refresh by the same
    retired digests."""
    scripts = sorted(MCP.glob("*.py"))
    if not scripts:
        raise SystemExit("no server found under assets/mcp")
    out = [
        "#include <array>",
        "#include <span>",
        "#include <string>",
        "#include <string_view>",
        "",
        '#include "contracts/assets.h"',
        "",
        "// GENERATED by scripts/generate_training_assets.py from",
        "// lib/src/cli/assets/mcp/*.py -- the code-execution server. The shipped file",
        "// and this literal are byte-identical, and tests/data/contracts/assets_test.cpp",
        "// fails the build the moment they drift. Edit the FILE, then regenerate; never",
        "// edit a literal here.",
        "",
        "namespace apogee::harness {",
        JOIN_HELPER,
    ]
    names = []
    for script in scripts:
        name = script.name
        symbol = constant("mcp_" + name)
        out.append(literal_array(symbol, script.read_text(encoding="utf-8"), "PY"))
        out.append(accessor("mcp_" + identifier(name), symbol))
        names.append(name)
    out.append("}  // namespace")
    out.append("")
    out.append("std::span<const BundledScript> bundled_mcp_scripts() {")
    out.append(f"    static const std::array<BundledScript, {len(names)}> scripts{{{{")
    for name in names:
        out.append(f'        {{.name = "{name}", .text = mcp_{identifier(name)}()}},')
    out.append("    }};")
    out.append("    return scripts;")
    out.append("}")
    out.append("")
    out.append("// clang-format on")
    out.append("")
    out.append("}  // namespace apogee::harness")
    return "\n".join(out) + "\n"


def main() -> int:
    if added := record_retired_scripts():
        print(f"recorded {added} retired driver digest(s) in {RETIRED_SCRIPTS.relative_to(ROOT)}")
    OUT_TRAINING.write_text(generate_training(), encoding="utf-8")
    OUT_CONVERTER.write_text(generate_converter(), encoding="utf-8")
    OUT_MLX.write_text(generate_mlx(), encoding="utf-8")
    OUT_MCP.write_text(generate_mcp(), encoding="utf-8")
    OUT_VIDEO.write_text(generate_video(), encoding="utf-8")
    print(
        f"wrote {OUT_TRAINING.relative_to(ROOT)}, {OUT_CONVERTER.relative_to(ROOT)}, "
        f"{OUT_MLX.relative_to(ROOT)}, {OUT_MCP.relative_to(ROOT)} and "
        f"{OUT_VIDEO.relative_to(ROOT)}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
