#!/usr/bin/env python3
"""Generate .agents/memories/AGENTS.md from per-file frontmatter.

Why a generator: the index is the only artefact that must stay in lockstep with a
set of 40+ files, and hand-maintained lists drift -- a memory gets renamed, the
line keeps pointing at the old name, and the entry silently stops resolving.
Frontmatter puts the truth next to the content; this script derives the view.

    uv run --python 3.12 python -m ya_tools.checks.ya_memories_index --check   # gate
    uv run --python 3.12 python -m ya_tools.checks.ya_memories_index --write   # regenerate
"""

from __future__ import annotations

import os
import re
import sys

from ya_tools.paths import REPO_ROOT

ROOT = str(REPO_ROOT)
MEMORIES = os.path.join(ROOT, ".agents", "memories")
INDEX = os.path.join(MEMORIES, "AGENTS.md")

REQUIRED = ("title", "triggers", "domain")
DOMAIN_ORDER = ("render", "gui", "build-agent", "platform", "scene-asset", "gameplay", "process")
DOMAIN_TITLE = {
    "render": "渲染",
    "gui": "GUI",
    "build-agent": "构建与 agent 工具链",
    "platform": "平台与 ABI",
    "scene-asset": "场景与资产",
    "gameplay": "玩法与脚本",
    "process": "工程过程",
}

FM_RE = re.compile(r"\A---\r?\n(.*?)\r?\n---\r?\n", re.S)


def split_frontmatter(text: str) -> tuple[dict[str, str], str]:
    m = FM_RE.match(text)
    if not m:
        return {}, text
    meta = {}
    for line in m.group(1).splitlines():
        if ":" not in line:
            continue
        k, _, v = line.partition(":")
        meta[k.strip()] = v.strip()
    return meta, text[m.end():]


def entry_files() -> list[str]:
    return sorted(
        f for f in os.listdir(MEMORIES)
        if f.endswith(".md") and f != "AGENTS.md"
    )


def render_index() -> str:
    """The index is derived, never edited by hand."""
    rows: dict[str, list[tuple[str, str, str]]] = {d: [] for d in DOMAIN_ORDER}
    for name in entry_files():
        path = os.path.join(MEMORIES, name)
        with open(path, encoding="utf-8") as fh:
            meta, _ = split_frontmatter(fh.read())
        domain = meta.get("domain", "process")
        if domain not in rows:
            domain = "process"
        rows[domain].append((name, meta.get("title", name), meta.get("triggers", "")))

    out = [
        "# Memory Index",
        "",
        "**本文件由 `Script/ya_tools/checks/ya_memories_index.py` 生成，不要手改。** 条目内容来自各文件",
        "顶部的 frontmatter（`title` / `triggers` / `domain`）；改记忆内容是改那个文件，",
        "改完跑 `--write` 重新生成本页。门禁用 `--check` 核对两者是否一致。",
        "",
        "只有以下情况才读取 memory：",
        "",
        "- 当前问题像历史回归或老坑重现",
        "- 需要查之前的调试结论、局部约定、踩坑记录",
        "- 需要决定某个结论该进 skill 还是 memory",
        "",
        "`triggers` 写的是**什么时候该读我**，不是内容摘要——用它判断要不要打开这个文件。",
        "",
        "一篇 memory 的 frontmatter（生成器 `--check` 逐项核，缺一项门禁就红）：",
        "",
        "    ---",
        "    title: 一句话结论，说清这是什么坑",
        "    triggers: 出现什么症状、要改哪块代码时会用到我",
        "    domain: render | gui | build-agent | platform | scene-asset | gameplay | process",
        "    ---",
        "",
    ]
    for domain in DOMAIN_ORDER:
        items = sorted(rows[domain])
        if not items:
            continue
        out.append(f"## {DOMAIN_TITLE[domain]}")
        out.append("")
        for name, title, triggers in items:
            tail = f"：{triggers}" if triggers else ""
            out.append(f"- `./{name}` —— **{title}**{tail}")
        out.append("")
    return "\n".join(out).rstrip() + "\n"


def check() -> int:
    problems: list[str] = []
    for name in entry_files():
        path = os.path.join(MEMORIES, name)
        with open(path, encoding="utf-8") as fh:
            meta, _ = split_frontmatter(fh.read())
        if not meta:
            problems.append(f"{name}: no frontmatter")
            continue
        for key in REQUIRED:
            if not meta.get(key):
                problems.append(f"{name}: frontmatter missing `{key}`")
    with open(INDEX, encoding="utf-8") as fh:
        current = fh.read()
    if current != render_index():
        problems.append("memories/AGENTS.md is stale; run --write")
    for p in problems:
        print(f"[memories] {p}")
    if problems:
        print(f"ya-memories-index: {len(problems)} problem(s)")
        return 1
    print(f"ya-memories-index: ok ({len(entry_files())} entries)")
    return 0


def write() -> int:
    with open(INDEX, "w", encoding="utf-8") as fh:
        fh.write(render_index())
    print(f"ya-memories-index: wrote {INDEX}")
    return 0


def main() -> int:
    if "--write" in sys.argv:
        return write()
    return check()


if __name__ == "__main__":
    sys.exit(main())