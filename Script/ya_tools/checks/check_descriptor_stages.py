#!/usr/bin/env python3
"""A descriptor stage flag must cover every shader stage that reads the binding.

Why
---
Vulkan hands a stage a binding only when the set layout says that stage may see it.
Reading it from a stage the layout does not name is undefined, and drivers disagree:
MoltenVK tolerated it, the Windows Vulkan driver returned zeroes. The skybox read
1.0/proj[0][0] out of an all-zero UBO, got inf, sampled nothing, and drew no pixels
while every gate reported healthy. Nothing failed; one platform just showed a black
sky.

What is judged
--------------
A layout is understood only through the pipeline that consumes it: the pipeline
names a layout set, and the position of a layout inside that set is its Vulkan set
index. The shader the pipeline names is then read for which stages actually touch
each binding. A layout binding whose declared stages do not cover that use is the
error; granting more than is used is not.

A layout that no pipeline attributes to a shader is skipped and counted, never
guessed at. Judging nothing is not success: main() exits 2 rather than print a
clean line for zero pairs, because a scanner that stopped matching its code looks
exactly like a healthy tree.

Usage
-----
    uv run --python 3.12 python -m ya_tools.checks.check_descriptor_stages
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
SHADER_ROOT = REPO / "Engine/Shader/Slang"
SOURCE_ROOT = REPO / "Engine/Source"

# [[vk::binding(binding, set)]] Type name;  -- binding first, set second.
BINDING = re.compile(r"\[\[vk::binding\((\d+),\s*(\d+)\)\]\]\s*\w+<[^>]*>\s+(\w+)")
BINDING_LINE = re.compile(r"^.*\[\[vk::binding\(.*$", re.MULTILINE)
STAGE_FUNC = re.compile(r'\[shader\("(\w+)"\)\]')

# The identifier a layout lands in. Real code names them _frameDSL, auto dsls,
# _skybox.dsl, and sometimes a scratch name such as _x, so the left side is taken as
# whatever word precedes the assignment, with the preceding type keyword dropped.
LAYOUT_LABEL = re.compile(
    r"\b(?:const\s+|auto\s+|auto&\s+|std::shared_ptr<[^>]+>\s+|std::vector<[^>]+>\s+)*"
    r"([A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*)\s*=\s*"
    r"(?:std::move\()?IDescriptorSetLayout::create"
)
# One binding entry: .binding = 0, ... .stageFlags = EShaderStage::Vertex | ...
LAYOUT_BINDING = re.compile(r"\.binding\s*=\s*(\d+)\s*,(.*?)\.stageFlags\s*=\s*([^,}]+)", re.S)
# A description built in its own variable, then handed to IDescriptorSetLayout::create.
LAYOUT_DESC = re.compile(r"DescriptorSetLayoutDesc\s+(\w+)\s*\{")
PPL_CREATORS = re.compile(r"IPipelineLayout::create\s*\(")
# Which shader a pipeline reads: the plain name, or the per-stage file list.
SHADER_NAME = re.compile(r'\.shaderName\s*=\s*"([^"]+)"')
SHADER_FILE = re.compile(r'\.file\s*=\s*"([^"]+\.slang)"')

#: EShaderStage::All means every stage a graphics or compute pipeline can run.
ALL_STAGES = {"Vertex", "Fragment", "Compute", "Geometry"}


def shader_stages(name: str):
    """(binding, set) -> stages that read it, for one shader file."""
    path = SHADER_ROOT / name
    if not path.is_file():
        return None
    text = path.read_text(encoding="utf-8", errors="replace")
    declared = [(int(bind), int(set_idx), ident) for bind, set_idx, ident in BINDING.findall(text)]
    if not declared:
        return {}

    marks = [(m.start(), m.group(1).capitalize()) for m in STAGE_FUNC.finditer(text)]
    bodies = []
    for i, (pos, stage) in enumerate(marks):
        end = marks[i + 1][0] if i + 1 < len(marks) else len(text)
        bodies.append((stage, BINDING_LINE.sub("", text[pos:end])))

    uses = {}
    for bind, set_idx, ident in declared:
        pattern = re.compile(rf"\b{re.escape(ident)}\b")
        touched = {stage for stage, body in bodies if pattern.search(body)}
        if touched:
            uses[(bind, set_idx)] = touched
    return uses


def source_texts():
    for p in SOURCE_ROOT.rglob("*.cpp"):
        yield p, p.read_text(encoding="utf-8", errors="replace")


def layout_bindings(text: str, at: int):
    """binding -> declared stages, for the IDescriptorSetLayout::create at `at`."""
    window = text[at:at + 4000]
    inline = re.match(r"[^,;]*,\s*(\w+)\s*\)", window)
    if inline:
        definition = LAYOUT_DESC.search(text)
        name = inline.group(1)
        if definition and definition.group(1) != name:
            named = re.search(rf"DescriptorSetLayoutDesc\s+{re.escape(name)}\s*\{{", text)
            if named:
                at = named.start()
    declared: dict[int, set[str]] = {}
    for bind, _middle, flags in LAYOUT_BINDING.findall(text[at:at + 4000]):
        stages = set(re.findall(r"EShaderStage::(\w+)", flags))
        if "All" in stages:
            stages = set(ALL_STAGES)
        declared.setdefault(int(bind), set()).update(stages)
    return declared


def checked_pairs():
    problems = []
    checked = 0
    skipped = 0
    for path, text in source_texts():
        if "IDescriptorSetLayout::create" not in text:
            continue

        layouts = {}
        layout_line = {}
        for m in LAYOUT_LABEL.finditer(text):
            layouts[m.group(1)] = layout_bindings(text, m.start())
            layout_line[m.group(1)] = text.count("\n", 0, m.start()) + 1
        if not layouts:
            continue

        for creator in PPL_CREATORS.finditer(text):
            # Follow the call to its own closing paren rather than a fixed window: the
            # shader name and the set list belong to different lines of the same call,
            # and a fixed window both truncates long calls and bleeds into the next one.
            depth = 0
            end = creator.end() - 1
            for i in range(creator.end() - 1, min(len(text), creator.end() + 6000)):
                if text[i] == "(":
                    depth += 1
                elif text[i] == ")":
                    depth -= 1
                    if depth == 0:
                        end = i + 1
                        break
            span = text[creator.start():end]
            # The set list is the last non-empty brace group in the call: an earlier one
            # is the push-constant list.
            groups = [g for g in re.finditer(r"\{([^{}]*)\}", span) if g.group(1).strip()]
            sets_match = groups[-1] if groups else None
            if not sets_match:
                continue
            names = [n.strip() for n in sets_match.group(1).split(",") if n.strip()]
            if not names:
                continue
            # The shader is usually named on the pipeline create-info, not on the layout
            # call, so fall back to the enclosing statement run (~40 lines).
            wider = text[creator.start():min(len(text), creator.start() + 6000)]
            shader_match = (SHADER_NAME.search(span) or SHADER_FILE.search(span)
                            or SHADER_NAME.search(wider) or SHADER_FILE.search(wider))
            if not shader_match:
                skipped += len([n for n in names if n in layouts])
                continue
            # Keep the subdirectory: most shaders live under DeferredRender/, Shadow/,
            # ScreenSpace/, so trimming to the basename loses them and silently skips.
            uses = shader_stages(shader_match.group(1))
            if uses is None:
                # The pipeline names a shader this tree does not carry, so the layouts
                # cannot be attributed to any read. Counted, never assumed clean.
                skipped += len([n for n in names if n in layouts])
                continue
            if not uses:
                continue
            for set_idx, var in enumerate(names):
                if var not in layouts:
                    # A set list entry that is not one of this file's named layouts
                    # (a vector of layouts, a member field). Counted, so a drop in
                    # coverage is visible instead of reading as a clean tree.
                    skipped += 1
                    continue
                for bind, stages in sorted(layouts[var].items()):
                    used = uses.get((bind, set_idx))
                    if not used:
                        continue
                    checked += 1
                    missing = used - stages
                    if missing:
                        rel = path.relative_to(REPO).as_posix()
                        problems.append(
                            f"{rel}:{layout_line[var]} {var} (set {set_idx}, shader "
                            f"{shader_match.group(1)}) binding {bind} declares {sorted(stages)} "
                            f"but {sorted(used)} read it -- missing {sorted(missing)}"
                        )
    return problems, checked, skipped


GOOD_LAYOUT = """
_x = IDescriptorSetLayout::create(r, DescriptorSetLayoutDesc{
    .bindings = {{.binding = 0, .descriptorType = T::Ubo, .descriptorCount = 1,
                  .stageFlags = EShaderStage::Vertex | EShaderStage::Geometry}},
});
"""
BAD_LAYOUT = """
_x = IDescriptorSetLayout::create(r, DescriptorSetLayoutDesc{
    .bindings = {{.binding = 0, .descriptorType = T::Ubo, .descriptorCount = 1,
                  .stageFlags = EShaderStage::Vertex}},
});
"""


def selftest() -> int:
    """The scanner must read a layout the same way twice, and All must expand.

    A checker whose only observable state is "clean on this tree" has not been shown
    to work: it reads the same whether it judges correctly or matches nothing at all.
    """
    failures = 0

    good = layout_bindings(GOOD_LAYOUT, 0)
    ok = good.get(0) == {"Vertex", "Geometry"}
    print("  covers what it declares: " + ("ok" if ok else f"WRONG: {good}"))
    failures += 0 if ok else 1

    bad = layout_bindings(BAD_LAYOUT, 0)
    ok = bad.get(0) == {"Vertex"}
    print("  reads a narrower layout: " + ("ok" if ok else f"WRONG: {bad}"))
    failures += 0 if ok else 1

    expanded = layout_bindings(
        "DescriptorSetLayoutDesc d{.bindings = {{.binding = 3, "
        ".stageFlags = EShaderStage::All}}};", 0)
    ok = expanded.get(3) == ALL_STAGES
    print("  All expands to every stage: " + ("ok" if ok else f"WRONG: {expanded}"))
    failures += 0 if ok else 1

    # The label forms real code uses, each of which once silently matched nothing.
    labels = {}
    for probe in ("_frameDSL", "dsls", "descriptorSetLayouts", "_skybox.dsl"):
        m = LAYOUT_LABEL.search(f"{probe} = IDescriptorSetLayout::create(")
        labels[probe] = m.group(1) if m else None
    ok = all(labels[p] == p for p in labels)
    print("  every naming form resolves: " + ("ok" if ok else f"WRONG: {labels}"))
    failures += 0 if ok else 1

    print(f"self-test: 4 cases, " + ("passed" if not failures else "FAILED"))
    return 0 if not failures else 1


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return selftest()
    problems, checked, skipped = checked_pairs()
    for p in problems:
        print(p)
    print(f"checked {checked} binding/stage pairs, {len(problems)} problem(s), {skipped} skipped")
    if checked == 0:
        print("descriptor-stages: nothing was judged; the scanners no longer match the "
              "code they are meant to read", file=sys.stderr)
        return 2
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
