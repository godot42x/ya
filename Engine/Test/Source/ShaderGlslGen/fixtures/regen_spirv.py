#!/usr/bin/env python3
"""Generate the SPIR-V fixture headers of the GLSL generator tests.

The headers are build products, not source. They are generated from the pinned
Vulkan SDK's slangc into build/generated/ShaderGlslGen, and
`ya.test.spirv_fixtures` runs this script before the test target compiles. A stamp
of every input lets a clean build skip slangc entirely; an edited source, fixture,
or compiler changes the stamp and regenerates the small set.

The tests still need no Slang compiler at run time and no device. They do need
this build step, just as they already need the Vulkan SDK's spirv-cross library
to link.

    uv run --python 3.12 python Engine/Test/Source/ShaderGlslGen/fixtures/regen_spirv.py
    ... --out <dir>          write somewhere other than build/generated/ShaderGlslGen
    ... --check              regenerate elsewhere and compare, without writing
    ... --force              ignore a fresh stamp
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[4]          # Engine/Test/Source/ShaderGlslGen/fixtures -> repo root
DEFAULT_OUT = REPO / "build/generated/ShaderGlslGen"
MISC = REPO / "Engine/Shader/Slang/Misc"
TEST = REPO / "Engine/Shader/Slang/Test"
SLANG_ROOT = REPO / "Engine/Shader/Slang"
STAMP_NAME = ".stamp.json"
GENERATOR_VERSION = 2

# (header name, single source or None for REFUSAL, [(entry, stage, symbol), ...])
HEADERS = [
    ("RhiTriangleSpv.h", TEST / "RhiTriangle.slang", [
        ("vertMain", "vertex", "kRhiTriangleVertSpv"),
        ("fragMain", "fragment", "kRhiTriangleFragSpv"),
    ]),
    ("TexturedTriangleSpv.h", HERE / "RhiTexturedTriangle.slang", [
        ("vertMain", "vertex", "kRhiTexturedTriangleVertSpv"),
        ("fragMain", "fragment", "kRhiTexturedTriangleFragSpv"),
    ]),
    ("PushConstantSpv.h", HERE / "PushConstant.slang", [
        ("fragMain", "fragment", "kPushConstantFragSpv"),
    ]),
    ("PushMixedSpv.h", HERE / "PushMixed.slang", [
        ("fragMain", "fragment", "kPushMixedFragSpv"),
    ]),
    ("RefusalSpv.h", None, [
        ("fragMain", "fragment", "kSsboFragSpv"),
        ("fragMain", "fragment", "kPushArrayFragSpv"),
    ]),
    ("BloomExtractSpv.h", MISC / "BloomExtract.slang", [
        ("fragMain", "fragment", "kBloomExtractFragSpv"),
    ]),
]

# The two refusal subjects share one header: their module-level input differs, not their stage.
REFUSAL = {
    "kSsboFragSpv": HERE / "RefusalStorageBuffer.slang",
    "kPushArrayFragSpv": HERE / "RefusalPushArray.slang",
}


def find_slangc() -> Path:
    candidates = []
    for pattern in (
        "Engine/ThirdParty/VulkanSDK/*/macOS/bin/slangc",
        "Engine/ThirdParty/VulkanSDK/*/Linux/bin/slangc",
        "Engine/ThirdParty/VulkanSDK/*/Windows/bin/slangc.exe",
    ):
        candidates += list(REPO.glob(pattern))
    if not candidates:
        print("regen_spirv: no VulkanSDK slangc under Engine/ThirdParty/VulkanSDK", file=sys.stderr)
        raise SystemExit(2)
    return sorted(candidates)[-1]


def compiler_version(slangc: Path) -> str:
    result = subprocess.run([str(slangc), "-version"], capture_output=True, text=True)
    if result.returncode == 0 and result.stdout.strip():
        return result.stdout.strip().splitlines()[0]
    stat = slangc.stat()
    return f"{slangc.name}:{stat.st_size}:{stat.st_mtime_ns}"


def input_files() -> list[Path]:
    """Every file whose content can change a generated module."""
    files = sorted(SLANG_ROOT.rglob("*.slang"))
    files += sorted(HERE.glob("*.slang"))
    files.append(Path(__file__).resolve())
    return files


def inputs_hash(files: list[Path]) -> str:
    digest = hashlib.sha256()
    for path in files:
        digest.update(path.relative_to(REPO).as_posix().encode())
        digest.update(b"\0")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return digest.hexdigest()


def expected_headers() -> list[str]:
    return [name for name, _, _ in HEADERS]


def read_stamp(out: Path) -> dict:
    try:
        return json.loads((out / STAMP_NAME).read_text())
    except (OSError, ValueError):
        return {}


def is_fresh(out: Path, digest: str, version: str) -> bool:
    if not out.is_dir():
        return False
    stamp = read_stamp(out)
    if stamp.get("generator_version") != GENERATOR_VERSION:
        return False
    if stamp.get("inputs_sha256") != digest or stamp.get("slangc") != version:
        return False
    recorded = stamp.get("headers")
    if not isinstance(recorded, dict):
        return False
    for name in expected_headers():
        path = out / name
        if not path.is_file():
            return False
        if recorded.get(name) != hashlib.sha256(path.read_bytes()).hexdigest():
            return False
    return True


def compile_module(slangc: Path, source: Path, entry: str, stage: str, dest: Path) -> list[int]:
    command = [str(slangc), str(source), "-target", "spirv", "-entry", entry, "-stage", stage,
               "-I", str(SLANG_ROOT), "-o", str(dest)]
    result = subprocess.run(command, cwd=REPO, capture_output=True, text=True)
    if result.returncode != 0:
        details = (result.stderr or result.stdout).strip()
        raise RuntimeError(f"slangc failed for {source.relative_to(REPO)} ({entry}):\n{details}")
    data = dest.read_bytes()
    return [int.from_bytes(data[at : at + 4], "little") for at in range(0, len(data), 4)]


def block(symbol: str, words: list[int]) -> list[str]:
    lines = ["inline constexpr uint32_t " + symbol + "[] = {"]
    for index in range(0, len(words), 8):
        lines.append("    " + ", ".join("0x%08xu" % word for word in words[index : index + 8]) + ",")
    lines.append("};")
    lines.append("inline constexpr uint32_t %s_size = %d;" % (symbol, len(words)))
    return lines


def render_header(single: Path | None, stages: list[tuple[str, str, str]], version: str,
                  digest: str, generated: dict[str, list[int]]) -> str:
    sources = [REFUSAL[symbol] for _, _, symbol in stages] if single is None else [single]
    lines = [
        "// GENERATED by regen_spirv.py -- do not edit.",
        "// Sources: " + ", ".join(path.name for path in sources) + ".",
        "// slangc: " + version,
        "// Inputs-SHA256: " + digest,
        "#pragma once",
        "#include <cstdint>",
        "namespace ya_shadergen_fixtures {",
    ]
    for _, _, symbol in stages:
        lines += block(symbol, generated[symbol])
    lines.append("} // namespace ya_shadergen_fixtures")
    return "\n".join(lines) + "\n"


def generate(out: Path, slangc: Path, version: str, digest: str) -> None:
    out.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=".spirv-staging-", dir=out))
    try:
        modules: dict[str, str] = {}
        for header, single, stages in HEADERS:
            generated: dict[str, list[int]] = {}
            for entry, stage, symbol in stages:
                source = REFUSAL[symbol] if single is None else single
                generated[symbol] = compile_module(slangc, source, entry, stage, staging / (symbol + ".spv"))
            modules[header] = render_header(single, stages, version, digest, generated)

        for header, text in modules.items():
            target = out / header
            temporary = target.with_suffix(target.suffix + ".tmp")
            temporary.write_text(text)
            temporary.replace(target)

        stamp = {
            "generator_version": GENERATOR_VERSION,
            "inputs_sha256": digest,
            "slangc": version,
            "headers": {
                name: hashlib.sha256((out / name).read_bytes()).hexdigest() for name in expected_headers()
            },
        }
        (out / STAMP_NAME).write_text(json.dumps(stamp, indent=2) + "\n")
        print("generated", len(modules), "SPIR-V fixture headers in", out)
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def check(out: Path, slangc: Path, version: str, digest: str) -> int:
    with tempfile.TemporaryDirectory(prefix="spirv-check-") as temporary:
        generated_dir = Path(temporary)
        generate(generated_dir, slangc, version, digest)
        mismatches = []
        for name in expected_headers():
            expected = (out / name).read_bytes() if (out / name).is_file() else None
            actual = (generated_dir / name).read_bytes()
            if expected != actual:
                mismatches.append(name)
        if mismatches:
            print("stale SPIR-V fixture headers: " + ", ".join(mismatches), file=sys.stderr)
            return 1
        print("SPIR-V fixture headers are fresh")
        return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    out = args.out.resolve()
    slangc = find_slangc()
    version = compiler_version(slangc)
    digest = inputs_hash(input_files())

    try:
        if args.check:
            return check(out, slangc, version, digest)
        if not args.force and is_fresh(out, digest, version):
            print("SPIR-V fixture headers are up to date in", out)
            return 0
        generate(out, slangc, version, digest)
        return 0
    except RuntimeError as error:
        print(f"regen_spirv: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
