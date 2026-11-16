@echo off
rem Front door for the YA workflow launcher (Windows counterpart of ./ya).
rem Keep this file dumb: one interpreter lookup, one exec, no logic.
cd /d "%~dp0"
uv run --no-python-downloads python -m ya_cli %*
