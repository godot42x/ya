#!/usr/bin/env python3
"""Generator coverage for [YaMaterialParams].

A marked constant-buffer struct gets a <stem>.material.h companion: the
constexpr parameter table (name, kind, offset, size) plus the external
reflection block. Array and struct fields stay out of both. An unmarked
uniform buffer gets no companion, and a stale one is removed.
"""

from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

SHADER_DIR = Path(__file__).resolve().parent
REPO = SHADER_DIR.parents[1]
sys.path.insert(0, str(SHADER_DIR))

import slang_gen_header as gen  # noqa: E402

SLANG_ROOT = REPO / "Engine" / "Shader" / "Slang"

MARKED = """
#include "Common/MaterialParams.slang"

struct FrameData
{
    float4x4 viewProj;
};

struct TextureParams
{
    bool bEnable;
    float scale;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData> uFrame;

[YaMaterialParams]
struct ParamsData
{
    float3 albedo;
    float  metallic;
    float3 emissiveFactor;
    float  alphaCutoff;
    int    alphaMode;
    float2 uvScale;
    float4x4 transform;
    TextureParams textures[4];
};

[[vk::binding(0, 2)]] ConstantBuffer<ParamsData> uParams;

[shader("fragment")]
float4 fragMain() : SV_Target
{
    float4 pos = uFrame.viewProj[0];
    float4 tint = float4(uParams.albedo, uParams.metallic);
    tint += float4(uParams.emissiveFactor, uParams.alphaCutoff + float(uParams.alphaMode));
    tint += float4(uParams.uvScale, uParams.transform[0][0], float(uParams.textures[0].bEnable));
    return pos + tint;
}
"""

UNMARKED = MARKED.replace("[YaMaterialParams]\n", "")

TYPE_NAME = "ya::slang_types::marked::ParamsData"


def _vector(element: str, count: int) -> dict:
    return {
        "kind": "vector",
        "elementCount": count,
        "elementType": {"kind": "scalar", "scalarType": element},
    }


SYNTHETIC = {
    "kind": "struct",
    "name": "SyntheticParamsData",
    "userAttribs": [{"name": "YaMaterialParams", "arguments": []}],
    "fields": [
        {"name": "albedo", "type": _vector("float32", 4), "binding": {"offset": 0, "size": 16}},
        {"name": "metallic", "type": {"kind": "scalar", "scalarType": "float32"},
         "binding": {"offset": 16, "size": 4}},
        {"name": "alphaMode", "type": {"kind": "scalar", "scalarType": "int32"},
         "binding": {"offset": 20, "size": 4}},
        {"name": "enabled", "type": {"kind": "scalar", "scalarType": "bool"},
         "binding": {"offset": 24, "size": 4}},
        {"name": "uvScale", "type": _vector("float32", 2), "binding": {"offset": 28, "size": 8}},
        {"name": "emissiveFactor", "type": _vector("float32", 3),
         "binding": {"offset": 40, "size": 12}},
        {"name": "boneIDs", "type": _vector("int32", 3), "binding": {"offset": 52, "size": 12}},
        {"name": "transform", "type": {"kind": "matrix", "columnCount": 4, "rowCount": 4,
                                       "elementType": {"kind": "scalar", "scalarType": "float32"}},
         "binding": {"offset": 64, "size": 64}},
        {"name": "flags", "type": {"kind": "scalar", "scalarType": "uint32"},
         "binding": {"offset": 128, "size": 4}},
        {"name": "textures", "type": {"kind": "array", "elementCount": 4,
                                      "elementType": {"kind": "struct", "name": "TextureParams"}},
         "binding": {"offset": 144, "size": 128}},
        {"name": "nested", "type": {"kind": "struct", "name": "NestedParams"},
         "binding": {"offset": 272, "size": 16}},
    ],
}

TABLE_ROW = re.compile(
    r'\{"(?P<name>[^"]+)", EParamKind::(?P<kind>[A-Za-z0-9]+), '
    r"static_cast<std::uint32_t>\(SLANG_OFFSETOF\((?P<type>[^,]+), (?P<field>[A-Za-z0-9_]+)\)\), "
    r'(?P<size>[0-9]+)\},'
)


def _generate(source: str, name: str, output_dir: Path) -> tuple[str, Path]:
    slang_file = output_dir / f"{name}.slang"
    slang_file.write_text(source, encoding="utf-8")
    # Headers and meta share this scratch dir; SPIR-V is not needed here, so the
    # generator keeps it in its own temp dir and removes it.
    gen._process_one_slang(
        slang_file,
        output_dir,
        "ya::slang_types",
        "fragMain",
        True,
        [SLANG_ROOT, output_dir],
        output_dir,
        meta_dir=output_dir,
    )
    header = output_dir / f"{name}.slang.h"
    if not header.exists():
        raise SystemExit(f"no header generated for {name}")
    return header.read_text(encoding="utf-8"), output_dir / f"{name}.material.h"


def _table_rows(text: str) -> list[tuple[str, str, str]]:
    rows = []
    for line in text.splitlines():
        match = TABLE_ROW.search(line)
        if match is None:
            continue
        if match.group("name") != match.group("field"):
            raise SystemExit(f"table row names disagree: {line}")
        rows.append((match.group("name"), match.group("kind"), match.group("size")))
    return rows


def _reflection_fields(text: str, type_name: str) -> list[tuple[str, str]]:
    begin = text.find(f"YA_REFLECT_BEGIN_EXTERNAL({type_name})")
    if begin < 0:
        raise SystemExit(f"no external reflection block for {type_name}")
    end = text.find("YA_REFLECT_END_EXTERNAL()", begin)
    if end < 0:
        raise SystemExit(f"unterminated external reflection block for {type_name}")
    block = text[begin:end]
    fields = []
    for line in block.splitlines():
        match = re.match(r"YA_REFLECT_FIELD\(([A-Za-z0-9_]+)(?:, (.*))?\)$", line.strip())
        if match is None:
            continue
        fields.append((match.group(1), (match.group(2) or "").strip()))
    return fields


def _check_synthetic() -> None:
    text = gen.gen_material_params_header(
        [SYNTHETIC], "ya::test::MaterialParams", "Synthetic.slang.h"
    )
    expected = [
        ("albedo", "Vec4", "16"),
        ("metallic", "Float", "4"),
        ("alphaMode", "Int", "4"),
        ("enabled", "Bool", "4"),
        ("uvScale", "Vec2", "8"),
        ("emissiveFactor", "Vec3", "12"),
        ("boneIDs", "Other", "12"),
        ("transform", "Mat4", "64"),
        ("flags", "Other", "4"),
    ]
    rows = _table_rows(text)
    if rows != expected:
        raise SystemExit(f"table rows are {rows}, expected {expected}")
    for skipped in ("textures", "nested"):
        if re.search(rf'"{skipped}"', text):
            raise SystemExit(f"{skipped} was emitted into the companion")
    for needle in (
        "#pragma once",
        '#include "Synthetic.slang.h"',
        '#include "Core/Reflection/Reflection.h"',
        "namespace ya::material_types",
        "inline constexpr std::array<FParamDesc, 0> kParamsOf{};",
        "inline constexpr std::array<FParamDesc, 9> kParamsOf<ya::test::MaterialParams::SyntheticParamsData>",
        "YA_REFLECT_BEGIN_EXTERNAL(ya::test::MaterialParams::SyntheticParamsData)",
        "YA_REFLECT_END_EXTERNAL()",
    ):
        if needle not in text:
            raise SystemExit(f"missing {needle!r} in:\n{text}")
    for name, _kind, _size in rows:
        offset = f"SLANG_OFFSETOF(ya::test::MaterialParams::SyntheticParamsData, {name})"
        if offset not in text:
            raise SystemExit(f"row for {name} does not use {offset}")

    fields = _reflection_fields(text, "ya::test::MaterialParams::SyntheticParamsData")
    if [name for name, _facet in fields] != [name for name, _kind, _size in rows]:
        raise SystemExit(f"reflection order {fields} differs from table order {rows}")
    facets = dict(fields)
    expected_facets = {"albedo": ".color()", "emissiveFactor": ".color()"}
    for name, _kind, _size in rows:
        if facets.get(name, "") != expected_facets.get(name, ""):
            raise SystemExit(f"facet for {name} is {facets.get(name)!r}")


def _check_collect() -> None:
    ubo = {
        "kind": "constantBuffer",
        "elementType": {
            "kind": "struct",
            "name": "ParamsData",
            "fields": SYNTHETIC["fields"],
        },
    }
    unmarked = {"parameters": [{"type": ubo}]}
    if gen.collect_material_param_structs(unmarked):
        raise SystemExit("an unmarked constant buffer was collected")
    ubo["elementType"]["userAttribs"] = [{"name": "YaMaterialParams", "arguments": []}]
    marked = {"parameters": [{"type": ubo}]}
    collected = gen.collect_material_param_structs(marked)
    if [node["name"] for node in collected] != ["ParamsData"]:
        raise SystemExit(f"marked constant buffer was not collected: {collected}")


def _check_material_enum_table() -> None:
    gen.extract_enums(
        "[YaMaterialEnum]\nenum EAlphaMode : int { OPAQUE = 0, MASK = 1, BLEND = 2 };\n"
        "enum EOther { A = 0 };\n"
    )
    marked = [enum_info for enum_info in gen.SLANG_ENUMS if enum_info.get("material_enum")]
    if [enum_info["name"] for enum_info in marked] != ["EAlphaMode"]:
        raise SystemExit(f"material enum extraction is {marked}")

    text = gen.gen_material_params_header(
        [SYNTHETIC],
        "ya::test::MaterialParams",
        "Synthetic.slang.h",
        marked,
    )
    for needle in (
        "#include <optional>",
        "namespace ya::test::MaterialParams",
        "struct FMaterialEnumValue",
        "inline constexpr std::array<FMaterialEnumValue, 3> kEAlphaModeValues{{",
        '{"OPAQUE", 0},',
        '{"MASK", 1},',
        '{"BLEND", 2},',
        "inline std::optional<std::int32_t> parseAlphaMode(std::string_view text)",
        "return std::nullopt;",
    ):
        if needle not in text:
            raise SystemExit(f"missing {needle!r} in enum table output")

    plain = gen.gen_material_params_header(
        [SYNTHETIC], "ya::test::MaterialParams", "Synthetic.slang.h"
    )
    if "FMaterialEnumValue" in plain:
        raise SystemExit("enum helpers emitted without a material enum")


def main() -> None:
    _check_synthetic()
    _check_collect()
    _check_material_enum_table()

    with tempfile.TemporaryDirectory(prefix="ya-material-params-") as tmp:
        output_dir = Path(tmp)
        header, material = _generate(MARKED, "marked", output_dir)
        if not material.exists():
            raise SystemExit("marked shader produced no material companion")
        text = material.read_text(encoding="utf-8")
        rows = _table_rows(text)
        expected = [
            ("albedo", "Vec3", "12"),
            ("metallic", "Float", "4"),
            ("emissiveFactor", "Vec3", "12"),
            ("alphaCutoff", "Float", "4"),
            ("alphaMode", "Int", "4"),
            ("uvScale", "Vec2", "8"),
            ("transform", "Mat4", "64"),
        ]
        if rows != expected:
            raise SystemExit(f"generated rows are {rows}, expected {expected}")
        if "textures" in text:
            raise SystemExit("array field textures was emitted")
        if f'#include "marked.slang.h"' not in text:
            raise SystemExit("companion does not include its slang header")
        if f"kParamsOf<{TYPE_NAME}>" not in text:
            raise SystemExit("companion has no table for the marked type")
        if "struct alignas(16) ParamsData" not in header:
            raise SystemExit("marked UBO is missing from the slang header")
        if f"YA_REFLECT_BEGIN_EXTERNAL({TYPE_NAME})" not in text:
            raise SystemExit("companion has no external reflection block")
        if [name for name, _facet in _reflection_fields(text, TYPE_NAME)] != [
            name for name, _kind, _size in rows
        ]:
            raise SystemExit("reflection order differs from table order")

        _header, unmarked_material = _generate(UNMARKED, "unmarked", output_dir)
        if unmarked_material.exists():
            raise SystemExit("unmarked shader produced a material companion")

        # Removing the marker must also remove the companion it used to produce.
        _generate(UNMARKED, "marked", output_dir)
        if material.exists():
            raise SystemExit("stale material companion was not removed")

    print("material parameter header generation: ok")


if __name__ == "__main__":
    main()
