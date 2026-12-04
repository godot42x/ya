#!/usr/bin/env python3
"""Shader source-shape lint: the laws that must live in exactly one place.

WHY THIS IS A LINT AND NOT A UNIT TEST

Three guarantees about the Slang sources cannot be expressed by running the engine:
a shading path must call the shared depth-slack / normal-offset law, the PCF tap loop must exist in
one file only, and no shader outside Common/ may assign a literal to a bias. They were unit tests
first, and they were wrong in three separate ways -- they read the repository's source tree from a
test binary (so they depended on the runner's working directory), they were compiled into two
targets, and one of them threw instead of failing (ShadowBiasContractTest.NoShaderOwnsABiasNumber:
"C++ exception with description basic_string" in ya-render-3d-test, green in ya-testing). A guard that
reports different verdicts depending on which binary runs it is worse than no guard.

A source scan belongs in the source gate, next to path_lint / docs_lint / static_lint, where it runs
once, deterministically, on every landing.

WHAT IT CHECKS

1. shared law      each directional path calls directionalDepthSlackWorld( and
                   directionalNormalOffsetWorld(, reads the bias through its texel field, and carries no
                   local normal-offset constant.
2. one filter      the PCF tap loop (int radius / for (int y = -radius) exists only in
                   Common/ShadowPcf.slang, and all three paths call shadowPcf(.
3. no bias literal outside Common/, no shader assigns a literal to a bias and the removed
                   clamp(bias * farPlane, 0.001, 0.02) never comes back. Comment lines are exempt:
                   they are allowed to quote what was removed.
4. no projection guess
                   no shader recovers the camera's projection kind from matrix elements
                   (proj[2][3] / proj[3][2]) or names a local bPerspective. The kind arrives as a
                   FrameUBO field the camera fills. Skybox.slang guessed instead, and a legitimate
                   orthographic volume with far < 3*near read as perspective (fisheye skybox).

LIMITS: it reads text. A rename inside the shaders has to be reflected here; a hand-rolled PCF variant
with different identifier names is not caught (numeric agreement is what path_parity_probe.py covers).
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools.log import log

SHADER_ROOT = REPO_ROOT / "Engine" / "Shader" / "Slang"

DIRECTIONAL_PATHS = {
    "DeferredRender/LightPass.slang": "uDirectionalLight.dirLight.biasTexels",
    "PBRForward.slang": "uLight.dirLight.biasTexels",
    "PhongLit.slang": "uLit.dirLight.biasTexels",
}
FILTER_OWNER = "Common/ShadowPcf.slang"
SPOT_OWNER = "Common/SpotShadowSampling.slang"
TAP_LOOP_MARKERS = ("int radius", "for (int y = -radius")
# The spot slice projection sequence (divide by w, reject behind-the-eye) is the same kind of thing the PCF loop
# was: three paths need it, so it lives in one file and the callers name the shared entry point.
SPOT_SEQUENCE_MARKER = "lightSpace.w <= 0.0"
LOCAL_CONSTANT_MARKERS = ("NORMAL_OFFSET_TEXELS", "kNormalOffsetTexels")
BIAS_LITERAL = re.compile(r"bias\s*=\s*[0-9]")
REMOVED_CLAMP = re.compile(r"0\.001\s*,\s*0\.02")
# The Blinn-Phong specular term: deferred (model 2 in LightPass) and forward (PhongLit) both shade a
# highlight with it, and two spellings disagree exactly where the highlight lands -- a screenshot shows
# "lighting looks different" and cannot say which side is wrong. Same shape as the PCF loop above.
BLINN_PHONG_OWNER = "Common/BlinnPhong.slang"
BLINN_PHONG_CALLERS = ("DeferredRender/LightPass.slang", "PhongLit.slang")
BLINN_PHONG_ENTRY = "blinnPhongSpecular("
HALFWAY_VECTOR = re.compile(r"halfwayDir\w*\s*=\s*normalize")
# The camera declared its projection kind; a shader that recovers it from matrix elements is
# guessing. proj[2][3] is -1 for a perspective matrix while an orthographic one puts
# -near/(far-near) in proj[3][2], so a legitimate orthographic volume with far < 3*near reads as
# perspective and the skybox renders a fisheye. Skybox.slang carried that probe until the
# FrameUBO grew bOrthographic; this keeps the guess from returning under any name.
PROJECTION_PROBE = re.compile(r"proj\s*\[\s*(?:2\s*\]\s*\[\s*3|3\s*\]\s*\[\s*2)\s*\]")
PROJECTION_GUESS_NAMES = ("bPerspective",)
PROJECTION_KIND_FIELD = "bOrthographic"


def slangs(root: Path) -> list[Path]:
    return sorted(path for path in root.rglob("*.slang") if path.is_file())


def is_comment(line: str) -> bool:
    stripped = line.strip()
    return stripped.startswith("//") or stripped.startswith("*")


def check(root: Path) -> list[str]:
    """Every violation, as 'file: what is wrong'. One function, so the self-test proves it."""
    violations: list[str] = []
    files = slangs(root)
    if len(files) < 10:
        # A root that finds almost nothing would make every check below pass for the wrong reason.
        return [f"{root}: found only {len(files)} .slang file(s); the shader root is wrong"]

    for relative, bias_symbol in DIRECTIONAL_PATHS.items():
        path = root / relative
        if not path.is_file():
            violations.append(f"{relative}: missing (the guard names a path, so a rename has to update it)")
            continue
        source = path.read_text(encoding="utf-8")
        for needle, why in (
            # The public door is directionalSlackDepth(): it carries both steps (depth slack and slope
            # shaping) and takes the cascade's depth window, which is what f5b5ca62a fixed. The rule
            # named the older directionalSlackWorld() for four commits after that rename, so three
            # compliant shaders read as violations: a rule that names a symbol has to name the CURRENT
            # one, or its red says nothing about the code.
            ("directionalSlackDepth(", "does not use the shared depth-slack law"),
            ("directionalNormalOffsetWorld(", "does not use the shared normal-offset law"),
            (bias_symbol, "does not read the bias through its texel field"),
        ):
            if needle not in source:
                violations.append(f"{relative}: {why} ({needle})")
        for marker in LOCAL_CONSTANT_MARKERS:
            if marker in source:
                violations.append(f"{relative}: reintroduced a local normal-offset constant ({marker})")

    for path in files:
        relative = path.relative_to(root).as_posix()
        source = path.read_text(encoding="utf-8")
        for number, line in enumerate(source.splitlines(), start=1):
            if is_comment(line):
                continue
            if PROJECTION_PROBE.search(line):
                violations.append(
                    f"{relative}:{number}: the projection kind is recovered from matrix elements; "
                    f"read the FrameUBO field ({PROJECTION_KIND_FIELD}) the camera fills")
                continue
            for guess in PROJECTION_GUESS_NAMES:
                if guess in line:
                    violations.append(
                        f"{relative}:{number}: '{guess}' is the guess this rule removed; "
                        f"read the FrameUBO field ({PROJECTION_KIND_FIELD})")
        if relative != SPOT_OWNER and SPOT_SEQUENCE_MARKER in source:
            violations.append(f"{relative}: the spot slice projection is written here; only {SPOT_OWNER} owns it")
        if relative != BLINN_PHONG_OWNER:
            for number, line in enumerate(source.splitlines(), start=1):
                if is_comment(line):
                    continue
                if HALFWAY_VECTOR.search(line):
                    violations.append(
                        f"{relative}:{number}: a Blinn-Phong halfway vector is written here; only {BLINN_PHONG_OWNER} owns it")
        if relative != FILTER_OWNER:
            for marker in TAP_LOOP_MARKERS:
                if marker in source:
                    violations.append(
                        f"{relative}: a second PCF implementation ({marker}); move it into {FILTER_OWNER}")
            for number, line in enumerate(source.splitlines(), start=1):
                if is_comment(line):
                    continue
                if BIAS_LITERAL.search(line):
                    violations.append(f"{relative}:{number}: a bias assigned from a literal; the law belongs in Common/")
                if REMOVED_CLAMP.search(line):
                    violations.append(f"{relative}:{number}: the removed clamp(bias * farPlane, 0.001, 0.02) is back")

    for relative in DIRECTIONAL_PATHS:
        path = root / relative
        if not path.is_file():
            continue
        source = path.read_text(encoding="utf-8")
        if "shadowPcf(" not in source:
            violations.append(f"{relative}: does not use the shared filter (shadowPcf()")
        # Spot shadows reach a shading path the same way the filter does: through the shared term.
        if "spotShadowTerm(" not in source:
            violations.append(f"{relative}: does not use the shared spot slice sampler (spotShadowTerm()")

    for relative in BLINN_PHONG_CALLERS:
        path = root / relative
        if not path.is_file():
            violations.append(f"{relative}: missing (the guard names a path, so a rename has to update it)")
            continue
        if BLINN_PHONG_ENTRY not in path.read_text(encoding="utf-8"):
            violations.append(f"{relative}: does not use the shared Blinn-Phong term ({BLINN_PHONG_ENTRY})")

    return violations


def self_test() -> int:
    """A temp tree per case: the clean one must pass, each broken one must fail for its own reason."""
    import tempfile

    def write_tree(root: Path, patch: dict[str, str] | None = None) -> None:
        for relative, symbol in DIRECTIONAL_PATHS.items():
            body = f"float f() {{ return directionalSlackDepth({symbol}) + directionalNormalOffsetWorld(); }}\n"
            body += "float g() { return shadowPcf(0) + spotShadowTerm(0) + blinnPhongSpecular(0, 0, 0, 0); }\n"
            (root / relative).parent.mkdir(parents=True, exist_ok=True)
            (root / relative).write_text(body, encoding="utf-8")
        (root / FILTER_OWNER).parent.mkdir(parents=True, exist_ok=True)
        (root / FILTER_OWNER).write_text("float pcf() { int radius = 1; }\n", encoding="utf-8")
        (root / BLINN_PHONG_OWNER).parent.mkdir(parents=True, exist_ok=True)
        (root / BLINN_PHONG_OWNER).write_text(
            "float blinnPhongSpecular(float3 n, float3 l, float3 v, float s) { float3 halfwayDir = normalize(l + v); return 0.0; }\n",
            encoding="utf-8")
        (root / SPOT_OWNER).parent.mkdir(parents=True, exist_ok=True)
        (root / SPOT_OWNER).write_text("float spot() { if (lightSpace.w <= 0.0) { return 0.0; } }\n",
                                       encoding="utf-8")
        # The allowed form: the kind arrives as a field, so this must stay green.
        (root / "Compliant.slang").write_text(
            "float k() { return uFrame.bOrthographic ? 1.0 : 0.0; }\n", encoding="utf-8")
        for index in range(10):  # the root-sanity floor
            filler = root / f"Filler{index}.slang"
            if not filler.exists():
                filler.write_text("float h() { return 0.0; }\n", encoding="utf-8")
        for relative, text in (patch or {}).items():
            (root / relative).write_text(text, encoding="utf-8")

    cases = [
        ("clean tree", {}, 0),
        ("a path skips the law", {"PBRForward.slang": "float f() { return shadowPcf(0); }\n"}, 1),
        ("a second tap loop", {"PhongLit.slang": "float x() { int radius = 2; return shadowPcf(0); }\n"}, 1),
        ("a bias literal", {"Filler0.slang": "float x() { float bias = 0.05; }\n"}, 1),
        ("the removed clamp", {"Filler1.slang": "float x() { return clamp(b, 0.001, 0.02); }\n"}, 1),
        ("a comment quoting the old form", {"Filler2.slang": "// clamp(bias * farPlane, 0.001, 0.02) is gone\n"}, 0),
        ("a second spot projection", {"Filler3.slang": "float s() { return lightSpace.w <= 0.0; }\n"}, 1),
        ("a second halfway vector", {"Filler4.slang": "float x() { float3 halfwayDir = normalize(a + b); }\n"}, 1),
        ("a path skips the Blinn-Phong term",
         {"PhongLit.slang": "float f() { return shadowPcf(0) + spotShadowTerm(0); }\n"}, 1),
        ("a projection probe",
         {"Filler5.slang": "float x() { return abs(uFrame.proj[2][3]) > 0.5 ? 1.0 : 0.0; }\n"}, 1),
        ("the other probe slot",
         {"Filler6.slang": "float x() { return abs(uFrame.proj[3][2]) > 0.5 ? 1.0 : 0.0; }\n"}, 1),
        ("the guess under its name",
         {"Filler7.slang": "float x() { bool bPerspective = true; }\n"}, 1),
        ("a comment quoting the probe",
         {"Filler8.slang": "// proj[2][3] used to decide this\n"}, 0),
        ("an empty shader root", {"Filler0.slang": ""}, 0),
    ]
    failures = 0
    print("self-test: the same check() over derived trees")
    with tempfile.TemporaryDirectory() as temp:
        for name, patch, expected in cases:
            root = Path(temp) / name.replace(" ", "_")
            root.mkdir(parents=True, exist_ok=True)
            if name == "an empty shader root":
                for path in root.rglob("*.slang"):
                    path.unlink()
                (root / "Only.slang").write_text("float a() { return 0.0; }\n", encoding="utf-8")
                expected = 1
            else:
                write_tree(root, patch)
            found = check(root)
            ok = (len(found) == 0) == (expected == 0)
            failures += 0 if ok else 1
            print(f"  [{'ok' if ok else 'FAIL'}] {name}: {len(found)} violation(s) -- {found[:1]}")
    if failures:
        print(f"self-test: {failures} case(s) disagreed")
        return 1
    print(f"self-test: {len(cases)}/{len(cases)} cases agree")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--self-test", action="store_true", help="Prove the checker against derived trees.")
    parser.add_argument("--strict", action="store_true", help="Exit non-zero on any violation (the gate form).")
    parser.add_argument("--root", type=Path, default=SHADER_ROOT, help="Shader root to scan.")
    args = parser.parse_args()

    if args.self_test:
        return self_test()

    violations = check(args.root)
    for violation in violations:
        log("ya-shader-lint", violation)
    log("ya-shader-lint", f"{len(slangs(args.root))} shader(s) scanned, {len(violations)} violation(s)")
    return 1 if (violations and args.strict) else 0


if __name__ == "__main__":
    sys.exit(main())
