#pragma once

#include "Core/Base.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "Graph/RenderGraph.h"
#include "RHI/Core/ImageResource.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/ViewPassResources.h"

#include "Misc.BloomBlur.slang.h"
#include "Misc.BloomComposite.slang.h"
#include "Misc.BloomExtract.slang.h"

#include <string_view>

namespace ya
{

struct YA_RENDER_3D_API BloomPostprocessing
{
    static constexpr EFormat::T BLOOM_FORMAT = EFormat::R16G16B16A16_SFLOAT;
    static constexpr std::string_view kOutputExportName   = "Bloom.Output";
    static constexpr std::string_view kExtractExportName  = "Bloom.Extract";
    static constexpr std::string_view kBlurPingExportName = "Bloom.BlurPing";
    static constexpr std::string_view kBlurPongExportName = "Bloom.BlurPong";

    struct InitDesc
    {
        IRender*              render                = nullptr;
        PipelineRenderingInfo pipelineRenderingInfo = {};
    };

    struct RenderDesc
    {
        RGTextureHandle            sceneHandle{};
        Extent2D                   renderExtent      = {};
        const PostProcessingState* state             = nullptr;
        uint64_t                   viewId            = 0;
        BloomPassBindings          bloom{};
        RGTextureHandle            extractHandle{};
        RGTextureHandle            blurHandle{};
        RGTextureHandle            compositeHandle{};
        /// Whether this frame's graph should publish the bloom targets for the
        /// inspector. They are resident View attachments, so this saves no
        /// memory: it keeps the published set equal to the consumed set, and
        /// spares an unexported name per target per frame. Defaults to off --
        /// a caller that wants them names it.
        bool                       bExportDebugTargets = false;
    };

    IRender* _render = nullptr;
    InitDesc _initDesc{};

    stdptr<IDescriptorSetLayout> _extractDSL;
    stdptr<IPipelineLayout>      _extractPPL;
    stdptr<IGraphicsPipeline>    _extractPipeline;

    stdptr<IDescriptorSetLayout> _blurDSL;
    stdptr<IPipelineLayout>      _blurPPL;
    stdptr<IGraphicsPipeline>    _blurPipeline;

    stdptr<IDescriptorSetLayout> _compositeDSL;
    stdptr<IPipelineLayout>      _compositePPL;
    stdptr<IGraphicsPipeline>    _compositePipeline;

    uint32_t _lastBlurPassCount = 0;

    void init(const InitDesc& initDesc);
    void shutdown();
    void beginFrame();
    RGTextureHandle appendGraphPasses(RenderGraph& graph, const RenderDesc& desc);
    /// Hand this frame's bloom targets to whoever is outside the graph.
    ///
    /// Static and device-free on purpose: the whole decision is "these four
    /// names, or none", and export is what pins a transient to the end of the
    /// graph. Keeping it out of the pass-building body is what lets a test hold
    /// the decision down without a device to create pipelines with.
    static void appendDebugExports(RenderGraph&      graph,
                                   const RenderDesc& desc,
                                   RGTextureHandle   output,
                                   RGTextureHandle   extract,
                                   RGTextureHandle   blurPing,
                                   RGTextureHandle   blurPong);
    [[nodiscard]] stdptr<IDescriptorSetLayout> getExtractDSL() const { return _extractDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBlurDSL() const { return _blurDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getCompositeDSL() const { return _compositeDSL; }

  private:
    void initExtractPipeline();
    void initBlurPipeline();
    void initCompositePipeline();
    void writeSampler(DescriptorSetHandle set, IImageView* inputImageView);
    void writeComposite(DescriptorSetHandle set, IImageView* sceneImageView, IImageView* bloomImageView);
};

} // namespace ya
