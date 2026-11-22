#pragma once

#include "Render3D/Shadow/BasicShadowMap/BasicShadowPayload.h"
#include "Graph/RenderGraph.h"
#include "Render3D/Shadow/ShadowFrameResources.h"
#include "Render3D/Shadow/ShadowTypes.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "Render3D/Stage/IRenderStage.h"

#include "CombineShadowMappingGenerate.slang.h"

namespace ya
{

struct IRender;
struct ICommandBuffer;
struct ViewRenderData;
struct ViewShadingDrawBuckets;
struct RenderDrawItem;

// ═══════════════════════════════════════════════════════════════════════════
// DirectionalShadowPass
// Renders one directional-light depth map per active cascade using direct draws.
// ═══════════════════════════════════════════════════════════════════════════

class DirectionalShadowPass
{
  public:
    using FrameUBO          = slang_types::CombineShadowMappingGenerate::FrameData;
    using ModelPushConstant = slang_types::CombineShadowMappingGenerate::PushConstants;

    void init(IRender* render,
              Extent2D shadowExtent,
              ShadowFrameResources& frameResources);
    void destroy();

    void prepare(const BasicShadowFramePayload& payload);

    [[nodiscard]] std::optional<RGPassHandle> appendGraphPasses(
        RenderGraph& graph,
        const BasicShadowFramePayload& payload,
        std::optional<RGPassHandle> dependency = std::nullopt);

    /// The spot slices are a pass family of their own: a scene without a
    /// directional light still casts spot shadows, so this must not ride the
    /// cascade pass (which returns early when the directional maps are absent).
    [[nodiscard]] std::optional<RGPassHandle> appendSpotPasses(
        RenderGraph& graph,
        const BasicShadowFramePayload& payload,
        std::optional<RGPassHandle> dependency = std::nullopt);

    void setShadowExtent(Extent2D extent) { _shadowExtent = extent; }
    void refreshPipeline(EFormat::T depthFormat);
    void setDepthAttachments(stdptr<ImageResource> resource,
                             std::array<stdptr<IImageView>, MAX_DIRECTIONAL_CASCADES> views);
    void setSpotShadowExtent(Extent2D extent) { _spotExtent = extent; }
    void setSpotDepthAttachments(stdptr<ImageResource> resource,
                                 std::array<stdptr<IImageView>, MAX_SPOT_LIGHT_SHADOWS> views);
    [[nodiscard]] IImageView* getDepthView() const { return _depthViews[0].get(); }
    [[nodiscard]] IGraphicsPipeline* getStaticPipeline() const { return _staticVariant.pipeline.get(); }
    [[nodiscard]] IGraphicsPipeline* getSkinnedPipeline() const { return _skinnedVariant.pipeline.get(); }

  private:
    struct ShadowPipelineVariant
    {
        stdptr<IGraphicsPipeline> pipeline;
        stdptr<IPipelineLayout>   pipelineLayout;
    };

    [[nodiscard]] std::optional<RGPassHandle> appendSpotPass(
        RenderGraph& graph,
        const BasicShadowFramePayload& payload,
        uint32_t spotSlot,
        RGBufferHandle skinningBuffer,
        std::optional<RGPassHandle> dependency);

    [[nodiscard]] std::optional<RGPassHandle> appendCascadePass(
        RenderGraph& graph,
        const BasicShadowFramePayload& payload,
        uint32_t cascadeIndex,
        RGBufferHandle skinningBuffer,
        std::optional<RGPassHandle> dependency);

    IRender* _render = nullptr;
    ShadowFrameResources* _frameResources = nullptr;
    Extent2D _shadowExtent = {.width = 1024, .height = 1024};
    Extent2D _spotExtent   = {.width = 1024, .height = 1024};

    ShadowPipelineVariant        _staticVariant;
    ShadowPipelineVariant        _skinnedVariant;
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _skinningDSL;
    GraphicsPipelineCreateInfo   _pipelineCI{};

    stdptr<ImageResource> _depthResource;
    std::array<stdptr<IImageView>, MAX_DIRECTIONAL_CASCADES> _depthViews{};
    stdptr<ImageResource> _spotResource;
    std::array<stdptr<IImageView>, MAX_SPOT_LIGHT_SHADOWS> _spotDepthViews{};
};

} // namespace ya
