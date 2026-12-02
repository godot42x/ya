#pragma once

#include "Core/Math/Geometry.h"
#include "Render3D/Deferred/DeferredFrameGraphResources.h"
#include "Render3D/Deferred/DeferredPassInterface.h"
#include "Render3D/Deferred/DeferredResourceContext.h"
#include "Render3D/Deferred/GBufferStage.h"
#include "Render3D/Deferred/LightStage.h"
#include "RHI/Core/DescriptorSet.h"
#include "Graph/RenderGraphExecutor.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderTargetSpec.h"
#include "RHI/Render.h"
#include "Render3D/ViewRenderData.h"
#include "Render3D/Common/IRenderPipeline.h"
#include "Render3D/Common/DebugNormalPass.h"
#include "Render3D/Common/EntityIdPass.h"
#include "Render3D/Common/PostProcessingStage.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Shadow/Common/ShadowRuntimeState.h"
#include "Render3D/Shadow/ShadowStage.h"
#include "Render3D/Services/RenderSharedResourceProvider.h"
#include "Render3D/Deferred/SSAOStage.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/ScreenSpace/SSRStage.h"
#include "Render3D/ScreenSpace/FogStage.h"
#include "Render3D/Common/FogSettings.h"
#include "Render3D/Common/Sprite2DStage.h"
#include "Render3D/Common/TaaStage.h"
#include "Render3D/Deferred/ViewOverlayStage.h"
#include "Render3D/Common/ForwardFramePayloads.h"
#include "Render3D/Common/ForwardLitPasses.h"
#include "Render3D/Common/ForwardUnlitPass.h"
#include "Render3D/WorldProbe/WorldProbePass.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>


namespace ya
{

struct AppAutomationShadowOverrides;
struct Sampler;
struct Mesh;
struct RenderTargetCatalog;
struct ViewTargetLease;
class DeferredRenderPipelineTestAccess;

enum class EDeferredPendingResourceRefresh : uint32_t
{
    None                = 0,
    ShadowResources     = 1 << 1,
    SharedDepth         = 1 << 2,
    GBufferAttachments  = 1 << 3,
    ViewAttachments = 1 << 4,
};

// Shading Model IDs written to GBuffer RT3 (encoded as id/255.0 in R8_UNORM)
namespace EShadingModelID
{
constexpr uint32_t None  = 0; // background (discard in light pass)
constexpr uint32_t PBR   = 1;
constexpr uint32_t Phong = 2;
constexpr uint32_t Unlit = 3; // no lighting, direct albedo output
}; // namespace EShadingModelID

struct DeferredRenderInitDesc
{
    IRender* render  = nullptr;
    int      viewWidth = 0;
    int      viewHeight = 0;
    ShadowSettings* shadowSettings = nullptr;
    const AppAutomationShadowOverrides* automationShadowOverrides = nullptr;
    stdptr<IDescriptorSetLayout> environmentLightingDSL = nullptr;
    /// Debug overlay sink. Injected at construction like the other
    /// device-lifetime collaborators instead of reached for through a services
    /// interface during recording.
    DebugRenderSystem* debugRenderSystem = nullptr;
};

struct YA_RENDER_3D_API DeferredRenderPipeline : public IRenderPipeline
{
    friend class DeferredRenderPipelineTestAccess;

    using InitDesc = DeferredRenderInitDesc;

    IRender* _render = nullptr;
    ShadowSettings* _shadowSettings = nullptr;
    const AppAutomationShadowOverrides* _automationShadowOverrides = nullptr;
    stdptr<IDescriptorSetLayout> _environmentLightingDSL = nullptr;
    DebugRenderSystem* _debugRenderSystem = nullptr;

    // ── Render targets ────────────────────────────────────────────────
    RenderTargetSpec _gBufferRTSpec;
    RenderTargetSpec _viewRTSpec;

    static constexpr EFormat::T LINEAR_FORMAT            = EFormat::R8G8B8A8_UNORM;
    static constexpr EFormat::T SIGNED_LINEAR_FORMAT     = EFormat::R16G16B16A16_SFLOAT;
    static constexpr EFormat::T VIEWPORT_COLOR_FORMAT    = EFormat::R16G16B16A16_SFLOAT;
    static constexpr EFormat::T POSTPROCESS_COLOR_FORMAT = EFormat::R8G8B8A8_UNORM;
    static constexpr EFormat::T SHADING_MODEL_FORMAT     = EFormat::R8_UNORM;
    static constexpr EFormat::T DEPTH_FORMAT             = EFormat::D32_SFLOAT;
    static constexpr EFormat::T SHADOW_DEPTH_FORMAT      = EFormat::D32_SFLOAT;
    EFormat::T _gBufferSignedLinearFormat                = SIGNED_LINEAR_FORMAT;
    EFormat::T _viewColorFormat                      = VIEWPORT_COLOR_FORMAT;
    EFormat::T _sharedDepthFormat                        = DEPTH_FORMAT;

    // ── Resource context ──────────────────────────────────────────────
    /// Centralized Pipeline-lifetime resource manager.
    /// Holds frame resources (UBO pools) and shadow maps.
    DeferredResourceContext _resourceContext;

    // ── Render stages ─────────────────────────────────────────────────
    stdptr<ShadowStage>          _shadowStage;
    stdptr<GBufferStage>         _gBufferStage;
    /// Temporal resolve of the 3D scene colour. Owns the per-View history pair;
    /// the pipeline hands it the colour stream and takes the resolved one back.
    stdptr<TaaStage>             _taaStage;
    stdptr<SSAOStage>            _ssaoStage;
    stdptr<SSRStage>             _ssrStage;
    /// Distance fog at `EScreenSpacePoint::BeforeBloom`. Registered always,
    /// enabled only when the settings ask for it, and then it appends no pass.
    stdptr<FogStage>             _fogStage;
    /// The one fog configuration this pipeline runs; `RenderPipelineSettings::fog`
    /// is its published copy, so an editor reads back what the pass used.
    FogSettings                  _fog{};
    stdptr<LightStage>           _lightStage;
    stdptr<ViewOverlayStage> _overlayStage;
    /// The shared forward-shading passes for the deferred transparent segment:
    /// the same PBR/Phong/Unlit contract Forward uses, fed from Deferred's own
    /// per-View frame resources.
    ForwardLitPasses     _litPasses;
    ForwardUnlitPass     _unlitPass;
    ForwardFramePayloads _litPayloads{};
    bool                 _bLitPassesReady = false;
    /// Authored scene sprites drawn into the lit scene color (see Sprite2DStage).
    stdptr<Sprite2DStage> _spriteStage;
    /// `render.worldProbe`: the ground-plane voxel probe. Owns device buffers, but
    /// allocates them only once an automation recording actually asks for a frame.
    stdptr<WorldProbePass> _worldProbe;
    PostProcessingStage   _postProcessStage;
    Mesh*                 _defaultSkyboxMesh = nullptr;

    bool     _bShowWorldGrid = true;
    bool     _bEnableSSAO          = true;
    /// The one anti-aliasing mode. TAA's stage and FXAA's pass are derived from
    /// it (never stored alongside it), so "both on" has no representation.
    EAntiAliasing _antiAliasing   = EAntiAliasing::Off;
    float    _taaHistoryBlend      = 0.9f;
    float    _taaVarianceClipGamma = 1.25f;
    bool     _bEnableSSR           = false;
    float    _ssrMaxDistance       = 8.0f;
    float    _ssrThickness         = 0.25f;
    float    _ssrIntensity         = 1.0f;
    float    _ssrFadeEdge          = 0.1f;
    float    _ssrStepCount         = 24.0f;
    float    _ssrMinStartOffset    = 0.01f;
    bool     _ssrAllowOffscreenRays = false;
    float    _ssaoRadius           = 0.6f;
    float    _ssaoBias             = 0.025f;
    float    _ssaoPower            = 1.5f;
    float    _ssaoIntensity        = 2.5f;
    /// Owner of the blur switch: the stage mirrors this, and the runtime config
    /// seeds it, so settings beat the stored default on every frame.
    bool     _bSSAOBlurEnabled     = false;
    bool     _bEnablePBRDiffuseIBL = true;
    bool     _bEnablePBRSpecularIBL = true;

    /// The fixed point's registry. The core pass builders never consult it;
    /// one walk at AfterLighting does. SSR is one row in it.
    ScreenSpaceEffectRegistry _screenSpaceEffects;
    std::optional<RenderPipelineSettings> _pendingSettings;

    uint32_t   _lastPointLightCount = 0;
    uint32_t   _lastDrawCount       = 0;
    EFormat::T _shadowDepthFormat   = SHADOW_DEPTH_FORMAT;

    // ── Published View resources ──────────────────────────────────────
    uint32_t           _pendingResourceRefreshMask = 0;
    // ── Frame state ───────────────────────────────────────────────────
    EntityIdPass       _entityIdPass{};
    DebugNormalPass    _debugNormalPass{};
    ShadowSettings             _frameShadowSettings = ShadowSettings::fromQuality(EShadowQuality::Off);
    std::unique_ptr<RenderGraphExecutor> _graphExecutor;

    DeferredRenderPipeline() = default;
    ~DeferredRenderPipeline();

    void init(const InitDesc& desc);
    ViewFamilyRenderResult recordFamily(const ViewFamilyRecordContext& ctx) override;
    void appendTargetRequests(const SceneRenderPlan& plan, std::vector<ViewTargetRequest>& out) const override;
    void shutdown();

    [[nodiscard]] ERenderPipelineKind kind() const override { return ERenderPipelineKind::Deferred; }

    EFormat::T getViewColorFormat() const override;
    EFormat::T getViewDepthFormat() const override;

    void                   beginSubmission() override;
    void setSSAOEnabled(bool enabled)
    {
        _bEnableSSAO = enabled;
    }
    void setSSREnabled(bool enabled);
    /// The SSR setting the stage currently holds (it is the applied state, not
    /// the pending request).
    [[nodiscard]] bool isSSREnabled() const;
    /// The fixed point's registered effects, for the tests that assert the
    /// enable gate: the walk skips a disabled effect, so nothing is appended.
    [[nodiscard]] std::size_t getScreenSpaceEffectCount() const { return _screenSpaceEffects.size(); }
    /// The settings the stage state currently holds.
    [[nodiscard]] RenderPipelineSettings buildSettingsSnapshot() const;
    /// Pending snapshot if a request is in flight, otherwise the applied snapshot.
    [[nodiscard]] RenderPipelineSettings resolveSettings() const override;
    void requestSettings(const RenderPipelineSettings& settings) override;
    void appendRenderTargetEntries(RenderTargetCatalog& catalog) const override;
    bool setRenderTargetDepthFormat(RenderTargetCatalog::Entry::EOwner owner, EFormat::T format) override;
    bool setRenderTargetColorFormat(RenderTargetCatalog::Entry::EOwner owner, uint32_t attachmentIndex, EFormat::T format) override;

    bool           isShadowMappingEnabled() const override;
    const ShadowMapResources* getShadowMapResources() const override;
    bool     isGradingEnabled() const override { return _postProcessStage.isGradingEnabled(); }
    void     setGradingEnabled(bool bEnabled) override { _postProcessStage.setGradingEnabled(bEnabled); }
    [[nodiscard]] EFormat::T getPostprocessColorFormat() const override { return POSTPROCESS_COLOR_FORMAT; }
    /// Same fact as the forward pipeline's: the finalize pass's gamma stage is
    /// what makes the linear render target a display image, so that switch is
    /// the encoding of this pipeline's display image.
    [[nodiscard]] EImageEncoding getDisplayImageEncoding() const override
    {
        return _postProcessStage.getState().bEnableGammaCorrection ? EImageEncoding::DisplayEncoded
                                                                   : EImageEncoding::Linear;
    }

  private:
    void               loadPersistentSettings();
    void               initRenderTargetSpecs(Extent2D extent);
    void               initPipelineState(const InitDesc& desc);
    void               initStages();
    void               resolveRuntimeFormats();
    [[nodiscard]] DeferredAttachmentFormats buildGBufferSnapshotFormats() const;
    [[nodiscard]] DeferredAttachmentFormats buildViewSnapshotFormats() const;
    [[nodiscard]] bool shouldSkipView(const RenderPipelineFrameContext& frame) const;
    /// `targets` is the View's target lease for this frame: its generation is
    /// part of the TAA history's identity, and the jitter is only applied when
    /// this View is actually going to resolve.
    void               beginViewRecording(const RenderPipelineFrameContext& frame,
                                          const ViewTargetLease&            targets,
                                          RenderStageContext&               stageCtx,
                                          uint32_t&                         vpW,
                                          uint32_t&                         vpH);
    /// `bExportDebugTargets` is this View's frame input: with it off the graph
    /// published no inspector-only names, so this looks none of them up.
    [[nodiscard]] RenderViewOutput collectViewOutput(const RenderGraphExecutionResult& result,
                                                     const DeferredFrameGraphResources& graphResources,
                                                     const SceneViewTask* task,
                                                     uint64_t viewId,
                                                     bool bExportDebugTargets) const;
    void               refreshGBufferStageState();
    void               refreshViewStageState();
    void               captureShadowSettings(const RenderPipelineFrameContext& frame);
    [[nodiscard]] ViewOverlayStage::FrameInputs buildOverlayFrameInputs(
        const RenderPipelineFrameContext& frame,
        EnvironmentLightingSceneResources& environmentLighting,
        DescriptorSetHandle& environmentLightingDS) const;
    [[nodiscard]] ShadowSettings currentShadowSettings() const;
    void               syncFrameSettings(const RenderPipelineFrameContext& frame);
    /// Returns the token the View's graph build must hand back to the shadow
    /// stage. An invalid token means this View appends no shadow passes.
    [[nodiscard]] ShadowPreparedView prepareShadowPass(const RenderPipelineFrameContext& frame,
                                                       RenderStageContext&               stageCtx);

    /// Build the complete render graph for one View. Replaces appendDeferredViewToGraph.
    bool buildViewGraph(RenderGraph& graph,
                        const RenderPipelineFrameContext& frame,
                        RenderStageContext& stageCtx,
                        const ShadowPreparedView& shadowPrepared,
                        uint32_t vpW,
                        uint32_t vpH,
                        ViewOverlayStage::FrameInputs& overlayInputs,
                        EnvironmentLightingSceneResources& environmentLighting,
                        DescriptorSetHandle environmentLightingDS,
                        FrameContext& postContext,
                        DeferredFrameGraphResources& graphResources,
                        const ViewTargetLease& targets,
                        std::optional<RGPassHandle> familyPredecessor);

    // ── Pass construction methods ─────────────────────────────────────
    void buildImportFrameBuffersPass(RenderGraph& graph,
                                     const DeferredFrameResourceSet::Binding& frameBinding,
                                     bool bUseSSAO,
                                     DeferredFrameGraphResources& out);
    void buildCreateAttachmentTexturesPass(RenderGraph& graph,
                                           const ViewTargetLease& targets,
                                           uint64_t viewId,
                                           DeferredFrameGraphResources& out);
    
    // New standard signature using DeferredPassInterface
    DeferredPassOutputs buildGBufferPass(const DeferredPassCommonInputs&   common,
                                         const DeferredPassResourceInputs& resources);
    /// The fixed point. Appends the enabled AfterLighting effects' passes to
    /// this View's graph, in registration order, and returns the colour stream
    /// everything downstream must use.
    [[nodiscard]] RGTextureHandle applyAfterLightingScreenSpaceEffects(RenderGraph& graph,
                                                                      const RenderStageContext& stageCtx,
                                                                      FrameRecording* submission,
                                                                      const DeferredFrameGraphResources& graphResources,
                                                                      uint64_t viewId,
                                                                      Extent2D viewExtent,
                                                                      bool bExportDebugTargets);
    /// The finished 3D image, still linear HDR (see EScreenSpacePoint::BeforeBloom).
    [[nodiscard]] RGTextureHandle applyBeforeBloomScreenSpaceEffects(RenderGraph& graph,
                                                                     const RenderStageContext& stageCtx,
                                                                     FrameRecording* submission,
                                                                     const DeferredFrameGraphResources& graphResources,
                                                                     RGTextureHandle colorStream,
                                                                     uint64_t viewId,
                                                                     Extent2D viewExtent);
    void buildSSAOPass(RenderGraph& graph,
                       const RenderStageContext& stageCtx,
                       const DeferredFrameResourceSet::Binding& frameBinding,
                       const ViewTargetLease& targets,
                       const DeferredFrameResourceSet::ViewResources* viewResources,
                       uint64_t viewId,
                       bool bUseSSAO,
                       DeferredFrameGraphResources& graphResources);
    void buildLightPass(RenderGraph& graph,
                        const RenderStageContext& stageCtx,
                        const DeferredFrameResourceSet::Binding& frameBinding,
                        const DeferredFrameResourceSet::ViewResources* viewResources,
                        const EnvironmentLightingSceneResources* environmentLighting,
                        DescriptorSetHandle environmentLightingDS,
                        Extent2D viewExtent,
                        uint64_t viewId,
                        DeferredFrameGraphResources& graphResources);
    void buildShadowPass(RenderGraph& graph,
                         const RenderStageContext& stageCtx,
                         const ShadowPreparedView& shadowPrepared,
                         uint64_t viewId,
                         DeferredFrameGraphResources& graphResources,
                         std::optional<RGPassHandle> dependency);
    void buildForwardOpaquePass(RenderGraph& graph,
                                Extent2D viewExtent,
                                uint64_t viewId,
                                DeferredFrameGraphResources& graphResources);
    void buildSkyboxPass(RenderGraph& graph,
                         const RenderStageContext& stageCtx,
                         const DeferredFrameResourceSet::Binding& frameBinding,
                         const ViewOverlayStage::FrameInputs* overlayInputs,
                         Extent2D viewExtent,
                         uint64_t viewId,
                         DeferredFrameGraphResources& graphResources);
    void buildSprite2DPass(RenderGraph& graph,
                           const RenderStageContext& stageCtx,
                           const DeferredFrameResourceSet::ViewResources* viewResources,
                           Extent2D viewExtent,
                           uint64_t viewId,
                           DeferredFrameGraphResources& graphResources);
    /// Resolve the 3D scene colour over time and replace the stream. Inserted
    /// after every 3D writer and before Bloom/overlay/postprocess, because those
    /// must not be jittered nor temporally blended: they are overlay and
    /// presentation, not scene colour.
    void buildTaaPass(RenderGraph& graph,
                      const RenderStageContext& stageCtx,
                      FrameRecording* submission,
                      const ViewTargetLease& targets,
                      const Scene* scene,
                      Extent2D viewExtent,
                      uint64_t viewId,
                      bool bExportDebugTargets,
                      DeferredFrameGraphResources& graphResources);
    void buildTransparentLitPass(RenderGraph& graph,
                                 const RenderStageContext& stageCtx,
                                 const DeferredFrameResourceSet::Binding& frameBinding,
                                 const DeferredFrameResourceSet::ViewResources* viewResources,
                                 DescriptorSetHandle environmentLightingDS,
                                 Extent2D viewExtent,
                                 uint64_t viewId,
                                 DeferredFrameGraphResources& graphResources);
    /// The voxel probe reads the finished 3D image (linear HDR, after every lit
    /// writer and the before-bloom effects) plus the depth those pixels wrote, so
    /// what it measures is the image, not any shadow-pass intermediate state.
    void buildWorldProbePass(RenderGraph&                 graph,
                             const RenderStageContext&   stageCtx,
                             Extent2D                    viewExtent,
                             uint64_t                    viewId,
                             bool                        bIsDisplayRoot,
                             DeferredFrameGraphResources& graphResources);
    void buildBloomPass(RenderGraph& graph,
                        const ViewTargetLease& targets,
                        const DeferredFrameResourceSet::ViewResources* viewResources,
                        FrameContext* postContext,
                        Extent2D viewExtent,
                        uint64_t viewId,
                        bool bExportDebugTargets,
                        DeferredFrameGraphResources& graphResources);
    void buildForwardTransparentPass(RenderGraph& graph,
                                     const RenderStageContext& stageCtx,
                                     const ViewOverlayStage::FrameInputs* overlayInputs,
                                     const DeferredFrameResourceSet::ViewResources* viewResources,
                                     Extent2D viewExtent,
                                     uint64_t viewId,
                                     DeferredFrameGraphResources& graphResources);
    void buildDebugNormalsPass(RenderGraph& graph,
                               const RenderStageContext& stageCtx,
                               const DeferredFrameResourceSet::Binding& frameBinding,
                               const DeferredFrameResourceSet::ViewResources* viewResources,
                               Extent2D viewExtent,
                               uint64_t viewId,
                               DeferredFrameGraphResources& graphResources);

    void buildEntityIdPass(RenderGraph& graph,
                           const RenderStageContext& stageCtx,
                           const DeferredFrameResourceSet::Binding& frameBinding,
                           const DeferredFrameResourceSet::ViewResources* viewResources,
                           const ViewOverlayStage::FrameInputs* overlayInputs,
                           Extent2D viewExtent,
                           uint64_t viewId,
                           DeferredFrameGraphResources& graphResources);
    void buildPostprocessPass(RenderGraph& graph,
                              const DeferredFrameResourceSet::ViewResources* viewResources,
                              FrameContext* postContext,
                              Extent2D viewExtent,
                              bool bPostprocessOutputIsSRGB,
                              uint64_t viewId,
                              DeferredFrameGraphResources& graphResources);

    [[nodiscard]] ShadowRuntimeState buildShadowState() const;
    void               markPendingResourceRefresh(EDeferredPendingResourceRefresh refresh);
    [[nodiscard]] bool hasPendingResourceRefresh(EDeferredPendingResourceRefresh refresh) const;
    void               clearPendingResourceRefresh(EDeferredPendingResourceRefresh refresh);
    void               applyPendingResourceRefreshes();
    void               requestShadowResourceRefresh();
    void               applyPendingSettings();
    void               setDeferredSharedDepthFormat(EFormat::T format);
    void               initShadowResources();
    void               destroyShadowResources();
    void               syncShadowSettings();
    void               applyShadowSettings(const ShadowSettings& shadowSettings);
    /// The single place the anti-aliasing mode is turned into stage state. Both the
    /// settings path and the config load path go through it, because routing only
    /// one of them is how FXAA ended up never being scheduled.
    void               applyAntiAliasing();
};

} // namespace ya
