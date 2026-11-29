#pragma once

namespace ya
{
namespace gl
{

/// Which GLSL family a context compiles, as opposed to which version it accepts.
///
/// The two are separate device facts: a desktop core context takes any version at
/// or above its floor and rejects the ESSL profile, while a GLES 3.0 / WebGL2
/// context takes ESSL 300 only. Source is written for one family, so a program
/// has to be checked against the family before its version is even meaningful.
///
/// The VERSION is not part of this enum: it is GLRender::glslVersion(), because a
/// GL 4.1 context and a GL 4.5 context are the same family and different floors.
///
/// The shader bake (which emits one program per permutation, per family) declares
/// its own view of these two families; when it is ported this enum is what it
/// must use, so a source and a context cannot disagree about the spelling.
enum class EGlslDialect
{
    Desktop = 0,
    Es,
};

[[nodiscard]] inline const char* glslDialectName(EGlslDialect dialect)
{
    return dialect == EGlslDialect::Es ? "ESSL" : "desktop GLSL";
}

} // namespace gl
} // namespace ya
