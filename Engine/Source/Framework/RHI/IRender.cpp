#include "RHI/Render.h"

namespace ya
{

SurfaceId IRender::createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI)
{
    (void)window;
    (void)swapchainCI;
    // A backend that cannot register surfaces reports that as an invalid id
    // rather than by returning a half-built context the caller then owns.
    return {};
}

} // namespace ya
