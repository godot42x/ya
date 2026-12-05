"""World-space voxel probe reports.

The engine writes `voxels.json`; this module only reads it and draws.
Measurement stays inside the engine: reading 8-bit PNGs back and rebuilding
matrices would put error between the renderer and the numbers.

Format (plain JSON, deliberately readable):

    {
      "voxelSizeMm": 100.0,
      "origin": [-6.0, 0.0, 58.0],
      "frameCount": 120,
      "voxels": [
        {"cell": [-60, 0, 9], "lum": [0.51, 0.50, 0.50, ...]},
        ...
      ]
    }

`cell` is an integer grid coordinate: world = origin + (cell + 0.5) * voxelSize.
`lum` holds one linear-HDR luminance per captured frame (-1 means the voxel was
not observed in that frame). Ten centimetre cells keep this file at a few
megabytes for a 12 m square, which is why it needs no binary encoding.
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

import numpy as np


@dataclass
class Voxels:
    frames: int
    size_m: float
    origin: np.ndarray
    cells: np.ndarray
    luminance: np.ndarray
    observed: np.ndarray

    def world(self) -> np.ndarray:
        return self.origin + (self.cells.astype(np.float64) + 0.5) * self.size_m


LUMINANCE_FLOOR = 0.05


def read_voxels(path: Path) -> Voxels:
    document = json.loads(Path(path).read_text(encoding="utf-8"))
    frames = int(document["frameCount"])
    size_m = float(document["voxelSizeMm"]) / 1000.0
    origin = np.array(document["origin"], dtype=np.float64)

    entries = document["voxels"]
    if not entries:
        raise ValueError(f"{path}: no voxels")
    cells = np.array([entry["cell"] for entry in entries], dtype=np.int32)
    luminance = np.array([entry["lum"] for entry in entries], dtype=np.float32)
    if luminance.shape[1] != frames:
        raise ValueError(f"{path}: lum width {luminance.shape[1]} != frameCount {frames}")

    observed = luminance >= 0.0
    return Voxels(frames=frames, size_m=size_m, origin=origin, cells=cells,
                  luminance=luminance, observed=observed)


def flicker_and_coverage(voxels: Voxels) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return (flicker, coverage, mean). Unobserved frames are excluded, so a
    voxel seen once is not mistaken for a stable one."""
    masked = np.where(voxels.observed, voxels.luminance, np.nan)
    with np.errstate(invalid="ignore"):
        low = np.nanmin(masked, axis=1)
        high = np.nanmax(masked, axis=1)
        mean = np.nanmean(masked, axis=1)
    coverage = voxels.observed.sum(axis=1)
    # A dark voxel divides by almost nothing and reports an enormous ratio for a
    # single 1/255 step. Floor the denominator so the number means what it says:
    # change relative to a visible amount of light.
    denominator = np.maximum(np.abs(mean), LUMINANCE_FLOOR)
    flicker = np.where(coverage >= 2, (high - low) / denominator, 0.0)
    return flicker.astype(np.float32), coverage, mean.astype(np.float32)


def _top_down(values: np.ndarray, cells: np.ndarray, fill: float) -> np.ndarray:
    """Image over the XZ footprint; +Z points up, so the image is flipped."""
    xs = cells[:, 0]
    zs = cells[:, 2]
    image = np.full((int(zs.max() - zs.min()) + 1, int(xs.max() - xs.min()) + 1),
                    fill, dtype=np.float32)
    image[zs - zs.min(), xs - xs.min()] = values
    return np.flipud(image)


def report(directory: Path, flicker_threshold: float = 0.10, expected_cascades: int | None = None) -> dict:
    from PIL import Image
    from ya_tools.diagnostics.shadow import require_expected_cascades

    directory = Path(directory)
    require_expected_cascades(directory, expected_cascades)
    voxels = read_voxels(directory / "voxels.json")
    flicker, coverage, mean = flicker_and_coverage(voxels)

    measurable = coverage >= 2
    flips = measurable & (flicker >= flicker_threshold)
    summary = {
        "frames": int(voxels.frames),
        "voxelMm": float(voxels.size_m * 1000.0),
        "voxels": int(coverage.size),
        "covered": int((coverage >= 1).sum()),
        "measurable": int(measurable.sum()),
        "flickering": int(flips.sum()),
        "flickerShare": float(flips.sum() / max(measurable.sum(), 1)),
        "maxFlicker": float(flicker.max()) if flicker.size else 0.0,
        "threshold": float(flicker_threshold),
    }

    def save(name: str, array: np.ndarray, scale: float) -> None:
        image = np.clip(array * scale, 0.0, 1.0)
        Image.fromarray((image * 255.0).astype(np.uint8)).save(directory / name)

    save("world_luminance.png", _top_down(mean, voxels.cells, 0.0), 1.0)
    save("world_coverage.png", _top_down(coverage.astype(np.float32), voxels.cells, 0.0), 8.0)
    save("world_flicker.png", _top_down(flicker, voxels.cells, 0.0), 1.0)

    (directory / "report.json").write_text(json.dumps(summary, indent=1))
    return summary