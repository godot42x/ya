#pragma once

#include "RHI/Shader.h"

#include <memory>

namespace ya::shader_slang
{

/// The processor that compiles Slang source into SPIR-V, and reflects the result through
/// spirv-cross. It is the only thing in the engine that links the Slang runtime, so a caller
/// that needs compilation asks for it explicitly:
///
///     ShaderProcessorFactory().withProcessorFactory(&ya::shader_slang::makeProcessor).FactoryNew()
YA_SHADER_SLANG_API std::shared_ptr<IShaderProcessor> makeProcessor();

} // namespace ya::shader_slang
