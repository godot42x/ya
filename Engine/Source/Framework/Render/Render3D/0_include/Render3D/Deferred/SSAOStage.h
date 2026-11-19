#pragma once

#include "Render3D/Deferred/DeferredFrameGraphResources.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/Texture.h"
#include "Render3D/Stage/IRenderStage.h"

#include "DeferredRender.SSAO.slang.h"
#include "DeferredRender.SSAOBlur.slang.h"

#include <array>

namespace ya
{

struct IFrameBuffer;
struct DeferredSSAOPassParams;

struct YA_RENDER_3D_API SSAOStage : public IRenderStage
{
    using FrameData = slang_types::DeferredRender::SSAO::FrameData;
    using BlurPushConstants = slang_types::DeferredRender::SSAOBlur::PushConstants;

    static constexpr EFormat::T AO_FORMAT = EFormat::R8_UNORM;
    /// The blur pass reads the AO image off the sampling pass' own input set, on
    /// the slot the G-buffer albedo used to hold (the sampling shader never
    /// sampled it). Sharing the set keeps the filter free of a descriptor set of
    /// its own, and staying at the set's four descriptors is not cosmetic: a
    /// per-View allocation is sized from the binding count the caller states, so
    /// a fifth binding needs that call site bumped in the same change or pools
    /// on stricter drivers run out after six sets.
    static constexpr uint32_t BLUR_INPUT_BINDING = 0;

    IRender*                 _render          = nullptr;
    stdptr<IGraphicsPipeline>    _pipeline;
    stdptr<IPipelineLayout>      _pipelineLayout;
    // The blur is a second pipeline over the same descriptor sets: it samples
    // what the sampling pass wrote and never touches the frame data.
    stdptr<IGraphicsPipeline>    _blurPipeline;
    stdptr<IPipelineLayout>      _blurPipelineLayout;
    // Kept alive for the pipeline layout; frame descriptor sets and upload
    // slices are owned by DeferredFrameResourceSet. SSAO input CIS is owned by
    // ViewResources, not this recipe.
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _inputDSL;

    stdptr<Texture> _noiseTexture;
    /// Whether the sampling pass' noise is filtered before lighting consumes it.
    /// Off by default so the shipped image is byte-identical to the unfiltered
    /// one. The switch is owned by RenderPipelineSettings::bSSAOBlurEnabled (the
    /// runtime config key of the same name only seeds its startup value) and the
    /// pipeline re-asserts this mirror every frame.
    bool _bBlurEnabled = false;
    float _radius = 0.6f;
    float _bias   = 0.025f;
    float _power  = 1.5f;
    float _intensity = 2.5f;
    bool  _bReverseY = true;

    SSAOStage() : IRenderStage("SSAO") {}

    void refreshPipelineFormat();

    void init(IRender* render, stdptr<IDescriptorSetLayout> frameDSL);
    void init(IRender* render) override { init(render, nullptr); }
    void destroy() override;
    /// Submission-scoped PSO warmup; the stage holds no per-View state.
    void beginFrame();
    void execute(const RenderStageContext& ctx) override;

    [[nodiscard]] FrameData buildFrameData(const RenderStageContext& ctx) const;
    [[nodiscard]] stdptr<IDescriptorSetLayout> getInputDSL() const { return _inputDSL; }
    void writeInputDescriptors(
        DescriptorSetHandle                          inputDS,
        const RGRenderContext::RGPassBindingContext& binding,
        RGTextureHandle                              normal,
        RGTextureHandle                              depth,
        RGTextureHandle                              noise) const;

    /// Appends the sampling pass and, when the blur is enabled, the filter pass
    /// that consumes its output. Returns the AO image lighting should sample.
    RGTextureHandle appendGraphPass(RenderGraph& graph,
                                    const RenderStageContext& ctx,
                                    const DeferredSSAOPassParams& params,
                                    RGTextureHandle output);
    [[nodiscard]] float getRadius() const { return _radius; }
    [[nodiscard]] float getBias() const { return _bias; }
    [[nodiscard]] float getPower() const { return _power; }
    [[nodiscard]] float getIntensity() const { return _intensity; }
    [[nodiscard]] bool  isReverseYEnabled() const { return _bReverseY; }
    [[nodiscard]] bool  isBlurEnabled() const { return _bBlurEnabled; }
    [[nodiscard]] IGraphicsPipeline* getPipeline() const { return _pipeline.get(); }
    [[nodiscard]] IGraphicsPipeline* getBlurPipeline() const { return _blurPipeline.get(); }
    void setSettings(float radius, float bias, float power, float intensity, bool bReverseY);
    void setBlurEnabled(bool bEnabled) { _bBlurEnabled = bEnabled; }

  private:
    void initNoiseTexture();
    void initBlurPipeline();
    /// Binds the AO image on the sampling pass' input set for the blur pass.
    /// Written while the graph is built, never after a pass recorded the set.
    void writeBlurInputDescriptor(DescriptorSetHandle inputDS, IImageView* aoView) const;
    RGTextureHandle appendSamplingPass(RenderGraph& graph,
                                       const RenderStageContext& ctx,
                                       const DeferredSSAOPassParams& params,
                                       RGTextureHandle output);
    /// Returns an invalid handle when the filter cannot be appended.
    RGTextureHandle appendBlurPass(RenderGraph& graph,
                                   const RenderStageContext& ctx,
                                   const DeferredSSAOPassParams& params,
                                   RGTextureHandle aoInput);
};

} // namespace ya
