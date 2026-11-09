"""`./ya cfg --show`: what this checkout will actually build, and where each value came from.

Where each fact comes from (no second copy of any rule):

  declaration (default / values / description)  the `option(...)` blocks in xmake.lua and
                                                Engine/YA.xmake.lua, read as text.
  ACTIVE configuration                          one read-only XMake probe (`xmake l -c`) that loads
                                                the project config and reports plat / arch / mode plus the
                                                value of each declared option. A cache file chosen by
                                                "newest mtime" is NOT evidence of what this checkout uses:
                                                several platforms can have caches, and only one is active.
  resolved value                                the target's real selected source files, defines and
                                                packages from the same probe. When the evidence for an
                                                option is absent, the answer is `?` -- never a guessed
                                                model, a guessed linkage, or "off" because a define was
                                                not seen.

The report never configures anything: it is read-only by construction (`xmake l -c` loads the cache,
`./ya cfg` is the command that reconfigures).
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

try:  # imported as a package module by the CLI
    from . import WORKSPACE_ROOT
except ImportError:  # direct execution: `python Script/ya_cli/config_report.py --self-test`
    WORKSPACE_ROOT = Path(__file__).resolve().parents[2]


# --------------------------------------------------------------------------------------------------
# Declarations (xmake.lua)
# --------------------------------------------------------------------------------------------------

DECLARATION_FILES = ("xmake.lua", "Engine/YA.xmake.lua")

_OPTION_START = re.compile(r'^\s*option\("([^"]+)"\)\s*$')
_OPTION_END = re.compile(r"^\s*option_end\(\)\s*$")


@dataclass(frozen=True)
class Declared:
    name: str
    default: str
    default_is_literal: bool
    values: tuple[str, ...]
    description: str
    where: str


def _call_arguments(text: str, name: str) -> str | None:
    """The arguments of the first `name(...)` call, paren-balanced: xmake defaults nest calls
    (`set_default(not is_plat("wasm"))`) and a regex cannot see where the call ends."""
    needle = name + "("
    start = text.find(needle)
    if start < 0:
        return None
    index = start + len(needle)
    depth = 1
    while index < len(text) and depth:
        if text[index] == "(":
            depth += 1
        elif text[index] == ")":
            depth -= 1
        index += 1
    return text[start + len(needle):index - 1]


def _render_default(expression: str) -> tuple[str, bool]:
    """The declared default as a reader would type it, plus whether it is a literal.
    A platform-dependent default must not be flattened into a value: `not is_plat("wasm")` is not
    "on", and pretending it were would make a wasm checkout report the desktop answer."""
    text = expression.strip()
    if text in ("true", "false"):
        return ("on" if text == "true" else "off"), True
    if len(text) >= 2 and text[0] == text[-1] == '"':
        return text[1:-1], True
    return text, False


def _option_blocks(text: str) -> list[tuple[str, int, str]]:
    """Option blocks in either xmake spelling: `... option_end()` or the next `option(` closing the
    previous one. Both appear in this repo (xmake 2 and 3 style), and a parser that knows only one
    silently loses options -- which is the exact failure this report exists to prevent."""
    blocks: list[tuple[str, int, str]] = []
    name: str | None = None
    line_number = 0
    body: list[str] = []
    for index, line in enumerate(text.splitlines()):
        start = _OPTION_START.match(line)
        if start:
            if name is not None:
                blocks.append((name, line_number, "\n".join(body)))
            name, line_number, body = start.group(1), index + 1, []
            continue
        if name is None:
            continue
        if _OPTION_END.match(line):
            blocks.append((name, line_number, "\n".join(body)))
            name = None
            continue
        body.append(line)
    if name is not None:
        blocks.append((name, line_number, "\n".join(body)))
    return blocks


def declared_options(root: Path | None = None) -> list[Declared]:
    root = root or WORKSPACE_ROOT
    found: list[Declared] = []
    for relative in DECLARATION_FILES:
        path = root / relative
        if not path.is_file():
            continue
        for name, line_number, body in _option_blocks(path.read_text(encoding="utf-8")):
            default_arguments = _call_arguments(body, "set_default")
            default, literal = _render_default(default_arguments) if default_arguments else ("(undeclared)", True)
            values_arguments = _call_arguments(body, "set_values")
            values = tuple(
                item.strip().strip('"') for item in (values_arguments or "").split(",") if item.strip()
            )
            description_arguments = _call_arguments(body, "set_description")
            description = (description_arguments or "").strip().strip('"')
            found.append(
                Declared(
                    name=name,
                    default=default,
                    default_is_literal=literal,
                    values=values,
                    description=description,
                    where=relative + ":" + str(line_number),
                )
            )
    return found


# --------------------------------------------------------------------------------------------------
# The active project: one read-only XMake probe
# --------------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class TargetFacts:
    defines: tuple[str, ...] = ()
    packages: tuple[str, ...] = ()
    sources: tuple[str, ...] = ()
    in_runtime: bool = False
    """True when ya-runtime links this target (its orderdeps closure): only those count as runtime facts."""


@dataclass(frozen=True)
class ProjectFacts:
    ok: bool = False
    error: str = ""
    plat: str | None = None
    arch: str | None = None
    mode: str | None = None
    options: dict[str, str] = field(default_factory=dict)
    targets: dict[str, TargetFacts] = field(default_factory=dict)

    def define_sites(self, name: str, *, runtime_only: bool = True) -> list[tuple[str, str]]:
        """(target, value) for targets that set this define.

        `runtime_only` (the default) keeps only targets ya-runtime actually links: a define on a test,
        a tool or an optional product says nothing about what the runtime compiles with.
        """
        sites: list[tuple[str, str]] = []
        for target, facts in sorted(self.targets.items()):
            if runtime_only and not facts.in_runtime:
                continue
            for entry in facts.defines:
                if entry == name:
                    sites.append((target, "1"))
                elif entry.startswith(name + "="):
                    sites.append((target, entry.partition("=")[2]))
        return sites

    def resolve_define(self, name: str) -> tuple[str | None, str]:
        """(value, evidence). A conflict inside the runtime closure is NOT a value: two targets are two
        claims and neither wins by alphabetical order. Outside-closure sites are reported, never used.
        """
        inside = self.define_sites(name, runtime_only=True)
        outside = self.define_sites(name, runtime_only=False)
        outside = [site for site in outside if site not in inside]
        values = {value for _, value in inside}
        if len(values) > 1:
            return None, "conflicting values in the runtime closure: " + "; ".join(
                f"{target}={value}" for target, value in inside
            )
        note = ""
        if outside:
            note = "; only outside the runtime closure: " + ", ".join(
                f"{target}={value}" for target, value in outside[:3]
            ) + (f" (+{len(outside) - 3} more)" if len(outside) > 3 else "")
        if not inside:
            return None, "no " + name + " in the runtime closure" + note
        return inside[0][1], name + "=" + inside[0][1] + " in " + ", ".join(
            target for target, _ in inside
        ) + note


PROBE_SOURCE_TARGETS = ("ya-runtime", "ya-foundation-core")
"""(Targets whose SELECTED SOURCE FILES are needed. Defines/packages are collected for every target:
a define set by one module is evidence about that module, and saying which one is more useful than
guessing that the absence on the product target means "off".)"""

_PROBE_LUA = """import("core.project.config")
import("core.project.project")
import("core.base.json")
config.load()
local names = {%(names)s}
local values = {}
for _, name in ipairs(names) do
    local value = config.get(name)
    -- Lua booleans must read as the same words the declarations use, or "true" would be compared
    -- against a declared "on" and reported as a difference that does not exist.
    if type(value) == "boolean" then
        values[name] = value and "on" or "off"
    elseif value ~= nil then
        values[name] = tostring(value)
    end
end
local source_targets = {%(sources)s}
-- The RUNTIME closure: ya-runtime plus everything orderdeps() links into it. A define on a test, a tool
-- or an optional product is not evidence about what the runtime compiles with.
local closure = {}
do
    closure["ya-runtime"] = true
    local runtime = project.target("ya-runtime")
    if runtime ~= nil then
        for _, dep in ipairs(runtime:orderdeps()) do
            closure[dep:name()] = true
        end
    end
end
local targets = {}
-- project.targets() is a MAP keyed by target name (91 entries here), not an array: ipairs() would
-- silently iterate zero targets and every define would look absent.
for target_name, target in pairs(project.targets()) do
    local entry = { defines = target:get("defines") or {}, packages = target:get("packages") or {}, sources = {},
                    inRuntime = closure[target_name] == true }
    if source_targets[target_name] then
        for _, file in ipairs(target:sourcefiles()) do
            local base = path.basename(file)
            local ext = path.extension(file)
            table.insert(entry.sources, ext ~= "" and (base .. "." .. ext) or base)
        end
    end
    targets[target_name] = entry
end
print("__YA_CONFIG_JSON__" .. json.encode({
    ok = true,
    complete = true,
    plat = config.get("plat"),
    arch = config.get("arch"),
    mode = config.get("mode"),
    options = values,
    targets = targets,
}))
"""


def _lua_string(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def probe_project(option_names: list[str], root: Path | None = None) -> ProjectFacts:
    """Ask XMake itself what this checkout is configured with, and what the targets really select.

    `xmake l -c` loads the project config without configuring it. Nothing here writes: the probe only
    reads the cache and the expanded target metadata.
    """
    root = root or WORKSPACE_ROOT
    script = _PROBE_LUA % {
        "names": ", ".join(_lua_string(name) for name in option_names),
        "sources": ", ".join("[" + _lua_string(name) + "] = true" for name in PROBE_SOURCE_TARGETS),
    }
    try:
        # launch-ok: the argv is a multi-KB Lua program, so printing it would bury the report
        # this probe exists to produce -- the report IS its record.
        completed = subprocess.run(
            ["xmake", "l", "-c", script],
            cwd=root,
            text=True,
            capture_output=True,
            timeout=90,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return ProjectFacts(ok=False, error=f"xmake probe failed: {error}")
    marker = "__YA_CONFIG_JSON__"
    for line in reversed((completed.stdout or "").splitlines()):
        if marker in line:
            try:
                document = json.loads(line.split(marker, 1)[1])
            except json.JSONDecodeError as error:
                return ProjectFacts(ok=False, error=f"xmake probe returned unreadable JSON: {error}")
            if completed.returncode != 0:
                tail = (completed.stderr or completed.stdout or "").strip().splitlines()
                return ProjectFacts(
                    ok=False,
                    error=(tail[-1] if tail else "xmake probe failed")
                          + f" (exit {completed.returncode})",
                )
            if not document.get("complete"):
                return ProjectFacts(ok=False, error="xmake probe output ended before its completion marker")
            targets = {
                name: TargetFacts(
                    defines=tuple(str(item) for item in entry.get("defines") or []),
                    packages=tuple(str(item) for item in entry.get("packages") or []),
                    sources=tuple(str(item) for item in entry.get("sources") or []),
                    in_runtime=bool(entry.get("inRuntime")),
                )
                for name, entry in (document.get("targets") or {}).items()
            }
            return ProjectFacts(
                ok=bool(document.get("ok")),
                plat=document.get("plat"),
                arch=document.get("arch"),
                mode=document.get("mode"),
                options={str(k): str(v) for k, v in (document.get("options") or {}).items()},
                targets=targets,
            )
    tail = ((completed.stderr or "") + (completed.stdout or "")).strip().splitlines()
    return ProjectFacts(ok=False, error=tail[-1] if tail else f"xmake probe exited {completed.returncode}")


# --------------------------------------------------------------------------------------------------
# The cache file that belongs to the ACTIVE platform (not the newest one on disk)
# --------------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Cache:
    path: Path | None
    """`.xmake/<plat>/<arch>/xmake.conf` for the platform this checkout is configured for."""

    values: dict[str, str]
    """Overrides actually in effect, from the probe -- never re-read from a mirror file that may be stale."""

    axes: dict[str, str]


def read_cache(facts: ProjectFacts, root: Path | None = None) -> Cache:
    root = root or WORKSPACE_ROOT
    axes: dict[str, str] = {}
    if facts.plat:
        axes["plat"] = facts.plat
    if facts.arch:
        axes["arch"] = facts.arch
    if facts.mode:
        axes["mode"] = facts.mode
    path: Path | None = None
    if facts.plat and facts.arch:
        candidate = root / ".xmake" / facts.plat / facts.arch / "xmake.conf"
        path = candidate if candidate.is_file() else None
    return Cache(path=path, values=dict(facts.options), axes=axes)


# --------------------------------------------------------------------------------------------------
# Build facts (what the product really compiles with)
# --------------------------------------------------------------------------------------------------


def _flag(facts: ProjectFacts, define: str) -> tuple[str, str]:
    value, evidence = facts.resolve_define(define)
    if value is None:
        return "?", evidence
    return ("off" if value == "0" else "on"), evidence


def _word(facts: ProjectFacts, define: str) -> tuple[str, str]:
    value, evidence = facts.resolve_define(define)
    if value is None:
        return "?", evidence
    return value.strip('"'), evidence


def _targets_phrase(facts: ProjectFacts) -> str:
    count = sum(1 for facts_ in facts.targets.values() if facts_.in_runtime)
    return f"{count} runtime targets" if count else "no runtime target"


def _stacktrace_resolved(facts: ProjectFacts, effective: str) -> tuple[str, str]:
    """The model is a build-time FILE selection, so the evidence is the selected source file.
    `auto` is NOT "no boost package -> execinfo": that is a guess about a seam that may not exist."""
    models = {
        "StackTrace.Boost.cpp": "boost",
        "StackTrace.Std.cpp": "std",
        "StackTrace.Execinfo.cpp": "execinfo",
        "StackTrace.Noop.cpp": "noop",
    }
    selected = sorted(
        {
            model
            for file, model in models.items()
            if any(
                source == file
                for target in facts.targets.values()
                if target.in_runtime
                for source in target.sources
            )
        }
    )
    if selected:
        return selected[0], "selected source: StackTrace." + selected[0].capitalize() + ".cpp"
    if effective in models.values():
        return effective, f"option says {effective}; no StackTrace.*.cpp among selected sources yet"
    return "?", "auto unresolved: no StackTrace.*.cpp among selected sources"


def _net_resolved(facts: ProjectFacts, effective: str) -> tuple[str, str]:
    pairs = (("tcp", "YA_NET_HAS_TCP"), ("websocket", "YA_NET_HAS_WEBSOCKET"), ("udp", "YA_NET_HAS_UDP"))
    resolved = {name: facts.resolve_define(define) for name, define in pairs}
    evidence = "; ".join(
        f"{name}: {note}" for name, (value, note) in resolved.items() if value is not None
    )
    unknown = [name for name, (value, _) in resolved.items() if value is None]
    if len(unknown) == len(pairs):
        return "?", "no YA_NET_HAS_* in the runtime closure"
    enabled = [name for name, (value, _) in resolved.items() if value not in (None, "0")]
    if unknown:
        evidence += "; unresolved: " + ", ".join(unknown)
    return ("+".join(enabled) if enabled else "off"), evidence


def _structural(what: str):
    return lambda facts, effective: (f"({what})", "no define by design: " + what)


# Which build fact answers "what did this option resolve to". Explicit on purpose: an option with no
# entry is REPORTED as unmapped, so a new option cannot quietly go unnoticed in this report.
RESOLVERS = {
    "ya_script_doc": lambda facts, effective: _flag(facts, "YA_SCRIPT_DOC_ENABLED"),
    "ya_multithreading": lambda facts, effective: _flag(facts, "YA_ENABLE_MULTITHREADING"),
    "ya_import": lambda facts, effective: _flag(facts, "YA_WITH_MODEL_IMPORT"),
    "ya_texture_transcode": lambda facts, effective: _flag(facts, "YA_WITH_KTX_TRANSCODE"),
    "ya_linkage": lambda facts, effective: (
        ("?", facts.resolve_define("YA_SHARED")[1])
        if facts.resolve_define("YA_SHARED")[0] is None else
        (("monolith", facts.resolve_define("YA_SHARED")[1])
         if facts.resolve_define("YA_SHARED")[0] == "0" else
         ("shared", facts.resolve_define("YA_SHARED")[1]))
    ),
    "ya_capability": lambda facts, effective: _word(facts, "YA_CAPABILITY_TIER"),
    "ya_vulkan": lambda facts, effective: _flag(facts, "YA_HAVE_VULKAN_BACKEND"),
    "ya_opengl": lambda facts, effective: _flag(facts, "YA_HAVE_GL_BACKEND"),
    "ya_net": _net_resolved,
    "ya_stacktrace": _stacktrace_resolved,
    "ya_profile": _structural("chooses targets"),
    "ya_target_type": _structural("chooses targets"),
    "ya_enable_unity-build": _structural("compile grouping"),
}


# --------------------------------------------------------------------------------------------------
# Report
# --------------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Row:
    name: str
    effective: str
    default: str
    default_is_literal: bool
    origin: str
    resolved: str
    evidence: str
    values: tuple[str, ...]
    description: str
    where: str

    @property
    def differs(self) -> bool:
        """A cache value that provably disagrees with the declaration. A non-literal default
        (`not is_plat("wasm")`) cannot be compared as text, so it is reported separately instead of
        being guessed at."""
        return self.default_is_literal and self.effective != self.default

    @property
    def uncomparable(self) -> bool:
        return not self.default_is_literal and self.origin.startswith("cached")

    @property
    def unknown(self) -> bool:
        return self.resolved == "?"


def collect(
    explicit: dict[str, str] | None = None,
    facts: ProjectFacts | None = None,
    root: Path | None = None,
) -> tuple[list[Row], Cache, ProjectFacts]:
    explicit = explicit or {}
    declarations = declared_options(root)
    if facts is None:
        facts = probe_project([declaration.name for declaration in declarations], root)
    cache = read_cache(facts, root)
    rows: list[Row] = []
    for declaration in declarations:
        if declaration.name in explicit:
            effective, origin = explicit[declaration.name], "explicit"
        elif declaration.name in cache.values:
            effective = cache.values[declaration.name]
            if not declaration.default_is_literal:
                origin = "cached (default is an expression)"
            elif effective == declaration.default:
                origin = "default (= cache)"
            else:
                origin = "cached"
        else:
            # No override: the declaration decides. A non-literal default (not is_plat("wasm")) is
            # not a value, so the effective cell says which answer it is -- the expression itself is
            # in the defaults table below, and the resolved column shows what it produced here.
            effective = declaration.default if declaration.default_is_literal else "(platform default)"
            origin = "default"
        resolver = RESOLVERS.get(declaration.name)
        if resolver is None:
            resolved, evidence = "UNMAPPED (add a RESOLVERS entry)", ""
        else:
            resolved, evidence = resolver(facts, effective)
        rows.append(
            Row(
                name=declaration.name,
                effective=effective,
                default=declaration.default,
                default_is_literal=declaration.default_is_literal,
                origin=origin,
                resolved=resolved,
                evidence=evidence,
                values=declaration.values,
                description=declaration.description,
                where=declaration.where,
            )
        )
    return rows, cache, facts


def _table(headers: list[str], body: list[list[str]]) -> str:
    widths = [len(header) for header in headers]
    for line in body:
        for index, cell in enumerate(line):
            widths[index] = max(widths[index], len(cell))
    out = ["  ".join(header.ljust(widths[index]) for index, header in enumerate(headers))]
    out.append("  ".join("-" * width for width in widths))
    for line in body:
        out.append("  ".join(cell.ljust(widths[index]) for index, cell in enumerate(line)))
    return "\n".join(out)


def render(explicit: dict[str, str] | None = None, facts: ProjectFacts | None = None,
           root: Path | None = None) -> str:
    rows, cache, facts = collect(explicit, facts, root)
    root = root or WORKSPACE_ROOT
    lines: list[str] = []

    if cache.path is not None:
        axes = [cache.axes.get(key, "?") for key in ("plat", "arch", "mode")]
        where = "  <- " + str(cache.path.relative_to(root))
    elif facts.ok and facts.plat and facts.arch:
        axes = [facts.plat, facts.arch, facts.mode or "?"]
        where = "  (configured, but no cache file for this platform/arch yet)"
    else:
        axes = ["not configured"]
        where = "  (no active XMake configuration: every value below is the declared default)"
    lines.append("Effective configuration -- what a build from this checkout uses")
    lines.append("  platform/arch/mode: " + "/".join(axes) + where)
    if not facts.ok:
        lines.append("  metadata: UNAVAILABLE -- " + (facts.error or "xmake probe failed") +
                     "; resolved values are '?' instead of a guess")
    declared_in: dict[str, int] = {}
    for row in rows:
        file = row.where.rsplit(":", 1)[0]
        declared_in[file] = declared_in.get(file, 0) + 1
    summary = ", ".join(file + " (" + str(count) + ")" for file, count in declared_in.items())
    runtime_targets = sum(1 for facts_ in facts.targets.values() if facts_.in_runtime)
    lines.append("  declared options: " + str(len(rows)) + " -- " + summary)
    if facts.targets:
        lines.append(
            "  runtime closure: " + str(runtime_targets) + " of " + str(len(facts.targets))
            + " targets (resolved facts come from the closure; the rest are listed as outside evidence)"
        )
    lines.append("")

    lines.append("1) In effect, and where that value came from")
    lines.append(
        _table(
            ["option", "effective", "origin", "resolves to"],
            [[row.name, row.effective, row.origin, row.resolved] for row in rows],
        )
    )
    lines.append("")
    lines.append("   origin: default                  = not in the xmake cache; the declaration decides")
    lines.append("           default (= cache)         = configure wrote it, and it equals the default")
    lines.append("           cached                    = written by an earlier configure, DIFFERENT from the default")
    lines.append("           explicit                  = given on this command line (--config-arg)")
    lines.append("   resolves to: the build fact the option produced, read from the active configuration and the")
    lines.append("           target's real selected sources/defines; ? = no evidence, not a guess")
    lines.append("")

    lines.append("2) Declared defaults and what each option does")
    lines.append(
        _table(
            ["option", "default", "values", "meaning"],
            [
                [
                    row.name,
                    row.default,
                    ",".join(row.values) if row.values else "-",
                    row.description or "(no description in its declaration)",
                ]
                for row in rows
            ],
        )
    )
    lines.append("")

    differing = [row for row in rows if row.differs]
    uncomparable = [row for row in rows if row.uncomparable]
    unknown = [row for row in rows if row.unknown]
    lines.append("3) Cache values that DISAGREE with their default -- the build uses the cached one")
    if not differing:
        lines.append("   (none)")
    for row in differing:
        lines.append("   " + row.name + ": effective=" + row.effective + "  default=" + row.default)
        lines.append("       change the active configuration through ./ya cfg; this report only reads it.")
    for row in uncomparable:
        lines.append("   " + row.name + ": cached=" + row.effective +
                     "  default is an expression (" + row.default + "), so compare that per platform")
    lines.append("")

    lines.append("4) Resolved value whose evidence is missing -- reported as '?', never guessed")
    if not unknown:
        lines.append("   (none)")
    for row in unknown:
        lines.append("   " + row.name + ": " + (row.evidence or "no build fact observed"))
    lines.append("")
    lines.append("Read fresh on every call; this command never changes the checkout. ./ya cfg reconfigures.")
    return "\n".join(lines)


def render_json(explicit: dict[str, str] | None = None, facts: ProjectFacts | None = None,
                root: Path | None = None) -> str:
    rows, cache, facts = collect(explicit, facts, root)
    root = root or WORKSPACE_ROOT
    document = {
        "active": {
            "configured": bool(facts.ok and facts.plat and facts.arch),
            "plat": facts.plat,
            "arch": facts.arch,
            "mode": facts.mode,
            "cache": str(cache.path.relative_to(root)) if cache.path is not None else None,
            "metadataError": "" if facts.ok else (facts.error or "xmake probe failed"),
        },
        "options": [
            {
                "name": row.name,
                "effective": row.effective,
                "default": row.default,
                "defaultIsLiteral": row.default_is_literal,
                "origin": row.origin,
                "resolved": row.resolved,
                "evidence": row.evidence,
                "values": list(row.values),
                "description": row.description,
                "declaredAt": row.where,
            }
            for row in rows
        ],
    }
    return json.dumps(document, indent=2)


# --------------------------------------------------------------------------------------------------
# Self-test: the cases that were wrong before must be provably right now
# --------------------------------------------------------------------------------------------------


def _fixture_root(directory: Path, linked: int) -> Path:
    root = directory / "checkout"
    (root / ".xmake" / "macosx" / "arm64").mkdir(parents=True, exist_ok=True)
    (root / "xmake.lua").write_text(
        'option("ya_linkage")\n    set_default("shared")\n    set_values("shared", "monolith")\n'
        '    set_description("Linkage")\noption_end()\n'
        'option("ya_stacktrace")\n    set_default("auto")\n    set_values("auto", "boost", "std", "execinfo", "noop")\n'
        '    set_description("Stack trace model")\noption_end()\n'
        'option("ya_net")\n    set_default("auto")\n    set_values("auto", "on", "off")\n'
        '    set_description("Network transports")\noption_end()\n'
        'option("ya_vulkan")\n    set_default(true)\n    set_description("Vulkan backend")\noption_end()\n',
        encoding="utf-8",
    )
    (root / "Engine").mkdir(parents=True, exist_ok=True)
    (root / "Engine" / "YA.xmake.lua").write_text("", encoding="utf-8")
    (root / ".xmake" / "macosx" / "arm64" / "xmake.conf").write_text(
        'plat = "macosx"\narch = "arm64"\nmode = "release"\nya_linkage = "monolith"\n', encoding="utf-8"
    )
    (root / ".xmake" / "macosx" / "arm64" / "cache").mkdir(exist_ok=True)
    return root


def run_self_test() -> bool:
    """Fixtures that reproduce every defect this file was fixed for."""
    ok = True

    def check(condition: bool, message: str) -> None:
        nonlocal ok
        print(("  ok   " if condition else "  FAIL ") + message)
        ok = ok and condition

    with tempfile.TemporaryDirectory(prefix="ya-config-report-") as directory:
        root = _fixture_root(Path(directory), 1)

        print("[1] metadata unavailable: no guessed stacktrace model / linkage / net state")
        failed = ProjectFacts(ok=False, error="xmake: no such project")
        text = render(facts=failed, root=root)
        check("metadata: UNAVAILABLE" in text, "report says metadata is unavailable")
        rows, _, _ = collect({}, failed, root)
        resolved = {row.name: row.resolved for row in rows}
        check(resolved["ya_stacktrace"] == "?", f"stacktrace is ? (got {resolved['ya_stacktrace']})")
        check(resolved["ya_linkage"] == "?", f"linkage is ? not monolith (got {resolved['ya_linkage']})")
        check(resolved["ya_net"] == "?", f"net is ? not off (got {resolved['ya_net']})")

        print("[2] auto stacktrace resolves from the SELECTED source, for all four models")
        for model in ("Boost", "Std", "Execinfo", "Noop"):
            facts = ProjectFacts(
                ok=True, plat="macosx", arch="arm64", mode="release",
                targets={"ya-foundation-core": TargetFacts(sources=(f"StackTrace.{model}.cpp",), in_runtime=True)},
            )
            rows, _, _ = collect({}, facts, root)
            row = next(row for row in rows if row.name == "ya_stacktrace")
            check(row.resolved == model.lower(), f"auto -> {model.lower()} from StackTrace.{model}.cpp")
        no_seam = ProjectFacts(ok=True, plat="macosx", arch="arm64", mode="release",
                               targets={"ya-foundation-core": TargetFacts(sources=("Log.cpp",), in_runtime=True)})
        rows, _, _ = collect({}, no_seam, root)
        check(next(row for row in rows if row.name == "ya_stacktrace").resolved == "?",
              "no StackTrace.*.cpp -> ? (not execinfo)")

        print("[3] empty overrides must not fall back to the stale mirror file")
        clean = ProjectFacts(ok=True, plat="macosx", arch="arm64", mode="release", options={})
        rows, cache, _ = collect({}, clean, root)
        row = next(row for row in rows if row.name == "ya_linkage")
        check(row.effective == "shared", "effective is the declaration default, not xmake.conf's monolith")
        check(row.origin == "default", f"origin is default (got {row.origin})")
        check(cache.values == {}, "cache values come from the probe, not from the mirror text")

        print("[4] two platform caches: the ACTIVE one wins, not the newest mtime")
        linux = root / ".xmake" / "linux" / "x86_64"
        linux.mkdir(parents=True, exist_ok=True)
        (linux / "xmake.conf").write_text('plat = "linux"\narch = "x86_64"\n', encoding="utf-8")
        active = ProjectFacts(ok=True, plat="macosx", arch="arm64", mode="release", options={"ya_linkage": "monolith"})
        _, cache, _ = collect({}, active, root)
        check(cache.path is not None and cache.path.parent.parent.name == "macosx",
              f"picked the active platform cache (got {cache.path})")
        check(cache.values.get("ya_linkage") == "monolith", "the active platform's override is used")

        print("[5] a flag on a target ya-runtime does not link is not a runtime fact")
        outside = ProjectFacts(
            ok=True, plat="macosx", arch="arm64", mode="release",
            targets={
                "ya-runtime": TargetFacts(in_runtime=True),
                "some-tool": TargetFacts(defines=("YA_HAVE_VULKAN_BACKEND=1",), in_runtime=False),
            },
        )
        rows, _, _ = collect({}, outside, root)
        row = next(row for row in rows if row.name == "ya_vulkan")
        check(row.resolved != "on", f"outside-closure flag does not report on (got {row.resolved})")
        check("outside the runtime closure" in row.evidence,
              f"evidence names the outside-closure site (got {row.evidence})")

        print("[6] conflicting values inside the runtime closure resolve to ? and name both")
        conflict = ProjectFacts(
            ok=True, plat="macosx", arch="arm64", mode="release",
            targets={
                "ya-runtime": TargetFacts(defines=("YA_HAVE_VULKAN_BACKEND=1",), in_runtime=True),
                "ya-foundation-core": TargetFacts(defines=("YA_HAVE_VULKAN_BACKEND=0",), in_runtime=True),
            },
        )
        rows, _, _ = collect({}, conflict, root)
        row = next(row for row in rows if row.name == "ya_vulkan")
        check(row.resolved == "?", f"conflict is ? (got {row.resolved})")
        check("ya-runtime=1" in row.evidence and "ya-foundation-core=0" in row.evidence,
              f"evidence lists both claims (got {row.evidence})")

    print("self-test: " + ("PASS" if ok else "FAIL"))
    return ok


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(0 if run_self_test() else 1)
    print(render())
