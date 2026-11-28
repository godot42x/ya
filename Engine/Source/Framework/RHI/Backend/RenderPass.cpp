#include "RHI/Core/RenderPass.h"

#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
#include "RHI/Backend/Vulkan/VulkanRender.h"
#endif


namespace ya
{


std::shared_ptr<IRenderPass> IRenderPass::create(IRender *render, ISwapchain &swapchain, const RenderPassCreateInfo &ci)
{
    if (!render)
        return nullptr;

    switch (render->getAPI())
    {
    case ERenderAPI::Vulkan:
#if YA_HAVE_VULKAN_BACKEND
    {
        auto ret = makeShared<VulkanRenderPass>(render->as<VulkanRender>(), &swapchain);
        ret->recreate(ci);
        return ret;
    }
#else
        YA_CORE_ERROR("IRenderPass::create: Vulkan requested, but this build compiles no Vulkan backend");
        return nullptr;
#endif
    default:
        return nullptr;
    }
}

} // namespace ya
