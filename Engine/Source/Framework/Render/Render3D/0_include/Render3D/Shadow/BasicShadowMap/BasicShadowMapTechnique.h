#pragma once

#include "Render3D/Shadow/BasicShadowMap/BasicShadowPayload.h"
#include "Render3D/Shadow/BasicShadowMap/DirectionalShadowPass.h"
#include "Render3D/Shadow/BasicShadowMap/PointShadowPass.h"
#include "Render3D/Shadow/ShadowGraphOutputs.h"
#include "Render3D/Shadow/ShadowFrameResources.h"
#include "Render3D/Shadow/ShadowTypes.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "Render3D/Shadow/IShadowTechnique.h"

#include "CombineShadowMappingGenerate.slang.h"

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// BasicShadowMapTechnique
// Standard depth-only shadow mapping: one map for directional, cubemap faces
// for point lights. Supports GPU frustum culling + indirect draw.
// ═══════════════════════════════════════════════════════════════════════════

class YA_RENDER_3D_API BasicShadowMapTechnique : public IShadowTechnique
{
  public:
    using FrameUBO = slang_types::CombineShadowMappingGenerate::FrameData;

    void init(IRender* render, const ShadowSettings& settings) override;
    void destroy() override;
    void applySettings(const ShadowSettings& settings) override;
    [[nodiscard]] ShadowPreparedView prepare(FrameRecording&           submission,
                                             RenderViewRecordingContext& view) override;
    [[nodiscard]] DirectionalShadowPass& getDirectionalPass() { return _directionalPass; }
    [[nodiscard]] PointShadowPass&       getPointPass() { return _pointPass; }
    [[nodiscard]] const DirectionalShadowPass& getDirectionalPass() const { return _directionalPass; }
    [[nodiscard]] const PointShadowPass&       getPointPass() const { return _pointPass; }
    [[nodiscard]] const ShadowSettings&        getSettings() const { return _settings; }

    void refreshShadowResources(const std::shared_ptr<ImageResource>& directionalResource,
                                const std::shared_ptr<ImageResource>& pointResource,
                                const std::shared_ptr<ImageResource>& spotResource,
                                EFormat::T                           depthFormat,
                                Extent2D                             directionalExtent,
                                Extent2D                             pointExtent,
                                Extent2D                             spotExtent) override;
    /// Append this technique's graph passes for the View a prepare() produced.
    [[nodiscard]] ShadowGraphOutputs appendGraphPasses(
        RenderGraph& graph,
        uint32_t flightSlot,
        const ViewRenderData& frameData,
        const ShadowPreparedView& prepared,
        std::optional<RGPassHandle> dependency = std::nullopt);

  private:
    void                    rebuildLayerTextures(const std::shared_ptr<ImageResource>& directionalResource,
                                                 const std::shared_ptr<ImageResource>& pointResource,
                                                 const std::shared_ptr<ImageResource>& spotResource);
    BasicShadowFramePayload buildFramePayload(uint32_t flightSlot, const ViewRenderData& frameData) const;
    void                    populateLightInstanceShadowMatrices(const ViewRenderData& frameData, FrameUBO& ubo, uint32_t count) const;

    IRender* _render       = nullptr;
    Extent2D _directionalExtent = {.width = 1024, .height = 1024};
    Extent2D _pointExtent       = {.width = SHADOW_POINT_RESOLUTION, .height = SHADOW_POINT_RESOLUTION};
    Extent2D _spotExtent        = {.width = 1024, .height = 1024};
    /// The pipeline owns the shadow images; the technique only keeps the views
    /// it imports into the graph.
    stdptr<ImageResource> _directionalResource;
    stdptr<ImageResource> _pointResource;
    stdptr<ImageResource> _spotResource;
    stdptr<IImageView> _shadowDepthArrayView;
    stdptr<IImageView> _pointCubeArrayView;
    stdptr<IImageView> _spotDepthArrayView;

    ShadowSettings _settings;
    ShadowFrameResources _frameResources;
    DirectionalShadowPass _directionalPass;
    PointShadowPass       _pointPass;
};

} // namespace ya
