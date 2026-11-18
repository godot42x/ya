#!/usr/bin/env python3
"""Regenerate (or verify) EVERYTHING that Design/tokens.json produces.

Why a single entry point: the token feeds three generators, and running them one at a time is how
a half-propagated change reaches main. Adding text.color.danger regenerated the C++ fragment but
not the sheets, so all seven SVGs still embedded the old token set and the gates went red on a
tree where every individual script was "happy". One command, one window.

RULE for everything in this directory: a --check may only read TRACKED inputs. Reading a generated
artifact that .gitignore excludes makes the check green on the machine that produced the artifact
and red on a clean checkout - a false red that costs someone an afternoon. Concretely: the sheets
are read as Design/mock/*.svg (tracked), never as the .png rasters (products). Any new check that
wants a raster has to render it from the SVG it is derived from.

Generators (each still runnable alone, for debugging a single output):
    Design/gen_editor_mock.py    -> Design/mock/*.svg|png + layout.json
    Design/gen_editor_theme.py   -> GUI/Tooling/.../EditorThemeTokens.inc
    Design/gen_review_sheet.py   -> Design/mock/review-*.png   (review figures, not a build input)

Usage:
    uv run --python 3.12 python Design/regen.py            # write every output
    uv run --python 3.12 python Design/regen.py --check    # verify everything is current

The PNG steps need PIL / resvg; when those are missing the generator still writes SVG + the C++
fragment, and the check reports what it skipped rather than failing a machine that only has uv.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Script"))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process

DESIGN = Path(__file__).resolve().parent

# (script, extra args, optional raster backends) - in dependency order. The review figures read
# the sheets, so they go last. The third field names what the script needs beyond the stdlib: the
# sheets want resvg for an exact 380x800 raster, the review figures want Pillow too. When those
# cannot be had, the step is SKIPPED and said so, because a machine without them still has to be
# able to gate the tokens -- a missing review convenience is an environment fact, not stale output.
# The fourth field says whether the step still has something to verify without those backends:
# gen_editor_mock writes the sheet SVG and the C++ fragment and merely skips its PNG, while the
# review figures ARE the composite, so they cannot be checked at all and say so out loud.
STEPS = (
    ('gen_editor_mock.py', (), ('resvg-py',), True),
    ('gen_icon_options.py', (), (), True),
    ('gen_editor_theme.py', (), (), True),
    ('gen_review_sheet.py', (), ('pillow', 'resvg-py'), False),
)


def packages_available_offline(uv: str, packages: tuple[str, ...]) -> bool:
    """Whether uv can provide these packages from its cache alone.

    `--with` resolves against the index, so an offline machine turned the raster steps into a
    hard gate failure -- the opposite of what this file promises. `--offline` answers the same
    question with a cache lookup instead of a PyPI timeout.
    """
    probe = [uv, 'run', '--offline', '--python', '3.12']
    for package in packages:
        probe += ['--with', package]
    probe += ['-c', 'pass']
    return launch.run(probe, capture_output=True).returncode == 0


def uv_prefix(packages: tuple[str, ...]) -> list[str]:
    """Run under uv when it exists (the repo rule), plain python otherwise.

    The sheets want resvg for an exact 380x800 raster and the review figures want Pillow; both
    are REVIEW conveniences. A machine without uv still gets SVG + the C++ fragment, and the
    check still passes - it just says which raster was skipped.
    """
    import shutil

    uv = shutil.which('uv')
    if not uv:
        return []
    args = [uv, 'run', '--python', '3.12']
    if packages and not packages_available_offline(uv, packages):
        print(
            '-- ' + ' '.join(packages) + ' unavailable from the uv cache; the raster step will '
            'report itself skipped (populate the cache once with network to verify it)'
        )
        return args
    for package in packages:
        args += ['--with', package]
    return args


def run(script: str, extra: tuple[str, ...], packages: tuple[str, ...], check: bool) -> int:
    command = uv_prefix(packages) + [str(DESIGN / script), *extra]
    if check:
        command.append('--check')
    print('== ' + script + (' --check' if check else ''))
    return launch.run(command, cwd=DESIGN.parent).returncode


def main() -> int:
    parser = argparse.ArgumentParser(description="Regenerate every Design/tokens.json output.")
    parser.add_argument("--check", action="store_true", help="verify every output is current")
    args = parser.parse_args()

    failures: list[str] = []
    skipped: list[str] = []
    import shutil

    uv = shutil.which('uv')
    for script, extra, packages, degrades in STEPS:
        if packages and uv and not packages_available_offline(uv, packages):
            if not degrades:
                print('== ' + script + ' SKIPPED: ' + ' '.join(packages) + ' not available')
                skipped.append(script + ' (' + ' '.join(packages) + ')')
                continue
            packages = ()
        code = run(script, extra, packages, args.check)
        if code != 0:
            failures.append(script)

    if failures:
        print("", file=sys.stderr)
        print("regeneration failed: " + ", ".join(failures), file=sys.stderr)
        print("  the token is the single source; fix the token (or the generator), never the output",
              file=sys.stderr)
        return 1

    # Wiring audit, not another generator: a token that no code reads is a comment that looks like
    # configuration. Values are covered by the per-generator --check above; USE is covered here.
    # Runs in both modes (writing the outputs cannot invent a reader).
    print("== check_token_wiring.py")
    wiring = launch.run([sys.executable, str(DESIGN / "check_token_wiring.py")],
                            cwd=DESIGN.parent)
    if wiring.returncode != 0:
        print("", file=sys.stderr)
        print("regeneration produced tokens nothing reads (see the list above)", file=sys.stderr)
        return 1

    if skipped:
        print("skipped (environment, not staleness): " + ", ".join(skipped))
    print("Design outputs are current" if args.check else "Design outputs regenerated")
    return 0


if __name__ == "__main__":
    sys.exit(main())
