#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/Stage/IRenderStage.h"

#include "ScreenSpace.SSR.slang.h"

namespace ya
{

struct IFrameBuffer;

/// Screen-space reflection: one class that is both the device object and the
/// screen-space effect.
///
/// It owns its PSO, its layouts, its frame UBO payload, its per-View binding
/// shape and its SSR settings -- there is no second half (no recipe row, no
/// separate feature object) and no wiring beyond the one row it is registered
/// as at `EScreenSpacePoint::AfterLighting`. The per-View descriptor set and
/// UBO slice are allocated from the frame recording while the View's graph is
/// being built, exactly like the pipeline's own stages, and are handed to the
/// pass by capture rather than kept as stage state.
///
/// The pass writes back into the View colour stream it samples: the reflection
/// needs the lit colour, so that read-modify-write is what keeps the effect a
/// single pass over the existing attachments instead of adding one.
struct YA_RENDER_3D_API SSRStage : public IRenderStage, public IScreenSpaceEffect
{
    using FrameData = slang_types::ScreenSpace::SSR::FrameData;

    /// The reflection transient's debug-export name. The image only exists on
    /// the frames an inspector asked for it.
    static constexpr std::string_view kReflectionExportName = "SSR.Reflection";

    IRender*                     _render = nullptr;
    stdptr<IGraphicsPipeline>    _pipeline;
    stdptr<IPipelineLayout>      _pipelineLayout;
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _inputDSL;

    float    _maxDistance      = 8.0f;
    float    _thickness        = 0.25f;
    float    _intensity        = 1.0f;
    float    _fadeEdge         = 0.1f;
    uint32_t _stepCount        = 24;
    bool     _bEnabled         = false;
    /// This frame's debug-export request: when false the reflection transient
    /// dies with the graph instead of being handed to the inspector.
    bool     _bExportDebugTargets = false;
    float    _minStartOffset   = 0.1f;    // 最小起始偏移，避免自反射
    bool     _bAllowOffscreenRays = true; // 允许屏幕外rays继续marching
    /// The View colour format this stage was last refreshed for. The effect
    /// renders into its own transient reflection image, so that image has to be
    /// created with the same format the pass is compiled against.
    EFormat::T _outputFormat = EFormat::R16G16B16A16_SFLOAT;
    /// How many passes this stage has appended for the View currently being
    /// built. A pass-in-appender is the effect's only work, so this is what
    /// "the enabled effect inserted a pass and the disabled one did not" means
    /// as a number. Reset by beginFrame.
    uint32_t _appendedPassCount = 0;

    SSRStage() : IRenderStage("SSR") {}

    void init(IRender* render) override;
    void destroy() override;
    /// The View colour format is per-View, so the PSO's colour attachment
    /// format is refreshed with the rest of the View stage state.
    void refreshPipelineFormat(EFormat::T colorFormat);
    /// Submission-scoped PSO warmup. The stage holds no per-View state.
    void beginFrame();
    void execute(const RenderStageContext& ctx) override;

    /// The vertical flip is NOT a setting: it follows from how the pipeline
    /// rasterized, and arrives on ScreenSpaceEffectContext. Keeping it here as a
    /// configurable bool is what let a pipeline and its effect disagree.
    void setSettings(float maxDistance, float thickness, float intensity, float fadeEdge, uint32_t stepCount, float minStartOffset, bool bAllowOffscreenRays);
    void setEnabled(bool bEnabled) { _bEnabled = bEnabled; }
    void setDebugExportsRequested(bool bRequested) { _bExportDebugTargets = bRequested; }

    [[nodiscard]] float    getMaxDistance() const { return _maxDistance; }
    [[nodiscard]] float    getThickness() const { return _thickness; }
    [[nodiscard]] float    getIntensity() const { return _intensity; }
    [[nodiscard]] float    getFadeEdge() const { return _fadeEdge; }
    [[nodiscard]] uint32_t getStepCount() const { return _stepCount; }
    [[nodiscard]] float    getMinStartOffset() const { return _minStartOffset; }
    [[nodiscard]] bool     isAllowOffscreenRays() const { return _bAllowOffscreenRays; }
    [[nodiscard]] uint32_t getAppendedPassCount() const { return _appendedPassCount; }
    [[nodiscard]] IGraphicsPipeline* getPipeline() const { return _pipeline.get(); }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameDSL() const { return _frameDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getInputDSL() const { return _inputDSL; }
    [[nodiscard]] stdptr<IPipelineLayout>      getPipelineLayout() const { return _pipelineLayout; }

    /// The frame UBO payload for this View: explicit values in, struct out. The
    /// stage reads its own applied settings; the caller never guesses them.
    [[nodiscard]] FrameData buildFrameData(const RenderStageContext& ctx) const;

    /// The pass. Appends itself to the graph and reports the colour stream
    /// downstream should use. False when this View cannot run the effect (no
    /// frame data, no extent, inputs not resolvable): then no pass is appended
    /// and the caller keeps its stream.
    bool appendGraphPass(ScreenSpaceEffectContext& ctx, RGTextureHandle& outColor);

    /// `surface` carries per-pixel roughness in its alpha; a pipeline with no
    /// G-buffer passes a stand-in texture and FrameData says there is none.
    void writeInputDescriptors(DescriptorSetHandle                          inputDS,
                               const RGRenderContext::RGPassBindingContext& binding,
                               RGTextureHandle                              sceneColor,
                               RGTextureHandle                              normal,
                               RGTextureHandle                              depth,
                               RGTextureHandle                              surface) const;

    // ── IScreenSpaceEffect ────────────────────────────────────────────
    [[nodiscard]] EScreenSpacePoint point() const override { return EScreenSpacePoint::AfterLighting; }
    [[nodiscard]] bool isEnabled() const override { return _bEnabled; }
    std::optional<RGTextureHandle> appendGraphPasses(ScreenSpaceEffectContext& ctx) override;
};

} // namespace ya
