#pragma once

#include "Core/Api.h"

#include <functional>

namespace ya
{

struct IRender;
class CommandBuffer;
class GUIRenderSurface;
struct ScreenDrawList;
struct ScreenDrawRecorder;
struct UIFrameSnapshot;

/// Record one UI frame into a GUI surface.
///
/// This is the shape that knows nothing about windows, swapchains or presenting:
/// it needs an image to draw into and a command buffer to record into, and both
/// GUIRenderSurface variants provide that (createOffscreen for an owned image,
/// wrapExternal for a swapchain import). Window hosts and offline shots call the
/// same function, which is why an offscreen frame looks like a presented one
/// instead of resembling it.
///
/// Lives in compose, not in the host: depending on the host to record a frame
/// would put SDL and a window lifecycle behind every screenshot.
[[nodiscard]] YA_GUI_COMPOSE_API CommandBuffer* recordGuiSnapshotToSurface(
    IRender&                                    render,
    GUIRenderSurface&                           surface,
    CommandBuffer&                             cmdBuf,
    const UIFrameSnapshot&                      snapshot,
    Extent2D                                    logicalExtent,
    ScreenDrawRecorder&                         recorder,
    const glm::vec4&                            clearColor,
    const std::function<void(ScreenDrawList&)>& composeExtra     = {},
    const std::function<void()>&                preSubmit        = {},
    bool                                        bWriteFrameGpuTiming = false);

} // namespace ya
