"""The launch path borrows the build package's answers instead of re-deriving them.

`ya_tools.build` owns "where is this configuration's artifact" and "what environment
does a child get". A client that parsed `xmake show` text, or scanned SDK directories
for a version, would be a second answer beside it -- and a stale artifact looks exactly
like a build that never ran. These cases pin the delegation, and pin that the local code
no longer carries either of the old derivations.
"""

from __future__ import annotations

import ast
import sys
import types
import unittest
from pathlib import Path
from unittest import mock

from . import launch

ARTIFACT = Path("/fake/build/ya-runtime")
CHECKOUT = Path("/fake/checkout")


def fake_build_package(env=None):
    """Stub `ya_tools.build` with the two answers the launch path asks for."""
    calls: list[tuple] = []

    targets = types.ModuleType("ya_tools.build.targets")

    def artifact(name, *, override=None, must_exist=True, checkout=None):
        calls.append(("artifact", name, override, must_exist))
        return ARTIFACT

    targets.artifact = artifact

    workspace = types.ModuleType("ya_tools.build.workspace")
    workspace.CHECKOUT = CHECKOUT
    workspace.child_env = lambda base=None: dict(env if env is not None else {"FROM": "build"})

    package = types.ModuleType("ya_tools.build")
    package.targets = targets
    package.workspace = workspace
    modules = {"ya_tools.build": package,
               "ya_tools.build.targets": targets,
               "ya_tools.build.workspace": workspace}
    return calls, modules


class BuildPackageDelegationTest(unittest.TestCase):
    def test_the_artifact_is_the_configured_graphs_answer(self):
        calls, modules = fake_build_package()
        with mock.patch.dict(sys.modules, modules):
            self.assertEqual(launch.runtime_binary(), ARTIFACT)
        self.assertEqual(calls, [("artifact", "ya-runtime", None, True)])

    def test_an_explicit_binary_override_is_passed_through(self):
        calls, modules = fake_build_package()
        with mock.patch.dict(sys.modules, modules):
            launch.runtime_binary(override="/opt/hand-built/ya-runtime")
        self.assertEqual(calls, [("artifact", "ya-runtime", "/opt/hand-built/ya-runtime", True)])

    def test_the_environment_is_the_build_packages_child_env(self):
        _calls, modules = fake_build_package(env={"VK_ICD_FILENAMES": "/fake/icd.json"})
        with mock.patch.dict(sys.modules, modules):
            self.assertEqual(launch.engine_environment(), {"VK_ICD_FILENAMES": "/fake/icd.json"})

    def test_the_checkout_is_the_build_packages_checkout(self):
        _calls, modules = fake_build_package()
        with mock.patch.dict(sys.modules, modules):
            self.assertEqual(launch.workspace_root(), CHECKOUT)

    def test_a_checkout_without_the_build_package_says_so_in_one_sentence(self):
        # None in sys.modules is how Python marks "this import failed": the parent
        # package is unimportable, which is exactly the state of a checkout that has
        # not landed the build package yet.
        with mock.patch.dict(sys.modules, {"ya_tools.build": None}):
            with self.assertRaises(RuntimeError) as caught:
                launch.build_package()
        self.assertIn("ya_tools.build", str(caught.exception))

    def test_default_launch_composes_the_artifact_the_checkout_and_the_environment(self):
        _calls, modules = fake_build_package(env={"FROM": "child_env"})
        with mock.patch.dict(sys.modules, modules):
            engine = launch.default_launch()
        self.assertEqual(engine.binary, ARTIFACT)
        self.assertEqual(engine.workspace, CHECKOUT)
        self.assertEqual(engine.env, {"FROM": "child_env"})


class NoSecondDerivationTest(unittest.TestCase):
    """The old derivations must not creep back in beside the build package.

    Asserted structurally (imports and string constants), not by grepping the source:
    the module docstring says what used to happen here, and prose must not hold a test.
    """

    def test_the_launch_module_does_not_derive_these_answers_itself(self):
        source = Path(launch.__file__).read_text(encoding="utf-8")
        tree = ast.parse(source)

        imported = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                imported.update(alias.name.split(".")[0] for alias in node.names)
            elif isinstance(node, ast.ImportFrom) and node.module:
                imported.add(node.module.split(".")[0])
        self.assertNotIn("subprocess", imported, "the artifact query belongs to the build package")
        self.assertNotIn("re", imported, "nothing here parses command output")

        markers = ("VulkanSDK", "DYLD_LIBRARY_PATH", "VK_ICD_FILENAMES", "targetfile")
        literals = [node.value for node in ast.walk(tree)
                    if isinstance(node, ast.Constant) and isinstance(node.value, str)]
        for marker in markers:
            self.assertFalse([text for text in literals if marker in text],
                             f"launch.py still derives {marker} itself; that answer belongs "
                             "to ya_tools.build")


if __name__ == "__main__":
    unittest.main()
