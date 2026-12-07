"""Instance records: parsing, filtering, and dropping records of dead processes."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from . import instances


def write_record(directory: Path, *, pid: int, key: str = "k", project: str = "/tmp/p.yaproject",
                 mode: str = "game", control_port: int = 8123, started: int = 1) -> Path:
    path = directory / f"{key}-{pid}.instance.json"
    path.write_text("\n".join([
        f"key={key}", f"project={project}", f"mode={mode}", f"pid={pid}",
        f"controlPort={control_port}", f"startedAtUnixMs={started}",
    ]), encoding="utf-8")
    return path


class RecordTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.directory = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_a_record_without_a_pid_or_key_is_not_an_instance(self):
        write_record(self.directory, pid=0)
        (self.directory / "half.instance.json").write_text("pid=999\n", encoding="utf-8")
        self.assertEqual(instances.read_records(self.directory), [])

    def test_fields_are_parsed_with_the_engines_own_names(self):
        write_record(self.directory, pid=1234, mode="editor", control_port=8123, started=500)
        record = instances.read_records(self.directory)[0]
        self.assertEqual((record.pid, record.mode, record.control_port, record.started_at_unix_ms),
                         (1234, "editor", 8123, 500))
        self.assertTrue(record.drivable)

    def test_port_zero_is_a_live_instance_that_cannot_be_driven(self):
        write_record(self.directory, pid=1234, control_port=0)
        record = instances.read_records(self.directory)[0]
        self.assertFalse(record.drivable)
        self.assertIn("not drivable", record.describe())

    def test_a_windows_style_project_value_survives_the_equals_sign(self):
        write_record(self.directory, pid=1, project="C:/a=b/p.yaproject")
        self.assertEqual(instances.read_records(self.directory)[0].project, "C:/a=b/p.yaproject")


class SelectTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.directory = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_filters_by_project_and_mode(self):
        write_record(self.directory, pid=1, project="/a.yaproject", mode="game")
        write_record(self.directory, pid=2, project="/a.yaproject", mode="editor")
        write_record(self.directory, pid=3, project="/b.yaproject", mode="game")
        selected, stale = instances.select("/a.yaproject", "game", self.directory,
                                          alive=lambda pid: True)
        self.assertEqual([instance.pid for instance in selected], [1])
        self.assertEqual(stale, 0)

    def test_oldest_first_so_the_first_match_is_the_one_that_was_there(self):
        write_record(self.directory, pid=2, started=200)
        write_record(self.directory, pid=1, started=100)
        selected, _ = instances.select(None, None, self.directory, alive=lambda pid: True)
        self.assertEqual([instance.pid for instance in selected], [1, 2])

    def test_a_dead_process_record_is_dropped_from_disk_and_counted(self):
        alive = write_record(self.directory, pid=1)
        dead = write_record(self.directory, pid=2)
        selected, stale = instances.select(None, None, self.directory,
                                          alive=lambda pid: pid == 1)
        self.assertEqual([instance.pid for instance in selected], [1])
        self.assertEqual(stale, 1)
        self.assertTrue(alive.exists())
        self.assertFalse(dead.exists())

    def test_belongs_to_reads_the_project_not_the_record_location(self):
        write_record(self.directory, pid=1, project=str(self.directory / "Example" / "p.yaproject"))
        record = instances.read_records(self.directory)[0]
        self.assertTrue(record.belongs_to(self.directory))
        self.assertFalse(record.belongs_to(self.directory / "elsewhere"))


class ProcessLivenessTest(unittest.TestCase):
    """A liveness probe must not signal the process it asks about.

    On Windows `os.kill(pid, 0)` broadcasts Ctrl+C to the caller's console process group, so
    this case used to end the test runner instead of answering. The probe asks the kernel
    through a handle now; the child below is never signalled by it.
    """

    def spawn(self) -> subprocess.Popen:
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self.addCleanup(self.end, child)
        return child

    @staticmethod
    def end(child: subprocess.Popen) -> None:
        if child.poll() is None:
            child.kill()
        child.wait(timeout=5)

    def test_a_running_child_is_alive(self):
        self.assertTrue(instances.is_process_alive(self.spawn().pid))

    def test_a_waited_child_is_not_alive(self):
        child = self.spawn()
        child.kill()
        child.wait(timeout=5)
        self.assertFalse(instances.is_process_alive(child.pid))


if __name__ == "__main__":
    unittest.main()
