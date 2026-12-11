#!/usr/bin/env python3
"""Generate the R4 scale scene: 64x64, three layers, 20 NPCs.

Deterministic (fixed seed), so the measurement fixture is reproducible:
    python3 Example/2DRpgPrototype/Tools/make_scale_scene.py
writes Content/Scenes/TownLarge.scene.json.

It is a measurement fixture, not a hand-authored map: the editor can open and
edit it, and running this script again overwrites it. Layer cells are written
inline (one line per layer) so the 64x64 arrays stay reviewable; everything
else is ordinary indented JSON.

Tile indices are Tiny Town indices; a cell value is tile + 1 (0 = empty).
"""
from __future__ import annotations

import json
import random
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]          # Example/2DRpgPrototype
SCENE = ROOT / "Content/Scenes/TownLarge.scene.json"

WIDTH, HEIGHT = 64, 64
NPC_COUNT = 20
# Overridable for the scale curve (see main): the committed fixture is 64x64
# with 20 NPCs, a smaller map is generated on demand for the same measurement.
_CURRENT_SIZE = [WIDTH, HEIGHT]
_CURRENT_NPCS = [NPC_COUNT]

# Tile indices in tiny_town.png (12x11 atlas).
GRASS = 0
BUSH, MUSHROOM = 1, 2
TREE_CANOPY, TREE_TRUNK = 4, 16
SIGN = 5
FENCE = 81

CLEAR_RADIUS = 2

HERO_SHEET = "ProjectContent://Textures/hero_walk.png"
ATLAS_TILESET = "ProjectContent://Tilesets/town.yatileset.json"
STAND_DOWN_FRAME = (1 / 3, 0.0, 2 / 3, 0.25)

# hero_walk.png is a 3x4 grid (left foot, stand, right foot; down, left, right,
# up). The clips live in Content/Animations, not in the scene. Player walks;
# NPCs only idle. Both start on idle_down.
HERO_ANIMATION = "ProjectContent://Animations/Hero.yaanim.json"
NPC_ANIMATION = "ProjectContent://Animations/Npc.yaanim.json"


def script_reference(spelling: str) -> dict:
    """Scene wire form of a script asset: its sidecar uuid plus the editor path."""
    source = ROOT / "Content" / spelling.removeprefix("ProjectContent://")
    meta = source.with_name(source.name + ".ya-meta.json")
    return {"uuid": json.loads(meta.read_text(encoding="utf-8"))["uuid"], "hint": spelling}


def hero_animation(walks: bool) -> dict:
    return {
        "animation": {"__base__": {"AssetRefBase": {"_path": HERO_ANIMATION if walks else NPC_ANIMATION}}},
        "clip": "idle_down",
    }


def player_cell() -> tuple[int, int]:
    """Centre cell. An even edge lands on index size/2, the cell just past the
    geometric centre, which is still inside the map."""
    return (WIDTH // 2, HEIGHT // 2)


def map_origin() -> tuple[float, float]:
    """TilemapGround's local (0, 0) in world space. Cell indices are not world
    positions: the map is centred on the origin, so cell (0, 0) sits at
    (-width/2, -height/2)."""
    return (-(WIDTH / 2.0), -(HEIGHT / 2.0))


def cell_world(cell_x: int, cell_y: int, z: float) -> tuple[float, float, float]:
    origin_x, origin_y = map_origin()
    return (origin_x + cell_x + 0.5, origin_y + cell_y + 0.5, z)


def solid_tile_indices() -> set[int]:
    tileset = json.loads((ROOT / "Content/Tilesets/town.yatileset.json").read_text(encoding="utf-8"))
    return {int(tile) for tile in tileset["solid"]}


def cell_is_solid(layers: tuple[list[int], ...], solid: set[int], x: int, y: int) -> bool:
    for layer in layers:
        value = layer[y * WIDTH + x]
        if value > 0 and (value - 1) in solid:
            return True
    return False


def in_clear_zone(x: int, y: int) -> bool:
    centre = player_cell()
    return abs(x - centre[0]) <= CLEAR_RADIUS and abs(y - centre[1]) <= CLEAR_RADIUS


def build_layers() -> tuple[list[int], list[int], list[int]]:
    rng = random.Random(20260930)
    ground = [GRASS + 1] * (WIDTH * HEIGHT)
    decor = [0] * (WIDTH * HEIGHT)
    overlay = [0] * (WIDTH * HEIGHT)

    def put(layer: list[int], x: int, y: int, tile: int) -> None:
        layer[y * WIDTH + x] = tile + 1

    # A fence ring one cell inside the border. Off-map is solid already; the
    # fence gives the edge a face.
    for x in range(1, WIDTH - 1):
        put(decor, x, 1, FENCE)
        put(decor, x, HEIGHT - 2, FENCE)
    for y in range(1, HEIGHT - 1):
        put(decor, 1, y, FENCE)
        put(decor, WIDTH - 2, y, FENCE)

    # Tree clusters: trunk on decor, canopy on overlay. Overlay's layerOffset
    # paints the crown after the player, so the player walks behind it.
    trees = 0
    for _ in range(max(20, WIDTH * HEIGHT // 16)):
        x = rng.randrange(3, WIDTH - 3)
        y = rng.randrange(3, HEIGHT - 3)
        if in_clear_zone(x, y) or decor[y * WIDTH + x] != 0:
            continue
        put(decor, x, y, TREE_TRUNK)
        put(overlay, x, y, TREE_CANOPY)
        trees += 1

    # Undergrowth on the free decor cells.
    for _ in range(max(20, WIDTH * HEIGHT // 12)):
        x = rng.randrange(3, WIDTH - 3)
        y = rng.randrange(3, HEIGHT - 3)
        if in_clear_zone(x, y) or decor[y * WIDTH + x] != 0:
            continue
        put(decor, x, y, BUSH if rng.random() < 0.7 else MUSHROOM)

    for fx, fy in ((0.125, 0.125), (0.19, 0.63), (0.75, 0.19), (0.63, 0.75)):
        x = max(2, min(WIDTH - 3, int(WIDTH * fx)))
        y = max(2, min(HEIGHT - 3, int(HEIGHT * fy)))
        if decor[y * WIDTH + x] == 0:
            put(decor, x, y, SIGN)

    print(f"painted cells: ground={sum(1 for v in ground if v)} "
          f"decor={sum(1 for v in decor if v)} overlay={sum(1 for v in overlay if v)} (trees={trees})")
    return ground, decor, overlay


# (0, 0) is the quad's bottom-left. y = 1/3 on a 1.5-tall sprite puts the
# bottom edge half a cell below the entity, so an entity on the cell centre
# stands with its feet on the cell's bottom edge.
CHARACTER_PIVOT = (0.5, 1 / 3)


def sprite_entity(entity_id: int, name: str, position: tuple[float, float, float],
                  texture: str, uv_rect: tuple[float, float, float, float],
                  size: tuple[float, float], tint: tuple[float, float, float, float],
                  script: str, animation: dict | None = None,
                  pivot: tuple[float, float] | None = None,
                  b_y_sort: bool = False) -> dict:
    entity = {
        "id": entity_id,
        "name": name,
        "components": {
            "TransformComponent": {
                "_position": list(position),
                "_rotation": [0.0, 0.0, 0.0],
                "_scale": [1.0, 1.0, 1.0],
            },
            "Sprite2DComponent": {
                "bVisible": True,
                "image": {
                    "bEnable": True,
                    "samplerConfig": {"addressMode": "ClampToEdge", "filterMode": "Nearest"},
                    "textureRef": {"__base__": {"AssetRefBase": {"_path": texture}}},
                    "uvOffset": [0.0, 0.0],
                    "uvRotation": 0.0,
                    "uvScale": [1.0, 1.0],
                },
                "size": list(size),
                **({"pivot": list(pivot)} if pivot is not None else {}),
                "uvRect": list(uv_rect),
                "bFlipU": False,
                "bFlipV": False,
                "tint": list(tint),
                "layer": 0,
                "sortOrder": 0,
                **({"bYSort": True} if b_y_sort else {}),
                "pickId": 0,
            },
            "LuaScriptComponent": {"scripts": [{"enabled": True, "script": script_reference(script)}]},
        },
    }
    if animation is not None:
        components = entity["components"]
        entity["components"] = {
            key: value for key, value in (
                list(components.items())[:2]
                + [("SpriteAnimationComponent", animation)]
                + list(components.items())[2:])
        }
    return entity


def camera_entity() -> dict:
    cell_x, cell_y = player_cell()
    return {
        "id": 1001,
        "name": "Camera",
        "components": {
            "TransformComponent": {
                "_position": list(cell_world(cell_x, cell_y, 24.0)),
                "_rotation": [0.0, 0.0, 0.0],
                "_scale": [1.0, 1.0, 1.0],
            },
            "CameraComponent": {
                "bPrimary": True,
                "_projection": "Orthographic",
                "_orthoHalfHeight": 8.0,
                "_pixelPerfect": True,
                "_pixelsPerUnit": 16.0,
                "_referenceHeightPx": 192.0,
                "_fov": 45.0,
                "_aspectRatio": 1.7777778,
                "_nearClip": 0.1,
                "_farClip": 100.0,
                "_fixedAspectRatio": False,
                "_distance": 24.0,
                "_focusPoint": [0.0, 0.0, 0.0],
            },
            "LuaScriptComponent": {"scripts": [{"enabled": True, "script": script_reference("ProjectContent://Scripts/FollowCamera.lua")}]},
        },
    }


def tilemap_entity(ground: list[int], decor: list[int], overlay: list[int]) -> dict:
    return {
        "id": 2000,
        "name": "TilemapGround",
        "components": {
            "TransformComponent": {
                "_position": [map_origin()[0], map_origin()[1], 0.0],
                "_rotation": [0.0, 0.0, 0.0],
                "_scale": [1.0, 1.0, 1.0],
            },
            "TilemapComponent": {
                "tileset": {"__base__": {"AssetRefBase": {"_path": ATLAS_TILESET}}},
                "cellSize": [1.0, 1.0],
                "width": WIDTH,
                "height": HEIGHT,
                "layers": [
                    {"name": "Ground", "zOffset": 0.0, "cells": "@@GROUND@@"},
                    {"name": "Decor", "zOffset": 0.03, "cells": "@@DECOR@@"},
                    {"name": "Overlay", "zOffset": 0.2, "layerOffset": 1, "cells": "@@OVERLAY@@"},
                ],
                "layer": 0,
            },
        },
    }


def build_entities() -> tuple[list[dict], tuple[list[int], list[int], list[int]]]:
    ground, decor, overlay = build_layers()
    layers = (ground, decor, overlay)
    solid = solid_tile_indices()
    spawn = player_cell()
    entities: list[dict] = [
        camera_entity(),
        sprite_entity(1021, "Player", cell_world(spawn[0], spawn[1], 0.1), HERO_SHEET, STAND_DOWN_FRAME,
                      (1.0, 1.5), (1.0, 1.0, 1.0, 1.0), "ProjectContent://Scripts/Player.lua", hero_animation(True),
                      CHARACTER_PIVOT, True),
    ]

    rng = random.Random(7)
    for index in range(NPC_COUNT):
        x = 6 + (index * 3) % (WIDTH - 12)
        y = 6 + (index * 5 + rng.randrange(0, 3)) % (HEIGHT - 12)
        # The clear disc around the player, and any solid tile (tree, fence),
        # are not a place to stand. The same step the clear-zone loop used.
        steps = 0
        while in_clear_zone(x, y) or cell_is_solid(layers, solid, x, y):
            y = (y + 1) % (HEIGHT - 12) + 6
            steps += 1
            if steps > HEIGHT:
                raise SystemExit(f"no walkable cell for Npc{index + 1}")
        tint = (0.55 + 0.25 * ((index % 3) / 2.0), 0.7 + 0.2 * (index % 2), 1.0, 1.0)
        entities.append(sprite_entity(1100 + index, f"Npc{index + 1}", cell_world(x, y, 0.1),
                                      HERO_SHEET, STAND_DOWN_FRAME, (1.0, 1.5), tint,
                                      "ProjectContent://Scripts/Npc.lua", hero_animation(False),
                                      CHARACTER_PIVOT, True))

    entities.append(tilemap_entity(ground, decor, overlay))
    return entities, (ground, decor, overlay)


def main() -> None:
    global WIDTH, HEIGHT, NPC_COUNT, SCENE
    import argparse

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--size", type=int, default=64, help="map edge in cells (default 64)")
    parser.add_argument("--npcs", type=int, default=20, help="villager count (default 20)")
    parser.add_argument("--out", type=Path, default=SCENE, help="scene path to write")
    args = parser.parse_args()
    WIDTH = HEIGHT = args.size
    NPC_COUNT = args.npcs
    SCENE = args.out

    entities, (ground, decor, overlay) = build_entities()

    root = {
        "name": "TownLarge",
        "entities": entities,
        "nodeTree": {
            "name": "scene_root",
            "children": [{"name": e["name"], "entityRef": e["id"]} for e in entities],
        },
        "widgetEntries": [
            {
                "entryId": "Dialogue",
                "zOrder": 10,
                "autoMount": True,
                "document": "ProjectContent://UI/Dialogue.yaui.json",
                "rootSlot": {
                    "type": "canvas",
                    "anchorMin": [0.0, 0.0],
                    "anchorMax": [1.0, 1.0],
                    "offset": [0.0, 0.0],
                    "minSize": [0.0, 0.0],
                    "maxSize": [1000000.0, 1000000.0],
                    "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                    "alignmentH": 0,
                    "alignmentV": 0,
                    "widthSizeMode": 0,
                    "heightSizeMode": 0,
                    "pivot": [0.0, 0.0],
                    "preferredSize": [0.0, 0.0],
                    "fixedSize": [0.0, 0.0],
                },
            },
            {
                "entryId": "Inventory",
                "zOrder": 20,
                "autoMount": True,
                "document": "ProjectContent://UI/Inventory.yaui.json",
                "rootSlot": {
                    "type": "canvas",
                    "anchorMin": [0.0, 0.0],
                    "anchorMax": [1.0, 1.0],
                    "offset": [0.0, 0.0],
                    "minSize": [0.0, 0.0],
                    "maxSize": [1000000.0, 1000000.0],
                    "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                    "alignmentH": 0,
                    "alignmentV": 0,
                    "widthSizeMode": 0,
                    "heightSizeMode": 0,
                    "pivot": [0.0, 0.0],
                    "preferredSize": [0.0, 0.0],
                    "fixedSize": [0.0, 0.0],
                },
            },
            {
                "entryId": "Journal",
                "zOrder": 30,
                "autoMount": True,
                "document": "ProjectContent://UI/Journal.yaui.json",
                "rootSlot": {
                    "type": "canvas",
                    "anchorMin": [0.0, 0.0],
                    "anchorMax": [1.0, 1.0],
                    "offset": [0.0, 0.0],
                    "minSize": [0.0, 0.0],
                    "maxSize": [1000000.0, 1000000.0],
                    "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                    "alignmentH": 0,
                    "alignmentV": 0,
                    "widthSizeMode": 0,
                    "heightSizeMode": 0,
                    "pivot": [0.0, 0.0],
                    "preferredSize": [0.0, 0.0],
                    "fixedSize": [0.0, 0.0],
                },
            },
            {
                "entryId": "Settings",
                "zOrder": 50,
                "autoMount": True,
                "document": "ProjectContent://UI/Settings.yaui.json",
                "rootSlot": {
                    "type": "canvas",
                    "anchorMin": [0.0, 0.0],
                    "anchorMax": [1.0, 1.0],
                    "offset": [0.0, 0.0],
                    "minSize": [0.0, 0.0],
                    "maxSize": [1000000.0, 1000000.0],
                    "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                    "alignmentH": 0,
                    "alignmentV": 0,
                    "widthSizeMode": 0,
                    "heightSizeMode": 0,
                    "pivot": [0.0, 0.0],
                    "preferredSize": [0.0, 0.0],
                    "fixedSize": [0.0, 0.0],
                },
            },
            {
                "entryId": "QuestNotice",
                "zOrder": 40,
                "autoMount": True,
                "document": "ProjectContent://UI/QuestNotice.yaui.json",
                "rootSlot": {
                    "type": "canvas",
                    "anchorMin": [0.0, 0.0],
                    "anchorMax": [1.0, 1.0],
                    "offset": [0.0, 0.0],
                    "minSize": [0.0, 0.0],
                    "maxSize": [1000000.0, 1000000.0],
                    "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                    "alignmentH": 0,
                    "alignmentV": 0,
                    "widthSizeMode": 0,
                    "heightSizeMode": 0,
                    "pivot": [0.0, 0.0],
                    "preferredSize": [0.0, 0.0],
                    "fixedSize": [0.0, 0.0],
                },
            },
        ],
    }

    text = json.dumps(root, indent=2)
    for token, cells in (("@@GROUND@@", ground), ("@@DECOR@@", decor), ("@@OVERLAY@@", overlay)):
        text = text.replace(f'"{token}"', "[" + ", ".join(str(v) for v in cells) + "]")
    SCENE.write_text(text + "\n", encoding="utf-8")

    painted = sum(1 for layer in (ground, decor, overlay) for value in layer if value)
    sprites = sum(1 for e in entities if "Sprite2DComponent" in e["components"])
    try:
        shown = SCENE.resolve().relative_to(ROOT.parent.parent)
    except ValueError:
        shown = SCENE
    print(f"wrote {shown}")
    print(f"map {WIDTH}x{HEIGHT} x3 layers, painted cells={painted}, sprite entities={sprites}")


if __name__ == "__main__":
    main()
