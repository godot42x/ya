#include "RHI/ShaderLayoutReconciliation.h"

#include <format>

namespace ya::rhi
{
namespace
{
const DescriptorSetLayoutBinding* findBinding(const std::vector<DescriptorSetLayoutDesc>& layouts, uint32_t set,
                                              uint32_t binding)
{
    if (set >= layouts.size())
    {
        return nullptr;
    }
    for (const DescriptorSetLayoutBinding& candidate : layouts[set].bindings)
    {
        if (candidate.binding == binding)
        {
            return &candidate;
        }
    }
    return nullptr;
}

bool isBufferKind(EPipelineDescriptorType::T type)
{
    return type == EPipelineDescriptorType::UniformBuffer || type == EPipelineDescriptorType::UniformBufferDynamic;
}

bool isSampledImageKind(EPipelineDescriptorType::T type)
{
    return type == EPipelineDescriptorType::CombinedImageSampler || type == EPipelineDescriptorType::SampledImage ||
           type == EPipelineDescriptorType::Sampler;
}

std::string describeType(EPipelineDescriptorType::T type)
{
    switch (type)
    {
    case EPipelineDescriptorType::UniformBuffer:
        return "UniformBuffer";
    case EPipelineDescriptorType::StorageBuffer:
        return "StorageBuffer";
    case EPipelineDescriptorType::UniformBufferDynamic:
        return "UniformBufferDynamic";
    case EPipelineDescriptorType::StorageBufferDynamic:
        return "StorageBufferDynamic";
    case EPipelineDescriptorType::Sampler:
        return "Sampler";
    case EPipelineDescriptorType::CombinedImageSampler:
        return "CombinedImageSampler";
    case EPipelineDescriptorType::SampledImage:
        return "SampledImage";
    case EPipelineDescriptorType::StorageImage:
        return "StorageImage";
    default:
        return "Unknown";
    }
}

std::optional<std::string> requireBinding(const std::vector<DescriptorSetLayoutDesc>& layouts, uint32_t set,
                                          uint32_t binding, std::string_view what, const char* expectedKind)
{
    const DescriptorSetLayoutBinding* found = findBinding(layouts, set, binding);
    if (found == nullptr)
    {
        return std::format("the shader reads {} at set {} binding {}, but no layout declares it", what, set, binding);
    }
    if (!isBufferKind(found->descriptorType) && !isSampledImageKind(found->descriptorType))
    {
        return std::format("set {} binding {} is declared as {}, which cannot carry {}", set, binding,
                           describeType(found->descriptorType), what);
    }
    if (std::string_view(expectedKind) == "block" && !isBufferKind(found->descriptorType))
    {
        return std::format("the shader reads a uniform block at set {} binding {}, but the layout declares {} (a "
                           "block needs UniformBuffer or UniformBufferDynamic)",
                           set, binding, describeType(found->descriptorType));
    }
    if (std::string_view(expectedKind) == "image" && !isSampledImageKind(found->descriptorType))
    {
        return std::format("the shader samples an image at set {} binding {}, but the layout declares {}", set, binding,
                           describeType(found->descriptorType));
    }
    return std::nullopt;
}
} // namespace

std::optional<std::string> reconcileDescriptorLayouts(const std::vector<DescriptorSetLayoutDesc>& callerLayouts,
                                                     const std::vector<ShaderReflection::ShaderResources>& stages)
{
    for (const ShaderReflection::ShaderResources& stage : stages)
    {
        for (const ShaderReflection::UniformBuffer& block : stage.uniformBuffers)
        {
            if (auto why = requireBinding(callerLayouts, block.set, block.binding, "uniform block " + block.name, "block"))
            {
                return why;
            }
        }
        for (const ShaderReflection::Resource& image : stage.sampledImages)
        {
            if (auto why = requireBinding(callerLayouts, image.set, image.binding, "sampled image " + image.name, "image"))
            {
                return why;
            }
            const DescriptorSetLayoutBinding* found = findBinding(callerLayouts, image.set, image.binding);
            if (found != nullptr && found->descriptorCount < image.arraySize)
            {
                return std::format("set {} binding {} is declared with {} descriptor(s) but the shader indexes {}",
                                   image.set, image.binding, found->descriptorCount, image.arraySize);
            }
        }
    }
    return std::nullopt;
}

} // namespace ya::rhi
