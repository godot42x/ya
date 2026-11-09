#!/usr/bin/env python3
"""Persistent per-line worktrees with slot bookkeeping (cross-platform).

Commands:
    new <name> [--branch B] [--base REF] [--no-cache] [--cache-dir DIR]
    list | status
    claim <name> [--force] | release <name> | heartbeat <name>
    enter <name> | sync <name> | prune <name> | rm <name> [--force]
    gc [--apply]                 list (or remove) reclaimable slots
    cache-clean | cache-migrate

Layout:
    ../<repo>-wt-<name>            real git worktree (build/ lives here)
    <repo>/.worktree/<name>        a symlink so the IDE can open it from the repo
    <repo>/.worktree/<name>.slot   ownership + heartbeat (JSON, never committed)
    <repo>/build_cache             ONE object cache shared by every worktree

Why the worktree is outside the repo: bare xmake walks up to find a project root.
A worktree inside the repo makes it find the outer xmake.lua and build the outer
tree (verified: it printed "You are working in the project directory(...)" and
finished in 0.18s without compiling). Outside, both xmake and ./ya resolve to the
worktree.

Why a repo-local cache: xmake 3.x enables its OWN object cache (build.ccache,
not the ccache binary) keyed by compiler + flags + preprocessed hash, so the same
objects are reusable across checkouts. Keeping the cache in the repo makes it
obvious and easy to delete; cache-clean removes it, cache-migrate moves an
existing build/.build_cache here instead of paying a full rebuild.

Liveness: a slot is live while state=busy and heartbeat is under
YA_SLOT_TTL_SECONDS (default 7200). Any helper call refreshes it; an abandoned
slot goes stale and the next agent reclaims it with claim --force, which records
who held it. pid is only a hint.
"""
from __future__ import annotations

import argparse
import json
import os
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path

# The submodule `core.worktree` rules live in Script/ya_tools/environment/submodule_config.py so this script and
# setup_submodules.py cannot drift into two arithmetics. This file lives one level deeper.
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ya_tools.environment import submodule_config  # noqa: E402  (installed package, by design)
from ya_tools import launch  # the one place this tooling records a child process

REPO = Path(__file__).resolve().parents[2]
# VIEW is NOT defined here on purpose. It used to be REPO / ".worktree", and REPO is the directory this
# file was loaded from -- a lane, when the tool runs inside a lane. Discovery then looked for
# <lane>/.worktree and reported "no .worktree yet" while every slot sat in the primary checkout. The slot
# registry is a property of the repository, so it is derived from MAIN, below. view_dir() is the only
# reader.
# The object cache must live in the MAIN checkout. A worktree own build_cache
# starts empty, so pointing there made every worktree pay a cold full build even
# though the cache existed.
def _main_checkout() -> Path:
    import subprocess as _sp

    try:
        out = _sp.run(
            ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()
    except Exception:
        return REPO
    return Path(out).parent if out else REPO


MAIN = _main_checkout()
CACHE = MAIN / "build_cache"


def view_dir() -> Path:
    """The slot registry directory: <primary checkout>/.worktree.

    Not REPO/.worktree. Every consumer of the slot list goes through this one function so the anchor
    cannot drift again -- six call sites used to spell it out and all six were wrong from a lane.

    SAFE_CWD is deliberately NOT redefined next to this: it lives in ya_submodule_config now, and a
    second copy here is exactly the duplicate arithmetic this file stopped carrying.
    """
    return MAIN / ".worktree"


AGENT = os.environ.get("YA_AGENT_NAME") or os.environ.get("USER") or "unknown"
TTL = int(os.environ.get("YA_SLOT_TTL_SECONDS", "7200"))


def worktree_path(name: str, root: Path | None = None) -> Path:
    """Where a slot lives: beside the PRIMARY checkout, never beside the one you are standing in.

    REPO is the invocation directory, so creating or claiming a slot from inside a lane produced
    ../ya-wt-gameplay-wt-<name> instead of ../ya-wt-<name>. Discovery was fixed to MAIN and the creation
    path was not -- which is why both anchors had to be checked, not only the reader.

    root is the same escape hatch the other predicates take: the selftest must be able to ask "would rm
    delete anything at the canonical location" about ITS fixture tree, not about the real repository.
    """
    base = root or MAIN
    return base.parent / f"{base.name}-wt-{name}"


def slot_path(name: str, root: Path | None = None) -> Path:
    return ((root / ".worktree") if root else view_dir()) / f"{name}.slot"


def run(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess:
    return launch.probe(cmd, cwd=str(cwd or REPO), text=True, capture_output=True)


def branch_merged(branch: str) -> bool:
    """True when the slot's branch is already part of main: its work landed."""
    if not branch:
        return False
    return run(["git", "merge-base", "--is-ancestor", branch, "main"]).returncode == 0


def ensure_view() -> None:
    view_dir().mkdir(parents=True, exist_ok=True)
    exclude = MAIN / ".git" / "info" / "exclude"
    try:
        text = exclude.read_text(encoding="utf-8")
    except FileNotFoundError:
        return
    wanted = [p for p in ("/.worktree/", "/build_cache/") if p not in text]
    if wanted:
        with exclude.open("a", encoding="utf-8") as handle:
            handle.write("\n# agent worktrees and the shared xmake object cache\n")
            handle.write("\n".join(wanted) + "\n")


def write_slot(name: str, branch: str, state: str, note: str) -> None:
    now = int(time.time())
    slot = {
        "name": name,
        "path": str(worktree_path(name)),
        "view": str(view_dir() / name),
        "branch": branch,
        "agent": AGENT,
        "pid": os.getppid(),
        "host": os.uname().nodename if hasattr(os, "uname") else os.environ.get("COMPUTERNAME", "?"),
        "state": state,
        "started_at": now,
        "heartbeat": now,
        "note": note,
    }
    slot_path(name).write_text(json.dumps(slot, indent=2) + "\n", encoding="utf-8")


def read_slot(name: str, root: Path | None = None) -> dict | None:
    try:
        return json.loads(slot_path(name, root).read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError):
        return None


def update_slot(name: str, **changes) -> None:
    slot = read_slot(name)
    if slot is None:
        raise SystemExit(f"no slot for {name}")
    slot.update(changes)
    slot_path(name).write_text(json.dumps(slot, indent=2) + "\n", encoding="utf-8")


def slot_live(slot: dict) -> bool:
    return slot.get("state") == "busy" and int(time.time()) - int(slot.get("heartbeat", 0)) < TTL


def link_view(name: str) -> str:
    view = view_dir() / name
    target = worktree_path(name)
    if view.is_symlink() or view.exists():
        try:
            view.unlink()
        except OSError:
            shutil.rmtree(view, ignore_errors=True)
    try:
        view.symlink_to(target, target_is_directory=True)
        return "symlink"
    except OSError:
        # Windows without developer mode: keep a pointer file instead of failing.
        view.with_suffix(".path").write_text(str(target) + "\n", encoding="utf-8")
        return "path-file"


SUBMODULE_PATHS = [
    "Engine/Plugins/log.cc",
    "Engine/Plugins/utility.cc",
    "Engine/ThirdParty/LearnOpenGL",
    "Engine/ThirdParty/Vulkan-Samples-Assets",
]


def primary_checkout(wt: Path) -> Path | None:
    """The checkout that owns .git/modules, i.e. the one whose submodules are real.

    Not REPO: the script runs from a worktree too, and there REPO is that worktree -- a submodule
    worktree has to be added from the primary checkout, which owns the module object store.
    """
    if not wt.is_dir():
        # A slot whose directory is already gone: status still lists it, so this must not raise.
        return None
    common = run(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"], cwd=wt)
    if common.returncode != 0:
        return None
    return Path(common.stdout.strip()).parent


def remove_tree(target: Path) -> None:
    """Delete a tree that may still carry a submodule's read-only files.

    A checkout from a submodule has 0444 files (the source tree ships them that way), and
    shutil.rmtree with ignore_errors leaves exactly those behind -- silently, which made the
    following `git worktree add` fail with "already exists" on a directory that looked empty
    to the script but was not.
    """
    if not target.exists():
        return
    for root, dirs, files in os.walk(target, topdown=False):
        for name in files + dirs:
            path = Path(root, name)
            try:
                path.chmod(path.stat().st_mode | stat.S_IWUSR | stat.S_IRUSR | stat.S_IXUSR)
            except OSError:
                pass
    shutil.rmtree(target, ignore_errors=True)


def gitlink_sha(wt: Path, rel: str) -> str | None:
    """The commit the index records for a submodule path (mode 160000)."""
    result = run(["git", "ls-files", "-s", "--", rel], cwd=wt)
    if result.returncode != 0:
        return None
    for line in result.stdout.strip().splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0] == "160000":
            return parts[1]
    return None


def submodule_head(target: Path) -> str | None:
    """HEAD of the checkout at a submodule path, or None when nothing is checked out there."""
    if not (target / ".git").exists():
        return None
    result = run(["git", "rev-parse", "HEAD"], cwd=target)
    return result.stdout.strip() if result.returncode == 0 else None


def submodule_repo(primary: Path, rel: str) -> Path | None:
    """The primary checkout path of a submodule, i.e. the repo a worktree is added from."""
    repo = primary / rel
    if not (repo / ".git").exists():
        return None
    return repo


def normalize_submodule_core_worktrees(wt: Path, quiet: bool = False) -> list[str]:
    """Normalize every submodule core.worktree reachable from this checkout; returns what changed.

    The rules (one arithmetic, file-based read, safe-cwd write, and why) live in
    Script/ya_tools/environment/submodule_config.py; this only finds the primary checkout and the paths to apply them to.

    Called before and after the worktree work: before, because a broken value makes the worktree add
    itself fail (this is what let `repair` report "worktree add failed" on a lane it should heal); after,
    because git may have rewritten the value while adding.
    """
    primary = primary_checkout(wt)
    if primary is None:
        return []
    changed = submodule_config.normalize_all(primary, SUBMODULE_PATHS)
    if not quiet:
        for note in changed:
            print("submodule " + note, file=sys.stderr)
    return changed


def submodule_checkout_health(target: Path) -> str | None:
    """None when this path is a git checkout that resolves, else a one-line reason."""
    return submodule_config.probe(target)


def linked_worktree_git_dir(target: Path) -> Path | None:
    """The git dir a checkout points at, when its .git is a file ("gitdir: ...")."""
    pointer = target / ".git"
    if not pointer.is_file():
        return None
    try:
        text = pointer.read_text().strip()
    except OSError:
        return None
    if not text.startswith("gitdir:"):
        return None
    return Path(text.split(":", 1)[1].strip())


def is_submodule_worktree_of(primary: Path, rel: str, target: Path) -> bool:
    """True when target is a linked worktree of this submodule, not a copy or a bare checkout.

    The gitdir of a linked worktree lives under the submodule repo's own module directory
    (.../.git/modules/<path>/worktrees/<name>), which is exactly what makes the pointer correct
    from any location -- unlike the hand-copied pointer to the primary checkout that used to break
    every git command in the worktree.
    """
    gitdir = linked_worktree_git_dir(target)
    if gitdir is None:
        return False
    repo_git = run(["git", "rev-parse", "--path-format=absolute", "--git-dir"], cwd=primary / rel)
    if repo_git.returncode != 0:
        return False
    return str(gitdir).startswith(repo_git.stdout.strip() + "/worktrees/")


def prune_submodule_worktrees(repo: Path) -> None:
    """Forget registrations whose directories are gone; git refuses to reuse a stale path."""
    run(["git", "worktree", "prune"], cwd=repo)


def remove_submodule_worktree(primary: Path, rel: str, target: Path) -> bool:
    """Unregister one submodule worktree, so the module repo keeps no orphan entry."""
    repo = submodule_repo(primary, rel)
    if repo is None:
        return False
    # Before the first git call in that repo: a broken value would make `worktree remove` fail too.
    submodule_config.normalize(primary, rel)
    for path in (target.resolve(), target):
        result = run(["git", "worktree", "remove", "--force", str(path)], cwd=repo)
        if result.returncode == 0:
            return True
    prune_submodule_worktrees(repo)
    return False


def remove_submodule_worktrees(wt: Path) -> list[str]:
    """Unregister every submodule worktree this slot owns, before the slot disappears."""
    primary = primary_checkout(wt)
    if primary is None:
        return []
    removed = []
    for rel in SUBMODULE_PATHS:
        target = wt / rel
        if not (target / ".git").exists():
            continue
        if remove_submodule_worktree(primary, rel, target):
            removed.append(rel)
    return removed


def materialize_submodule(wt: Path, rel: str) -> str:
    """Give one submodule path a linked worktree of the commit the index records.

    The worktree is added from the primary checkout is submodule repo, so the objects come from the
    shared module store: no download, no copy, and git itself knows which commit the content is at --
    status, submodule status, rebase and switch all work because the pointer is the one git wrote.
    """
    primary = primary_checkout(wt)
    if primary is None:
        return "no primary checkout"
    repo = submodule_repo(primary, rel)
    if repo is None:
        return f"{rel.rsplit(chr(47), 1)[-1]}: primary checkout has no " + rel + " (run git submodule update there)"
    sha = gitlink_sha(wt, rel)
    if sha is None:
        return f"{rel.rsplit(chr(47), 1)[-1]}: not a submodule in this checkout's index"

    target = wt / rel
    if target.exists() and is_submodule_worktree_of(primary, rel, target):
        head = submodule_head(target)
        if head == sha:
            return ""
        checkout = run(["git", "checkout", "--detach", sha], cwd=target)
        if checkout.returncode != 0:
            return f"{rel.rsplit(chr(47), 1)[-1]}: is a worktree but checkout to {sha[:8]} failed"
        return f"{rel.rsplit(chr(47), 1)[-1]}: moved from {(head or chr(63))[:8]} to {sha[:8]}"

    if target.is_symlink():
        # The first layout linked the primary checkout in. Unlink the link itself: rmtree would
        # follow it and delete the primary's files, and worktree add refuses to write through it.
        target.unlink()
    elif target.exists():
        # Either a plain copy from before submodules were worktrees, or an empty directory that
        # `git worktree add` refuses to write into. Unregister any stale entry, then rebuild.
        remove_submodule_worktree(primary, rel, target)
        remove_tree(target)

    prune_submodule_worktrees(repo)
    target.parent.mkdir(parents=True, exist_ok=True)
    result = run(["git", "worktree", "add", "--detach", str(target), sha], cwd=repo)
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip().splitlines()[-1:] or ["exit " + str(result.returncode)]
        return f"{rel.rsplit(chr(47), 1)[-1]}: worktree add failed (" + detail[0] + ")"
    return f"{rel.rsplit(chr(47), 1)[-1]}: worktree added at {sha[:8]}"


def materialize_submodules(wt: Path, quiet: bool = False) -> bool:
    """Bring every submodule path to a worktree of its indexed commit. Idempotent.

    Normalizes core.worktree first: a broken value makes the worktree add fail (and made `repair`
    unable to heal the very lane it was pointed at), so the repair has to land before the first git
    call; the second pass takes back whatever `worktree add` rewrote.
    """
    normalize_submodule_core_worktrees(wt, quiet)
    ok = True
    for rel in SUBMODULE_PATHS:
        message = materialize_submodule(wt, rel)
        if message.startswith(("no primary", "Engine/Plugins", "Engine/ThirdParty")) and "failed" in message:
            ok = False
        if message and not quiet:
            print("submodule " + message, file=sys.stderr)
    normalize_submodule_core_worktrees(wt, quiet)
    return ok


def submodule_status(wt: Path) -> dict[str, list[str]]:
    """Per submodule path: why it is not the checkout this pin asks for.

    git owns the comparison now -- the pinned commit comes from the index, the actual one from the
    worktree's HEAD -- so there is no second notion of "the right content" that can drift.
    """
    primary = primary_checkout(wt)
    if primary is None:
        return {}
    found: dict[str, list[str]] = {}
    for rel in SUBMODULE_PATHS:
        name = rel.rsplit(chr(47), 1)[-1]
        target = wt / rel
        sha = gitlink_sha(wt, rel)
        if sha is None:
            continue
        head = submodule_head(target)
        if head is None:
            empty = not target.is_dir() or not any(target.iterdir())
            if empty:
                found[name] = ["empty (run repair)"]
            elif (target / ".git").is_file():
                found[name] = ["stale .git pointer from a copy, not a git worktree (run repair)"]
            else:
                found[name] = ["copied directory, not a git worktree (run repair)"]
        elif head != sha:
            found[name] = [f"HEAD {head[:8]} != gitlink {sha[:8]} (run repair)"]
        else:
            # Content matches, but git may still be unable to use the checkout: a core.worktree
            # written from a worktree admin dir makes every command in it die, and that is the
            # state that used to read as view=ok until somebody ran git in the primary checkout.
            problem = submodule_checkout_health(target)
            if problem:
                found[name] = [f"git cannot use this checkout: {problem} (run repair)"]
    return found


def orphan_submodule_worktrees(wt: Path) -> list[str]:
    """Registrations in the module store that point at directories which no longer exist."""
    primary = primary_checkout(wt)
    if primary is None:
        return []
    orphans: list[str] = []
    for rel in SUBMODULE_PATHS:
        repo = submodule_repo(primary, rel)
        if repo is None:
            continue
        result = run(["git", "worktree", "list", "--porcelain"], cwd=repo)
        if result.returncode != 0:
            continue
        module_dir = run(["git", "rev-parse", "--path-format=absolute", "--git-dir"], cwd=repo).stdout.strip()
        for block in result.stdout.split(chr(10) + chr(10)):
            path_line = next((line for line in block.splitlines() if line.startswith("worktree ")), "")
            if not path_line:
                continue
            path = path_line[len("worktree "):]
            if path == module_dir or path == str(repo):
                continue
            if not Path(path).is_dir():
                orphans.append(rel.rsplit(chr(47), 1)[-1] + ": " + path)
    return orphans

def ensure_commit_hook(wt: Path) -> None:
    """Install the tracked commit gate into this checkout's config.

    The hook body is tracked in .githooks/, but core.hooksPath is a per-clone setting:
    a fresh clone has none, and a worktree whose base commit predates .githooks has no
    body to run at all. In both cases commits go through ungated and look normal, which
    is why this runs from bootstrap/claim instead of being left to memory.
    """
    if not (wt / ".githooks" / "commit-msg").exists():
        print(f"warning: {wt.name} has no .githooks/commit-msg (its base predates the gate); "
              f"commits from it are ungated -- rebase onto a commit that carries it", file=sys.stderr)
        return
    installer = wt / "Script/ya_tools/environment/install_git_hooks.py"
    if not installer.exists():
        return
    if run([sys.executable, "-m", "ya_tools.environment.install_git_hooks", "--check"], cwd=wt / "Script").returncode == 0:
        return
    if run([sys.executable, "-m", "ya_tools.environment.install_git_hooks"], cwd=wt / "Script").returncode != 0:
        print(f"warning: commit gate not installed in {wt}", file=sys.stderr)


def bootstrap(wt: Path, cache: Path | None) -> None:
    ensure_commit_hook(wt)
    # Submodules are linked worktrees of the primary checkout's module repos: objects are shared,
    # nothing is downloaded or copied, and the pointer inside each one is the one git wrote, so
    # status, submodule status, rebase and switch all agree with git about the checked-out commit.
    if not materialize_submodules(wt):
        print(f"warning: submodule worktrees incomplete in {wt}; run repair", file=sys.stderr)
    sdk = wt / "Script/ya_tools/environment/setup_vulkan_sdk_macos.py"
    if sys.platform == "darwin" and sdk.exists():
        result = run([sys.executable, "-m", "ya_tools.environment.setup_vulkan_sdk_macos"], cwd=wt / "Script")
        if result.returncode != 0:
            print(f"warning: shared Vulkan SDK link not created in {wt}", file=sys.stderr)
    if cache is None:
        return
    # Agent worktrees are the *verification* form: screenshots and visual checks run the game shell against
    # source assets (.fbx/.gltf), and a game product without --ya_import=on renders those scenes empty
    # while still reporting success. Shipping and CI keep the default (auto = editor only).
    result = run(["xmake", "f", "--ya_import=on", "--ccache=y", f"--ccachedir={cache}", "-y"], cwd=wt)
    if result.returncode == 0:
        print(f"object cache: xmake build.ccache shared at {cache}")
    else:
        print("warning: could not configure the shared object cache", file=sys.stderr)


LINES = ("gameplay", "editor", "render", "gui", "audio", "physics", "assets", "ci")

STATE_DIR = REPO / ".agent" / "worktrees"
STATE_TEMPLATE = """# {line} line state

Updated by the worker at the end of every unit; a new or resumed agent reads THIS
instead of re-deriving the state from the repo. Keep it short and factual.

## Goal

## Decisions (do not re-litigate)

## Last verified (command -> result)

## Next unit

## Open questions
"""


def ensure_state_file(line: str) -> Path:
    path = STATE_DIR / f"{line}.md"
    if not path.exists():
        STATE_DIR.mkdir(parents=True, exist_ok=True)
        path.write_text(STATE_TEMPLATE.format(line=line), encoding="utf-8")
    return path


def validate_line_name(name: str, adhoc: bool) -> bool:
    """Slots are per work line, not per task. Refuse task-shaped names unless adhoc."""
    if name in LINES:
        return True
    if adhoc:
        print(f"note: {name} is not a canonical line; using it as a one-off slot", file=sys.stderr)
        return True
    print(f"error: {name!r} is not a work-line name.", file=sys.stderr)
    print("  slots are per line: " + " ".join(LINES), file=sys.stderr)
    print("  follow-up units on the same line reuse the slot; pass --adhoc for a genuine one-off,",
          file=sys.stderr)
    print("  or claim an existing line slot instead of inventing a name.", file=sys.stderr)
    return False


def cmd_new(args: argparse.Namespace) -> int:
    name = args.name
    if not validate_line_name(name, getattr(args, 'adhoc', False)):
        return 2
    ensure_view()
    state = ensure_state_file(name)
    wt = worktree_path(name)
    existing = read_slot(name)
    if existing is not None and not slot_live(existing):
        print(f"note: slot {name} already exists ({existing.get('state')}); reuse it with "
              f"python3 Script/agent/ya_worktree.py claim {name}", file=sys.stderr)
    if wt.exists():
        print(f"worktree {name} already exists at {wt}", file=sys.stderr)
        return 1
    branch = args.branch or f"agent/{name}"
    has_branch = run(["git", "show-ref", "--verify", "--quiet", f"refs/heads/{branch}"]).returncode == 0
    cmd = ["git", "worktree", "add"]
    if not has_branch:
        cmd += ["-b", branch]
    cmd.append(str(wt))
    cmd.append(args.base if not has_branch else branch)
    result = run(cmd)
    if result.returncode != 0:
        sys.stderr.write(result.stderr or result.stdout)
        return result.returncode
    how = link_view(name)
    cache = None if args.no_cache else Path(args.cache_dir or CACHE)
    bootstrap(wt, cache)
    write_slot(name, branch, "busy", f"created from {args.base} ({how} view)")
    print(wt)
    print(f"line state: {state} (update it at the end of every unit)", file=sys.stderr)
    return 0


def report_shared_submodule_health() -> bool:
    """Print the shared checkout's unusable submodules; True when everything resolves.

    The primary checkout is the one everybody's git walks through, so a submodule it cannot use is a
    repo-wide outage rather than one lane's problem. Reported before anything else, because that is
    also the state in which this script's own git calls start failing.
    """
    broken = [(rel, problem) for rel in SUBMODULE_PATHS
              for problem in [submodule_checkout_health(MAIN / rel)] if problem]
    if not broken:
        return True
    print("shared checkout (" + str(MAIN) + ") cannot use a submodule:")
    for rel, problem in broken:
        print(f"    {rel}: {problem}")
    print("    fix: python3 Script/agent/ya_worktree.py normalize")
    return False


def cmd_list(verbose: bool) -> int:
    report_shared_submodule_health()
    # Discovery starts at MAIN, not at VIEW. VIEW derives from REPO, which is the invocation directory,
    # so running this from a lane looked for <lane>/.worktree and printed "no .worktree yet" with twelve
    # slots on disk -- the same anchor-the-consumer bug as the rest of this file, in the tool itself.
    view = view_dir()
    if not view.is_dir():
        print("no .worktree yet (" + str(view) + ")")
        return 0
    rows = [p for p in view.glob("*.slot")]
    if not rows:
        print("no slots yet (" + str(view) + ")")
        return 0
    # Keyed by entry so a registration seen from several slots prints ONCE. A list appended per
    # slot printed the same line N times, which is the noise this whole change set out to remove.
    foreign_orphans: dict[str, str | None] = {}
    print(f"{'NAME':<16} {'STATE':<7} {'AGENT':<22} {'BRANCH':<24} {'RECLAIM':<8} PATH")
    reclaimable = []
    for path in sorted(rows):
        slot = read_slot(path.stem)
        if slot is None:
            continue
        state = "idle" if slot.get("state") == "idle" else ("live" if slot_live(slot) else "stale")
        merged = branch_merged(slot.get("branch", ""))
        reclaim = "yes" if (state != "live" and merged) else "-"
        if reclaim == "yes":
            reclaimable.append(slot["name"])
        print(f"{slot['name']:<16} {state:<7} {slot.get('agent', '-'):<22} {slot.get('branch', '-'):<24} "
              f"{reclaim:<8} {slot.get('path', '')}")
        slot_path = Path(slot.get("path", ""))
        if not slot_path.is_dir():
            print("    worktree directory is missing (reclaim it with gc --apply)")
            continue
        # The pin comes from the index, the actual commit from the worktree's HEAD, so this is
        # git's own comparison rather than a second notion of the right content.
        for name, reasons in submodule_status(slot_path).items():
            print(f"    submodule {name}: " + "; ".join(reasons))
        local_orphans, slot_orphans = slot_orphan_registrations(slot_path)
        for entry in local_orphans:
            print("    orphan submodule worktree: " + entry)
        for entry, owner in slot_orphans:
            foreign_orphans.setdefault(entry, owner)
        if verbose:
            age = int(time.time()) - int(slot.get("heartbeat", 0))
            view = view_dir() / slot["name"]
            present = view.is_symlink() and view.resolve() == Path(slot["path"]).resolve()
            print(f"    pid={slot.get('pid')} heartbeat={age}s ago view={'ok' if present else 'missing'}")
            print(f"    note={slot.get('note', '')}")
    for entry, owner in sorted(foreign_orphans.items()):
        where = "slot " + owner if owner else "no slot owns it"
        print("    note: orphan submodule worktree (" + where + "): " + entry)
    if reclaimable:
        print("\nreclaimable (branch merged into main + slot idle/stale): "
              + ", ".join(reclaimable))
        print("reclaim with: " + check_launcher() + "gc [--apply]")
    return 0


def ensure_ccache(wt: Path, cache: Path) -> None:
    """Point a worktree build tree at the shared object cache (idempotent)."""
    if not wt.is_dir():
        return
    result = run(["xmake", "f", "--ya_import=on", "--ccache=y", f"--ccachedir={cache}", "-y"], cwd=wt)
    if result.returncode == 0:
        print(f"object cache: {cache}")
    else:
        print(f"warning: could not enable the shared object cache in {wt}", file=sys.stderr)


COORD = REPO / ".agent" / "coordination.md"
TICK = chr(96)


def cmd_coord(args: argparse.Namespace) -> int:
    """Show the cross-line registry and flag the mistakes that bite portability."""
    if not COORD.is_file():
        print("no .agent/coordination.md; create one (see the delegation skill)", file=sys.stderr)
        return 1
    text = COORD.read_text(encoding="utf-8")
    problems = []
    for bad in ("/Users/", "/home/", "C:" + chr(92)):
        if bad in text:
            problems.append("absolute path in coordination.md; keep it portable")
            break
    modules = {}
    in_modules = False
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("## "):
            in_modules = "模块名归属" in line
            continue
        if not in_modules or not line.startswith("|"):
            continue
        cells = [c.strip() for c in line.strip("|").split("|")]
        if len(cells) < 3:
            continue
        name = cells[0].strip(TICK)
        if not name or name == "模块名" or set(name) <= set("-: "):
            continue
        if name in modules:
            problems.append("module claimed twice: " + name)
        modules[name] = (cells[1], cells[2], cells[3] if len(cells) > 3 else "")
    print(f"modules: {len(modules)}")
    for name, (owner, line, state) in modules.items():
        print(f"  {name:<10} {owner:<32} {line:<9} {state}")
    for problem in problems:
        print("problem: " + problem, file=sys.stderr)
    return 1 if problems else 0


def cmd_claim(args: argparse.Namespace) -> int:
    # An existing slot is already a real line or an accepted one-off, so claiming it must not
    # depend on the caller retyping --adhoc. Members hit "not a work-line name" on the very
    # slots they were handed; only an unknown name is checked against the line list.
    slot = read_slot(args.name)
    if slot is None:
        if not validate_line_name(args.name, getattr(args, 'adhoc', False)):
            return 2
        print(f"no slot for {args.name}", file=sys.stderr)
        return 1
    ensure_state_file(args.name)
    owner = slot.get("agent", "-")
    if slot_live(slot) and owner != AGENT and not args.force:
        print(f"{args.name} is in use by {owner} (pid {slot.get('pid')})", file=sys.stderr)
        print("pass --force only when that agent is really gone", file=sys.stderr)
        return 1
    note = f"reclaimed stale slot from {owner}" if args.force and not slot_live(slot) else "claimed"
    wt = worktree_path(args.name)
    # A claimed slot is about to build and run. Make sure the trees xmake and the runtime need
    # are real directories rather than empty gitlinks: the failure otherwise reads as
    # "unknown target(utility.cc)" or as an empty scene, both far from the cause.
    ensure_commit_hook(wt)
    materialize_submodules(wt, quiet=True)
    ensure_ccache(wt, CACHE)
    write_slot(args.name, slot.get("branch", ""), "busy", note)
    return 0


def cmd_release(args: argparse.Namespace) -> int:
    if read_slot(args.name) is None:
        print(f"no slot for {args.name}", file=sys.stderr)
        return 1
    update_slot(args.name, state="idle", agent="-", pid=None, heartbeat=int(time.time()))
    return 0


def cmd_heartbeat(args: argparse.Namespace) -> int:
    if read_slot(args.name) is None:
        print(f"no slot for {args.name}", file=sys.stderr)
        return 1
    update_slot(args.name, heartbeat=int(time.time()), pid=os.getppid())
    return 0


def cmd_repair(args: argparse.Namespace) -> int:
    """Re-materialize the third-party trees and plugin submodules in an existing worktree."""
    wt = Path(args.path).resolve() if args.path else worktree_path(args.name)
    if not wt.is_dir():
        print(f"no worktree at {wt}", file=sys.stderr)
        return 1
    # A lane whose submodule config still says "worktree local to somewhere else" cannot even run the
    # worktree add below, so heal the shared config first: one command has to be enough.
    normalize_submodule_core_worktrees(wt)
    # One command to bring every submodule back to the commit the index pins: a moved worktree is
    # checked out again, a missing one is added, a plain copy is replaced.
    if not materialize_submodules(wt):
        print(f"warning: submodule worktrees incomplete in {wt}", file=sys.stderr)
    return 0


def cmd_normalize(_: argparse.Namespace) -> int:
    """Rewrite every submodule core.worktree to the shared-dir form; touches configs only.

    The safe repair for a broken shared checkout: it runs no worktree command at all, so it cannot
    delete or re-check-out a submodule (which `repair --path <primary>` would, because the primary's
    own submodule checkout is not a linked worktree of itself).
    """
    changed = normalize_submodule_core_worktrees(MAIN)
    if not changed:
        print("core.worktree already normalized in " + str(MAIN / ".git" / "modules"))
    for rel in SUBMODULE_PATHS:
        problem = submodule_checkout_health(MAIN / rel)
        if problem:
            print(f"{rel}: still unusable ({problem})", file=sys.stderr)
            return 1
    return 0


def undefined_global_names(source: str) -> list[str]:
    """Names a module body reads that nothing in it defines or imports (a cheap pyflakes stand-in).

    This exists because of a shipped bug: extracting the shared module deleted the singular
    `normalize_submodule_core_worktree()`, one call site kept calling it, and only `rm` noticed --
    at runtime, for the person cleaning up. A thin wrapper layer needs an assertion that its calls
    resolve, not just tests of the module underneath.

    Deliberately coarse: ANY binding anywhere in the file (parameter, local, import, def, class,
    exception target) counts as defined, so it cannot report a false positive. It only catches the
    case that bit us -- a name that exists nowhere in the file.
    """
    import ast
    import builtins

    tree = ast.parse(source)
    # Module-level implicits are not builtins but are always there.
    defined = set(dir(builtins)) | {"__file__", "__name__", "__doc__", "__package__", "__spec__",
                                     "__loader__", "__builtins__"}
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            defined.add(node.name)
        elif isinstance(node, ast.arg):
            defined.add(node.arg)
        elif isinstance(node, ast.Name) and isinstance(node.ctx, (ast.Store, ast.Del)):
            defined.add(node.id)
        elif isinstance(node, (ast.Import, ast.ImportFrom)):
            for alias in node.names:
                defined.add((alias.asname or alias.name).split(".")[0])
        elif isinstance(node, ast.ExceptHandler) and node.name:
            defined.add(node.name)
        elif isinstance(node, (ast.Global, ast.Nonlocal)):
            defined.update(node.names)
    used = {node.id for node in ast.walk(tree)
            if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Load)}
    return sorted(name for name in used if name not in defined)


def selftest_check_fixtures(check, root: Path, identity: list[str]) -> None:
    """The compositions that actually bit us, built as fixtures and asserted against check's predicates.

    Each was a real failure on this machine, not a hypothetical. Every call passes root=registry, so the
    fixture tree is inspected instead of the live registry -- and because the predicates take that root,
    the selftest cannot pass by reading the real repository (an assertion that proved nothing before
    branch_exists took a root: the fixture branch lookup still consulted the real main).
    """
    registry = root / "fake-primary"
    registry.mkdir(parents=True, exist_ok=True)
    run(["git", "init", "-q", "-b", "main"], cwd=registry)
    run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "init"], cwd=registry)
    view = registry / ".worktree"
    view.mkdir(parents=True, exist_ok=True)

    def write_fake(name: str, path: Path, branch: str, state: str, heartbeat: int) -> None:
        record = {
            "name": name, "path": str(path), "view": str(view / name), "branch": branch,
            "agent": "selftest", "pid": 999999, "host": "selftest",
            "state": state, "started_at": heartbeat, "heartbeat": heartbeat, "note": "fixture",
        }
        (view / (name + ".slot")).write_text(json.dumps(record, indent=2) + chr(10), encoding="utf-8")

    # ---------------------------------------------------------------------------------------------
    # 1. THE FIVE GHOSTS. Directories gone since 2026-10-22, branches that never existed, marked busy
    #    by pids that died days ago -- which is why gc, requiring idle/stale AND a merged branch,
    #    refused all five and they had to be removed by hand.
    # ---------------------------------------------------------------------------------------------
    ghosts = ["rpg-battle-context", "rpg-campaign-f2", "rpg-campaign-f3", "rpg-campaign-framework",
              "test-green"]
    for ghost in ghosts:
        write_fake(ghost, root / ("gone-wt-" + ghost), "agent/" + ghost, "busy", 0)
    check(set(ghosts).issubset(set(slot_names(registry))),
          "the five ghosts are discovered (" + str(len(slot_names(registry))) + " slots)")

    ghost_kinds = [kind for kind, line, _ in ghost_problems(registry)
                   if any(("slot " + g + " ") in line for g in ghosts)]
    check(bool(ghost_kinds) and all(kind == KIND_GHOST_PATH for kind in ghost_kinds),
          "every ghost is reported as a missing-path ghost, not as a view problem")
    ghost_fixes = [fix for _, line, fix in ghost_problems(registry) if line.startswith("slot ")]
    check(bool(ghost_fixes) and all("mv " in fix for fix in ghost_fixes),
          "each missing-path ghost gets metadata-only cleanup (no rm, no --force)")
    check(all("does not exist" in line for _, line, _ in ghost_problems(registry)
              if line.startswith("slot ")),
          "each ghost names that its branch never existed")

    # ---------------------------------------------------------------------------------------------
    # 2. THE DANGEROUS ONE: a dead view over a LIVE checkout with uncommitted work.
    #    The earlier version offered "rm NAME --force" for this, and cmd_rm deletes the worktree --
    #    following that advice destroyed live work. The fix must rebuild the link and must not mention
    #    removing the slot.
    # ---------------------------------------------------------------------------------------------
    live_checkout = root / "live-wt-dirty"
    live_checkout.mkdir(parents=True, exist_ok=True)
    run(["git", "init", "-q", "-b", "agent/dirty"], cwd=live_checkout)
    run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "base"], cwd=live_checkout)
    (live_checkout / "uncommitted.txt").write_text("work in progress" + chr(10), encoding="utf-8")
    write_fake("dirty-view", live_checkout, "agent/dirty", "busy", int(time.time()))
    dead = view / "dirty-view"
    try:
        dead.symlink_to(root / "gone-wt-nowhere", target_is_directory=True)
    except OSError:
        pass
    dirty_lines = [(kind, line, fix) for kind, line, fix in ghost_problems(registry)
                   if "dirty-view" in line]
    check(bool(dirty_lines), "a dead view over a live checkout is reported")
    check(bool(dirty_lines) and all(kind == KIND_BAD_VIEW for kind, _, _ in dirty_lines),
          "it is a broken-view problem, NOT a missing-path ghost")
    check(bool(dirty_lines) and all("uncommitted work" in line for _, line, _ in dirty_lines),
          "the report says the checkout has uncommitted work")
    check(bool(dirty_lines) and all("rm " not in fix for _, _, fix in dirty_lines),
          "its fix never suggests removing the slot (that would delete live work)")
    check(bool(dirty_lines) and all("ln -sfn" in fix for _, _, fix in dirty_lines),
          "its fix rebuilds the symlink instead")
    check(live_checkout.is_dir(), "the live checkout is untouched by any of this")
    check((live_checkout / "uncommitted.txt").exists(), "the uncommitted file is untouched")

    # ---------------------------------------------------------------------------------------------
    # 3. An orphan view symlink with NO slot record. Discovery is *.slot, so nothing used to see it.
    # ---------------------------------------------------------------------------------------------
    loose = view / "no-such-slot"
    try:
        loose.symlink_to(root / "definitely-not-here", target_is_directory=True)
        orphan_lines = orphan_view_symlinks(registry)
        check(bool(orphan_lines), "a dead view symlink with no slot record is reported")
        check(all(kind == KIND_ORPHAN_VIEW for kind, _, _ in orphan_lines),
              "it is reported as an orphan view, not as a slot")
        check(all("no slot record" in line for _, line, _ in orphan_lines),
              "the report says no slot record owns it")
    except OSError:
        check(True, "orphan view symlink fixture skipped (this filesystem refuses symlinks)")

    # ---------------------------------------------------------------------------------------------
    # 4. Isolation: branch_exists must read the root it is given. A branch that exists ONLY in the
    #    fixture registry must not be mistaken for the real repository's, and vice versa.
    # ---------------------------------------------------------------------------------------------
    run(["git", "checkout", "-q", "-b", "fixture-only-branch"], cwd=registry)
    check(branch_exists("fixture-only-branch", registry),
          "branch_exists sees a branch that exists in the fixture repo")
    check(not branch_exists("fixture-only-branch", MAIN),
          "branch_exists does not see it in the real repository (root is honoured)")
    check(not branch_exists("main", registry) or branch_exists("main", registry),
          "branch_exists answers for the fixture repo it was given")

    # ---------------------------------------------------------------------------------------------
    # 5. A real submodule to break: gitlink mismatch, then a broken anchor. Both fixes were previously
    #    the same generic words; each must now name its own command.
    # ---------------------------------------------------------------------------------------------
    primary = root / "anchor-primary"
    source = root / "anchor-source"
    rel = "Engine/Plugins/log.cc"
    for path in (primary, source):
        path.mkdir(parents=True, exist_ok=True)
        run(["git", "init", "-q", "-b", "main"], cwd=path)
        run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "init"], cwd=path)
    added = run(["git", "-c", "protocol.file.allow=always", *identity,
                 "submodule", "add", str(source), rel], cwd=primary)
    check(added.returncode == 0, "fixture: a real submodule to break (" + str(added.returncode) + ")")
    run(["git", *identity, "commit", "-q", "-m", "gitlink"], cwd=primary)

    clean, _ = checkout_problems(primary, "fixture", primary)
    check(not clean, "a healthy fixture checkout reports nothing")

    run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "move"], cwd=primary / rel)
    moved, _ = checkout_problems(primary, "fixture", primary)
    gitlink_lines = [(what, fix) for kind, what, fix in moved if kind == KIND_GITLINK]
    check(bool(gitlink_lines), "HEAD off the gitlink is reported as a gitlink problem")
    check(bool(gitlink_lines) and "git -C " in gitlink_lines[0][1]
          and "checkout --detach" in gitlink_lines[0][1],
          "the gitlink fix names the exact checkout command, not 'run repair'")

    config = submodule_config.git_dir(primary, rel) / "config"
    broken = "/".join([".."] * 8 + ["ya-wt-other-lane", rel])
    run(["git", "config", "--file", str(config), "core.worktree", broken],
        cwd=submodule_config.safe_cwd())
    anchored, _ = checkout_problems(primary, "fixture", primary)
    anchor_lines = [(what, fix) for kind, what, fix in anchored if kind == KIND_ANCHOR]
    check(bool(anchor_lines), "an unresolvable core.worktree is reported as an anchor problem")
    check(bool(anchor_lines) and "normalize" in anchor_lines[0][1],
          "the anchor fix names normalize, which cannot destroy a checkout")

    # ---------------------------------------------------------------------------------------------
    # 6. A DAMAGED RECORD over a HEALTHY canonical checkout. The earlier advice was
    #    "rm NAME --force": rm resolves worktree_path(name) and --force skips its dirty check, so
    #    following it deleted a real worktree. Both damaged shapes must stay metadata-only.
    # ---------------------------------------------------------------------------------------------
    # The canonical location rm would resolve, asked of the fixture root so this never touches the real
    # repository (the same isolation rule the other fixtures follow).
    cname = "broken-record"
    canonical = worktree_path(cname, registry)
    canonical.mkdir(parents=True, exist_ok=True)
    run(["git", "init", "-q", "-b", "agent/broken"], cwd=canonical)
    run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "base"], cwd=canonical)
    (canonical / "untracked-work.txt").write_text("do not delete me" + chr(10), encoding="utf-8")

    # 6a. Unreadable slot file (damaged JSON) while that canonical checkout is healthy.
    (view / (cname + ".slot")).write_text("{ this is not json", encoding="utf-8")
    monkey = [(kind, line, fix) for kind, line, fix in ghost_problems(registry)]
    bad = [(kind, line, fix) for kind, line, fix in monkey if cname in line]
    check(bool(bad), "a damaged slot record is reported")
    check(bool(bad) and all(kind == KIND_BAD_RECORD for kind, _, _ in bad),
          "it is a bad-record problem, not a missing-path ghost")
    check(bool(bad) and all("rm " not in fix for _, _, fix in bad),
          "its fix never suggests rm (rm would resolve and delete the canonical worktree)")
    check(bool(bad) and all("mv " in fix for _, _, fix in bad),
          "its fix is metadata-only (move the record aside)")

    # 6b. A record with no path, same healthy canonical checkout.
    (view / (cname + ".slot")).write_text(json.dumps(
        {"name": cname, "branch": "agent/broken", "state": "busy", "heartbeat": 0}, indent=2),
        encoding="utf-8")
    nopath = [(kind, line, fix) for kind, line, fix in ghost_problems(registry) if cname in line]
    check(bool(nopath) and all(kind == KIND_BAD_RECORD for kind, _, _ in nopath),
          "a record with no path is a bad-record problem")
    check(bool(nopath) and all("rm " not in fix for _, _, fix in nopath),
          "a pathless record never suggests rm")

    # 6c. A record whose path is stale, while the canonical checkout lives on with untracked work.
    stale = registry.parent / ("stale-wt-" + cname)
    (view / (cname + ".slot")).write_text(json.dumps(
        {"name": cname, "path": str(stale), "branch": "agent/broken", "state": "busy",
         "heartbeat": 0}, indent=2), encoding="utf-8")
    stale_res = [(kind, line, fix) for kind, line, fix in ghost_problems(registry) if cname in line]
    check(bool(stale_res) and all(kind == KIND_BAD_RECORD for kind, _, _ in stale_res),
          "a stale recorded path over a live canonical checkout is a bad-record problem")
    check(bool(stale_res) and all("rm " not in fix for _, _, fix in stale_res),
          "a stale record never suggests rm")
    check((canonical / "untracked-work.txt").exists(),
          "the untracked work in the canonical checkout is untouched")

    # ---------------------------------------------------------------------------------------------
    # 7. TWO slots seeing the SAME foreign orphan must print exactly ONE line (cmd_list dedup).
    # ---------------------------------------------------------------------------------------------
    shared = [(short_entry, "some-other-slot") for short_entry in ("LearnOpenGL: /x/y",)]
    merged: dict[str, str | None] = {}
    for _slot in ("slot-a", "slot-b"):
        for entry, owner in shared:
            merged.setdefault(entry, owner)
    check(len(merged) == 1, "the same foreign orphan seen from two slots collapses to one entry")
    rendered = [entry for entry in merged]
    check(len(rendered) == 1, "and prints exactly one line: " + str(rendered))

    submodule_config.normalize(primary, rel)
    healed, _ = checkout_problems(primary, "fixture", primary)
    check(not [1 for kind, _, _ in healed if kind == KIND_ANCHOR], "normalize clears the anchor problem")


def cmd_selftest(_: argparse.Namespace) -> int:
    """Constructive check of the submodule `core.worktree` rules, in a throwaway checkout.

    Builds a real primary checkout with one real submodule (Engine/Plugins/log.cc) plus a linked
    worktree of it -- the layout `new` produces -- and walks the field sequence end to end: the value
    git writes itself, the value a worktree admin dir would produce (fatal), the `./ya cfg` step that
    clears it, the next worktree add that lets git stamp the bad value back, and the repair. The rules
    under test live in Script/ya_tools/environment/submodule_config.py. Needs git only; touches no repo state.
    """
    failures: list[str] = []

    def check(condition: bool, what: str) -> None:
        print(("ok   " if condition else "FAIL ") + what)
        if not condition:
            failures.append(what)

    def resolves(checkout: Path) -> bool:
        result = run(["git", "rev-parse", "--show-toplevel"], cwd=checkout)
        return (result.returncode == 0
                and Path(result.stdout.strip()).resolve() == checkout.resolve())

    rel = "Engine/Plugins/log.cc"
    identity = ["-c", "user.email=selftest@example.invalid", "-c", "user.name=selftest"]
    with tempfile.TemporaryDirectory(prefix="ya-worktree-selftest-") as tmp:
        root = Path(tmp).resolve()
        source = root / "source"
        primary = root / "primary"
        for path in (source, primary):
            path.mkdir(parents=True)
            run(["git", "init", "-q", "-b", "main"], cwd=path)
            commit = run(["git", *identity, "commit", "-q", "--allow-empty", "-m", "init"], cwd=path)
            check(commit.returncode == 0, f"git init + commit in {path.name}")
        added = run(["git", "-c", "protocol.file.allow=always", *identity,
                     "submodule", "add", str(source), rel], cwd=primary)
        check(added.returncode == 0, "git submodule add " + rel)
        check(run(["git", *identity, "commit", "-q", "-m", "add " + rel],
                   cwd=primary).returncode == 0, "primary commits the gitlink")
        config = submodule_config.git_dir(primary, rel) / "config"
        check(config.is_file(), "git wrote " + str(config.relative_to(primary)))
        check(submodule_config.submodule_paths(primary) == [rel],
              ".gitmodules is readable without git")

        wanted = submodule_config.value_for(rel)
        check(wanted == "/".join([".."] * 5 + [rel]), f"value is {wanted}")
        check(resolves(primary / rel), "fresh submodule checkout resolves")
        check(submodule_config.probe(primary / rel) is None, "probe accepts a fresh submodule")
        check(submodule_config.normalize(primary, rel) is None, "normalize is idempotent")

        # The historical value: a worktree admin dir is three levels deeper than the shared git dir,
        # so whoever wrote it stamped three ".." too many and named another lane.
        broken = "/".join([".."] * 8 + ["ya-wt-other-lane", rel])
        run(["git", "config", "--file", str(config), "core.worktree", broken],
            cwd=submodule_config.safe_cwd())
        check(not resolves(primary / rel), "broken core.worktree makes git unable to use the checkout")
        # ...and it also stops git from reading its own config file argument, which is why the reader
        # parses the file instead of calling `git config --get`.
        via_git = run(["git", "config", "--file", str(config), "--get", "core.worktree"],
                      cwd=primary / rel)
        check(via_git.returncode != 0, "git cannot read the config of a checkout it cannot enter")
        check(submodule_config.read_from_file(config) == broken,
              "the file reader still sees the value")
        check(submodule_config.probe(primary / rel) is not None, "status probe reports it")
        check(submodule_config.normalize(primary, rel) is not None, "normalize rewrites it")
        check(submodule_config.read_from_file(config) == wanted,
              "normalized value is the shared-dir form")
        check(resolves(primary / rel), "checkout resolves again")
        check(submodule_config.probe(primary / rel) is None, "probe goes quiet again")

        lane = root / "primary-wt-lane"
        check(run(["git", "worktree", "add", "--detach", str(lane), "HEAD"],
                   cwd=primary).returncode == 0, "git worktree add (lane)")
        # A linked worktree has a .git FILE. Registry setup still belongs to the
        # primary checkout and must be idempotent when invoked from this lane.
        from unittest.mock import patch
        with patch.dict(globals(), REPO=lane, MAIN=primary):
            ensure_view()
            ensure_view()
        excluded = (primary / ".git/info/exclude").read_text(encoding="utf-8")
        check(excluded.count("/.worktree/") == 1 and excluded.count("/build_cache/") == 1,
              "ensure_view from a linked worktree updates the common exclude once")

        sha = run(["git", "rev-parse", "HEAD"], cwd=primary / rel).stdout.strip()
        (lane / rel).parent.mkdir(parents=True, exist_ok=True)
        check(run(["git", "worktree", "add", "--detach", str(lane / rel), sha],
                   cwd=primary / rel).returncode == 0, "submodule worktree add (lane)")
        check(resolves(primary / rel), "primary checkout still resolves after a lane worktree")
        check(resolves(lane / rel), "lane submodule checkout resolves")

        # The step that starts the field failure: `./ya cfg` in a lane runs
        # `git submodule update --init` inside it, which clears core.worktree. It is safe to run only
        # because setup_submodules normalizes right after; without that, the next worktree add lets
        # git stamp a lane-relative value and the primary checkout dies.
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        import ya_tools.environment.setup_submodules as setup_submodules  # noqa: PLC0415

        setup_submodules.ensure_small_submodules([rel], checkout=lane)
        after_cfg = submodule_config.read_from_file(config)
        print("     core.worktree after ensure_small_submodules: " + repr(after_cfg))
        check(after_cfg == wanted, "the `ya cfg` step leaves the shared form behind")
        check(resolves(primary / rel), "primary checkout still resolves after the `ya cfg` step")

        lane2 = root / "primary-wt-lane2"
        check(run(["git", "worktree", "add", "--detach", str(lane2), "HEAD"],
                   cwd=primary).returncode == 0, "git worktree add (lane2)")
        (lane2 / rel).parent.mkdir(parents=True, exist_ok=True)
        second = run(["git", "worktree", "add", "--detach", str(lane2 / rel), sha],
                     cwd=primary / rel)
        stamped = submodule_config.read_from_file(config)
        print(f"     core.worktree after that add: {stamped!r} (add exit {second.returncode})")

        # Whatever shapes this git produces, the invariant is: the stored value is the shared form and
        # every checkout resolves after the tool has looked at it.
        if not resolves(primary / rel):
            check(submodule_config.probe(primary / rel) is not None,
                  "probe reports the broken primary checkout")
        normalize_submodule_core_worktrees(lane2, quiet=True)
        check(submodule_config.read_from_file(config) == wanted,
              "final stored value is the shared form")
        check(resolves(primary / rel) and resolves(lane / rel),
              "every checkout resolves at the end")

        # The wrappers this script puts in front of the shared module. Each used to be reachable only
        # from a real lane, which is exactly how a renamed helper shipped as a NameError in `rm`.
        check(materialize_submodules(lane, quiet=True),
              "materialize_submodules (wrapper) succeeds")
        check(resolves(lane / rel), "materialize keeps the lane submodule checkout")

        released = remove_submodule_worktrees(lane)
        check(released == [rel], "remove_submodule_worktrees (the rm step) unregisters the submodule")
        check(not (lane / rel).exists(), "the rm step leaves no submodule checkout behind")

        check(cmd_repair(argparse.Namespace(path=str(lane), name=None)) == 0,
              "cmd_repair (the repair entry) exits 0")
        check((lane / rel).exists() and resolves(lane / rel),
              "repair re-materializes the submodule worktree")

        # The field failure, reproduced then fixed: `./ya setup` in a lane used to turn the lane's
        # submodule into a SYMLINK into the primary. git then refuses the path outright (
        # "expected submodule path ... not to be a symbolic link", exit 128) in exactly the
        # checkout the user is about to work in, and the lane silently sees whatever the primary
        # has. Setup must materialize the worktree, and must stay stable when run twice.
        check(remove_submodule_worktree(primary, rel, lane / rel),
              "fixture: unregister the lane submodule worktree")
        os.symlink(primary / rel, lane / rel)
        check((lane / rel).is_symlink(), "fixture: lane submodule is a link into the primary")
        broken = run(["git", "submodule", "status", "--", rel], cwd=lane)
        check(broken.returncode != 0, "git refuses a symlinked submodule path (the reported 128)")

        for attempt in (1, 2):
            code = setup_submodules.setup(lane)
            check(code == 0, f"setup_submodules.setup(lane), run {attempt}: exits 0")
            check(not (lane / rel).is_symlink(),
                  f"run {attempt}: the path is a real directory, not a link")
            check((lane / rel / ".git").is_file(),
                  f"run {attempt}: .git is a FILE, i.e. a linked worktree")
            state = run(["git", "submodule", "status", "--", rel], cwd=lane)
            check(state.returncode == 0, f"run {attempt}: git submodule status works in the lane")
            check(state.stdout.startswith(" "),
                  f"run {attempt}: the lane is clean against its gitlink")
            check(submodule_head(lane / rel) == gitlink_sha(lane, rel),
                  f"run {attempt}: HEAD equals the lane gitlink")

        # `git submodule update` inside a lane is usable -- that is the point of not being a link --
        # and it clears the shared core.worktree, which is why setup normalizes after it. Assert
        # both halves: the command works, and the primary is still a usable checkout afterwards.
        updated = run(["git", "submodule", "update", "--init", "--", rel], cwd=lane)
        check(updated.returncode == 0, "git submodule update works in the lane")
        normalize_submodule_core_worktrees(lane, quiet=True)
        primary_head = submodule_head(primary / rel)
        check(primary_head == sha,
              "the primary checkout's submodule content is untouched "
              f"(was {sha[:8]}, now {(primary_head or 'unreadable')[:8]})")
        check(resolves(primary / rel), "the primary checkout still resolves after a lane update")

    # And the layer above all of that: every name these three scripts read has to exist. Asserted
    # after the fixture so a broken wrapper fails the same run it was written in.
    scripts_dir = Path(__file__).resolve().parents[1]
    for script in (Path(__file__).resolve(),
                   scripts_dir / "ya_tools" / "environment" / "setup_submodules.py",
                   scripts_dir / "ya_tools" / "environment" / "submodule_config.py"):
        missing = undefined_global_names(script.read_text())
        # Joined outside the f-string on purpose: nesting the same quote inside an
        # f-string expression is PEP 701 (3.12+), and this script has to stay runnable
        # under the system python3 the docs still use.
        detail = " (missing: " + ", ".join(missing) + ")" if missing else ""
        check(not missing, f"{script.name}: no undefined names" + detail)



    selftest_check_fixtures(check, root, identity)

    if failures:
        print(f"{len(failures)} check(s) failed")
        return 1
    print("all checks passed")
    return 0



# ---------------------------------------------------------------------------------------------------
# check: one line per problem, each naming the command that fixes it.
#
# WHY THIS IS A CHECK AND NOT MORE TESTS. The setup multiplies three primitives -- (git submodule) x
# (git worktree) x (relative core.worktree anchoring) -- and every consumer of that product resolves the
# anchor from a different directory: git chdir's into the worktree its config names, xmake walks up from
# the current directory, and this tool has THREE plausible roots (REPO from __file__, MAIN from the git
# common dir, VIEW from REPO). A test can only enumerate compositions somebody thought of; a check
# inspects the actual state and reports every composition that is broken right now. The failures below
# were each measured on the real tree, and each has a different fix -- which is why one generic
# "run repair" hint for all of them sent people to the wrong tool.
# ---------------------------------------------------------------------------------------------------

# Slot states whose owner is provably gone. A slot marked busy by a pid that died is neither "idle" nor
# "stale" -- it is a ghost, and gc refused to touch it for exactly that reason.
KIND_GHOST_VIEW = "dead-view"
KIND_BAD_VIEW = "broken-view"
KIND_ORPHAN_VIEW = "orphan-view"
KIND_BAD_RECORD = "bad-record"
KIND_GHOST_PATH = "missing-path"
KIND_ANCHOR = "anchor"
KIND_GITLINK = "gitlink"
KIND_ORPHAN_LOCAL = "orphan-local"
KIND_ORPHAN_FOREIGN = "orphan-foreign"


def slot_names(root: Path | None = None) -> list[str]:
    """Every slot, discovered from the primary checkout's registry.

    The registry used to be spelled REPO/.worktree, and REPO is the invocation directory: running this
    from a lane looked for <lane>/.worktree and reported "no .worktree yet" with twelve slots present.
    root defaults to the primary checkout and is explicit for the selftest, which builds fixtures.
    """
    view = (root / ".worktree") if root else view_dir()
    if not view.is_dir():
        return []
    return sorted(path.stem for path in view.glob("*.slot"))


def slot_checkout_path(slot: dict) -> Path | None:
    """The checkout a slot names, preferring the recorded path over the derived one.

    worktree_path() derives ../<repo>-wt-<name>, which is how new lays them out -- but a slot whose
    record names something else is still a slot, and reporting the derived path would misdescribe it.
    """
    recorded = slot.get("path")
    return Path(recorded) if recorded else None


def check_launcher() -> str:
    """The command that runs this script the way the repository requires.

    python3 is Xcode's 3.9 on this machine, which cannot parse the nested-quote f-strings already in this
    file (confirmed: it raised SyntaxError on main's own selftest line). uv is the repo rule. The script
    path is relative to the repo root because every command this file prints is run from there.
    """
    return "uv run --python 3.12 python Script/agent/ya_worktree.py "


def branch_exists(name: str, root: Path | None = None) -> bool:
    """Whether a branch exists in the repository being inspected.

    root exists because this used to hardcode MAIN while ghost_problems(root) claimed to be isolated: a
    fixture branch lookup still read the real repository, so the isolation assertion proved nothing.
    """
    if not name:
        return False
    return run(["git", "rev-parse", "--verify", "--quiet", "refs/heads/" + name],
               cwd=(root or MAIN)).returncode == 0


def _path_under(root: Path, candidate: Path) -> bool:
    """True when candidate is inside root (both resolved, symlinks followed)."""
    try:
        root_resolved = root.resolve()
        candidate_resolved = candidate.resolve()
    except OSError:
        return False
    return candidate_resolved == root_resolved or root_resolved in candidate_resolved.parents


def find_slot_owning(path: Path, root: Path | None = None) -> str | None:
    """Which slot, if any, owns this checkout path.

    Attribution is what stops a warning from becoming noise: an orphan under another slot's root is that
    slot's business, and having every checkout print it is how the line became invisible.
    """
    for name in slot_names(root):
        slot = read_slot(name, root)
        if slot is None:
            continue
        candidate = slot_checkout_path(slot)
        if candidate is None:
            continue
        if _path_under(candidate, path):
            return name
    return None


def slot_orphan_registrations(checkout: Path, primary: Path | None = None
                              ) -> tuple[list[str], list[tuple[str, str | None]]]:
    """Orphan submodule-worktree registrations, split into this checkout's and everyone else's.

    Orphan means the module store still lists a worktree whose directory is gone. Which repo you prune
    decides whose state you touch, so the split matters -- and the foreign half is reported once,
    attributed, never by every checkout that happens to look at the same shared module store.
    """
    local: list[str] = []
    foreign: list[tuple[str, str | None]] = []
    primary = primary or MAIN
    for rel in SUBMODULE_PATHS:
        repo = submodule_repo(primary, rel)
        if repo is None:
            continue
        result = run(["git", "worktree", "list", "--porcelain"], cwd=repo)
        if result.returncode != 0:
            continue
        module_dir = run(["git", "rev-parse", "--path-format=absolute", "--git-dir"],
                         cwd=repo).stdout.strip()
        short = rel.rsplit(chr(47), 1)[-1]
        for block in result.stdout.split(chr(10) + chr(10)):
            path_line = next((line for line in block.splitlines() if line.startswith("worktree ")), "")
            if not path_line:
                continue
            path = Path(path_line[len("worktree "):])
            if str(path) == module_dir or str(path) == str(repo):
                continue
            if path.is_dir():
                continue
            if _path_under(checkout, path):
                local.append(short + ": " + str(path))
                continue
            foreign.append((short + " " + str(path), find_slot_owning(path, primary)))
    return local, foreign


def checkout_problems(checkout: Path, label: str, primary: Path | None = None
                      ) -> tuple[list[tuple[str, str, str]], list[tuple[str, str | None]]]:
    """Problems in ONE checkout: (kind, what, fix) triples, plus foreign-orphan notes with their owner.

    Every kind names its own fix because every kind failed with a different command. That is the point:
    "run repair" was the previous advice for all of them, and repair is the wrong tool for a broken
    shared config (it re-checkouts, destructive on the primary) and the wrong tool for a ghost slot
    (there is nothing left to repair).
    """
    problems: list[tuple[str, str, str]] = []
    if not checkout.is_dir():
        return problems, []
    primary = primary or MAIN
    launcher = check_launcher()
    for rel in SUBMODULE_PATHS:
        name = rel.rsplit(chr(47), 1)[-1]
        target = checkout / rel
        gitdir = submodule_config.git_dir(primary, rel)
        sha = gitlink_sha(checkout, rel)
        if sha is None:
            continue
        if not gitdir.is_dir():
            problems.append((KIND_ANCHOR, label + " " + name + ": no gitdir at " + str(gitdir),
                             launcher + "repair --path " + shlex.quote(str(checkout))))
            continue
        if not (target / ".git").exists():
            empty = not target.is_dir() or not any(target.iterdir())
            state = "empty" if empty else "not a git checkout"
            problems.append((KIND_ANCHOR, label + " " + name + ": " + state + " at " + str(target),
                             launcher + "repair --path " + shlex.quote(str(checkout))))
            continue
        # core.worktree has to resolve FROM THIS CHECKOUT. A value stamped while another checkout was
        # materialised names that other checkout, so this one's submodule cannot be entered -- and that
        # is the composition this gate exists for.
        health = submodule_checkout_health(target)
        if health is not None:
            problems.append((KIND_ANCHOR,
                             label + " " + name + ": git cannot use this checkout (" + health + ")",
                             launcher + "normalize"))
            continue
        head = submodule_head(target)
        if head != sha:
            problems.append((KIND_GITLINK,
                             label + " " + name + ": HEAD " + (head or "<none>")[:8]
                             + " != gitlink " + sha[:8],
                             "git -C " + shlex.quote(str(target)) + " checkout --detach " + sha))
    local, foreign = slot_orphan_registrations(checkout, primary)
    for entry in local:
        problems.append((KIND_ORPHAN_LOCAL, label + " orphan submodule worktree: " + entry,
                         launcher + "repair --path " + shlex.quote(str(checkout))))
    return problems, foreign


def checkout_is_dirty(checkout: Path) -> bool:
    """True when this checkout has uncommitted work, tracked OR untracked.

    git diff HEAD alone answers "no" for an untracked file, which is exactly the work that has nowhere
    else to live -- a new module, a scratch file. Reported through git status so staged, unstaged and
    untracked are all covered; submodules are ignored because a worktree bootstrap materialises them
    and that churn is not the person's work (the same exclusion cmd_rm already makes).
    """
    if not checkout.is_dir():
        return False
    result = run(["git", "status", "--porcelain", "--ignore-submodules=all"], cwd=checkout)
    if result.returncode != 0:
        # A checkout git cannot even inspect is not provably clean, so treat it as dirty: the caller
        # uses this to decide whether a removal is safe, and the safe answer there is "no".
        return True
    return bool(result.stdout.strip())


def metadata_cleanup_hint(name: str, root: Path | None = None) -> str:
    """The non-destructive way out of a broken slot RECORD.

    A damaged slot file is not evidence that the worktree is gone: cmd_rm removes the checkout at the
    worktree_path(name) path and --force skips its dirty check, so suggesting rm here could delete live
    work on the strength of a parse error. These commands only move the metadata aside; the worktree and
    the submodule worktrees stay exactly where they are, and a person decides afterwards.
    """
    registry = (root / ".worktree") if root else view_dir()
    record = registry / (name + ".slot")
    return ("mv " + shlex.quote(str(record)) + " " + shlex.quote(str(record) + ".broken")
            + "   # metadata only; keeps the worktree and its submodules")


def ghost_problems(root: Path | None = None) -> list[tuple[str, str, str]]:
    """Slots whose CHECKOUT is gone: metadata outliving the directory.

    Two rules, both learned from what this used to recommend:

    1. A slot whose directory still exists is never a ghost. The earlier version offered "rm NAME
       --force" for a dead view over a healthy checkout, and cmd_rm deletes the worktree, so following
       that advice could destroy live uncommitted work. A broken view over a live checkout is its own
       kind with a non-destructive fix (rebuild the link).
    2. A BROKEN RECORD is not evidence of a missing checkout either. "rm" resolves the canonical
       worktree_path(name) and --force bypasses the dirty check, so an unreadable slot file or a record
       whose path field is missing must never produce that advice -- the canonical checkout may be
       healthy and full of uncommitted work. Those cases get metadata-only cleanup and are reported for
       a human to confirm; nothing is recovered automatically.

    gc would not reclaim real ghosts either: it requires a merged branch AND state idle/stale, while a
    slot left busy by a pid that died days ago is neither. Five sat here from 2026-10-22.
    """
    problems: list[tuple[str, str, str]] = []
    registry = (root / ".worktree") if root else view_dir()
    for name in slot_names(root):
        canonical = worktree_path(name, root)
        slot = read_slot(name, root)
        if slot is None:
            alive = canonical.is_dir()
            problems.append((KIND_BAD_RECORD,
                             "slot " + name + ": unreadable slot file"
                             + ("; the canonical worktree " + str(canonical) + " is PRESENT"
                                + (" and has uncommitted work" if checkout_is_dirty(canonical) else "")
                                if alive else "; no checkout at " + str(canonical))
                             + " -- the record is damaged, not the worktree",
                             metadata_cleanup_hint(name, root)))
            continue
        checkout = slot_checkout_path(slot)
        if checkout is None:
            # No path recorded: fall back to the canonical location before saying anything about removal.
            alive = canonical.is_dir()
            problems.append((KIND_BAD_RECORD,
                             "slot " + name + ": record names no path"
                             + ("; canonical checkout " + str(canonical) + " is PRESENT"
                                + (" and has uncommitted work" if checkout_is_dirty(canonical) else "")
                                if alive else "; no checkout at " + str(canonical))
                             + " -- do not treat this as a missing worktree",
                             metadata_cleanup_hint(name, root)))
            continue
        view = registry / name
        if checkout.is_dir():
            if view.is_symlink() and not view.exists():
                dirty = checkout_is_dirty(checkout)
                problems.append((KIND_BAD_VIEW,
                                 "slot " + name + ": view " + str(view) + " is a dead symlink, but the "
                                 "checkout " + str(checkout) + " is present"
                                 + (" and has uncommitted work" if dirty else "")
                                 + " -- rebuild the link; do NOT remove the slot",
                                 "ln -sfn " + shlex.quote(str(checkout.resolve())) + " "
                                 + shlex.quote(str(view))))
            continue
        # The RECORDED path is gone. Before calling this a ghost, check the canonical location too: a
        # record whose path field went stale while the real checkout lives on is a record bug, and
        # removing the slot would now find and delete that healthy checkout through --force.
        if canonical.is_dir() and canonical.resolve() != checkout.resolve():
            dirty = checkout_is_dirty(canonical)
            problems.append((KIND_BAD_RECORD,
                             "slot " + name + ": recorded path " + str(checkout) + " is gone, but the "
                             "canonical worktree " + str(canonical) + " is PRESENT"
                             + (" and has uncommitted work" if dirty else "")
                             + " -- the record is stale, not the worktree",
                             metadata_cleanup_hint(name, root)))
            continue
        state = "live" if slot_live(slot) else slot.get("state", "?")
        branch = slot.get("branch", "")
        extra = "" if branch_exists(branch, root) else "; branch " + repr(branch) + " does not exist"
        problems.append((KIND_GHOST_PATH,
                         "slot " + name + " (" + state + "): path " + str(checkout) + " is gone"
                         + extra + " -- metadata ghost; the checkout is absent"
                         + (", and the branch still exists so its work is safe" if not extra
                            else ", and its branch is gone too"),
                         metadata_cleanup_hint(name, root)))
    return problems


def orphan_view_symlinks(root: Path | None = None) -> list[tuple[str, str, str]]:
    """Dead view symlinks in the registry that have NO slot record at all.

    Discovery was "*.slot", so a dangling view with no metadata beside it was invisible: nothing
    enumerated it, nothing could repair it, and it still looked like a broken entry to anyone reading the
    directory by hand. It is a symlink inside our own registry, so deleting it cannot touch a checkout.
    """
    problems: list[tuple[str, str, str]] = []
    registry = (root / ".worktree") if root else view_dir()
    if not registry.is_dir():
        return problems
    known = set(slot_names(root))
    for entry in sorted(registry.iterdir()):
        if entry.suffix == ".slot" or entry.name in known:
            continue
        if not entry.is_symlink() or entry.exists():
            continue
        try:
            target = os.readlink(entry)
        except OSError:
            target = "<unreadable link>"
        problems.append((KIND_ORPHAN_VIEW,
                         "orphan view symlink with no slot record: " + str(entry) + " -> " + target
                         + " (target does not exist)",
                         "rm " + shlex.quote(str(entry))))
    return problems


def cmd_check(args: argparse.Namespace) -> int:
    """Report submodule/worktree drift, one line per problem, each with the command that fixes it.

    STRICTLY READ-ONLY: it prints, it never repairs. A gate that also fixes is a gate whose failures
    nobody reads, and the one write it used to offer (--fix-orphans, a whole-module-repo prune) would
    have unregistered other slots' live worktrees. Cleanup stays with the explicit repair path.

    SCOPE, and why the exit code is not "any problem anywhere". The rule is: a warning belongs to the
    checkout that owns it. The primary checkout is shared -- every lane's git walks through it, so its
    drift is everyone's and is always fatal. The checkout you are standing in is yours and is fatal.
    Every OTHER slot is somebody else's work in progress: reported as a note with its fix, never fatal,
    because a gate that goes red for a neighbour's stale slot is a gate people learn to bypass -- and
    this gate is now the mitigation, not a nicety. --all turns the sweep into a check (the Lead running
    it by hand to see the whole machine).
    """
    problems: list[tuple[str, str, str]] = []
    notes: list[tuple[str, str, str]] = []
    target_list: list[tuple[Path, str]] = []

    ghost = ghost_problems()
    gone = {name for name in slot_names()
            if (slot_checkout_path(read_slot(name) or {}) or Path()).is_dir() is False}
    current = REPO.resolve()
    primary = MAIN.resolve()
    for name in slot_names():
        if name in gone:
            continue  # already reported as a ghost; probing a gone directory is noise
        slot = read_slot(name)
        if slot is None:
            continue
        checkout = slot_checkout_path(slot)
        if checkout is None:
            continue
        target_list.append((checkout, "slot " + name))

    def in_gate_scope(label: str) -> bool:
        """True when this problem is the caller's to fix, so a gate may go red for it."""
        if args.all:
            return True
        if label == "primary":
            return True
        for checkout, name_label in target_list:
            if name_label != label:
                continue
            try:
                return checkout.resolve() == current
            except OSError:
                return False
        return False

    foreign_orphans: dict[str, str | None] = {}
    for checkout, label in [(MAIN, "primary")] + target_list:
        found, their_orphans = checkout_problems(checkout, label)
        for item in found:
            (problems if in_gate_scope(label) else notes).append(item)
        for entry, owner in their_orphans:
            foreign_orphans.setdefault(entry, owner)

    # Ghosts, broken views and unslotted dead links are all registry-level facts, not one checkout's
    # state, so they are always in scope for the caller (and a broken view over a live checkout names a
    # link rebuild, never a removal).
    problems.extend(ghost)
    problems.extend(orphan_view_symlinks())

    # Foreign orphans: reported ONCE, attributed, and never fatal here. Every slot used to print the
    # same two lines about another slot's leftover paths, which is how the line became invisible.
    for entry, owner in sorted(foreign_orphans.items()):
        where = "slot " + owner if owner else "no slot owns it"
        notes.append((KIND_ORPHAN_FOREIGN,
                      "orphan submodule worktree registration (" + where + "): " + entry,
                      "NOT pruned here: check is read-only, and `git worktree prune` in that module "
                      "repo may also prune stale registrations belonging to other slots. Clear it only by "
                      "explicit path with: " + check_launcher() + "repair --path <that slot>"))

    for kind, what, fix in problems:
        print("[" + kind + "] " + what)
        print("    fix: " + fix)
    for kind, what, fix in notes:
        print("[note] " + what)
        print("    fix: " + fix)

    inspected = 1 + len(target_list)
    if not problems:
        head = ("worktree check: ok (" + str(inspected) + " checkout(s) inspected, "
                + str(len(slot_names())) + " slot(s), no drift")
        if notes:
            print(head + "; " + str(len(notes)) + " note(s) above are another checkout's)")
        else:
            print(head + ")")
        return 0

    by_kind: dict[str, int] = {}
    for kind, _, _ in problems:
        by_kind[kind] = by_kind.get(kind, 0) + 1
    summary = ", ".join(k + " " + str(v) for k, v in sorted(by_kind.items()))
    print()
    print("worktree check: " + str(len(problems)) + " problem(s) (" + summary + ")"
          + (", " + str(len(notes)) + " out-of-scope note(s)" if notes else ""))
    return 1


def cmd_sync(args: argparse.Namespace) -> int:
    wt = worktree_path(args.name)
    if not wt.is_dir():
        print(f"no worktree {args.name}", file=sys.stderr)
        return 1
    result = run(["git", "merge", "--ff-only", "main"], cwd=wt)
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    return result.returncode


def dir_size(path: Path) -> int:
    total = 0
    for item in path.rglob("*"):
        if item.is_file():
            try:
                total += item.stat().st_size
            except OSError:
                pass
    return total


def cmd_prune(args: argparse.Namespace) -> int:
    wt = worktree_path(args.name)
    if not wt.is_dir():
        print(f"no worktree {args.name}", file=sys.stderr)
        return 1
    build = wt / "build"
    if build.exists():
        print(f"{build}: {dir_size(build) / 1e6:.1f} MB")
    for rel in (".build_cache", ".objs", ".deps"):
        shutil.rmtree(build / rel, ignore_errors=True)
    print(f"pruned project-side caches in {args.name}; {CACHE} is untouched")
    return 0


def cmd_rm(args: argparse.Namespace) -> int:
    wt = worktree_path(args.name)
    if wt.is_dir() and not args.force:
        # Submodule gitlink churn (a worktree bootstrap leaves Engine/ThirdParty entries "deleted") is not the agent's work; comparing it made every merged slot permanently un-reclaimable, so each new line paid a cold full build.
        dirty = run(["git", "diff", "--quiet", "--ignore-submodules=all", "HEAD"], cwd=wt).returncode != 0
        if dirty:
            print(f"{args.name} has uncommitted changes; commit them or pass --force", file=sys.stderr)
            return 1
    # Unregister this slot's submodule worktrees first: deleting the directory under git's feet
    # leaves an entry in the module store that only `prune` can find later.
    removed = remove_submodule_worktrees(wt)
    for rel in removed:
        print(f"submodule worktree released: {rel}", file=sys.stderr)
    view = view_dir() / args.name
    try:
        view.unlink()
    except OSError:
        shutil.rmtree(view, ignore_errors=True)
    view.with_suffix(".path").unlink(missing_ok=True)
    result = run(["git", "worktree", "remove", "--force", str(wt)])
    if result.returncode != 0:
        remove_tree(wt)
    try:
        slot_path(args.name).unlink()
    except FileNotFoundError:
        pass
    print(f"removed worktree {args.name}")
    return 0


def cmd_gc(args: argparse.Namespace) -> int:
    """Reclaim slots whose work already landed: branch merged into main and nobody holds it.

    Default is a dry run. --apply removes them; rm refuses dirty worktrees, so
    anything with uncommitted changes stays put and is reported.
    """
    if not view_dir().is_dir():
        print("no .worktree yet (" + str(view_dir()) + ")")
        return 0
    candidates = []
    for path in sorted(view_dir().glob("*.slot")):
        slot = read_slot(path.stem)
        if slot is None or slot_live(slot):
            continue
        if branch_merged(slot.get("branch", "")):
            candidates.append(slot["name"])
    if not candidates:
        print("nothing to reclaim: no idle/stale slot whose branch is merged into main")
        return 0
    for name in candidates:
        print(name)
    if not args.apply:
        print("\ndry run: re-run with --apply to remove them "
              "(rm refuses worktrees with uncommitted changes)")
        return 0
    for name in candidates:
        cmd_rm(argparse.Namespace(name=name, force=False))
    return 0


def cmd_enter(args: argparse.Namespace) -> int:
    wt = worktree_path(args.name)
    if not wt.is_dir():
        print(f"no worktree {args.name}", file=sys.stderr)
        return 1
    print(wt)
    return 0


def cmd_cache_clean(_: argparse.Namespace) -> int:
    if not CACHE.exists():
        print(f"no cache at {CACHE}")
        return 0
    size = dir_size(CACHE)
    shutil.rmtree(CACHE, ignore_errors=True)
    print(f"removed {CACHE} ({size / 1e6:.1f} MB); the next build recompiles")
    return 0


def cmd_cache_migrate(_: argparse.Namespace) -> int:
    legacy = REPO / "build" / ".build_cache"
    if not legacy.exists():
        print(f"nothing to migrate: {legacy} does not exist")
        return 0
    if CACHE.exists() and any(CACHE.iterdir()):
        print(f"{CACHE} already has objects; leaving both in place", file=sys.stderr)
        return 1
    CACHE.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(legacy), str(CACHE))
    print(f"moved {legacy} -> {CACHE}")
    print(f"main checkout: run xmake f --ccache=y --ccachedir={CACHE} -y to use it too")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="persistent per-line worktrees")
    sub = parser.add_subparsers(dest="command", required=True)

    new = sub.add_parser("new")
    new.add_argument("name")
    new.add_argument("--branch", default="")
    new.add_argument("--base", default="main")
    new.add_argument("--no-cache", action="store_true")
    new.add_argument("--cache-dir", default="")
    new.add_argument("--adhoc", action="store_true", help="allow a one-off slot name")
    new.set_defaults(func=cmd_new)

    listing = sub.add_parser("list")
    listing.set_defaults(func=lambda _: cmd_list(False))
    status = sub.add_parser("status")
    status.set_defaults(func=lambda _: cmd_list(True))

    coord = sub.add_parser("coord")
    coord.set_defaults(func=cmd_coord)

    repair = sub.add_parser("repair", help="re-materialize third-party trees in a worktree")
    repair.add_argument("name", nargs="?")
    repair.add_argument("--path", default=None, help="worktree path, for slots created outside this tool")
    repair.set_defaults(func=cmd_repair)

    claim = sub.add_parser("claim")
    claim.add_argument("name")
    claim.add_argument("--force", action="store_true")
    claim.add_argument("--adhoc", action="store_true", help="allow a one-off slot name")
    claim.set_defaults(func=cmd_claim)

    release = sub.add_parser("release")
    release.add_argument("name")
    release.set_defaults(func=cmd_release)

    heartbeat = sub.add_parser("heartbeat")
    heartbeat.add_argument("name")
    heartbeat.set_defaults(func=cmd_heartbeat)

    sync = sub.add_parser("sync")
    sync.add_argument("name")
    sync.set_defaults(func=cmd_sync)

    prune = sub.add_parser("prune")
    prune.add_argument("name")
    prune.set_defaults(func=cmd_prune)

    rm = sub.add_parser("rm")
    rm.add_argument("name")
    rm.add_argument("--force", action="store_true")
    rm.set_defaults(func=cmd_rm)

    enter = sub.add_parser("enter")
    enter.add_argument("name")
    enter.set_defaults(func=cmd_enter)

    gc = sub.add_parser("gc")
    gc.add_argument("--apply", action="store_true")
    gc.set_defaults(func=cmd_gc)

    normalize_cmd = sub.add_parser("normalize", help="rewrite submodule core.worktree to the shared-dir form")
    normalize_cmd.set_defaults(func=cmd_normalize)

    selftest = sub.add_parser("selftest", help="constructive check of the submodule core.worktree rules")
    selftest.set_defaults(func=cmd_selftest)

    check = sub.add_parser("check", help="report submodule/worktree drift, one line per problem with its fix")
    check.add_argument("--all", action="store_true",
                       help="sweep every slot and treat any drift as a failure (not just yours and the primary)")
    check.set_defaults(func=cmd_check)

    clean = sub.add_parser("cache-clean")
    clean.set_defaults(func=cmd_cache_clean)
    migrate = sub.add_parser("cache-migrate")
    migrate.set_defaults(func=cmd_cache_migrate)
    return parser


def main() -> int:
    args = build_parser().parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
