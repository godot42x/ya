"""Regression checks for package-root audits and unsafe web pruning."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from ya_tools.package import bundle  # noqa: E402  (after sys.path: a script, not a package)


def dependency_graph_tool():
    """The ya-deps binary this checkout has built, or None.

    Two cases below judge what pruning does WITH the engine's dependency graph. Without the
    tool the graph cannot be produced at all, and the module used to report that as two hard
    errors -- red for the wrong reason, on a checkout that simply had not built the tool.
    """
    return next((path for path in sorted(bundle.WORKSPACE_ROOT.glob("build/*/*/*/ya-deps")) if path.is_file()), None)


GRAPH_REQUIRED = "ya-deps is not built (uv run --python 3.12 python Script/agent/ya_build.py ya-deps)"


class WebPackageTests(unittest.TestCase):
    def test_default_package_directory_is_scanned(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "Package" / "Example"
            root.mkdir(parents=True)
            project = root / "Example"
            project.mkdir()
            (project / "scene.json").write_text('{"texture":"Content:missing.png"}')
            with self.assertRaisesRegex(SystemExit, "missing.png"):
                bundle._verify_static_references(root, "Example")
            asset = root / "Example" / "Content" / "missing.png"
            asset.parent.mkdir(parents=True)
            asset.write_bytes(b"present")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(bundle._verify_static_references(root, "Example")["static_refs"], 1)

    def test_empty_scan_is_not_success(self):
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaisesRegex(SystemExit, "nothing was checked"):
                bundle._verify_static_references(Path(temp))

    def test_descriptor_icon_is_part_of_reference_roots(self):
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/HelloMaterial/HelloMaterial.yaproject")
        self.assertIn("Engine/Content/Branding/ya-icon.png",
                      bundle._referenced_workspace_paths(project))

    @unittest.skipUnless(dependency_graph_tool(), GRAPH_REQUIRED)
    def test_untraced_web_package_prunes_by_the_dependency_graph(self):
        # The allow set no longer needs a trace: the engine's dependency graph answers without running the game.
        # What must NOT happen is pruning against an empty set, which is why the graph answer is asserted to
        # contain a file the project really references.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        self.assertIsNotNone(bundle._referenced_workspace_paths(project))
        allow = bundle._web_prune_allow_set(project)
        self.assertIsNotNone(allow)
        self.assertIn("Content/Scenes/Title.scene.json", allow)

    @unittest.skipUnless(dependency_graph_tool(), GRAPH_REQUIRED)
    def test_a_project_referencing_source_models_is_refused_by_name(self):
        # HelloMaterial still names .obj/.fbx from its scenes. The shipped build cannot read them, so packaging it
        # for web must stop here and say which files -- not ship bytes nothing will open and call it a package.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/HelloMaterial/HelloMaterial.yaproject")
        with self.assertRaises(SystemExit) as raised:
            bundle._web_prune_allow_set(project)
        self.assertIn("SOURCE models", str(raised.exception))

    def test_every_document_format_the_engine_reads_has_a_producer(self):
        # The packer used to keep whole directories for formats whose internal references no producer reported:
        # an OBJ naming an MTL, a prefab naming components, a tileset naming its atlas. Every one of those now has a
        # producer (scenes and prefabs through the scene document, tilesets and animation sets through reflection),
        # so the list is empty and the fallback is gone. A future format added without a producer must add a REASON
        # here rather than silently relying on a folder being copied.
        self.assertEqual(bundle._UNSCANNED_COMPOSITE_SUFFIXES, ())
        self.assertFalse(hasattr(bundle, "_expand_unsupported_assets"))

    def test_a_source_model_in_the_closure_fails_the_package_with_its_name(self):
        # The shipped build links the glTF reader only, so an .obj/.fbx in a package is bytes nothing opens.
        # Shipping it silently is how "the model is missing" becomes a runtime surprise instead of a build error.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Assets/hero/hero.obj", "Content/Scenes/Title.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Assets/hero/hero.obj", message)
        self.assertIn("SOURCE models", message)

    def test_the_payload_cook_writes_is_shippable(self):
        # .glb is self-contained (JSON chunk + one BIN chunk) and the runtime links its reader, so the thing cook
        # writes has to be allowed -- it was refused by its own suffix list, which made every packaged model
        # impossible while the error still claimed "this build cannot read it".
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Models/Hero.glb", "Content/Scenes/Title.scene.json"}):
            # The gate is what this asserts: the allow set itself comes from the content, not from the closure.
            bundle._web_prune_allow_set(project)

    def test_a_gltf_that_names_its_buffers_by_uri_is_refused_with_its_own_reason(self):
        # Readable and safe-to-prune are different questions: a .gltf names buffers/images by URI, no producer reports
        # those edges, so pruning it to itself ships geometry pointing at files that were dropped.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Models/Hero.gltf", "Content/Scenes/Title.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Content/Models/Hero.gltf", message)
        self.assertIn("cook them to a self-contained .glb", message)


    def test_a_source_model_in_the_closure_fails_the_package_with_its_name(self):
        # The shipped build carries no model importer, so an .obj/.fbx/.gltf in a package is bytes nothing opens.
        # Shipping it silently is how "the model is missing" becomes a runtime surprise instead of a build error.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Assets/hero/hero.obj", "Content/Scenes/Title.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Assets/hero/hero.obj", message)
        self.assertIn("SOURCE models", message)

    def test_the_manifest_declares_every_mount_the_runtime_uses(self):
        # The runtime hard-codes the mount table and the package names its folders after the project: two statements
        # of one fact. Declared in the manifest, the package says where each namespace answers from.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            project = mock.Mock()
            project.name = "Demo"
            (root / "Demo/Content").mkdir(parents=True)
            (root / "Engine/ThirdParty").mkdir(parents=True)
            files = [{"path": "Demo/Content/a.json", "bytes": 1}, {"path": "Engine/x.json", "bytes": 1}]
            mounts = bundle._web_mounts(root, project, files)
        # ThirdParty is declared in the table but ships no file here, so it is not a namespace the running file
        # system will have: declaring it would make every package look incomplete.
        self.assertEqual([mount["name"] for mount in mounts], ["Engine", "GameRoot", "Content"])
        self.assertEqual({mount["path"] for mount in mounts}, {"Engine", "Demo", "Demo/Content"})

    def test_a_declared_mount_without_its_directory_stops_the_package(self):
        # A mount that resolves to nothing is how a game runs with half its content and reports no error.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            project = mock.Mock()
            project.name = "Demo"
            (root / "Demo/Content").mkdir(parents=True)
            with self.assertRaises(SystemExit) as raised:
                bundle._web_mounts(root, project, [{"path": "Demo/Content/a.json", "bytes": 1}])
        self.assertIn("Engine/ThirdParty", str(raised.exception))

    def test_manifest_names_the_descriptor_that_was_written(self):
        # The display name has no obligation to match the descriptor file name; the manifest used to guess both.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            project = mock.Mock()
            project.name = "DisplayName"
            project.source_path = root / "FancyGame.yaproject"
            relative = bundle._packaged_descriptor_relative(root, project)
        self.assertEqual(relative, "DisplayName/FancyGame.yaproject")

    def test_without_a_graph_the_allow_set_is_unknown_rather_than_empty(self):
        # A missing ya-deps binary (or a project whose graph cannot be built) must degrade to "keep everything".
        # An empty allow set would prune the package down to nothing while still reporting success.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/HelloMaterial/HelloMaterial.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths", return_value=None):
            self.assertIsNone(bundle._web_prune_allow_set(project))


class WebPackageCliTests(unittest.TestCase):
    def test_retired_trace_flags_fail_before_touching_output(self):
        project = bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject"
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            output = root / "package"
            output.mkdir()
            sentinel = output / "keep.txt"
            sentinel.write_text("keep")
            for trace_args in (["--opened-paths", str(root / "missing.txt")],
                               ["--trace"], ["--trace-frames", "1"]):
                with self.subTest(trace_args=trace_args):
                    result = subprocess.run(
                        [sys.executable, "-m", "ya_cli", "package", str(project),
                         "--platform", "web", "--output", str(output), *trace_args],
                        cwd=bundle.WORKSPACE_ROOT / "Script",
                        capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn("unrecognized arguments", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)
                    self.assertNotIn("$ xmake", result.stdout)
                    self.assertEqual(sentinel.read_text(), "keep")
                    self.assertEqual(sorted(p.name for p in output.iterdir()), ["keep.txt"])


if __name__ == "__main__":
    unittest.main()
