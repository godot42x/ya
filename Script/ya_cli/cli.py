"""Assembling the parser and running the branch the user picked.

The root help *is* the command list: argparse prints every branch in `command_table`
with its one-line summary, so `./ya`, `./ya --help` and `./ya help` are one text that
cannot drift from the table.
"""

from __future__ import annotations

import argparse
import sys

from . import PROG, SUBCOMMAND_PARSERS, CommandParser
from .commands import command_table

DESCRIPTION = "YA workflow launcher. Uses xmake for build/run, Python for orchestration."


class RootParser(argparse.ArgumentParser):
    """The top-level parser: its help is the command index."""

    def error(self, message: str) -> None:
        # argparse reports a subcommand's own leftovers (a misspelled flag) here, so
        # hand those back to the help that explains them.
        argv = sys.argv[1:]
        if argv and argv[0] in SUBCOMMAND_PARSERS:
            self.exit(2, f"{self.prog}: error: {message}\n\n{SUBCOMMAND_PARSERS[argv[0]].format_help()}")
        self.print_usage(sys.stderr)
        self.exit(2, f"{self.prog}: error: {message}\n")


def build_parser() -> argparse.ArgumentParser:
    parser = RootParser(prog=PROG, description=DESCRIPTION)
    subparsers = parser.add_subparsers(dest="command", metavar="command", parser_class=CommandParser)
    for command in command_table():
        subparser = subparsers.add_parser(command.name, help=command.help, aliases=command.aliases)
        SUBCOMMAND_PARSERS.update(dict.fromkeys((command.name, *command.aliases), subparser))
        if command.configure:
            command.configure(subparser)
        subparser.set_defaults(func=command.run)
    return parser


def main() -> int:
    parser = build_parser()
    args = parser.parse_args() if len(sys.argv) > 1 else None
    func = getattr(args, "func", None)
    if func is None:
        parser.print_help()
    else:
        func(args)
    return 0
