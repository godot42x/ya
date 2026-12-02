
#include "RHI/Core/FrameBuffer.h"
#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
    #include "RHI/Backend/Vulkan/VulkanFrameBuffer.h"
#endif
#if YA_HAVE_GL_BACKEND
    #include "OpenGL/GLFrameBuffer.h"
    #include "OpenGL/GLRender.h"
#endif

namespace ya
{

stdptr<IFrameBuffer> IFrameBuffer::create(IRender* render, const FrameBufferCreateInfo& ci)
{
    YA_CORE_ASSERT(render != nullptr, "IFrameBuffer::create requires a valid render backend");

    auto api = render->getAPI();
    switch (api) {
    case ERenderAPI::None:
        break;
    case ERenderAPI::OpenGL:
#if YA_HAVE_GL_BACKEND
    {
        auto glRender = dynamic_cast<GLRender*>(render);
        if (glRender == nullptr) {
            YA_CORE_ERROR("IFrameBuffer::create: OpenGL requested, but the device is not a GLRender");
            return nullptr;
        }
        auto fb = makeShared<GLFrameBuffer>(*glRender);
        if (!fb->recreate(ci)) {
            return nullptr;
        }
        return fb;
    }
#else
        YA_CORE_ERROR("IFrameBuffer::create: OpenGL requested, but this build compiles no OpenGL backend");
        return nullptr;
#endif
    case ERenderAPI::Vulkan:
#if YA_HAVE_VULKAN_BACKEND
    {
        auto fb = makeShared<VulkanFrameBuffer>(render->as<VulkanRender>());
        fb->recreate(ci);
        return fb;
    }
#else
        YA_CORE_ERROR("IFrameBuffer::create: Vulkan requested, but this build compiles no Vulkan backend");
        return nullptr;
#endif
    case ERenderAPI::DirectX12:
    case ERenderAPI::Metal:
    case ERenderAPI::ENUM_MAX:
        break;
    }
    UNREACHABLE();
    return nullptr;
}

} // namespace ya
