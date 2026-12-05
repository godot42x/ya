"""Regression checks for package-root audits and unsafe web pruning."""
import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from ya_tools.package import bundle  # noqa: E402  (after sys.path: a script, not a package)


def dependency_graph_tool():
    """The ya-asset binary this checkout has built, or None.

    Two cases below judge what pruning does WITH the engine's dependency graph. Without the
    tool the graph cannot be produced at all, and the module used to report that as two hard
    errors -- red for the wrong reason, on a checkout that simply had not built the tool.
    """
    return next((path for path in sorted(bundle.WORKSPACE_ROOT.glob("build/*/*/*/ya-asset")) if path.is_file()), None)


GRAPH_REQUIRED = "ya-asset is not built (./ya b ya-asset)"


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
        # contain a file the project really references. Camp is the current project default scene.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        self.assertIsNotNone(bundle._referenced_workspace_paths(project))
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Scenes/Camp.scene.json"}):
            allow = bundle._web_prune_allow_set(project)
        self.assertIsInstance(allow, set)
        self.assertIn("Content/Scenes/Camp.scene.json", allow)

    @unittest.skipUnless(dependency_graph_tool(), GRAPH_REQUIRED)
    def test_a_project_import_products_are_accepted_by_name(self):
        # Imported assets materialize under Derived/ and the loader opens those products. They are legitimate
        # package inputs (hashed into Assets/), while an authored document that points at Derived/ is still refused.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/HelloMaterial/HelloMaterial.yaproject")
        allow = bundle._web_prune_allow_set(project)
        self.assertIsInstance(allow, set)
        self.assertTrue(allow)

    def test_every_document_format_the_engine_reads_has_a_producer(self):
        # The packer used to keep whole directories for formats whose internal references no producer reported:
        # an OBJ naming an MTL, a prefab naming components, a tileset naming its atlas. Every one of those now has a
        # producer (scenes and prefabs through the scene document, tilesets and animation sets through reflection),
        # so the list is empty and the fallback is gone. A future format added without a producer must add a REASON
        # here rather than silently relying on a folder being copied.
        self.assertFalse(hasattr(bundle, "_UNSCANNED_COMPOSITE_SUFFIXES"))
        self.assertFalse(hasattr(bundle, "_expand_unsupported_assets"))
        self.assertFalse(hasattr(bundle, "_FALLBACK_UNREADABLE_SUFFIXES"))
        self.assertFalse(hasattr(bundle, "_FALLBACK_NEEDS_CONVERSION_SUFFIXES"))

    def test_a_source_model_in_the_closure_fails_the_package_with_its_name(self):
        # The runtime can read .obj/.fbx, but the offline graph has no model producer, so their nested
        # dependencies cannot be proven. That is NeedsProducer, not "the runtime cannot read it".
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Models/Hero.obj", "Content/Scenes/Camp.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Content/Models/Hero.obj", message)
        self.assertIn("no offline producer", message)

    def test_packing_policy_separates_unreadable_from_missing_producer(self):
        unreadable, _conversion, producer = bundle._packing_policy()
        self.assertNotIn(".glb", unreadable)
        self.assertIn(".glb", producer)

    def test_asset_type_schema_is_strict(self):
        with self.assertRaises(ValueError):
            bundle._asset_type_policy_document({"schema": 1, "types": []})
        with self.assertRaises(ValueError):
            bundle._asset_type_policy_document({"schema": 2, "types": []})

    def test_a_glb_is_not_assumed_to_be_a_leaf(self):
        # A GLB can name external images; without a model producer the graph cannot prove the closure, so the
        # packer refuses it by name instead of treating a readable suffix as a complete asset.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Models/Hero.glb", "Content/Scenes/Camp.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Content/Models/Hero.glb", message)
        self.assertIn("no offline producer", message)

    def test_a_gltf_without_producer_is_refused_as_unclosed_not_unreadable(self):
        # .gltf is readable by the runtime. The missing fact is the offline producer for its URI edges.
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "_dependency_closure_paths",
                               return_value={"Content/Models/Hero.gltf", "Content/Scenes/Camp.scene.json"}):
            with self.assertRaises(SystemExit) as raised:
                bundle._web_prune_allow_set(project)
        message = str(raised.exception)
        self.assertIn("Content/Models/Hero.gltf", message)
        self.assertIn("no offline producer", message)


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

    def test_a_missing_graph_tool_is_a_hard_failure_not_a_tree_fallback(self):
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with mock.patch.object(bundle, "dependency_graph_tool", return_value=None):
            with self.assertRaises(SystemExit) as raised:
                bundle._dependency_closure_paths(project)
        self.assertIn("ya-asset is not built", str(raised.exception))
        with mock.patch.object(bundle, "dependency_graph_tool", return_value=None):
            with self.assertRaises(SystemExit) as raised:
                bundle._packing_policy()
        self.assertIn("ya-asset is not built", str(raised.exception))


class DependencyGraphPreflightTests(unittest.TestCase):
    project = bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject"

    def _project(self):
        return bundle.load_project_descriptor(self.project)

    @staticmethod
    def _payload(**overrides):
        payload = {
            "schema": 1,
            "assets": [{"path": "Content/Scenes/Camp.scene.json", "dependencies": []}],
            "roots": ["Content/Scenes/Camp.scene.json"],
            "closure": ["Content/Scenes/Camp.scene.json"],
            "missing": [],
            "diagnostics": [],
        }
        payload.update(overrides)
        return payload

    @staticmethod
    def _probe(payload, returncode=0, stderr=""):
        def run(command, **kwargs):
            target = Path(command[command.index("--json") + 1])
            if payload is not None:
                target.write_text(json.dumps(payload), encoding="utf-8")
            return subprocess.CompletedProcess(command, returncode, "", stderr)
        return run

    def _closure(self, payload, returncode=0, stderr=""):
        with mock.patch.object(bundle, "dependency_graph_tool", return_value=Path("/tmp/ya-asset-test")):
            with mock.patch.object(bundle, "_engine_tool_environment", return_value={}):
                with mock.patch.object(bundle.launch, "probe", side_effect=self._probe(payload, returncode, stderr)):
                    return bundle._dependency_closure_paths(self._project())

    def test_good_graph_is_the_only_success(self):
        closure = self._closure(self._payload())
        self.assertIn("Example/2DRpgPrototype/Content/Scenes/Camp.scene.json", closure)

    def test_crashing_graph_tool_fails(self):
        with self.assertRaises(SystemExit) as raised:
            self._closure(None, returncode=1, stderr="dyld: library not loaded")
        self.assertIn("failed with exit 1", str(raised.exception))

    def test_invalid_graph_schema_fails(self):
        with self.assertRaises(SystemExit) as raised:
            self._closure({"schema": 2})
        self.assertIn("schema error", str(raised.exception))

    def test_empty_closure_is_not_success(self):
        with self.assertRaises(SystemExit) as raised:
            self._closure(self._payload(closure=[]))
        self.assertIn("empty closure", str(raised.exception))

    def test_diagnostic_only_graph_fails(self):
        with self.assertRaises(SystemExit) as raised:
            self._closure(self._payload(diagnostics=["Content/Scenes/Camp.scene.json: component not registered"]))
        self.assertIn("diagnostics", str(raised.exception))
        self.assertIn("component not registered", str(raised.exception))

    def test_missing_entry_fails_even_for_a_declared_runtime_write(self):
        project = self._project()
        project.runtime_writes = ("Content/Textures/digits.png",)
        with mock.patch.object(bundle, "dependency_graph_tool", return_value=Path("/tmp/ya-asset-test")):
            with mock.patch.object(bundle, "_engine_tool_environment", return_value={}):
                with mock.patch.object(bundle.launch, "probe", side_effect=self._probe(
                        self._payload(missing=["Content/Scenes/Camp.scene.json -> Content/Textures/digits.png"]))):
                    with self.assertRaises(SystemExit) as raised:
                        bundle._dependency_closure_paths(project)
        self.assertIn("missing files", str(raised.exception))
        self.assertIn("digits.png", str(raised.exception))


class PackagePreflightOrderTests(unittest.TestCase):
    def test_graph_failure_happens_before_the_output_tree_is_touched(self):
        project = bundle.load_project_descriptor(bundle.WORKSPACE_ROOT / "Example/2DRpgPrototype/2DRpgPrototype.yaproject")
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp) / "package"
            output.mkdir()
            sentinel = output / "keep.txt"
            sentinel.write_text("keep")
            with mock.patch.object(bundle, "_dependency_closure_paths",
                                   side_effect=SystemExit("no graph")):
                with self.assertRaises(SystemExit):
                    bundle.create_package(project, False, output, platform="native")
            self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")


class DerivedPackageTests(unittest.TestCase):
    def test_ensure_derived_validates_post_import_product_paths(self):
        with tempfile.TemporaryDirectory() as temp:
            product = Path(temp) / "model.glb"
            product.write_bytes(b"glb")
            graph = {"assets": [{
                "uuid": "asset-uuid",
                "format": "glb-v1",
                "canonicalSpelling": "Content/Model.gltf#Mesh",
                "productPath": str(product),
            }]}
            project = mock.Mock(source_path=Path(temp) / "Example.yaproject")
            probe = mock.Mock(returncode=0, stdout="", stderr="")
            with mock.patch.object(bundle, "asset_tool", return_value=Path("/bin/true")), \
                 mock.patch.object(bundle.launch, "probe", return_value=probe), \
                 mock.patch.object(bundle, "_dependency_graph", return_value=graph):
                bundle._ensure_derived_for_package(project, graph)

            graph["assets"][0]["productPath"] = str(Path(temp) / "missing.glb")
            with mock.patch.object(bundle, "asset_tool", return_value=Path("/bin/true")), \
                 mock.patch.object(bundle.launch, "probe", return_value=probe), \
                 mock.patch.object(bundle, "_dependency_graph", return_value=graph):
                with self.assertRaisesRegex(SystemExit, "no current Derived product"):
                    bundle._ensure_derived_for_package(project, graph)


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
                    self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")
                    self.assertEqual(sorted(p.name for p in output.iterdir()), ["keep.txt"])


if __name__ == "__main__":
    unittest.main()
