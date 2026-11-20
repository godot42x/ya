#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/Stage/IRenderStage.h"

#include "ScreenSpace.TAA.slang.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ya
{

class FrameRecording;
struct IRender;
struct RenderTexture;
struct Scene;

// ── Jitter ────────────────────────────────────────────────────────────
//
// The camera offset is the whole reason TAA can resolve detail finer than the
// raster grid: every frame samples the scene half a pixel away from the last
// one, and the resolve averages the samples back into one image. It is applied
// to the projection matrix (a clip-space shift), never to the View's stored
// camera, so which pixels a frame covers is a pipeline decision and the passes
// that must not move (picking, debug overlays, postprocess) keep the exact
// projection their owners declared.

/// One frame's sub-pixel camera offset in the two spaces it has to satisfy: the
/// projection is shifted in NDC, the inspector talks in pixels.
struct TaaJitter
{
    glm::vec2 pixels{0.0f, 0.0f};
    glm::vec2 ndc{0.0f, 0.0f};
};

/// Halton(2,3) offset for `frameIndex`, scaled to half a pixel either way.
///
/// Deterministic on purpose: the frame's own tick is the index, so a capture
/// pinned with `--screenshot-frame` reproduces the same jitter pattern, and two
/// runs of the same scene resolve the same image.
[[nodiscard]] TaaJitter makeTaaJitter(uint64_t frameIndex, Extent2D extent);

/// Shift a projection so every clip position gains `ndcOffset` in NDC.
///
/// Derived from clip = P * v: adding `ndc * clip.w` to clip.x/clip.y shifts the
/// perspective divide's result by exactly `ndc`, for any projection whose
/// clip.w comes from column 2/3 (perspective and orthographic both do).
[[nodiscard]] glm::mat4 applyTaaJitter(const glm::mat4& projection, glm::vec2 ndcOffset);

// ── History policy ────────────────────────────────────────────────────
//
// Every branch below is a condition a user can hit, and each one is named so a
// frame that "went soft" can be attributed instead of guessed at.

enum class ETaaInvalidation : uint8_t
{
    None,
    /// No history yet: the first frame this View runs TAA.
    FirstUse,
    /// The View's extent changed; the stored image no longer lines up.
    Resized,
    /// The colour format changed, so the stored image is a different encoding.
    FormatChanged,
    /// The View's targets were re-created (a pipeline switch, an attachment set
    /// change). The old history belongs to an image this View no longer owns.
    ViewTargetsRecreated,
    /// The View now renders a different Scene.
    SceneChanged,
    /// The camera moved further in one frame than any camera should: past the
    /// threshold the reprojection is no longer "the same shot", so the history
    /// is dropped wholesale instead of being dragged across the screen.
    CameraJump,
};

[[nodiscard]] const char* toString(ETaaInvalidation reason);

/// The per-View temporal state: which of the two history images is the resolved
/// output, what the camera was when it was written, and whether it still
/// describes this frame.
struct TaaViewHistory
{
    uint64_t    generation     = 0;
    const Scene* scene          = nullptr;
    Extent2D    extent{};
    EFormat::T  format          = EFormat::Undefined;
    glm::mat4   previousViewProjection{1.0f};
    glm::vec3   previousCameraPos{0.0f};
    /// The image this frame will write, which is the image the next frame reads.
    uint32_t    writeIndex      = 0;
    uint32_t    resolvedFrames  = 0;
    /// Submission this View was last resolved on; a View that stops being
    /// declared has its history dropped instead of accumulating images.
    uint64_t    lastSeenFrame   = 0;
};

struct TaaViewDecision
{
    ETaaInvalidation reason = ETaaInvalidation::None;
    uint32_t         readIndex  = 0;
    uint32_t         writeIndex = 1;
    bool             bValid     = false;
};

/// Whether `history` still describes a frame rendered from `cameraPos` into a
/// `extent`/`format` target of `generation` for `scene`.
///
/// Free function, no device: the rules decide whether an image is reused, and a
/// rule that cannot be tested without a GPU is a rule nobody tests.
[[nodiscard]] TaaViewDecision decideTaaHistory(const TaaViewHistory& history,
                                               uint64_t              generation,
                                               const Scene*          scene,
                                               Extent2D              extent,
                                               EFormat::T            format,
                                               glm::vec3             cameraPos,
                                               float                 maxCameraJump);

/// Counters, so "the history was dropped" is a number and not a suspicion. Read
/// by the debug HUD/tests; nothing in the frame path consumes them.
struct TaaStats
{
    uint64_t resolvedFrames = 0;
    uint32_t lastExtentWidth = 0;
    uint32_t lastExtentHeight = 0;
    uint64_t invalidations[7]{}; // indexed by ETaaInvalidation
};

// ── Stage ─────────────────────────────────────────────────────────────

/// Everything the resolve pass needs that the pipeline already knows.
struct TaaPassContext
{
    RenderGraph&              graph;
    const RenderStageContext& stageCtx;
    FrameRecording*           submission       = nullptr;
    uint64_t                  viewId           = 0;
    /// Identity of the View's target allocation for this frame. History dies
    /// with it: a resize, a format change or a pipeline switch replaces it.
    uint64_t                  targetGeneration = 0;
    const Scene*              scene            = nullptr;
    Extent2D                  viewExtent{};
    /// This frame's jittered 3D colour and the depth written by the same
    /// projection.
    RGTextureHandle           color{};
    RGTextureHandle           depth{};
    /// Whether the colour stream was rasterized through the engine's flipped
    /// viewport. A pipeline fact, not an effect setting (the deferred GBuffer
    /// pass is; a Forward pass that renders with the same convention is too).
    bool                      bColorStreamVerticallyFlipped = true;
    /// Whether this View asked for its two debug images (history weight,
    /// reprojection velocity). The View's own frame input, so a View nobody
    /// inspects keeps them inside the graph.
    bool                      bExportDebugTargets = false;
};

/// Temporal anti-aliasing: one resolve pass per View, a ping-pong history pair
/// per View, and the policy that decides when that history stops describing the
/// frame.
///
/// It is a device object plus a per-View cache; it owns no View target and no
/// frame resource. The pipeline hands it the colour stream and the depth, and
/// gets back the stream everything downstream should use. Deferred is the first
/// strategy to call it; Forward is meant to hand it the same inputs.
struct YA_RENDER_3D_API TaaStage : public IRenderStage
{
    using FrameData = slang_types::ScreenSpace::TAA::FrameData;

    /// Debug views. Not published yet: the stage creates both when asked, but
    /// the export chain and the View output fields are still unwired.
    static constexpr std::string_view kHistoryWeightExportName = "TAA.HistoryWeight";
    static constexpr std::string_view kVelocityExportName      = "TAA.Velocity";
    /// Debug colour = velocity pixels per frame * this, so a 60 Hz pan reads as
    /// a gradient instead of saturating immediately. The slot label says it too.
    static constexpr float kVelocityDebugScale = 1.0f / 16.0f;
    /// A camera that moves further than this in one frame is a cut, not a pan.
    /// Gameplay cameras move centimetres per frame; scene loads and teleports
    /// move units.
    static constexpr float kDefaultMaxCameraJump = 100.0f;

    IRender*                     _render = nullptr;
    stdptr<IGraphicsPipeline>    _pipeline;
    stdptr<IGraphicsPipeline>    _debugPipeline;
    stdptr<IPipelineLayout>      _pipelineLayout;
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _inputDSL;

    bool  _bEnabled          = false;
    /// How much of the resolved image is history. 0.9 = 10% current frame.
    float _historyBlend      = 0.9f;
    /// Variance-clipping width in standard deviations.
    float _varianceClipGamma = 1.25f;
    float _maxCameraJump     = kDefaultMaxCameraJump;
    /// The colour format this stage was last compiled against.
    EFormat::T _colorFormat  = EFormat::R16G16B16A16_SFLOAT;
    std::unordered_map<uint64_t, TaaViewHistory> _histories;
    TaaStats                                     _stats{};
    uint32_t                                     _appendedPassCount = 0;
    /// Monotonic submission counter, the clock the idle-history sweep reads.
    uint64_t                                     _frameCounter      = 0;

    TaaStage() : IRenderStage("TAA") {}

    void init(IRender* render) override;
    void destroy() override;
    /// The effect is recorded by the pipeline's graph build; there is no
    /// separate execute phase.
    void execute(const RenderStageContext& ctx) override;
    /// Submission-scoped warmup: PSO beginFrame and the per-frame counters.
    void beginFrame();

    void setEnabled(bool bEnabled) { _bEnabled = bEnabled; }
    void setHistoryBlend(float blend) { _historyBlend = glm::clamp(blend, 0.0f, 0.99f); }
    void setVarianceClipGamma(float gamma) { _varianceClipGamma = glm::max(gamma, 0.0f); }
    void setMaxCameraJump(float distance) { _maxCameraJump = glm::max(distance, 0.0f); }
    /// The View colour format is per-View (it follows the backend's supported
    /// formats), so both PSOs are refreshed with the rest of the View state.
    void refreshPipelineFormat(EFormat::T colorFormat);

    [[nodiscard]] bool     isEnabled() const { return _bEnabled; }
    [[nodiscard]] float    getHistoryBlend() const { return _historyBlend; }
    [[nodiscard]] float    getVarianceClipGamma() const { return _varianceClipGamma; }
    [[nodiscard]] float    getMaxCameraJump() const { return _maxCameraJump; }
    [[nodiscard]] uint32_t getAppendedPassCount() const { return _appendedPassCount; }
    [[nodiscard]] const TaaStats& getStats() const { return _stats; }
    /// The history slot this View holds, or nullptr when it has none. Tests read
    /// this to assert the ping-pong and the invalidation; nothing in the frame
    /// path asks.
    [[nodiscard]] const TaaViewHistory* findHistory(uint64_t viewId) const;
    /// Drop every View's history (shutdown, pipeline switch).
    void resetHistories();
    [[nodiscard]] std::shared_ptr<RenderTexture> getHistoryImage(uint64_t viewId, uint32_t index) const;

    /// The frame UBO payload for this View. Explicit values in, struct out: the
    /// decision above already answered which history image and whether it is
    /// usable, and this only formats it.
    [[nodiscard]] FrameData buildFrameData(const TaaViewDecision&    decision,
                                           const TaaViewHistory&     history,
                                           const RenderStageContext& ctx,
                                           bool                      bColorStreamVerticallyFlipped) const;

    /// Append the resolve pass and report the colour stream downstream should
    /// use. False when this View cannot run the effect (no device, no extent, no
    /// colour/depth, no submission): then no pass is appended and the caller
    /// keeps its stream.
    bool appendGraphPass(TaaPassContext& ctx, RGTextureHandle& outColor);

  private:
    /// One View's two history images. Owned here rather than by the View target
    /// store because they are temporal state, not a View output: nothing outside
    /// this stage reads them.
    struct ViewImages
    {
        std::shared_ptr<RenderTexture> images[2];
        Extent2D                       extent{};
        EFormat::T                     format = EFormat::Undefined;
    };
    std::unordered_map<uint64_t, ViewImages> _images;

    [[nodiscard]] ViewImages* ensureImages(uint64_t viewId, Extent2D extent, EFormat::T format);
    void writeInputDescriptors(DescriptorSetHandle                          inputDS,
                               const RGRenderContext::RGPassBindingContext& binding,
                               RGTextureHandle                              sceneColor,
                               RGTextureHandle                              depth,
                               RGTextureHandle                              history) const;
    void retireImages(ViewImages& images);
};

} // namespace ya