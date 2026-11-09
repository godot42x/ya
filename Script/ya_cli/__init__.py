"""Shared leaf: where the checkout is, and the argparse plumbing every module uses.

`cli` and `commands` both depend on this module, so it must not import either.
"""

from __future__ import annotations

import argparse
from pathlib import Path

# This file is <root>/Script/ya_cli/__init__.py.
SCRIPT_DIR = Path(__file__).resolve().parent.parent
WORKSPACE_ROOT = SCRIPT_DIR.parent

# The one name users are told to type (`./ya`, `ya.cmd` and `python -m ya_cli` all
# print it), and the parsers `cli.build_parser` registers under every spelling of a
# command, so an error can point at the help of the command that was typed.
PROG = "ya"
SUBCOMMAND_PARSERS: dict[str, argparse.ArgumentParser] = {}


class CommandParser(argparse.ArgumentParser):
    """One command's parser: a bad argument shows that command's own help."""

    def error(self, message: str) -> None:
        self.exit(2, f"{self.prog}: error: {message}\n\n{self.format_help()}")


def fail(command: str, message: str) -> None:
    """Abort with `message`, followed by the command's help when we know it."""
    parser = SUBCOMMAND_PARSERS.get(command)
    raise SystemExit(f"{message}\n\n{parser.format_help()}" if parser else message)
