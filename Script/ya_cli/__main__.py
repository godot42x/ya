"""`python -m ya_cli`: the module the `./ya` front doors exec.

The package is runnable as a package, so nothing above it has to fix `sys.path`.
"""

from .cli import main

if __name__ == "__main__":
    raise SystemExit(main())
