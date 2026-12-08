#pragma once

#include "Core/Base.h"
#include "Render3D/Forward/ForwardViewStage.h"
#include "Render3D/Forward/ForwardFrameGraphOrchestrator.h"
#include "Render3D/Forward/ForwardFrameResourceSet.h"
#include "Graph/RenderGraphExecutor.h"
#include "RHI/Core/RenderAttachmentFormats.h"
#include "RHI/Core/RenderTargetSpec.h"
#include "RHI/Render.h"
#include "Render3D/ViewRenderData.h"
#include "Render3D/Common/IRenderPipeline.h"
#include "Render3D/Common/PostProcessingStage.h"
#include "Render3D/Common/DebugNormalPass.h"
#include "Render3D/Common/EntityIdPass.h"
#include "Render3D/Common/Sprite2DStage.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"
#include "Render3D/Shadow/Common/ShadowRuntimeState.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/ScreenSpace/SSRStage.h"
#include "Render3D/Common/TaaStage.h"
#include "Render3D/Shadow/ShadowStage.h"


#include <array>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace ya
{

enum class EForwardPendingResourceRefresh : uint32_t
{
    None             = 0,
    ShadowResources  = 1 << 1,
    AttachmentFormat = 1 << 2,
};

struct ImageResource;
struct DebugRenderSystem;

struct Texture;
struct Sampler;

struct YA_RENDER_3D_API ForwardRenderPipeline : public IRenderPipeline
{
    static constexpr auto VIEWPORT_COLOR_FORMAT              = EFormat::R16G16B16A16_SFLOAT;
    /// Where the opaque pass writes its world normal (second color target) -- the
    /// role deferred gives GBuffer1. Defined once in the graph-resource header so
    /// the pass declaration and the pipeline formats cannot drift apart.
    static constexpr auto VIEWPORT_NORMAL_FORMAT             = forward_graph::viewNormalFormat;
    static constexpr auto POSTPROCESS_COLOR_FORMAT           = EFormat::R8G8B8A8_UNORM;
    static constexpr auto DEPTH_FORMAT                       = EFormat::D32_SFLOAT_S8_UINT;
    static constexpr auto SHADOW_MAPPING_DEPTH_BUFFER_FORMAT = EFormat::D32_SFLOAT;

    struct InitDesc
    {
        IRender* render  = nullptr;
        int      viewWidth = 0;
        int      viewHeight = 0;
        ShadowSettings* shadowSettings = nullptr;
        /// The frame-wide debug states. The normal-line pass reads the same snapshot the debug
        /// panel writes, so both pipelines take it from the same place instead of a second copy.
        DebugRenderSystem* debugRenderSystem = nullptr;
    };

    Deleter _deleter;

    IRender*                 _render          = nullptr;
    DebugRenderSystem*       _debugRenderSystem = nullptr;
    ShadowSettings*          _shadowSettings  = nullptr;

    stdptr<IDescriptorPool> _descriptorPool = nullptr;

    // Shadow resources (owned here, shared to stages)
    stdptr<IDescriptorSetLayout> depthBufferDSL      = nullptr;
    DescriptorSetHandle          depthBufferShadowDS = nullptr;
    ShadowMapResources           _shadowResources;
    EFormat::T                   _shadowDepthFormat = SHADOW_MAPPING_DEPTH_BUFFER_FORMAT;

    // ── Render stages ─────────────────────────────────────────────
    stdptr<ShadowStage>          _shadowStage;
    stdptr<ForwardViewStage> _viewStage;
    stdptr<Sprite2DStage>    _spriteStage;
    PostProcessingStage          _postProcessStage;
    /// The AfterLighting effect that this pipeline can actually run: SSR needs
    /// only colour, depth and a normal (rebuilt from depth here), which is
    /// exactly what a forward View has.
    stdptr<SSRStage>             _ssrStage;
    /// Temporal resolve: the same shared stage the deferred strategy runs. This
    /// pipeline only owns which colour stream it resolves and that the camera
    /// was jittered before anything projected with it.
    stdptr<TaaStage>             _taaStage;
    ScreenSpaceEffectRegistry    _screenSpaceEffects;
    ForwardFrameGraphOrchestrator _frameGraphOrchestrator{};
    std::unique_ptr<RenderGraphExecutor> _graphExecutor;
    stdptr<ForwardFrameResourceSet> _frameResources;

    uint32_t      _pendingResourceRefreshMask = 0;
    /// The pipeline's durable view-target configuration: the formats it builds
    /// View pipelines with, plus the extent a pipeline is seeded at before any
    /// View has declared one. A View's own extent is not here -- it is part of
    /// that View's resource key.
    RenderTargetSpec _viewRTSpec{};
    RenderAttachmentFormats _viewFormats{};
    EntityIdPass     _entityIdPass{};
    DebugNormalPass  _debugNormalPass{};    /// The formats the normal-line pipeline was built for: a View can swap its render
    /// target spec after init, and a pipeline built for another format is incompatible
    /// with the pass it is recorded into.
    EFormat::T       _debugNormalColorFormat{};
    EFormat::T       _debugNormalDepthFormat{};
    ShadowSettings _frameShadowSettings = ShadowSettings::fromQuality(EShadowQuality::Off);
    std::optional<PostProcessingState> _pendingPostProcessSettings;

    // Screen-space reflection: the same knobs the deferred strategy carries, so
    // one editor panel and one set of runtime config keys drive both.
    /// The anti-aliasing mode this pipeline was asked for. What actually runs is
    /// `antiAliasingForStrategy(...)` of this; the requested value is what the
    /// settings snapshot reports, so the editor shows what was chosen.
    EAntiAliasing _antiAliasing          = EAntiAliasing::Off;
    /// One report per refused request, not one per frame.
    bool          _bReportedTaaUnsupported = false;
    bool  _bEnableSSR            = false;
    float _ssrMaxDistance        = 8.0f;
    float _ssrThickness          = 0.25f;
    float _ssrIntensity          = 1.0f;
    float _ssrFadeEdge           = 0.1f;
    float _ssrStepCount          = 24.0f;
    float _ssrMinStartOffset     = 0.01f;
    bool  _ssrAllowOffscreenRays = false;

    // Temporal anti-aliasing: the same knobs and runtime keys the deferred
    // strategy carries, so one editor panel and one config file drive both.
    float _taaHistoryBlend        = 0.9f;
    float _taaVarianceClipGamma   = 1.25f;

    void init(const InitDesc& desc);
    ViewFamilyRenderResult recordFamily(const ViewFamilyRecordContext& ctx) override;
    void                   beginSubmission() override;
    void appendTargetRequests(const SceneRenderPlan& plan, std::vector<ViewTargetRequest>& out) const override;
    void shutdown();

    bool setRenderTargetColorFormat(RenderTargetCatalog::Entry::EOwner owner,
                                    uint32_t                                 attachmentIndex,
                                    EFormat::T                               format) override;
    bool setRenderTargetDepthFormat(RenderTargetCatalog::Entry::EOwner owner,
                                    EFormat::T                               format) override;

    [[nodiscard]] ERenderPipelineKind kind() const override { return ERenderPipelineKind::Forward; }
    [[nodiscard]] EFormat::T     getViewColorFormat() const override;
    [[nodiscard]] EFormat::T     getViewDepthFormat() const override;
    void appendRenderTargetEntries(RenderTargetCatalog& catalog) const override;

    [[nodiscard]] bool           isShadowMappingEnabled() const override;
    [[nodiscard]] const ShadowMapResources* getShadowMapResources() const override;
    [[nodiscard]] bool           isGradingEnabled() const override { return _postProcessStage.isGradingEnabled(); }
    void                         setGradingEnabled(bool bEnabled) override { _postProcessStage.setGradingEnabled(bEnabled); }
    /// The debug overlay lives on the View stage, which exists only after
    /// init(); before that there is no pass to switch and the caller is told so
    /// by the mode staying at none. The value is handed to the pass verbatim:
    /// this pipeline does not decide which overlays a device can run.
    void                         setDebugMode(int mode) override
    {
        if (_viewStage) {
            _viewStage->getAuxPasses().setDebugMode(static_cast<ForwardViewAuxPasses::EDebugMode>(mode));
        }
    }
    [[nodiscard]] int            getDebugMode() const override
    {
        return _viewStage ? static_cast<int>(_viewStage->getAuxPasses().getDebugMode()) : 0;
    }
    [[nodiscard]] EFormat::T     getPostprocessColorFormat() const override { return POSTPROCESS_COLOR_FORMAT; }
    /// The finalize pass's gamma stage is what makes a linear render target a
    /// display image, so the encoding of this pipeline's display image is
    /// exactly that switch. The looks it grades (tonemap, bloom, grain) do not
    /// matter here: they are in the same image either way, and the surface takes
    /// the image as it found it.
    [[nodiscard]] EImageEncoding getDisplayImageEncoding() const override
    {
        return getPostProcessSettings().bEnableGammaCorrection ? EImageEncoding::DisplayEncoded
                                                               : EImageEncoding::Linear;
    }
    [[nodiscard]] ShadowSettings getCurrentShadowSettings() const;
    void                         requestShadowSettings(const ShadowSettings& shadowSettings);
    [[nodiscard]] PostProcessingState getPostProcessSettings() const;
    [[nodiscard]] PostProcessingState resolvePostProcessSettings() const;
    void                         requestPostProcessSettings(const PostProcessingState& settings);

    /// The forward strategy's settings as one value. It reads `shadow` and
    /// `postProcessing` and carries the strategy-specific block unchanged: those
    /// switches describe a deferred pipeline, which `kind` states, so nothing
    /// here applies them silently.
    [[nodiscard]] RenderPipelineSettings resolveSettings() const override;
    void requestSettings(const RenderPipelineSettings& settings) override;

    /// Land a mode on the stages that run it: the FXAA pass and the TAA resolve
    /// both derive their on/off from this one value.
    void applyAntiAliasing(EAntiAliasing requested);

  private:
    void               initViewResources(const InitDesc& desc);
    void               initPostProcessResources(const InitDesc& desc);
    void               initShadowResources();
    void               initStageResources();
    [[nodiscard]] bool shouldSkipView(const RenderPipelineFrameContext& frame) const;
    void               beginViewRecording(const RenderPipelineFrameContext& frame,
                                          const ViewTargetLease&            targets,
                                          RenderStageContext&               stageCtx);
    void               markPendingResourceRefresh(EForwardPendingResourceRefresh refresh);
    [[nodiscard]] bool hasPendingResourceRefresh(EForwardPendingResourceRefresh refresh) const;
    void               clearPendingResourceRefresh(EForwardPendingResourceRefresh refresh);
    void               requestShadowResourceRefresh();
    void               applyPendingResourceRefreshes();
    void               syncFrameSettings(const RenderPipelineFrameContext& frame);
    void               refreshViewSnapshot();
    void               refreshViewStageState();
    void               refreshShadowStageState();
    bool               appendViewportPassGraph(RenderGraph& graph,
                                               const RenderPipelineFrameContext& frame,
                                               RenderStageContext&             stageCtx,
                                               const ShadowPreparedView&       shadowPrepared,
                                               FrameContext&                    postContext,
                                               ForwardViewStage::PassContext& viewPassContext,
                                               const ForwardFrameResourceSet::Binding& frameBinding,
                                               ForwardFrameResourceSet::ViewResources* viewResources,
                                               const ViewTargetLease& targets,
                                               std::optional<RGPassHandle> familyPredecessor);
    /// `bExportDebugTargets` is this View's frame input: with it off the graph
    /// published no inspector-only names, so this looks none of them up.
    [[nodiscard]] RenderViewOutput collectViewOutput(const RenderGraphExecutionResult& result,
                                                     const SceneViewTask* task,
                                                     uint64_t viewId,
                                                     Extent2D viewExtent,
                                                     bool bExportDebugTargets) const;
    void               syncShadowSettings();
    void               captureShadowSettings(const RenderPipelineFrameContext& frame);
    [[nodiscard]] ShadowSettings currentShadowSettings() const;
    [[nodiscard]] ShadowRuntimeState buildShadowState() const;
    /// Returns the token the View's graph build must hand back to the shadow
    /// stage. An invalid token means this View appends no shadow passes.
    [[nodiscard]] ShadowPreparedView executeShadowPass(const RenderPipelineFrameContext& frame,
                                                       RenderStageContext&               stageCtx);
    void               rebuildShadowViews();
    void               applyShadowSettings(const ShadowSettings& shadowSettings);
    void               applyPendingPostProcessSettings();
};

} // namespace ya
