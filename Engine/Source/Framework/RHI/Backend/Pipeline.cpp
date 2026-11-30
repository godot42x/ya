#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
    #include "RHI/Backend/Vulkan/VulkanPipeline.h"
    #include "RHI/Backend/Vulkan/VulkanRender.h"
#endif
#if YA_HAVE_GL_BACKEND
    #include "OpenGL/GLPipeline.h"
#endif


namespace ya
{

std::shared_ptr<IPipelineLayout> IPipelineLayout::create(
    IRender*                                         render,
    const std::string&                               label,
    const std::vector<PushConstantRange>&            pushConstants,
    const std::vector<stdptr<IDescriptorSetLayout>>& descriptorSetLayouts)
{
    if (!render)
        return nullptr;

    // A backend without a push-constant stage drops the ranges instead of failing, so the
    // pass that owns this layout would record stale bytes and look like a black frame. The
    // device fact is a creation gate, not a hint: refuse the layout here, by name, at the one
    // place that sees both the ranges and who asked for them.
    if (!pushConstants.empty() && !render->supportsPushConstants() && !render->emulatesPushConstants()) {
        YA_CORE_ERROR("pipeline layout '{}' declares {} push-constant range(s), but the {} backend has no "
                      "push-constant stage; the pass that owns this layout cannot run on this device",
                      label,
                      pushConstants.size(),
                      ERenderAPI::getName(render->getAPI()));
        return nullptr;
    }

    // The budget bounds the RANGE, and this is the only place that sees both the whole range and the layout's
    // name. Reported rather than fatal so one bad layout does not hide the others: the layout is invalid on any
    // device that reports the Vulkan minimum, and the recorder does not check the size again.
    for (const PushConstantRange& range : pushConstants) {
        if (static_cast<std::size_t>(range.offset) + range.size > kPushConstantCapacity) {
            YA_CORE_ERROR("pipeline layout '{}' declares push constants [{}, {}) but the portable budget is {} bytes",
                          label,
                          range.offset,
                          range.offset + range.size,
                          kPushConstantCapacity);
        }
    }

    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
    {
        try {
            auto vkRender  = render->as<VulkanRender>();
            auto pipLayout = makeShared<VulkanPipelineLayout>(vkRender, label);
            pipLayout->create(pushConstants, descriptorSetLayouts);
            return pipLayout;
        }
        catch (...) {
            YA_CORE_ERROR("Failed to create VulkanPipelineLayout");
            return nullptr;
        }
    }
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
    {
        // The declarations travel with the layout because a GL program needs them: the
        // binding names are what its blocks and samplers are pointed at when it links.
        std::vector<DescriptorSetLayoutDesc> layouts;
        layouts.reserve(descriptorSetLayouts.size());
        for (const stdptr<IDescriptorSetLayout>& layout : descriptorSetLayouts) {
            if (layout != nullptr) {
                layouts.push_back(layout->getLayoutInfo());
            }
        }
        return makeShared<GLPipelineLayout>(label, std::move(layouts), pushConstants);
    }
#endif
    default:
        return nullptr;
    }
}

std::shared_ptr<IGraphicsPipeline> IGraphicsPipeline::create(IRender* render)
{
    if (!render)
        return nullptr;

    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
    {
        // Create Vulkan pipeline
        // Note: actual implementation will need to include VulkanPipeline.h in cpp file
        // For now, return nullptr - this will be implemented when VulkanPipeline
        // inherits from IGraphicsPipeline
        auto vkRender = render->as<VulkanRender>();
        auto ret      = makeShared<VulkanPipeline>(vkRender);
        YA_CORE_ASSERT(ret != nullptr, "Failed to create VulkanPipeline");
        return ret;
    }
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
        // The object exists; recreate() is the step that stays closed until the
        // compatible-pipeline bake gives it GLSL to compile.
        return GLGraphicsPipeline::create(render);
#endif
    default:
        return nullptr;
    }
}

std::shared_ptr<IComputePipeline> IComputePipeline::create(IRender* render)
{
    if (!render)
        return nullptr;

    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
    {
        auto vkRender = render->as<VulkanRender>();
        auto ret      = makeShared<VulkanComputePipeline>(vkRender);
        YA_CORE_ASSERT(ret != nullptr, "Failed to create VulkanComputePipeline");
        return ret;
    }
#endif
    default:
        return nullptr;
    }
}

std::shared_ptr<IMeshPipeline> IMeshPipeline::create(IRender* render)
{
    if (!render)
        return nullptr;

    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
    {
        auto vkRender = render->as<VulkanRender>();
        auto ret      = makeShared<VulkanMeshPipeline>(vkRender);
        YA_CORE_ASSERT(ret != nullptr, "Failed to create VulkanMeshPipeline");
        return ret;
    }
#endif
    default:
        return nullptr;
    }
}

} // namespace ya
