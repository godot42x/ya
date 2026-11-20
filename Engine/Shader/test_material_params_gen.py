#!/usr/bin/env python3
"""Generator coverage for [YaMaterialParams].

A marked constant-buffer struct gets a <stem>.material.h companion: the
external reflection block plus enum reflection for [YaMaterialEnum]. Array and
struct fields stay out of the reflection block. An unmarked uniform buffer gets
no companion, and a stale one is removed.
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
        "albedo",
        "metallic",
        "alphaMode",
        "enabled",
        "uvScale",
        "emissiveFactor",
        "boneIDs",
        "transform",
        "flags",
    ]
    fields = _reflection_fields(text, "ya::test::MaterialParams::SyntheticParamsData")
    if [name for name, _facet in fields] != expected:
        raise SystemExit(f"reflection fields are {fields}, expected {expected}")
    facets = dict(fields)
    expected_facets = {"albedo": ".color()", "emissiveFactor": ".color()"}
    for name in expected:
        if facets.get(name, "") != expected_facets.get(name, ""):
            raise SystemExit(f"facet for {name} is {facets.get(name)!r}")
    for skipped in ("textures", "nested"):
        if re.search(rf'"{skipped}"', text):
            raise SystemExit(f"{skipped} was emitted into the companion")
    for needle in (
        "#pragma once",
        '#include "Synthetic.slang.h"',
        '#include "Core/Reflection/Reflection.h"',
        "YA_REFLECT_BEGIN_EXTERNAL(ya::test::MaterialParams::SyntheticParamsData)",
        "YA_REFLECT_END_EXTERNAL()",
    ):
        if needle not in text:
            raise SystemExit(f"missing {needle!r} in:\n{text}")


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
        "YA_REFLECT_ENUM_BEGIN(ya::test::MaterialParams::EAlphaMode)",
        "YA_REFLECT_ENUM_VALUE(OPAQUE)",
        "YA_REFLECT_ENUM_VALUE(MASK)",
        "YA_REFLECT_ENUM_VALUE(BLEND)",
        "YA_REFLECT_ENUM_END()",
    ):
        if needle not in text:
            raise SystemExit(f"missing {needle!r} in enum reflection output")



def _check_authoring_header() -> None:
    source = """
enum ETextureSlot
{
    Albedo = 0,
    AO = 1,
    Count = 2,
};

struct TextureParams
{
    bool bEnable;
};

[YaMaterialParams]
struct DemoParamsData
{
    float3 albedo = float3(1.0);
    float  roughness = 0.5;
    ETextureSlot mode = ETextureSlot::Albedo;
    TextureParams textures[ETextureSlot::Count];
};

[YaMaterialAuthoring]
struct DemoParamsAuthoring
{
    bool doubleSided = false;
};
"""
    with tempfile.TemporaryDirectory(prefix="ya-material-authoring-") as tmp:
        path = Path(tmp) / "Demo.authoring.h"
        if not gen.generate_authoring_header(path, source):
            raise SystemExit("authoring header was not generated")
        text = path.read_text(encoding="utf-8")
        for needle in (
            "struct YA_RESOURCE_CORE_API FDemoFamilyParams",
            'static constexpr const char* familyName = "demo";',
            "YA_REFLECT_FIELD(albedo, .color())",
            "YA_REFLECT_FIELD(roughness)",
            "YA_REFLECT_FIELD(mode)",
            "YA_REFLECT_FIELD(albedoSlot)",
            "YA_REFLECT_FIELD(aoSlot)",
            "YA_REFLECT_FIELD(doubleSided)",
            "glm::vec3 albedo{glm::vec3(1.0f)};",
            "float roughness{0.5f};",
            'std::string mode{"Albedo"};',
            "TextureSlot albedoSlot;",
            "TextureSlot aoSlot;",
            "bool doubleSided{false};",
        ):
            if needle not in text:
                raise SystemExit(f"missing {needle!r} in authoring header:\n{text}")

        # Removing the marker must remove the generated schema too.
        if gen.generate_authoring_header(path, "struct Unmarked { float x; };\n"):
            raise SystemExit("unmarked source produced an authoring header")
        if path.exists():
            raise SystemExit("stale authoring header was not removed")

def _check_shared_enum() -> None:
    """An enum declared in a shared include keeps its fields authoring enums.

    The authoring schema and the struct field types are parsed from source text,
    so a declaration that moved to a shared include must still be found through
    the include graph: otherwise the field silently becomes an int32 (no enum
    to name in reflection) and the authoring struct drops the field entirely.
    """
    with tempfile.TemporaryDirectory(prefix="ya-shared-enum-") as tmp:
        root = Path(tmp)
        (root / "Shared.slang").write_text(
            "[YaMaterialEnum]\nenum EAlphaMode : int\n{\n    OPAQUE = 0,\n    MASK = 1,\n};\n",
            encoding="utf-8")
        consumer = root / "Params.slang"
        consumer.write_text(
            '#include "Shared.slang"\n\n'
            "[YaMaterialParams]\nstruct ParamsData\n{\n    float4 albedo;\n"
            "    EAlphaMode alphaMode;\n};\n",
            encoding="utf-8")

        names = gen._enum_names_from_includes(consumer, [root], consumer.read_text(encoding="utf-8"))
        if "EAlphaMode" not in names:
            raise SystemExit(f"include graph did not expose EAlphaMode: {names}")

        rows = gen._authoring_field_rows(consumer.read_text(encoding="utf-8"), "ParamsData", names)
        by_name = {row["name"]: row for row in rows}
        if "alphaMode" not in by_name:
            raise SystemExit(f"authoring params dropped the included enum field: {list(by_name)}")
        if by_name["alphaMode"]["type"] != "std::string":
            raise SystemExit(f"authoring enum field is {by_name['alphaMode']['type']}, expected std::string")

        overrides = gen._struct_enum_field_types(
            consumer.read_text(encoding="utf-8"), "ParamsData",
            set(names) | set(re.findall(r"\benum\s+([A-Za-z_]\w*)",
                                        gen._strip_comments(consumer.read_text(encoding="utf-8")))))
        if overrides.get("alphaMode") != "EAlphaMode":
            raise SystemExit(f"struct field type lost its enum: {overrides}")


def main() -> None:
    _check_shared_enum()
    _check_synthetic()
    _check_collect()
    _check_material_enum_table()
    _check_authoring_header()

    with tempfile.TemporaryDirectory(prefix="ya-material-params-") as tmp:
        output_dir = Path(tmp)
        header, material = _generate(MARKED, "marked", output_dir)
        if not material.exists():
            raise SystemExit("marked shader produced no material companion")
        text = material.read_text(encoding="utf-8")
        expected = [
            "albedo",
            "metallic",
            "emissiveFactor",
            "alphaCutoff",
            "alphaMode",
            "uvScale",
            "transform",
        ]
        fields = _reflection_fields(text, TYPE_NAME)
        if [name for name, _facet in fields] != expected:
            raise SystemExit(f"generated reflection fields are {fields}, expected {expected}")
        if "textures" in text:
            raise SystemExit("array field textures was emitted")
        if '#include "marked.slang.h"' not in text:
            raise SystemExit("companion does not include its slang header")
        if "struct alignas(16) ParamsData" not in header:
            raise SystemExit("marked UBO is missing from the slang header")
        if f"YA_REFLECT_BEGIN_EXTERNAL({TYPE_NAME})" not in text:
            raise SystemExit("companion has no external reflection block")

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
