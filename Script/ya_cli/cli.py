"""Assembling the parser and running the branch the user picked.

The root help *is* the command list: argparse prints every branch in `command_table`
with its one-line summary, so `./ya`, `./ya --help` and `./ya help` are one text that
cannot drift from the table.
"""

from __future__ import annotations

import argparse
import sys

from ya_tools import environment
from ya_tools.build import lease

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


def _check_interpreter() -> None:
    """Refuse to run on an interpreter this checkout did not declare.

    The launcher lets uv resolve .python-version, so this normally cannot fire. When it does,
    the alternative is a syntax error or a subtle behaviour difference reported from somewhere
    deep inside a tool, on a machine that looks correctly set up.
    """
    matches, detail = environment.python_version_matches()
    if not matches:
        print(f"{PROG}: this checkout declares its interpreter in .python-version ({detail})", file=sys.stderr)
        print(f"{PROG}: run the tools with uv, e.g. ./ya ... or uv run --python "
              f"{environment.declared_python_version()} python ...", file=sys.stderr)
        raise SystemExit(2)


def main() -> int:
    _check_interpreter()
    parser = build_parser()
    args = parser.parse_args() if len(sys.argv) > 1 else None
    func = getattr(args, "func", None)
    if func is None:
        parser.print_help()
        return 0
    if getattr(args, "claim_owner", False):
        lease.request_claim()
    try:
        func(args)
    except lease.CheckoutOwnerError as error:
        # A policy refusal is not an argument mistake: the owner message is the whole answer.
        # Appending the command's usage would push the four useful lines off-screen and suggest
        # the caller typed something wrong. SystemExit(str) prints exactly this and exits 1.
        raise SystemExit(str(error))
    return 0
