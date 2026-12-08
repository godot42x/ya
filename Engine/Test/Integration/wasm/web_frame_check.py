#!/usr/bin/env python3
"""Link an engine program for wasm and prove a WebGL2 frame came out of it.

Why this exists: compile_probe.py --gate answers "does this source compile for wasm" by sweeping
translation units with em++ against the HOST compile database. That is a claim about compilation --
not about linking, and not about a frame. A tree whose every TU compiles can still fail to link (a
missing archive, an unresolved symbol) and can still come up with no GL context at all. GL-09's first
acceptance goal is the other half of that sentence: an existing engine target, actually linked by
em++ into a .wasm, actually presenting a frame in a WebGL2 context.

What it drives, and why none of it is new:
  * Engine/Programs/GLSmoke (target ya-gl-smoke) is the smallest program that reaches the backend
    through the public RHI seam: window -> device -> swapchain -> pipeline -> draw -> present. It
    holds no GL headers and no window-system state, so it is a driver for the seam rather than a
    second renderer.
  * Engine/Test/Integration/web/browser_harness.mjs serves the link output, drives headless Chrome over
    CDP, reads the page's own console, and asserts canvas pixels out of the screenshot it took.
  * this file is the one command that puts them in order and applies the assertions that separate
    "a frame happened" from "a canvas exists".

FRESHNESS COMES FROM THE BUILD PROOF, NOT FROM MTIMES
-----------------------------------------------------
Script/ya_tools/build/proof.py records, per build root and active config, the content digest of the
conservative input superset, the generated outputs, and the content hash of every artifact in that
root's whole closure -- written only when the build succeeded and its inputs did not move under it.
This check reads those proofs exactly the way Engine/Test/Integration/capability_gate.py does, through the same
module (imported, never reimplemented):

  * proof ok -> the last successful build of this root is attested for THIS config, on THESE inputs,
                with THESE artefacts (bundle included). No rebuild: a no-op run is the normal case for
                a gate, and forcing a relink every time would measure the linker instead of the tree.
  * no proof, or the inputs moved since the last one -> ONE bake plus ONE build through
                Script/agent/ya_build.py, then re-read the graph and re-verify against the fresh
                proof. That is the legitimate repair: there is no attestation for this tree yet.
  * a proof exists but its artefacts are gone or differ -> exit STALE naming the status. This is NOT
                healed by rebuilding here, deliberately: the build wrapper attests the bytes it finds
                after an up-to-date build, so a rebuild would bless them and the gate would be green
                on artefacts nobody's build produced. The message says to rebuild the root and run
                again, which makes the repair an explicit act rather than a silent one.
  * still not ok after the repair -> exit STALE, naming the status. "Nobody built this since the
                inputs moved" is not the same finding as "the engine refused" and must not share its
                exit code.

The served artefact set is a BUNDLE and the proof attests all of it. A wasm link writes the .html
page, the .js loader and the .wasm code; targetfile names one of the three. The bundle model lives in
ya_tools/build/proof.py (required_side_products + the per-artifact bundle fingerprint), so this check
has NO freshness rule of its own -- no mtime window, no digest cache, no side file. It asks the proof
and reports what the proof recorded.

WHAT THIS CHECK DOES NOT OWN
----------------------------
The emsdk/toolchain discovery and the configure snapshot/restore used to live HERE, and the shipped
`./ya package --platform web` imported them from this file -- a product path depending on a
verifier. They now live in Script/ya_tools/build/wasm.py and this check consumes them like the CLI
does. What stays here is what is genuinely about verifying: the harness, the browser lookup, the
exit-code taxonomy and the frame assertions above.

THE FRAME ASSERTIONS, each one a way the run could otherwise be a lie:
  1. the harness exits 0 -- the engine's own marker was printed, and the canvas held the colour the
     program asked for at its centre AND three corners (a centre-only probe passes for one pixel);
  2. the context really is WebGL2 (the device line names "WebGL 2.0"). The linker asks for
     MIN/MAX_WEBGL_VERSION=2; this is the check that it took, because a WebGL1 context would come up
     and then silently fail every ES3 entry point;
  3. a draw was ISSUED, not merely recorded -- "draw census: recorded N issued M refused K" with
     M >= 1 and K == 0. A refused draw over a cleared canvas looks exactly like a working frame in a
     screenshot, which is the shape this gate exists to refuse;
  4. the colour the pixel assertion used is the colour the program PRINTED, so changing the program's
     colour cannot leave this gate asserting yesterday's number;
  5. every file the harness serves -- page, loader, code -- is one the proof's bundle attests, and
     their sizes are reported, because "wasm is 2.1 MB" is a fact about a file, not about a build.

CONFIGURE: BORROWED AND GIVEN BACK EXACTLY
------------------------------------------
--configure switches this checkout to wasm for the run. Before it does, it copies XMake's OWN state
directory (.xmake/**) and compile_commands.json into memory -- no second schema, no rewritten option
list -- and on the way out it puts those bytes back and re-reads the tree to confirm. The restore is
attempted from a finally block, so it also runs when the configure, the bake, the build or the browser
step fails, and a FAILED restore makes the whole run non-zero and suppresses the success report: a run
that leaves the checkout on the wasm configure is not a passing run, whatever the frame looked like.
A checkout with no configure at all is refused before anything is touched (run ./ya cfg first) --
this check can only give back a configure it found.

Usage:
    uv run --python 3.12 python Engine/Test/Integration/wasm/web_frame_check.py
    uv run --python 3.12 python Engine/Test/Integration/wasm/web_frame_check.py --configure
    uv run --python 3.12 python Engine/Test/Integration/wasm/web_frame_check.py --out build/web-check/run1

Exit codes, stable so a caller can tell the classes apart:
    0  a frame was produced, every assertion held, and the checkout is as it was found
    1  environment not ready (emsdk, node, a browser, a wasm configure) -- nothing was measured
    2  infrastructure failed: the build could not run, or the configure could NOT be put back
    3  the engine refused: link failure, missing marker, no WebGL2, no issued draw, pixel mismatch
    4  stale: no proof of a successful build for these inputs, and the one rebuild did not produce one
"""

from __future__ import annotations

import argparse
import datetime
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path, PurePosixPath

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
HARNESS = REPO / "Engine" / "Test" / "Integration" / "web" / "browser_harness.mjs"
XMAKE_STATE = REPO / ".xmake"

# The production build package: proof, the wasm toolchain and the configure state. This script is a
# CONSUMER of all three, like ./ya is -- never the owner.
SCRIPT_DIR = REPO / "Script"
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.build import proof, wasm  # noqa: E402  (after sys.path: a script, not a package)

EXIT_OK = 0
EXIT_ENVIRONMENT = 1
EXIT_INFRASTRUCTURE = 2
EXIT_ENGINE_REFUSED = 3
EXIT_STALE = 4

# Statuses a rebuild can legitimately repair. These mean "this tree has no attestation for what it
# is" -- nothing was built yet, the inputs moved, or the recorded output is GONE (a build recreates a
# missing file, that is what a build is for). "artifact-changed" is deliberately NOT here: bytes that
# differ from the proof of their own build are evidence that something outside the build wrote them,
# and rebuilding here would attest them instead of objecting to them.
REPAIRABLE = ("no-proof", "inputs-changed", "artifact-missing")

# One row per program this check can verify. Two shapes:
#   * "colour":  a frame that is ONE colour, asserted at the centre and three corners (--expect-centre).
#   * "points":  a frame that draws REGIONS, asserted at named canvas pixels (--expect-point), each with the
#                colour that region's own texture carries.
# Either way the row is a copy of what the program states, and the page is cross-checked against it after the
# run: a scene change cannot leave the check probing yesterday's layout or colour.
PROGRAMS = {
    "ya-gl-smoke": {
        "entry": "ya-gl-smoke.html",
        "marker": "[gl-smoke] ready",
        "colour": (51, 153, 204),
        "source": "Engine/Programs/GLSmoke/Source/Entry.cpp (colorData 0.20 0.60 0.80)",
    },
    # Regions placed LATERALLY asymmetric on purpose (left band, right band, background in the gutters between
    # and beside them) and deliberately VERTICALLY INVARIANT: both bands span the full height, so a vertical
    # mirror cannot move a probe. This program draws straight into the drawable instead of composing through the
    # presentation image, so its row order is the drawable's, not the engine's -- asserting a vertical direction
    # here would encode that bypass. A wrong texture, a lost page, a dropped batch or a horizontal transposition
    # still moves a probe onto the wrong colour.
    "ya-render-2d-smoke": {
        "entry": "ya-render-2d-smoke.html",
        "marker": "[web-2d] steady",
        "points": [
            (2, 2, (0, 64, 96)),          # background, left gutter
            (160, 180, (255, 0, 255)),    # panel band middle, after the mid-run update
            (480, 180, (40, 220, 255)),   # plain band middle, after its update
            (320, 7, (0, 64, 96)),        # background, the gutter between the two bands
        ],
        "probesLine": r"\[web-2d\] probes: bg (\d+),(\d+) \| panel (\d+),(\d+) \| plain (\d+),(\d+) "
                      r"\| bg2 (\d+),(\d+)",
        "coloursLine": r"\[web-2d\] probe colours: panel (\d+),(\d+),(\d+) plain (\d+),(\d+),(\d+) "
                       r"bg (\d+),(\d+),(\d+)",
        "glyphLine": r"\[web-2d\] list: .*glyphVertices (\d+)",
        "batchLine": r"\[web-2d\] draw batches=(\d+) .*pages=(\d+)",
        "source": "Engine/Programs/Render2DSmoke/Source/Entry.cpp (region colours + asymmetric layout)",
    },
}

CHROME_CANDIDATES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Chromium.app/Contents/MacOS/Chromium",
    "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
    "/usr/bin/google-chrome",
    "/usr/bin/chromium",
    "/usr/bin/chromium-browser",
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
]


class NotReady(Exception):
    """The environment cannot run the check. Nothing was measured."""


class InfraFailed(Exception):
    """The build machinery or the configure restore failed. Not a finding about the engine."""


class EngineRefused(Exception):
    """The link, the frame or the pixels refused. The message names the finding."""


class Stale(Exception):
    """No proof that a successful build produced the artefacts being served."""


def say(line: str = "") -> None:
    print(line, flush=True)


def run(command: list[str], what: str, env: dict[str, str], cwd: Path = REPO,
        failure=InfraFailed) -> float:
    """Run a command, letting its output through, and return its wall time in seconds.

    the failure class is the caller's: a configure that cannot resolve a package is the environment,
    while a bake or a link that returns non-zero means this tree no longer compiles -- a finding
    about the code, not about the machine.
    """
    launch.announce(command)
    started = time.monotonic()
    result = launch.run(command, cwd=str(cwd), env=env)
    elapsed = time.monotonic() - started
    if result.returncode != 0:
        raise failure(what + " failed with exit " + str(result.returncode) + ": "
                      + " ".join(command))
    return elapsed


def first_line(text: str) -> str:
    stripped = text.strip()
    return stripped.splitlines()[0].strip() if stripped else ""


def tool_versions(env: dict[str, str], emxx: Path, chrome: Path) -> dict[str, str]:
    """Exact versions, because a wasm size or a context string means nothing without them."""
    versions = {}
    for name, command in (
        ("emcc", [str(emxx), "--version"]),
        ("node", [shutil.which("node") or "node", "--version"]),
        ("chrome", [str(chrome), "--version"]),
    ):
        try:
            result = launch.run(command, capture_output=True, text=True, env=env, timeout=60)
            versions[name] = first_line(result.stdout or result.stderr)
        except (OSError, subprocess.SubprocessError) as error:
            raise NotReady(name + " could not report its version: " + str(error)) from error
    return versions


def toolchain(call):
    """Run one build-package toolchain query, reporting its refusal as "environment not ready".

    The distinction matters to the callers of this script: an unusable toolchain measured nothing, so
    it must not share an exit code with "the link or the frame refused".
    """
    try:
        return call()
    except wasm.ToolchainError as error:
        raise NotReady(str(error)) from error


def find_chrome(explicit: str | None = None) -> Path:
    if explicit:
        path = Path(explicit)
        if path.is_file():
            return path
        raise NotReady("--chrome does not name a file: " + explicit)
    for name in ("chrome", "chromium", "msedge"):
        found = shutil.which(name)
        if found is not None:
            return Path(found)
    for candidate in CHROME_CANDIDATES:
        if Path(candidate).is_file():
            return Path(candidate)
    raise NotReady("no Chrome/Chromium/Edge found in the standard locations; pass --chrome <path>")




def configure_record() -> dict[str, str]:
    """The configure the last xmake f left behind, or {} when this checkout has none.

    xmake writes it under the HOST plat/arch directory even when the project plat is wasm
    (.xmake/macosx/arm64/xmake.conf with plat = "wasm"), so the newest one is read rather than a path
    this script would have to predict. Reading xmake's record is not a second source of truth: the
    values are the same text xmake itself loads.
    """
    confs = sorted(XMAKE_STATE.glob("*/*/xmake.conf"), key=lambda path: path.stat().st_mtime)
    if not confs:
        return {}
    text = confs[-1].read_text(encoding="utf-8", errors="replace")
    record = {}
    for key in ("plat", "arch", "mode", "host"):
        match = re.search(r'^\s*' + key + r'\s*=\s*"([^"]+)"', text, re.MULTILINE)
        if match:
            record[key] = match.group(1)
    return record


def configure_state() -> wasm.ConfigureState:
    return wasm.ConfigureState(REPO)


def restore_configure(state: dict[str, bytes]) -> None:
    """Put the found configure back and PROVE it took, or refuse to call this run anything.

    The mechanism and its verification live in the build package (the product package path needs
    them too). Only the failure CLASS is decided here: an unrestored checkout is infrastructure,
    never a finding about the engine.
    """
    try:
        configure_state().restore(state)
    except wasm.ConfigureRestoreError as error:
        raise InfraFailed(str(error)) from error


def configure_wasm(env: dict[str, str]) -> None:
    # -P LAST: that is the position the repository's nested-checkout rule records for a configure
    # (see ya-build/references/worktree-first.md). Without it, xmake walks UP from the cwd and a
    # checkout nested inside another project silently configures the outer one.
    run(["xmake", "f", *wasm.CONFIGURE_ARGS, "-P", str(REPO)], "wasm configure", env)


def bake_shaders(env: dict[str, str]) -> float:
    """The pipeline reads BAKED GLSL from the intermediate directory, so it is a build input.

    It is not part of xmake b: ya-shader is its own action, and its output is what the proof calls a
    generated output. It runs only on the rebuild path, because a verified proof already covers it.

    The pin here is the CHILD CWD, not -P, and that is measured rather than preferred: xmake 3.0.8
    parses "-P <dir>" (and "-F <dir>", and "--file=<dir>") as build mode, i.e. it reads "ya-shader"
    as a TARGET name and fails with "Valid target names closest to input". An action has no position
    where -P is accepted, so the project root is the directory this child runs in -- which
    run() always sets to REPO. The compile step is separately pinned by ya_build.py's own -P.
    """
    return run(["xmake", "ya-shader"], "shader bake", env, failure=EngineRefused)


def build(program: str, env: dict[str, str], rebuild: bool = False) -> float:
    """Through ya_build.py, never bare xmake: it takes the machine slot AND writes the build proof.

    rebuild=True is xmake's -r for THIS root. It exists because xmake tracks the targetfile only: a
    side product that went missing does not make the target out of date, so an incremental build
    would leave it missing and then have nothing to attest. A forced relink is the repair, and it is
    the build system's own mechanism rather than a rule invented here.
    """
    arguments = [sys.executable, str(REPO / "Script" / "agent" / "ya_build.py")]
    if rebuild:
        arguments.append("-r")
    arguments.append(program)
    what = ("forced relink of " if rebuild else "build of ") + program
    return run(arguments, what, env, failure=EngineRefused)


def ensure_build_attested(proof, program: str, env: dict[str, str]) -> dict:
    """(re)build at most once until the proof attests this program for the active config."""
    targets, active, error = proof.read_graph(REPO)
    if error:
        raise InfraFailed("cannot read the build graph: " + error + " (is this checkout configured?)")
    status, reason = proof.verify(REPO, targets, active, [program])
    first_status, first_reason = status, reason
    result = {"rebuilt": False, "bakeSeconds": 0.0, "buildSeconds": 0.0,
              "firstStatus": first_status, "firstReason": first_reason}
    if status == "ok":
        say("[web-frame] proof ok: " + program + " is attested for " + str(active.get("plat")) + "/"
            + str(active.get("arch")) + " on these inputs -- no rebuild needed")
    elif status in REPAIRABLE:
        if status == "artifact-missing":
            # A GONE file is not a tree that was never built: xmake only watches the targetfile, so
            # an incremental build leaves a missing side product missing, and the shader bake (an
            # input of the build) is not what would bring it back. Force this root's relink instead.
            say("[web-frame] proof artifact-missing: " + reason + " -- forcing a relink of " + program)
            result["buildSeconds"] = build(program, env, rebuild=True)
        else:
            say("[web-frame] proof " + status + ": " + reason + " -- baking and rebuilding once")
            result["bakeSeconds"] = bake_shaders(env)
            result["buildSeconds"] = build(program, env)
        result["rebuilt"] = True
        # A fresh graph and a fresh proof after the build: signing with the pre-build graph would
        # attest a selection that may no longer be the one that was compiled.
        targets, active, error = proof.read_graph(REPO)
        if error:
            raise InfraFailed("cannot re-read the build graph after the rebuild: " + error)
        status, reason = proof.verify(REPO, targets, active, [program])
    if status != "ok":
        # The pre-repair status is what NAMED the missing file, so it travels with the error: a
        # repair that turns artifact-missing into no-proof must not lose "which member is gone".
        before = ("\n  before the repair: " + first_status + " -- " + first_reason
                  if first_status != status else "")
        if first_status == "artifact-missing" and status == "no-proof":
            advice = ("\n  the build ran but could not attest the output: a required member of the"
                      " bundle is still missing."
                      "\n  Rebuild the root with a forced relink and run this check again:"
                      "\n    Script/agent/ya_build.py -r " + program)
        elif status in REPAIRABLE:
            advice = ""
        else:
            advice = ("\n  the recorded build output is gone or differs from the build that produced"
                      " it, and this check will not rebuild-and-bless it."
                      "\n  Rebuild the root explicitly and run this check again:"
                      "\n    Script/agent/ya_build.py -r " + program)
        raise Stale("no successful build of " + program + " is attested for this tree: " + status
                    + " (" + reason + ")" + before + advice)
    return {"proof": {"status": status, "config": active}, **result}


def artefact_facts(proof, program: str, active: dict[str, str], entry: str) -> dict:
    """The served files, every one of them named by the proof's output bundle.

    No freshness rule here on purpose: whether these bytes are the ones the build produced is the
    proof's question (content fingerprints, schema 2), and a second opinion in this file -- a time
    window, a digest cache, a side record -- would be exactly the parallel authority this gate is
    supposed to have one of.
    """
    root_proof = proof.read_proof(REPO, active, program)
    if root_proof is None:
        raise Stale("the proof for " + program + " vanished between verify and use")
    attested = [item for item in root_proof.get("artifacts", []) if item.get("target") == program]
    if not attested:
        raise Stale("the proof does not attest a link output for " + program)
    link_output = attested[0]["artifact"]
    if PurePosixPath(link_output).name != entry:
        raise Stale("the proof attests " + link_output + " but the harness serves " + entry
                    + ": they are different programs")

    # The served set IS the attested bundle: no ".wasm/.js" list here, because what a link writes
    # beside its targetfile is the proof's answer (required_side_products) and a program that also
    # preloads a .data belongs in the same record when its target declares it.
    bundle = attested[0].get("bundle", [])
    served = [(link_output, attested[0])]
    for item in bundle:
        served.append((item["path"], item))
    directories = {PurePosixPath(relative).parent.as_posix() for relative, _ in served}
    if len(directories) != 1:
        raise Stale("the attested output bundle spans several directories " + str(sorted(directories))
                    + ": the harness serves one directory, so this program's bundle cannot be served "
                    "as one artefact set")
    serve_dir = directories.pop()
    files = {}
    for relative, item in served:
        name = PurePosixPath(relative).name
        files[name] = {"bytes": item["size"], "sha256_16": item["sha256"][:16],
                       "path": relative, "linkOutput": relative == link_output}
    return {"files": files, "linkOutput": link_output, "serveDir": serve_dir}


def read_console(path: Path) -> list[str]:
    """The harness's log, or an infrastructure failure.

    A harness that never started (no browser, node blew up, wrong --dir) writes no log at all. That is
    the environment, and calling it an engine refusal would blame the frame for it.
    """
    if not path.is_file():
        raise InfraFailed("the browser harness wrote no console.log at " + str(path)
                          + ": it did not get as far as running the page")
    return path.read_text(encoding="utf-8", errors="replace").splitlines()


def find_one(lines: list[str], pattern: str, what: str) -> re.Match:
    for line in reversed(lines):
        match = re.search(pattern, line)
        if match:
            return match
    raise EngineRefused("the page never printed " + what + " (pattern " + pattern + ")")


def printed_colour(lines: list[str]) -> tuple[int, int, int] | None:
    """The colour the program says it wrote, from its own log line, or None if it never got there."""
    for line in reversed(lines):
        match = re.search(r"colour block [\d. ]+-> (\d+),(\d+),(\d+)", line)
        if match:
            return tuple(int(match.group(index)) for index in (1, 2, 3))
    return None


def check_page(lines: list[str], program: dict) -> dict:
    """Everything the page itself has to say, asserted rather than printed."""
    context = find_one(lines, r'api "([^"]+)"', "the device API line")
    api = context.group(1)
    if "WebGL 1.0" in api:
        raise EngineRefused('the context came up as WebGL1: api "' + api + '"')
    if "WebGL 2.0" not in api:
        raise EngineRefused('the context is not WebGL2: api "' + api + '" (the link asked for '
                            'MIN/MAX_WEBGL_VERSION=2, so this is a link or a driver finding)')

    # Every census line of the run must show a draw that was issued. A single frame that recorded a
    # draw and refused it is a FAILED run even though the harness marker was printed.
    censuses = [re.search(r"draw census: recorded (\d+) issued (\d+) refused (\d+)", line)
                for line in lines]
    censuses = [match for match in censuses if match]
    if not censuses:
        raise EngineRefused("the page printed no draw census line: there is no evidence a draw "
                            "reached the backend")
    for match in censuses:
        recorded, issued, refused = (int(match.group(index)) for index in (1, 2, 3))
        if recorded < 1 or issued < 1 or refused != 0:
            raise EngineRefused("a recorded draw was not issued (recorded " + str(recorded)
                                + ", issued " + str(issued) + ", refused " + str(refused)
                                + "): the frame is a clear, not a draw")

    # The "presented N frames" line is printed at TEARDOWN, so a program whose marker fires while the canvas
    # is still alive (the 2D scene stops on "steady" on purpose) never reaches it at the stop point. The
    # frames are evidenced by the census lines above instead: one per presented frame. When the line IS there,
    # it is reported.
    presented_frames = None
    for candidate in reversed(lines):
        match = re.search(r"presented (\d+) frames", candidate)
        if match:
            presented_frames = int(match.group(1))
            break
    if presented_frames is not None and presented_frames < 1:
        raise EngineRefused("the present path completed " + str(presented_frames) + " frames")

    page = {
        "api": api,
        "presentedFrames": presented_frames,
        "drawCensus": {"recorded": int(censuses[-1].group(1)),
                       "issued": int(censuses[-1].group(2)),
                       "refused": int(censuses[-1].group(3)),
                       "lines": len(censuses)},
    }
    if "colour" in program:
        program_colour = printed_colour(lines)
        if program_colour is None:
            raise EngineRefused("the page never printed its colour block line: there is no proof the "
                                "shader's uniform data reached the draw")
        if program_colour != tuple(program["colour"]):
            raise EngineRefused("this check asserts " + ",".join(map(str, program["colour"]))
                                + " but the program printed " + ",".join(map(str, program_colour))
                                + " (" + program["source"] + "): update the PROGRAMS row with the program")
        page["colour"] = list(program_colour)
        return page

    # A REGION frame: the program states its own probe geometry and region colours, and this checks that the
    # row above is that statement -- so "the probe is where the scene is" is a fact, not a comment.
    probes = find_one(lines, program["probesLine"], "the probe-geometry line")
    printed_points = [(int(probes.group(1)), int(probes.group(2))),
                      (int(probes.group(3)), int(probes.group(4))),
                      (int(probes.group(5)), int(probes.group(6))),
                      (int(probes.group(7)), int(probes.group(8)))]
    expected_points = [(point[0], point[1]) for point in program["points"]]
    if printed_points != expected_points:
        raise EngineRefused("this check probes " + str(expected_points) + " but the program laid the scene "
                            "out at " + str(printed_points) + " (" + program["source"]
                            + "): update the PROGRAMS row with the program")
    colours = find_one(lines, program["coloursLine"], "the probe-colour line")
    printed_colours = [(int(colours.group(1)), int(colours.group(2)), int(colours.group(3))),
                       (int(colours.group(4)), int(colours.group(5)), int(colours.group(6))),
                       (int(colours.group(7)), int(colours.group(8)), int(colours.group(9)))]
    expected_colours = [point[2] for point in program["points"]][1:4]
    if printed_colours != expected_colours:
        raise EngineRefused("this check asserts region colours " + str(expected_colours) + " but the "
                            "program wrote " + str(printed_colours) + " (" + program["source"]
                            + "): update the PROGRAMS row with the program")

    # Glyph visibility is its own fact: the font atlas is one of the batch pages, so glyph quads that carry
    # vertices are glyphs that were batched. Zero here means "no text", whatever the screenshot looks like.
    glyphs = find_one(lines, program["glyphLine"], "the glyph-vertex count line")
    if int(glyphs.group(1)) < 1:
        raise EngineRefused("the frame carries no glyph vertices: the font atlas produced no glyph quads")

    # The batch rule, from the layer that drew it: at least one batch, and at least as many pages as the scene
    # samples (background, panel, plain quad, glyph atlas) -- fewer means the batch lost a texture.
    batch = find_one(lines, program["batchLine"], "the draw-batch line")
    batches, pages = int(batch.group(1)), int(batch.group(2))
    if batches < 1 or pages < 3:
        raise EngineRefused("the frame drew " + str(batches) + " batch(es) over " + str(pages)
                            + " page(s): a region is missing")
    page["points"] = [{"x": x, "y": y, "rgb": list(rgb)} for x, y, rgb in program["points"]]
    page["glyphVertices"] = int(glyphs.group(1))
    page["batches"] = batches
    page["pages"] = pages
    return page


def head_sha() -> str:
    """The commit this run measured, so an artefact directory can still be read back later."""
    try:
        result = launch.run(["git", "rev-parse", "--short", "HEAD"], cwd=str(REPO),
                                capture_output=True, text=True, timeout=30)
        return result.stdout.strip() or "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def write_report(out_dir: Path, payload: dict) -> Path:
    path = out_dir / "frame-check.json"
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return path


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Link an engine program for wasm and prove a WebGL2 frame from it.")
    parser.add_argument("--program", default="ya-gl-smoke", choices=sorted(PROGRAMS))
    parser.add_argument("--configure", action="store_true",
                        help="switch this checkout to wasm for the run, then give the old one back")
    parser.add_argument("--out", default=None,
                        help="artefact directory (default build/web-check/<program>)")
    parser.add_argument("--timeout", type=int, default=90, help="harness budget in seconds")
    parser.add_argument("--chrome", default=None,
                        help="Chrome/Chromium/Edge executable (default: search PATH and standard locations)")
    options = parser.parse_args(argv)

    program = PROGRAMS[options.program]
    out_dir = Path(options.out) if options.out else REPO / "build" / "web-check" / options.program
    out_dir = out_dir if out_dir.is_absolute() else REPO / out_dir

    # Provenance: an artefact directory is read long after the run, so it says WHICH run and WHICH
    # commit it describes. Nothing rides on this -- it is a label, not a freshness rule.
    run = {"startedAt": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
           "head": head_sha(), "program": options.program, "outDir": str(out_dir)}
    # A previous run's OK must not survive a failing one, and the verdict is published only when the
    # browser AND the restore both succeeded. So the report is removed on entry: until this run ends,
    # the directory carries no claim at all rather than yesterday's.
    previous = out_dir / "frame-check.json"
    if previous.exists():
        previous.unlink()
        say("[web-frame] removed the previous run's report: " + str(previous))

    code = EXIT_ENGINE_REFUSED
    stage = "engine"
    failure = ""
    mutated = False
    restored = True
    state: dict[str, bytes] = {}
    versions: dict[str, str] = {}
    built: dict = {}
    facts: dict = {}
    try:
        emsdk = toolchain(wasm.emsdk)
        node = toolchain(wasm.node)
        chrome = find_chrome(options.chrome)
        emxx = toolchain(lambda: wasm.emscripten_tool("em++"))

        # The toolchain interpreter has to be >= 3.10 (Xcode's python3 is 3.9 and emcc refuses it).
        # One resolution, in the build package; the provenance is printed because a wasm size means
        # nothing without the interpreter and compiler it was produced by.
        python, how = toolchain(wasm.toolchain_python)
        env = toolchain(wasm.environment)
        say("[web-frame] emsdk " + str(emsdk) + ", toolchain python " + str(python) + " (" + how + ")")

        record = configure_record()
        if (record.get("plat"), record.get("arch")) != ("wasm", "wasm32"):
            if not options.configure:
                raise NotReady("this checkout is configured for "
                               + (record.get("plat", "?") + "/" + record.get("arch", "?"))
                               + ", not wasm/wasm32 -- nothing was measured.\n  fix: xmake f "
                               + " ".join(wasm.CONFIGURE_ARGS)
                               + "\n  (or pass --configure, which runs exactly that and gives the "
                               "configure it found back afterwards)")
            if not list(XMAKE_STATE.glob("*/*/xmake.conf")):
                raise NotReady("this checkout has no configure to give back (no .xmake/*/*/xmake.conf)."
                               " Run ./ya cfg first: this check restores the configure it FOUND, it "
                               "cannot invent one.")
            state = configure_state().capture()
            # The flag goes up BEFORE the mutation: a configure that fails halfway has still moved
            # the checkout, and that is exactly when the restore must run.
            mutated = True
            restored = False
            configure_wasm(env)
            record = configure_record()

        versions = tool_versions(env, emxx, chrome)
        say("[web-frame] " + " | ".join(name + " " + text for name, text in versions.items()))

        built = ensure_build_attested(proof, options.program, env)
        facts = artefact_facts(proof, options.program, built["proof"]["config"], program["entry"])

        try:
            out_dir.mkdir(parents=True, exist_ok=True)
        except OSError as error:
            raise InfraFailed("could not create the artefact directory " + str(out_dir) + ": "
                              + str(error)) from error
        # The directory the harness serves is the one the attested link output lives in -- derived
        # from the proof, not a constant, so a targetdir that moves cannot have this gate verifying
        # one directory while the proof describes another.
        harness_command = [
            str(node), str(HARNESS),
            "--dir", str(REPO / facts["serveDir"]),
            "--entry", program["entry"],
            "--marker-only",
            "--marker", program["marker"],
        ]
        if "colour" in program:
            harness_command += ["--expect-centre",
                                ",".join(str(channel) for channel in program["colour"])]
        else:
            for x, y, rgb in program["points"]:
                harness_command += ["--expect-point", ",".join(str(part) for part in (x, y, *rgb))]
        harness_command += ["--timeout", str(options.timeout), "--out", str(out_dir)]
        say("$ " + " ".join(harness_command))
        harness_started = time.monotonic()
        try:
            harness = launch.run(harness_command, cwd=str(REPO), env=env)
        except OSError as error:
            raise InfraFailed("could not start the browser harness: " + str(error)) from error
        harness_seconds = time.monotonic() - harness_started

        # Order matters: a harness that never produced a log, or exited with its own failure code, is
        # infrastructure. Only a harness that RAN the page can be judged on what the page said.
        lines = read_console(out_dir / "console.log")
        if harness.returncode == 1:
            raise InfraFailed("the browser harness could not run (exit 1): see "
                              + str(out_dir / "console.log"))
        if harness.returncode != 0:
            # A pixel mismatch is the one failure whose cause this check can usually name: the probed
            # colour is a copy of the program's own colorData, so the message says which side moved.
            hint = ""
            if harness.returncode == 4:
                printed = printed_colour(lines)
                if printed is not None and "colour" in program and printed != tuple(program["colour"]):
                    hint = ("\n  the program printed colour " + ",".join(map(str, printed))
                            + " but this check asserts " + ",".join(map(str, program["colour"]))
                            + " (" + program["source"] + "): update the PROGRAMS row")
                elif "points" in program:
                    # A region frame: quote where the scene put things and with which colours, so a mismatch
                    # reads as "the picture is not the scene" rather than as a decoder problem.
                    for marker in ("[web-2d] probes:", "[web-2d] probe colours:",
                                   "[web-2d] textures updated", "[web-2d] list:"):
                        for candidate in reversed(lines):
                            if marker in candidate:
                                hint += "\n  " + candidate.strip()
                                break
            raise EngineRefused("the browser run failed with exit " + str(harness.returncode)
                                + " (2 timeout, 3 page error, 4 pixel mismatch): see "
                                + str(out_dir / "console.log") + hint)

        page = check_page(lines, program)
        try:
            summary = json.loads((out_dir / "summary.json").read_text(encoding="utf-8"))
        except (OSError, ValueError) as error:
            raise InfraFailed("the harness left no readable summary.json at "
                              + str(out_dir / "summary.json") + ": " + str(error)) from error
        if summary.get("exitCode") != 0:
            raise EngineRefused("summary.json disagrees with the process exit code ("
                                + str(summary.get("exitCode")) + "): the two records must not differ")

        # Give the configure back BEFORE anything claims success. A failed restore raises here, the
        # report is never written, and the exit code says infrastructure rather than a pass.
        if mutated and not restored:
            restore_configure(state)
            restored = True

        report = {
            "verdict": "OK",
            "run": run,
            "program": options.program,
            "configure": {"plat": record.get("plat"), "arch": record.get("arch"),
                          "mode": record.get("mode"),
                          "command": "xmake f " + " ".join(wasm.CONFIGURE_ARGS),
                          "gaveBackTheFoundConfigure": mutated},
            "tools": versions,
            "build": built,
            "artefacts": facts,
            "page": page,
            "harness": {"exit": harness.returncode, "stop": summary.get("stoppedBecause"),
                        "elapsedMs": summary.get("elapsedMs"),
                        "markersSeen": summary.get("markersSeen"),
                        "seconds": round(harness_seconds, 2),
                        "pixelProbe": summary.get("pixelProbe")},
        }
        write_report(out_dir, report)

        say("")
        say("--- web frame check ---")
        say("program      " + options.program + "  (" + program["source"] + ")")
        say("configure    " + str(record.get("plat")) + "/" + str(record.get("arch")) + "/"
            + str(record.get("mode"))
            + ("  (the found configure was given back)" if mutated else ""))
        say("tools        " + " | ".join(name + " " + text for name, text in versions.items()))
        if built["rebuilt"]:
            say("build        rebuilt this run: bake " + f"{built['bakeSeconds']:.1f}" + " s, build "
                + f"{built['buildSeconds']:.1f}" + " s; proof " + built["proof"]["status"])
        else:
            say("build        not rebuilt: the proof attests the last successful build for these "
                "inputs (no relink forced)")
        for name, fact in facts["files"].items():
            say("  " + name.ljust(22) + f"{fact['bytes']:>10,}" + " B  sha256 " + fact["sha256_16"]
                + ("  (the link output targetfile names)" if fact["linkOutput"] else "  (bundle member)"))
        say("browser      exit 0, stop " + str(summary.get("stoppedBecause")) + " after "
            + f"{harness_seconds:.2f}" + " s, " + str(summary.get("engineLines")) + " engine lines")
        say("context      " + page["api"])
        census = page["drawCensus"]
        say("draw         census recorded " + str(census["recorded"]) + " issued "
            + str(census["issued"]) + " refused " + str(census["refused"]) + " over "
            + str(census["lines"]) + " frame(s)"
            + ("" if page["presentedFrames"] is None
               else "; " + str(page["presentedFrames"]) + " presented"))
        if "colour" in program:
            say("pixels       centre + 3 corners = " + ",".join(map(str, page["colour"])) + " -> PASS")
        else:
            say("pixels       " + str(len(page["points"])) + " asymmetric points -> PASS ("
                + ", ".join(str(point["x"]) + "," + str(point["y"]) + "="
                            + ",".join(map(str, point["rgb"])) for point in page["points"]) + ")")
            say("scene        batches=" + str(page["batches"]) + " pages=" + str(page["pages"])
                + " glyphVertices=" + str(page["glyphVertices"]))
        say("artefacts    " + str(out_dir))
        say("verdict      OK")
        code = EXIT_OK

    except NotReady as error:
        stage, failure = "environment", str(error)
        say("[web-frame] ENVIRONMENT NOT READY: " + failure)
        code = EXIT_ENVIRONMENT
    except Stale as error:
        stage, failure = "stale", str(error)
        say("[web-frame] STALE: " + failure)
        code = EXIT_STALE
    except EngineRefused as error:
        stage, failure = "engine", str(error)
        say("[web-frame] REFUSED: " + failure)
        code = EXIT_ENGINE_REFUSED
    except InfraFailed as error:
        stage, failure = "infrastructure", str(error)
        say("[web-frame] INFRASTRUCTURE: " + failure)
        code = EXIT_INFRASTRUCTURE
    finally:
        # Every failure path above can still be holding a mutant configure: the configure itself, the
        # bake, the build, the browser, or an interrupt between the flag and the normal restore.
        if mutated and not restored:
            try:
                restore_configure(state)
                restored = True
                say("[web-frame] the found configure was given back on the failure path")
            except InfraFailed as error:
                say("[web-frame] RESTORE FAILED: " + str(error))
                say("[web-frame] this run does NOT pass: the checkout is still configured for wasm")
                failure = (failure + "\n" if failure else "") + "RESTORE FAILED: " + str(error)

    if mutated and not restored:
        # A run that cannot give the checkout back is not a successful run, whatever it measured.
        code = EXIT_INFRASTRUCTURE
        stage = "restore"
        failure = failure or "the configure could not be put back"
    if code != EXIT_OK:
        # The honest artefact of a failed run is a FAILED report: the OK one is written only above,
        # after the frame AND the restore both held.
        snapshot = {
            "verdict": "FAILED",
            "exitCode": code,
            "stage": stage,
            "failure": failure,
            "run": run,
            "configure": {"gaveBackTheFoundConfigure": mutated,
                          "restored": (not mutated) or restored},
            "tools": versions,
            "build": built,
            "artefacts": facts,
        }
        try:
            out_dir.mkdir(parents=True, exist_ok=True)
            write_report(out_dir, snapshot)
            say("[web-frame] wrote a FAILED report (no pass): " + str(out_dir / "frame-check.json"))
        except OSError as error:
            say("[web-frame] could not write the failure report: " + str(error))
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
