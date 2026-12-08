"""`python -m ya_cli`: the module the `./ya` front doors exec.

The package is runnable as a package, so nothing above it has to fix `sys.path`.
"""

import sys

from .cli import main

if __name__ == "__main__":
    # Redirected consoles on Windows still default to the ANSI code page; a
    # check message must not abort the run because one character is outside it.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")
    raise SystemExit(main())
