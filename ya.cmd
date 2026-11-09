@echo off
rem Front door for the YA workflow launcher (Windows counterpart of ./ya).
rem Keep this file dumb: one interpreter lookup, one exec, no logic.
uv run --directory "%~dp0Script" --no-project --no-python-downloads python -m ya_cli %*
