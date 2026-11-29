#pragma once

#include "Core/Base.h"
#include "Graph/RenderGraph.h"
#include "Misc.Fxaa.slang.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/ImageResource.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/RenderViewBindingTable.h"
#include "Render3D/Common/ViewDescriptorSetAllocator.h"

namespace ya
{

/// One full-screen FXAA pass over the display-encoded image.
///
/// It owns its input descriptor sets instead of taking them from the View's
/// pass resources: those are allocated in the pipelines' per-View resource
/// step, while "is AA on" is a post-processing decision made at finalize time.
/// The sets live in the same per-flight, per-View slot table the frame
/// resource sets use (|RenderViewBindingTable|), so a set is only rewritten
/// once the frame that sampled it has retired on that flight.
struct FxaaPostprocessing
{
    struct InitDesc
    {
        IRender*              render                = nullptr;
        PipelineRenderingInfo pipelineRenderingInfo = {};
    };

    struct RenderDesc
    {
        RGTextureHandle            input{};
        /// The caller's display target; the pass creates one when it is invalid.
        RGTextureHandle            output{};
        Extent2D                   renderExtent{};
        const PostProcessingState* state  = nullptr;
        uint64_t                   viewId = 0;
    };

    using PushConstants = slang_types::Misc::Fxaa::PushConstants;

    struct ViewBinding
    {
        DescriptorSetHandle inputSet{};
    };

    IRender*                            _render      = nullptr;
    InitDesc                            _initDesc    = {};
    stdptr<IDescriptorSetLayout>        _inputDSL;
    stdptr<IPipelineLayout>             _inputPPL;
    stdptr<IGraphicsPipeline>           _pipeline;
    RenderViewBindingTable<ViewBinding> _viewBindings;
    ViewDescriptorSetAllocator          _inputSets;

    void init(const InitDesc& initDesc);
    void shutdown();
    void beginFrame();
    RGTextureHandle appendGraphPasses(RenderGraph& graph, const RenderDesc& desc);
    /// Whether the pass can be built at all: pipelines and the input layout are
    /// created together in |init|. The stage asks before it reshapes the graph,
    /// so a stage whose processor never initialized keeps the one-pass path
    /// instead of exporting a target nothing wrote.
    [[nodiscard]] bool isReady() const { return _pipeline && _inputPPL && _inputDSL; }

  private:
    DescriptorSetHandle acquireInputSet();
    void                writeInput(DescriptorSetHandle set, IImageView* inputImageView);
};

} // namespace ya