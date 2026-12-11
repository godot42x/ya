#!/usr/bin/env python3
"""The automation-method catalog is a mirror of the engine's method table, so it gets checked against it.

`.agents/skills/visual-verification/references/automation-methods.md` exists because the engine publishes
no native-method listing: MCP's `tools/list` carries only script commands, so the only way to learn what
`./ya control call --method` accepts was to read AppAutomationControlService.cpp -- four times in one
verification pass. Writing the list down trades that reading for a document the source can outgrow.
Rename a handler, delete a method, rename a `debug.*` key, and the document keeps answering with
yesterday's names. A catalog that is wrong is worse than no catalog, because it is believed.

Both directions are judged, because both rot without a sound:

    documented -> registered    a reader follows a name that no longer exists
    registered -> documented    a method exists and the reader never learns of it

Only method names are judged, and only where the document writes one as a name: the first cell of a
markdown table, and bullets inside the fixture section. The surrounding prose is free to say anything,
so explaining a method does not require registering it.

Run: uv run --python 3.12 python -m ya_tools.checks.check_agent_symbol_refs
Exit 0 when the catalog matches the source, 1 otherwise.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT

CATALOG = ".agents/skills/visual-verification/references/automation-methods.md"

#: Where the native method table is declared. One registration site, one file.
METHOD_SOURCE = ("Engine/Source/Applications/GameRuntime/Automation/AppAutomationControlService.cpp",)

#: Where `debug.*` option keys are spelled. They are literals in the sections that read them, so a
#: rename shows up here long before anything documents it.
DEBUG_SOURCE_ROOTS = ("Engine/Source",)

REGISTERED = re.compile(r'_methods\.add\("([A-Za-z0-9_]+)"')
TABLE_NAME = re.compile(r"^\|\s*`([a-z][A-Za-z0-9_]*)`\s*\|")
BULLET_NAME = re.compile(r"^- `([a-z][A-Za-z0-9_]*)`")
SECTION = re.compile(r"^##\s+(.*)$")
DEBUG_LITERAL = re.compile(r'"(debug\.[A-Za-z0-9_.]+)"')
DEBUG_DOCUMENTED = re.compile(r"`(debug\.[A-Za-z0-9_.]+)`")

#: A bullet names a method only in a section about the fixtures; elsewhere bullets are prose.
NAME_BEARING_SECTION = ("夹具",)
#: Strings the documents quote verbatim from a source file. A reworded refusal is worse than a missing
#: one: an agent greps for the phrase, does not find it, and concludes the refusal never happens.
PINNED_PHRASES = {
    "is out of date with this build": "Script/ya_cli/control.py",
}

#: The documents that quote them. Scanned for the phrase; the phrase itself is judged against source.
PINNED_DOCUMENTS = (
    ".agents/skills/ya-build/references/troubleshooting.md",
    ".agents/skills/ya-build/SKILL.md",
)


def registered_methods(sources: dict[str, str]) -> set[str]:
    names: set[str] = set()
    for text in sources.values():
        names.update(REGISTERED.findall(text))
    return names


def documented_methods(text: str) -> tuple[dict[str, int], list[str]]:
    """name -> first line that writes it, and the order the document reads in."""
    first_line: dict[str, int] = {}
    order: list[str] = []
    section = ""

    def note(name: str, line_number: int) -> None:
        if name not in first_line:
            first_line[name] = line_number
            order.append(name)

    for number, line in enumerate(text.splitlines(), start=1):
        heading = SECTION.match(line)
        if heading:
            section = heading.group(1)
            continue
        row = TABLE_NAME.match(line)
        if row:
            note(row.group(1), number)
            continue
        if any(word in section for word in NAME_BEARING_SECTION):
            bullet = BULLET_NAME.match(line)
            if bullet:
                note(bullet.group(1), number)
    return first_line, order


def documented_debug_keys(text: str) -> dict[str, int]:
    keys: dict[str, int] = {}
    for number, line in enumerate(text.splitlines(), start=1):
        for key in DEBUG_DOCUMENTED.findall(line):
            keys.setdefault(key, number)
    return keys


def debug_literals() -> set[str]:
    keys: set[str] = set()
    files = [path for root in DEBUG_SOURCE_ROOTS for path in (REPO / root).glob("**/*.cpp")]
    for path in files:
        if path.name == "AppAutomationControlService.cpp":
            continue
        keys.update(DEBUG_LITERAL.findall(path.read_text(errors="ignore")))
    return keys


def pinned_findings(documents: dict[str, str], files: dict[str, str]) -> list[str]:
    """A quoted phrase must still be in the file it claims to quote."""
    findings: list[str] = []
    for phrase, origin in PINNED_PHRASES.items():
        # Prose wraps: a quoted message can be split across two lines by an editor, and a
        # phrase check that only works on one physical line reports "not quoted" for a
        # document that quotes it. Compare flattened text on both sides.
        quoting = [path for path, text in documents.items() if phrase in " ".join(text.split())]
        if not quoting:
            continue
        if phrase in " ".join(files.get(origin, "").split()):
            continue
        findings.append(
            "AGENT-REF " + ", ".join(quoting) + ": quotes \"" + phrase + "\" but " + origin
            + " no longer contains it -- write the message the tool prints now")
    return findings


def compare(document: str, catalog_text: str, sources: dict[str, str], keys: set[str]) -> list[str]:
    """The whole judgement, separated from the filesystem so the self-test can drive it."""
    findings: list[str] = []
    documented, _ = documented_methods(catalog_text)
    registered = registered_methods(sources)

    for name, line in documented.items():
        if name not in registered:
            findings.append(
                f"AGENT-REF {document}:{line}: `{name}` is documented but not registered in "
                f"{METHOD_SOURCE[0]} -- renamed, removed, or the document invented it")

    for name in sorted(registered - set(documented)):
        findings.append(
            f"AGENT-REF {document}: `{name}` is registered but not in the catalog -- add it, or a "
            f"reader will not know it exists")

    if keys:
        for key, line in documented_debug_keys(catalog_text).items():
            if key not in keys:
                findings.append(
                    f"AGENT-REF {document}:{line}: `{key}` is documented but no source literal "
                    f"spells it -- the option was renamed or dropped")
    return findings


def _self_test() -> int:
    """Both directions must be able to go red, or the green means nothing."""
    source = {
        "a.cpp": '_methods.add("ping", f);\n_methods.add("capture_screenshot", g);\n',
    }
    catalog = (
        "| `ping` | 无 |\n"
        "| `capture_screenshot` | ... |\n"
    )
    keys = {"debug.normals.enabled"}

    green = compare("doc.md", catalog + "\n`debug.normals.enabled`\n", source, keys)
    if green:
        print("self-test: known-good pair reported " + repr(green))
        return 1

    renamed = compare("doc.md", catalog.replace("capture_screenshot", "capture_shot"), source, keys)
    if not any("capture_shot" in finding for finding in renamed):
        print("self-test: a documented name the source lacks did not go red")
        return 1

    missing = compare("doc.md", "| `ping` | 无 |\n", source, keys)
    if not any("capture_screenshot" in finding and "not in the catalog" in finding for finding in missing):
        print("self-test: a registered method the catalog omits did not go red")
        return 1

    stale_key = compare("doc.md", catalog + "\n`debug.normals.length`\n", source, keys)
    if not any("debug.normals.length" in finding for finding in stale_key):
        print("self-test: a documented debug key the source lacks did not go red")
        return 1

    origin = PINNED_PHRASES["is out of date with this build"]
    reworded = pinned_findings({"doc.md": "control: x is out of date with this build"},
                                {origin: "control: x is behind the build"})
    if not any("is out of date with this build" in finding for finding in reworded):
        print("self-test: a quoted phrase the source reworded did not go red")
        return 1
    kept = pinned_findings({"doc.md": "control: x is out of date with this build"},
                           {origin: "control: x is out of date with this build (a, b)"})
    if kept:
        print("self-test: a phrase the source still contains was reported " + repr(kept))
        return 1

    print("self-test: ok (green on a matching pair, red on a renamed method, an omitted method, "
          "a dropped debug key, and a reworded refusal)")
    return 0


def main() -> int:
    if "--self-test" in sys.argv:
        return _self_test()

    catalog_path = REPO / CATALOG
    if not catalog_path.is_file():
        print(f"AGENT-REF {CATALOG}: the catalog is missing")
        return 1

    sources = {path: (REPO / path).read_text(errors="ignore") for path in METHOD_SOURCE}
    findings = compare(CATALOG, catalog_path.read_text(encoding="utf-8"), sources, debug_literals())

    documents = {path: (REPO / path).read_text(errors="ignore") for path in PINNED_DOCUMENTS
                 if (REPO / path).is_file()}
    origins = {path for path in PINNED_PHRASES.values()}
    findings += pinned_findings(documents, {path: (REPO / path).read_text(errors="ignore")
                                             for path in origins if (REPO / path).is_file()})

    for finding in findings:
        print(finding)
    if findings:
        print(f"\n{len(findings)} documented reference(s) disagree with the source; "
              "fix them in the same change that moves the code")
        return 1

    documented, order = documented_methods(catalog_path.read_text(encoding="utf-8"))
    print(f"agent symbol refs: ok ({len(order)} methods, {len(documented_debug_keys(catalog_path.read_text(encoding="utf-8")))} "
          f"debug keys, {len(PINNED_PHRASES)} quoted phrase(s), all present in source)")
    return 0


if __name__ == "__main__":
    sys.exit(main())