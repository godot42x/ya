#include "Render3D/Shadow/BasicShadowMap/BasicShadowMapTechnique.h"

#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"

#include "Graph/RenderGraphImportUtils.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/ViewRenderData.h"

#include "Core/Math/Math.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"
#include <format>

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// Init / Destroy
// ═══════════════════════════════════════════════════════════════════════════

void BasicShadowMapTechnique::init(IRender* render, const ShadowSettings& settings)
{
    _render   = render;
    _settings = settings;
    _shadowExtent = {.width = settings.resolution, .height = settings.resolution};
    _frameResources.init(render);
    _directionalPass.init(render, _shadowExtent, _frameResources);
    _pointPass.init(render, _shadowExtent, _frameResources);
}

void BasicShadowMapTechnique::destroy()
{
    _directionalPass.destroy();
    _pointPass.destroy();
    _frameResources.destroy();
    _depthResource.reset();
    _shadowDepthArrayView.reset();
    _render      = nullptr;
}

void BasicShadowMapTechnique::applySettings(const ShadowSettings& settings)
{
    _settings = settings;
    // TODO: if resolution changed, rebuild render target and textures
}

// ═══════════════════════════════════════════════════════════════════════════
// Prepare / Execute
// ═══════════════════════════════════════════════════════════════════════════

ShadowPreparedView BasicShadowMapTechnique::prepare(FrameRecording&           submission,
                                                    RenderViewRecordingContext& view)
{
    YA_PROFILE_FUNCTION();
    if (!_settings.isEnabled() || !view.frameData) {
        return {};
    }
    if (!submission.isRecording()) {
        YA_CORE_ERROR("BasicShadowMapTechnique requires a recording submission");
        return {};
    }

    if (!_frameResources.prepareSkinning(submission, view)) {
        YA_CORE_ERROR("BasicShadowMapTechnique failed to prepare shadow skinning");
        return {};
    }

    auto payload = buildFramePayload(submission.flightSlot(), *view.frameData);
    payload.submission = &submission;
    if (!_frameResources.beginView(submission, view, payload)) {
        YA_CORE_ERROR("BasicShadowMapTechnique failed to prepare shadow frame resources");
        return {};
    }

    payload.viewSlot = view.viewSlot;
    if (auto* binding = _frameResources.mutableViewBinding(submission.flightSlot(), view.viewSlot)) {
        payload.pointShadow = &binding->pointShadow;
    }

    if (payload.directionalEnabled()) {
        _directionalPass.prepare(payload);
    }
    if (payload.pointEnabled()) {
        _pointPass.prepare(payload);
    }

    return ShadowPreparedView{
        .viewSlot        = view.viewSlot,
        .lightInstanceCount = payload.lightInstanceCount,
    };
}

ShadowGraphOutputs BasicShadowMapTechnique::appendGraphPasses(
    RenderGraph& graph,
    uint32_t flightSlot,
    const ViewRenderData& frameData,
    const ShadowPreparedView& prepared,
    std::optional<RGPassHandle> dependency)
{
    ShadowGraphOutputs outputs{};
    if (!_settings.isEnabled() || !prepared.valid()) {
        return outputs;
    }

    auto payload = buildFramePayload(flightSlot, frameData);
    payload.viewSlot = prepared.viewSlot;
    // Already clamped when it was prepared, and it is the count the View's
    // resources were actually built for, not a recomputation.
    payload.lightInstanceCount = prepared.lightInstanceCount;
    if (auto* binding = _frameResources.mutableViewBinding(flightSlot, prepared.viewSlot)) {
        payload.pointShadow = &binding->pointShadow;
    }
    std::optional<RGPassHandle> lastPass = dependency;

    if (_depthResource && _shadowDepthArrayView) {
        outputs.shadowDepth = graph.importTexture(makeImportedTextureDesc(
            _depthResource,
            _shadowDepthArrayView,
            "BasicShadowMap.Depth",
            EImageLayout::ShaderReadOnlyOptimal,
            EImageUsage::Sampled));
    }

    if (payload.directionalEnabled()) {
        lastPass = _directionalPass.appendGraphPasses(graph, payload, lastPass);
    }
    if (payload.pointEnabled()) {
        lastPass = _pointPass.appendGraphPasses(graph, payload, lastPass);
    }
    return outputs;
}

// ═══════════════════════════════════════════════════════════════════════════
// Render target / texture management
// ═══════════════════════════════════════════════════════════════════════════

void BasicShadowMapTechnique::refreshShadowResources(const std::shared_ptr<IImage>& depthImage, EFormat::T depthFormat, Extent2D shadowExtent)
{
    if (!_render || !depthImage) return;

    _shadowExtent = shadowExtent;
    _directionalPass.setShadowExtent(_shadowExtent);
    _pointPass.setShadowExtent(_shadowExtent);

    rebuildLayerTextures(depthImage);
    _directionalPass.refreshPipeline(depthFormat);
    _pointPass.refreshPipeline(depthFormat);
}

void BasicShadowMapTechnique::rebuildLayerTextures(const std::shared_ptr<IImage>& shadowImage)
{
    if (!_render || !shadowImage) return;

    // Directional cascades: reserved layers 0..MAX_DIRECTIONAL_CASCADES-1.
    auto* resourceFactory = _render->getResourceFactory();
    _shadowDepthArrayView = resourceFactory->createImageView(
        shadowImage,
        ImageViewCreateInfo{
            .label          = "BasicShadowMap_ShadowDepthArrayView",
            .viewType       = EImageViewType::View2DArray,
            .aspectFlags    = EImageAspect::Depth,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = getShadowTotalLayerCount(),
        });
    _depthResource = std::make_shared<ImageResource>();
    _depthResource->label             = "BasicShadowMap.Depth";
    _depthResource->image             = shadowImage;
    _depthResource->defaultView       = _shadowDepthArrayView;
    _depthResource->retainedResources = {RetainedResource{shadowImage}, RetainedResource{_shadowDepthArrayView}};

    std::array<stdptr<IImageView>, MAX_DIRECTIONAL_CASCADES> directionalViews{};
    for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
        directionalViews[cascadeIndex] = resourceFactory->createImageView(
            shadowImage,
            ImageViewCreateInfo{
                .label          = std::format("BasicShadowMap_DirectionalDepthView_{}", cascadeIndex),
                .viewType       = EImageViewType::View2D,
                .aspectFlags    = EImageAspect::Depth,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = cascadeIndex,
                .layerCount     = 1,
            });
    }
    _directionalPass.setDepthAttachments(_depthResource, std::move(directionalViews));

    // Point faces: layers 6..41.
    _pointPass.rebuildFaceTextures(_depthResource);
}

// ═══════════════════════════════════════════════════════════════════════════
// GUI
// ═══════════════════════════════════════════════════════════════════════════

// ═══════════════════════════════════════════════════════════════════════════
// Payload / Point shadow matrix calculation
// ═══════════════════════════════════════════════════════════════════════════

BasicShadowFramePayload BasicShadowMapTechnique::buildFramePayload(uint32_t flightSlot, const ViewRenderData& frameData) const
{
    YA_PROFILE_FUNCTION();
    // The View already chose the casters (selectShadowedPointLights); the count
    // here is that answer, not a second budget guess.
    const PointShadowSelection& pointShadowSelection = frameData.shadowedPointLights;
    const uint32_t               lightInstanceCount   = pointShadowSelection.count;

    BasicShadowFramePayload payload{
        .flightSlot = flightSlot,
        .frameData   = &frameData,
        .settings    = &_settings,
        .frameUBO    = FrameUBO{
            .directionalLightMatrix = frameData.directionalLight.viewProjection,
            .numLightInstances      = lightInstanceCount,
            .hasDirectionalLight    = frameData.sceneSnapshot && frameData.sceneSnapshot->bHasDirectionalLight ? 1u : 0u,
        },
        .lightInstanceCount   = lightInstanceCount,
        .pointShadowSelection = &pointShadowSelection,
    };
    populateLightInstanceShadowMatrices(frameData, payload.frameUBO, lightInstanceCount);
    return payload;
}

void BasicShadowMapTechnique::populateLightInstanceShadowMatrices(const ViewRenderData& frameData, FrameUBO& frameDataUBO, uint32_t lightInstanceCount) const
{
    YA_PROFILE_FUNCTION();
    for (uint32_t slot = 0; slot < lightInstanceCount; ++slot) {
        const uint32_t   lightIndex = frameData.shadowedPointLights.lightInstanceIndices[slot];
        const auto&      instance   = frameData.lightInstances[lightIndex];
        const glm::vec3& pos      = instance.position;
        const glm::mat4  faceProj = FMath::perspective(glm::radians(90.0f), 1.0f, instance.nearPlane, instance.farPlane);

        for (int face = ECubeFace::CubeFace_PosX; face < ECubeFace::CubeFace_Count; ++face) {
            glm::mat4       view{};
            const glm::vec3 down     = glm::vec3{0, -1, 0};
            const glm::vec3 backward = {0, 0, 1};

            if constexpr (FMath::Vector::IsRightHanded) {
                switch ((ECubeFace)face) {
                case CubeFace_PosX: view = FMath::lookAt(pos, pos + glm::vec3(1, 0, 0), down); break;
                case CubeFace_NegX: view = FMath::lookAt(pos, pos + glm::vec3(-1, 0, 0), down); break;
                case CubeFace_PosY: view = FMath::lookAt(pos, pos + glm::vec3(0, 1, 0), backward); break;
                case CubeFace_NegY: view = FMath::lookAt(pos, pos + glm::vec3(0, -1, 0), -backward); break;
                case CubeFace_PosZ: view = FMath::lookAt(pos, pos + glm::vec3(0, 0, 1), down); break;
                case CubeFace_NegZ: view = FMath::lookAt(pos, pos + glm::vec3(0, 0, -1), down); break;
                case CubeFace_Count: UNREACHABLE();
                }
            }

            frameDataUBO.lightInstances[slot].matrix[face] = faceProj * view;
            frameDataUBO.lightInstances[slot].pos          = pos;
            frameDataUBO.lightInstances[slot].farPlane     = instance.farPlane;
        }
    }
}

} // namespace ya
