"""The tooling's diagnostic line: `[tag] file.py:line message`.

Reports are payload on stdout and stay plain -- `./ya cfg --show`, the JSON of `./ya asset
inspect`. These lines narrate what the tool is doing, so each carries the Python source that
emitted it: following a build or a wait, a reader can jump straight to the line that spoke.

Only the file's base name is printed. These tools always run from the checkout, so the full path
is the same prefix on every line and buys nothing.
"""

from __future__ import annotations

import sys
from pathlib import Path


def log(tag: str, message: str, *, file=None, flush: bool = False) -> None:
    """Print `[tag] file.py:line message`; `file` defaults to stdout, as print() does."""
    frame = sys._getframe(1)
    origin = f"{Path(frame.f_code.co_filename).name}:{frame.f_lineno}"
    print(f"[{tag}] {origin} {message}", file=file, flush=flush)
