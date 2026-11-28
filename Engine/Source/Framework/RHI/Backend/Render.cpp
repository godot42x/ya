
#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
#include "RHI/Backend/Vulkan/VulkanRender.h"
#endif

namespace ya
{

SurfaceId IRender::createSurfaceContext(INativeWindow& window, const SwapchainCreateInfo& swapchainCI)
{
    (void)window;
    (void)swapchainCI;
    // A backend that cannot register surfaces reports that as an invalid id
    // rather than by returning a half-built context the caller then owns.
    return {};
}

IRender *IRender::create(const RenderCreateInfo &ci)
{

    IRender *render = nullptr;
    switch (ci.renderAPI) {
    case ERenderAPI::Vulkan:
#if YA_HAVE_VULKAN_BACKEND
    {
        render = new VulkanRender();
    } break;
#else
        // Not a fallback: a build without a backend cannot create a device,
        // and pretending another API was requested would move the failure to
        // whatever reads the frame.
        YA_CORE_ERROR("IRender::create: Vulkan requested, but this build compiles no Vulkan backend");
        return nullptr;
#endif
    case ERenderAPI::None:
    case ERenderAPI::OpenGL:
    case ERenderAPI::DirectX12:
    case ERenderAPI::Metal:
    case ERenderAPI::ENUM_MAX:
        UNREACHABLE();
        break;
    }
    render->_renderAPI = ci.renderAPI;
    return render;
}

} // namespace ya
