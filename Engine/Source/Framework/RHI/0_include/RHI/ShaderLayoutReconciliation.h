#pragma once

#include "RHI/RenderDefines.h"
#include "RHI/Shader.h"

#include <optional>
#include <string>
#include <vector>

namespace ya::rhi
{

/// Why the caller's descriptor set layouts cannot serve what the shader stages
/// ask for, or `std::nullopt` when they can.
///
/// This is the declaration side meeting the reflection side: a layout is written in
/// C++, the bindings a shader actually reads come from SPIR-V, and nothing makes the
/// two agree except this check. It deliberately allows a layout that declares *more*
/// than one shader reads (that is how passes share a layout), and it maps a reflected
/// uniform block onto either a static or a dynamic uniform buffer: the shader cannot
/// say which one, only the layout can (see `RHI-INV-03`).
///
/// A mismatch here is a pipeline that would bind a descriptor the shader never reads,
/// or read one that was never bound -- both render wrong instead of failing.
YA_RHI_API std::optional<std::string> reconcileDescriptorLayouts(const std::vector<DescriptorSetLayoutDesc>& callerLayouts,
                                                               const std::vector<ShaderReflection::ShaderResources>& stages);

} // namespace ya::rhi
