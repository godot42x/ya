#include "RHI/Core/RenderPass.h"

#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
    #include "RHI/Backend/Vulkan/VulkanRender.h"
#endif
#if YA_HAVE_GL_BACKEND
    #include "OpenGL/GLRender.h"
    #include "OpenGL/GLRenderPass.h"
#endif


namespace ya
{


std::shared_ptr<IRenderPass> IRenderPass::create(IRender* render, ISwapchain& swapchain, const RenderPassCreateInfo& ci)
{
    if (!render)
        return nullptr;

    switch (render->getAPI()) {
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
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
    {
        // GL has no render-pass object and no per-pass swapchain binding: the pass
        // binds the framebuffer it is handed at begin(). The swapchain parameter
        // therefore names the present target this pass describes, and nothing in the
        // pass has to hold it.
        auto glRender = dynamic_cast<GLRender*>(render);
        if (glRender == nullptr) {
            YA_CORE_ERROR("IRenderPass::create: OpenGL requested, but the device is not a GLRender");
            return nullptr;
        }
        auto ret = makeShared<GLRenderPass>(*glRender);
        if (!ret->recreate(ci)) {
            return nullptr;
        }
        return ret;
    }
#endif
    default:
        return nullptr;
    }
}

} // namespace ya
