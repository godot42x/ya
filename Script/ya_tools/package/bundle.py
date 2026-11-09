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


# The packing policy is the ENGINE's answer, not this file's: ya-deps --asset-types prints it from the same registry
# that drives loading, so a suffix cannot be shippable here and unreadable there. The tuple below is only what this
# script assumes when the tool has not been built (it prints a warning when it falls back, so drift stays visible).
_FALLBACK_UNREADABLE_SUFFIXES = (
    ".obj", ".mtl", ".fbx", ".dae", ".stl", ".ply",
)

# glTF split in two, because "readable" and "safe to prune" are different questions and .glb answers both:
#   * .glb is self-contained (JSON chunk + one BIN chunk), so the closure can see everything it needs -- it IS the
#     payload cook writes, and refusing it made every packaged model impossible;
#   * .gltf names its buffers and images by URI, and no producer reports those edges yet. Pruning a .gltf to itself
#     ships a scene whose geometry points at files that were dropped, so it has to be converted (cook writes .glb).
_FALLBACK_NEEDS_CONVERSION_SUFFIXES = (".gltf", ".bin")

# The import cache. A scene must never name it: identity is the SOURCE in Content/, and the loader maps source to
# derived payload at load time (the layer Godot's ResourceLoader owns too). Without this rule the same extension
# means two things and every suffix-based check gets one of them wrong.
_DERIVED_DIRECTORY = "Derived"

# Composite formats the runtime DOES read, whose internal references no producer can see yet: a prefab/tileset/anim
# document names things through reflection, a .ya.material names textures. The graph cannot lie about these -- it
# simply has no edge to report -- so pruning to the entry file ships a document without the files it names. Keeping
# the entry file's directory is the conservative answer: over-shipping costs bytes, under-shipping ships a broken asset.
# EMPTY on purpose, and kept as one place to look rather than deleted outright: every format the engine reads now
# has a producer, so no package has to keep a directory because a document's internal references were invisible.
# If a future format ships without a producer, it belongs here WITH a reason -- and the count this prints makes the
# over-inclusion visible instead of pretending the closure is complete.
_UNSCANNED_COMPOSITE_SUFFIXES: tuple[str, ...] = ()


def _packing_policy() -> tuple[tuple[str, ...], tuple[str, ...]]:
    """(unreadable, needs_conversion) suffixes, from the engine's registry.

    ya-deps --asset-types prints the same list that decides how a file loads, so the packer stops keeping a second
    opinion about what .glb means. When the tool is missing the built-in copy answers and says so: a silent fallback
    is how the two copies drift into "cook writes something the packager refuses".
    """
    import json as json_module
    import subprocess

    tool = next((path for path in sorted(WORKSPACE_ROOT.glob("build/*/*/*/ya-deps")) if path.is_file()), None)
    if tool is not None:
        try:
            # The tool links the Vulkan loader, so it needs the same checkout environment a build gets;
            # without it the child dies before printing and the packer would fall back silently.
            result = launch.run([str(tool), "--asset-types"], text=True, capture_output=True, check=True,
                                env=workspace.child_env())
            document = json_module.loads(result.stdout)
            unreadable: list[str] = []
            needs_conversion: list[str] = []
            for asset_type in document.get("types", []):
                for rule in asset_type.get("suffixes", []):
                    if rule.get("packing") == "unreadable":
                        unreadable.append(rule["suffix"])
                    elif rule.get("packing") == "needs_conversion":
                        needs_conversion.append(rule["suffix"])
            return tuple(sorted(set(unreadable))), tuple(sorted(set(needs_conversion)))
        except (subprocess.CalledProcessError, ValueError, OSError) as error:
            print(f"[package] warning: could not read the asset type table ({error}); using the built-in copy")
    else:
        print("[package] warning: ya-deps is not built, so the packing policy comes from this script's copy")
    return _FALLBACK_UNREADABLE_SUFFIXES, _FALLBACK_NEEDS_CONVERSION_SUFFIXES


def _unreadable_model_references(paths: set[str], suffixes: tuple[str, ...] | None = None) -> list[str]:
    """Declared references this build cannot read at all, in a stable order.

    Called on the CLOSURE (what the content says it references), not on the file tree: a source model sitting in a
    folder nobody references is not a packaging problem, while one the content names is a project that has not been
    converted yet -- and shipping it silently is what makes "the model is missing" surface at runtime instead.
    """
    unreadable, _ = _packing_policy() if suffixes is None else (suffixes, ())
    return sorted(path for path in paths if path.endswith(unreadable))


def _gltf_needing_conversion(paths: set[str], suffixes: tuple[str, ...] | None = None) -> list[str]:
    """References that are readable in principle but whose internal edges the graph cannot see yet."""
    _, needs_conversion = _packing_policy() if suffixes is None else ((), suffixes)
    return sorted(path for path in paths if path.endswith(needs_conversion))


def _derived_references(paths: set[str]) -> list[str]:
    """References that point into the import cache instead of the source it came from."""
    prefix = _DERIVED_DIRECTORY + "/"
    return sorted(path for path in paths if path.startswith(prefix))


def _dependency_closure_paths(project: ProjectDescriptor) -> set[str] | None:
    """Workspace-relative files the project's content actually references, from the ENGINE's own graph.

    Runs ya-deps (the offline tool that walks scene/yaui/lua through the reflection registry) and turns its
    canonical asset paths into the workspace-relative spelling the copy/prune code already speaks. None means
    "the graph could not be produced" -- the caller then keeps every file rather than shipping a package that
    was pruned against nothing.
    """
    import subprocess
    import tempfile

    tool = next((path for path in sorted(WORKSPACE_ROOT.glob("build/*/*/*/ya-deps")) if path.is_file()), None)
    if tool is None:
        print("[package] ya-deps is not built, so the web package keeps the complete content tree")
        print("[package]   build it with: uv run --python 3.12 python Script/agent/ya_build.py ya-deps")
        return None

    project_root = project.source_path.parent
    with tempfile.NamedTemporaryFile("r", suffix=".json", delete=False) as handle:
        json_path = Path(handle.name)
    try:
        # The tool links the engine, which links Vulkan: a host that has not sourced the SDK cannot run it, and
        # "dyld: Library not loaded" would surface as "the graph is unavailable" -- a silent fallback. Give the
        # child the SDK's library directory explicitly instead of depending on the caller's shell.
        environment = dict(os.environ)
        sdk = vulkan_sdk.selected()
        if sdk is not None and sdk.lib.is_dir():
            existing = environment.get("DYLD_LIBRARY_PATH", "")
            environment["DYLD_LIBRARY_PATH"] = str(sdk.lib) + (
                os.pathsep + existing if existing else "")
        command = [str(tool), "--project-root", str(project_root),
                   "--engine-root", str(WORKSPACE_ROOT / "Engine"),
                   "--json", str(json_path)]
        # A project that names its start scenes gets a closure rooted at exactly those; one that does not gets
        # every scene in the tree, which is the safe default (a scene nobody starts from costs bytes, not bugs).
        for scene in project.packaged_scenes:
            command.extend(["--root", scene])
        result = launch.probe(command, capture_output=True, text=True, env=environment)
        # The temp file always exists (NamedTemporaryFile created it), so the answer to "did the tool run" is the
        # exit code and the content, never the file's presence -- an empty file parsed as JSON would report a
        # confusing decode error instead of "the tool could not start".
        written = json_path.stat().st_size if json_path.is_file() else 0
        if result.returncode not in (0, 2) or written == 0:
            print(f"[package] ya-deps produced no graph (exit {result.returncode}); keeping the complete tree")
            print(f"[package]   {result.stderr.strip()[:400]}")
            return None
        graph = json.loads(json_path.read_text(encoding="utf-8"))
    finally:
        json_path.unlink(missing_ok=True)

    project_prefix = project_root.resolve().relative_to(WORKSPACE_ROOT.resolve()).as_posix()
    wanted: set[str] = set()
    for asset in graph.get("closure", []):
        if asset.startswith("Engine:"):
            wanted.add("Engine/" + asset[len("Engine:"):])
        else:
            wanted.add(f"{project_prefix}/{asset}")

    declared_writes = tuple(prefix.replace("\\", "/") for prefix in project.runtime_writes)
    for entry in graph.get("missing", []):
        # A declared reference with no file is the graph telling us something is wrong with the CONTENT, not
        # with the scanner. It either gets fixed or declared by the project as a runtime write -- and only the
        # declaration makes it quiet, because an undeclared missing asset is exactly the bug worth stopping for.
        asset = entry.split(" -> ", 1)[-1]
        if any(asset.startswith(prefix) for prefix in declared_writes):
            print(f"[package] runtime write (declared, not packaged): {asset}")
            continue
        print(f"[package] warning: referenced but absent: {entry}")
    for diagnostic in graph.get("diagnostics", []):
        print(f"[package] note: {diagnostic}")
    print(f"[package] dependency graph: {len(closure := graph.get('closure', []))} asset(s) in the closure")
    return wanted


def _web_prune_allow_set(project: ProjectDescriptor) -> set[str] | None:
    """The allow set a web package prunes by.

    Union of two independent answers, because either one alone is a known lie: the ENGINE's dependency graph
    (declared edges, no run required) and the traced reads of an actual run (covers what declarations cannot
    express -- runtime-built paths). Infrastructure that the resource layer reads below the trace hooks is
    added by _referenced_workspace_paths. None means neither answer exists, and the package keeps everything.
    """
    # What a run happens to open is not an input to what ships: the graph decides, and the runtime now REFUSES to
    # read a file the package does not list -- so a missed reference fails at the point of use, with its name,
    # instead of needing a traced run to be observed.
    extras = _referenced_workspace_paths(project)
    closure = _dependency_closure_paths(project)
    if closure is not None:
        def fail(headline: str, entries: list[str], advice: str) -> None:
            listed = "\n  ".join(entries[:20])
            more = "" if len(entries) <= 20 else f"\n  ... and {len(entries) - 20} more"
            raise SystemExit(f"[package] {headline}:\n  {listed}{more}\n[package] {advice}")

        cached = _derived_references(closure)
        if cached:
            # Identity is the SOURCE asset; the cache is an implementation detail of the loader. A scene that names
            # Derived/ pins a content hash into authored data: recooking invalidates the reference, and a fresh
            # checkout has nothing there at all. It also makes "source or payload?" undecidable by extension.
            fail("these references point into the import cache", cached,
                 "reference the source under Content/ instead; the loader resolves it to the derived payload.")
        unreadable_suffixes, conversion_suffixes = _packing_policy()
        unconvertible = _unreadable_model_references(closure, unreadable_suffixes)
        if unconvertible:
            # Fail closed, with the names. These bytes would ship and never be read: the shipped build links the glTF
            # reader only, so the model has to reach the package as a .glb or not at all.
            fail("these references are SOURCE models this build cannot read", unconvertible,
                 "a package must carry the derived form (cook writes .glb), or the project must stop referencing the "
                 "source; shipping them would mean packaging a model the runtime can never open.")
        unconverted = _gltf_needing_conversion(closure, conversion_suffixes)
        if unconverted:
            # .gltf is readable, but it names its buffers and images by URI and no producer reports those edges yet:
            # pruning it to itself ships geometry pointing at files that were dropped.
            fail("these references are .gltf (or its .bin) with internal references the graph cannot see", unconverted,
                 "cook them to a self-contained .glb; a .gltf in a package would ship without the buffers it names.")
    if closure is None:
        # No graph means no statement about what is referenced, so the only safe answer is "keep everything" --
        # WHETHER OR NOT a trace was supplied. Returning the trace-derived extras here made handing in an extra
        # input change what ships (41 entries pruned instead of none) and could turn a packaging that succeeded
        # into one that failed its own audit. The trace audits; it never authorises pruning.
        return None
    return extras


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
                                   thirdparty_allow: set[str] | None = None) -> None:
    if ENGINE_CONTENT_DIR.exists():
        _copy_tree_to(ENGINE_CONTENT_DIR, package_root / "Engine" / "Content")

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


def _copy_project_bundle(project: ProjectDescriptor, include_editor: bool, package_root: Path) -> tuple[Path, list[ModuleManifest]]:
    project_package_dir = _project_package_dir(package_root, project)
    _write_json(project_package_dir / project.source_path.name, _rewrite_project_descriptor_for_package(project))

    if project.content_dir.exists():
        _copy_tree_to(project.content_dir, project_package_dir / "Content")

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
        mount, _, rest = value.partition(":")
        owning_tree = _owning_tree(package_root, json_path)
        mount_roots = {
            "Engine": package_root / "Engine",
            "GameRoot": owning_tree,
            "Content": owning_tree / "Content",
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
