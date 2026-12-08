#!/usr/bin/env python3
"""Generate EditorThemeTokens.inc from Design/tokens.json.

Only constants with a real C++ reader in EditorTheme.h are emitted. Keeping the
fragment small is deliberate: a generated constant that nobody reads is a
comment that looks like configuration, and Design/check_token_wiring.py fails
on exactly that.

Usage:
    uv run --python 3.12 python Design/gen_editor_theme.py
    uv run --python 3.12 python Design/gen_editor_theme.py --check
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import tokens_lib as T

DESIGN = Path(__file__).resolve().parent
REPO = DESIGN.parent
TARGET = REPO / "Engine/Source/Framework/GUI/Tooling/0_include/GUI/Tooling/EditorThemeTokens.inc"

HEADER = (
    "// generated from Design/tokens.json by Design/gen_editor_theme.py - do not edit.\n"
    "// Edit the token and re-run the generator; --check fails when the two disagree.\n"
)


def c_float(value: float) -> str:
    text = "%.6g" % float(value)
    if not any(marker in text for marker in (".", "e", "E")):
        text += ".0"
    return text + "f"


def token_digest() -> str:
    text = (DESIGN / "tokens.json").read_text(encoding="utf-8")
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:16]


def render(tokens: dict) -> str:
    size = tokens["text"]["size"]
    control = tokens["control"]
    row = control["rowHeight"]
    inset = control["inset"]
    field = control["field"]
    chip = control["assetChip"]
    lines = [HEADER, "// tokens.sha256: " + token_digest(), "", "namespace editor_tokens", "{"]
    lines.append("inline constexpr uint32_t kFontCaption = " + str(size["caption"]) + ";")
    lines.append("inline constexpr uint32_t kFontSmall   = " + str(size["small"]) + ";")
    lines.append("inline constexpr uint32_t kFontBody    = " + str(size["body"]) + ";")
    lines.append("inline constexpr uint32_t kFontTitle   = " + str(size["title"]) + ";")
    lines.append("")
    lines.append("inline constexpr float kRowHeightBody   = " + c_float(row["body"]) + ";")
    lines.append("inline constexpr float kRowHeightHeader = " + c_float(row["header"]) + ";")
    lines.append("inline constexpr float kLabelColumn     = " + c_float(control["labelColumn"]) + ";")
    lines.append("inline constexpr float kPanelInset      = " + c_float(inset["panel"]) + ";")
    lines.append("inline constexpr float kSectionSpacing  = " + c_float(control["sectionSpacing"]) + ";")
    lines.append("inline constexpr float kComponentSpacing = " + c_float(control["componentSpacing"]) + ";")
    lines.append("inline constexpr glm::vec2 kFieldPadding = {" + c_float(field["padding"][0]) + ", "
                 + c_float(field["padding"][1]) + "};")
    lines.append("inline constexpr float kAssetChipSize   = " + c_float(chip["size"]) + ";")
    lines.append("inline constexpr float kDebugPreviewHeight = " + c_float(control["debugPreviewHeight"]) + ";")
    lines.append("}")
    lines.append("")
    return "\n".join(lines)


DIGEST_LINE = re.compile(r"^// tokens\.sha256: ([0-9a-f]+)$", re.MULTILINE)


def check_message(on_disk: str, digest: str) -> str:
    match = DIGEST_LINE.search(on_disk)
    if match and match.group(1) == digest:
        return "EditorThemeTokens.inc was edited by hand; edit Design/tokens.json and regenerate."
    if match:
        return "Design/tokens.json changed since EditorThemeTokens.inc was generated; regenerate."
    return "EditorThemeTokens.inc predates this generator; regenerate it."


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate EditorThemeTokens.inc from tokens.json.")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    body = render(T.load(DESIGN / "tokens.json"))
    if args.check:
        if not TARGET.exists():
            print("missing %s; run Design/gen_editor_theme.py" % TARGET.relative_to(REPO), file=sys.stderr)
            return 1
        on_disk = TARGET.read_text(encoding="utf-8")
        if on_disk != body:
            print("%s is stale." % TARGET.relative_to(REPO), file=sys.stderr)
            print("  " + check_message(on_disk, token_digest()), file=sys.stderr)
            return 1
        print("EditorThemeTokens.inc is current")
        return 0
    TARGET.parent.mkdir(parents=True, exist_ok=True)
    TARGET.write_text(body, encoding="utf-8")
    print("wrote " + str(TARGET.relative_to(REPO)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
