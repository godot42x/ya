#!/usr/bin/env python3
"""Point shadow indirect draw + GPU cull must be a drop-in for direct draw.

The point-shadow path has three modes:

    direct            one draw per mesh bucket, no indirect command buffer
    indirect          one indirect draw per (mesh bucket, cube face)
    indirect + cull   the same, with the visible-instance list built by a
                      compute pass that frustum-culls against each face

Indirect and cull are the default now. They are only defensible if the pixels
cannot tell the difference, and if the mode that must survive a frame boundary
keeps producing the same frame. That is what this gate measures -- each
assertion below exists because of a real past failure (see
memories/rendergraph_point_shadow_indirect_cull_regression.md):

  * direct != off        proves the knobs reach the shadow path at all, so a
                         later "everything is identical" result cannot be an
                         artifact of a config that never applied.
  * indirect == direct   the indirect command buffer, the baked bucket base
                         and the instance buffer must reproduce the direct
                         draw. A mismatch here is a wrong instance list, not
                         a taste difference.
  * cull == direct       same requirement for the compute-culled list.
  * frame N == N+1 == N+2 the historical regression was "1-3 frames of
                         flicker" while the camera was static; identical
                         bytes across consecutive frames is the assertion
                         that would have caught it.
  * no 'RenderGraph compile failed' in any log. That failure freezes the
                         whole frame on the previous image, and it is the
                         other half of the same memory.

The scene (Example/PerfLab/Content/Scenes/PointShadowParity.scene.json) has
three distinct meshes and two shadow-casting point lights on purpose: a single
mesh bucket cannot distinguish a correct per-bucket instance base from one
that always reads bucket 0.
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys

BASE_SHADOW = {
    "quality": "high",
    "resolution": 1024,
    "directionalEnabled": False,
    "pointLightEnabled": True,
    "maxPointLightShadows": 2,
}

MODES = {
    # mode name: (pointLightUseIndirect, pointLightIndirectCullEnabled)
    "direct": (False, True),
    "indirect": (True, False),
    "cull": (True, True),
}

# The large-batch case: thousands of casters of one mesh inside a single face
# of one light, i.e. a batch far bigger than the old fixed 4096 cull slice.
# Script/ya_tools/diagnostics/perf/generate_perflab.py --point-shadow-large-batch writes it. With the
# slice sized from the largest batch, every caster must still be drawn and the
# frame must be reproducible; a fixed slice used to let the atomic append order
# decide which casters vanished, so two runs disagreed.
LARGE_BATCH_SCENE = "Content/Scenes/PointShadowLargeBatch.scene.json"
LARGE_BATCH_INSTANCES = 4200

# Spot shadows: one cone light over three casters. The spot budget is separate
# from the omni budget, and a spot's slice lives past the point cube faces in
# the same atlas, so this case covers the layer range the shader indexes.
SPOT_SCENE = "Content/Scenes/SpotShadowParity.scene.json"

# Corridor: six fixtures, budget for two. Which two project has to follow the
# authored flag, not frame order -- otherwise adding or moving a lamp silently
# hands the shadow to a different fixture.
MIXED_LIGHT_SCENE = "Content/Scenes/MixedLightOrder.scene.json"
STATIC_CACHE_SCENE = "Content/Scenes/StaticShadowCache.scene.json"

CORRIDOR_SCENE = "Content/Scenes/CorridorLighting.scene.json"
CORRIDOR_SHADOWED_LAMPS = ("Lamp0", "Lamp3")
CORRIDOR_ALT_LAMPS = ("Lamp4", "Lamp5")
UNHEALTHY_LOG_MARKERS = (
    "RenderGraph compile failed",
    "VUID-",
    "Validation Error",
)


def md5(path: str) -> str:
    with open(path, "rb") as handle:
        return hashlib.md5(handle.read()).hexdigest()


def write_config(path: str, shadow: dict, frame: int) -> None:
    document = {"shadow": shadow, "screenshot": {"target": "viewport", "frame": frame}}
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(document, handle, indent=2)
        handle.write("\n")


def run_capture(workspace: str, project: str, scene: str, config: str, output: str,
                log_path: str, frame: int, log_level: str = "warn") -> None:
    command = [
        os.path.join(workspace, "ya"),
        "run",
        project,
        "--",
        f"--scene={scene}",
        f"--automation-config={config}",
        # The capture waits for the frame index, the warmup and a run of stable
        # frames -- and a stable scene now includes its pending texture decodes,
        # which can add ticks under load. 20 ticks of headroom was inside that
        # window.
        f"--exit-after-frame={frame + 2 * 20 + 60}",
        f"--screenshot={output}",
        f"--screenshot-frame={frame}",
        f"--log-level={log_level}",
    ]
    with open(log_path, "w", encoding="utf-8") as log:
        result = subprocess.run(command, cwd=workspace, stdout=log, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        raise SystemExit(f"runtime exited {result.returncode}; see {log_path}")
    if not os.path.exists(output):
        raise SystemExit(f"no screenshot written to {output}; see {log_path}")


def scan_logs(logs: dict, failures: list) -> None:
    for key, log_path in logs.items():
        with open(log_path, encoding="utf-8", errors="replace") as handle:
            body = handle.read()
        for marker in UNHEALTHY_LOG_MARKERS:
            if marker in body:
                failures.append(f"{key[0]} frame {key[1]}: {marker} (see {log_path})")


def run_large_batch(workspace: str, project: str, out_dir: str, frame: int) -> list:
    """Exercise a mesh batch far larger than the old fixed cull slice.

    4200 cubes of one mesh sit inside the -Z face of the single shadow-casting
    light. With a fixed 4096-instance slice, that bucket overflowed and the
    atomic append order decided which 104 casters disappeared -- two runs of
    the same static frame disagreed. The slice is now sized from the largest
    batch, so this scene must reproduce direct drawing exactly and repeat
    across runs. Both assertions would fail on the fixed-slice design.
    """
    shadow = {
        "quality": "high",
        "resolution": 1024,
        "directionalEnabled": False,
        "pointLightEnabled": True,
        "maxPointLightShadows": 1,
        "pointLightUseIndirect": True,
        "pointLightIndirectCullEnabled": True,
    }
    config = os.path.join(out_dir, "large-batch.automation.json")
    write_config(config, shadow, frame)

    direct_config = os.path.join(out_dir, "large-batch-direct.automation.json")
    write_config(direct_config, {**shadow, "pointLightUseIndirect": False}, frame)

    shots = {}
    logs = {}
    for run in (1, 2):
        shot = os.path.join(out_dir, f"large-batch.run{run}.png")
        log_path = os.path.join(out_dir, f"large-batch.run{run}.log")
        run_capture(workspace, project, LARGE_BATCH_SCENE, config, shot, log_path, frame)
        shots[f"run{run}"] = shot
        logs[("large-batch", run)] = log_path

    direct_shot = os.path.join(out_dir, "large-batch.direct.png")
    direct_log = os.path.join(out_dir, "large-batch.direct.log")
    run_capture(workspace, project, LARGE_BATCH_SCENE, direct_config, direct_shot, direct_log, frame)
    shots["direct"] = direct_shot
    logs[("large-batch-direct", 0)] = direct_log

    off_config = os.path.join(out_dir, "large-batch-off.automation.json")
    write_config(off_config, {**shadow, "pointLightEnabled": False}, frame)
    off_shot = os.path.join(out_dir, "large-batch.off.png")
    off_log = os.path.join(out_dir, "large-batch.off.log")
    run_capture(workspace, project, LARGE_BATCH_SCENE, off_config, off_shot, off_log, frame)
    shots["off"] = off_shot
    logs[("large-batch-off", 0)] = off_log

    digests = {name: md5(path) for name, path in shots.items()}
    for name, digest in digests.items():
        print(f"large-batch {name:5s}: {digest}")

    failures: list = []
    if digests["off"] == digests["run1"]:
        failures.append("large-batch scene renders the same with shadows off: it cannot expose a "
                        "cull capacity problem")
    if digests["run1"] != digests["run2"]:
        failures.append("large-batch scene is not reproducible across runs: the culled subset "
                        "still depends on thread order")
    if digests["run1"] != digests["direct"]:
        failures.append("large-batch scene drops casters: the indirect/cull path does not match "
                        "direct drawing, so the slice capacity is smaller than the batch")
    scan_logs(logs, failures)
    return failures


def run_spot_shadows(workspace: str, project: str, out_dir: str, frame: int) -> list:
    """A spot's slice must change the frame, and only when it has budget.

    Turned off it must differ (proves the slice is sampled at all -- the spot
    layer sits past the four-layer directional view, which is exactly the kind
    of range mistake that silently reads layer 0). Turned on it must repeat, so
    the slice is stable rather than carrying stack garbage from the previous
    frame.
    """
    shadow = {
        "quality": "high",
        "resolution": 1024,
        "directionalEnabled": False,
        "pointLightEnabled": False,
        "spotLightShadowsEnabled": True,
    }
    on_config = os.path.join(out_dir, "spot-on.automation.json")
    write_config(on_config, {**shadow, "maxShadowedSpotLights": 1}, frame)

    off_config = os.path.join(out_dir, "spot-off.automation.json")
    write_config(off_config, {**shadow, "maxShadowedSpotLights": 0}, frame)

    shots = {}
    logs = {}
    for name, config, run in (("on1", on_config, 1), ("on2", on_config, 2), ("off", off_config, 0)):
        shot = os.path.join(out_dir, f"spot.{name}.png")
        log_path = os.path.join(out_dir, f"spot.{name}.log")
        run_capture(workspace, project, SPOT_SCENE, config, shot, log_path, frame)
        shots[name] = shot
        logs[("spot-" + name, run)] = log_path

    digests = {name: md5(path) for name, path in shots.items()}
    for name, digest in digests.items():
        print(f"spot {name:4s}: {digest}")

    failures: list = []
    if digests["on1"] == digests["off"]:
        failures.append("a shadowed spot renders the same as one with no shadow budget: the "
                        "slice is not being sampled (or points at the wrong atlas layer)")
    if digests["on1"] != digests["on2"]:
        failures.append("spot shadows are not reproducible across runs")
    scan_logs(logs, failures)
    return failures


def run_mixed_light_order(workspace: str, project: str, out_dir: str, frame: int) -> list:
    """A spot authored before an omni must not steal the omni's cube range.

    Cube layers and bindings are keyed by light index, so a selection that took
    "the first N instances" handed the face range to the spot while the omni kept
    a far plane and sampled layers nobody rendered: that light silently lost its
    shadows. The only visible symptom is that shadows on/off look identical.
    """
    shadow = {"quality": "high", "resolution": 1024, "directionalEnabled": False}
    on_config = os.path.join(out_dir, "mixed-on.automation.json")
    write_config(on_config, {**shadow, "pointLightEnabled": True,
                             "maxPointLightShadows": 1, "spotLightShadowsEnabled": False}, frame)
    off_config = os.path.join(out_dir, "mixed-off.automation.json")
    write_config(off_config, {**shadow, "pointLightEnabled": False,
                              "maxPointLightShadows": 0, "spotLightShadowsEnabled": False}, frame)

    shots = {}
    logs = {}
    for name, config, run in (("on1", on_config, 0), ("on2", on_config, 1), ("off", off_config, 2)):
        shot = os.path.join(out_dir, f"mixed.{name}.png")
        log_path = os.path.join(out_dir, f"mixed.{name}.log")
        run_capture(workspace, project, MIXED_LIGHT_SCENE, config, shot, log_path, frame)
        shots[name] = shot
        logs[("mixed-" + name, run)] = log_path

    digests = {name: md5(path) for name, path in shots.items()}
    for name, digest in digests.items():
        print(f"mixed {name:4s}: {digest}")

    failures: list = []
    if digests["on1"] == digests["off"]:
        failures.append("the omni light behind a spot casts nothing: the shadow budget was "
                        "handed to the spot's index instead of the omni's")
    if digests["on1"] != digests["on2"]:
        failures.append("mixed light order shadows are not reproducible across runs")
    scan_logs(logs, failures)
    return failures


def run_static_cache(workspace: str, project: str, out_dir: str, frame: int) -> list:
    """A frame whose shadow inputs did not change must not re-render the maps.

    The cache is only defensible if two things hold: it actually engages on a
    static scene (otherwise it is dead code nobody would notice), and the frame
    it produces is identical to the one before it, because the whole point is
    that rendering again would have produced exactly those bytes.
    """
    config = os.path.join(out_dir, "cache.automation.json")
    write_config(config, dict(BASE_SHADOW, directionalEnabled=True, maxPointLightShadows=2), frame)

    shots = {}
    logs = {}
    for index, name in enumerate(("f200", "f201")):
        shot = os.path.join(out_dir, f"cache.{name}.png")
        log_path = os.path.join(out_dir, f"cache.{name}.log")
        run_capture(workspace, project, STATIC_CACHE_SCENE, config, shot, log_path, frame + index,
                    log_level="info")
        shots[name] = shot
        logs[("cache-" + name, frame + index)] = log_path

    failures: list = []
    with open(logs[("cache-f201", frame + 1)], encoding="utf-8", errors="replace") as handle:
        body = handle.read()
    if "static shadow cache active" not in body:
        failures.append("a static scene never activated the shadow cache: the signature changes every frame")
    if md5(shots["f200"]) != md5(shots["f201"]):
        failures.append("two frames of a static scene disagree, so the cached images are not what a render would produce")
    scan_logs(logs, failures)
    return failures


def write_scene_with_shadowed_lamps(scene_path: str, lamps: tuple, output: str) -> None:
    """Copy the corridor scene with casting moved onto another pair of fixtures."""
    with open(scene_path, "r", encoding="utf-8") as handle:
        scene = json.load(handle)
    wanted = set(lamps)
    for entity in scene.get("entities", []):
        light = entity.get("components", {}).get("PointLightComponent")
        if light is not None:
            light["bCastShadow"] = entity.get("name") in wanted
    with open(output, "w", encoding="utf-8") as handle:
        json.dump(scene, handle, indent=2)
        handle.write("\n")


def run_corridor(workspace: str, project: str, out_dir: str, frame: int) -> list:
    """Six fixtures, two slices: the authored pair must be the one that projects.

    Turned off it has to differ (the slices are sampled at all). Turned on it has
    to repeat. And moving the flag to another pair has to change the frame --
    that is the difference between "the author chose" and "frame order chose",
    which no amount of pixel comparison on one configuration can tell apart.
    """
    shadow = {
        "quality": "high",
        "resolution": 1024,
        "directionalEnabled": True,
        "directionalDistance": 30,
        "spotLightShadowsEnabled": True,
    }
    on_config = os.path.join(out_dir, "corridor-on.automation.json")
    write_config(on_config, {**shadow, "maxShadowedSpotLights": 2}, frame)
    off_config = os.path.join(out_dir, "corridor-off.automation.json")
    write_config(off_config, {**shadow, "spotLightShadowsEnabled": False, "maxShadowedSpotLights": 0}, frame)

    alt_scene = os.path.join(out_dir, "CorridorLightingAlt.scene.json")
    write_scene_with_shadowed_lamps(os.path.join(workspace, "Example/PerfLab", CORRIDOR_SCENE),
                                    CORRIDOR_ALT_LAMPS, alt_scene)

    shots = {}
    logs = {}
    for name, scene, config in (
        ("on1", CORRIDOR_SCENE, on_config),
        ("on2", CORRIDOR_SCENE, on_config),
        ("off", CORRIDOR_SCENE, off_config),
        ("alt", alt_scene, on_config),
    ):
        shot = os.path.join(out_dir, f"corridor.{name}.png")
        log_path = os.path.join(out_dir, f"corridor.{name}.log")
        run_capture(workspace, project, scene, config, shot, log_path, frame)
        shots[name] = shot
        logs[("corridor-" + name, 0)] = log_path

    digests = {name: md5(path) for name, path in shots.items()}
    for name, digest in digests.items():
        print(f"corridor {name:4s}: {digest}")

    failures: list = []
    if digests["on1"] == digests["off"]:
        failures.append("corridor with spot shadows looks identical to one without them: "
                        "the slices are not sampled")
    if digests["on1"] != digests["on2"]:
        failures.append("corridor spot shadows are not reproducible across runs")
    if digests["on1"] == digests["alt"]:
        failures.append("moving bCastShadow onto another pair of fixtures changed nothing: "
                        "selection still follows frame order, not the authored flag")
    scan_logs(logs, failures)
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--project", default="Example/PerfLab/PerfLab.yaproject")
    parser.add_argument("--scene", default="Content/Scenes/PointShadowParity.scene.json")
    parser.add_argument("--frame", type=int, default=200)
    parser.add_argument("--out-dir", default="/tmp/point-shadow-parity")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--skip-large-batch", action="store_true",
                        help="skip the cull capacity large-batch scene (slow: 4200 casters)")
    args = parser.parse_args()

    workspace = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
        os.path.abspath(__file__)))))
    os.makedirs(args.out_dir, exist_ok=True)

    if not args.skip_build:
        build = subprocess.run([os.path.join(workspace, "ya"), "build", args.project],
                               cwd=workspace)
        if build.returncode != 0:
            return build.returncode

    shots = {}
    logs = {}
    for mode, (use_indirect, cull) in MODES.items():
        capability_config = os.path.join(args.out_dir, f"{mode}.automation.json")
        write_config(capability_config,
                     {**BASE_SHADOW,
                      "pointLightUseIndirect": use_indirect,
                      "pointLightIndirectCullEnabled": cull},
                     args.frame)
        for frame in ([args.frame] if mode != "cull" else [args.frame, args.frame + 1, args.frame + 2]):
            shot = os.path.join(args.out_dir, f"{mode}.f{frame}.png")
            log_path = os.path.join(args.out_dir, f"{mode}.f{frame}.log")
            run_capture(workspace, args.project, args.scene, capability_config, shot, log_path, frame)
            shots[(mode, frame)] = shot
            logs[(mode, frame)] = log_path

    off_config = os.path.join(args.out_dir, "off.automation.json")
    write_config(off_config, {**BASE_SHADOW, "pointLightEnabled": False}, args.frame)
    off_shot = os.path.join(args.out_dir, f"off.f{args.frame}.png")
    off_log = os.path.join(args.out_dir, f"off.f{args.frame}.log")
    run_capture(workspace, args.project, args.scene, off_config, off_shot, off_log, args.frame)
    shots[("off", args.frame)] = off_shot
    logs[("off", args.frame)] = off_log

    digests = {key: md5(path) for key, path in shots.items()}
    for (mode, frame), digest in sorted(digests.items()):
        print(f"{mode:9s} frame {frame}: {digest}")

    failures: list[str] = []
    if digests[("off", args.frame)] == digests[("direct", args.frame)]:
        failures.append("disabling point-light shadows changed nothing: the shadow knobs are not "
                        "reaching the pipeline, so every other comparison here is meaningless")
    if digests[("indirect", args.frame)] != digests[("direct", args.frame)]:
        failures.append("indirect draw does not match direct draw")
    if digests[("cull", args.frame)] != digests[("direct", args.frame)]:
        failures.append("compute-culled indirect draw does not match direct draw")
    consecutive = [digests[("cull", args.frame + offset)] for offset in (0, 1, 2)]
    if len(set(consecutive)) != 1:
        failures.append("consecutive frames differ with a static camera: the historical "
                        "1-3 frame flicker regression is back")

    scan_logs(logs, failures)

    if not args.skip_large_batch:
        print(f"\none mesh batch of {LARGE_BATCH_INSTANCES} casters inside one cube face")
        failures.extend(run_large_batch(workspace, args.project, args.out_dir, args.frame))

    print("\nspot shadow slice over three casters")
    failures.extend(run_spot_shadows(workspace, args.project, args.out_dir, args.frame))

    print("\nstatic scene: the cache must engage and stay pixel-identical")
    failures.extend(run_static_cache(workspace, args.project, args.out_dir, args.frame))

    print("\nspot authored before an omni, budget for one")
    failures.extend(run_mixed_light_order(workspace, args.project, args.out_dir, args.frame))

    print("\ncorridor: six fixtures, two authored to cast")
    failures.extend(run_corridor(workspace, args.project, args.out_dir, args.frame))

    if failures:
        for failure in failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("PASS: direct, indirect and culled point shadows agree; frames are stable; "
          "a large mesh batch keeps every caster and stays reproducible")
    return 0


if __name__ == "__main__":
    sys.exit(main())
