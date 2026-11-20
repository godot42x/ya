#pragma once

#include "Core/Base.h"
#include "RHI/Core/RenderTexture.h"
#include "RHI/Core/Texture.h"
#include "Render3D/Pipelines/BasicPostprocessing.h"
#include "Render3D/Pipelines/BloomPostprocessing.h"
#include "Render3D/Pipelines/FxaaPostprocessing.h"
#include "RHI/Render.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Common/AntiAliasingMode.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/ViewPassResources.h"

#include <string_view>


namespace ya
{

struct PostProcessingStage
{
    static constexpr std::string_view kOutputExportName = "Postprocessing.Output";

    struct FinalizePassParams
    {
        RGTextureHandle input{};
        RGTextureHandle output{};
        Extent2D        inputExtent{};
        bool            bOutputIsSRGB = false;
        FrameContext*   postContext    = nullptr;
        uint64_t        viewId         = 0;
        ToneMapPassBindings toneMap{};
    };

    struct InitDesc
    {
        IRender*   render      = nullptr;
        EFormat::T colorFormat = EFormat::R8G8B8A8_UNORM;
        uint32_t   width       = 0;
        uint32_t   height      = 0;
    };

    IRender*                    _render             = nullptr;
    EFormat::T                  _colorFormat        = EFormat::R8G8B8A8_UNORM;
    /// Whether grading runs. NOT whether the pass runs: the finalize pass is
    /// what turns the renderer's linear color into a display image, so it runs
    /// every frame, and this flag only decides whether the look-changing stages
    /// (inversion / grayscale / kernel / tonemap / grain / bloom) apply.
    bool                        bGradingEnabled     = true;
    /// Whether this frame's graph hands its transient debug targets (the bloom
    /// chain) to the inspector. Read while the graph is built, so it is a
    /// safe-point mutation like the grading switch.
    bool                        bExportDebugTargets = false;
    /// The pipeline's anti-aliasing mode. It decides whether the FXAA pass is
    /// appended after finalize; the FXAA *parameters* live on `_state`. One
    /// value, so "is FXAA on" cannot be answered two ways.
    EAntiAliasing               _antiAliasing       = EAntiAliasing::Off;
    PostProcessingState         _state              = {};
    stdptr<BloomPostprocessing> _bloomProcessor     = nullptr;
    stdptr<BasicPostprocessing> _postProcessor      = nullptr;
    /// Antialiasing of the finished display image, after finalize. Owns its
    /// input descriptor sets, because the AA decision is made here rather than
    /// in the pipelines' per-View resource step.
    stdptr<FxaaPostprocessing>  _fxaaProcessor      = nullptr;

    void     init(const InitDesc& desc);
    void     shutdown();
    void     beginFrame();
    void     setGradingEnabled(bool enabled) { bGradingEnabled = enabled; }
    void     setDebugExportsRequested(bool requested) { bExportDebugTargets = requested; }
    void     setAntiAliasing(EAntiAliasing mode) { _antiAliasing = mode; }
    /// Whether the finalize pass appends FXAA. Derived, never stored: TAA resolves
    /// the scene colour long before this pass, so running both would only blur
    /// what the resolve cleaned.
    [[nodiscard]] bool isFxaaEnabled() const { return _antiAliasing == EAntiAliasing::FXAA; }
    void     setBloomEnabled(bool enabled) { _state.bEnableBloom = enabled; }
    void     setToneMappingEnabled(bool enabled) { _state.bEnableToneMapping = enabled; }
    void     setToneMappingCurve(PostProcessingState::EToneMappingCurve curve) { _state.toneMappingCurve = curve; }
    RGTextureHandle appendBloomGraphPasses(RenderGraph&   graph,
                                           RGTextureHandle input,
                                           Extent2D        inputExtent,
                                           FrameContext*   ctx,
                                           uint64_t        viewId = 0,
                                           const BloomPassBindings& bloom = {},
                                           RGTextureHandle bloomExtract = {},
                                           RGTextureHandle bloomBlur = {},
                                           RGTextureHandle bloomComposite = {});
    RGTextureHandle appendFinalizeGraphPasses(RenderGraph& graph, const FinalizePassParams& params);
    [[nodiscard]] bool                       isGradingEnabled() const { return bGradingEnabled; }
    [[nodiscard]] PostProcessingState&       getState() { return _state; }
    [[nodiscard]] const PostProcessingState& getState() const { return _state; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBloomExtractDSL() const
    {
        return _bloomProcessor ? _bloomProcessor->getExtractDSL() : nullptr;
    }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBloomBlurDSL() const
    {
        return _bloomProcessor ? _bloomProcessor->getBlurDSL() : nullptr;
    }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBloomCompositeDSL() const
    {
        return _bloomProcessor ? _bloomProcessor->getCompositeDSL() : nullptr;
    }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getToneMapInputDSL() const
    {
        return _postProcessor ? _postProcessor->getInputDSL() : nullptr;
    }
};

} // namespace ya
