#!/usr/bin/env python3
"""Prove a screenshot fixture still renders its subject.

A fixture whose image cannot change is not a fixture: it turns into a stable blank
picture that everybody reads as "the feature works". This script asks the only question
that separates the two -- does moving the subject change the pixels? -- and answers it
with numbers.

It screenshots the scene twice: once as authored, once with the subject moved far out of
frame. Both runs use the same command line, so everything that depends only on the scene
cancels out and what is left is whether the subject reaches the image.

    Engine/Test/Integration/render/verify_fixture_liveness.py
        --project Example/HelloMaterial/HelloMaterial.yaproject
        --scene   Example/HelloMaterial/Content/Scenes/AnimationExternalClip.scene.json
        --subject KenneyCharacter

Exit codes: 0 = live, 2 = degraded (the subject does not reach the image), 1 = the
harness itself failed (no build, no screenshot, unreadable scene).

Run it whenever a fixture changes, and paste its output block into the plan progress next
to the md5 it certifies. It is deliberately not part of the ci gates: it needs a GPU and an
app run, which is minutes, not the seconds the gates budget for.

Notes:
  * Stdlib only; the PNG decode covers colour types 2/6, bit depth 8, no interlace,
    which is what the runtime writes.
  * Scene changes happen on temporary copies; the committed fixture is never touched.
  * --degrade proves the check itself goes red, by breaking the subject the way a broken
    fixture would (zero scale, or pushed out of frame).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[4]
PNG_SIGNATURE = bytes([137, 80, 78, 71, 13, 10, 26, 10])
NEWLINE = chr(10)


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def read_png_rgb(path: Path) -> tuple[int, int, list[bytearray]]:
    """Decode a PNG into (width, height, rows of packed RGB bytes)."""
    data = path.read_bytes()
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError(f"{path}: not a PNG")

    pos = 8
    width = height = bit_depth = colour_type = interlace = 0
    idat = bytearray()
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        kind = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            width, height, bit_depth, colour_type, _comp, _filt, interlace = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break

    if bit_depth != 8 or colour_type not in (2, 6) or interlace != 0:
        raise ValueError(f"{path}: unsupported PNG depth={bit_depth} colour={colour_type} interlace={interlace}")

    channels = 3 if colour_type == 2 else 4
    stride = width * channels
    raw = zlib.decompress(bytes(idat))
    rows: list[bytearray] = []
    previous = bytearray(stride)
    offset = 0
    for _ in range(height):
        filter_type = raw[offset]
        offset += 1
        line = bytearray(raw[offset : offset + stride])
        offset += stride
        if filter_type == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif filter_type == 2:
            for i in range(stride):
                line[i] = (line[i] + previous[i]) & 0xFF
        elif filter_type == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + previous[i]) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up_left = previous[i - channels] if i >= channels else 0
                line[i] = (line[i] + _paeth(left, previous[i], up_left)) & 0xFF
        elif filter_type != 0:
            raise ValueError(f"{path}: bad PNG filter {filter_type}")
        rows.append(line)
        previous = line

    if channels == 4:
        for row in rows:
            del row[3::4]
    return width, height, rows


def differing_pixels(a: Path, b: Path, tolerance: int) -> int:
    width_a, height_a, rows_a = read_png_rgb(a)
    width_b, height_b, rows_b = read_png_rgb(b)
    if (width_a, height_a) != (width_b, height_b):
        raise ValueError(f"size mismatch: {width_a}x{height_a} vs {width_b}x{height_b}")

    count = 0
    for row_a, row_b in zip(rows_a, rows_b):
        for i in range(0, len(row_a), 3):
            if (
                abs(row_a[i] - row_b[i]) > tolerance
                or abs(row_a[i + 1] - row_b[i + 1]) > tolerance
                or abs(row_a[i + 2] - row_b[i + 2]) > tolerance
            ):
                count += 1
    return count


def pick_subject(scene: dict, requested) -> tuple[dict, dict]:
    """Return (entity, transform) for the fixture subject."""
    entities = scene.get("entities", [])

    def transform_of(entity: dict):
        transform = entity.get("components", {}).get("TransformComponent")
        if isinstance(transform, dict):
            return transform
        # A prefab instance owns no components of its own: its placement is an
        # override on the prefab root node.
        for node_overrides in entity.get("overrides", {}).values():
            transform = node_overrides.get("TransformComponent")
            if isinstance(transform, dict):
                return transform
        return None

    if requested:
        for entity in entities:
            if entity.get("name") == requested:
                transform = transform_of(entity)
                if transform is None:
                    raise SystemExit(f"subject {requested!r} has no TransformComponent")
                return entity, transform
        names = ", ".join(str(entity.get("name", "?")) for entity in entities)
        raise SystemExit(f"subject {requested!r} is not in the scene (entities: {names})")

    # A subject is what the fixture exists to show: geometry the renderer draws, not the
    # camera, the lights or the skybox.
    for entity in entities:
        components = entity.get("components", {})
        drawn = (
            "MeshRendererComponent" in components
            or "SkinnedMeshRendererComponent" in components
            or "prefab" in entity
        )
        if drawn and transform_of(entity) is not None:
            return entity, transform_of(entity)
    raise SystemExit("no entity draws geometry (renderer or prefab instance); pass --subject")


def write_variant(scene: dict, transform: dict, destination: Path, offset: float, scale) -> None:
    position = [float(value) for value in transform.get("_position", [0.0, 0.0, 0.0])]
    position[0] += offset
    transform["_position"] = position
    if scale is not None:
        transform["_scale"] = [scale, scale, scale]
    destination.write_text(json.dumps(scene, indent=1))


def runtime_path(explicit, build_mode: str) -> Path:
    if explicit:
        return Path(explicit).expanduser().resolve()
    for arch in ("arm64", "x86_64"):
        candidate = REPO_ROOT / "build" / "macosx" / arch / build_mode / "ya-runtime"
        if candidate.exists():
            return candidate
    raise SystemExit("ya-runtime not found; build it, or pass --runtime")


def screenshot(
    runtime: Path,
    project: str,
    scene: Path,
    out: Path,
    size: tuple[int, int],
    extra: list[str],
    attempts: int = 3,
) -> tuple[int, str]:
    command = [
        str(runtime),
        f"--ya-project={project}",
        f"--scene={scene}",
        f"--width={size[0]}",
        f"--height={size[1]}",
        *extra,
        f"--screenshot={out}",
    ]
    log = out.with_suffix(".log")
    for attempt in range(1, attempts + 1):
        result = subprocess.run(command, cwd=REPO_ROOT, capture_output=True, text=True)
        log.write_text(result.stdout + result.stderr)
        if out.exists():
            return result.returncode, " ".join(command)
        # The one failure worth waiting out: a previous run of the same project still
        # holding the instance key. Anything else is a real error.
        if "already running as pid" in (result.stdout + result.stderr) and attempt < attempts:
            time.sleep(5.0 * attempt)
            continue
        break
    tail = log.read_text().strip().splitlines()[-6:]
    details = NEWLINE.join("  " + line for line in tail)
    raise SystemExit("screenshot failed for:" + NEWLINE + "  " + " ".join(command) + NEWLINE + details)


def md5_of(path: Path) -> str:
    return hashlib.md5(path.read_bytes()).hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--project", required=True, help="project file, e.g. Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--scene", required=True, help="committed scene file to certify")
    parser.add_argument("--subject", help="entity to move (default: the first Model/SkinnedMesh entity)")
    parser.add_argument("--move", type=float, default=5000.0, help="how far to move the subject on X (default 5000)")
    parser.add_argument("--min-diff-pixels", type=int, default=1000, help="required differing pixels (default 1000)")
    parser.add_argument("--tolerance", type=int, default=2, help="per-channel delta that counts as a change (default 2)")
    parser.add_argument("--size", default="480x320", help="capture size WxH (default 480x320)")
    parser.add_argument("--runtime", help="ya-runtime binary (default: build/macosx/<arch>/<mode>/ya-runtime)")
    parser.add_argument("--build-mode", default="release", help="build mode used to find ya-runtime")
    parser.add_argument(
        "--screenshot-arg",
        action="append",
        default=[],
        help="extra runtime argument appended to the fixed capture lifecycle flags, repeatable",
    )
    parser.add_argument(
        "--degrade",
        choices=["scale0", "offview"],
        help="break the fixture on purpose to prove this check fails: scale0 zeroes the subject, offview pushes it out of frame in both runs",
    )
    parser.add_argument("--keep", action="store_true", help="keep the temporary scenes and screenshots")
    args = parser.parse_args()

    width, height = (int(value) for value in args.size.lower().split("x"))
    scene_path = (REPO_ROOT / args.scene).resolve()
    if not scene_path.exists():
        raise SystemExit(f"scene not found: {args.scene}")

    # The capture lifecycle flags are mandatory: without --exit-after-frame the runtime
    # never returns and keeps the project's instance key, so the next run cannot start.
    # Extra arguments (e.g. --render-api=vulkan) are appended, never substituted.
    extra = [
        "--exit-after-frame=100",
        "--screenshot-frame=50",
        "--screenshot-warmup-frames=0",
        "--screenshot-settle-frames=2",
        "--screenshot-target=viewport",
        *args.screenshot_arg,
    ]

    scene = json.loads(scene_path.read_text())
    entity, _transform = pick_subject(scene, args.subject)
    subject_name = str(entity.get("name", "?"))

    runtime = runtime_path(args.runtime, args.build_mode)
    workdir = Path(tempfile.mkdtemp(prefix="ya-fixture-liveness-"))
    try:
        baseline_scene = workdir / "baseline.scene.json"
        moved_scene = workdir / "moved.scene.json"

        degrade_scale = 0.0 if args.degrade == "scale0" else None
        degrade_offset = 100000.0 if args.degrade == "offview" else 0.0

        baseline = json.loads(scene_path.read_text())
        _, baseline_transform = pick_subject(baseline, subject_name)
        write_variant(baseline, baseline_transform, baseline_scene, degrade_offset, degrade_scale)

        moved = json.loads(scene_path.read_text())
        _, moved_transform = pick_subject(moved, subject_name)
        write_variant(moved, moved_transform, moved_scene, args.move + degrade_offset, degrade_scale)

        baseline_png = workdir / "baseline.png"
        moved_png = workdir / "moved.png"
        _, baseline_command = screenshot(runtime, args.project, baseline_scene, baseline_png, (width, height), extra)
        screenshot(runtime, args.project, moved_scene, moved_png, (width, height), extra)

        diff = differing_pixels(baseline_png, moved_png, args.tolerance)
        baseline_md5, moved_md5 = md5_of(baseline_png), md5_of(moved_png)
        live = diff >= args.min_diff_pixels

        print("fixture liveness")
        print(f"  fixture   {args.scene}")
        print(f"  subject   {subject_name} (moved {args.move:g} on X)")
        print(f"  capture   {width}x{height} " + " ".join(extra))
        print(f"  baseline  md5 {baseline_md5}")
        print(f"  moved     md5 {moved_md5}")
        print(f"  diff      {diff} px (> {args.tolerance} per channel), required >= {args.min_diff_pixels}")
        if args.degrade:
            print(f"  degraded  on purpose: --degrade {args.degrade}")
        print(f"  command   {baseline_command}")
        if live:
            print(f"  verdict   LIVE (the subject reaches the image; md5 {baseline_md5})")
            return 0
        print("  verdict   DEGRADED -- the subject does not reach the image; the fixture proves nothing")
        return 2
    finally:
        if args.keep:
            print(f"  artifacts {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
