
#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
    #include "RHI/Backend/Vulkan/VulkanRender.h"
#endif
#if YA_HAVE_GL_BACKEND
    #include "OpenGL/GLRender.h"
#endif

namespace ya
{

namespace
{

/// Whether this build compiles the backend's sources at all.
///
/// Deliberately separate from isRenderAPIAvailable(): a target can be in the
/// graph before its device is (the GL backend is in exactly that state until
/// the device/context step), and the two failures need different messages. A
/// reader told "this build compiles no such backend" goes and looks at the
/// configure; a reader told "compiled in, device not written yet" does not.
bool backendIsInThisBuild(ERenderAPI::T api)
{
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

} // namespace

SurfaceId IRender::createSurfaceContext(INativeWindow& window, const SwapchainCreateInfo& swapchainCI)
{
    (void)window;
    (void)swapchainCI;
    // A backend that cannot register surfaces reports that as an invalid id
    // rather than by returning a half-built context the caller then owns.
    return {};
}

bool IRender::isRenderAPICompiledIn(ERenderAPI::T api)
{
    return backendIsInThisBuild(api);
}

ERenderAPI::T IRender::defaultRenderAPI()
{
#if YA_HAVE_VULKAN_BACKEND
    return ERenderAPI::Vulkan;
#elif YA_HAVE_GL_BACKEND
    return ERenderAPI::OpenGL;
#else
    return ERenderAPI::None;
#endif
}

bool IRender::isRenderAPIAvailable(ERenderAPI::T api)
{
    // The answer is "create() can construct this backend", not "the backend's
    // target is in the graph": a target can be compiled before its device
    // exists, and returning an IRender whose init() can never succeed would move
    // the failure into frame recording. AvailabilityAgreesWithConstruction is
    // what keeps this switch and create()'s cases in step.
    switch (api) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan: return true;
#endif
#if YA_HAVE_GL_BACKEND
    // The device exists: it creates a real context on the startup window and
    // presents through the default framebuffer. Note what "available" does NOT
    // mean here -- this device draws recorded commands, but the compatible
    // pipeline bake is what will give it engine shaders. A caller that needs
    // SSBO-based passes still has to ask getCapabilities().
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

IRender* IRender::create(const RenderCreateInfo& ci)
{
    // One gate for both questions a caller can ask ("can this build create X?"
    // and "give me X"), so the two can never answer differently.
    if (!isRenderAPIAvailable(ci.renderAPI)) {
        // Not a fallback: a backend that cannot produce a device here must say
        // so, and substituting another API would move the failure to whatever
        // reads the frame. Which of the two reasons applies is the difference
        // between "wrong configure" and "work not done yet".
        if (backendIsInThisBuild(ci.renderAPI)) {
            YA_CORE_ERROR("IRender::create: {} is compiled into this build but has no device yet; "
                          "the device/context and command sink are the opengl-backend plan's S4 step",
                          ERenderAPI::getName(ci.renderAPI));
        }
        else {
            YA_CORE_ERROR("IRender::create: {} was requested, but this build compiles no such backend",
                          ERenderAPI::getName(ci.renderAPI));
        }
        return nullptr;
    }

    IRender* render = nullptr;
    switch (ci.renderAPI) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
        render = new VulkanRender();
        break;
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
        render = new GLRender();
        break;
#endif
#if !YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
#endif
#if !YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
#endif
    case ERenderAPI::None:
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
