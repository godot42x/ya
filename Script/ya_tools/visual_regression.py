"""Visual-regression artifacts: side-by-side, amplified diff, native-resolution crops, retention.

The numbers this prints are the weakest part of the evidence. It exists so the strong parts --
the images a person (or a model with eyes) can actually look at -- are produced together with
the numbers, kept in one place, and cleaned up by age instead of by hand.

    uv run --python 3.12 python -m ya_tools.visual_regression pair --baseline off.png --candidate on.png --label normals
    uv run --python 3.12 python -m ya_tools.visual_regression noise --a run1.png --b run2.png
    uv run --python 3.12 python -m ya_tools.visual_regression prune --keep-days 14
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import time
from pathlib import Path

DEFAULT_ROOT = Path("Engine/Saved/VisualRegression")
DEFAULT_KEEP_DAYS = 14
DIFF_GAIN = 8


def _imaging():
    try:
        from PIL import Image, ImageDraw  # noqa: PLC0415
        import numpy as np  # noqa: PLC0415
    except ImportError as error:  # pragma: no cover - dependency hint
        raise SystemExit(
            "visual_regression needs the visual extra: uv sync --extra visual "
            f"(missing: {error.name})"
        ) from error
    return Image, ImageDraw, np


def _load(path: Path):
    Image, _, _ = _imaging()
    if not path.exists():
        raise SystemExit(f"visual_regression: no such image: {path}")
    return Image.open(path).convert("RGB")


def _delta(left, right):
    _, _, np = _imaging()
    a = np.asarray(left).astype(np.int16)
    b = np.asarray(right).astype(np.int16)
    if a.shape != b.shape:
        raise SystemExit(
            f"visual_regression: size mismatch {a.shape[1]}x{a.shape[0]} vs {b.shape[1]}x{b.shape[0]}"
            " -- a screenshot size comes from the window, so pin it on both sides"
        )
    return np.abs(a - b).max(axis=2)


def _measure(delta):
    _, _, np = _imaging()
    changed = delta > 0
    total = int(changed.size)
    count = int(changed.sum())
    if count == 0:
        return 0, total, 0.0, 0.0, None
    rows = np.where(changed.any(axis=1))[0]
    cols = np.where(changed.any(axis=0))[0]
    bbox = (int(cols[0]), int(rows[0]), int(cols[-1]), int(rows[-1]))
    return count, total, count / total * 100.0, float(delta.max()), bbox


def _labelled(image, text):
    Image, ImageDraw, _ = _imaging()
    bar = 22
    canvas = Image.new("RGB", (image.width, image.height + bar), (24, 24, 24))
    canvas.paste(image, (0, bar))
    ImageDraw.Draw(canvas).text((6, 5), text, fill=(235, 235, 235))
    return canvas


def _side_by_side(left, right, label_left, label_right):
    Image, ImageDraw, _ = _imaging()
    left = _labelled(left, label_left)
    right = _labelled(right, label_right)
    gap = 8
    canvas = Image.new(
        "RGB", (left.width + gap + right.width, max(left.height, right.height)), (12, 12, 12)
    )
    canvas.paste(left, (0, 0))
    canvas.paste(right, (left.width + gap, 0))
    ImageDraw.Draw(canvas).rectangle(
        [left.width, 0, left.width + gap - 1, canvas.height], fill=(12, 12, 12)
    )
    return canvas


def _amplified(delta):
    Image, _, np = _imaging()
    value = np.clip(delta.astype(np.int32) * DIFF_GAIN, 0, 255).astype(np.uint8)
    rgb = np.zeros((delta.shape[0], delta.shape[1], 3), dtype=np.uint8)
    rgb[..., 0] = value
    rgb[..., 1] = (value // 3).astype(np.uint8)
    rgb[..., 2] = (value // 6).astype(np.uint8)
    rgb[delta == 0] = (18, 18, 24)
    return Image.fromarray(rgb, mode="RGB")


def _crop(image, bbox, margin):
    x0, y0, x1, y1 = bbox
    return image.crop(
        (
            max(0, x0 - margin),
            max(0, y0 - margin),
            min(image.width, x1 + 1 + margin),
            min(image.height, y1 + 1 + margin),
        )
    )


def _artifact_dir(root: Path, label: str) -> Path:
    clock = time.strftime("%H%M%S")
    return root / time.strftime("%Y-%m-%d") / f"{label}-{clock}"


def cmd_pair(args) -> int:
    left = _load(Path(args.baseline))
    right = _load(Path(args.candidate))
    delta = _delta(left, right)
    count, total, ratio, peak, bbox = _measure(delta)

    # Retention runs on every pair rather than on a cron: an artifact nobody prunes becomes a
    # directory nobody opens, and the person who would have to remember is the one who just
    # stopped needing this comparison.
    _prune(Path(args.root), getattr(args, "keep_days", DEFAULT_KEEP_DAYS), dry_run=False, quiet=True)

    out = Path(args.out) if args.out else _artifact_dir(Path(args.root), args.label)
    out.mkdir(parents=True, exist_ok=True)

    shutil.copyfile(args.baseline, out / "baseline.png")
    shutil.copyfile(args.candidate, out / "candidate.png")
    _side_by_side(left, right, "baseline", "candidate").save(out / "side-by-side.png")
    _amplified(delta).save(out / "diff.png")

    if bbox is not None:
        margin = args.crop_margin
        _crop(left, bbox, margin).save(out / "crop-baseline.png")
        _crop(right, bbox, margin).save(out / "crop-candidate.png")
        _crop(_amplified(delta), bbox, margin).save(out / "crop-diff.png")

    lines = [
        f"# {args.label}",
        "",
        f"- baseline: {args.baseline} ({left.width}x{left.height})",
        f"- candidate: {args.candidate} ({right.width}x{right.height})",
        f"- changed: {count} / {total} pixels ({ratio:.3f}%), peak delta {peak:.1f}",
        ("- **the two frames are byte-identical**: same state twice is expected; two different"
         " states identical means a stale binary or a switch that never applied.")
        if count == 0
        else f"- bbox: {bbox if bbox else 'none'}",
        "",
        "## Look at these, do not just quote the numbers",
        "",
        "- side-by-side.png: the two frames a person compares",
        "- diff.png: changed pixels amplified, everything else dark",
    ]
    if bbox is not None:
        lines.append(
            f"- crop-*.png: the changed region at native resolution (margin {args.crop_margin})"
        )
    lines += [
        "",
        "## Before these numbers count",
        "",
        "Measure the noise floor first: run noise on two captures of the SAME state.",
        "If that difference is not far below the one above, the numbers prove nothing and the",
        "criterion has to be stabilised (pin camera, window size, pipeline, config) before use.",
        "",
    ]
    (out / "report.md").write_text("\n".join(lines), encoding="utf-8")

    if count == 0:
        # Two DIFFERENT states that render byte-identically are the signature of a
        # stale binary or a switch that never reached the renderer -- not of a feature
        # that works. Say so here, because the number alone reads as success.
        print(f"visual_regression: IDENTICAL frames ({total} pixels)")
        print("  Same state twice is expected. Two different states identical means the")
        print("  binary or the switch is stale -- rebuild, then re-capture before reading it.")
    else:
        print(f"visual_regression: {count}/{total} pixels changed ({ratio:.3f}%), peak {peak:.1f}")
    print(f"  bbox: {bbox if bbox else 'none'}")
    print(f"  artifacts: {out}")
    for name in ("side-by-side.png", "diff.png", "report.md"):
        print(f"    {name}")
    if bbox is not None:
        print("    crop-baseline.png / crop-candidate.png / crop-diff.png")
    print("  noise floor: not measured here -- run noise before trusting the number")
    return 0


def cmd_noise(args) -> int:
    left = _load(Path(args.a))
    right = _load(Path(args.b))
    delta = _delta(left, right)
    count, total, ratio, peak, bbox = _measure(delta)

    if count == 0:
        print(f"noise floor: identical ({total} pixels)")
        return 0

    print(f"noise floor: {count}/{total} pixels ({ratio:.3f}%), peak {peak:.1f}, bbox {bbox}")
    if ratio >= args.limit:
        print(
            f"  OVER {args.limit:.3f}%: the same state is not reproducible here. Pin the camera,"
            " the window size, the pipeline and the config before using any pixel difference"
            " as evidence."
        )
        return 1
    print(f"  under {args.limit:.3f}%: a feature difference has to be clearly above this")
    return 0


def _prune(root: Path, keep_days: int, dry_run: bool, quiet: bool) -> tuple[int, int]:
    """Delete runs older than keep_days by their timestamps, and the day directories they leave."""
    if not root.exists():
        if not quiet:
            print(f"visual_regression: nothing to prune ({root} does not exist)")
        return 0, 0

    cutoff = time.time() - keep_days * 86400
    removed = 0
    kept = 0
    for day in sorted(root.iterdir()):
        if not day.is_dir():
            continue
        for run in sorted(day.iterdir()):
            if not run.is_dir():
                continue
            if run.stat().st_mtime < cutoff:
                removed += 1
                if dry_run:
                    print(f"  would remove {run}")
                else:
                    shutil.rmtree(run)
            else:
                kept += 1
        if not dry_run and day.is_dir() and not any(day.iterdir()):
            day.rmdir()

    if not quiet or removed:
        verb = "would remove" if dry_run else "removed"
        print(f"visual_regression: {verb} {removed} run(s), kept {kept} (keep-days {keep_days})")
    return removed, kept


def cmd_prune(args) -> int:
    _prune(Path(args.root), args.keep_days, args.dry_run, quiet=False)
    return 0


def cmd_self_test(_args) -> int:
    Image, ImageDraw, _ = _imaging()
    work = DEFAULT_ROOT / "_self-test"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    plain = Image.new("RGB", (160, 90), (40, 90, 140))
    plain.save(work / "a.png")
    plain.save(work / "b.png")
    marked = plain.copy()
    ImageDraw.Draw(marked).rectangle([60, 30, 99, 59], fill=(250, 20, 20))
    marked.save(work / "c.png")

    same = argparse.Namespace(
        baseline=str(work / "a.png"), candidate=str(work / "b.png"), label="self-identical",
        out=str(work / "same"), root=str(work), crop_margin=8,
    )
    if cmd_pair(same) != 0:
        print("self-test: identical pair failed to render", file=sys.stderr)
        return 1
    report = (work / "same" / "report.md").read_text(encoding="utf-8")
    if "0 / 14400 pixels" not in report:
        print("self-test: identical pair did not report zero", file=sys.stderr)
        return 1

    patch = argparse.Namespace(
        baseline=str(work / "a.png"), candidate=str(work / "c.png"), label="self-patch",
        out=str(work / "patch"), root=str(work), crop_margin=4,
    )
    if cmd_pair(patch) != 0:
        print("self-test: patched pair failed to render", file=sys.stderr)
        return 1
    report = (work / "patch" / "report.md").read_text(encoding="utf-8")
    if "1200 / 14400 pixels" not in report or "(60, 30, 99, 59)" not in report:
        print("self-test: patched pair missed the patch or its box", file=sys.stderr)
        return 1
    for name in ("side-by-side.png", "diff.png", "crop-baseline.png",
                 "crop-candidate.png", "crop-diff.png"):
        if not (work / "patch" / name).exists():
            print(f"self-test: missing artifact {name}", file=sys.stderr)
            return 1

    # Retention reads timestamps, not names: a run merely *called* old is fresh and must survive,
    # and a run whose files are old must go even inside today's directory. Both directions.
    retention = work / "retention"
    stale_stamp = time.time() - 40 * 86400
    old_run = retention / time.strftime("%Y-%m-%d", time.localtime(stale_stamp)) / "old-run"
    old_run.mkdir(parents=True)
    for entry in (old_run, old_run.parent):
        os.utime(entry, (stale_stamp, stale_stamp))
    fresh_run = retention / time.strftime("%Y-%m-%d") / "fresh-run"
    fresh_run.mkdir(parents=True)
    fresh_run.joinpath("side-by-side.png").write_bytes(b"x")
    if cmd_prune(argparse.Namespace(root=str(retention), keep_days=14, dry_run=False)) != 0:
        print("self-test: prune failed", file=sys.stderr)
        return 1
    if old_run.exists():
        print("self-test: prune kept a run past the window", file=sys.stderr)
        return 1
    if not fresh_run.exists():
        print("self-test: prune removed a run inside the window", file=sys.stderr)
        return 1
    if old_run.parent.exists():
        print("self-test: prune left an empty day directory", file=sys.stderr)
        return 1

    shutil.rmtree(work)
    print("self-test: ok (identical green, patch red at the right box, prune kept the fresh run)")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="visual_regression", description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    pair = sub.add_parser("pair", help="side-by-side, amplified diff, native-resolution crops")
    pair.add_argument("--baseline", required=True)
    pair.add_argument("--candidate", required=True)
    pair.add_argument("--label", default="visual")
    pair.add_argument("--out", default=None)
    pair.add_argument("--root", default=str(DEFAULT_ROOT))
    pair.add_argument("--crop-margin", type=int, default=32)
    pair.add_argument("--keep-days", type=int, default=DEFAULT_KEEP_DAYS,
                      help="age past which older runs are deleted before writing this one")
    pair.set_defaults(func=cmd_pair)

    noise = sub.add_parser("noise", help="measure the noise floor between two shots of one state")
    noise.add_argument("--a", required=True)
    noise.add_argument("--b", required=True)
    noise.add_argument("--limit", type=float, default=0.05, help="percent considered reproducible")
    noise.set_defaults(func=cmd_noise)

    prune = sub.add_parser("prune", help="delete runs older than --keep-days")
    prune.add_argument("--root", default=str(DEFAULT_ROOT))
    prune.add_argument("--keep-days", type=int, default=DEFAULT_KEEP_DAYS)
    prune.add_argument("--dry-run", action="store_true")
    prune.set_defaults(func=cmd_prune)

    self_test = sub.add_parser("self-test", help="check the artifacts and the verdicts behave")
    self_test.set_defaults(func=cmd_self_test)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
