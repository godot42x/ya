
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

bool IRender::isRenderAPIAvailable(ERenderAPI::T api)
{
    // The macros ARE the answer: they are what makes the concrete backend's
    // sources (and therefore its class) part of this build. A separate list of
    // "supported APIs" could disagree with the targets that were compiled.
    switch (api) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan: return true;
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL: return true;
#endif
    case ERenderAPI::None:
    case ERenderAPI::DirectX12:
    case ERenderAPI::Metal:
    case ERenderAPI::ENUM_MAX:
        break;
    }
    return false;
}

IRender *IRender::create(const RenderCreateInfo &ci)
{
    // One gate for both questions a caller can ask ("can this build create X?"
    // and "give me X"), so the two can never answer differently.
    if (!isRenderAPIAvailable(ci.renderAPI)) {
        // Not a fallback: a backend this build did not compile cannot create a
        // device, and substituting another API would move the failure to
        // whatever reads the frame.
        YA_CORE_ERROR("IRender::create: {} was requested, but this build compiles no such backend",
                      ERenderAPI::getName(ci.renderAPI));
        return nullptr;
    }

    IRender *render = nullptr;
    switch (ci.renderAPI) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
        render = new VulkanRender();
        break;
#endif
#if !YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
#endif
    case ERenderAPI::None:
    case ERenderAPI::OpenGL:
    case ERenderAPI::DirectX12:
    case ERenderAPI::Metal:
    case ERenderAPI::ENUM_MAX:
        // isRenderAPIAvailable() said this one is compiled in, so the factory
        // has a case for it: reaching here means the gate and the cases were
        // edited apart.
        UNREACHABLE();
        break;
    }
    render->_renderAPI = ci.renderAPI;
    return render;
}

} // namespace ya
