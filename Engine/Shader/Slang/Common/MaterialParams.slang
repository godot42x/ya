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
