"""Run save assertions against an owned copy of the RPG project."""
from __future__ import annotations

from contextlib import contextmanager
import json
from pathlib import Path
import shutil
import tempfile

import rpg_control as rpg


@contextmanager
def isolated_campaign():
    """Keep the real campaign slot untouched, including when startup fails.

    Copy the small project with declared runtime write directories excluded.
    The descriptor then mounts the copy through the normal project loader;
    no save-path override or backup/restore of the real slot is needed.
    """
    source = (rpg.ROOT / rpg.PROJECT).resolve()
    descriptor = json.loads(source.read_text(encoding="utf-8"))
    writes = set()
    for entry in descriptor.get("runtimeWrites", []):
        relative = Path(entry.replace(chr(92), "/"))
        if relative.is_absolute() or ".." in relative.parts or not relative.parts:
            raise ValueError(f"runtimeWrites must be project-relative: {entry!r}")
        writes.add(relative.as_posix().rstrip("/"))
    save_relative = Path("Content/Saves/campaign.save.json")
    if not any(save_relative.is_relative_to(Path(entry)) for entry in writes):
        raise ValueError("campaign save directory must be declared in runtimeWrites")

    def ignore(directory, names):
        relative = Path(directory).relative_to(source.parent)
        return [name for name in names
                if name == "__pycache__" or (relative / name).as_posix() in writes]

    parent = rpg.ROOT / "Engine/Saved/Automation/RPG"
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="campaign-", dir=parent) as temporary:
        project_root = Path(temporary) / "project"
        shutil.copytree(source.parent, project_root, ignore=ignore)
        save = project_root / save_relative
        save.parent.mkdir(parents=True, exist_ok=True)
        original_project, original_port = rpg.PROJECT, rpg.CONTROL_PORT
        rpg.PROJECT = str(project_root / source.name)
        rpg.CONTROL_PORT = 0
        try:
            yield save
        finally:
            try:
                # Stop only the copied project's instance before deleting its files.
                rpg.stop()
            finally:
                rpg.PROJECT, rpg.CONTROL_PORT = original_project, original_port
