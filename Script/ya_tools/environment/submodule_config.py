"""The one place that knows what a submodule `core.worktree` has to say.

The value is written by git, from the wrong point of view, so it has to be normalized after any
command that may touch it. The measured chain (see .agent/memories/
submodule_worktree_core_worktree_stale.md):

  1. `git submodule update --init` run inside a linked worktree -- exactly what `./ya cfg` does
     through setup_submodules.ensure_small_submodules -- CLEARS core.worktree in the shared
     config (.git/modules/<rel>/config). Nothing looks broken: git derives the primary checkout
     from the module dir, so every command still works.
  2. The next `git worktree add` inside that submodule records the path from the NEW worktree admin
     dir (.git/modules/<rel>/worktrees/<name>, three levels deeper than the shared git dir) and
     points it at that lane, e.g. `../../../../../../../../<lane>/Engine/Plugins/log.cc`, then fails
     itself (exit 128).
  3. From then on every git command in the primary checkout is fatal:
     cannot chdir to '../../../../../../../../<lane>/...'

Two traps are encoded here:

  - Reading through git does not work in the broken state. git resolves the checkout it is started
    in BEFORE it looks at its own arguments, so `git config --file <abs> --get core.worktree` dies
    with the same "cannot chdir". This module reads the file instead.
  - Writing must not use a broken checkout as cwd, for the same reason: `git config --file` runs
    from a directory outside every repository.
"""

from __future__ import annotations

import tempfile
from pathlib import Path
from ya_tools import launch  # the one place this tooling records a child process

CORE_SECTION = "[core]"
CORE_KEY = "worktree"
CORE_WORKTREE = f"core.{CORE_KEY}"


def safe_cwd() -> Path:
    """A directory outside every repository, for commands that must not resolve a checkout."""
    return Path(tempfile.gettempdir())


def git_dir(primary: Path, rel: str) -> Path:
    """A submodule's shared git dir: <primary>/.git/modules/<rel>.

    Derived from the layout instead of asked of git: in the state this module repairs, every command
    in that checkout fails before it can answer.
    """
    return Path(primary) / ".git" / "modules" / rel


def value_for(rel: str) -> str:
    """The only arithmetic: <rel> seen from the shared git dir.

    From <primary>/.git/modules/<rel> reaching <primary> costs two levels (".git", "modules") plus one
    per component of rel, so Engine/Plugins/log.cc is five "..". Never count up from a worktree admin
    dir (three levels deeper) and never copy a worktree path: an adhoc lane would end up naming itself.
    """
    depth = 2 + len(Path(rel).parts)
    return "/".join([".."] * depth + [rel])


def _entries(text: str):
    """(section, key, value) for one git-config text, comments and blanks skipped."""
    section = ""
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "#;":
            continue
        if line[0] == "[":
            section = line
            continue
        if "=" not in line:
            continue
        key, _, value = line.partition("=")
        yield section, key.strip().lower(), value.strip()


def read_from_file(config: Path, key: str = CORE_KEY) -> str | None:
    """`key` from the `[core]` section of a config file, or None when unset.

    Parsed, not asked of git -- see the module docstring. Last value wins, like git.
    """
    try:
        text = Path(config).read_text()
    except OSError:
        return None
    value = None
    wanted = key.lower()
    for section, entry, entry_value in _entries(text):
        if section == CORE_SECTION and entry == wanted:
            value = entry_value
    return value


def normalize(primary: Path, rel: str) -> str | None:
    """Point one submodule's shared config at its primary checkout; a note when it changed.

    Idempotent. Writing uses `git config --file` (not `git --git-dir=<broken>`: git chdir's into the
    worktree first and dies there) from safe_cwd(); reading goes through value_for, so the writer and
    the reader cannot drift apart.
    """
    config = git_dir(primary, rel) / "config"
    if not config.is_file():
        return None
    wanted = value_for(rel)
    current = read_from_file(config)
    if current == wanted:
        return None
    result = launch.run(
        ["git", "config", "--file", str(config), CORE_WORKTREE, wanted],
        cwd=str(safe_cwd()),
        text=True,
        capture_output=True,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip().splitlines()[-1:] or [f"exit {result.returncode}"]
        return f"{rel}: could not write {CORE_WORKTREE} ({detail[0]})"
    return f"{rel}: {CORE_WORKTREE} {current or '<unset>'} -> {wanted}"


def normalize_all(primary: Path, rels: list[str]) -> list[str]:
    """Normalize every listed submodule; returns the notes for the ones that changed."""
    notes: list[str] = []
    for rel in rels:
        note = normalize(primary, rel)
        if note:
            notes.append(note)
    return notes


def probe(checkout: Path) -> str | None:
    """None when this path is a git checkout that resolves, else a one-line reason.

    Read-only. It fails exactly when a broken core.worktree makes git chdir somewhere that does not
    exist -- the state that used to read as view=ok until somebody ran git by hand.
    """
    checkout = Path(checkout)
    if not (checkout / ".git").exists():
        return None
    result = launch.run(
        ["git", "rev-parse", "--show-toplevel"],
        cwd=str(checkout),
        text=True,
        capture_output=True,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip().splitlines()[-1:] or [f"exit {result.returncode}"]
        return detail[0]
    top = result.stdout.strip()
    if not top:
        return "rev-parse --show-toplevel printed nothing"
    if Path(top).resolve() != checkout.resolve():
        return f"resolves to {top}, not {checkout}"
    return None


def submodule_paths(checkout: Path) -> list[str]:
    """Every submodule path `.gitmodules` declares, sorted -- read from the file, not from git."""
    try:
        text = (Path(checkout) / ".gitmodules").read_text()
    except OSError:
        return []
    paths = []
    for section, key, value in _entries(text):
        if section.startswith('[submodule "') and key == "path" and value not in paths:
            paths.append(value)
    return sorted(paths)
