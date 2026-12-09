#pragma once

// The spirv-cross-typed half of shader reflection. Public headers carry the result types only;
// the compiler-specific types stay behind this file so including RHI/Shader.h does not pull
// spirv-cross into every translation unit that reads a descriptor.

#include "RHI/Shader.h"

#include <format>
#include <string>

#include <spirv_cross/spirv_cross.hpp>

namespace std
{

template <>
struct formatter<spirv_cross::SPIRType> : formatter<std::string>
{
    auto format(const spirv_cross::SPIRType& type, std::format_context& ctx) const
    {
        return std::format_to(ctx.out(),
                              "[ SPIRType: {}, vecsize: {}, columns: {}, array size: {} ]",
                              static_cast<int>(type.basetype),
                              type.vecsize,
                              type.columns,
                              type.array.size());
    }
};

} // namespace std

namespace ya::shader_internal
{

uint32_t spirvTypeSize(const spirv_cross::SPIRType& type);
uint32_t vertexAlignedOffset(uint32_t currentOffset, const spirv_cross::SPIRType& type);
ShaderReflection::DataType spirTypeToDataType(const spirv_cross::SPIRType& type);

} // namespace ya::shader_internal
