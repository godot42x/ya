#!/usr/bin/env python3
"""
slang_gen_header.py — Generate C++ headers from Slang reflection JSON.

Usage:
    python slang_gen_header.py <input.slang> --output-dir <dir> [--meta-dir <dir>]
                               [--namespace <ns>] [--entry <name>]

Steps:
    1. Run slangc to produce reflection JSON. SPIR-V is only a side product of
       that call: nothing in the build consumes it, so it is written to a system
       temporary directory and removed immediately (--spv-dir is not a CLI
       option; only in-process callers that need it, e.g. the vertex-location
       test, may pass spv_dir and own its lifetime).
    2. Parse the JSON, collect struct definitions in dependency order.
    3. Emit a C++ header with alignas(16) + static_assert(sizeof/offsetof) guards.
       Uniform and push-constant structs come from offset/size bindings.
       A struct marked [YaVertexInput] and used as a vertex entry parameter
       is also emitted, with a VertexInputField table (location, offset, format).
       A struct marked [YaMaterialParams] that is a constant-buffer element
       also gets <stem>.material.h: a constexpr parameter table plus the
       external reflection block for material tooling.

The script is incremental: if the output header is newer than the .slang source,
it will be skipped (pass --force to override).
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

_builtin_print = print
def print(*args, **kwargs):
    filename = sys._getframe(1).f_code.co_filename
    lineno = sys._getframe(1).f_lineno
    try:
        rel = os.path.relpath(filename)
    except ValueError:
        rel = filename
    return _builtin_print(f"{rel}:{lineno}", *args, **kwargs)

def find_slangc() -> str:
    if configured := os.environ.get("SLANGC"):
        return configured
    if discovered := shutil.which("slangc"):
        return discovered

    # The repo-bundled SDK is laid out per host platform: macOS ships slangc under
    # <version>/macOS/bin, the Windows and Linux SDKs under <version>/bin. Globbing only
    # the macOS layout made a bundled SDK invisible on every other host, so the script
    # fell back to PATH and silently used whichever slangc happened to be installed.
    vulkan_sdk_root = Path(__file__).resolve().parents[1] / "ThirdParty" / "VulkanSDK"
    for pattern in ("*/bin/slangc", "*/bin/slangc.exe", "*/macOS/bin/slangc"):
        bundled = sorted(vulkan_sdk_root.glob(pattern), reverse=True)
        if bundled:
            return str(bundled[0])
    raise FileNotFoundError("slangc was not found in PATH or Engine/ThirdParty/VulkanSDK")

# ---------------------------------------------------------------------------
# Slang scalar type -> C++ type mapping
# ---------------------------------------------------------------------------
SCALAR_MAP = {
    "float32": "float",
    "float16": "uint16_t",
    "int32":   "int32_t",
    "uint32":  "uint32_t",
    "int16":   "int16_t",
    "uint16":  "uint16_t",
    "int8":    "int8_t",
    "uint8":   "uint8_t",
    "bool":    "uint32_t",  # GLSL bool is 4 bytes in std140
}


ENUM_BASE_TYPE_MAP = {
    "int": "int32_t",
    "int32": "int32_t",
    "int32_t": "int32_t",
    "uint": "uint32_t",
    "uint32": "uint32_t",
    "uint32_t": "uint32_t",
    "short": "int16_t",
    "int16": "int16_t",
    "int16_t": "int16_t",
    "ushort": "uint16_t",
    "uint16": "uint16_t",
    "uint16_t": "uint16_t",
    "char": "int8_t",
    "int8": "int8_t",
    "int8_t": "int8_t",
    "uchar": "uint8_t",
    "uint8": "uint8_t",
    "uint8_t": "uint8_t",
}



# Maps macro name -> int value, extracted from .slang source
SLANG_DEFINES: dict[str, int] = {}

# Parsed enum definitions from .slang source.
SLANG_ENUMS: list[dict] = []

# Reverse map: int value -> list of macro names (for array size substitution)
_VALUE_TO_DEFINES: dict[int, list[str]] = {}
_VALUE_TO_ENUM_MEMBERS: dict[int, list[tuple[str, str]]] = {}


def _strip_comments(source: str) -> str:
    source = re.sub(r"//.*?$", "", source, flags=re.MULTILINE)
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.DOTALL)
    return source


def _parse_int_literal(value_str: str) -> int:
    value_str = value_str.strip()
    if not value_str:
        raise ValueError("empty integer literal")
    return int(value_str, 0)


def _resolve_enum_value(expr: str, enum_values: dict[str, int]) -> int:
    expr = expr.strip()
    if not expr:
        raise ValueError("empty enum expression")

    if expr in enum_values:
        return enum_values[expr]

    if "::" in expr:
        _, rhs = expr.rsplit("::", 1)
        if rhs in enum_values:
            return enum_values[rhs]

    return _parse_int_literal(expr)


def extract_defines(slang_source: str):
    """Extract #define NAME <integer> from .slang source code.

    Populates SLANG_DEFINES and _VALUE_TO_DEFINES.
    Only simple integer literal defines are supported (no expressions).
    """
    SLANG_DEFINES.clear()
    _VALUE_TO_DEFINES.clear()
    # Match: #define IDENTIFIER integer_literal
    # Supports decimal, hex (0x...), octal (0...) literals
    pattern = re.compile(
        r'^\s*#\s*define\s+([A-Z_][A-Z0-9_]*)\s+((?:0[xX][0-9a-fA-F]+)|(?:0[0-7]*)|(?:[1-9][0-9]*))\s*$',
        re.MULTILINE,
    )
    for m in pattern.finditer(slang_source):
        name = m.group(1)
        value = int(m.group(2), 0)  # auto-detect base
        SLANG_DEFINES[name] = value
        _VALUE_TO_DEFINES.setdefault(value, []).append(name)


def extract_enums(slang_source: str):
    """Extract simple enum declarations from .slang source code."""
    SLANG_ENUMS.clear()
    _VALUE_TO_ENUM_MEMBERS.clear()

    source = _strip_comments(slang_source)
    # An enum opted into document authoring carries [YaMaterialEnum] right in
    # front of its declaration; record the names so the emitted companion can
    # produce the name<->value table and the parse<Name> lookup.
    material_enum_names = set(re.findall(
        r"\[\s*\[?\s*YaMaterialEnum\s*\]?\s*\]\s*enum\s+([A-Za-z_][A-Za-z0-9_]*)",
        source,
    ))
    enum_pattern = re.compile(
        r"\benum\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::\s*([A-Za-z_][A-Za-z0-9_]*))?\s*\{(.*?)\}\s*;",
        re.DOTALL,
    )

    for match in enum_pattern.finditer(source):
        enum_name = match.group(1)
        raw_base_type = (match.group(2) or "int32_t").strip()
        cpp_base_type = ENUM_BASE_TYPE_MAP.get(raw_base_type, raw_base_type)
        body = match.group(3)

        members = []
        enum_values: dict[str, int] = {}
        next_value = 0
        for raw_item in body.split(","):
            item = raw_item.strip()
            if not item:
                continue

            name, sep, value_expr = item.partition("=")
            member_name = name.strip()
            if not member_name:
                continue

            if sep:
                member_value = _resolve_enum_value(value_expr, enum_values)
            else:
                member_value = next_value

            enum_values[member_name] = member_value
            members.append((member_name, member_value))
            _VALUE_TO_ENUM_MEMBERS.setdefault(member_value, []).append((enum_name, member_name))
            next_value = member_value + 1

        if members:
            SLANG_ENUMS.append({
                "name": enum_name,
                "base_type": cpp_base_type,
                "members": members,
                "material_enum": enum_name in material_enum_names,
            })


# GLM vector type prefix for each scalar base type
_GLM_VEC_PREFIX = {
    "float32": "",      # glm::vec2, glm::vec3, glm::vec4
    "int32":   "i",     # glm::ivec2, glm::ivec3, glm::ivec4
    "uint32":  "u",     # glm::uvec2, glm::uvec3, glm::uvec4
    "float64": "d",     # glm::dvec2 ...
    "bool":    "b",     # glm::bvec2 ...
}

# GLM matrix type prefix for each scalar base type
_GLM_MAT_PREFIX = {
    "float32": "",      # glm::mat3, glm::mat4
    "float64": "d",     # glm::dmat3 ...
}


def slang_type_to_cpp(type_node: dict) -> tuple[str, str]:
    """Convert a Slang type node to (cpp_type, array_suffix).

    Vectors and matrices are mapped to glm types (e.g. glm::vec3, glm::mat4)
    whenever a known GLM prefix exists for the scalar base type.
    """
    kind = type_node.get("kind", "")
    if kind == "scalar":
        return SCALAR_MAP.get(type_node["scalarType"], "uint32_t"), ""
    elif kind == "vector":
        scalar = type_node["elementType"]["scalarType"]
        count = type_node["elementCount"]
        prefix = _GLM_VEC_PREFIX.get(scalar)
        if prefix is not None:
            return f"glm::{prefix}vec{count}", ""
        # Fallback to raw array for exotic scalar types
        base = SCALAR_MAP.get(scalar, "uint32_t")
        return base, f'[{count}]'
    elif kind == "matrix":
        scalar = type_node["elementType"]["scalarType"]
        cols = type_node["columnCount"]
        rows = type_node["rowCount"]
        prefix = _GLM_MAT_PREFIX.get(scalar)
        if prefix is not None:
            # std140 layout: each column is padded to vec4 (4 elements).
            # When rows < 4, we must use glm::matCx4 so the C++ memory layout
            # matches the GPU's column-padded representation.
            # e.g. mat3 (3x3) -> glm::mat3x4 (3 columns of vec4 = 48 bytes)
            std140_rows = 4 if rows < 4 else rows
            if cols == std140_rows:
                return f"glm::{prefix}mat{cols}", ""
            else:
                return f"glm::{prefix}mat{cols}x{std140_rows}", ""
        # Fallback to raw array
        base = SCALAR_MAP.get(scalar, "float")
        return base, f'[{cols}][{rows}]'
    elif kind == "array":
        base, suffix = slang_type_to_cpp(type_node["elementType"])
        count = type_node["elementCount"]
        # Try to substitute the literal count with a macro name if one matches
        count_str = str(count)
        candidates = _VALUE_TO_DEFINES.get(count, [])
        if len(candidates) == 1:
            count_str = candidates[0]
        elif len(candidates) > 1:
            # Multiple macros have the same value; keep literal to avoid ambiguity
            pass
        else:
            enum_candidates = _VALUE_TO_ENUM_MEMBERS.get(count, [])
            if len(enum_candidates) == 1:
                enum_name, member_name = enum_candidates[0]
                count_str = f"static_cast<size_t>({enum_name}::{member_name})"
        return base, f'[{count_str}]{suffix}'
    elif kind == "struct":
        return type_node["name"], ""
    return "uint8_t", ""


def collect_structs(type_node: dict, visited: set, ordered: list, struct_sizes: dict[str, int]):
    """Recursively collect all struct definitions in dependency order."""
    if type_node is None:
        return
    kind = type_node.get("kind", "")
    # Unwrap constantBuffer to get the inner elementType struct
    if kind == "constantBuffer":
        # Capture struct total size from elementVarLayout if available
        evl = type_node.get("elementVarLayout", {})
        evl_size = evl.get("binding", {}).get("size")
        evl_type = evl.get("type", {})
        if evl_type.get("kind") == "struct" and evl_size is not None:
            struct_sizes[evl_type["name"]] = evl_size
        elem = type_node.get("elementType")
        if elem:
            collect_structs(elem, visited, ordered, struct_sizes)
        return
    if kind == "resource":
        result_type = type_node.get("resultType")
        if result_type:
            collect_structs(result_type, visited, ordered, struct_sizes)
        return
    if kind == "array":
        # Capture struct total size from uniformStride if available
        stride = type_node.get("uniformStride")
        elem = type_node.get("elementType")
        if elem and elem.get("kind") == "struct" and stride is not None:
            struct_sizes[elem["name"]] = stride
        if elem:
            collect_structs(elem, visited, ordered, struct_sizes)
        return
    if kind in ("vector", "matrix"):
        elem = type_node.get("elementType")
        if elem:
            collect_structs(elem, visited, ordered, struct_sizes)
        return
    if kind != "struct":
        return
    name = type_node["name"]
    if name in visited:
        return
    # Capture nested struct occupied size from parent-field reflection.
    # Example: a struct may end at byte 36 by its last field, but when embedded
    # in std140 it can occupy 48 bytes due to trailing padding/alignment.
    for field in type_node.get("fields", []):
        field_type = field.get("type", {})
        binding = field.get("binding", {})
        if field_type.get("kind") == "struct" and "size" in binding:
            field_struct_name = field_type.get("name")
            if field_struct_name:
                struct_sizes[field_struct_name] = max(
                    struct_sizes.get(field_struct_name, 0),
                    binding["size"],
                )
    # Recurse into field types first (dependencies before dependents)
    for field in type_node.get("fields", []):
        collect_structs(field["type"], visited, ordered, struct_sizes)
    visited.add(name)
    ordered.append(type_node)


def _keep_full_node(bucket: dict, name: str, node: dict) -> None:
    """Prefer the node that carries fields over a same-named stub."""
    existing = bucket.get(name)
    if existing is None or (not existing.get("fields") and node.get("fields")):
        bucket[name] = node


def _field_struct_name(type_node: dict | None) -> str | None:
    """The struct a field is typed with, looking through array/vector wrappers."""
    while isinstance(type_node, dict):
        kind = type_node.get("kind")
        if kind == "struct":
            return type_node.get("name")
        if kind in ("array", "vector", "matrix"):
            type_node = type_node.get("elementType")
            continue
        return None
    return None


def _order_struct_nodes(nodes: list[dict]) -> list[dict]:
    """Order struct definitions so a field's type is defined before its holder."""
    by_name = {node["name"]: node for node in nodes}
    ordered: list[dict] = []
    seen: set[str] = set()

    def visit(node: dict) -> None:
        name = node["name"]
        if name in seen:
            return
        seen.add(name)
        for field in node.get("fields", []):
            child = _field_struct_name(field.get("type"))
            if child in by_name:
                visit(by_name[child])
        ordered.append(node)

    for node in nodes:
        visit(node)
    return ordered


def is_uniform_struct(struct_node: dict) -> bool:
    """Check if a struct has uniform binding fields (offset/size).
    Structs like VSInput/VSOutput use varyingInput/varyingOutput bindings
    and should not be emitted as C++ structs."""
    fields = struct_node.get("fields", [])
    if not fields:
        return False
    for field in fields:
        binding = field.get("binding", {})
        if "offset" in binding and "size" in binding:
            return True
    return False


# Slang user attribute (Common/VertexInput.slang). Reflection reports it on
# the struct type as userAttribs[].name. Unknown [[ya::...]] attributes are
# dropped from the JSON, so the declared attribute is the marker.
VERTEX_INPUT_ATTRIB = "YaVertexInput"

# Slang user attribute (Common/MaterialParams.slang). A marked struct that is a
# constant-buffer element gets a <stem>.material.h companion: the constexpr
# parameter table plus the external reflection block that used to be handwritten
# next to every material. Unmarked uniform buffers get no companion at all.
MATERIAL_PARAMS_ATTRIB = "YaMaterialParams"
MATERIAL_ENUM_ATTRIB = "YaMaterialEnum"

# Scalar types that map to a reflected scalar/vector row. Anything else is "Other".
_MATERIAL_KIND_BY_SCALAR = {
    "float32": "Float",
    "int32": "Int",
    "bool": "Bool",
}

# Default glm (aligned gentypes off): 32-bit vectors are tightly packed and
# aligned to the scalar. This is the layout static_assert checks.
_VERTEX_SCALAR = {
    "float32": ("Float32", 4),
    "int32": ("Int32", 4),
    "uint32": ("Uint32", 4),
}


def _align_up(value: int, align: int) -> int:
    return (value + align - 1) // align * align


def _has_user_attrib(type_node: dict, name: str) -> bool:
    for attrib in type_node.get("userAttribs") or []:
        if attrib.get("name") == name:
            return True
    return False


def _vertex_field_layout(type_node: dict) -> tuple[str, int, int, str, int]:
    """Natural C++ layout of one vertex-input field.

    Returns (cpp_type, size, align, VertexInputScalar name, components).
    """
    kind = type_node.get("kind", "")
    if kind == "scalar":
        scalar = type_node.get("scalarType", "")
        info = _VERTEX_SCALAR.get(scalar)
        if info is None:
            raise ValueError(f"vertex input scalar {scalar!r} is not supported")
        enum_name, size = info
        cpp, _suffix = slang_type_to_cpp(type_node)
        return cpp, size, size, enum_name, 1
    if kind == "vector":
        element = type_node.get("elementType") or {}
        scalar = element.get("scalarType", "")
        count = int(type_node.get("elementCount") or 0)
        info = _VERTEX_SCALAR.get(scalar)
        if info is None or count < 1 or count > 4:
            raise ValueError(f"vertex input vector {scalar}x{count} is not supported")
        enum_name, scalar_size = info
        cpp, _suffix = slang_type_to_cpp(type_node)
        return cpp, scalar_size * count, scalar_size, enum_name, count
    raise ValueError(f"vertex input field type {kind!r} is not supported")


def collect_vertex_input_structs(data: dict) -> list[tuple[dict, int]]:
    """[YaVertexInput] structs that are parameters of a vertex entry.

    Returns the struct and the parameter's varyingInput base location.
    Slang's SPIR-V location is that base plus the field's binding index.
    A field ``[[vk::location]]`` is relative to the parameter, so the field
    index alone is not the SPIR-V location when another vertex parameter
    precedes this struct.
    """
    found: list[tuple[dict, int]] = []
    seen: set[str] = set()
    for entry in data.get("entryPoints", []):
        if entry.get("stage") != "vertex":
            continue
        for param in entry.get("parameters", []):
            type_node = param.get("type") or {}
            if type_node.get("kind") != "struct":
                continue
            if not _has_user_attrib(type_node, VERTEX_INPUT_ATTRIB):
                continue
            name = type_node.get("name")
            if not name or name in seen:
                continue
            binding = param.get("binding") or {}
            if binding.get("kind") != "varyingInput" or "index" not in binding:
                raise ValueError(
                    f"{name} is marked {VERTEX_INPUT_ATTRIB} but is not a vertex varying input"
                )
            seen.add(name)
            found.append((type_node, int(binding["index"])))
    return found


def _vertex_input_preamble() -> str:
    return "\n".join([
        "// Vertex input records marked [YaVertexInput] in the .slang source.",
        "// location is the SPIR-V input location. offset is the byte offset in",
        "// this C++ record; the vertex-buffer stride is sizeof the struct.",
        "enum class VertexInputScalar : uint32_t",
        "{",
        "    Float32 = 0,",
        "    Int32 = 1,",
        "    Uint32 = 2,",
        "};",
        "",
        "struct VertexInputField",
        "{",
        "    const char* name;",
        "    uint32_t location;",
        "    uint32_t offset;",
        "    uint32_t components;",
        "    VertexInputScalar scalar;",
        "};",
        "",
    ])


def gen_vertex_input_struct(struct_node: dict, base_location: int) -> str:
    """Emit the C++ record and its VertexInputField table."""
    name = struct_node["name"]
    fields = struct_node.get("fields") or []
    if not fields:
        raise ValueError(f"{name} has no vertex input fields")

    cursor = 0
    max_align = 1
    laid_out = []
    for field in fields:
        binding = field.get("binding") or {}
        if binding.get("kind") != "varyingInput" or "index" not in binding:
            raise ValueError(f"{name}::{field.get('name')} has no varyingInput location")
        cpp_type, size, align, scalar, components = _vertex_field_layout(field["type"])
        offset = _align_up(cursor, align)
        laid_out.append({
            "name": field["name"],
            "cpp": cpp_type,
            "offset": offset,
            "location": base_location + int(binding["index"]),
            "components": components,
            "scalar": scalar,
        })
        cursor = offset + size
        max_align = max(max_align, align)

    # No alignas(16): that would round the stride up and the instance buffer
    # would carry tail padding the attributes do not describe. Natural
    # alignment of these glm types is the scalar alignment computed above.
    total_size = _align_up(cursor, max_align)
    lines = [f"struct {name}", "{"]
    for field in laid_out:
        lines.append(f"    {field['cpp']} {field['name']};")
    lines.append("};")
    lines.append(f'static_assert(sizeof({name}) == {total_size}, "Size mismatch for {name}");')
    for field in laid_out:
        lines.append(
            f'static_assert(SLANG_OFFSETOF({name}, {field["name"]}) == {field["offset"]}, '
            f'"Offset mismatch for {name}::{field["name"]}");'
        )
    lines.append("")
    lines.append(f"inline constexpr VertexInputField {name}Fields[] = {{")
    for field in laid_out:
        lines.append(
            f'    {{"{field["name"]}", {field["location"]}, {field["offset"]}, '
            f'{field["components"]}, VertexInputScalar::{field["scalar"]}}},'
        )
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def _material_param_kind(type_node: dict) -> str | None:
    """Row kind name for one field type, or None when it is not a parameter.

    Arrays (texture-parameter tables) and nested structs are runtime slots, not
    scalar knobs, so they stay out of both the parameter table and the
    reflection block.
    """
    kind = type_node.get("kind", "")
    if kind == "scalar":
        return _MATERIAL_KIND_BY_SCALAR.get(type_node.get("scalarType", ""), "Other")
    if kind == "vector":
        element = type_node.get("elementType") or {}
        count = int(type_node.get("elementCount") or 0)
        if element.get("scalarType") == "float32" and 2 <= count <= 4:
            return f"Vec{count}"
        return "Other"
    if kind == "matrix":
        return "Mat4"
    if kind in ("array", "struct"):
        return None
    return "Other"


def _material_param_fields(struct_node: dict) -> list[dict]:
    """Parameter rows for one [YaMaterialParams] struct, in field order.

    The offset stays a SLANG_OFFSETOF expression over the generated C++ struct
    instead of a copied number: the .slang.h static_asserts already pin that
    layout, so a table offset cannot drift from it.
    """
    name = struct_node["name"]
    rows = []
    for field in struct_node.get("fields") or []:
        kind = _material_param_kind(field.get("type") or {})
        if kind is None:
            continue
        binding = field.get("binding") or {}
        if "offset" not in binding or "size" not in binding:
            raise ValueError(f"{name}::{field.get('name')} has no uniform offset/size")
        rows.append({
            "name": field["name"],
            "kind": kind,
            "size": int(binding["size"]),
            "facet": ".color()" if kind in ("Vec3", "Vec4") else "",
        })
    return rows


def collect_material_param_structs(data: dict) -> list[dict]:
    """[YaMaterialParams] structs that are the element of a constant buffer."""
    found: list[dict] = []
    seen: set[str] = set()

    def consider(type_node: dict) -> None:
        if not type_node or type_node.get("kind") != "constantBuffer":
            return
        element = type_node.get("elementType") or {}
        if element.get("kind") != "struct":
            return
        if not _has_user_attrib(element, MATERIAL_PARAMS_ATTRIB):
            return
        name = element.get("name")
        if not name or name in seen:
            return
        seen.add(name)
        found.append(element)

    for param in data.get("parameters", []):
        consider(param.get("type") or {})
    for entry in data.get("entryPoints", []):
        for param in entry.get("parameters", []):
            consider(param.get("type") or {})
        for param in (entry.get("scope") or {}).get("parameters", []):
            consider(param.get("type") or {})
    return found


MATERIAL_AUTHORING_ATTRIB = "YaMaterialAuthoring"

_AUTHORING_TYPE_MAP = {
    "bool": "bool",
    "int": "int32_t",
    "int32": "int32_t",
    "uint": "uint32_t",
    "uint32": "uint32_t",
    "float": "float",
    "float2": "glm::vec2",
    "vec2": "glm::vec2",
    "float3": "glm::vec3",
    "vec3": "glm::vec3",
    "float4": "glm::vec4",
    "vec4": "glm::vec4",
}


def _authoring_family_identity(struct_name: str) -> tuple[str, str] | None:
    """PBRParamsData -> ("pbr", "FPBRFamilyParams")."""
    suffix = "ParamsData"
    if not struct_name.endswith(suffix) or len(struct_name) <= len(suffix):
        return None
    stem = struct_name[: -len(suffix)]
    return stem.lower(), f"F{stem}FamilyParams"


def _struct_source_body(source: str, struct_name: str) -> str:
    source = _strip_comments(source)
    match = re.search(
        r"\bstruct\s+" + re.escape(struct_name) + r"\s*\{(.*?)\}\s*;",
        source,
        re.DOTALL,
    )
    return match.group(1) if match else ""


def _split_struct_fields(body: str) -> list[str]:
    fields: list[str] = []
    start = 0
    depth = 0
    for index, char in enumerate(body):
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth = max(0, depth - 1)
        elif char == ";" and depth == 0:
            text = body[start:index].strip()
            if text:
                fields.append(text)
            start = index + 1
    tail = body[start:].strip()
    if tail:
        fields.append(tail)
    return fields


def _parse_field_declaration(text: str) -> dict | None:
    # Field attributes are generator metadata only; Slang strips them from
    # reflection, so the source text remains the place that owns defaults.
    text = re.sub(r"^(?:\s*\[[^\]]*\]\s*)+", "", text).strip()
    match = re.match(
        r"([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*(?:\[\s*([^\]]+)\s*\])?\s*(?:=\s*(.+))?$",
        text,
        re.DOTALL,
    )
    if not match:
        return None
    return {
        "type": match.group(1),
        "name": match.group(2),
        "array": (match.group(3) or "").strip(),
        "init": (match.group(4) or "").strip(),
    }


def _enum_members(source: str, enum_name: str) -> list[str]:
    source = _strip_comments(source)
    match = re.search(
        r"\benum\s+" + re.escape(enum_name) + r"\s*(?::[^{]+)?\{(.*?)\}\s*;",
        source,
        re.DOTALL,
    )
    if not match:
        return []
    members: list[str] = []
    for item in match.group(1).split(","):
        name = item.split("=", 1)[0].strip()
        if name and name != "Count":
            members.append(name)
    return members


def _authoring_slot_name(member: str) -> str:
    if member.isupper():
        base = member.lower()
    else:
        base = member[0].lower() + member[1:]
    return base + "Slot"


def _authoring_float_token(token: str) -> str:
    token = token.strip()
    if not token or token in {"true", "false"}:
        return token
    if re.fullmatch(r"[-+]?\d+", token):
        return token + ".0f"
    if re.fullmatch(r"[-+]?(?:\d+\.\d*|\.\d+)(?:[eE][-+]?\d+)?", token):
        return token + "f"
    if re.fullmatch(r"[-+]?(?:\d+\.\d*|\.\d+)(?:[eE][-+]?\d+)?f", token):
        return token
    return token


def _authoring_initializer(source_type: str, init: str, enum_names: set[str]) -> str:
    if not init:
        return ""
    init = init.strip()
    if source_type in enum_names:
        member = re.split(r"::|\.", init)[-1].strip()
        return f'"{member}"' if member else ""
    if source_type in {"bool"}:
        return "true" if init.lower() == "true" else "false"
    if source_type in {"float2", "vec2", "float3", "vec3", "float4", "vec4"}:
        match = re.match(r"(?:float|vec)([234])\s*\((.*)\)$", init, re.DOTALL)
        if not match:
            return ""
        args = [_authoring_float_token(arg.strip()) for arg in match.group(2).split(",")]
        return f"glm::vec{match.group(1)}(" + ", ".join(args) + ")"
    if source_type == "float":
        return _authoring_float_token(init)
    return init


def _authoring_field_rows(source: str, struct_name: str,
                          extra_enum_names: set[str] | None = None) -> list[dict]:
    body = _struct_source_body(source, struct_name)
    if not body:
        return []
    enum_names = set(re.findall(r"\benum\s+([A-Za-z_]\w*)", _strip_comments(source)))
    # A material enum may be declared in a shared include (Common/MaterialSurface
    # .slang) instead of this file; its fields are still authoring enums.
    enum_names |= extra_enum_names or set()
    slots = _enum_members(source, "ETextureSlot")
    rows: list[dict] = []
    slot_rows: list[dict] = []
    for raw in _split_struct_fields(body):
        field = _parse_field_declaration(raw)
        if field is None:
            continue
        name = field["name"]
        type_name = field["type"]
        if field["array"] and "ETextureSlot" in field["array"]:
            for member in slots:
                slot_name = _authoring_slot_name(member)
                slot_rows.append({
                    "name": slot_name,
                    "type": "TextureSlot",
                    "init": "",
                    "facet": "",
                })
            continue
        if field["array"]:
            continue
        if type_name not in _AUTHORING_TYPE_MAP and type_name not in enum_names:
            continue
        cpp_type = "std::string" if type_name in enum_names else _AUTHORING_TYPE_MAP[type_name]
        init = _authoring_initializer(type_name, field["init"], enum_names)
        facet = ".color()" if cpp_type in {"glm::vec3", "glm::vec4"} else ""
        rows.append({
            "name": name,
            "type": cpp_type,
            "init": init,
            "facet": facet,
        })
    # Authoring-only fields live in a same-file [YaMaterialAuthoring] struct.
    stem = struct_name[: -len("ParamsData")] if struct_name.endswith("ParamsData") else struct_name
    extra_name = stem + "ParamsAuthoring"
    extra_body = _struct_source_body(source, extra_name)
    for raw in _split_struct_fields(extra_body):
        field = _parse_field_declaration(raw)
        if field is None or field["array"]:
            continue
        type_name = field["type"]
        if type_name not in _AUTHORING_TYPE_MAP and type_name not in enum_names:
            continue
        cpp_type = "std::string" if type_name in enum_names else _AUTHORING_TYPE_MAP[type_name]
        init = _authoring_initializer(type_name, field["init"], enum_names)
        facet = ".color()" if cpp_type in {"glm::vec3", "glm::vec4"} else ""
        rows.append({
            "name": field["name"],
            "type": cpp_type,
            "init": init,
            "facet": facet,
        })
    return rows + slot_rows


def _gen_authoring_struct(struct_name: str, source: str,
                          extra_enum_names: set[str] | None = None) -> str:
    identity = _authoring_family_identity(struct_name)
    if identity is None:
        return ""
    family, cpp_name = identity
    rows = _authoring_field_rows(source, struct_name, extra_enum_names)
    if not rows:
        return ""
    lines: list[str] = []
    lines.append(f"struct YA_RESOURCE_CORE_API {cpp_name}")
    lines.append("{")
    lines.append(f'    static constexpr const char* familyName = "{family}";')
    lines.append(f'    YA_REFLECT_BEGIN_NAMED({cpp_name}, "MaterialFamily::{family}")')
    for row in rows:
        facet = f", {row['facet']}" if row["facet"] else ""
        lines.append(f"    YA_REFLECT_FIELD({row['name']}{facet})")
    lines.append("    YA_REFLECT_END()")
    lines.append("")
    for row in rows:
        init = f"{{{row['init']}}}" if row["init"] else ""
        lines.append(f"    {row['type']} {row['name']}{init};")
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def authoring_header_path(slang_header_path: str | Path) -> Path:
    """<stem>.slang.h -> <stem>.authoring.h, in the same directory."""
    path = Path(slang_header_path)
    suffix = ".slang.h"
    if not path.name.endswith(suffix):
        raise ValueError(f"{path} is not a generated {suffix} header")
    return path.with_name(path.name[: -len(suffix)] + ".authoring.h")


def _enum_names_from_includes(slang_file: Path, include_dirs, own_source: str) -> set[str]:
    """Enum names declared by the file and every file it includes.

    The authoring schema is parsed from source text, so an enum moved to a
    shared include would look unknown to that parser and its field would be
    dropped; the include graph is where the declaration now lives.
    """
    names = set(re.findall(r"\benum\s+([A-Za-z_]\w*)", _strip_comments(own_source)))
    own = slang_file.resolve()
    for dependency in _iter_slang_dependencies(slang_file, include_dirs):
        if dependency == own:
            continue
        try:
            names.update(re.findall(r"\benum\s+([A-Za-z_]\w*)",
                                    _strip_comments(dependency.read_text(encoding="utf-8"))))
        except OSError:
            continue
    return names


def generate_authoring_header(
    output_path: str | Path,
    slang_source: str,
    extra_enum_names: set[str] | None = None,
) -> bool:
    """Emit authoring params from [YaMaterialParams] declarations alone.

    This does not need reflection JSON: the C++ field set, defaults and slots
    all come from the same Slang source. Keeping it separate from the
    .material.h UBO companion lets declaration-only files (no shader entry)
    produce the authoring schema without inventing a constant buffer.
    """
    source = _strip_comments(slang_source)
    struct_names = re.findall(
        r"\[\s*\[?\s*YaMaterialParams\s*\]?\s*\]\s*struct\s+([A-Za-z_]\w*)",
        source,
    )
    chunks = [_gen_authoring_struct(name, slang_source, extra_enum_names)
              for name in struct_names]
    chunks = [chunk for chunk in chunks if chunk]
    path = Path(output_path)
    if not chunks:
        if path.exists():
            path.unlink()
        return False
    lines = [
        "// Auto-generated by slang_gen_header.py",
        "// DO NOT EDIT — modify the corresponding .slang file instead.",
        "#pragma once",
        "",
        '#include "Core/Api.h"',
        '#include "Core/Common/TextureSlot.h"',
        '#include "Core/Reflection/Reflection.h"',
        "#include <glm/glm.hpp>",
        "#include <cstdint>",
        "#include <string>",
        "",
        "namespace ya {",
        "",
    ]
    lines.extend(chunks)
    lines.append("} // namespace ya")
    lines.append("")
    text = "\n".join(lines)
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8", newline="\n")
    return True

def material_header_path(slang_header_path: str | Path) -> Path:
    """<stem>.slang.h -> <stem>.material.h, in the same directory."""
    path = Path(slang_header_path)
    suffix = ".slang.h"
    if not path.name.endswith(suffix):
        raise ValueError(f"{path} is not a generated {suffix} header")
    return path.with_name(path.name[: -len(suffix)] + ".material.h")


def gen_material_params_header(
    material_structs: list[dict],
    full_ns: str,
    slang_header_name: str,
    material_enums: list[dict] | None = None,
    extra_includes: list[str] | None = None,
) -> str:
    """Emit the <stem>.material.h companion for [YaMaterialParams] structs.

    The companion only registers the shader-owned types with the engine's
    reflection: external reflection for the parameter struct and enum
    reflection for [YaMaterialEnum]. There is no parallel name/offset table;
    ClassRegistry and EnumRegistry are the single source at runtime.
    """
    material_enums = material_enums or []
    lines: list[str] = []
    lines.append("// Auto-generated by slang_gen_header.py")
    lines.append("// DO NOT EDIT — modify the corresponding .slang file instead.")
    lines.append("#pragma once")
    lines.append("")
    lines.append(f'#include "{slang_header_name}"')
    # Declarations owned by another file (a material enum declared in a shared
    # include) are registered by that file's companion; pull it in so this one
    # does not need a copy.
    for include_path in (extra_includes or []):
        lines.append(f'#include "{include_path}"')
    lines.append('#include "Core/Reflection/Reflection.h"')
    lines.append("")
    for enum_info in material_enums:
        enum_type = f"{full_ns}::{enum_info['name']}"
        lines.append(f"YA_REFLECT_ENUM_BEGIN({enum_type})")
        for member_name, _member_value in enum_info["members"]:
            lines.append(f"YA_REFLECT_ENUM_VALUE({member_name})")
        lines.append("YA_REFLECT_ENUM_END()")
        lines.append("")
    for struct_node in material_structs:
        type_name = f"{full_ns}::{struct_node['name']}"
        lines.append(f"YA_REFLECT_BEGIN_EXTERNAL({type_name})")
        for row in _material_param_fields(struct_node):
            facet = f", {row['facet']}" if row["facet"] else ""
            lines.append(f"YA_REFLECT_FIELD({row['name']}{facet})")
        lines.append("YA_REFLECT_END_EXTERNAL()")
        lines.append("")
    return "\n".join(lines) + "\n"


def gen_struct(struct_node: dict, struct_sizes: dict[str, int]) -> str:
    """Generate C++ struct definition with auto-padding and static_assert guards."""
    name = struct_node["name"]
    fields = struct_node.get("fields", [])

    # Determine total size: prefer struct_sizes (from elementVarLayout/uniformStride),
    # otherwise compute from last field.
    if struct_sizes.get(name, 0) > 0:
        total_size = struct_sizes[name]
    elif fields:
        last = fields[-1]
        total_size = last["binding"]["offset"] + last["binding"]["size"]
    else:
        total_size = 0

    lines = []
    # Only enforce alignas(16) when the struct's total size is a multiple of 16
    # (i.e. std140 ConstantBuffer structs). For smaller/non-aligned structs
    # (e.g. bare uniforms), let C++ use natural alignment so sizeof matches.
    if total_size > 0 and total_size % 16 == 0:
        lines.append(f"struct alignas(16) {name}")
    else:
        lines.append(f"struct {name}")
    lines.append("{")

    cursor = 0  # tracks the current byte position
    pad_idx = 0

    for field in fields:
        offset = field["binding"]["offset"]
        size = field["binding"]["size"]

        # Insert padding if there's a gap between cursor and this field's offset
        if offset > cursor:
            gap = offset - cursor
            lines.append(f"    uint8_t _pad{pad_idx}[{gap}];")
            pad_idx += 1

        cpp_type, suffix = slang_type_to_cpp(field["type"])
        enum_type = struct_node.get("_enum_field_types", {}).get(field["name"])
        if enum_type:
            cpp_type = enum_type
        lines.append(f"    {cpp_type} {field['name']}{suffix};")
        cursor = offset + size

    # Tail padding: if total_size > cursor, add padding at the end
    if total_size > cursor:
        gap = total_size - cursor
        lines.append(f"    uint8_t _pad{pad_idx}[{gap}];")

    lines.append("};")

    lines.append(f'static_assert(sizeof({name}) == {total_size}, "Size mismatch for {name}");')
    for field in fields:
        offset = field["binding"]["offset"]
        fname = field["name"]
        lines.append(
            f'static_assert(SLANG_OFFSETOF({name}, {fname}) == {offset}, '
            f'"Offset mismatch for {name}::{fname}");'
        )
    lines.append("")
    return "\n".join(lines)


def generate_header(json_path: str, output_path: str, namespace: str, slang_source: str):
    """Parse reflection JSON and emit C++ header."""
    # Extract #define macros from .slang source before generating
    extract_defines(slang_source)
    extract_enums(slang_source)

    with open(json_path, "r", encoding="utf-8") as f:
        data = json.load(f)

    material_structs = collect_material_param_structs(data)

    visited = set()
    ordered = []
    struct_sizes: dict[str, int] = {}  # per-file struct sizes
    # Scan top-level parameters (ConstantBuffers, push constants, etc.)
    for param in data.get("parameters", []):
        collect_structs(param.get("type"), visited, ordered, struct_sizes)
    # Also scan entry point parameters (vertex inputs, etc.)
    for ep in data.get("entryPoints", []):
        for param in ep.get("parameters", []):
            collect_structs(param.get("type"), visited, ordered, struct_sizes)

    # Filter: only emit structs with uniform bindings (offset/size).
    # Vertex inputs are varying and stay out unless marked [YaVertexInput].
    ordered = [s for s in ordered if is_uniform_struct(s)]
    vertex_inputs = collect_vertex_input_structs(data)
    if vertex_inputs:
        vertex_names = {node["name"] for node, _base in vertex_inputs}
        ordered = [s for s in ordered if s["name"] not in vertex_names]

    lines = []
    lines.append("// Auto-generated by slang_gen_header.py")
    lines.append("// DO NOT EDIT — modify the corresponding .slang file instead.")
    lines.append("#pragma once")
    lines.append("#include <cstdint>")
    lines.append("#include <cstddef>")
    lines.append("#include <glm/glm.hpp>")
    lines.append("")
    lines.append("// Use __builtin_offsetof to ensure constexpr-compatible offsetof")
    lines.append("// (MSVC's reinterpret_cast-based offsetof is not a constant expression in clangd)")
    lines.append("#ifdef __clang__")
    lines.append("  #define SLANG_OFFSETOF(s, m) __builtin_offsetof(s, m)")
    lines.append("#else")
    lines.append("  #define SLANG_OFFSETOF(s, m) offsetof(s, m)")
    lines.append("#endif")
    lines.append("")
    if namespace:
        lines.append(f"namespace {namespace} {{")
        lines.append("")

    # Emit constexpr constants extracted from .slang #define macros
    if SLANG_DEFINES:
        lines.append("// Constants extracted from .slang source #define macros")
        for macro_name, macro_val in SLANG_DEFINES.items():
            lines.append(f"constexpr uint32_t {macro_name} = {macro_val};")
        lines.append("")
    if SLANG_ENUMS:
        lines.append("// Enums extracted from .slang source")
        for enum_info in SLANG_ENUMS:
            lines.append(f"enum class {enum_info['name']} : {enum_info['base_type']}")
            lines.append("{")
            for member_name, member_value in enum_info["members"]:
                lines.append(f"    {member_name} = {member_value},")
            lines.append("};")
            lines.append("")
    if vertex_inputs:
        lines.append(_vertex_input_preamble())
    for struct_node in ordered:
        lines.append(gen_struct(struct_node, struct_sizes))
    for struct_node, base_location in vertex_inputs:
        lines.append(gen_vertex_input_struct(struct_node, base_location))
    if namespace:
        lines.append(f"}} // namespace {namespace}")
    lines.append("")
    lines.append("#ifdef __clang__")
    lines.append("  #undef SLANG_OFFSETOF")
    lines.append("#endif")

    with open(output_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))

    companion_path = material_header_path(output_path)
    if material_structs:
        companion = gen_material_params_header(
            material_structs,
            namespace,
            Path(output_path).name,
            [enum_info for enum_info in SLANG_ENUMS if enum_info.get("material_enum")],
        )
        with open(companion_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(companion)
    elif companion_path.exists():
        # A stale companion would be a second truth next to the header it was
        # generated from; drop it when the marker is gone.
        companion_path.unlink()


def generate_source_only_header(output_path: str, namespace: str, slang_source: str) -> bool:
    """Emit a header containing constants/enums without requiring reflection JSON."""
    extract_defines(slang_source)
    extract_enums(slang_source)

    if not SLANG_DEFINES and not SLANG_ENUMS:
        return False

    lines = []
    lines.append("// Auto-generated by slang_gen_header.py")
    lines.append("// DO NOT EDIT — modify the corresponding .slang file instead.")
    lines.append("#pragma once")
    lines.append("#include <cstdint>")
    lines.append("")
    if namespace:
        lines.append(f"namespace {namespace} {{")
        lines.append("")

    if SLANG_DEFINES:
        lines.append("// Constants extracted from .slang source #define macros")
        for macro_name, macro_val in SLANG_DEFINES.items():
            lines.append(f"constexpr uint32_t {macro_name} = {macro_val};")
        lines.append("")
    if SLANG_ENUMS:
        lines.append("// Enums extracted from .slang source")
        for enum_info in SLANG_ENUMS:
            lines.append(f"enum class {enum_info['name']} : {enum_info['base_type']}")
            lines.append("{")
            for member_name, member_value in enum_info["members"]:
                lines.append(f"    {member_name} = {member_value},")
            lines.append("};")
            lines.append("")

    if namespace:
        lines.append(f"}} // namespace {namespace}")

    with open(output_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return True


def _sanitize_cpp_identifier(name: str) -> str:
    sanitized = re.sub(r"\W", "_", name)
    if re.match(r"^\d", sanitized):
        sanitized = f"_{sanitized}"
    return sanitized


def _file_sub_namespace(slang_file: Path, slang_root: Path | None) -> tuple[str, str]:
    """Derive a dot-separated file stem and C++ sub-namespace from the .slang file path.

    Uses the path relative to *slang_root* (if provided) to build a hierarchy.

    Examples (slang_root = Engine/Shader/Slang):
        DeferredRender/GBufferPass.slang  -> ("DeferredRender.GBufferPass", "DeferredRender::GBufferPass")
        PhongLit.slang                    -> ("PhongLit",                   "PhongLit")
        Common/Helper.slang               -> ("Common.Helper",              "Common::Helper")
    """
    if slang_root is not None:
        try:
            rel = slang_file.resolve().relative_to(slang_root.resolve())
        except ValueError:
            rel = Path(slang_file.stem)
    else:
        rel = Path(slang_file.stem)

    # rel is e.g. DeferredRender/GBufferPass.slang — drop the .slang suffix
    parts = list(rel.parent.parts) + [rel.stem]
    dot_stem = ".".join(parts)        # DeferredRender.GBufferPass
    ns_suffix = "::".join(_sanitize_cpp_identifier(part) for part in parts) # DeferredRender::GBufferPass
    return dot_stem, ns_suffix


def _detect_entry_and_stage(slang_source: str, preferred_entry: str) -> tuple[str, str] | None:
    """Detect a valid (entry, stage) pair from slang source.

    Priority:
      1) The user-provided preferred entry name if present in source.
      2) Common defaults (vertMain/fragMain/geomMain/compMain).
      3) Any [shader("stage")] function declaration discovered by regex.
    """
    stage_by_entry = {
        "vertMain": "vertex",
        "fragMain": "fragment",
        "geomMain": "geometry",
        "compMain": "compute",
    }

    def has_func(name: str) -> bool:
        return re.search(rf"\b{re.escape(name)}\s*\(", slang_source) is not None

    if preferred_entry in stage_by_entry and has_func(preferred_entry):
        return preferred_entry, stage_by_entry[preferred_entry]

    for entry, stage in stage_by_entry.items():
        if has_func(entry):
            return entry, stage

    # Generic fallback: match [shader("...")] <ret> <name>(...)
    # Supports simple signatures used in this repo.
    pattern = re.compile(
        r"\[\s*shader\s*\(\s*\"(?P<stage>[a-zA-Z_]+)\"\s*\)\s*\]"
        r"\s*[\w:<>\[\]\s]+?\s+(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*\(",
        re.MULTILINE,
    )
    for m in pattern.finditer(slang_source):
        stage = m.group("stage").lower()
        name = m.group("name")
        if stage in {"vertex", "fragment", "geometry", "compute"}:
            return name, stage

    return None


def _iter_slang_dependencies(
    slang_file: Path,
    include_dirs: list[Path] | None,
    visited: set[Path] | None = None,
):
    if visited is None:
        visited = set()

    try:
        resolved_file = slang_file.resolve()
    except FileNotFoundError:
        return

    if resolved_file in visited:
        return
    visited.add(resolved_file)
    yield resolved_file

    source = resolved_file.read_text(encoding="utf-8")
    search_roots = [resolved_file.parent, *(include_dirs or [])]

    for include_match in re.finditer(r'^\s*#\s*include\s+"([^"]+)"', source, re.MULTILINE):
        include_name = include_match.group(1)
        for root in search_roots:
            candidate = (root / include_name).resolve()
            if candidate.exists():
                yield from _iter_slang_dependencies(candidate, include_dirs, visited)
                break

def _get_latest_dependency_mtime(slang_file: Path, include_dirs: list[Path] | None) -> float:
    latest_mtime = 0.0
    for dependency in _iter_slang_dependencies(slang_file, include_dirs):
        latest_mtime = max(latest_mtime, dependency.stat().st_mtime)
    return latest_mtime


def _collect_dependency_source(slang_file: Path, include_dirs: list[Path] | None) -> str:
    """Return concatenated source text for the slang file and all local includes.

    This allows header generation to resolve constants/enums declared in shared
    include files such as Common/Limits.slang instead of relying on external
    config inputs.
    """
    chunks: list[str] = []
    for dependency in _iter_slang_dependencies(slang_file, include_dirs):
        chunks.append(dependency.read_text(encoding="utf-8"))
    return "\n".join(chunks)


def _has_generatable_source_members(slang_source: str) -> bool:
    stripped = _strip_comments(slang_source)
    return (
        re.search(r'^\s*#\s*define\s+[A-Z_][A-Z0-9_]*\s+', stripped, re.MULTILINE) is not None
        or re.search(r'\benum\s+[A-Za-z_][A-Za-z0-9_]*\b', stripped) is not None
    )


def _scan_decl_names(source: str) -> tuple[set[str], set[str]]:
    """Names declared by this file alone: (structs, enums)."""
    stripped = _strip_comments(source)
    structs = set(re.findall(r"\bstruct\s+([A-Za-z_][A-Za-z0-9_]*)", stripped))
    enums = set(re.findall(r"\benum\s+([A-Za-z_][A-Za-z0-9_]*)", stripped))
    return structs, enums


def _struct_enum_field_types(source: str, struct_name: str, enum_names: set[str]) -> dict[str, str]:
    """Field name -> enum type for members declared with a known enum type."""
    stripped = _strip_comments(source)
    match = re.search(r"\bstruct\s+" + re.escape(struct_name) + r"\b[^\{]*\{(.*?)\}", stripped, re.S)
    if match is None:
        return {}
    overrides: dict[str, str] = {}
    for statement in match.group(1).split(";"):
        field = re.match(r"\s*([A-Za-z_]\w*)\s+([A-Za-z_]\w*)", statement)
        if field and field.group(1) in enum_names:
            overrides[field.group(2)] = field.group(1)
    return overrides


def _decl_has_attribute(source: str, kind: str, name: str, attribute: str) -> bool:
    stripped = _strip_comments(source)
    pattern = r"\[\s*" + re.escape(attribute) + r"\s*\]\s*" + kind + r"\s+" + re.escape(name) + r"\b"
    return re.search(pattern, stripped) is not None


def _emit_header_text(
    output_path: Path,
    namespace: str,
    defines: dict[str, int],
    enums: list[dict],
    struct_nodes: list[dict],
    struct_sizes: dict[str, int],
    vertex_inputs: list[tuple[dict, int]],
    extra_includes: list[str],
    aliases: list[tuple[str, str]],
) -> None:
    """Write one generated header from the declarations this file owns.

    A file never redefines a type another file owns: it includes the owner's
    header and aliases the name into its own namespace.
    """
    lines: list[str] = []
    lines.append("// Auto-generated by slang_gen_header.py")
    lines.append("// DO NOT EDIT — modify the corresponding .slang file instead.")
    lines.append("#pragma once")
    lines.append("#include <cstdint>")
    lines.append("#include <cstddef>")
    lines.append("#include <glm/glm.hpp>")
    for include_name in extra_includes:
        lines.append(f'#include "{include_name}"')
    lines.append("")
    lines.append("// Use __builtin_offsetof to ensure constexpr-compatible offsetof")
    lines.append("// (MSVC's reinterpret_cast-based offsetof is not a constant expression in clangd)")
    lines.append("#ifdef __clang__")
    lines.append("  #define SLANG_OFFSETOF(s, m) __builtin_offsetof(s, m)")
    lines.append("#else")
    lines.append("  #define SLANG_OFFSETOF(s, m) offsetof(s, m)")
    lines.append("#endif")
    lines.append("")
    if namespace:
        lines.append(f"namespace {namespace} {{")
        lines.append("")
    if defines:
        lines.append("// Constants extracted from .slang source #define macros")
        for macro_name, macro_val in defines.items():
            lines.append(f"constexpr uint32_t {macro_name} = {macro_val};")
        lines.append("")
    if aliases:
        lines.append("// Included declarations: their owner header defines them.")
        for name, owner_full_ns in aliases:
            lines.append(f"using {name} = ::{owner_full_ns}::{name};")
        lines.append("")
    if enums:
        lines.append("// Enums declared by this file")
        for enum_info in enums:
            lines.append(f"enum class {enum_info['name']} : {enum_info['base_type']}")
            lines.append("{")
            for member_name, member_value in enum_info["members"]:
                lines.append(f"    {member_name} = {member_value},")
            lines.append("};")
            lines.append("")
    if vertex_inputs:
        lines.append(_vertex_input_preamble())
    for struct_node in struct_nodes:
        lines.append(gen_struct(struct_node, struct_sizes))
    for struct_node, base_location in vertex_inputs:
        lines.append(gen_vertex_input_struct(struct_node, base_location))
    if namespace:
        lines.append(f"}} // namespace {namespace}")
    lines.append("")
    lines.append("#ifdef __clang__")
    lines.append("  #undef SLANG_OFFSETOF")
    lines.append("#endif")
    output_path.parent.mkdir(parents=True, exist_ok=True)
    text = "\n".join(lines) + "\n"
    if output_path.exists() and output_path.read_text(encoding="utf-8") == text:
        return
    output_path.write_text(text, encoding="utf-8", newline="\n")


def _relative_header_include(from_header: Path, owner_header: Path) -> str:
    try:
        return owner_header.relative_to(from_header.parent).as_posix()
    except ValueError:
        return os.path.relpath(owner_header, from_header.parent).replace(os.sep, "/")


def rewrite_headers_with_ownership(
    files: list[Path],
    output_dir: Path,
    namespace: str,
    include_dirs: list[Path] | None,
    slang_root: Path | None,
    meta_dir: Path,
) -> None:
    """Rewrite a batch so each declaration is defined by exactly one header.

    Owner = the local .slang file (the file itself or one reachable through its
    include closure) whose own source holds the struct/enum declaration. The
    owner header carries the definition; every consumer only includes it and
    aliases the name. Layout data comes from whichever consumer reflection JSON
    saw the struct (they agree), so a declaration-only file needs no entry point
    of its own -- provided that file is in this batch. A declaration owned by a
    file outside the batch (the Common group compiles separately) is emitted by
    each consumer instead, because the owner header cannot lay it out.
    """
    resolved_files = [Path(f).resolve() for f in files]
    own_structs: dict[Path, set[str]] = {}
    own_enums: dict[Path, set[str]] = {}
    closure_structs: dict[Path, set[str]] = {}
    closure_enums: dict[Path, set[str]] = {}
    closure_owner: dict[Path, dict[str, Path]] = {}

    for file_path in resolved_files:
        dependencies = list(_iter_slang_dependencies(file_path, include_dirs))
        owner_map: dict[str, Path] = {}
        structs_acc: set[str] = set()
        enums_acc: set[str] = set()
        for dependency in dependencies:
            source = dependency.read_text(encoding="utf-8")
            structs, enums = _scan_decl_names(source)
            own_structs.setdefault(dependency, structs)
            own_enums.setdefault(dependency, enums)
            structs_acc |= structs
            enums_acc |= enums
            for name in structs:
                owner_map.setdefault(name, dependency)
            for name in enums:
                owner_map.setdefault(name, dependency)
        closure_owner[file_path] = owner_map
        closure_structs[file_path] = structs_acc
        closure_enums[file_path] = enums_acc
        own_structs[file_path] = own_structs.get(file_path, set())
        own_enums[file_path] = own_enums.get(file_path, set())

    # File layouts under their owner, so two files that both declare a
    # same-named struct (PushConstants) never collide.
    nodes_by_owner: dict[Path, dict[str, dict]] = {}
    sizes_by_owner: dict[Path, dict[str, int]] = {}
    vertex_by_owner: dict[Path, list[tuple[dict, int]]] = {}
    # What this file's own reflection saw, whether or not it owns the declaration.
    # A struct declared in another batch (Common) has no layout there, so the
    # consumers of this batch keep the definition and this is its layout.
    nodes_seen: dict[Path, dict[str, dict]] = {}
    sizes_seen: dict[Path, dict[str, int]] = {}
    for file_path in resolved_files:
        dot_stem, _ = _file_sub_namespace(file_path, slang_root)
        json_path = Path(meta_dir) / f"{dot_stem}.reflection.json"
        if not json_path.exists():
            continue
        try:
            data = json.loads(json_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        owner_map = closure_owner[file_path]
        visited: set = set()
        ordered: list[dict] = []
        sizes: dict[str, int] = {}
        for param in data.get("parameters", []):
            collect_structs(param.get("type"), visited, ordered, sizes)
        for entry in data.get("entryPoints", []):
            for param in entry.get("parameters", []):
                collect_structs(param.get("type"), visited, ordered, sizes)
        for struct_node in ordered:
            if not is_uniform_struct(struct_node):
                continue
            name = struct_node["name"]
            owner_file = owner_map.get(name, file_path)
            _keep_full_node(nodes_by_owner.setdefault(owner_file, {}), name, struct_node)
        for struct_node in ordered:
            if not is_uniform_struct(struct_node):
                continue
            _keep_full_node(nodes_seen.setdefault(file_path, {}), struct_node["name"], struct_node)
        for name, size in sizes.items():
            bucket = sizes_seen.setdefault(file_path, {})
            bucket[name] = max(bucket.get(name, 0), size)
        for name, size in sizes.items():
            owner_file = owner_map.get(name, file_path)
            bucket = sizes_by_owner.setdefault(owner_file, {})
            bucket[name] = max(bucket.get(name, 0), size)
        for struct_node, base_location in collect_vertex_input_structs(data):
            name = struct_node["name"]
            owner_file = owner_map.get(name, file_path)
            vertex_by_owner.setdefault(owner_file, [])
            if all(existing["name"] != name for existing, _ in vertex_by_owner[owner_file]):
                vertex_by_owner[owner_file].append((struct_node, base_location))

    for file_path in resolved_files:
        dot_stem, ns_suffix = _file_sub_namespace(file_path, slang_root)
        full_ns = f"{namespace}::{ns_suffix}" if ns_suffix else namespace
        header_path = Path(output_dir) / f"{dot_stem}.slang.h"
        own_source = file_path.read_text(encoding="utf-8")
        own_struct_names = own_structs.get(file_path, set())
        own_enum_names = own_enums.get(file_path, set())

        extract_defines(own_source)
        defines = dict(SLANG_DEFINES)
        extract_enums(own_source)
        local_enums = list(SLANG_ENUMS)

        owner_map = closure_owner[file_path]
        local_struct_names = [
            name
            for name in nodes_by_owner.get(file_path, {})
            if name in own_struct_names
        ]
        local_struct_nodes = [nodes_by_owner[file_path][name] for name in local_struct_names]
        # A declaration whose owner sits in another batch keeps its definition
        # in every consumer of this batch: this file's reflection carries the
        # layout, the owner header carries only declarations it can lay out.
        extra_struct_names = sorted(
            name
            for name in closure_structs[file_path]
            if owner_map.get(name) not in resolved_files
            and name in nodes_seen.get(file_path, {})
        )
        emit_struct_nodes = _order_struct_nodes(
            local_struct_nodes
            + [nodes_seen[file_path][name] for name in extra_struct_names
               if name in nodes_seen.get(file_path, {})]
        )
        emit_sizes = dict(sizes_by_owner.get(file_path, {}))
        for name in extra_struct_names:
            # A zero here would freeze the struct's total size at 0; leave the
            # node's own field extents to answer when reflection has none.
            size = sizes_seen.get(file_path, {}).get(name, 0)
            if size > 0:
                emit_sizes.setdefault(name, size)

        # A struct field may be typed with an enum declared in a shared include
        # (Common/MaterialSurface.slang); the type must stay the enum, not its
        # int32 scalar, or the reflection lookup has no enum to name it.
        enum_names_in_scope = own_enum_names | _enum_names_from_includes(
            file_path, include_dirs, own_source)
        for struct_node in emit_struct_nodes:
            enum_fields = _struct_enum_field_types(own_source, struct_node["name"], enum_names_in_scope)
            if enum_fields:
                struct_node["_enum_field_types"] = enum_fields
        local_sizes = dict(sizes_by_owner.get(file_path, {}))
        local_vertex = list(vertex_by_owner.get(file_path, []))

        alias_names: dict[str, Path] = {}
        for name in closure_structs[file_path]:
            owner_file = owner_map.get(name)
            if owner_file is None or owner_file == file_path:
                continue
            # Only a header this batch writes can own the name: another group
            # runs its own batch and never sees this one's reflection.
            if owner_file in resolved_files and name in nodes_by_owner.get(owner_file, {}):
                alias_names[name] = owner_file
        for name in closure_enums[file_path]:
            owner_file = owner_map.get(name)
            if owner_file is None or owner_file == file_path:
                continue
            if name in own_enum_names:
                continue
            alias_names[name] = owner_file

        aliases: list[tuple[str, str]] = []
        include_paths: list[str] = []
        material_include_paths: list[str] = []
        for name in sorted(alias_names):
            owner_file = alias_names[name]
            owner_dot, owner_suffix = _file_sub_namespace(owner_file, slang_root)
            owner_full_ns = f"{namespace}::{owner_suffix}" if owner_suffix else namespace
            aliases.append((name, owner_full_ns))
            owner_header = Path(output_dir) / f"{owner_dot}.slang.h"
            if not owner_header.exists():
                # Groups that write into a shared sub-root (Common) keep their
                # headers under <output_dir>/Common; prefer the real file.
                nested_owner_header = Path(output_dir) / "Common" / f"{owner_dot}.slang.h"
                if nested_owner_header.exists():
                    owner_header = nested_owner_header
            include_path = _relative_header_include(header_path, owner_header)
            if include_path not in include_paths:
                include_paths.append(include_path)
            owner_material = owner_header.with_name(
                owner_header.name[: -len(".slang.h")] + ".material.h")
            if owner_material.exists():
                material_include = _relative_header_include(header_path, owner_material)
                if material_include not in material_include_paths:
                    material_include_paths.append(material_include)

        has_content = bool(
            defines or local_enums or emit_struct_nodes or local_vertex or aliases
        )
        if has_content:
            _emit_header_text(
                header_path,
                full_ns,
                defines,
                local_enums,
                emit_struct_nodes,
                emit_sizes,
                local_vertex,
                sorted(include_paths),
                aliases,
            )
        elif header_path.exists():
            header_path.unlink()

        material_nodes = [
            nodes_by_owner[file_path][name]
            for name in local_struct_names
            if _decl_has_attribute(own_source, "struct", name, MATERIAL_PARAMS_ATTRIB)
        ]
        material_enums = [
            enum_info
            for enum_info in local_enums
            if _decl_has_attribute(own_source, "enum", enum_info["name"], MATERIAL_ENUM_ATTRIB)
        ]
        companion_path = material_header_path(header_path)
        if material_nodes or material_enums:
            companion = gen_material_params_header(
                material_nodes, full_ns, header_path.name, material_enums,
                material_include_paths
            )
            if not companion_path.exists() or companion_path.read_text(encoding="utf-8") != companion:
                companion_path.write_text(companion, encoding="utf-8", newline="\n")
        elif companion_path.exists():
            companion_path.unlink()

        generate_authoring_header(authoring_header_path(header_path), own_source,
                                 _enum_names_from_includes(file_path, include_dirs, own_source))


def _repo_rel(path: Path) -> str:
    """A stable spelling for a file the record carries: repo-relative when possible."""
    resolved = Path(path).resolve()
    try:
        return resolved.relative_to(REPO_CWD).as_posix()
    except ValueError:
        return resolved.as_posix()


def _regeneration_reason(
    header_path: Path,
    src_mtime: float,
    record_entry: list[Path] | None,
    generated_at: float | None,
) -> str | None:
    """Why this file must be regenerated, or None when what the last run produced is current.

    The authority is the record of what the last run wrote, taken from the
    filesystem after the ownership pass -- not a stamp and not a re-derivation.
    A stamp could only say "we ran once"; it could not say what came out, so a
    deleted header survived a build and a shader that owns nothing (the ownership
    pass deliberately writes no header for it) looked permanently stale.
    """
    if record_entry is None or generated_at is None:
        return "no generation record"
    if src_mtime > generated_at:
        return "sources or the generator changed since the last generation"
    for recorded in record_entry:
        if not recorded.exists():
            return f"{recorded.name} is missing"
    if header_path in record_entry and src_mtime > header_path.stat().st_mtime:
        return f"{header_path.name} is older than its sources"
    return None


def _process_one_slang(
    slang_file: Path,
    output_dir: Path,
    namespace: str,
    entry: str,
    force: bool,
    include_dirs: list[Path] | None = None,
    slang_root: Path | None = None,
    meta_dir: Path | None = None,
    spv_dir: Path | None = None,
    record_entry: list[Path] | None = None,
    generated_at: float | None = None,
):
    dot_stem, ns_suffix = _file_sub_namespace(slang_file, slang_root)
    basename = slang_file.stem  # still used for messages and slangc intermediate names
    # Headers are the human-readable interface; reflection JSON and the throwaway
    # SPIR-V are machine products. They live apart so the include roots never
    # expose machine files (--meta-dir is passed by the build).
    meta_root = Path(meta_dir) if meta_dir is not None else output_dir
    json_path = meta_root / f"{dot_stem}.reflection.json"
    header_path = output_dir / f"{dot_stem}.slang.h"
    material_path = material_header_path(header_path)
    authoring_path = authoring_header_path(header_path)
    slang_source = slang_file.read_text(encoding="utf-8")
    dependency_source = _collect_dependency_source(slang_file, include_dirs)
    full_ns = f"{namespace}::{ns_suffix}" if ns_suffix else namespace

    if "@gen-skip" in slang_source:
        print(f"[slang-gen] {basename} marked with @gen-skip, skipping.")
        if material_path.exists():
            material_path.unlink()
        if authoring_path.exists():
            authoring_path.unlink()
        # A skip is a completed input, not a failed one: the caller records a
        # falsy return as "failed to compile".
        return True

    # Authoring params do not need reflection JSON, so declaration-only files
    # can produce them even though they have no shader entry. Rewrite only when
    # the source changed; a missing stale file is removed by the generator.
    if MATERIAL_PARAMS_ATTRIB in slang_source or authoring_path.exists():
        output_dir.mkdir(parents=True, exist_ok=True)
        generate_authoring_header(authoring_path, slang_source,
                                 _enum_names_from_includes(slang_file, include_dirs, slang_source))

    # A change to this generator must invalidate the per-file skip too: the
    # generated text can differ with identical shader sources (e.g. a new
    # companion section). Fold the script's own mtime into the freshness test.
    script_mtime = Path(__file__).resolve().stat().st_mtime
    src_mtime    = max(_get_latest_dependency_mtime(slang_file, include_dirs), script_mtime)
    entry_stage = _detect_entry_and_stage(slang_source, entry)
    if not force:
        reason = _regeneration_reason(header_path, src_mtime, record_entry, generated_at)
        if reason is None:
            return True

    if entry_stage is None:
        if _has_generatable_source_members(slang_source):
            output_dir.mkdir(parents=True, exist_ok=True)
            if generate_source_only_header(str(header_path), full_ns, slang_source):
                print(f"[slang-gen] Generated source-only header: {header_path}")
                return True
        print(f"[slang-gen] {basename} has no usable shader entry, skipping.")
        return True
    resolved_entry, resolved_stage = entry_stage

    output_dir.mkdir(parents=True, exist_ok=True)
    meta_root.mkdir(parents=True, exist_ok=True)
    print(f"[slang-gen] Generating C++ header for {slang_file} ...")

    # slangc emits SPIR-V only as a side product of -reflection-json, and no
    # build consumer reads it. Keep it in a system temp dir and delete it before
    # the header is generated. A caller that needs the module (the vertex-input
    # test disassembles it for locations) passes spv_dir and owns that dir.
    spv_owner = None
    if spv_dir is not None:
        spv_path = Path(spv_dir) / f"{dot_stem}.spv"
        spv_path.parent.mkdir(parents=True, exist_ok=True)
    else:
        spv_owner = tempfile.TemporaryDirectory(prefix="ya-slang-spv-")
        spv_path = Path(spv_owner.name) / f"{dot_stem}.spv"

    cmd = [
        find_slangc(),
        str(slang_file),
        "-reflection-json", str(json_path),
        "-entry", resolved_entry,
        "-stage", resolved_stage,
        "-target", "spirv",
        "-o", str(spv_path),
    ]
    # Prefer compiler-native include search paths (-I)
    for inc in (include_dirs or []):
        cmd.extend(["-I", str(inc)])
    try:
        result = subprocess.run(cmd, capture_output=True, text=True)
    finally:
        if spv_owner is not None:
            spv_owner.cleanup()
    if result.returncode != 0:
        print(f"WARNING: slangc failed (exit {result.returncode}) for {slang_file}, skipping header gen:", file=sys.stderr)
        print(f"  cmd: {' '.join(cmd)}", file=sys.stderr)
        if result.stdout.strip():
            print(result.stdout, file=sys.stdout)
        if result.stderr.strip():
            print(result.stderr, file=sys.stderr)
        else:
            print("  (slangc produced no output — try running the cmd above manually)", file=sys.stderr)
        return False

    generate_header(str(json_path), str(header_path), full_ns, dependency_source)
    print(f"[slang-gen] Generated: {header_path}")
    return True


REPO_CWD = Path.cwd()


def check_staleness(
    inputs: list[str],
    include_dirs: list[Path],
    record_path: Path | None,
) -> int:
    """Report every input whose written outputs are behind its sources.

    Same record the write path consults, so a green check and a no-op build are
    the same statement: the last run's output list, compared against the
    filesystem. A missing record is stale too -- it means this tree has not been
    generated under the current rule.
    """
    generated_at: float | None = None
    outputs: dict[str, list[str]] = {}
    if record_path is not None and record_path.is_file():
        try:
            data = json.loads(record_path.read_text(encoding="utf-8"))
            generated_at = float(data.get("generatedAt") or 0.0) or None
            outputs = data.get("outputs") or {}
        except (OSError, ValueError):
            generated_at, outputs = None, {}
    stale: list[str] = []
    checked = 0
    for input_path in inputs:
        slang_file = Path(input_path)
        if not slang_file.exists():
            stale.append(f"{slang_file}: missing")
            continue
        if "@gen-skip" in slang_file.read_text(encoding="utf-8"):
            continue
        checked += 1
        if generated_at is None:
            stale.append(f"{slang_file}: no generation record")
            continue
        src_mtime = max(_get_latest_dependency_mtime(slang_file, include_dirs),
                        Path(__file__).resolve().stat().st_mtime)
        if src_mtime > generated_at:
            stale.append(f"{slang_file}: sources or the generator changed since the last generation")
            continue
        key = _repo_rel(slang_file)
        if key not in outputs:
            stale.append(f"{slang_file}: not in the last generation record")
            continue
        for recorded in outputs[key]:
            path = Path(recorded)
            if not path.is_absolute():
                path = REPO_CWD / path
            if not path.exists():
                stale.append(f"{slang_file}: {path.name} is missing")
                break
    for item in stale:
        print(f"[slang-gen] stale: {item}")
    print(f"[slang-gen] {len(stale)} stale of {checked} checked")
    return 1 if stale else 0


def main():
    parser = argparse.ArgumentParser(
        description="Generate C++ headers from Slang reflection JSON."
    )
    parser.add_argument("inputs", nargs="+", help="Path to .slang source file(s)")
    parser.add_argument("--output-dir", required=True, help="Directory for generated headers")
    parser.add_argument("--meta-dir", default=None,
                        help="Directory for reflection JSON (default: --output-dir)")
    parser.add_argument("--namespace", default="ya::slang_types",
                        help="C++ namespace for generated types (default: ya::slang_types)")
    parser.add_argument("--entry", default="vertMain",
                        help="Entry point name for reflection (default: vertMain)")
    parser.add_argument("--include-dir", action="append", dest="include_dirs", metavar="DIR",
                        help="Extra include directory passed to slangc via -I (repeatable)")
    parser.add_argument("--slang-root", default=None,
                        help="Root directory of .slang sources (used to compute relative path for namespaces)")
    parser.add_argument("--force", action="store_true",
                        help="Force regeneration even if header is up-to-date")
    parser.add_argument("--check", action="store_true",
                        help="Report stale or missing generated headers; write nothing, exit 1 when any are stale")
    parser.add_argument("--record-outputs", metavar="PATH", default=None,
                        help="Read and rewrite the generation record: what this batch produced per input")
    parser.add_argument("--record-files", metavar="PATH", default=None,
                        help="Write the inputs this invocation generated for, one per line (repo-relative)")
    args = parser.parse_args()

    generated_at = time.time()
    output_dir = Path(args.output_dir)
    meta_dir = Path(args.meta_dir) if args.meta_dir else output_dir
    include_dirs = [Path(d) for d in (args.include_dirs or [])]
    slang_root = Path(args.slang_root) if args.slang_root else None
    record_path = Path(args.record_outputs) if args.record_outputs else None
    # The previous run is the only thing that knows what it wrote: read it before
    # generating, so a file whose outputs are all still there can be skipped.
    record_generated_at: float | None = None
    record_outputs: dict[str, list[str]] = {}
    if record_path is not None and record_path.is_file():
        try:
            previous = json.loads(record_path.read_text(encoding="utf-8"))
            record_generated_at = float(previous.get("generatedAt") or 0.0) or None
            record_outputs = previous.get("outputs") or {}
        except (OSError, ValueError):
            record_generated_at, record_outputs = None, {}
    if args.record_files:
        # The build owns the group membership; this records what it actually asked
        # for so a checker never has to re-derive it from a glob and disagree.
        record = Path(args.record_files)
        record.parent.mkdir(parents=True, exist_ok=True)
        lines = []
        for item in args.inputs:
            try:
                lines.append(Path(item).resolve().relative_to(REPO_CWD).as_posix())
            except ValueError:
                lines.append(str(Path(item).resolve()))
        record.write_text("\n".join(lines) + "\n", encoding="utf-8")
    if args.check:
        return check_staleness(args.inputs, include_dirs, record_path)
    output_dir.mkdir(parents=True, exist_ok=True)
    meta_dir.mkdir(parents=True, exist_ok=True)
    t_start = time.perf_counter()
    count = 0
    failed: list[str] = []
    for input_path in args.inputs:
        slang_file = Path(input_path)
        if not slang_file.exists():
            print(f"ERROR: Slang source not found: {slang_file}", file=sys.stderr)
            continue
        key = _repo_rel(slang_file)
        entry_outputs = None
        if record_generated_at is not None and key in record_outputs:
            entry_outputs = [Path(item) for item in record_outputs[key]]
        if not _process_one_slang(slang_file, output_dir, args.namespace, args.entry, args.force, include_dirs,
                                  slang_root, meta_dir,
                                  record_entry=entry_outputs, generated_at=record_generated_at):
            failed.append(key)
        count += 1

    # One declaration, one definition. The per-file pass above still writes the
    # raw reflection view; this batch pass then folds every struct/enum onto the
    # file that declares it, so consumers only alias the owner header and stale
    # per-consumer companions disappear.
    existing_inputs = [Path(p) for p in args.inputs if Path(p).exists()]
    rewrite_headers_with_ownership(
        existing_inputs, output_dir, args.namespace, include_dirs, slang_root, meta_dir
    )

    if record_path is not None:
        # Written from the filesystem after the ownership pass: the record says what
        # came out, so its absence and a deleted file are distinguishable.
        produced: dict[str, list[str]] = {}
        for input_path in existing_inputs:
            if _repo_rel(input_path) in failed:
                # A failed compile leaves the old header in place. Recording it
                # would make the next run treat that stale header as fresh.
                continue
            dot_stem, _ = _file_sub_namespace(input_path, slang_root)
            header_path = output_dir / f"{dot_stem}.slang.h"
            produced[_repo_rel(input_path)] = [
                _repo_rel(candidate)
                for candidate in (
                    header_path,
                    material_header_path(header_path),
                    authoring_header_path(header_path),
                )
                if candidate.exists()
            ]
        record_path.parent.mkdir(parents=True, exist_ok=True)
        record_path.write_text(
            json.dumps({"generatedAt": generated_at, "outputs": produced}, indent=1, sort_keys=True) + "\n",
            encoding="utf-8",
        )

    elapsed_ms = int((time.perf_counter() - t_start) * 1000)
    print(f"[slang-gen] {count} file(s) processed in {elapsed_ms}ms")
    if failed:
        print(f"ERROR: {len(failed)} shader(s) failed to compile; their headers were not regenerated:", file=sys.stderr)
        for item in failed:
            print(f"  {item}", file=sys.stderr)
        raise SystemExit(1)


if __name__ == "__main__":
    raise SystemExit(main())
