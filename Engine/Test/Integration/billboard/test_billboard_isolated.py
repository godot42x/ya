"""Billboard isolated regression assertions (see run_billboard_isolated.py).

Drives the editor instance the runner started through the shared control client
(Script/ya_tools/control): native automation methods only, no local socket and no
duplicated reply handling.
"""

import argparse
import os
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parents[4] / "Script"
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ya_tools.control import RpcClient  # noqa: E402

PROBE_TEXTURE = "Engine://Content/TestTextures/icons8-light-64.png"


def texture_hint(entry: dict) -> str | None:
    texture_ref = entry["components"]["BillboardComponent"].get("image", {}).get("textureRef", {})
    return texture_ref.get("hint") if isinstance(texture_ref, dict) else None


def main() -> int:
    parser = argparse.ArgumentParser(description="Billboard isolated regression")
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--screenshot", required=True)
    args = parser.parse_args()

    client = RpcClient(args.port)

    print("1. configure both light billboards to the probe texture")
    for key, value in (("lightBillboards.point.texturePath", PROBE_TEXTURE),
                       ("lightBillboards.point.screenSizePixels", 48.0),
                       ("lightBillboards.directional.texturePath", PROBE_TEXTURE),
                       ("lightBillboards.directional.screenSizePixels", 54.0)):
        client.method("set_editor_config_value", {"key": key, "value": value})

    client.command("scene.load", {"path": "Example/HelloMaterial/Content/Scenes/BillboardProbe.scene.json"})
    scene = client.command("scene.get_active") or {}
    print(f"   scene={scene.get('name')} entities={scene.get('entityCount')}")

    print("2. query billboard components")
    billboards = client.command("entity.query", {"with": ["BillboardComponent"]})
    print(f"   count={len(billboards)}")

    # A light-managed billboard is a generated companion of its light: companionOf
    # names the light that owns it. Both lights are configured to PROBE_TEXTURE above,
    # so every companion must carry that texture -- one assertion over the set, not
    # the same literal checked twice.
    managed = [entry for entry in billboards if entry.get("companionOf")]
    if len(managed) < 2:
        raise RuntimeError(f"expected at least two light-managed billboards, got {len(managed)}")
    texture_paths = {texture_hint(entry) for entry in managed}
    if texture_paths != {PROBE_TEXTURE}:
        raise RuntimeError(
            f"light billboards do not use the configured texture: {sorted(map(str, texture_paths))}")

    print("3. focus camera on point light")
    lights = client.command("entity.query", {"with": ["PointLightComponent"]})
    if not lights:
        raise RuntimeError("the regression scene has no point light")
    client.method("set_editor_camera", {"look_at": lights[0]["worldPosition"], "distance": 4.0,
                                        "height_offset": 0.5})

    print("4. wait for linkage and render warmup")
    time.sleep(1.0)

    print("5. capture viewport screenshot")
    # The client deadline has to outlast the engine's warmup frames.
    shot = client.method("capture_screenshot",
                         {"path": args.screenshot, "target": "viewport", "warmup_frames": 45},
                         timeout=30.0)
    print(f"   screenshot={shot.get('path')}")

    screenshot_path = shot.get("path") or args.screenshot
    if not os.path.exists(screenshot_path):
        raise RuntimeError(f"screenshot was not written: {screenshot_path}")
    if os.path.getsize(screenshot_path) <= 0:
        raise RuntimeError(f"screenshot is empty: {screenshot_path}")

    print("6. quit")
    client.method("quit")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise
