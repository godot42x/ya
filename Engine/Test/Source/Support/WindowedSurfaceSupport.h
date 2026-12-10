#pragma once

// ============================================================================
// WindowedSurfaceSupport - the window and surface fixtures the two windowed
// gates share.
//
// Creating a real window, a real device and real swapchains is what makes these
// suites worth running and what makes them expensive, so the fixtures live in
// one header both gates include: Source/Windowed/ keeps the cases that only need
// a window to exist (and never wait for the compositor), Source/WindowedPresent/
// keeps the ones that drive actual acquire/submit/present loops.
//
// What belongs here is shared setup, not test policy: a case decides what it
// presents and asserts on; these helpers only spell "a window", "a device for
// that window" and "one frame that presents these surfaces" the way the product
// does, so a fixture cannot drift from the frame loop it stands for.
// ============================================================================

#include "RHI/Core/PresentFrame.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/SurfaceId.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdint>
#include <span>

namespace ya::test
{

inline bool createTestWindow(SDLNativeWindow& window, const char* title, uint32_t width, uint32_t height)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::Vulkan,
        .title     = title,
        .width     = width,
        .height    = height,
    });
}

/// One presentable size with readback enabled: what every case here presents.
inline SwapchainCreateInfo testSurfaceDesc(uint32_t width, uint32_t height)
{
    return SwapchainCreateInfo{
        .bEnableTransferSrc = true,
        .width              = width,
        .height             = height,
    };
}

/// A device created for exactly one window -- the startup surface case. The
/// window is handed to the device, and the case asks for its surface back by
/// that window rather than assuming a rank.
inline RenderCreateInfo testRenderCI(INativeWindow& startupWindow, uint32_t width, uint32_t height)
{
    return RenderCreateInfo{
        .renderAPI       = ERenderAPI::Vulkan,
        .startupSurfaces = {
            StartupSurfaceDesc{
                .surface     = &startupWindow,
                .swapchainCI = testSurfaceDesc(width, height),
            },
        },
    };
}

/// One frame that presents the given surfaces, spelled the way a real frame is:
/// the device opens the frame (waiting the previous frame's GPU work), each
/// surface acquires, ONE submission carries every acquired surface's sync pair
/// plus that surface's legalizing command, then each presents.
inline bool presentOneFrame(IRender& render, std::span<IRenderSurfaceContext*> surfaces)
{
    render.beginRecordedFrame();

    FFrameSubmission submission;
    for (IRenderSurfaceContext* surface : surfaces) {
        FPresentFrame frame{.surface = surface};
        if (!acquirePresentFrame(frame)) {
            return false;
        }
        // Nothing is drawn here, so an acquired image's work is the surface's own
        // legalizing command -- which is also what a product frame submits when it
        // has nothing to fill an image with. add() inserts that command.
        if (!submission.add(frame, {})) {
            return false;
        }
    }
    return submission.submitAndPresent(render);
}

inline bool presentOneFrame(IRender& render, IRenderSurfaceContext& surface)
{
    IRenderSurfaceContext* one[] = {&surface};
    return presentOneFrame(render, std::span<IRenderSurfaceContext*>(one));
}

/// The SDL minimized flag is set and cleared by the platform's window-manager
/// notification, which lands on the event queue after the transition itself
/// (macOS miniaturizes through a dock animation), so a single immediate check
/// races the platform and skips a case that actually works. Pump the queue and
/// give the transition a deadline; false means the platform really did not
/// perform it -- the honest skip the minimize guards document.
inline bool waitForMinimized(const SDLNativeWindow& window, bool minimized)
{
    constexpr uint32_t kTransitionTimeoutMs = 2000;
    const auto         deadline             = std::chrono::steady_clock::now() + std::chrono::milliseconds(kTransitionTimeoutMs);
    while (window.isMinimized() != minimized) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        SDL_Delay(10);
        SDL_PumpEvents();
    }
    return true;
}

/// Whether this build can construct a Vulkan device at all. Both windowed gates
/// are compiled in every configuration, so a case that needs a backend this
/// build does not have must skip: a GL-only configure reporting the Vulkan
/// cases red for being absent is a false signal about the gate.
inline bool vulkanDeviceAvailable()
{
    return IRender::isRenderAPIAvailable(ERenderAPI::Vulkan);
}

} // namespace ya::test
