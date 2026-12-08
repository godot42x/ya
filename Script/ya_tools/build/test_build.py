#!/usr/bin/env python3
"""Self-tests for the build package, against a FAKE xmake and a real checkout lease.

Why a fake build system: the questions here are not "does the engine compile" but "does this entry
pin the root, take the machine budget, attest what succeeded, and refuse to be two different builds
at once". Those are answerable in a second and must stay answerable without a real configure, a real
compute budget, or another lane's build in the way. The fake answers the two queries the package
makes (`show -t <target> --json`, `l <script>`) and otherwise behaves like a build that writes
the targetfile it was asked for.

The machine slot pool is redirected into the temp directory on purpose: a test must not queue behind
a real build, and a real build must not queue behind a test.

    uv run --python 3.12 python Script/ya_tools/build/test_build.py
    cd Script && uv run --python 3.12 python -m unittest ya_tools.build.test_build
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

SCRIPT_DIR = Path(__file__).resolve().parents[2]
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ya_tools.build import lease, proof, service, targets, vulkan_sdk, wasm  # noqa: E402
from ya_tools import launch  # the one place this tooling records a child process


def fake_xmake(args: list[str]) -> int:
    """The fake build system the tests put on PATH as `xmake`."""
    state = Path(os.environ["YA_FAKE_XMAKE_DIR"])
    with open(state / "calls.log", "a", encoding="utf-8") as handle:
        handle.write(" ".join(args) + "\n")
    if args[:2] == ["show", "-t"]:
        table = json.loads((state / "targets.json").read_text(encoding="utf-8"))
        entry = table.get(args[2])
        if entry is None:
            print("unknown target " + args[2], file=sys.stderr)
            return 1
        print(json.dumps(entry))
        return 0
    if args[:1] == ["l"]:
        print((state / "graph.txt").read_text(encoding="utf-8"), end="")
        return 0
    # A build: write the targetfile the graph named, unless the test asked for a failure.
    stamp = os.environ.get("YA_FAKE_BUILD_STAMP")
    if stamp:
        with open(stamp, "a", encoding="utf-8") as handle:
            handle.write(str(time.monotonic_ns()) + "\n")
    code = int(os.environ.get("YA_FAKE_BUILD_EXIT", "0"))
    touched = os.environ.get("YA_FAKE_TOUCH")
    if code == 0 and touched:
        with open(touched, "a", encoding="utf-8") as handle:
            handle.write("moved while the build ran\n")
    if code == 0:
        table = json.loads((state / "targets.json").read_text(encoding="utf-8"))
        # A relative targetfile resolves against the project root xmake was pinned to, exactly as the
        # real build does -- never against this process's cwd, which would write outside the fixture.
        root = Path(args[args.index("-P") + 1]) if "-P" in args else Path.cwd()
        for token in args:
            entry = table.get(token)
            if not entry or not entry.get("targetfile"):
                continue
            path = Path(entry["targetfile"])
            if not path.is_absolute():
                path = root / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"fake binary\n")
    return code


class TempCheckout(unittest.TestCase):
    """A checkout-shaped temp directory, a fake xmake on PATH, and an isolated machine pool."""

    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="ya-build-test-")).resolve()
        self.addCleanup(shutil.rmtree, self.root, ignore_errors=True)
        self.state = self.root / "fake"
        self.state.mkdir()
        (self.state / "calls.log").write_text("", encoding="utf-8")
        shim = self.state / "bin"
        shim.mkdir()
        entry = shim / "fake_xmake_main.py"
        entry.write_text("import sys\n"
                         + "sys.path.insert(0, " + repr(str(SCRIPT_DIR)) + ")\n"
                         + "from ya_tools.build.test_build import fake_xmake\n"
                         + "raise SystemExit(fake_xmake(sys.argv[1:]))\n", encoding="utf-8")
        launcher = shim / "xmake"
        shebang = ('#!"' + sys.executable + '"') if os.name == "nt" else ("#!" + sys.executable)
        launcher.write_text(shebang + "\n" + entry.read_text(encoding="utf-8"),
                            encoding="utf-8")
        launcher.chmod(0o755)
        if os.name == "nt":
            # Windows resolves a bare `xmake` through PATHEXT, so the extensionless script above
            # is invisible to CreateProcess and the real xmake would answer instead.
            (shim / "xmake.cmd").write_text(
                f'@"{sys.executable}" "{entry}" %*\r\n', encoding="utf-8")

        self.checkout = self.root / "checkout"
        (self.checkout / "Engine").mkdir(parents=True)
        (self.checkout / "xmake.lua").write_text("-- fake build definition\n", encoding="utf-8")

        self.environment = {
            "PATH": str(shim) + os.pathsep + os.environ.get("PATH", ""),
            "YA_FAKE_XMAKE_DIR": str(self.state),
            "YA_FAKE_BUILD_EXIT": "0",
            "YA_FAKE_BUILD_STAMP": "",
            "YA_FAKE_TOUCH": "",
            "YA_MACHINE_BUILD_DIR": str(self.root / "machine-slots"),
            "YA_MACHINE_BUILD_TIMEOUT": "20",
            "YA_BUILD_MAX_LOAD": "100000",
            "YA_CHECKOUT_LEASE_TIMEOUT": "5",
            "YA_CHECKOUT_OWNER": "test-suite",
            "YA_CHECKOUT_OWNER_LABEL": "",
            "YA_CHECKOUT_STEAL": "",
            "DSH_SESSION_ID": "",
        }
        self.saved = {key: os.environ.get(key) for key in self.environment}
        for key in [key for key in os.environ if key == lease.LEASE_ENV]:
            self.saved.setdefault(key, os.environ.get(key))
            os.environ.pop(key)
        os.environ.update(self.environment)
        self.addCleanup(self._restore_environment)
        # Every test builds as this checkout's owner. The fixture claims it under the same kernel
        # lock a build takes, so "unowned" is an explicit state a test has to create itself.
        lease.claim_owner(checkout=self.checkout, command="test fixture")
        # service.build() bounds the machine's REAL object cache after a successful build, so a test
        # run could trim production state -- a suite nobody can run twice. The budget itself is
        # tested in test_cache.py; here the call is a spy, which also makes "does a failed build
        # check it" an assertion instead of a claim.
        self.cache_enforced: list[dict] = []
        cache_patch = mock.patch.object(service.cache, "enforce_budget",
                                        lambda *args, **kwargs: self.cache_enforced.append(kwargs))
        cache_patch.start()
        self.addCleanup(cache_patch.stop)
        self.standard_targets()
        self.write_graph()

    def _restore_environment(self) -> None:
        for key, value in self.saved.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value

    # -- fixtures ---------------------------------------------------------------------------
    @property
    def sdk_platform(self) -> str:
        return vulkan_sdk.platform_dirs()[0]

    def sdk_lib(self, version: str = "9.9.9") -> Path:
        directory = (self.checkout / "Engine" / "ThirdParty" / "VulkanSDK" / version
                     / self.sdk_platform)
        (directory / vulkan_sdk.lib_dir_name()).mkdir(parents=True, exist_ok=True)
        (directory / "share" / "vulkan" / "explicit_layer.d").mkdir(parents=True, exist_ok=True)
        (directory / "share" / "vulkan" / "icd.d").mkdir(parents=True, exist_ok=True)
        return directory / vulkan_sdk.lib_dir_name()

    def standard_targets(self) -> None:
        (self.state / "targets.json").write_text(json.dumps({
            "ya-runtime": {"name": "ya-runtime", "kind": "binary",
                           "targetfile": "build/macosx/arm64/debug/ya-runtime",
                           "linkdirs": [{"value": str(self.sdk_lib())}],
                           "includedirs": [], "deps": []},
        }), encoding="utf-8")

    def write_graph(self, names: tuple[str, ...] = ("ya-runtime",), error: str = "") -> None:
        lines = ["YAPROOF|config|macosx|arm64|debug"]
        if error:
            lines.append("YAPROOF|error|" + error)
        for name in names:
            targetfile = "build/macosx/arm64/debug/" + name
            lines.append("|".join(("YAPROOF", "target", name, "Engine/xmake.lua", targetfile, "binary")))
            lines.append("|".join(("YAPROOF", "src", name, "Engine/Programs/" + name + "/Entry.cpp")))
            lines.append("|".join(("YAPROOF", "hdr", name, "xmake.lua")))
        lines.append("YAPROOF|done|" + str(len(names)))
        (self.state / "graph.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    def calls(self) -> list[str]:
        return [line for line in (self.state / "calls.log").read_text(encoding="utf-8").splitlines() if line]

    def build_lines(self) -> list[str]:
        return [line for line in self.calls() if not line.startswith(("show ", "l "))]

    def proof_file(self) -> Path:
        return self.checkout / "build" / ".build-proofs" / "macosx-arm64-debug" / "ya-runtime.json"


class TargetQueryTest(TempCheckout):
    def test_artifact_is_the_one_the_configuration_names(self) -> None:
        expected = self.checkout / "build" / "macosx" / "arm64" / "debug" / "ya-runtime"
        self.assertEqual(targets.artifact("ya-runtime", must_exist=False, checkout=self.checkout),
                         expected)
        self.assertEqual(targets.query("ya-runtime", checkout=self.checkout).kind, "binary")

    def test_the_graph_is_asked_once_per_process(self) -> None:
        for _ in range(3):
            targets.query("ya-runtime", checkout=self.checkout)
        self.assertEqual(len([line for line in self.calls() if line.startswith("show ")]), 1)

    def test_an_explicit_override_wins_and_is_checked(self) -> None:
        pinned = self.root / "hand-built"
        pinned.write_bytes(b"x")
        self.assertEqual(targets.artifact("ya-runtime", override=pinned, checkout=self.checkout), pinned)
        with self.assertRaises(targets.TargetQueryError):
            targets.artifact("ya-runtime", override=self.root / "absent", checkout=self.checkout)

    def test_an_unbuilt_target_says_so_instead_of_returning_a_path(self) -> None:
        with self.assertRaises(targets.TargetQueryError) as caught:
            targets.artifact("ya-runtime", checkout=self.checkout)
        self.assertIn("not built in this configuration", str(caught.exception))

    def test_an_unconfigured_checkout_fails_once_not_per_call(self) -> None:
        (self.state / "targets.json").write_text("{}", encoding="utf-8")
        other = self.root / "other-checkout"
        other.mkdir()
        for _ in range(3):
            with self.assertRaises(targets.TargetQueryError):
                targets.query("ya-runtime", checkout=other)
        shows = [line for line in self.calls() if line.startswith("show ")]
        self.assertEqual(len(shows), 1, shows)

    def test_a_checkout_that_does_not_exist_is_a_query_failure_not_a_crash(self) -> None:
        with self.assertRaises(targets.TargetQueryError):
            targets.query("ya-runtime", checkout=self.root / "absent")


class VulkanSdkTest(TempCheckout):
    def test_the_sdk_comes_from_what_the_build_links(self) -> None:
        sdk = vulkan_sdk.selected(checkout=self.checkout)
        self.assertIsNotNone(sdk)
        self.assertEqual(sdk.version, "9.9.9")
        self.assertEqual(sdk.directory.name, self.sdk_platform)

    def test_the_child_environment_offers_the_layer_dir_without_overwriting_the_caller(self) -> None:
        if sys.platform != "darwin":
            self.skipTest("child_env augments the macOS loader path only; elsewhere it is a no-op")
        env = vulkan_sdk.child_env({}, checkout=self.checkout)
        self.assertTrue(env["DYLD_LIBRARY_PATH"].endswith("macOS/lib"))
        self.assertTrue(env["VK_ICD_FILENAMES"].endswith("MoltenVK_icd.json"))
        self.assertTrue(env["VK_LAYER_PATH"].endswith("explicit_layer.d"))
        owned = vulkan_sdk.child_env({"VK_ICD_FILENAMES": "/my/own.json"}, checkout=self.checkout)
        self.assertEqual(owned["VK_ICD_FILENAMES"], "/my/own.json")

    def test_the_disk_fallback_mirrors_the_build_rule(self) -> None:
        # No configure, so the answer can only come from the directory scan -- and that scan has to
        # agree with the package rule (string sort over version names), or the fallback would name a
        # different version than the next configure picks.
        root = self.root / "fallback"
        for version in ("1.9.0", "1.10.0"):
            header = (root / "Engine" / "ThirdParty" / "VulkanSDK" / version / self.sdk_platform
                      / vulkan_sdk.include_dir_name() / "vulkan")
            header.mkdir(parents=True)
            (header / "vulkan.h").write_text("/* header */\n", encoding="utf-8")
        empty = root / "fake"
        empty.mkdir()
        (empty / "targets.json").write_text("{}", encoding="utf-8")
        (empty / "graph.txt").write_text("YAPROOF|config|macosx|arm64|debug\nYAPROOF|done|0\n",
                                         encoding="utf-8")
        sdk = vulkan_sdk.selected(checkout=root)
        self.assertIsNotNone(sdk)
        self.assertEqual(sdk.version, "1.9.0")  # string order, exactly as xmake's table.sort

    def test_the_debugger_environment_is_generated_from_the_selection(self) -> None:
        (self.state / "targets.json").write_text(json.dumps({
            "ya-runtime": {"name": "ya-runtime", "kind": "binary",
                           "targetfile": "build/macosx/arm64/debug/ya-runtime",
                           "linkdirs": [{"value": str(self.sdk_lib())}], "includedirs": [], "deps": []},
        }), encoding="utf-8")
        body = vulkan_sdk.debug_env(checkout=self.checkout)
        if sys.platform != "darwin":
            self.assertEqual(body, "")
            return
        self.assertIn("VK_LAYER_PATH=", body)
        self.assertIn("9.9.9", body)


class BuildServiceTest(TempCheckout):
    def test_a_successful_build_pins_the_root_and_records_a_proof(self) -> None:
        code = service.build(["ya-runtime"], checkout=self.checkout)
        self.assertEqual(code, 0)
        lines = self.build_lines()
        self.assertEqual(len(lines), 1, lines)
        self.assertTrue(lines[0].startswith("-P " + str(self.checkout)), lines[0])
        self.assertIn("--linkjobs=1", lines[0])
        self.assertTrue(self.proof_file().is_file(), "no proof was written")
        proof = json.loads(self.proof_file().read_text(encoding="utf-8"))
        self.assertEqual(proof["root"], "ya-runtime")
        self.assertEqual(proof["config"], {"plat": "macosx", "arch": "arm64", "mode": "debug"})

    def test_a_failed_build_leaves_no_proof_behind(self) -> None:
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        self.assertTrue(self.proof_file().is_file())
        os.environ["YA_FAKE_BUILD_EXIT"] = "3"
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 3)
        self.assertFalse(self.proof_file().is_file(), "a failed build kept the previous proof")

    def test_no_input_move_means_no_proof_either(self) -> None:
        # A file that appears WHILE the build runs is a change no digest can see: xmake froze its
        # graph at configure time. The proof compares input SELECTIONS, so this must not attest.
        moved = self.checkout / "Engine" / "Programs" / "ya-runtime" / "Entry.cpp"
        moved.parent.mkdir(parents=True)
        moved.write_text("// input\n", encoding="utf-8")
        os.environ["YA_FAKE_TOUCH"] = str(moved)
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        self.assertFalse(self.proof_file().is_file(), "a build that moved its own input was attested")

    def test_an_unavailable_graph_builds_without_attesting(self) -> None:
        self.write_graph(error="this checkout is not configured")
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        self.assertFalse(self.proof_file().is_file())
        self.assertEqual(len(self.build_lines()), 1)

    def test_a_target_nobody_declared_builds_without_attesting(self) -> None:
        self.assertEqual(service.build(["ya-render-3d-test"], checkout=self.checkout), 0)
        self.assertFalse(self.proof_file().is_file())

    def _graph(self):
        graph, active, error = proof.read_graph(self.checkout)
        self.assertFalse(error, error)
        return graph, active

    def test_a_build_definition_in_the_output_area_does_not_invalidate_the_proof(self) -> None:
        # Engine/Saved is where a run writes: logs, screenshots, and -- the case that made this
        # necessary -- a temporary copy of a project for an isolated campaign, WITH its own xmake.lua.
        # Counting that as a build definition of this checkout reported the proof as inputs-changed for
        # a file the build itself produced.
        engine_definition = self.checkout / "Engine" / "YA.xmake.lua"
        engine_definition.write_text("-- real engine build definition\n", encoding="utf-8")
        self.write_graph()
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        graph, active = self._graph()
        self.assertEqual(proof.verify(self.checkout, graph, active, ["ya-runtime"])[0], "ok")
        copied = self.checkout / "Engine" / "Saved" / "Automation" / "RPG" / "smoke"
        for name in ("project/xmake.lua", "save-source/xmake.lua", "project/sub.xmake.lua"):
            path = copied / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("-- a copied project is output, not a build definition\n", encoding="utf-8")
        status, reason = proof.verify(self.checkout, graph, active, ["ya-runtime"])
        self.assertEqual(status, "ok", reason)
        inputs = proof.input_paths(self.checkout, graph, "ya-runtime")
        self.assertNotIn("Engine/Saved/Automation/RPG/smoke/project/xmake.lua", inputs)
        self.assertIn("Engine/YA.xmake.lua", inputs)

    def test_a_real_build_definition_change_still_invalidates_the_proof(self) -> None:
        # The exclusion must not swallow Engine/: a genuine build definition under it is still an input.
        engine_definition = self.checkout / "Engine" / "YA.xmake.lua"
        engine_definition.write_text("-- real engine build definition\n", encoding="utf-8")
        self.write_graph()
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        graph, active = self._graph()
        self.assertEqual(proof.verify(self.checkout, graph, active, ["ya-runtime"])[0], "ok")
        engine_definition.write_text("-- real engine build definition, changed\n", encoding="utf-8")
        status, reason = proof.verify(self.checkout, graph, active, ["ya-runtime"])
        self.assertEqual(status, "inputs-changed", reason)

    def test_the_moved_verification_scripts_stay_in_the_input_superset(self) -> None:
        # They were Script/**.py inputs before the move; the scan follows them instead of quietly
        # relaxing the conservative contract (whether they SHOULD trigger a runtime proof is a design
        # question this move does not reopen).
        moved = self.checkout / "Engine" / "Test" / "Integration" / "render" / "smoke_runtime.py"
        moved.parent.mkdir(parents=True)
        moved.write_text("# automation that used to live under Script/\n", encoding="utf-8")
        self.write_graph()
        graph, _ = self._graph()
        inputs = proof.input_paths(self.checkout, graph, "ya-runtime")
        self.assertIn("Engine/Test/Integration/render/smoke_runtime.py", inputs)

    def test_a_build_waits_for_a_configure_in_another_process(self) -> None:
        # The invariant the build entry owns: a direct build cannot compile while another process
        # reconfigures the same checkout. Ordering is measured, not assumed: the configure stamps
        # its release, the fake build stamps its invocation, and the build must come after.
        stamp = self.root / "build-stamps.log"
        released = self.root / "configure-released"
        os.environ["YA_FAKE_BUILD_STAMP"] = str(stamp)
        holder = _child_script(self.root, "configure.py",
                               "with lease.held('configure', checkout=Path(sys.argv[1]), timeout=10):\n"
                               "    print('configuring', flush=True)\n"
                               "    time.sleep(float(sys.argv[2]))\n"
                               "open(sys.argv[3], 'w', encoding='utf-8').write(str(time.monotonic_ns()))\n")
        child = launch.spawn([sys.executable, str(holder), str(self.checkout), "1.0", str(released)],
                                 stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(child.stdout.readline().strip(), "configuring")
            started = time.monotonic()
            code = service.build(["ya-runtime"], checkout=self.checkout)
            elapsed = time.monotonic() - started
        finally:
            child.wait(timeout=30)
        self.assertEqual(code, 0)
        self.assertGreaterEqual(elapsed, 0.5, "the build did not wait for the configure")
        build_stamp = int(stamp.read_text(encoding="utf-8").splitlines()[0])
        released_stamp = int(released.read_text(encoding="utf-8"))
        self.assertGreaterEqual(build_stamp, released_stamp,
                                "the build started before the configure finished")

    def test_publish_writes_the_env_file_and_removes_it_without_an_sdk(self) -> None:
        path = service.publish_debug_env(checkout=self.checkout)
        if sys.platform != "darwin":
            self.assertIsNone(path)
            return
        self.assertIsNotNone(path)
        self.assertIn("Generated by ./ya cfg", path.read_text(encoding="utf-8"))
        bare = self.root / "no-sdk"
        (bare / "Engine").mkdir(parents=True)
        # Reading a checkout is owner-checked too (a reader must not run in someone else's tree).
        lease.claim_owner(checkout=bare, command="test fixture")
        self.assertIsNone(service.publish_debug_env(checkout=bare))
        (bare / "Engine" / "Saved").mkdir(parents=True, exist_ok=True)
        (bare / "Engine" / "Saved" / "vulkan-debug.env").write_text("stale\n", encoding="utf-8")
        self.assertIsNone(service.publish_debug_env(checkout=bare))
        self.assertFalse((bare / "Engine" / "Saved" / "vulkan-debug.env").exists(),
                         "a stale env file survived the loss of its SDK")


def _child_script(directory: Path, name: str, body: str) -> Path:
    path = directory / name
    path.write_text("import sys, time\n"
                    "sys.path.insert(0, " + repr(str(SCRIPT_DIR)) + ")\n"
                    "from pathlib import Path\n"
                    "from ya_tools.build import lease\n" + body, encoding="utf-8")
    return path


class CacheBudgetCallTest(TempCheckout):
    """Bounding the shared object cache is a property of a SUCCESSFUL build, not of every build."""

    def test_a_successful_build_checks_the_budget_once(self) -> None:
        self.assertEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        self.assertEqual(len(self.cache_enforced), 1)

    def test_a_failed_build_leaves_the_cache_alone(self) -> None:
        os.environ["YA_FAKE_BUILD_EXIT"] = "3"
        self.assertNotEqual(service.build(["ya-runtime"], checkout=self.checkout), 0)
        self.assertEqual(self.cache_enforced, [])


class LeaseTest(TempCheckout):
    def test_reentrant_in_one_process_and_released_afterwards(self) -> None:
        with lease.held("outer", checkout=self.checkout):
            with lease.held("inner", checkout=self.checkout):
                with lease.reading("innermost reader", checkout=self.checkout):
                    self.assertTrue(lease.lock_path(self.checkout).is_file())
        self.assertNotIn(lease.LEASE_ENV, os.environ)
        with lease.held("after", checkout=self.checkout, timeout=1):
            pass

    def test_a_second_process_is_excluded_and_the_wait_is_finite(self) -> None:
        holder = _child_script(self.root, "holder.py",
                               "with lease.held('child', checkout=Path(sys.argv[1]), timeout=10):\n"
                               "    print('held', flush=True)\n"
                               "    time.sleep(float(sys.argv[2]))\n")
        child = launch.spawn([sys.executable, str(holder), str(self.checkout), "1.2"],
                                 stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(child.stdout.readline().strip(), "held")
            started = time.monotonic()
            with self.assertRaises(lease.LeaseTimeout):
                with lease.held("impatient", checkout=self.checkout, timeout=0.3):
                    pass
            self.assertLess(time.monotonic() - started, 10)
            with self.assertRaises(lease.LeaseTimeout):
                with lease.reading("impatient reader", checkout=self.checkout, timeout=0.2):
                    pass
        finally:
            child.wait(timeout=30)
        with lease.held("after", checkout=self.checkout, timeout=5):
            pass

    def test_readers_coexist_and_exclude_a_writer(self) -> None:
        reader = _child_script(self.root, "reader.py",
                               "with lease.reading('reader', checkout=Path(sys.argv[1]), timeout=10):\n"
                               "    print('reading', flush=True)\n"
                               "    time.sleep(float(sys.argv[2]))\n")
        first = launch.spawn([sys.executable, str(reader), str(self.checkout), "1.0"],
                                 stdout=subprocess.PIPE, text=True)
        second = launch.spawn([sys.executable, str(reader), str(self.checkout), "1.0"],
                                  stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(first.stdout.readline().strip(), "reading")
            self.assertEqual(second.stdout.readline().strip(), "reading")
            with self.assertRaises(lease.LeaseTimeout):
                with lease.held("writer", checkout=self.checkout, timeout=0.3):
                    pass
        finally:
            first.wait(timeout=30)
            second.wait(timeout=30)
        with lease.held("writer after readers", checkout=self.checkout, timeout=5):
            pass

    def test_a_writer_inside_a_reader_is_refused_in_the_same_process(self) -> None:
        # A shared lock plus a second exclusive acquire in one process either deadlocks on our own
        # lock or appears to succeed while other readers still hold theirs. Neither is acceptable,
        # so the upgrade is a named error rather than a silent pass-through.
        with lease.reading("outer reader", checkout=self.checkout):
            with self.assertRaises(lease.LeaseUpgradeRefused) as caught:
                with lease.held("inner writer", checkout=self.checkout):
                    pass
            self.assertIn("exclusive", str(caught.exception))
            with lease.reading("nested reader", checkout=self.checkout):
                pass
        with lease.held("after the refusal", checkout=self.checkout, timeout=1):
            pass

    def test_an_exclusive_holder_may_open_a_reader_inside(self) -> None:
        # The safe direction: the strongest mode held is the one that matters, and a reader inside
        # an exclusive transaction adds no weaker claim.
        with lease.held("writer", checkout=self.checkout, timeout=2):
            with lease.reading("reader inside the writer", checkout=self.checkout):
                with lease.held("writer inside that", checkout=self.checkout, timeout=2):
                    pass

    def test_a_child_requesting_exclusive_inside_a_shared_ancestor_is_refused(self) -> None:
        # The cross-process half of the same hole: the inherited token says "pass through", not
        # "become exclusive" -- other readers of the ancestor may still be running.
        child = _child_script(self.root, "escalate.py",
                              "try:\n"
                              "    with lease.held('child writer', checkout=Path(sys.argv[1]), timeout=1):\n"
                              "        print('bug: writer entered', flush=True)\n"
                              "except lease.LeaseUpgradeRefused:\n"
                              "    print('refused', flush=True)\n")
        with lease.reading("shared ancestor", checkout=self.checkout):
            finished = launch.probe([sys.executable, str(child), str(self.checkout)],
                                      capture_output=True, text=True, timeout=30)
        self.assertEqual(finished.stdout.strip(), "refused", finished.stdout + finished.stderr)

    def test_a_killed_holder_does_not_leave_a_lock_that_block_or_gets_stolen(self) -> None:
        # The protocol that used to exist here judged a stale owner and then REMOVED the lock
        # directory; between the judgement and the removal another process could have taken it, and
        # the removal deleted the new holder. A kernel lock has no reclaim step at all: death
        # releases it, so there is nothing to judge and nothing to delete.
        holder = _child_script(self.root, "killed.py",
                               "with lease.held('doomed', checkout=Path(sys.argv[1]), timeout=10):\n"
                               "    print('held', flush=True)\n"
                               "    time.sleep(30)\n")
        child = launch.spawn([sys.executable, str(holder), str(self.checkout)],
                                 stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(child.stdout.readline().strip(), "held")
            child.kill()
        finally:
            child.wait(timeout=30)
        started = time.monotonic()
        with lease.held("after the kill", checkout=self.checkout, timeout=5):
            self.assertLess(time.monotonic() - started, 2.0, "a dead holder must not make us wait")

    def test_mutual_exclusion_across_processes(self) -> None:
        # The property the TOCTOU broke: at most one holder at any instant. Each critical section
        # is stamped on entry and exit; overlapping intervals would mean two holders.
        log = self.root / "critical.log"
        hammer = _child_script(self.root, "hammer.py",
                               "log = Path(sys.argv[2])\n"
                               "for _ in range(int(sys.argv[3])):\n"
                               "    with lease.held('hammer', checkout=Path(sys.argv[1]), timeout=60):\n"
                               "        enter = time.monotonic_ns()\n"
                               "        time.sleep(0.01)\n"
                               "        leave = time.monotonic_ns()\n"
                               "    with open(log, 'a', encoding='utf-8') as handle:\n"
                               "        handle.write(str(enter) + ' ' + str(leave) + '\\n')\n"
                               "    time.sleep(0.005)\n")
        workers = [launch.spawn([sys.executable, str(hammer), str(self.checkout), str(log), "5"])
                   for _ in range(4)]
        for worker in workers:
            self.assertEqual(worker.wait(timeout=120), 0)
        intervals = []
        for line in log.read_text(encoding="utf-8").splitlines():
            enter, leave = (int(part) for part in line.split())
            intervals.append((enter, leave))
        self.assertEqual(len(intervals), 20, "every worker must have entered 5 times")
        intervals.sort()
        for (_, previous_leave), (next_enter, _) in zip(intervals, intervals[1:]):
            self.assertLessEqual(previous_leave, next_enter,
                                 "two holders overlapped: " + str(intervals))

    def test_a_child_of_the_holder_passes_through_instead_of_deadlocking(self) -> None:
        grandchild = _child_script(self.root, "grandchild.py",
                                   "with lease.held('grandchild', checkout=Path(sys.argv[1]), timeout=0.5):\n"
                                   "    print('passed through', flush=True)\n")
        parent = _child_script(self.root, "parent.py",
                               "with lease.held('parent', checkout=Path(sys.argv[1]), timeout=5):\n"
                               "    time.sleep(0.2)\n"
                               "    inside = subprocess.run([sys.executable, sys.argv[2], sys.argv[1]],\n"
                               "                            capture_output=True, text=True, timeout=30)\n"
                               "    print(inside.stdout.strip() or inside.stderr.strip()[-200:], flush=True)\n")
        # The parent needs subprocess imported by the child script body, which _child_script does not.
        parent.write_text(parent.read_text(encoding="utf-8").replace("import sys, time",
                                                                            "import subprocess, sys, time"),
                          encoding="utf-8")
        finished = launch.probe([sys.executable, str(parent), str(self.checkout), str(grandchild)],
                                  capture_output=True, text=True, timeout=60)
        self.assertIn("passed through", finished.stdout, finished.stdout + finished.stderr)

    def test_a_child_of_a_crashed_holder_takes_the_lock_instead_of_passing_through(self) -> None:
        # A stale token in the environment is not permission: it only means "pass through" while
        # somebody still HOLDS the lock, which is exactly what the non-blocking attempt proves.
        root = self.checkout
        stale = os.environ.get(lease.LEASE_ENV)
        os.environ[lease.LEASE_ENV] = "a-token-nobody-holds"
        try:
            started = time.monotonic()
            with lease.held("after a crash", checkout=root, timeout=2):
                self.assertLess(time.monotonic() - started, 1.0)
        finally:
            if stale is None:
                os.environ.pop(lease.LEASE_ENV, None)
            else:
                os.environ[lease.LEASE_ENV] = stale


class CheckoutOwnerTest(TempCheckout):
    """Who may build: the owner record names an identity, and it is explicitly NOT a lock."""

    def unown(self) -> None:
        lease.owner_path(self.checkout).unlink(missing_ok=True)
        lease.owner_log_path(self.checkout).unlink(missing_ok=True)

    def as_owner(self, value: str) -> None:
        os.environ[lease.OWNER_ENV] = value

    def build(self) -> int:
        return service.build(["ya-runtime"], checkout=self.checkout)

    def test_an_unowned_checkout_refuses_a_build_until_it_is_claimed(self) -> None:
        self.unown()
        with self.assertRaises(lease.CheckoutOwnerUnknown) as caught:
            self.build()
        message = str(caught.exception)
        for token in ("has no owner record", "--claim-owner", "./ya setup", lease.OWNER_ENV):
            self.assertIn(token, message)
        self.assertEqual(self.calls(), [], "a refused build must not reach xmake")
        lease.request_claim()
        self.assertEqual(self.build(), 0)
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "test-suite")
        self.assertTrue(self.proof_file().is_file())

    def test_a_second_owner_is_refused_with_the_first_owner_and_both_ways_out(self) -> None:
        self.unown()
        self.as_owner("alice")
        lease.claim_owner(checkout=self.checkout, command="first")
        self.as_owner("bob")
        with self.assertRaises(lease.CheckoutOwnedByOther) as caught:
            self.build()
        message = str(caught.exception)
        for token in ("alice", "--claim-owner", "YA_CHECKOUT_OWNER=alice",
                      str(self.checkout), "claimed", "resolved from YA_CHECKOUT_OWNER",
                      "build/.locks/checkout-owner.log"):
            self.assertIn(token, message)
        self.assertEqual(caught.exception.owner, "alice")
        self.assertEqual(self.calls(), [], "a refused build must not reach xmake")

    def test_a_takeover_succeeds_and_the_log_records_where_it_came_from(self) -> None:
        self.unown()
        self.as_owner("alice")
        lease.claim_owner(checkout=self.checkout, command="first")
        self.as_owner("bob")
        lease.request_claim()
        self.assertEqual(self.build(), 0)
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "bob")
        last = lease.owner_log_path(self.checkout).read_text(encoding="utf-8").splitlines()[-1]
        entry = json.loads(last)
        self.assertEqual(entry["from"], "alice")
        self.assertEqual(entry["to"], "bob")

    def test_the_same_owner_builds_repeatedly_and_readers_are_checked_too(self) -> None:
        self.assertEqual(self.build(), 0)
        self.assertEqual(self.build(), 0)
        self.as_owner("bob")
        with self.assertRaises(lease.CheckoutOwnedByOther):
            with lease.reading("run", checkout=self.checkout):
                pass
        self.as_owner("test-suite")
        with lease.reading("run", checkout=self.checkout):
            pass

    def test_the_explicit_owner_environment_wins_over_the_session(self) -> None:
        os.environ["DSH_SESSION_ID"] = "session-abc"
        os.environ[lease.OWNER_ENV] = "explicit-owner"
        current = lease.identity()
        self.assertEqual(current.id, "explicit-owner")
        self.assertIn("YA_CHECKOUT_OWNER", current.source)
        os.environ.pop(lease.OWNER_ENV, None)
        current = lease.identity()
        self.assertEqual(current.id, "dsh:session-abc")
        self.assertIn("DSH_SESSION_ID", current.source)

    def test_the_takeover_log_keeps_only_the_last_fifty_entries(self) -> None:
        self.unown()
        for index in range(60):
            self.as_owner("owner-" + str(index % 7))
            lease.request_claim()
            with lease.held("claim " + str(index), checkout=self.checkout):
                pass
        lines = lease.owner_log_path(self.checkout).read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(lines), lease.OWNER_LOG_LIMIT)
        self.assertEqual(json.loads(lines[-1])["to"], "owner-" + str(59 % 7))

    def test_a_corrupt_record_is_refused_and_then_claimable(self) -> None:
        self.unown()
        path = lease.owner_path(self.checkout)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("{not json", encoding="utf-8")
        with self.assertRaises(lease.CheckoutOwnerUnknown) as caught:
            self.build()
        message = str(caught.exception)
        self.assertIn("not valid JSON", message)
        self.assertIn("--claim-owner", message)
        lease.request_claim()
        self.assertEqual(self.build(), 0)
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "test-suite")

    def test_an_owner_from_a_dead_session_is_taken_over_without_a_liveness_check(self) -> None:
        self.unown()
        self.as_owner("dsh:dead-session")
        lease.claim_owner(checkout=self.checkout, command="long gone")
        self.as_owner("alice")
        with self.assertRaises(lease.CheckoutOwnedByOther):
            self.build()
        lease.request_claim()
        self.assertEqual(self.build(), 0)
        last = lease.owner_log_path(self.checkout).read_text(encoding="utf-8").splitlines()[-1]
        self.assertEqual(json.loads(last)["from"], "dsh:dead-session")

    def test_a_killed_child_that_held_the_build_does_not_trap_the_next_owner(self) -> None:
        holder = _child_script(self.root, "killed-owner.py",
                               "with lease.held('doomed build', checkout=Path(sys.argv[1]), timeout=10):\n"
                               "    print('held', flush=True)\n"
                               "    time.sleep(30)\n")
        child = launch.spawn([sys.executable, str(holder), str(self.checkout)],
                                 stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(child.stdout.readline().strip(), "held")
            child.kill()
        finally:
            child.wait(timeout=30)
        started = time.monotonic()
        self.assertEqual(self.build(), 0, "the next owner must take the released lock, not report a mismatch")
        self.assertLess(time.monotonic() - started, 5.0, "a dead holder must not make us wait")

    def test_two_concurrent_claims_have_one_winner_and_the_loser_sees_it(self) -> None:
        gate = self.root / "claim-gate"
        holder = _child_script(self.root, "hold-for-race.py",
                               "with lease.held('hold', checkout=Path(sys.argv[1]), timeout=30):\n"
                               "    print('held', flush=True)\n"
                               "    time.sleep(2.0)\n")
        holder_process = launch.spawn([sys.executable, str(holder), str(self.checkout)],
                                      stdout=subprocess.PIPE, text=True)
        self.assertEqual(holder_process.stdout.readline().strip(), "held")

        claimant = _child_script(self.root, "claim-race.py",
                                 "lease.request_claim()\n"
                                 "print('ready', flush=True)\n"
                                 "while not Path(sys.argv[2]).exists():\n"
                                 "    time.sleep(0.01)\n"
                                 "try:\n"
                                 "    with lease.held('claim', checkout=Path(sys.argv[1]), timeout=30):\n"
                                 "        print('claimed ' + lease.identity().id, flush=True)\n"
                                 "        time.sleep(0.5)\n"
                                 "except lease.CheckoutOwnedByOther as error:\n"
                                 "    print('lost to ' + error.owner, flush=True)\n")
        children = [launch.spawn([sys.executable, str(claimant), str(self.checkout), str(gate)],
                                 stdout=subprocess.PIPE, text=True,
                                 env=dict(os.environ, YA_CHECKOUT_OWNER=name))
                    for name in ("alice", "bob")]
        for child in children:
            self.assertEqual(child.stdout.readline().strip(), "ready")
        gate.write_text("go\n", encoding="utf-8")
        holder_process.wait(timeout=30)
        outputs = [child.communicate(timeout=60)[0].strip() for child in children]
        winners = [line for line in outputs if line.startswith("claimed ")]
        losers = [line for line in outputs if line.startswith("lost to ")]
        self.assertEqual((len(winners), len(losers)), (1, 1), outputs)
        winner = winners[0].split(" ", 1)[1]
        self.assertEqual(losers[0], "lost to " + winner)
        self.assertEqual(lease.read_owner(self.checkout)["owner"], winner)

    def test_the_steal_environment_is_the_script_form_of_the_flag(self) -> None:
        self.unown()
        self.as_owner("alice")
        lease.claim_owner(checkout=self.checkout, command="first")
        self.as_owner("bob")
        os.environ[lease.STEAL_ENV] = "1"
        self.assertEqual(self.build(), 0)
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "bob")

    def test_setup_may_claim_an_unowned_checkout_but_never_steals_one(self) -> None:
        self.unown()
        lease.ensure_owner(checkout=self.checkout, command="setup")
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "test-suite")
        self.as_owner("bob")
        lease.claim_owner(checkout=self.checkout, command="first")
        self.as_owner("alice")
        os.environ[lease.OWNER_ENV] = "alice"
        with self.assertRaises(lease.CheckoutOwnedByOther):
            lease.ensure_owner(checkout=self.checkout, command="setup")

    def test_control_the_refusal_disappears_when_the_check_is_disabled(self) -> None:
        # Sensitivity: the refusal tests above fail if this control stops flipping. The switch is
        # a patched module attribute, never an environment variable a production run could set.
        self.unown()
        with mock.patch.object(lease, "_ENFORCE_OWNERSHIP", False):
            self.assertEqual(self.build(), 0)
        self.assertIsNone(lease.read_owner(self.checkout))

    def test_every_named_command_accepts_the_flag(self) -> None:
        from ya_cli.cli import build_parser

        parser = build_parser()
        for argv in (["b", "--claim-owner", "ya-runtime"],
                     ["test", "--claim-owner"],
                     ["run", "--claim-owner"],
                     ["run-editor", "--claim-owner"],
                     ["cfg", "--claim-owner"]):
            parsed = parser.parse_args(argv)
            self.assertTrue(getattr(parsed, "claim_owner", False), argv)

    def test_a_refusal_prints_only_the_owner_message_and_no_usage(self) -> None:
        from ya_cli import cli
        from ya_cli.commands import Command

        cases = (
            (lease.CheckoutOwnedByOther,
             "checkout /x is owned by \"alice\", claimed 2026-11-29T03:00:27+0800.\n"
             "  two ways forward:\n    ./ya b --claim-owner"),
            (lease.CheckoutOwnerUnknown,
             "checkout /x has no owner record.\n  claim it: ./ya b --claim-owner"),
        )
        for command in ("b", "test", "run", "run-editor", "cfg", "setup"):
            for error_type, message in cases:
                def refuse(_args, error_type=error_type, message=message):
                    raise error_type(message)

                table = (Command(command, "a command", None, refuse),)
                with self.subTest(command=command, error=error_type.__name__), \
                        mock.patch.object(cli, "command_table", lambda table=table: table), \
                        mock.patch.object(sys, "argv", ["ya", command]):
                    with self.assertRaises(SystemExit) as caught:
                        cli.main()
                output = caught.exception.code
                self.assertIsInstance(output, str, "a refusal is not a usage error (exit 2)")
                self.assertEqual(output, message)
                self.assertNotIn("usage:", output)
                self.assertIn("is owned by" if error_type is lease.CheckoutOwnedByOther
                              else "has no owner record", output)

    def test_setup_claims_an_unowned_checkout_and_runs_its_normal_steps(self) -> None:
        from ya_cli import commands

        self.unown()
        steps: list[str] = []

        class Args:
            no_extras = False

        with mock.patch.object(lease.workspace, "CHECKOUT", self.checkout), \
                mock.patch.object(commands.environment, "sync",
                                  lambda **_kwargs: steps.append("sync")), \
                mock.patch.object(commands, "_install_commit_hook",
                                  lambda: steps.append("hook")), \
                mock.patch.object(commands.xmake, "setup_workspace",
                                  lambda: steps.append("workspace")):
            commands.setup(Args())

        self.assertEqual(steps, ["sync", "hook", "workspace"])
        self.assertEqual(lease.read_owner(self.checkout)["owner"], "test-suite")


class CacheGenerationTest(TempCheckout):
    def test_a_configure_between_two_queries_is_not_answered_from_the_cache(self) -> None:
        native = targets.artifact("ya-runtime", must_exist=False, checkout=self.checkout)
        wasm_dir = self.checkout / "build" / "wasm" / "wasm32" / "debug"
        (self.state / "targets.json").write_text(json.dumps({
            "ya-runtime": {"name": "ya-runtime", "kind": "binary",
                           "targetfile": "build/wasm/wasm32/debug/ya-runtime.html",
                           "linkdirs": [], "includedirs": [], "deps": []},
        }), encoding="utf-8")
        lease.note_configure(self.checkout)  # the web package configures for wasm, in this process
        wasm = targets.artifact("ya-runtime", must_exist=False, checkout=self.checkout)
        self.assertEqual(wasm, wasm_dir / "ya-runtime.html")
        self.assertNotEqual(native, wasm)
        self.standard_targets()
        lease.note_configure(self.checkout)  # and restores
        restored = targets.artifact("ya-runtime", must_exist=False, checkout=self.checkout)
        self.assertEqual(restored, native)

    def test_a_failed_query_is_re_asked_after_the_configure_that_fixes_it(self) -> None:
        (self.state / "targets.json").write_text("{}", encoding="utf-8")
        with self.assertRaises(targets.TargetQueryError):
            targets.query("ya-runtime", checkout=self.checkout)
        self.standard_targets()
        with self.assertRaises(targets.TargetQueryError):
            targets.query("ya-runtime", checkout=self.checkout)
        lease.note_configure(self.checkout)
        self.assertEqual(targets.query("ya-runtime", checkout=self.checkout).kind, "binary")

    def test_the_sdk_selection_follows_the_generation_too(self) -> None:
        self.assertIsNotNone(vulkan_sdk.selected(checkout=self.checkout))
        newer = (self.checkout / "Engine" / "ThirdParty" / "VulkanSDK" / "9.9.10"
                 / self.sdk_platform)
        newer_lib = newer / vulkan_sdk.lib_dir_name()
        newer_lib.mkdir(parents=True)
        (self.state / "targets.json").write_text(json.dumps({
            "ya-runtime": {"name": "ya-runtime", "kind": "binary",
                           "targetfile": "build/macosx/arm64/debug/ya-runtime",
                           "linkdirs": [{"value": str(newer_lib)}],
                           "includedirs": [], "deps": []},
        }), encoding="utf-8")
        lease.note_configure(self.checkout)
        selected = vulkan_sdk.selected(checkout=self.checkout)
        self.assertEqual(selected.version, "9.9.10")


class ToolchainPythonTest(unittest.TestCase):
    """The em++ interpreter comes from an explicit choice or uv, never from PATH."""

    def test_path_alone_adds_no_candidate_and_uv_store_still_answers(self) -> None:
        with mock.patch.dict(os.environ, {"PATH": os.pathsep.join(("/usr/bin", "/bin"))}, clear=False):
            os.environ.pop(wasm.TOOLCHAIN_PYTHON_ENV, None)
            candidates = [path for path, _how in wasm.toolchain_python_candidates()]
        ways = [how for path, how in wasm.toolchain_python_candidates()]
        self.assertTrue(candidates, "the uv store must still answer with PATH=/usr/bin:/bin")
        self.assertFalse([path for path in candidates if path.startswith("/usr/bin/")], candidates)
        # PATH never contributes a candidate. Which of the two PATH-free sources answers depends
        # on the host: the uv store on POSIX, the running interpreter on Windows (uv stores a
        # Windows layout under %LOCALAPPDATA% that `uv python find` already covers).
        self.assertTrue({"the uv python store", "the interpreter running this script"} & set(ways),
                        "a PATH-free source must answer, and uv does not need to be on PATH")
        resolved, _how = wasm.toolchain_python()
        version = wasm.python_major_minor(resolved)
        self.assertIsNotNone(version)
        self.assertGreaterEqual(version, wasm.MIN_TOOLCHAIN_PYTHON)

    def test_nothing_usable_is_an_environment_answer_not_a_path_interpreter(self) -> None:
        empty = Path(tempfile.mkdtemp(prefix="ya-python-store-"))
        self.addCleanup(shutil.rmtree, empty, ignore_errors=True)
        environment = {"UV_PYTHON_INSTALL_DIR": str(empty), "PATH": "/usr/bin:/bin"}
        with mock.patch.dict(os.environ, environment, clear=False):
            os.environ.pop(wasm.TOOLCHAIN_PYTHON_ENV, None)
            with mock.patch.object(wasm, "MIN_TOOLCHAIN_PYTHON", (3, 13)):
                with self.assertRaises(wasm.ToolchainError) as caught:
                    wasm.toolchain_python()
        detail = str(caught.exception)
        self.assertIn("uv python install", detail)
        self.assertIn(wasm.TOOLCHAIN_PYTHON_ENV, detail)
        self.assertNotIn("PATH", detail.replace("off PATH", ""))

class ConfigureStateTest(TempCheckout):
    def setUp(self) -> None:
        super().setUp()
        state = self.checkout / ".xmake" / "macosx" / "arm64"
        state.mkdir(parents=True)
        (state / "xmake.conf").write_text('plat = "macosx"\nmode = "debug"\n', encoding="utf-8")
        (self.checkout / "compile_commands.json").write_text("[]\n", encoding="utf-8")

    def test_a_capture_restores_the_checkout_byte_for_byte(self) -> None:
        state = wasm.ConfigureState(self.checkout)
        snapshot = state.capture()
        (self.checkout / ".xmake" / "macosx" / "arm64" / "xmake.conf").write_text('plat = "wasm"\n',
                                                                                encoding="utf-8")
        (self.checkout / "compile_commands.json").write_text('[{"file": "wasm"}]\n', encoding="utf-8")
        (self.checkout / ".xmake" / "extra").mkdir()
        state.restore(snapshot)
        self.assertEqual(state.capture(), snapshot)

    def test_a_restore_that_cannot_write_raises_instead_of_lying(self) -> None:
        state = wasm.ConfigureState(self.checkout)
        snapshot = state.capture()
        blocker = self.checkout / "build" / "artifact"
        blocker.mkdir(parents=True)
        snapshot["build/artifact"] = b"not a file"
        with self.assertRaises(wasm.ConfigureRestoreError):
            state.restore(snapshot)


    def _package_roundtrip(self, fail_at=None, entrypoint="package"):
        from contextlib import ExitStack, nullcontext
        from types import SimpleNamespace
        from ya_cli import commands
        state = wasm.ConfigureState(self.checkout)
        debug_env = self.checkout / "Engine/Saved/vulkan-debug.env"
        debug_env.parent.mkdir(parents=True, exist_ok=True)
        debug_env.write_bytes(b"native SDK environment")
        before = state.capture()
        calls = []
        args = SimpleNamespace(project="Example", output="unused", platform="web",
                               command=entrypoint, engine_args=[], port=0,
                               force=True, config_arg=["--ya_enable_unity-build=n"],
                               build_arg=["--verbose"],
                               editor=False, smoke_run=False)
        def step(command, *_args):
            calls.append(command)
            config = self.checkout / ".xmake/macosx/arm64/xmake.conf"
            config.write_bytes(b"temporary wasm configure")
            debug_env.unlink(missing_ok=True)
            if len(calls) == fail_at:
                raise RuntimeError("injected package step failure")
        with ExitStack() as stack:
            for obj, name, value in (
                (commands.xmake, "require_project", self.checkout / "Example.yaproject"),
                (commands.xmake, "build_targets_for", ["ya-runtime", "Example"]),
                (commands.wasm, "environment", {}),
                (commands.wasm, "ConfigureState", state),
                (commands.wasm, "version", "test"),
                (commands.lease, "held", nullcontext()),
                (commands.lease, "note_configure", None),
            ):
                stack.enter_context(mock.patch.object(obj, name, return_value=value))
            stack.enter_context(mock.patch.object(commands, "_run_step", side_effect=step))
            stack.enter_context(mock.patch.object(commands, "_serve_package"))
            publication = stack.enter_context(mock.patch.object(commands.service, "publish_debug_env"))
            native = stack.enter_context(mock.patch.object(commands, "apply_build_flags"))
            action = getattr(commands, entrypoint)
            if fail_at is None:
                action(args)
            else:
                with self.assertRaisesRegex(RuntimeError, "injected"):
                    action(args)
            native.assert_not_called()
            publication.assert_not_called()
        self.assertEqual(state.capture(), before)
        self.assertIn("--ya_enable_unity-build=n", calls[0])
        if len(calls) >= 2:
            self.assertIn("--verbose", calls[1])
            self.assertIn("-r", calls[1])

    def test_web_flags_are_inside_the_restored_transaction(self):
        for entrypoint in ("package", "run"):
            with self.subTest(entrypoint=entrypoint):
                self._package_roundtrip(entrypoint=entrypoint)

    def test_every_web_failure_step_restores_the_original_native_configure(self):
        for entrypoint in ("package", "run"):
            for step in (1, 2, 3):
                with self.subTest(entrypoint=entrypoint, step=step):
                    self._package_roundtrip(fail_at=step, entrypoint=entrypoint)



class ArtifactsOutsideProofTest(TempCheckout):
    """A proof attests content; a file that drifted from it must be reported, and only that file.

    The distinction this class exists to protect: an incremental build legitimately leaves
    libraries at different mtimes, so "older than a sibling" is noise, while "differs from
    the recorded sha256" is a real mismatch. A check that cannot tell them apart reports 28
    false positives on a healthy tree and teaches everyone to ignore it.
    """

    def _write_proof(self, root_name: str, artifacts: list[tuple[str, Path]]) -> None:
        active = {"plat": "macosx", "arch": "arm64", "mode": "release"}
        data = {
            "schema": 2,
            "root": root_name,
            "config": active,
            "config_digest": "0" * 64,
            "inputs": {"digest": "0" * 64, "count": 1},
            "generated": [],
            "artifacts": [
                {"target": name, "artifact": str(path.relative_to(self.checkout)),
                 "sha256": proof.file_sha256(path), "size": path.stat().st_size, "bundle": []}
                for name, path in artifacts
            ],
            "missing": [],
        }
        proof.write_proof(self.checkout, active, data)

    def _build_artifact(self, relative: str, content: bytes) -> Path:
        path = self.checkout / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        return path

    def test_a_healthy_tree_reports_nothing(self) -> None:
        library = self._build_artifact("build/macosx/arm64/debug/libya-engine.dylib", b"engine")
        self._write_proof("ya-runtime", [("ya-engine", library)])
        self.assertEqual(targets.artifacts_outside_proof("ya-runtime", checkout=self.checkout), [])

    def test_a_file_that_drifted_from_its_proof_is_reported(self) -> None:
        library = self._build_artifact("build/macosx/arm64/debug/libya-engine.dylib", b"engine")
        self._write_proof("ya-runtime", [("ya-engine", library)])
        library.write_bytes(b"engine-plus-a-byte")
        mismatched = targets.artifacts_outside_proof("ya-runtime", checkout=self.checkout)
        self.assertEqual([name for name, _ in mismatched], ["ya-engine"])

    def test_a_missing_artifact_is_a_mismatch_not_silence(self) -> None:
        library = self._build_artifact("build/macosx/arm64/debug/libya-engine.dylib", b"engine")
        self._write_proof("ya-runtime", [("ya-engine", library)])
        library.unlink()
        mismatched = targets.artifacts_outside_proof("ya-runtime", checkout=self.checkout)
        self.assertEqual([name for name, _ in mismatched], ["ya-engine"])

    def test_an_unproven_target_is_not_called_stale(self) -> None:
        """'Never built in this configuration' is a different answer, raised by artifact()."""
        self._build_artifact("build/macosx/arm64/debug/libya-engine.dylib", b"engine")
        self.assertEqual(targets.artifacts_outside_proof("ya-runtime", checkout=self.checkout), [])


class WindowsLaunchTest(unittest.TestCase):
    def test_shebang_with_an_unquoted_path_that_has_spaces(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="ya-launch-test-")).resolve()
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        interpreter = root / "Program Files" / "Python" / "python.exe"
        interpreter.parent.mkdir(parents=True)
        interpreter.write_bytes(b"")
        script = root / "tool"
        script.write_text(f"#!{interpreter} -X utf8\n", encoding="utf-8")

        with mock.patch.object(launch.os, "name", "nt"):
            argv = launch._windows_shebang([str(script), "arg"])
        self.assertEqual(argv, [str(interpreter), "-X", "utf8", str(script), "arg"])

    def test_cmd_script_is_started_by_the_command_processor(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="ya-launch-test-")).resolve()
        self.addCleanup(shutil.rmtree, root, ignore_errors=True)
        script = root / "tool.cmd"
        script.write_text("@echo off\n", encoding="utf-8")

        with mock.patch.object(launch.os, "name", "nt"):
            argv = launch._windows_shebang([str(script), "arg"])
        self.assertEqual(Path(argv[0]).name.lower(), "cmd.exe")
        self.assertEqual(argv[-2:], [str(script), "arg"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
