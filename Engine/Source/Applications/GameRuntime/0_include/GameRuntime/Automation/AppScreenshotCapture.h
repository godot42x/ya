#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/RenderDefines.h"
#include "Core/Api.h"

#include <cstdint>
#include <memory>
#include <string>

namespace ya
{

struct IBuffer;
struct IRender;
enum class EAutomationScreenshotTarget : uint8_t;
class CommandBuffer;
struct OffscreenJobQueueService;
struct OffscreenJobState;
class RenderGraphExecutor;
struct ImageResource;
struct Texture;

struct AppScreenshotCaptureState
{
    std::string                        outputPath;
    std::shared_ptr<IBuffer>           readbackBuffer;
    std::shared_ptr<OffscreenJobState> pendingJob;
    std::shared_ptr<RenderGraphExecutor> copyExecutor;
    std::shared_ptr<ImageResource>     presentationSourceImage;
    uint32_t                           width                         = 0;
    uint32_t                           height                        = 0;
    uint64_t                           recordedTick                  = 0;
    EFormat::T                         sourceFormat                  = EFormat::Undefined;
    EAutomationScreenshotTarget        target                        = static_cast<EAutomationScreenshotTarget>(0);
    bool                               bCompleted                    = false;
    bool                               bFailed                       = false;
    bool                               bPendingPresentationCapture   = false;
    bool                               bPresentationCopyRecorded     = false;
};

class YA_GAME_RUNTIME_API AppScreenshotCapture
{
  public:
    /// `outReason` receives why when the request is refused. "failed to enqueue"
    /// alone cannot tell a missing presentation image from an unsupported format.
    static bool request(IRender* render,
                        const OffscreenJobQueueService& offscreenQueueService,
                        std::shared_ptr<ImageResource> postprocessSourceImage,
                        std::shared_ptr<ImageResource> viewportSourceImage,
                        std::shared_ptr<ImageResource> presentationSourceImage,
                        AppScreenshotCaptureState& state,
                        const std::string& outputPath,
                        EAutomationScreenshotTarget target,
                        std::string* outReason = nullptr);
    /// Append a presentation readback copy pass to the live presentation
    /// graph, instead of recording a standalone copy outside the graph.
    static bool appendPresentationCapture(uint64_t                   hostTick,
                                          AppScreenshotCaptureState& state,
                                          RenderGraph&               graph,
                                          RGTextureHandle            presentationOutput,
                                          Extent2D                   presentationExtent);
    static bool tryFinalize(uint64_t currentHostTick, AppScreenshotCaptureState& state);
    static void reset(AppScreenshotCaptureState& state);
};

} // namespace ya
