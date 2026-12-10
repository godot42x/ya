#pragma once

#include "RHI/RenderDefines.h"

#include <cstdint>

namespace ya
{

/// The material parameter set's binding, declared once: a pass's descriptor set
/// layout and the pipeline cache's namespace are the same fact, so both read this
/// constant instead of two literals that drift apart.
///
/// The dynamic type is what lets one set serve every material -- the draw supplies
/// the per-material offset (see `MaterialDescPool`). A static type here still
/// compiles and still draws the first material correctly, then hands that
/// material's parameters to every other mesh.
inline constexpr DescriptorSetLayoutBinding kMaterialParamBindingFragment{
    .binding         = 0,
    .descriptorType  = EPipelineDescriptorType::UniformBufferDynamic,
    .descriptorCount = 1,
    .stageFlags      = EShaderStage::Fragment,
};

inline constexpr DescriptorSetLayoutBinding kMaterialParamBindingVertexFragment{
    .binding         = 0,
    .descriptorType  = EPipelineDescriptorType::UniformBufferDynamic,
    .descriptorCount = 1,
    .stageFlags      = EShaderStage::Vertex | EShaderStage::Fragment,
};

/// Bump when a fact joins the fold below: a blob written under the smaller fold
/// must not be read under the larger one.
inline constexpr uint64_t kMaterialParamBindingSchema = 1;

constexpr uint64_t foldPipelineShapeField(uint64_t hash, uint64_t value)
{
    for (uint32_t byte = 0; byte < 8; ++byte)
    {
        hash = (hash ^ ((value >> (byte * 8)) & 0xffull)) * 1099511628211ull;
    }
    return hash;
}

/// Hash of the pipeline-shape facts C++ declares and shader reflection cannot see:
/// SPIR-V carries no descriptor type, so whether a binding is addressed with a
/// dynamic offset exists only here. The driver's pipeline cache key ignores that
/// difference -- a blob written for a static layout comes back for a dynamic one,
/// and every draw then reads the descriptor's base offset instead of its own slot.
///
/// Folding the declaration into the blob's namespace makes that impossible: change
/// a type above and the namespace moves with it, so the old blob is never read.
/// `MaterialParamBindingsTest` pins the value for exactly that reason.
constexpr uint64_t materialParamBindingFingerprint()
{
    constexpr DescriptorSetLayoutBinding kFolded[] = {kMaterialParamBindingFragment,
                                                      kMaterialParamBindingVertexFragment};
    uint64_t hash = 14695981039346656037ull;
    hash          = foldPipelineShapeField(hash, kMaterialParamBindingSchema);
    for (const DescriptorSetLayoutBinding& binding : kFolded)
    {
        hash = foldPipelineShapeField(hash, binding.binding);
        hash = foldPipelineShapeField(hash, static_cast<uint64_t>(binding.descriptorType));
        hash = foldPipelineShapeField(hash, binding.descriptorCount);
        hash = foldPipelineShapeField(hash, static_cast<uint64_t>(binding.stageFlags));
    }
    return hash;
}

} // namespace ya
