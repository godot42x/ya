#pragma once

// Opt-in marker for slang_gen_header.py. A struct carrying [YaMaterialParams]
// that is the element of a constant buffer is emitted as a C++ parameter table
// (name, kind, offset, size) plus an external reflection block, in a
// <stem>.material.h companion to the generated <stem>.slang.h. Unmarked
// uniform buffers get no companion, so existing generated headers and their
// consumers stay unchanged. The attribute type itself is not a shader
// parameter and is not emitted.
[__AttributeUsage(_AttributeTargets.Struct)]
struct YaMaterialParamsAttribute
{
};

// Opt-in marker for fields that exist in the document/inspector schema but not
// in the GPU UBO (render state such as doubleSided). The struct is parsed by
// slang_gen_header.py and appended to the generated authoring params; it is
// never declared as a constant buffer and therefore costs no GPU bytes.
[__AttributeUsage(_AttributeTargets.Struct)]
struct YaMaterialAuthoringAttribute
{
};

// Opt-in marker for a material enum. An enum carrying [YaMaterialEnum] is
// emitted (as enum class, by the usual enum rule) together with a name<->value
// table and a parse<Name>(std::string_view) -> std::optional<int32_t> lookup in
// the <stem>.material.h companion. The parameter table stays offset-writable
// scalars/vectors/matrices; the enum itself is written as its int32 value.
//
// The marker has no attribute-type declaration on purpose: this Slang exposes
// no enum target in _AttributeTargets (only Struct is used above), and an
// unknown attribute on a declaration is tolerated by the compiler. The
// generator scans the bare [YaMaterialEnum] spelling.

