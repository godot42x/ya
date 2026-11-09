"""Formatting writer for `.yaui.json` Game UI documents.

The reflected format is verbose: a 35-node panel was 1629 lines, 64% of it
whitespace, because every scalar was broken onto its own line. Folding
everything into one line is not the answer either -- a 400-character line is
unreviewable and diffs stop being readable.

This writer keeps the JSON and picks a line per *idea*:

  * one key per line, so a diff names the field that changed;
  * scalar arrays (colors, anchors, offsets, sizes) inline, because they are one
    value conceptually and expanding them only moves lines around;
  * small objects (the `__base__` name wrapper, a `script.lua` behavior) inline;
  * larger objects (a layout slot, a node header) expanded one key per line.

The cut-off is the serialized size of the object: below `INLINE_LIMIT` it reads
better on one line, above it the key labels are what makes the block legible.

It is the single writer for these content files: the editor is out of the
acceptance loop, and `UIDocumentStore::save` still pretty-prints, so a save from
the editor shows up as a guard failure telling you to re-run this tool.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tools/ui_format.py            # rewrite the documents
    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tools/ui_format.py --check    # assert already formatted
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT
ORDER = ("version", "typeId", "fields", "behaviors", "children", "childSlots")
INLINE_LIMIT = 60


def _compact(value) -> str:
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def _is_scalar(value) -> bool:
    return not isinstance(value, (dict, list))


def _inline(value) -> str:
    return _compact(value)


def _fits_inline(value) -> bool:
    if isinstance(value, list) and all(_is_scalar(item) for item in value):
        return True
    if isinstance(value, dict) and not value:
        return True
    return len(_compact(value)) <= INLINE_LIMIT


def _format(value, depth: int) -> str:
    indent = "  " * depth
    closed = "  " * depth
    if _is_scalar(value):
        return _compact(value)
    if isinstance(value, list):
        if _fits_inline(value):
            return _inline(value)
        lines = ["["]
        for index, item in enumerate(value):
            comma = "," if index + 1 < len(value) else ""
            lines.append(indent + "  " + _format(item, depth + 1) + comma)
        lines.append(closed + "]")
        return "\n".join(lines)
    ordered = {key: value[key] for key in ORDER if key in value}
    ordered.update({key: item for key, item in value.items() if key not in ordered})
    if _fits_inline(ordered):
        return _inline(ordered)
    lines = ["{"]
    entries = list(ordered.items())
    for index, (key, item) in enumerate(entries):
        comma = "," if index + 1 < len(entries) else ""
        lines.append(indent + "  " + _compact(key) + ": " + _format(item, depth + 1) + comma)
    lines.append(closed + "}")
    return "\n".join(lines)


def format_document(document: dict) -> str:
    text = _format(document, 0)
    return text if text.endswith("\n") else text + "\n"


def format_text(text: str) -> str:
    return format_document(json.loads(text))


def discover() -> list[Path]:
    """Documents this writer owns.

    Scoped to the RPG project on purpose: reformatting another example's assets
    would be churn with no owner asking for it.
    """
    return sorted(ROOT.glob("Example/2DRpgPrototype/Content/**/*.yaui.json"))


def main(argv: list[str]) -> int:
    check = "--check" in argv
    paths = [Path(arg).resolve() for arg in argv if not arg.startswith("-")] or discover()
    stale = []
    for path in paths:
        text = path.read_text(encoding="utf-8")
        formatted = format_text(text)
        if formatted == text:
            continue
        if check:
            stale.append(path)
            continue
        path.write_text(formatted, encoding="utf-8")
        print(f"formatted {path.relative_to(ROOT)}")
    if stale:
        for path in stale:
            print(f"not formatted: {path.relative_to(ROOT)}", file=sys.stderr)
        print("run: uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tools/ui_format.py", file=sys.stderr)
        return 1
    if check:
        print(f"{len(paths)} document(s) formatted")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
