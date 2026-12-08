#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import stat
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path


# The build package answers "where is the artifact of this configuration" and "which Vulkan SDK
# does it link". This tool packages what the build produced; it must not answer either question
# with its own scan.
if str(Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from ya_tools.build import targets, vulkan_sdk, workspace  # noqa: E402  (after sys.path: a script, not a package)
from ya_tools.paths import REPO_ROOT  # noqa: E402
from ya_tools import launch  # the one place this tooling records a child process

# The checkout root is the shared authority, not a count of parent directories.
WORKSPACE_ROOT = REPO_ROOT

DEFAULT_EDITOR_PLUGIN = WORKSPACE_ROOT / "Engine/Plugins/ya-game-editor/ya-game-editor.yaplugin"
ENGINE_CONTENT_DIR = WORKSPACE_ROOT / "Engine/Content"
ENGINE_CONFIG_DIR = WORKSPACE_ROOT / "Engine/Config"
ENGINE_SHADER_SLANG_DIR = WORKSPACE_ROOT / "Engine/Shader" / "Slang"
RUNTIME_SHADER_SOURCE_DIRS = [
    WORKSPACE_ROOT / "Engine" / "Source" / "Framework" / "Render",
    WORKSPACE_ROOT / "Engine" / "Source" / "Framework" / "GUI",
    WORKSPACE_ROOT / "Engine" / "Source" / "Applications",
]
ENGINE_THIRDPARTY_RESOURCE_DIRS = [
    WORKSPACE_ROOT / "Engine/ThirdParty" / "LearnOpenGL" / "resources",
    WORKSPACE_ROOT / "Engine/ThirdParty" / "Vulkan-Samples-Assets",
]
SHADER_LITERAL_RE = re.compile(r'"([^"\n]+\.slang)"')
SHADER_INCLUDE_RE = re.compile(r'^\s*#include\s*[<"]([^">]+)[">]')
SLANG_IMPORT_RE = re.compile(r'^\s*import\s+([A-Za-z0-9_.]+)\s*;')


def _read_json(path: Path) -> dict:
    with path.open("r", encoding="utf-8") as stream:
        return json.load(stream)


def _write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8") as stream:
        json.dump(data, stream, indent=2, ensure_ascii=False)
        stream.write("\n")


def _force_remove_readonly(func, path, exc_info) -> None:
    del exc_info
    os.chmod(path, stat.S_IWRITE | stat.S_IREAD | stat.S_IEXEC)
    func(path)


def _prepare_tree_for_removal(path: Path) -> None:
    if not path.exists():
        return
    for root, dirs, files in os.walk(path):
        for entry in dirs:
            candidate = Path(root) / entry
            try:
                os.chmod(candidate, stat.S_IRWXU)
            except OSError:
                pass
        for entry in files:
            candidate = Path(root) / entry
            try:
                os.chmod(candidate, stat.S_IRUSR | stat.S_IWUSR)
            except OSError:
                pass


@dataclass
class ModuleManifest:
    source_path: Path
    name: str
    kind: str
    binary: str


@dataclass
class PluginDescriptor:
    source_path: Path
    name: str
    modules: list[Path] = field(default_factory=list)
    content_dirs: list[Path] = field(default_factory=list)
    config_files: list[Path] = field(default_factory=list)


@dataclass
class ProjectDescriptor:
    source_path: Path
    name: str
    main_module: str
    modules: list[Path]
    plugins: list[Path]
    content_dir: Path
    icon: Path | None = None
    # Paths the product WRITES at runtime (saves, caches, settings). A mounted string in a script does not say
    # whether it is read or written, and the scanner cannot know either -- so the project declares them. Without
    # this the fail-closed graph reports every save file as a missing dependency, and a packer that trusts it
    # either fails a healthy project or learns to ignore the missing list, which is worse.
    runtime_writes: list[str] = field(default_factory=list)
    # Scenes the product can start from. Defaults to every scene in the content tree, which is the safe answer;
    # naming them narrows a package deliberately.
    packaged_scenes: list[str] = field(default_factory=list)

    def resolve_path(self, value: Path) -> Path:
        if value.is_absolute():
            return value.resolve()
        if value.exists():
            return value.resolve()
        # Current descriptors are authored from the workspace root (for
        # example "Example/HelloMaterial/Content/..."), while older ones are
        # relative to the .yaproject. Accept both without changing the
        # spelling written into a package.
        if (self.source_path.parent / value).exists():
            return (self.source_path.parent / value).resolve()
        if (WORKSPACE_ROOT / value).exists():
            return (WORKSPACE_ROOT / value).resolve()
        return (self.source_path.parent / value).resolve()


def load_module_manifest(path: Path) -> ModuleManifest:
    data = _read_json(path)
    return ModuleManifest(
        source_path=path.resolve(),
        name=data["name"],
        kind=data["kind"],
        binary=data["binary"],
    )


def load_plugin_descriptor(path: Path) -> PluginDescriptor:
    data = _read_json(path)
    root = path.resolve().parent
    return PluginDescriptor(
        source_path=path.resolve(),
        name=data["name"],
        modules=[(root / entry).resolve() for entry in data.get("modules", [])],
        content_dirs=[(root / entry).resolve() for entry in data.get("contentDirs", [])],
        config_files=[(root / entry).resolve() for entry in data.get("configFiles", [])],
    )


def load_project_descriptor(path: Path) -> ProjectDescriptor:
    data = _read_json(path)
    root = path.resolve().parent
    descriptor = ProjectDescriptor(
        source_path=path.resolve(),
        name=data["name"],
        main_module=data["mainModule"],
        modules=[(root / entry).resolve() for entry in data.get("modules", [])],
        plugins=[(root / entry).resolve() for entry in data.get("plugins", [])],
        content_dir=(root / data.get("contentDir", "Content")).resolve(),
        runtime_writes=[entry for entry in data.get("runtimeWrites", []) if isinstance(entry, str)],
        packaged_scenes=[entry for entry in data.get("packagedScenes", []) if isinstance(entry, str)],
    )
    if not descriptor.modules:
        raise RuntimeError(f"Project descriptor requires at least one module manifest: {descriptor.source_path}")
    for module_path in descriptor.modules:
        if not module_path.is_file():
            raise RuntimeError(f"Project module manifest not found: {module_path}")
    for plugin_path in descriptor.plugins:
        if not plugin_path.is_file():
            raise RuntimeError(f"Project plugin descriptor not found: {plugin_path}")
    if not descriptor.content_dir.exists():
        raise RuntimeError(f"Project content dir not found: {descriptor.content_dir}")
    default_scene = data.get("defaultScene")
    if default_scene:
        resolved_default_scene = descriptor.resolve_path(Path(default_scene))
        if not resolved_default_scene.is_file():
            raise RuntimeError(f"Project defaultScene not found: {resolved_default_scene}")
    icon = data.get("icon")
    if icon:
        resolved_icon = descriptor.resolve_path(Path(icon))
        if not resolved_icon.is_file():
            raise RuntimeError(f"Project icon not found: {resolved_icon}")
        descriptor.icon = resolved_icon
    return descriptor


def _iter_enabled_plugin_descriptors(project: ProjectDescriptor, include_editor: bool) -> list[PluginDescriptor]:
    plugins = [load_plugin_descriptor(path) for path in project.plugins]
    if include_editor:
        plugins.append(load_plugin_descriptor(DEFAULT_EDITOR_PLUGIN))
    return plugins


def collect_enabled_module_manifests(project: ProjectDescriptor, include_editor: bool) -> list[ModuleManifest]:
    manifests: list[ModuleManifest] = []
    seen_names: set[str] = set()

    def add_manifest(path: Path) -> None:
        manifest = load_module_manifest(path)
        if manifest.kind == "editor" and not include_editor:
            return
        if manifest.name in seen_names:
            return
        seen_names.add(manifest.name)
        manifests.append(manifest)

    for path in project.modules:
        add_manifest(path)
    for plugin in _iter_enabled_plugin_descriptors(project, include_editor):
        for path in plugin.modules:
            add_manifest(path)
    if project.main_module not in {manifest.name for manifest in manifests}:
        raise RuntimeError(
            f"Project main module is not provided by project modules/plugins: {project.main_module}"
        )
    return manifests


def resolve_build_targets(project: ProjectDescriptor, include_editor: bool) -> list[str]:
    targets = ["ya-runtime"]
    if include_editor:
        targets.append("ya-game-editor")
    for manifest in collect_enabled_module_manifests(project, include_editor):
        if manifest.binary not in targets:
            targets.append(manifest.binary)
    return targets


def _targetfile_for(target: str) -> Path:
    """The artifact of the target in the ACTIVE configuration (structured query, not text parsing)."""
    return targets.artifact(target)


def _target_info(target: str) -> tuple[str, Path | None, list[str], list[Path]]:
    """(kind, targetfile, deps, linkdirs) as the build system describes them.

    The text form of the same command was parsed here for years; the JSON form is the same answer
    without a regex per field, and it is what every other consumer reads.
    """
    info = targets.query(target)
    return info.kind, info.targetfile, list(info.deps), list(info.linkdirs)


def _collect_target_closure(initial_targets: list[str]) -> list[str]:
    ordered: list[str] = []
    seen: set[str] = set()
    queue = list(initial_targets)
    while queue:
        target = queue.pop(0)
        if target in seen:
            continue
        seen.add(target)
        ordered.append(target)
        _, _, deps, _ = _target_info(target)
        for dep in deps:
            if dep not in seen and dep not in queue:
                queue.append(dep)
    return ordered


def _resolve_rpath_dependencies(targetfile: Path, linkdirs: list[Path], destination_dir: Path) -> None:
    result = launch.probe(
        ["otool", "-L", str(targetfile)],
        cwd=WORKSPACE_ROOT,
        check=True,
        text=True,
        capture_output=True,
    )
    seen: set[str] = set()
    search_dirs = [targetfile.parent, *linkdirs]
    for line in result.stdout.splitlines()[1:]:
        stripped = line.strip()
        if not stripped.startswith("@rpath/"):
            continue
        basename = Path(stripped.split(" ", 1)[0]).name
        if basename == targetfile.name:
            continue
        if basename in seen:
            continue
        seen.add(basename)
        destination = destination_dir / basename
        if destination.exists():
            continue
        for directory in search_dirs:
            candidate = directory / basename
            if candidate.exists():
                _copy_file(candidate, WORKSPACE_ROOT, destination)
                break


def _copy_file(source: Path, package_root: Path, destination: Path | None = None) -> None:
    destination_path = destination if destination is not None else package_root / source.relative_to(WORKSPACE_ROOT)
    destination_path.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination_path)


def _copy_tree_to(source: Path, destination: Path) -> None:
    if destination.exists():
        shutil.rmtree(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(source, destination)


def _copy_tree(source: Path, package_root: Path) -> None:
    destination = package_root / source.relative_to(WORKSPACE_ROOT)
    _copy_tree_to(source, destination)


def _copy_filtered_tree(source: Path, destination: Path, *, skip_dir_names: set[str], allow_file) -> None:
    if destination.exists():
        shutil.rmtree(destination)

    copied_any = False
    for root, dirs, files in os.walk(source):
        dirs[:] = [entry for entry in dirs if entry not in skip_dir_names]
        root_path = Path(root)
        relative_root = root_path.relative_to(source)
        for filename in files:
            source_file = root_path / filename
            if not allow_file(source_file):
                continue
            destination_file = destination / relative_root / filename
            destination_file.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source_file, destination_file)
            copied_any = True

    if not copied_any:
        destination.mkdir(parents=True, exist_ok=True)


def _iter_shader_scan_roots(project: ProjectDescriptor, include_editor: bool) -> list[Path]:
    roots = list(RUNTIME_SHADER_SOURCE_DIRS)
    if include_editor:
        roots.append(WORKSPACE_ROOT / "Engine" / "Source" / "Editor")

    project_source_dir = project.source_path.parent / "Source"
    if project_source_dir.is_dir():
        roots.append(project_source_dir)

    return [root for root in roots if root.is_dir()]


def _resolve_engine_shader_path(shader_name: str) -> Path | None:
    if not shader_name.endswith(".slang"):
        return None
    candidate = (ENGINE_SHADER_SLANG_DIR / Path(shader_name)).resolve()
    return candidate if candidate.is_file() else None


def _collect_runtime_shader_roots(project: ProjectDescriptor, include_editor: bool) -> list[Path]:
    roots: set[Path] = set()
    for source_root in _iter_shader_scan_roots(project, include_editor):
        for path in source_root.rglob("*"):
            if not path.is_file() or path.suffix.lower() not in {".cpp", ".cc", ".cxx", ".h", ".hpp", ".inl"}:
                continue
            try:
                content = path.read_text(encoding="utf-8")
            except UnicodeDecodeError:
                continue
            for match in SHADER_LITERAL_RE.finditer(content):
                shader_path = _resolve_engine_shader_path(match.group(1))
                if shader_path is not None:
                    roots.add(shader_path)
    return sorted(roots)


def _resolve_shader_dependency_path(dependency: str, owner: Path) -> Path | None:
    normalized_dependency = Path(dependency)
    candidates = [
        (owner.parent / normalized_dependency).resolve(),
        (ENGINE_SHADER_SLANG_DIR / normalized_dependency).resolve(),
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def _thirdparty_named_by_content(project: "ProjectDescriptor") -> set[str]:
    """Third-party files the project's JSON names by Engine:// spelling.

    The traced run records what it opened in one boot; a skybox or an HDRI is
    named by a scene and read later, so the trace can miss it. A name written
    in an authored document is still a promise the package has to keep, and
    copying it is what lets the reference audit pass for the right reason
    instead of being switched off.
    """
    content_dir = project.content_dir
    if not content_dir.is_dir():
        return set()
    named: set[str] = set()
    for json_path in sorted(content_dir.rglob("*.json")):
        try:
            data = json.loads(json_path.read_text(encoding="utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError, OSError):
            continue
        for value in _iter_reference_strings(data):
            if not value.startswith("Engine://"):
                continue
            candidate = (WORKSPACE_ROOT / "Engine" / value[len("Engine://"):]).resolve()
            if not any(candidate.is_relative_to(root.resolve()) for root in ENGINE_THIRDPARTY_RESOURCE_DIRS):
                continue
            if candidate.is_file():
                named.add(candidate.relative_to(WORKSPACE_ROOT).as_posix())
    return named


def _collect_shader_dependency_closure(roots: list[Path]) -> set[Path]:
    closure: set[Path] = set()
    stack = list(roots)

    while stack:
        current = stack.pop()
        if current in closure or not current.is_file():
            continue
        closure.add(current)

        try:
            content = current.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue

        for line in content.splitlines():
            include_match = SHADER_INCLUDE_RE.match(line)
            if include_match:
                dependency = _resolve_shader_dependency_path(include_match.group(1), current)
                if dependency is not None and dependency not in closure:
                    stack.append(dependency)
                continue

            import_match = SLANG_IMPORT_RE.match(line)
            if import_match:
                dependency_name = import_match.group(1).replace(".", "/") + ".slang"
                dependency = _resolve_shader_dependency_path(dependency_name, current)
                if dependency is not None and dependency not in closure:
                    stack.append(dependency)

    return closure


def _prune_unreferenced(package_root: Path, destination_root: Path, allow: set[str]) -> int:
    """Drop files under an already-copied tree that nothing asks for. Returns how many were removed."""
    removed = 0
    for path in sorted(destination_root.rglob("*")):
        if not path.is_file():
            continue
        if path.relative_to(package_root).as_posix() in allow:
            continue
        path.unlink()
        removed += 1
    return removed


# The packing policy is the ENGINE's answer, not this file's: ya-asset types --json writes it from the same
# registry that drives loading. There is deliberately no built-in copy: a missing tool or malformed table is a hard
# package failure, not permission to ship a second opinion about suffixes.

# The import cache. A scene must never name it: identity is the SOURCE in Content/, and the loader maps source to
# derived payload at load time (the layer Godot's ResourceLoader owns too). Without this rule the same extension
# means two things and every suffix-based check gets one of them wrong.
_DERIVED_DIRECTORY = "Derived"


def _document_path(asset_path: str) -> str:
    """Physical identity of a graph path: the opaque subasset key is provider data."""
    return asset_path.split("#", 1)[0]

def dependency_graph_tool() -> Path | None:
    """The ya-asset binary this checkout has built, or None. None is a hard packaging error."""
    return asset_tool()


def asset_tool() -> Path | None:
    """The ya-asset binary this checkout has built, or None."""
    # Both spellings: the host decides whether a built tool gets the extension, and a glob that
    # only names the POSIX one reports "not built" on a checkout that just built it.
    built = [path for pattern in ("ya-asset", "ya-asset.exe")
             for path in WORKSPACE_ROOT.glob(f"build/*/*/*/{pattern}") if path.is_file()]
    return max(built, key=lambda path: path.stat().st_mtime) if built else None


def _derived_product(uuid: str, source_path: str | None = None) -> tuple[str, Path] | None:
    """Return (format, source file) for an asset with a valid Derived generation."""
    import hashlib

    root = WORKSPACE_ROOT / _DERIVED_DIRECTORY / str(uuid)
    try:
        current = _read_json(root / "current.json")
        build_key = current["buildKey"]
        generation = current["generation"]
        if not isinstance(build_key, str) or not isinstance(generation, str):
            return None
        manifest = _read_json(root / generation / "manifest.json")
    except (OSError, KeyError, ValueError, json.JSONDecodeError):
        return None
    if manifest.get("asset") != str(uuid) or manifest.get("buildKey") != build_key:
        return None
    product = manifest.get("products", {}).get(str(uuid))
    if not isinstance(product, dict) or product.get("format") != "image-v1":
        return None
    product_file = product.get("file")
    if product_file == "@source" and source_path:
        try:
            actual = "sha256:" + hashlib.sha256(Path(source_path).read_bytes()).hexdigest()
        except OSError:
            return None
        inputs = manifest.get("inputs")
        if not isinstance(inputs, list) or not any(
                isinstance(item, dict) and item.get("sha256") == actual for item in inputs):
            return None
    if product_file == "@source":
        inputs = manifest.get("inputs")
        if not isinstance(inputs, list) or not inputs or not isinstance(inputs[0], dict):
            return None
        spelling = inputs[0].get("path")
        if not isinstance(spelling, str):
            return None
        # The graph entry carries the authoritative source path; this is only
        # used to reject a cache that belongs to a different asset.
        return "image-v1", Path(spelling)
    if not isinstance(product_file, str) or Path(product_file).is_absolute() or ".." in Path(product_file).parts:
        return None
    path = root / generation / product_file
    return ("image-v1", path) if path.is_file() else None


def _ensure_derived_for_package(project: ProjectDescriptor, graph: dict) -> None:
    """Make sure every texture the graph ships has a current Derived generation."""
    derived_formats = {"image-v1", "glb-v1", "material-v1", "prefab-v1"}
    needs_derived = [entry for entry in graph["assets"]
                     if entry.get("format") in derived_formats
                     or "#" in str(entry.get("canonicalSpelling", ""))]
    if not needs_derived:
        return
    tool = asset_tool()
    if tool is None:
        raise SystemExit("[package] ya-asset is not built; cannot materialize texture Derived products\n"
                         "[package]   build it with: ./ya b ya-asset")
    result = launch.probe([str(tool), "import", "--all", "--project", str(project.source_path),
                           "--engine-root", str(WORKSPACE_ROOT / "Engine"),
                           "--derived-root", str(WORKSPACE_ROOT / _DERIVED_DIRECTORY)],
                          cwd=str(WORKSPACE_ROOT), text=True, capture_output=True,
                          env=_engine_tool_environment())
    if result.returncode != 0:
        detail = (result.stderr or result.stdout or "").strip()[:800]
        raise SystemExit(f"[package] texture import failed with exit {result.returncode}: {detail}")
    # The import may publish a new generation, so the pre-import graph can name
    # a stale product path. Re-read the graph once before checking disk.
    graph = _dependency_graph(project)
    needs_derived = [entry for entry in graph["assets"]
                     if entry.get("format") in derived_formats
                     or "#" in str(entry.get("canonicalSpelling", ""))]
    still_missing = []
    for entry in needs_derived:
        product_path = entry.get("productPath")
        if not isinstance(product_path, str) or not product_path or not Path(product_path).is_file():
            still_missing.append(entry["uuid"])
    if still_missing:
        raise SystemExit("[package] these assets still have no current Derived product:\n  " +
                         "\n  ".join(still_missing[:20]))


def _engine_tool_environment() -> dict[str, str]:
    """Environment for engine tools that link the Vulkan loader."""
    environment = dict(os.environ)
    sdk = vulkan_sdk.selected()
    if sdk is not None and sdk.lib.is_dir():
        existing = environment.get("DYLD_LIBRARY_PATH", "")
        environment["DYLD_LIBRARY_PATH"] = str(sdk.lib) + (os.pathsep + existing if existing else "")
    return environment


def _asset_type_policy_document(document: object) -> tuple[tuple[str, ...], tuple[str, ...], tuple[str, ...]]:
    """Strictly read the --asset-types schema and return (unreadable, conversion, producer)."""
    if not isinstance(document, dict) or document.get("schema") != 1:
        raise ValueError("asset type document has no schema 1")
    types = document.get("types")
    if not isinstance(types, list) or not types:
        raise ValueError("asset type document has no types")
    unreadable: list[str] = []
    needs_conversion: list[str] = []
    needs_producer: list[str] = []
    for asset_type in types:
        if not isinstance(asset_type, dict) or not isinstance(asset_type.get("name"), str) or not asset_type["name"]:
            raise ValueError("asset type entry has no name")
        suffixes = asset_type.get("suffixes")
        if not isinstance(suffixes, list) or not suffixes:
            raise ValueError(f"asset type '{asset_type['name']}' has no suffixes")
        for rule in suffixes:
            if not isinstance(rule, dict) or not isinstance(rule.get("suffix"), str) or not rule["suffix"].startswith("."):
                raise ValueError(f"asset type '{asset_type['name']}' has an invalid suffix")
            packing = rule.get("packing")
            if packing == "unreadable":
                unreadable.append(rule["suffix"])
            elif packing == "needs_conversion":
                needs_conversion.append(rule["suffix"])
            elif packing == "needs_producer":
                needs_producer.append(rule["suffix"])
            elif packing != "shippable":
                raise ValueError(f"asset type '{asset_type['name']}' has unknown packing '{packing}'")
    return tuple(sorted(set(unreadable))), tuple(sorted(set(needs_conversion))), tuple(sorted(set(needs_producer)))


def _packing_policy() -> tuple[tuple[str, ...], tuple[str, ...], tuple[str, ...]]:
    """(unreadable, needs_conversion, needs_producer), from the engine's registry.

    The tool is mandatory. Its JSON goes to a file, so startup profiler lines on stdout cannot be mistaken for
    machine data and no prefix stripping is needed.
    """
    import tempfile

    tool = dependency_graph_tool()
    if tool is None:
        raise SystemExit("[package] ya-asset is not built; cannot obtain the engine packing policy\n"
                         "[package]   build it with: ./ya b ya-asset")
    with tempfile.NamedTemporaryFile("r", suffix=".json", delete=False) as handle:
        json_path = Path(handle.name)
    try:
        result = launch.probe([str(tool), "types", "--json", str(json_path)],
                              text=True, capture_output=True, env=_engine_tool_environment())
        if result.returncode != 0:
            raise SystemExit(f"[package] ya-asset types failed with exit {result.returncode}: "
                             f"{(result.stderr or '').strip()[:400]}")
        try:
            document = json.loads(json_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise SystemExit(f"[package] ya-asset types wrote an invalid table: {error}") from error
        try:
            return _asset_type_policy_document(document)
        except ValueError as error:
            raise SystemExit(f"[package] ya-asset types schema error: {error}") from error
    finally:
        json_path.unlink(missing_ok=True)


def _unreadable_model_references(paths: set[str], suffixes: tuple[str, ...] | None = None) -> list[str]:
    """Declared references this build cannot read at all, in a stable order.

    Called on the CLOSURE (what the content says it references), not on the file tree: a source model sitting in a
    folder nobody references is not a packaging problem, while one the content names is a project that has not been
    converted yet -- and shipping it silently is what makes "the model is missing" surface at runtime instead.
    """
    unreadable, _, _ = _packing_policy() if suffixes is None else (suffixes, (), ())
    return sorted(path for path in paths if _document_path(path).endswith(unreadable))


def _gltf_needing_conversion(paths: set[str], suffixes: tuple[str, ...] | None = None) -> list[str]:
    """References that are readable in principle but whose internal edges the graph cannot see yet."""
    _, needs_conversion, _ = _packing_policy() if suffixes is None else ((), suffixes, ())
    return sorted(path for path in paths if _document_path(path).endswith(needs_conversion))


def _needs_producer_references(paths: set[str], suffixes: tuple[str, ...] | None = None) -> list[str]:
    """Readable provider formats whose internal dependency closure the graph cannot yet produce."""
    _, _, needs_producer = _packing_policy() if suffixes is None else ((), (), suffixes)
    return sorted(path for path in paths if _document_path(path).endswith(needs_producer))


def _derived_references(paths: set[str]) -> list[str]:
    """References that point into the import cache instead of the source it came from."""
    prefix = _DERIVED_DIRECTORY + "/"
    return sorted(path for path in paths if _document_path(path).startswith(prefix))


def _validate_graph_document(document: object) -> dict:
    """Strictly read the ya-asset deps schema 2 closure document before trusting a path."""
    if not isinstance(document, dict) or document.get("schema") not in (1, 2):
        raise ValueError("missing schema 1/2")
    if document.get("schema") == 1:
        for key in ("assets", "roots", "closure", "missing", "diagnostics"):
            if not isinstance(document.get(key), list):
                raise ValueError(f"'{key}' is not a list")
        if not document["roots"]:
            raise ValueError("empty root set")
        if not document["closure"]:
            raise ValueError("empty closure")
        if not all(isinstance(entry, str) and entry for entry in
                   document["roots"] + document["closure"] + document["missing"] + document["diagnostics"]):
            raise ValueError("graph contains a non-string or empty entry")
        for asset in document["assets"]:
            if not isinstance(asset, dict) or not isinstance(asset.get("path"), str) or not asset["path"]:
                raise ValueError("asset entry has no path")
            dependencies = asset.get("dependencies")
            if not isinstance(dependencies, list) or not all(isinstance(dep, str) and dep for dep in dependencies):
                raise ValueError(f"asset '{asset['path']}' has invalid dependencies")
        return document
    for key in ("roots", "assets", "files", "missing", "diagnostics"):
        if not isinstance(document.get(key), list):
            raise ValueError(f"'{key}' is not a list")
    if not document["roots"]:
        raise ValueError("empty root set")
    if not document["assets"] and not document["files"]:
        raise ValueError("empty closure")
    for asset in document["assets"]:
        if not isinstance(asset, dict):
            raise ValueError("asset entry is not an object")
        for field_name in ("uuid", "kind", "format", "sourcePath", "canonicalSpelling"):
            if not isinstance(asset.get(field_name), str) or not asset[field_name]:
                raise ValueError(f"asset entry has no {field_name}")
        if asset["format"] not in {"source-v1", "native-v1", "image-v1", "glb-v1",
                                    "material-v1", "prefab-v1", "builtin"}:
            raise ValueError(f"asset '{asset['uuid']}' has unknown format '{asset['format']}'")
    for file_entry in document["files"]:
        if not isinstance(file_entry, dict) or not isinstance(file_entry.get("path"), str) or not file_entry["path"]:
            raise ValueError("file entry has no path")
        if not isinstance(file_entry.get("sourcePath"), str):
            raise ValueError(f"file '{file_entry['path']}' has no sourcePath")
    for root in document["roots"]:
        if not isinstance(root, dict) or not isinstance(root.get("sourcePath"), str):
            raise ValueError("root entry has no sourcePath")
    for diagnostic in document["diagnostics"]:
        if not isinstance(diagnostic, dict) or diagnostic.get("severity") not in {"error", "warning"}:
            raise ValueError("diagnostic entry has no severity")
    return document


_LAST_DEPENDENCY_GRAPH: dict | None = None


def _dependency_graph(project: ProjectDescriptor) -> dict:
    """Run the engine's ya-asset deps closure for this project. No tree fallback exists."""
    global _LAST_DEPENDENCY_GRAPH
    import tempfile

    tool = dependency_graph_tool()
    if tool is None:
        raise SystemExit("[package] ya-asset is not built; refusing to copy a package without a dependency graph\n"
                         "[package]   build it with: ./ya b ya-asset")

    with tempfile.NamedTemporaryFile("r", suffix=".json", delete=False) as handle:
        json_path = Path(handle.name)
    try:
        command = [str(tool), "deps", "--project", str(project.source_path),
                   "--engine-root", str(WORKSPACE_ROOT / "Engine"),
                   "--workspace-root", str(WORKSPACE_ROOT),
                   "--json", str(json_path)]
        for scene in project.packaged_scenes:
            command.extend(["--root", scene])
        result = launch.probe(command, capture_output=True, text=True, cwd=WORKSPACE_ROOT,
                              env=_engine_tool_environment())
        try:
            graph = json.loads(json_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            detail = (result.stderr or "").strip()[:400]
            if result.returncode != 0:
                raise SystemExit(f"[package] ya-asset deps failed with exit {result.returncode}: {detail}") from error
            raise SystemExit(f"[package] ya-asset deps wrote no valid dependency graph: {error}") from error
        try:
            graph = _validate_graph_document(graph)
        except ValueError as error:
            raise SystemExit(f"[package] ya-asset deps graph schema error: {error}") from error
        if graph.get("schema") == 1:
            if graph["diagnostics"]:
                listed = "\n  ".join(graph["diagnostics"][:20])
                raise SystemExit(f"[package] dependency graph has diagnostics:\n  {listed}")
            if graph["missing"]:
                listed = "\n  ".join(graph["missing"][:20])
                raise SystemExit(f"[package] dependency graph has missing files:\n  {listed}")
            if result.returncode != 0:
                detail = (result.stderr or "").strip()[:400]
                raise SystemExit(f"[package] ya-asset deps failed with exit {result.returncode}: {detail}")
            graph["_project"] = project
            _LAST_DEPENDENCY_GRAPH = graph
            print(f"[package] dependency graph: {len(graph['closure'])} asset(s) in the closure")
            return graph
        errors = [entry for entry in graph["diagnostics"] if entry.get("severity") == "error"]
        if errors:
            listed = "\n  ".join(
                f"{entry.get('owner', '?')}: {entry.get('message', '')}" for entry in errors[:20])
            raise SystemExit(f"[package] dependency graph has error diagnostics:\n  {listed}")
        if graph["missing"]:
            listed = "\n  ".join(graph["missing"][:20])
            raise SystemExit(f"[package] dependency graph has missing files:\n  {listed}")
        if result.returncode != 0:
            detail = (result.stderr or "").strip()[:400]
            raise SystemExit(f"[package] ya-asset deps failed with exit {result.returncode}: {detail}")
        warnings = [entry for entry in graph["diagnostics"] if entry.get("severity") == "warning"]
        if warnings:
            print(f"[package] dependency graph: {len(warnings)} warning diagnostic(s)")
        print(f"[package] dependency graph: {len(graph['assets'])} asset(s), {len(graph['files'])} file(s) in the closure")
        _LAST_DEPENDENCY_GRAPH = graph
        return graph
    finally:
        json_path.unlink(missing_ok=True)


def _closure_workspace_paths(graph: dict) -> set[str]:
    """Workspace-relative files the graph says are reachable, assets and non-assets alike."""
    if graph.get("schema") == 1:
        project = graph.get("_project")
        if project is None:
            return set()
        project_prefix = project.source_path.parent.resolve().relative_to(WORKSPACE_ROOT.resolve()).as_posix()
        wanted: set[str] = set()
        for entry in graph["closure"]:
            document = _document_path(entry)
            if document.startswith("Engine:"):
                wanted.add("Engine/" + document[len("Engine:"):])
            elif document.startswith("Engine/"):
                wanted.add(document)
            else:
                wanted.add(f"{project_prefix}/{document}")
        return wanted
    wanted = set()
    for entry in graph["assets"] + graph["files"]:
        candidate = (entry.get("workspacePath") or "").strip()
        if not candidate:
            source = Path(entry.get("sourcePath", ""))
            try:
                candidate = source.resolve().relative_to(WORKSPACE_ROOT.resolve()).as_posix()
            except ValueError:
                candidate = source.as_posix()
        if candidate:
            wanted.add(candidate)
    return wanted


def _dependency_closure_paths(project: ProjectDescriptor) -> set[str]:
    return _closure_workspace_paths(_dependency_graph(project))


def _package_asset_suffix(source: Path) -> str:
    """Keep compound authoring suffixes so a packaged document still claims its type."""
    name = source.name
    for suffix in (".ya.material.json", ".prefab.json", ".material.json",
                   ".yatileset.json", ".yaanim.json", ".scene.json", ".yaui.json"):
        if name.endswith(suffix):
            return suffix
    return source.suffix


def _write_asset_manifest(package_root: Path, graph: dict) -> dict:
    """Write Assets/manifest.json and place every closure asset at its content address."""
    import hashlib

    assets_dir = package_root / "Assets"
    assets_dir.mkdir(parents=True, exist_ok=True)
    manifest: dict = {"type": "package-assets", "version": 1, "assets": {}, "builtin": []}
    # Built-in primitives are engine assets: no file, no content address, no
    # manifest asset. They are listed by id so the reference audit can tell
    # "ships as engine code" apart from "referenced and absent".
    builtin_uuids: list[str] = []
    for entry in graph["assets"]:
        if entry.get("format") == "builtin":
            builtin_uuids.append(entry["uuid"])
            continue
        source = Path(entry.get("productPath") or entry["sourcePath"])
        if not source.is_file():
            raise SystemExit(f"[package] closure asset is missing on disk: {source}")
        asset_format = entry["format"]
        if str(entry.get("kind", "")).lower() == "texture":
            product = _derived_product(entry["uuid"], entry.get("sourcePath"))
            if product is None:
                raise SystemExit(f"[package] texture '{entry['uuid']}' has no current Derived generation; "
                                 f"run ./ya asset import --all")
            asset_format, product_source = product
            # image-v1 ships the source bytes; a future decoder product may name
            # a generation-local file. Both are copied to their content address.
            source = product_source if product_source.is_file() else source
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        suffix = _package_asset_suffix(source)
        relative = f"Assets/{digest[:2]}/{digest}{suffix}"
        destination = package_root / relative
        if not destination.exists():
            _copy_file(source, package_root, destination)
        uuid = entry["uuid"]
        if uuid in manifest["assets"]:
            raise SystemExit(f"[package] duplicate asset UUID in closure: {uuid}")
        manifest["assets"][uuid] = {
            "kind": entry["kind"],
            "format": asset_format,
            "file": relative,
            "entry": int(entry.get("entry", 0)),
            "path": entry["canonicalSpelling"],
        }
    manifest["builtin"] = sorted(builtin_uuids)
    _write_json(package_root / "Assets" / "manifest.json", manifest)
    return manifest


def _validate_closure_policy(closure: set[str], graph: dict | None = None) -> None:
    """Fail on closure entries the runtime would read but the graph cannot close."""
    def fail(headline: str, entries: list[str], advice: str) -> None:
        listed = "\n  ".join(entries[:20])
        more = "" if len(entries) <= 20 else f"\n  ... and {len(entries) - 20} more"
        raise SystemExit(f"[package] {headline}:\n  {listed}{more}\n[package] {advice}")

    # Imported assets legitimately materialize under Derived; those product
    # paths are what the loader opens, not documents that skipped their source.
    # Only references the author wrote into Derived are a policy violation.
    products = {
        entry.get("workspacePath", "")
        for entry in (graph or {}).get("assets", [])
        if entry.get("productPath")
    }
    # Policy applies to authored sources and loose files. A product is what the
    # loader opens after import, not something the package still has to prove.
    closure = {path for path in closure if path not in products}
    cached = _derived_references(closure)
    if cached:
        fail("these references point into the import cache", cached,
             "reference the source under Content/ instead; the loader resolves it to the derived payload.")
    unreadable_suffixes, conversion_suffixes, producer_suffixes = _packing_policy()
    unconvertible = _unreadable_model_references(closure, unreadable_suffixes)
    if unconvertible:
        fail("these references are formats the runtime cannot read", unconvertible,
             "convert them or stop referencing them; shipping bytes no reader opens is not a package.")
    unconverted = _gltf_needing_conversion(closure, conversion_suffixes)
    if unconverted:
        fail("these references need conversion before their closure is complete", unconverted,
             "cook them to a form that has a dependency producer; the runtime can read them but the graph cannot.")
    uncovered = _needs_producer_references(closure, producer_suffixes)
    if uncovered:
        fail("these references are readable formats whose nested dependencies have no offline producer", uncovered,
             "the graph cannot prove their closure (an OBJ names MTL/textures; a GLB can name external images). "
             "Add the model producer or remove them from this package; do not treat them as leaves.")


def _web_prune_allow_set(project: ProjectDescriptor, closure: set[str] | None = None) -> set[str]:
    """The allow set a web package prunes by: already-validated graph closure plus runtime infrastructure."""
    if closure is None:
        closure = _dependency_closure_paths(project)
    _validate_closure_policy(closure, _LAST_DEPENDENCY_GRAPH)
    return _referenced_workspace_paths(project)


def _referenced_workspace_paths(project: ProjectDescriptor) -> set[str]:
    """Workspace-relative files something actually asks for, from the content itself rather than from a run.

    Used to decide what a WEB package carries. The desktop package copies the third-party resource trees wholesale --
    harmless on a disk, but it made a HelloMaterial web package 1.25 GiB, which a browser has to download and
    materialize before the first frame.
    """
    # Fonts and shared Lua modules are runtime infrastructure, not sample assets.
    wanted: set[str] = {
        path.relative_to(WORKSPACE_ROOT).as_posix()
        for directory in (ENGINE_CONTENT_DIR / "Fonts", ENGINE_CONTENT_DIR / "Lua")
        for path in directory.rglob("*") if path.is_file()
    }

    # The project descriptor is a reference source too, and it was the one that got missed: its `icon`, `modules`,
    # `defaultScene` and `contentDir` are exactly the files the ENGINE validates at startup, and none of them live in
    # the content directory this loop used to be limited to. A package built without them starts, throws a named error
    # and dies -- so pruning by "what is referenced" has to know about the root as well as the content.
    descriptor_sources = [project.source_path] if getattr(project, "source_path", None) else []
    for descriptor_path in sorted(descriptor_sources):
        try:
            descriptor_data = json.loads(descriptor_path.read_text(encoding="utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError, OSError):
            continue
        for value in _iter_reference_strings(descriptor_data):
            if not _looks_like_path_value(value):
                continue
            if ":" in value:
                mount, _, rest = value.partition(":")
                wanted.add((Path(mount) / rest).as_posix())
            else:
                wanted.add(value.lstrip("/"))

    for json_path in sorted(project.content_dir.rglob("*.json")) if project.content_dir.exists() else []:
        try:
            data = json.loads(json_path.read_text(encoding="utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError, OSError):
            continue
        for value in _iter_reference_strings(data):
            if not _looks_like_reference(value):
                continue
            if ":" in value:
                mount, _, rest = value.partition(":")
                wanted.add((Path(mount) / rest).as_posix())
            else:
                wanted.add(value.lstrip("/"))
    return wanted


def _copy_engine_runtime_resources(package_root: Path, project: ProjectDescriptor, include_editor: bool,
                                   thirdparty_allow: set[str] | None = None,
                                   engine_content_allow: set[str] | None = None) -> None:
    if ENGINE_CONTENT_DIR.exists():
        if engine_content_allow is None:
            _copy_tree_to(ENGINE_CONTENT_DIR, package_root / "Engine" / "Content")
        else:
            _copy_filtered_tree(
                ENGINE_CONTENT_DIR,
                package_root / "Engine" / "Content",
                skip_dir_names=set(),
                allow_file=lambda path: path.relative_to(WORKSPACE_ROOT).as_posix() in engine_content_allow,
            )
            # Runtime infrastructure that is not an asset and therefore never
            # appears in the dependency graph: fonts, Lua helpers, branding and
            # the two textures App::onPostInit loads by fixed spelling.
            for infra_name in ("Fonts", "Lua", "Branding"):
                infra = ENGINE_CONTENT_DIR / infra_name
                if infra.is_dir():
                    _copy_tree_to(infra, package_root / "Engine" / "Content" / infra_name)
            for runtime_texture in ("TestTextures/face.png", "TestTextures/uv1.png"):
                source = ENGINE_CONTENT_DIR / runtime_texture
                if source.is_file():
                    _copy_file(source, package_root, package_root / "Engine" / "Content" / runtime_texture)

    # The runtime reads its own config on startup (Engine/Config/*.jsonc). The audit found this by naming a file the
    # game opened and the package did not contain -- exactly what the audit is for.
    if ENGINE_CONFIG_DIR.exists():
        _copy_tree_to(ENGINE_CONFIG_DIR, package_root / "Engine" / "Config")

    shader_roots = _collect_runtime_shader_roots(project, include_editor)
    shader_closure = _collect_shader_dependency_closure(shader_roots)
    for shader_path in sorted(shader_closure):
        destination = package_root / "Engine" / "Shader" / shader_path.relative_to(ENGINE_SHADER_SLANG_DIR.parent)
        _copy_file(shader_path, package_root, destination)

    for resource_dir in ENGINE_THIRDPARTY_RESOURCE_DIRS:
        if not resource_dir.exists():
            continue
        if thirdparty_allow is None:
            _copy_tree(resource_dir, package_root)
            continue
        # Only the files something asks for. The allow set is workspace-relative, the same spelling the opened-path
        # record and the JSON scan use, so this filter and the audit cannot disagree about what is "referenced".
        _copy_filtered_tree(
            resource_dir,
            package_root / resource_dir.relative_to(WORKSPACE_ROOT),
            skip_dir_names=set(),
            allow_file=lambda path: path.relative_to(WORKSPACE_ROOT).as_posix() in thirdparty_allow,
        )


def _project_package_dir(package_root: Path, project: ProjectDescriptor) -> Path:
    return package_root / project.name


def _rewrite_project_descriptor_for_package(project: ProjectDescriptor) -> dict:
    data = _read_json(project.source_path)
    default_scene = data.get("defaultScene")
    if default_scene:
        resolved_default_scene = project.resolve_path(Path(default_scene))
        try:
            data["defaultScene"] = resolved_default_scene.relative_to(project.source_path.parent).as_posix()
        except ValueError:
            try:
                data["defaultScene"] = resolved_default_scene.relative_to(WORKSPACE_ROOT).as_posix()
            except ValueError:
                data["defaultScene"] = resolved_default_scene.as_posix()
    return data


def _rewrite_project_content_value(value, *, project_prefix: str):
    if isinstance(value, str):
        normalized = value.replace("\\", "/")
        if normalized.startswith(project_prefix + "/"):
            return normalized[len(project_prefix) + 1 :]
        return value
    if isinstance(value, list):
        return [_rewrite_project_content_value(item, project_prefix=project_prefix) for item in value]
    if isinstance(value, dict):
        return {key: _rewrite_project_content_value(item, project_prefix=project_prefix) for key, item in value.items()}
    return value


def _rewrite_project_content_for_package(project: ProjectDescriptor, project_package_dir: Path) -> None:
    try:
        project_prefix = project.source_path.parent.relative_to(WORKSPACE_ROOT).as_posix()
    except ValueError:
        return

    content_dir = project_package_dir / "Content"
    if not content_dir.is_dir():
        return

    for path in content_dir.rglob("*.json"):
        try:
            data = _read_json(path)
        except json.JSONDecodeError:
            continue
        rewritten = _rewrite_project_content_value(data, project_prefix=project_prefix)
        if rewritten != data:
            _write_json(path, rewritten)


def _copy_project_icon(project: ProjectDescriptor, package_root: Path, project_package_dir: Path) -> None:
    if project.icon is None or not project.icon.is_file():
        return
    try:
        project.icon.resolve().relative_to(ENGINE_CONTENT_DIR.resolve())
        return
    except ValueError:
        pass

    project_root = project.source_path.parent
    packaged_json = project_package_dir / project.source_path.name
    try:
        rel = project.icon.resolve().relative_to(project_root.resolve())
        dest = project_package_dir / rel
        if not dest.exists():
            _copy_file(project.icon, package_root, dest)
        return
    except ValueError:
        dest = project_package_dir / project.icon.name
        _copy_file(project.icon, package_root, dest)
        data = _read_json(packaged_json)
        data["icon"] = project.icon.name
        _write_json(packaged_json, data)


def _copy_project_bundle(project: ProjectDescriptor, include_editor: bool, package_root: Path,
                         allow_files: set[str] | None = None,
                         asset_sources: set[str] | None = None) -> tuple[Path, list[ModuleManifest]]:
    project_package_dir = _project_package_dir(package_root, project)
    _write_json(project_package_dir / project.source_path.name, _rewrite_project_descriptor_for_package(project))

    if project.content_dir.exists():
        if allow_files is None:
            _copy_tree_to(project.content_dir, project_package_dir / "Content")
        else:
            project_root = project.source_path.parent.resolve()
            for relative in sorted(allow_files):
                source = (WORKSPACE_ROOT / relative).resolve()
                try:
                    inside = source.relative_to(project_root)
                except ValueError:
                    continue
                if asset_sources is not None and source.as_posix() in asset_sources:
                    continue
                if source.is_file():
                    _copy_file(source, package_root, project_package_dir / inside)
            (project_package_dir / "Content").mkdir(parents=True, exist_ok=True)

    descriptor = _read_json(project.source_path)
    input_map = descriptor.get("inputMap")
    if isinstance(input_map, str) and input_map:
        source = project.resolve_path(Path(input_map))
        if source.is_file():
            _copy_file(source, package_root, project_package_dir / Path(input_map))

    project_root = project.source_path.parent
    manifests = collect_enabled_module_manifests(project, include_editor)
    for manifest_path in project.modules:
        _copy_file(manifest_path, package_root, project_package_dir / manifest_path.relative_to(project_root))

    for plugin_path in project.plugins:
        _copy_file(plugin_path, package_root, project_package_dir / plugin_path.relative_to(project_root))
        plugin = load_plugin_descriptor(plugin_path)
        for module_path in plugin.modules:
            if module_path.exists():
                _copy_file(module_path, package_root, project_package_dir / module_path.relative_to(project_root))
        for content_dir in plugin.content_dirs:
            if content_dir.exists():
                _copy_tree_to(content_dir, project_package_dir / content_dir.relative_to(project_root))
        for config_file in plugin.config_files:
            if config_file.exists():
                _copy_file(config_file, package_root, project_package_dir / config_file.relative_to(project_root))

    _rewrite_project_content_for_package(project, project_package_dir)
    _copy_project_icon(project, package_root, project_package_dir)
    return project_package_dir, manifests


def _copy_editor_plugin_bundle(package_root: Path) -> None:
    plugin = load_plugin_descriptor(DEFAULT_EDITOR_PLUGIN)
    _copy_file(plugin.source_path, package_root)
    for module_path in plugin.modules:
        if module_path.exists():
            _copy_file(module_path, package_root)
    for content_dir in plugin.content_dirs:
        if content_dir.exists():
            _copy_tree(content_dir, package_root)
    for config_file in plugin.config_files:
        if config_file.exists():
            _copy_file(config_file, package_root)


def _find_repo_local_vulkan_sdk_macos_dir() -> Path | None:
    """The macOS SDK directory this checkout LINKS, for the runtime libraries the package ships.

    Deliberately not a second scan: a package that ships one SDK version while the binary was
    linked against another is exactly the drift a private scan produces.
    """
    sdk = vulkan_sdk.selected()
    return sdk.directory if sdk is not None else None


def _copy_macos_vulkan_runtime(package_root: Path, binaries_dir: Path) -> None:
    sdk_dir = _find_repo_local_vulkan_sdk_macos_dir()
    if sdk_dir is None:
        return

    icd_dir = sdk_dir / "share" / "vulkan" / "icd.d"
    sdk_package_root = package_root / "Engine" / "ThirdParty" / "VulkanSDK" / sdk_dir.parent.name / "macOS"
    package_icd_dir = sdk_package_root / "share" / "vulkan" / "icd.d"
    package_lib_dir = sdk_package_root / "lib"
    package_layer_dir = sdk_package_root / "share" / "vulkan" / "explicit_layer.d"

    moltentvk_manifest = icd_dir / "MoltenVK_icd.json"
    if moltentvk_manifest.exists():
        _copy_file(moltentvk_manifest, package_root, package_icd_dir / moltentvk_manifest.name)

    validation_manifest = sdk_dir / "share" / "vulkan" / "explicit_layer.d" / "VkLayer_khronos_validation.json"
    if validation_manifest.exists():
        _copy_file(validation_manifest, package_root, package_layer_dir / validation_manifest.name)

    runtime_libs = [
        sdk_dir / "lib" / "libMoltenVK.dylib",
        sdk_dir / "lib" / "libVkLayer_khronos_validation.dylib",
    ]

    for lib in sorted(set(runtime_libs)):
        if lib.exists():
            _copy_file(lib, package_root, package_lib_dir / lib.name)

    for manifest_path in package_icd_dir.glob("*.json"):
        data = _read_json(manifest_path)
        icd = data.get("ICD")
        if isinstance(icd, dict) and icd.get("library_path"):
            icd["library_path"] = "../../../lib/libMoltenVK.dylib"
            _write_json(manifest_path, data)

    if validation_manifest.exists():
        manifest_path = package_layer_dir / validation_manifest.name
        data = _read_json(manifest_path)
        layer = data.get("layer")
        if isinstance(layer, dict) and layer.get("library_path"):
            layer["library_path"] = "../../../lib/libVkLayer_khronos_validation.dylib"
            _write_json(manifest_path, data)


def _read_macos_rpaths(binary: Path) -> set[str]:
    result = launch.probe(
        ["otool", "-l", str(binary)],
        cwd=WORKSPACE_ROOT,
        check=True,
        text=True,
        capture_output=True,
    )
    rpaths: set[str] = set()
    pending_rpath = False
    for line in result.stdout.splitlines():
        stripped = line.strip()
        if stripped == "cmd LC_RPATH":
            pending_rpath = True
            continue
        if pending_rpath and stripped.startswith("path "):
            rpaths.add(stripped.split(" ", 2)[1])
            pending_rpath = False
    return rpaths


def _ensure_macos_rpath(binary: Path, rpath: str) -> None:
    if rpath in _read_macos_rpaths(binary):
        return
    launch.run(["install_name_tool", "-add_rpath", rpath, str(binary)], cwd=WORKSPACE_ROOT, check=True)


def _patch_macos_runtime_layout(runtime_binary: Path,
                                engine_binaries_dir: Path,
                                project_binaries_dir: Path) -> None:
    if runtime_binary.exists():
        _ensure_macos_rpath(runtime_binary, "@loader_path/Engine/Binaries")

    if engine_binaries_dir.exists():
        for candidate in engine_binaries_dir.iterdir():
            if candidate.is_file() and candidate.suffix == ".dylib":
                _ensure_macos_rpath(candidate, "@loader_path")

    if not project_binaries_dir.exists():
        return
    for candidate in project_binaries_dir.iterdir():
        if candidate.is_file() and candidate.suffix == ".dylib":
            _ensure_macos_rpath(candidate, "@loader_path")
            _ensure_macos_rpath(candidate, "@loader_path/../../Engine/Binaries")


def _ad_hoc_sign_macos_binary(path: Path) -> None:
    launch.probe(
        ["codesign", "--force", "--sign", "-", "--timestamp=none", str(path)],
        cwd=WORKSPACE_ROOT,
        check=True,
        capture_output=True,
        text=True,
    )


def _ad_hoc_sign_macos_package(package_root: Path,
                               engine_binaries_dir: Path,
                               project_binaries_dir: Path) -> None:
    dylibs: list[Path] = []
    dylibs.extend(sorted(engine_binaries_dir.glob("*.dylib")))
    dylibs.extend(sorted(project_binaries_dir.glob("*.dylib")))
    dylibs.extend(sorted((package_root / "Engine" / "ThirdParty" / "VulkanSDK").rglob("*.dylib")))

    for path in dylibs:
        _ad_hoc_sign_macos_binary(path)

    runtime_binary = package_root / _targetfile_for("ya-runtime").name
    if runtime_binary.exists():
        _ad_hoc_sign_macos_binary(runtime_binary)


def _smoke_run_packaged_project(project: ProjectDescriptor, include_editor: bool, package_root: Path) -> None:
    runtime_binary = package_root / _targetfile_for("ya-runtime").name
    packaged_project_path = _project_package_dir(package_root, project) / project.source_path.name
    cmd = [
        str(runtime_binary),
        f"--ya-project={packaged_project_path.relative_to(package_root).as_posix()}",
        "--exit-after-frame=1",
        "--log-level=warn",
        "--log-detail-level=error",
    ]
    if include_editor:
        cmd.append("--editor")

    result = launch.probe(
        cmd,
        cwd=package_root,
        text=True,
        capture_output=True,
        timeout=60,
    )
    if result.returncode != 0:
        raise RuntimeError(
            "Packaged runtime smoke failed:\n"
            f"cwd: {package_root}\n"
            f"cmd: {' '.join(cmd)}\n"
            f"exit: {result.returncode}\n"
            f"stdout:\n{result.stdout}\n"
            f"stderr:\n{result.stderr}"
        )


def _is_runtime_state(relative: Path) -> bool:
    """Engine/Saved is state the engine WRITES while running: configs, logs, layouts. A package ships without it."""
    return len(relative.parts) >= 2 and relative.parts[0] == "Engine" and relative.parts[1] == "Saved"


def _packaged_path(package_root: Path, project: ProjectDescriptor, relative: Path) -> Path:
    """Where a workspace-relative file lands in the package.

    The bundle does not mirror the checkout: the project tree is copied to <package>/<Project>/ (not
    <package>/Example/<Project>/), while Engine/ keeps its shape. Mapping by "same relative path" would report every
    project file as missing.
    """
    parts = relative.parts
    if len(parts) >= 3 and parts[0] == "Example" and parts[1] == project.name:
        return package_root.joinpath(project.name, *parts[2:])
    if len(parts) >= 2 and parts[0] == "Example":
        return package_root.joinpath(parts[1], *parts[2:])
    return package_root / relative

def _iter_reference_strings(node):
    if isinstance(node, str):
        yield node
    elif isinstance(node, dict):
        for value in node.values():
            yield from _iter_reference_strings(value)
    elif isinstance(node, list):
        for value in node:
            yield from _iter_reference_strings(value)


def _looks_like_path_value(value: str) -> bool:
    """A value that looks like a path at all -- the population the suffix whitelist chooses from."""
    if not value or len(value) > 512 or chr(10) in value:
        return False
    if value.startswith(("http://", "https://", "data:", "{", "[")):
        return False
    if " " in value.strip():
        return False
    return "/" in value or value.startswith(("Content:", "Engine:", "ThirdParty:", "GameRoot:"))


_REFERENCE_SUFFIXES = {
    ".json", ".lua", ".slang", ".scene", ".yamodule", ".yaproject",
    ".png", ".jpg", ".jpeg", ".tga", ".hdr", ".exr", ".ktx", ".ktx2", ".dds",
    ".obj", ".gltf", ".glb", ".fbx", ".dae", ".bin", ".yamesh", ".yamodel", ".yamat",
    ".wav", ".ogg", ".mp3", ".ttf", ".otf", ".vert", ".frag", ".glsl",
}


def _looks_like_reference(value: str) -> bool:
    if not value or len(value) > 512 or "\n" in value:
        return False
    if value.startswith(("http://", "https://", "data:", "{", "[")):
        return False
    if " " in value.strip():
        return False
    # A bare filename is a NAME, not a path: `"type": "script.lua"` is a behaviour discriminator, and treating it as a
    # reference is exactly the false positive this supplement has to avoid. A path has a separator.
    if not _looks_like_path_value(value):
        return False
    suffix = Path(value).suffix.lower()
    if suffix == ".json" and value.endswith(".scene.json"):
        return True
    return suffix in _REFERENCE_SUFFIXES


def _owning_tree(package_root: Path, json_path: Path) -> Path:
    """The bundle tree that OWNS a JSON: the project tree or Engine/ it physically lives in.

    References are resolved inside the tree that names them. Looking a missing relative path up in
    every project directory of the package would let project B satisfy project A's missing file,
    and "every reference resolves" would then be true only by accident of naming.
    """
    relative = json_path.relative_to(package_root)
    if len(relative.parts) <= 1:
        return package_root
    return package_root / relative.parts[0]


def _resolve_reference(package_root: Path, json_path: Path, value: str) -> Path | None:
    """Where the reference would land, or None when it lands on a file the package contains.

    A reference is tree-relative to the file that names it ("Content/Scenes/x.scene.json" from a
    project's Content/), relative to that file's own directory, "Engine/..." (the engine tree keeps
    its shape in a bundle), or mount-qualified ("Engine:Content/x.png"). Nothing else is tried --
    in particular another project's directory is never consulted. A host absolute path cannot be
    inside a package by construction, so it is reported as missing.
    """
    if value.startswith("/") or (len(value) > 1 and value[1] == ":"):
        return Path(value)

    # A mount-qualified virtual path ("Content:UI/x.yaui.json"). This is the spelling scenes use, so
    # it is the common case, not an edge one. The runtime mounts a project twice -- GameRoot ->
    # <Project>/ and Content -> <Project>/Content/ -- and the engine at the package root
    # (Engine/Source/Applications/GameRuntime/App.cpp, Scene/Core/GameMounts.h). A mount is therefore
    # a per-tree name: it resolves inside the tree that names the reference, never in a sibling.
    if ":" in value:
        if "://" in value:
            mount, rest = value.split("://", 1)
        else:
            mount, _, rest = value.partition(":")
        owning_tree = _owning_tree(package_root, json_path)
        mount_roots = {
            "Engine": package_root / "Engine",
            "GameRoot": owning_tree,
            "Project": owning_tree,
            "Content": owning_tree / "Content",
            "ProjectContent": owning_tree / "Content",
        }
        base = mount_roots.get(mount)
        if base is None:
            base = {name.lower(): root for name, root in mount_roots.items()}.get(
                mount.lower(), owning_tree / mount)
        candidates = [base / rest]
        package_level = package_root / mount / rest
        if package_level != candidates[0]:
            candidates.append(package_level)
        for candidate in candidates:
            if candidate.exists():
                return None
        return candidates[0]

    owning_tree = _owning_tree(package_root, json_path)
    candidates = [owning_tree / value, json_path.parent / value]
    if Path(value).parts[0] == "Engine":
        # Package-root relative, because Engine/ is at the package root regardless of project.
        candidates.append(package_root / value)

    resolved_root = package_root.resolve()
    for candidate in candidates:
        if not candidate.exists():
            continue
        try:
            candidate.resolve().relative_to(resolved_root)
        except ValueError:
            # Exists, but outside the bundle ("../../elsewhere"): it cannot ship, so it is missing too.
            continue
        return None  # found inside the package: nothing to report
    return candidates[0]


def _nested_bundle_roots(package_root: Path) -> list[Path]:
    """Directories under the output root that belong to a DIFFERENT bundle, so this audit leaves them alone.

    The exclusion has to come from the layout, not from how a path happens to be spelled. The old
    filter skipped every path containing a "Package" segment -- and the default output IS
    <workspace>/Package/<project> (Script/ya_cli/xmake.py::default_package_output), so it skipped
    every file of every default package and still printed "every reference resolves". That is the
    failure this contract now rules out: nothing inside the output root is skipped for its name.

    What is genuinely out of scope is a package nested inside the output root. `--output Package`
    collects into a directory that already holds other runs' packages, and their files are not this
    package's content. A bundle's own trees are direct children carrying <Project>.yaproject, so
    anything deeper than that is another run's bundle.
    """
    roots: list[Path] = []
    for project_file in package_root.rglob("*.yaproject"):
        relative = project_file.relative_to(package_root)
        if len(relative.parts) <= 2:
            continue
        roots.append(project_file.parent)
    return sorted(roots)


def _sha256_hex(path: Path) -> str:
    import hashlib
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _validate_package_manifest(package_root: Path) -> dict | None:
    """Read Assets/manifest.json strictly and verify every content address on disk."""
    manifest_path = package_root / "Assets" / "manifest.json"
    if not manifest_path.is_file():
        return None
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or data.get("type") != "package-assets" or data.get("version") != 1:
        raise SystemExit("[package] Assets/manifest.json must be {type: package-assets, version: 1}")
    assets = data.get("assets")
    if not isinstance(assets, dict):
        raise SystemExit("[package] Assets/manifest.json 'assets' must be an object")
    builtin = data.get("builtin", [])
    if not isinstance(builtin, list) or any(not isinstance(item, str) for item in builtin):
        raise SystemExit("[package] Assets/manifest.json 'builtin' must be a list of UUIDs")
    seen_paths: set[str] = set()
    for uuid, entry in assets.items():
        if not isinstance(uuid, str) or len(uuid) != 36:
            raise SystemExit(f"[package] Assets/manifest.json has invalid UUID key: {uuid!r}")
        if not isinstance(entry, dict) or not isinstance(entry.get("file"), str):
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} has no file")
        if entry.get("format") not in {"source-v1", "native-v1", "image-v1", "glb-v1",
                                       "material-v1", "prefab-v1"}:
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} has invalid format")
        if not isinstance(entry.get("path"), str) or "://" not in entry["path"]:
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} has no canonical path")
        relative = entry["file"]
        parts = Path(relative).parts
        digest = Path(relative).name.split(".", 1)[0]
        if (len(parts) != 3 or parts[0] != "Assets" or len(digest) != 64 or
                parts[1] != digest[:2] or any(ch not in "0123456789abcdef" for ch in digest)):
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} has invalid content address: {relative}")
        physical = package_root / relative
        if not physical.is_file():
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} file is missing: {relative}")
        if _sha256_hex(physical) != digest:
            raise SystemExit(f"[package] Assets/manifest.json asset {uuid} hash does not match its file: {relative}")
        # Several subassets can be slices of one product (a glTF mesh, skin
        # and animation all live in the same .glb). Sharing the content address
        # is deduplication, not ambiguity: the digest above verified the bytes.
        seen_paths.add(relative)
    return data


def _iter_uuid_refs(node):
    if isinstance(node, dict):
        if isinstance(node.get("uuid"), str):
            yield node
        for value in node.values():
            yield from _iter_uuid_refs(value)
    elif isinstance(node, list):
        for value in node:
            yield from _iter_uuid_refs(value)


def _verify_static_references(package_root: Path, project_name: str | None = None) -> dict:
    """The supplement: a file a JSON names but the run never reached.

    This scan GUESSES -- a string that ends in an asset extension and has no spaces is assumed to be a path. It is
    here only to cover what the runtime list cannot: configuration that is referenced but not loaded during the traced
    run. A miss here is a real miss (the file is named and absent); a hit proves nothing about the rest.

    Reading ZERO files is not a pass: it means the filter or the output root was wrong and the audit
    verified nothing. That gets its own failure message, because reporting it as "every reference
    resolves" is how this check was silently dead for every default package.
    """
    nested_roots = _nested_bundle_roots(package_root)
    manifest = _validate_package_manifest(package_root)
    manifest_assets = set(manifest["assets"]) if manifest is not None else set()
    engine_provided = set(manifest.get("builtin", [])) if manifest is not None else set()
    skipped: list[str] = []
    unreadable: list[str] = []
    missing: list[tuple[str, str, str]] = []
    scanned = 0
    checked = 0
    uuid_checked = 0
    for json_path in sorted(package_root.rglob("*.json")):
        # POSIX spelling everywhere: it is what the manifest exclusion below compares against,
        # and what a reader (or a self-test) sees regardless of the host separator.
        relative = json_path.relative_to(package_root).as_posix()
        if any(json_path.is_relative_to(root) for root in nested_roots):
            skipped.append(relative)
            continue
        if relative == "Assets/manifest.json":
            continue
        try:
            data = json.loads(json_path.read_text(encoding="utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError, OSError):
            unreadable.append(relative)
            continue
        scanned += 1
        hint_values: set[str] = set()
        for reference in _iter_uuid_refs(data):
            uuid_checked += 1
            hint = reference.get("hint")
            if isinstance(hint, str):
                hint_values.add(hint)
            if reference["uuid"] in engine_provided:
                continue
            if manifest is not None and reference["uuid"] not in manifest_assets:
                missing.append((relative, reference["uuid"], "UUID absent from Assets/manifest.json"))
        for value in _iter_reference_strings(data):
            if value in hint_values:
                continue
            if not _looks_like_reference(value):
                continue
            checked += 1
            absent = _resolve_reference(package_root, json_path, value)
            if absent is not None:
                missing.append((relative, value, str(absent)))

    if scanned == 0:
        lines = ["[package] static reference scan read 0 JSON file(s): nothing was checked, so this is NOT a pass."]
        lines.append(f"[package]   output root: {package_root}")
        if skipped:
            lines.append(f"[package]   {len(skipped)} file(s) sit in a nested bundle and were skipped, e.g. {skipped[0]}")
        if unreadable:
            lines.append(f"[package]   {len(unreadable)} file(s) could not be parsed, e.g. {unreadable[0]}")
        lines.append("[package] a package always ships the project descriptor and its Content/*.json, so an empty "
                     "scan means the filter or the output root is wrong -- fix that, do not read it as success.")
        raise SystemExit(chr(10).join(lines))

    if missing:
        lines = ["[package] files named by JSON but absent from the package:"]
        for referencing, value, resolved in missing[:50]:
            lines.append(f"[package]   {value}  (named by {referencing})  -> {resolved}")
        if len(missing) > 50:
            lines.append(f"[package]   ... and {len(missing) - 50} more")
        lines.append("[package] this scan is a SUPPLEMENT: it guesses by extension, so it only covers references the"
                     " traced run never reached.")
        raise SystemExit(chr(10).join(lines))

    if skipped:
        print(f"[package] static reference scan skipped {len(skipped)} file(s) inside a nested bundle "
              f"(another run's package): {skipped[0]}")
    print(f"[package] static reference scan: {scanned} JSON file(s), every reference resolves")
    if manifest is not None:
        print(f"[package] manifest check: {len(manifest_assets)} UUID asset(s), {uuid_checked} UUID reference(s)")
    return {"static_json_files": scanned, "static_refs": checked,
            "manifest_assets": len(manifest_assets), "uuid_refs": uuid_checked}


WEB_PAGE_TEMPLATE = WORKSPACE_ROOT / "Script" / "templates" / "web" / "index.html"
WEB_ENTRY = "index.html"
WEB_LOADER = "ya-runtime.js"
WEB_CODE = "ya-runtime.wasm"


def _web_build_dir() -> Path:
    """Where the emscripten link puts its artifacts: the same directory as the native target file."""
    return _targetfile_for("ya-runtime").parent


def _collect_web_artifacts() -> tuple[Path, Path]:
    """The two files a web package cannot exist without, or an actionable refusal.

    Checked BEFORE anything is written: a package directory that is created and then found to be missing its code is
    the "looks packaged, opens blank" failure this whole line exists to prevent.

    `index.html` is OURS (Script/templates/web/index.html), not the shell emscripten emits: that shell owns its canvas,
    its loading UI and its console behaviour, and it changes when the toolchain changes. A page we do not control
    cannot be the thing we promise.
    """
    build_dir = _web_build_dir()
    loader = build_dir / WEB_LOADER
    code = build_dir / WEB_CODE
    missing = [str(path) for path in (loader, code) if not path.is_file()]
    if missing:
        raise SystemExit(chr(10).join([
            "[package] --platform web needs the emscripten artifacts and they are not here:",
            *[f"[package]   missing: {path}" for path in missing],
            f"[package]   looked in: {build_dir}",
            "[package] a web package without them is a directory that cannot open, so this fails before writing one.",
            "[package] build them with: xmake f -p wasm -a wasm32 --ya_capability=gles3 && xmake b ya-runtime",
            "[package] (no emsdk configured in this checkout: Engine/Test/Integration/wasm/web_frame_check.py --check",
            "[package]  reports which of emsdk / node / browser is missing)",
        ]))
    if not WEB_PAGE_TEMPLATE.is_file():
        raise SystemExit(f"[package] the web page template is missing: {WEB_PAGE_TEMPLATE}")
    return loader, code


def _emsdk_version(explicit: str | None = None) -> str:
    """The toolchain that produced the artifacts, as far as this checkout can tell."""
    if explicit:
        return explicit
    emsdk = os.environ.get("EMSDK")
    if not emsdk:
        return "unknown"
    version_file = Path(emsdk) / "emsdk-version.txt"
    if version_file.is_file():
        return version_file.read_text(encoding="utf-8").strip() or "unknown"
    return "unknown"


def _git_head() -> str:
    try:
        return launch.capture(["git", "rev-parse", "HEAD"], cwd=WORKSPACE_ROOT, text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def _page_failure_text(package_root: Path, key: str, values: dict) -> str:
    """The exact text the page renders for this failure, read out of the page itself.

    The page and the audit must not drift: the message lives in index.html as data, and this reads it from there
    rather than keeping a second copy in Python.
    """
    page = (package_root / WEB_ENTRY).read_text(encoding="utf-8")
    marker = f"{key}:"
    start = page.find(marker)
    if start == -1:
        return f"(the page has no {key} message)"
    start = page.find("'", start)
    end = page.find("',", start + 1)
    template = page[start + 1 : end if end != -1 else len(page)]
    for name, value in values.items():
        template = template.replace("{{" + name + "}}", str(value))
    return template


def _serve_and_probe(package_root: Path) -> None:
    """Load the package the way a static server would, and report what a browser would be told.

    Deliberately NOT a browser test: it proves the directory is servable (200s and MIME) and that a missing artifact
    produces the page's own named error instead of a blank canvas. It does NOT claim a frame was rendered -- that
    belongs to the wasm build checkpoint, which can actually run one.
    """
    import http.server
    import socketserver
    import threading
    import urllib.error
    import urllib.request

    http.server.SimpleHTTPRequestHandler.extensions_map[".wasm"] = "application/wasm"

    class QuietHandler(http.server.SimpleHTTPRequestHandler):
        # The probe prints what matters; a request log per fetch would drown it.
        def log_message(self, fmt, *args):
            return

    handler = lambda *args, **kwargs: QuietHandler(*args, directory=str(package_root), **kwargs)

    with socketserver.TCPServer(("127.0.0.1", 0), handler) as httpd:
        port = httpd.server_address[1]
        thread = threading.Thread(target=httpd.serve_forever, daemon=True)
        thread.start()

        def fetch(path: str):
            url = f"http://127.0.0.1:{port}/{path}"
            try:
                with urllib.request.urlopen(url, timeout=10) as response:
                    return response.status, response.headers.get("content-type", ""), response.read()
            except urllib.error.HTTPError as error:
                return error.code, error.headers.get("content-type", ""), b""
            except OSError as error:
                raise SystemExit(f"[package] the probe server failed for {path}: {error}")

        try:
            status, _, body = fetch(WEB_ENTRY)
            if status != 200:
                raise SystemExit(f"[package] {WEB_ENTRY} is not servable (HTTP {status})")
            page = body.decode("utf-8", errors="replace")
            if 'id="status"' not in page:
                raise SystemExit(f"[package] {WEB_ENTRY} has no failure surface; a page that cannot load would be blank")

            status, _, manifest_body = fetch("web-package.json")
            if status != 200:
                raise SystemExit("[package] web-package.json is not servable")
            manifest = json.loads(manifest_body.decode("utf-8"))
            if manifest.get("coop_coep") is not False:
                raise SystemExit("[package] the manifest does not promise coop_coep: false; a plain static server would not be enough")

            for artifact, expected_mime in (
                (manifest["artifacts"]["loader"]["path"], "text/javascript"),
                (manifest["artifacts"]["code"]["path"], "application/wasm"),
            ):
                status, served, _ = fetch(artifact)
                if status != 200:
                    key = "wasmMissing" if artifact.endswith(".wasm") else "jsMissing"
                    message = _page_failure_text(package_root, key,
                                                 {"artifact": artifact, "url": f"http://127.0.0.1:{port}/{artifact}",
                                                  "status": status})
                    raise SystemExit(f"[package] {artifact} is not servable (HTTP {status}). A browser would show: {message}")
                if expected_mime not in served:
                    message = _page_failure_text(package_root, "mimeWrong", {"artifact": artifact, "served": served})
                    raise SystemExit(f"[package] {artifact} served as '{served}', not '{expected_mime}'. A browser would show: {message}")
        finally:
            httpd.shutdown()

    print("[package] web probe: page, manifest and both artifacts are servable with the MIME they declare")
    print("[package] web probe: this proves the directory loads; it does NOT prove a frame was rendered (that needs a browser and the wasm build)")

def _web_files(package_root: Path) -> list[dict]:
    """Every file the package ships, relative to its root.

    This list is the ONE declaration of what the web host must materialize before the engine starts: the browser has
    no file system to read from, and the engine reads synchronously, so a file that is not in MEMFS before main() runs
    is a file the engine will never see. It is also the audit criterion -- "every file the game opened is in this
    list" -- so the packaging tool knows it because it just wrote those files, instead of a second hand-kept list.
    """
    files: list[dict] = []
    for path in sorted(package_root.rglob("*")):
        if not path.is_file():
            continue
        relative = path.relative_to(package_root).as_posix()
        if relative in {"web-package.json", WEB_ENTRY, WEB_LOADER, WEB_CODE}:
            continue
        files.append({"path": relative, "bytes": path.stat().st_size})
    return files


def _packaged_descriptor_relative(package_root: Path, project: ProjectDescriptor) -> str:
    """The packaged startup file, read from where it was WRITTEN instead of reconstructed from the display name.

    _copy_project_bundle writes "<project dir>/<source descriptor file name>", and the display name has no
    obligation to match that file name -- a project called "DisplayName" may ship "FancyGame.yaproject". The
    manifest used to guess f"{name}/{name}.yaproject" and thereby point the loader at a file that does not exist.
    """
    return (_project_package_dir(package_root, project) / project.source_path.name).relative_to(package_root).as_posix()


def _web_mounts(package_root: Path, project: ProjectDescriptor, files: list[dict]) -> list[dict]:
    """The namespaces this package answers from, and the directory behind each one.

    A mount table that lives in the runtime (Engine/ThirdParty/GameRoot/Content, hard-coded) and a package whose
    folders are named after the project are two statements of the same fact, kept in sync by luck. Declared here,
    the package says which namespaces it has and where; a declared directory that is missing from the package is an
    error rather than a mount that resolves to nothing.
    """
    project_dir = _project_package_dir(package_root, project).relative_to(package_root).as_posix()
    mounts = [
        {"name": "Engine", "path": "Engine"},
        {"name": "ThirdParty", "path": "Engine/ThirdParty"},
        {"name": "GameRoot", "path": project_dir},
        {"name": "Content", "path": f"{project_dir}/Content"},
    ]
    missing = [mount["path"] for mount in mounts if not (package_root / mount["path"]).is_dir()]
    if missing:
        raise SystemExit("[package] the package is missing directories it declares as mounts: " + ", ".join(missing))

    # Declare only the namespaces that will actually EXIST in the running file system. On the web the page
    # materializes the file list, so a directory with no listed files does not exist at all -- declaring it would
    # make every package look broken (and the runtime now refuses to run a package with a missing mount).
    shipped = [entry["path"] for entry in files]
    return [mount for mount in mounts
            if any(path == mount["path"] or path.startswith(mount["path"] + "/") for path in shipped)]


def _write_web_manifest(package_root: Path, project: ProjectDescriptor, audit: dict,
                        emsdk_version: str | None = None) -> None:
    """What this package IS, so half a year later nobody debugs a bundle they cannot identify."""
    package_files = _web_files(package_root)
    manifest = {
        "schema": 1,
        "platform": "web",
        "entry": WEB_ENTRY,
        "artifacts": {
            "loader": {"path": WEB_LOADER, "mime": "text/javascript"},
            "code": {"path": WEB_CODE, "mime": "application/wasm"},
        },
        "mime_requirements": {"application/wasm": "required for the streaming compile"},
        "coop_coep": False,
        "binaries": "none",
        "source": {"commit": _git_head(), "built_at": datetime.now(timezone.utc).isoformat(timespec="seconds")},
        "toolchain": {"emsdk": _emsdk_version(emsdk_version)},
        "audit": audit,
        "mounts": _web_mounts(package_root, project, package_files),
        "files": package_files,
        "project": _packaged_descriptor_relative(package_root, project),
        "filesNote": ("files is what the page must materialize into the browser file system: the content the engine "
                      "reads synchronously. The loader artifacts (entry, loader, wasm) are fetched by the browser "
                      "itself and are deliberately not listed."),
    }
    (package_root / "web-package.json").write_text(json.dumps(manifest, indent=2) + chr(10), encoding="utf-8")

def create_package(project: ProjectDescriptor, include_editor: bool, output: Path, smoke_run: bool = False,
                   platform: str = "native",
                   emsdk_version: str | None = None) -> None:
    if platform == "web" and include_editor:
        raise SystemExit("[package] --editor is a desktop shape; --platform web does not ship editor modules")

    # Graph + policy preflight for EVERY package platform, before the output tree is touched or any file is copied.
    # A missing/broken graph, diagnostics, missing files, or an uncovered provider closure must fail here, not after
    # 883 files and 1.6 GiB have been materialized.
    global _LAST_DEPENDENCY_GRAPH
    _LAST_DEPENDENCY_GRAPH = None
    closure = _dependency_closure_paths(project)
    graph = _LAST_DEPENDENCY_GRAPH
    if graph is None:
        graph = _dependency_graph(project)
    _validate_closure_policy(closure, graph)
    _ensure_derived_for_package(project, graph)

    # Checked before the output directory is touched: a package that is created and then found to lack its code is
    # the "looks packaged, opens blank" failure, and it must not be reachable even as an intermediate state.
    web_artifacts = _collect_web_artifacts() if platform == "web" else None

    package_root = output.resolve()
    if package_root.exists():
        _prepare_tree_for_removal(package_root)
        shutil.rmtree(package_root, onerror=_force_remove_readonly)
    package_root.mkdir(parents=True, exist_ok=True)
    engine_binaries_dir = package_root / "Engine" / "Binaries"
    project_binaries_dir = _project_package_dir(package_root, project) / "Binaries"
    engine_binaries_dir.mkdir(parents=True, exist_ok=True)
    project_binaries_dir.mkdir(parents=True, exist_ok=True)

    # Both native and web packages are assembled from the SAME closure: assets live
    # at content addresses declared by Assets/manifest.json; non-asset files are
    # copied only where the graph reaches them. There is no wholesale Content or
    # Engine/Content copy left to leak unreferenced samples into a package.
    asset_sources = {str(Path(entry["sourcePath"]).resolve()) for entry in graph["assets"]}
    engine_content_allow = {
        entry["workspacePath"]
        for entry in graph["files"]
        if (entry.get("workspacePath") or "").startswith("Engine/Content/")
    }
    thirdparty_allow = closure | _thirdparty_named_by_content(project)
    _copy_engine_runtime_resources(package_root, project, include_editor, thirdparty_allow=thirdparty_allow,
                                   engine_content_allow=engine_content_allow)
    project_package_dir, manifests = _copy_project_bundle(project, include_editor, package_root,
                                                          allow_files=closure, asset_sources=asset_sources)
    _write_asset_manifest(package_root, graph)
    if include_editor:
        _copy_editor_plugin_bundle(package_root)

    if web_artifacts is not None:
        # A web package is the page + the two emscripten artifacts + the same content tree; there are no native
        # binaries to resolve, so this returns before the closure walk rather than branching inside it.
        loader, code = web_artifacts
        _copy_file(WEB_PAGE_TEMPLATE, package_root, package_root / WEB_ENTRY)
        _copy_file(loader, package_root, package_root / WEB_LOADER)
        _copy_file(code, package_root, package_root / WEB_CODE)

        audit: dict = {}
        # The JSON reference scan needs no run-time input -- it reads the package's own JSON -- so it is not gated on
        # the opened-path list. It used to be, and packages built without that list silently had NO reference check
        # while still reporting a passing audit. Each check now states whether it ran, so silence cannot be read as
        # success.
        audit.update(_verify_static_references(package_root, project.name))
        audit["checks"] = [{"check": "static_references", "status": "ran"}]
        _write_web_manifest(package_root, project, audit, emsdk_version=emsdk_version)
        if smoke_run:
            _serve_and_probe(package_root)
            evidence = package_root.parent / (package_root.name + "-smoke")
            node = shutil.which("node")
            if node is None:
                raise SystemExit("[package] Web smoke requires Node.js and Chrome")
            launch.run([node, str(WORKSPACE_ROOT / "Engine" / "Test" / "Integration" / "web" / "browser_harness.mjs"),
                            "--dir", str(package_root), "--entry", WEB_ENTRY, "--frames", "60",
                            "--timeout", "30", "--out", str(evidence)], check=True)
            console = (evidence / "console.log").read_text(encoding="utf-8")
            if "Scene loaded from:" not in console:
                raise SystemExit("[package] Web smoke reached the frame limit without loading a scene")
        print(str(package_root))
        return

    module_target_names = {manifest.binary for manifest in manifests}
    for manifest in manifests:
        binary_path = _targetfile_for(manifest.binary)
        _copy_file(binary_path, package_root, project_binaries_dir / binary_path.name)
        _, _, _, linkdirs = _target_info(manifest.binary)
        _resolve_rpath_dependencies(binary_path, linkdirs, engine_binaries_dir)

    runtime_targets = ["ya-runtime", "ya-engine"]
    if include_editor:
        runtime_targets.append("ya-game-editor")
    runtime_targets.extend(manifest.binary for manifest in manifests)
    for target in _collect_target_closure(runtime_targets):
        kind, targetfile, _, linkdirs = _target_info(target)
        if targetfile is None or kind not in {"binary", "shared"}:
            continue
        if target in module_target_names:
            continue
        if target == "ya-runtime":
            destination = package_root / targetfile.name
        else:
            destination = engine_binaries_dir / targetfile.name
        _copy_file(targetfile, package_root, destination)
        _resolve_rpath_dependencies(targetfile, linkdirs, engine_binaries_dir)

    if sys.platform == "darwin":
        _copy_macos_vulkan_runtime(package_root, engine_binaries_dir)
        _patch_macos_runtime_layout(
            package_root / _targetfile_for("ya-runtime").name,
            engine_binaries_dir,
            project_binaries_dir,
        )
        _ad_hoc_sign_macos_package(package_root, engine_binaries_dir, project_binaries_dir)

    verify_package_contents(
        project,
        include_editor,
        package_root,
        project_package_dir,
        engine_binaries_dir,
        project_binaries_dir,
    )
    _verify_static_references(package_root)

    if smoke_run:
        _smoke_run_packaged_project(project, include_editor, package_root)


def verify_package_contents(project: ProjectDescriptor,
                            include_editor: bool,
                            package_root: Path,
                            project_package_dir: Path,
                            engine_binaries_dir: Path,
                            project_binaries_dir: Path) -> None:
    editor_binary = engine_binaries_dir / _targetfile_for("ya-game-editor").name
    required_files = [
        package_root / _targetfile_for("ya-runtime").name,
        engine_binaries_dir / _targetfile_for("ya-engine").name,
        project_package_dir / project.source_path.name,
    ]
    if include_editor:
        required_files.append(editor_binary)

    project_root = project.source_path.parent
    for manifest_path in project.modules:
        required_files.append(project_package_dir / manifest_path.relative_to(project_root))
    for plugin_path in project.plugins:
        required_files.append(project_package_dir / plugin_path.relative_to(project_root))
    for manifest in collect_enabled_module_manifests(project, include_editor):
        required_files.append(project_binaries_dir / _targetfile_for(manifest.binary).name)

    missing = [path for path in required_files if not path.exists()]
    if missing:
        raise RuntimeError(
            "Package verification failed; missing files:\n" + "\n".join(f"  {path}" for path in missing)
        )
    if not (package_root / "Assets" / "manifest.json").is_file():
        raise RuntimeError("Package verification failed; Assets/manifest.json is missing")
    forbidden = sorted(
        str(path.relative_to(package_root))
        for path in package_root.rglob("*")
        if path.name == ".ya-meta.json" or path.name == ".ya-meta" or path.name == "Derived"
    )
    if forbidden:
        raise RuntimeError(
            "Package verification failed; authoring sidecars/import cache must not ship:\n"
            + "\n".join(f"  {name}" for name in forbidden[:20])
        )
    if not include_editor and editor_binary.exists():
        raise RuntimeError(f"Package verification failed; runtime-only package unexpectedly contains editor module: {editor_binary}")
    if (package_root / "Example").exists():
        raise RuntimeError(f"Package verification failed; packaged output still contains Example/: {package_root / 'Example'}")
    if (package_root / "Engine" / "Shader" / "Slang" / "Generated").exists():
        raise RuntimeError("Package verification failed; Engine/Shader/Slang/Generated should not be packaged")
    root_dylibs = sorted(path.name for path in package_root.glob("*.dylib"))
    if root_dylibs:
        raise RuntimeError(
            "Package verification failed; shared libraries should live under Engine/Binaries or <Project>/Binaries:\n"
            + "\n".join(f"  {name}" for name in root_dylibs)
        )
    project_module_binaries = {_targetfile_for(manifest.binary).name for manifest in collect_enabled_module_manifests(project, include_editor)}
    leaked_engine_binaries = sorted(name for name in project_module_binaries if (engine_binaries_dir / name).exists())
    if leaked_engine_binaries:
        raise RuntimeError(
            "Package verification failed; project module binaries leaked into Engine/Binaries:\n"
            + "\n".join(f"  {name}" for name in leaked_engine_binaries)
        )


def _run_self_test() -> int:
    """The static-reference audit's own tests: filesystem only, no build, no engine.

    The bug these guard is that the audit checked NOTHING and reported a pass, so the cases are built
    where that happened: under <workspace>/Package/, the default output of
    Script/ya_cli/xmake.py::default_package_output -- which is also the path segment the old filter
    matched.
    """
    import io
    import tempfile
    from contextlib import redirect_stdout

    base = WORKSPACE_ROOT / "Package"
    base.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="_audit-self-test-", dir=base))
    failures: list[str] = []

    def write_json(path: Path, data) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(data), encoding="utf-8")

    def write_blob(path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"\x89PNG\r\n")

    def bundle_tree(package_root: Path, name: str) -> Path:
        tree = package_root / name
        write_json(tree / f"{name}.yaproject",
                   {"name": name, "mainModule": "Main", "modules": ["Main.yamodule"], "contentDir": "Content"})
        return tree

    def audit(package_root: Path) -> tuple[str, str]:
        captured = io.StringIO()
        try:
            with redirect_stdout(captured):
                _verify_static_references(package_root)
        except SystemExit as exc:
            return "fail", str(exc) + captured.getvalue()
        return "pass", captured.getvalue()

    def expect(name: str, state: str, text: str, want: str, *needles: str) -> None:
        if state != want:
            failures.append(f"{name}: expected {want}, got {state}\n{text}")
            return
        for needle in needles:
            if needle not in text:
                failures.append(f"{name}: {want} but the output never mentions {needle!r}\n{text}")
                return
        print(f"[self-test] PASS {name}")

    try:
        # 1. A package under the DEFAULT output root must be scanned. This is the regression: the old
        #    filter skipped every path containing "Package", and that is the default root itself.
        default_root = root / "HelloMaterial"
        tree = bundle_tree(default_root, "HelloMaterial")
        write_blob(tree / "Content" / "textures" / "tex.png")
        write_json(tree / "Content" / "Scenes" / "demo.scene.json",
                   {"texture": "Content/textures/tex.png", "engine": "Engine://Content/x.png"})
        write_blob(default_root / "Engine" / "Content" / "x.png")
        state, text = audit(default_root)
        expect("default output root is scanned", state, text, "pass", "1 JSON file(s)")

        # 2. ...and a reference that is genuinely absent fails, naming the JSON and the path it wanted.
        (tree / "Content" / "textures" / "tex.png").unlink()
        state, text = audit(default_root)
        expect("a missing reference fails", state, text, "fail",
               "Content/textures/tex.png", "Content/Scenes/demo.scene.json")

        # 3. A sibling project inside the package must not satisfy the reference by file name alone.
        cross_root = root / "cross"
        write_json(bundle_tree(cross_root, "A") / "Content" / "a.scene.json",
                   {"mesh": "Content/models/only-in-b.yamesh"})
        write_blob(bundle_tree(cross_root, "B") / "Content" / "models" / "only-in-b.yamesh")
        state, text = audit(cross_root)
        expect("a sibling project does not satisfy it", state, text, "fail",
               "Content/models/only-in-b.yamesh", "A/Content/a.scene.json")

        # 4. Zero scanned files is a failure with its own message, not "every reference resolves".
        empty_root = root / "empty"
        empty_root.mkdir(parents=True, exist_ok=True)
        state, text = audit(empty_root)
        expect("an empty scan is not a pass", state, text, "fail", "0 JSON file(s)", "NOT a pass")

        # 5. Engine/ references keep resolving in both spellings, so narrowing the scope costs no coverage.
        engine_root = root / "engine"
        engine_tree = bundle_tree(engine_root, "P")
        write_json(engine_tree / "Content" / "s.scene.json",
                   {"skybox": "Engine/ThirdParty/Resources/sky.jpg", "icon": "Engine://Content/icon.png"})
        write_blob(engine_root / "Engine" / "ThirdParty" / "Resources" / "sky.jpg")
        write_blob(engine_root / "Engine" / "Content" / "icon.png")
        state, text = audit(engine_root)
        expect("Engine references still resolve", state, text, "pass", "1 JSON file(s)")

        # 6. Project mounts (Content: / GameRoot:) resolve inside the project tree that names them.
        #    Scenes spell their UI documents this way, so a package-root mapping would report every one
        #    of them missing -- the false alarm that would make this audit ignorable again.
        mount_root = root / "mounts"
        mount_tree = bundle_tree(mount_root, "Q")
        write_json(mount_tree / "Content" / "Scenes" / "ui.scene.json",
                   {"doc": "Content:UI/Hud.yaui.json", "scene": "GameRoot:Content/Scenes/ui.scene.json"})
        write_json(mount_tree / "Content" / "UI" / "Hud.yaui.json", {"name": "Hud"})
        state, text = audit(mount_root)
        expect("project mounts resolve inside their own tree", state, text, "pass", "2 JSON file(s)")

        # 7. A nested bundle (an older run collected into a parent dir) is skipped -- and said so.
        nested_root = root / "nested"
        write_json(bundle_tree(nested_root, "P") / "Content" / "c.scene.json", {"value": 1})
        old_bundle = nested_root / "old" / "Other"
        write_json(old_bundle / "Other.yaproject",
                   {"name": "Other", "mainModule": "Main", "modules": ["Main.yamodule"]})
        write_json(old_bundle / "Content" / "bad.scene.json", {"mesh": "Content/absent.yamesh"})
        state, text = audit(nested_root)
        expect("a nested bundle is skipped, not scanned", state, text, "pass",
               "1 JSON file(s)", "nested bundle")

        # 8. A scene names an asset by {uuid, hint}. The UUID must exist in
        #    Assets/manifest.json; the hint is authoring-only and may name a
        #    source file that is not shipped at all.
        import hashlib
        manifest_root = root / "manifest"
        tree = bundle_tree(manifest_root, "M")
        blob = b"\x89PNG\r\nmanifest"
        digest = hashlib.sha256(blob).hexdigest()
        asset_relative = f"Assets/{digest[:2]}/{digest}.png"
        (manifest_root / asset_relative).parent.mkdir(parents=True, exist_ok=True)
        (manifest_root / asset_relative).write_bytes(blob)
        asset_uuid = "33333333-3333-4333-8333-333333333333"
        write_json(manifest_root / "Assets" / "manifest.json", {
            "type": "package-assets", "version": 1,
            "assets": {asset_uuid: {"kind": "Texture", "format": "source-v1",
                                     "file": asset_relative,
                                     "path": "ProjectContent://Textures/missing-source.png"}},
        })
        write_json(tree / "Content" / "Scenes" / "ref.scene.json",
                   {"texture": {"uuid": asset_uuid, "hint": "ProjectContent://Textures/missing-source.png"}})
        state, text = audit(manifest_root)
        expect("uuid refs resolve through the manifest and hints need no source", state, text, "pass",
               "manifest check", "1 UUID asset")

        # 9. A UUID absent from the manifest is a package failure; the hint does
        #    not rescue it.
        write_json(tree / "Content" / "Scenes" / "ref.scene.json",
                   {"texture": {"uuid": "44444444-4444-4444-8444-444444444444",
                                "hint": "ProjectContent://Textures/missing-source.png"}})
        state, text = audit(manifest_root)
        expect("a UUID absent from the manifest fails", state, text, "fail",
               "44444444-4444-4444-8444-444444444444", "manifest")
    finally:
        shutil.rmtree(root, ignore_errors=True)

    if failures:
        print(f"[self-test] FAILED ({len(failures)} case(s))", file=sys.stderr)
        for failure in failures:
            print(f"[self-test] {failure}", file=sys.stderr)
        return 1
    print("[self-test] ok: 9 case(s)")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Resolve YA project bundles and collect minimal packages.")
    parser.add_argument("--self-test", action="store_true",
                        help="Run the static-reference audit's own tests (filesystem only, no build, no engine).")
    subparsers = parser.add_subparsers(dest="command")

    targets_parser = subparsers.add_parser("build-targets", help="Print required build targets for a project.")
    targets_parser.add_argument("--project", required=True, type=Path)
    targets_parser.add_argument("--editor", action="store_true")

    package_parser = subparsers.add_parser("package", help="Collect a minimal runtime package for a project.")
    package_parser.add_argument("--project", required=True, type=Path)
    package_parser.add_argument("--editor", action="store_true")
    package_parser.add_argument("--output", required=True, type=Path)
    package_parser.add_argument("--smoke-run", action="store_true")
    package_parser.add_argument("--emsdk-version", default=None,
                                help="Toolchain version recorded in web-package.json (measured by the caller).")
    package_parser.add_argument("--platform", choices=("native", "web"), default="native",
                                help="native ships binaries; web ships index.html + the emscripten artifacts")

    args = parser.parse_args()

    if args.self_test:
        return _run_self_test()
    if not args.command:
        parser.error("a command is required (build-targets, package)")
    project = load_project_descriptor((WORKSPACE_ROOT / args.project).resolve() if not args.project.is_absolute() else args.project.resolve())

    if args.command == "build-targets":
        for target in resolve_build_targets(project, args.editor):
            print(target)
        return 0

    if args.command == "package":
        output = (WORKSPACE_ROOT / args.output).resolve() if not args.output.is_absolute() else args.output.resolve()
        create_package(project, args.editor, output, smoke_run=args.smoke_run,
                       platform=args.platform, emsdk_version=args.emsdk_version)
        print(output)
        return 0

    return 1


if __name__ == "__main__":
    sys.exit(main())
