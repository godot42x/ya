#pragma once

#include "Core/Api.h"
#include "Graph/RenderGraph.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ya
{

struct App;
struct AppDesc;
struct AppAutomationOptions;
class CommandBuffer;
struct IRender;
struct OffscreenJobQueueService;
struct ImageResource;
struct Texture;

struct AppAutomationTickContext
{
    IRender*                                render                            = nullptr;
    std::shared_ptr<ImageResource>          postprocessImage                  = nullptr;
    std::shared_ptr<ImageResource>          viewportImage                     = nullptr;
    std::shared_ptr<ImageResource>          presentationImage                 = nullptr;
    std::function<bool()>                   requestRenderDocCapture;
    std::function<bool()>                   isRenderDocCapturePending;
    std::function<bool()>                   isRenderDocCaptureTerminal;
    uint64_t                                hostTick                          = 0;
};

class YA_GAME_RUNTIME_API AppAutomation
{
  public:
    static bool isTickAutomationEnabled(const App& app);
    static void loadConfig(AppDesc& appDesc);
    static void applyStartupOverrides(AppDesc& appDesc);
    static void applyLogOverrides(const AppDesc& appDesc);
    static void applyRuntimeOverrides(App& app);
    static bool shouldDeferQuit(const App& app);
    static OffscreenJobQueueService buildOffscreenJobQueueService(App& app);
    static bool appendPresentationCapture(uint64_t        hostTick,
                                          RenderGraph&    graph,
                                          RGTextureHandle presentationOutput,
                                          Extent2D        presentationExtent,
                                          uint32_t        presentationImageIndex);
    /// Camera pose for the frame about to render, keyed on the recorded frame index.
    static void applyCameraPose(App& app);
    static void onTickCompleted(App& app, const AppAutomationTickContext& tickContext);
    /// The painter states that this tick actually presented chrome. The gate
    /// does not know what chrome is; it only needs to know something reached the window.
    static void notePresentedUiFrame(App& app);
    /// The run asked for a PNG and is about to exit: did it get one? False means
    /// it did not; the error is logged here and the caller must exit non-zero.
    static bool reportCaptureOutcome(App& app);
};

} // namespace ya
