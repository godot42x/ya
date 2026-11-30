#include "Render3D/Deferred/DeferredFrameResourceSet.h"

#include "Core/Log.h"
#include "RHI/Render.h"
#include "Render3D/Common/FrameResourceSubmission.h"
#include "Render3D/Common/SceneFamilyResources.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include <algorithm>
#include <limits>

namespace ya
{

void DeferredFrameResourceSet::init(IRender* render)
{
    destroy();
    YA_CORE_ASSERT(render != nullptr, "DeferredFrameResourceSet requires a render backend");
    YA_CORE_ASSERT(render->getResourceFactory() != nullptr, "DeferredFrameResourceSet requires a resource factory");

    initSkinningLayout(render, "Deferred", "Deferred_Skinning_DSL", 3);

    _frameAndLightDSL = IDescriptorSetLayout::create(
        _render,
        {DescriptorSetLayoutDesc{
            .label    = "Deferred_Frame_And_Light_DSL",
            .set      = 0,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::StorageBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        }});

    _ssaoFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "Deferred_SSAO_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        });

    _skyboxFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "Deferred_Skybox_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex}},
        });
}

void DeferredFrameResourceSet::destroy()
{
    _viewBindings.clear();
    destroySkinningLayout();
    _ssaoFrameDSL.reset();
    _skyboxFrameDSL.reset();
    _frameAndLightDSL.reset();
    _litFrameLayouts = {};
    _shadowState = {};
    _lastShadowedPointLights = 0;
}

DeferredFrameResourceSet::DirectionalLightState DeferredFrameResourceSet::buildDirectionalLightState(const ViewRenderData& frameData) const
{
    DirectionalLightState state{};
    state.hasDirLight              = 0;
    // The setting is a texel count, and the shader law turns it into a fraction of
    // each cascade own depth window. Nothing is rescaled here: one unit, one place.
    state.dirLight.biasTexels      = _shadowState.directionalBiasTexels;
    state.dirLight.normalBiasTexels = _shadowState.normalBiasTexels;
    state.dirLight.shadowFilter    = static_cast<uint32_t>(_shadowState.filter);
    state.dirLight.shadowTexelSize = _shadowState.shadowMapResolution > 0
        ? 1.0f / static_cast<float>(_shadowState.shadowMapResolution)
        : 0.0f;

    if (frameData.sceneSnapshot && frameData.sceneSnapshot->bHasDirectionalLight) {
        const SceneDirectionalLightData& source = frameData.sceneSnapshot->directionalLightSource;
        state.dirLight.dir          = source.direction;
        state.dirLight.color        = source.color;
        state.dirLight.intensity    = source.intensity;
        state.dirLight.cascadeCount = frameData.directionalCascades.count;
        for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
            state.dirLight.shadowMatrices[cascadeIndex] = frameData.directionalCascades.viewProjections[cascadeIndex];
            state.dirLight.cascadeSplits[cascadeIndex]  = frameData.directionalCascades.splits[cascadeIndex];
            // How wide one texel of this cascade is, in world units. The bias law
            // multiplies the texel-count settings by it, so the offset keeps the
            // same relative size at every cascade instead of collapsing with
            // distance.
            state.dirLight.cascadeTexelWorld[cascadeIndex] =
                _shadowState.shadowMapResolution > 0
                    ? (2.0f * frameData.directionalCascades.radii[cascadeIndex]) /
                          static_cast<float>(_shadowState.shadowMapResolution)
                    : 0.0f;
            state.dirLight.cascadeDepthRange[cascadeIndex] =
                frameData.directionalCascades.depthRanges[cascadeIndex];
        }
        state.hasDirLight = 1;
    }

    return state;
}

std::vector<DeferredFrameResourceSet::LightInstanceGpu> DeferredFrameResourceSet::buildLightInstanceBuffer(
    const ViewRenderData& frameData, const PointShadowSelection& shadowSelection,
    const ShadowRuntimeState& shadow, uint32_t* shadowSlotsUsed)
{
    std::vector<LightInstanceGpu> lights;
    lights.reserve(frameData.numLightInstances);
    for (uint32_t i = 0; i < frameData.numLightInstances; ++i) {
        const auto& src = frameData.lightInstances[i];
        auto&       dst = lights.emplace_back();
        dst.position  = src.position;
        dst.color     = src.color;
        dst.intensity = src.intensity;
        dst.range     = src.range;
        dst.spotDir   = src.spotDir;
        dst.innerCos  = src.innerCos;
        dst.outerCos  = src.outerCos;
        dst.kind      = src.kind;
        // The View's selection already decided which map this light reads; the
        // map's texel size and depth slack are pipeline state, filled here once.
        const bool bSpot          = src.kind == kSpotLightKind;
        dst.shadow.mapIndex       = src.shadow.mapIndex;
        dst.shadow.viewProjection = src.shadow.viewProjection;
        dst.shadow.texelSize      = bSpot ? shadow.spotShadowTexelSize
                                          : 1.0f / static_cast<float>(SHADOW_POINT_RESOLUTION);
        dst.shadow.bias           = bSpot ? shadow.bias : 0.0f;
    }
    if (shadowSlotsUsed) {
        *shadowSlotsUsed = shadowSelection.count;
    }
    return lights;
}

bool DeferredFrameResourceSet::prepareSkinning(
    FrameRecording&                 submission,
    const RenderViewRecordingContext& view)
{
    SceneFamilyResources* family = allocateSceneFamilyForView(submission, view);
    if (!family || !view.frameData) {
        return false;
    }
    return prepareSceneFamilySkinning(submission,
                                      *family,
                                      view.frameData->sceneResources.skinningBuffer,
                                      view.frameData->sceneResources.skinningTexels,
                                      _render,
                                      _skinningDSL);
}

bool DeferredFrameResourceSet::ensureViewDescriptors(FrameRecording& submission, Binding& binding)
{
    if (binding.frameAndLightDescriptorSet && binding.ssaoFrameDescriptorSet &&
        binding.skyboxFrameDescriptorSet) {
        return true;
    }

    if (!binding.frameAndLightDescriptorSet) {
        // Layout has 3 bindings: UBO(0), UBO(1), SSBO(2) - lights array.
        // Use allocateDescriptorSetMultiType with explicit poolSizes.
        constexpr uint32_t kChunkSize = ViewDescriptorSetAllocator::kDefaultChunk;
        std::vector<DescriptorPoolSize> poolSizes = {
            {.type = EPipelineDescriptorType::UniformBuffer, .descriptorCount = kChunkSize * 2},
            {.type = EPipelineDescriptorType::StorageBuffer, .descriptorCount = kChunkSize * 1},
        };
        binding.frameAndLightDescriptorSet = submission.allocateDescriptorSetMultiType(
            _frameAndLightDSL, std::move(poolSizes));
    }
    if (!binding.ssaoFrameDescriptorSet) {
        binding.ssaoFrameDescriptorSet = submission.allocateDescriptorSet(_ssaoFrameDSL, 1);
    }
    if (!binding.skyboxFrameDescriptorSet) {
        binding.skyboxFrameDescriptorSet = submission.allocateDescriptorSet(_skyboxFrameDSL, 1);
    }

    // The lit set-0 layouts are owned by the shading passes; only allocate them
    // once a pipeline wired them in. Their absence only disables the deferred
    // transparent segment, not the deferred scene.
    if (_litFrameLayouts.pbrFrame && !binding.pbrFrameDescriptorSet) {
        binding.pbrFrameDescriptorSet = submission.allocateDescriptorSet(_litFrameLayouts.pbrFrame, 2);
    }
    if (_litFrameLayouts.phongFrame && !binding.phongFrameDescriptorSet) {
        binding.phongFrameDescriptorSet = submission.allocateDescriptorSet(_litFrameLayouts.phongFrame, 3);
    }
    if (_litFrameLayouts.unlitFrame && !binding.unlitFrameDescriptorSet) {
        binding.unlitFrameDescriptorSet = submission.allocateDescriptorSet(_litFrameLayouts.unlitFrame, 1);
    }

    return binding.frameAndLightDescriptorSet && binding.ssaoFrameDescriptorSet &&
           binding.skyboxFrameDescriptorSet;
}

void DeferredFrameResourceSet::updateFrameAndLightDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.frameAndLightDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.frame.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(
            binding.frameAndLightDescriptorSet,
            1,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.light.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(
            binding.frameAndLightDescriptorSet,
            2,
            0,
            EPipelineDescriptorType::StorageBuffer,
            {binding.lightInstances.descriptor()}),
    });
}

void DeferredFrameResourceSet::updateSSAODescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.ssaoFrameDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.ssaoFrame.descriptor()}),
    });
}

void DeferredFrameResourceSet::updateSkyboxDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.skyboxFrameDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.skyboxFrame.descriptor()}),
    });
}

bool DeferredFrameResourceSet::writeViewPayloads(
    FrameUploadArena&   arena,
    uint32_t            flightSlot,
    uint32_t            alignment,
    const ViewPayloads& payloads,
    Binding&            binding)
{
    if (flightSlot >= MAX_FLIGHTS_IN_FLIGHT || alignment == 0) {
        return false;
    }

    auto frame = writeUploadSlice(arena, flightSlot, alignment, &payloads.frame, sizeof(payloads.frame));
    auto light = writeUploadSlice(arena, flightSlot, alignment, &payloads.light, sizeof(payloads.light));
    if (!frame || !light) {
        return false;
    }

    binding.frame = *frame;
    binding.light = *light;

    // The point-light storage buffer: one slice sized by the actual count.
    // Zero lights still binds one zeroed entry -- the shader statically reads
    // uLightInstances, so the binding must exist; numLightInstances == 0
    // means the shading loop never indexes it.
    LightInstanceGpu zero{};
    const auto*   lightData  = payloads.lightInstances.empty() ? &zero : payloads.lightInstances.data();
    const auto    lightCount = payloads.lightInstances.empty() ? 1u : static_cast<uint32_t>(payloads.lightInstances.size());
    auto lightInstanceSlice = writeUploadSlice(
        arena, flightSlot, alignment, lightData, lightCount * static_cast<uint32_t>(sizeof(LightInstanceGpu)));
    if (!lightInstanceSlice) {
        return false;
    }
    binding.lightInstances = *lightInstanceSlice;

    if (payloads.ssao) {
        auto ssaoFrame = writeUploadSlice(
            arena, flightSlot, alignment, payloads.ssao, sizeof(*payloads.ssao));
        if (!ssaoFrame) {
            return false;
        }
        binding.ssaoFrame = *ssaoFrame;
    }
    if (payloads.skybox) {
        auto skyboxFrame = writeUploadSlice(
            arena, flightSlot, alignment, payloads.skybox, sizeof(*payloads.skybox));
        if (!skyboxFrame) {
            return false;
        }
        binding.skyboxFrame = *skyboxFrame;
    }
    return true;
}

bool DeferredFrameResourceSet::writeViewPayloads(
    FrameRecording&   submission,
    uint32_t            alignment,
    const ViewPayloads& payloads,
    Binding&            binding)
{
    if (!submission.isRecording() || alignment == 0) {
        return false;
    }

    auto frame = writeUploadSlice(submission, alignment, &payloads.frame, sizeof(payloads.frame));
    auto light = writeUploadSlice(submission, alignment, &payloads.light, sizeof(payloads.light));
    if (!frame || !light) {
        return false;
    }

    binding.frame = *frame;
    binding.light = *light;

    LightInstanceGpu zero{};
    const auto*   lightData  = payloads.lightInstances.empty() ? &zero : payloads.lightInstances.data();
    const auto    lightCount = payloads.lightInstances.empty() ? 1u : static_cast<uint32_t>(payloads.lightInstances.size());
    auto lightInstanceSlice = writeUploadSlice(
        submission, alignment, lightData, lightCount * static_cast<uint32_t>(sizeof(LightInstanceGpu)));
    if (!lightInstanceSlice) {
        return false;
    }
    binding.lightInstances = *lightInstanceSlice;

    if (payloads.ssao) {
        auto ssaoFrame = writeUploadSlice(submission, alignment, payloads.ssao, sizeof(*payloads.ssao));
        if (!ssaoFrame) {
            return false;
        }
        binding.ssaoFrame = *ssaoFrame;
    }
    if (payloads.skybox) {
        auto skyboxFrame = writeUploadSlice(submission, alignment, payloads.skybox, sizeof(*payloads.skybox));
        if (!skyboxFrame) {
            return false;
        }
        binding.skyboxFrame = *skyboxFrame;
    }
    return true;
}

bool DeferredFrameResourceSet::writeLitPayloads(
    FrameRecording&             submission,
    uint32_t                    alignment,
    const ForwardFramePayloads& payloads,
    Binding&                    binding)
{
    auto pbrFrame   = writeUploadSlice(submission, alignment, &payloads.pbrFrame, sizeof(payloads.pbrFrame));
    auto pbrLight   = writeUploadSlice(submission, alignment, &payloads.pbrLight, sizeof(payloads.pbrLight));
    auto phongFrame = writeUploadSlice(submission, alignment, &payloads.phongFrame, sizeof(payloads.phongFrame));
    auto phongLight = writeUploadSlice(submission, alignment, &payloads.phongLight, sizeof(payloads.phongLight));
    auto phongDebug = writeUploadSlice(submission, alignment, &payloads.phongDebug, sizeof(payloads.phongDebug));
    auto unlitFrame = writeUploadSlice(submission, alignment, &payloads.unlitFrame, sizeof(payloads.unlitFrame));
    if (!pbrFrame || !pbrLight || !phongFrame || !phongLight || !phongDebug || !unlitFrame) {
        return false;
    }
    binding.pbrFrame   = *pbrFrame;
    binding.pbrLight   = *pbrLight;
    binding.phongFrame = *phongFrame;
    binding.phongLight = *phongLight;
    binding.phongDebug = *phongDebug;
    binding.unlitFrame = *unlitFrame;
    return true;
}

void DeferredFrameResourceSet::updateLitPBRDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(binding.pbrFrameDescriptorSet, 0, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.pbrFrame.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(binding.pbrFrameDescriptorSet, 1, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.pbrLight.descriptor()}),
    });
}

void DeferredFrameResourceSet::updateLitPhongDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(binding.phongFrameDescriptorSet, 0, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.phongFrame.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(binding.phongFrameDescriptorSet, 1, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.phongLight.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(binding.phongFrameDescriptorSet, 2, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.phongDebug.descriptor()}),
    });
}

void DeferredFrameResourceSet::updateLitUnlitDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(binding.unlitFrameDescriptorSet, 0, 0,
                                             EPipelineDescriptorType::UniformBuffer, {binding.unlitFrame.descriptor()}),
    });
}

const DeferredFrameResourceSet::Binding* DeferredFrameResourceSet::beginView(
    FrameRecording&           submission,
    RenderViewRecordingContext& view,
    const SSAOFrameData*        ssao,
    const SkyboxFrameData*      skybox,
    const ViewCameraData&       camera,
    const ForwardFramePayloads* lit)
{
    if (!_render || !submission.isRecording()) {
        return nullptr;
    }
    if (!view.frameData) {
        YA_CORE_ERROR("Deferred beginView requires view frame data");
        return nullptr;
    }
    if (!beginViewBindingTable(_viewBindings, submission)) {
        return nullptr;
    }

    ViewResources* slot = _viewBindings.mutableNextView(submission.flightSlot());
    if (!slot) {
        YA_CORE_ERROR("Deferred beginView requires a recording submission on flight {}", submission.flightSlot());
        return nullptr;
    }

    const uint32_t viewSlot = _viewBindings.liveViewCount(submission.flightSlot());
    if (!prepareSkinning(submission, view)) {
        YA_CORE_ERROR("Deferred beginView failed to prepare scene-family skinning");
        return nullptr;
    }
    SceneFamilyResources* family = allocateSceneFamilyForView(submission, view);
    if (!family) {
        return nullptr;
    }
    slot->frame.skinningDescriptorSet = family->skinningDescriptorSet(_skinningDSL.get());
    slot->frame.skinningBuffer        = view.frameData->sceneResources.skinningBuffer;

    if (!ensureViewDescriptors(submission, slot->frame)) {
        YA_CORE_ERROR("Deferred beginView failed to allocate view descriptor sets");
        return nullptr;
    }

    ViewPayloads payloads{};
    // The recording camera, not the declared one: it is what the rasterizer used,
    // and the light/SSAO/SSR shaders reconstruct world positions from the depth
    // it produced.
    payloads.frame = FrameData{
        .viewPos    = camera.cameraPos,
        .viewMatrix = camera.view,
        .projMatrix = camera.projection,
    };
    payloads.light  = buildDirectionalLightState(*view.frameData);
    uint32_t shadowSlotsUsed = 0;
    payloads.lightInstances = buildLightInstanceBuffer(
        *view.frameData, view.frameData->shadowedPointLights, _shadowState, &shadowSlotsUsed);
    payloads.ssao   = ssao;
    payloads.skybox = skybox;
    payloads.lit    = lit;
    _lastShadowedPointLights = shadowSlotsUsed;

    const uint32_t alignment = std::max(_render->getUniformBufferOffsetAlignment(), 1u);
    if (!writeViewPayloads(submission, alignment, payloads, slot->frame)) {
        YA_CORE_ERROR("Deferred beginView failed to upload view payloads");
        return nullptr;
    }

    updateFrameAndLightDescriptorSet(slot->frame);
    if (payloads.ssao) {
        updateSSAODescriptorSet(slot->frame);
    }
    if (payloads.skybox) {
        updateSkyboxDescriptorSet(slot->frame);
    }
    if (payloads.lit && slot->frame.pbrFrameDescriptorSet && slot->frame.phongFrameDescriptorSet &&
        slot->frame.unlitFrameDescriptorSet) {
        if (!writeLitPayloads(submission, alignment, *payloads.lit, slot->frame)) {
            YA_CORE_ERROR("Deferred beginView failed to upload lit payloads");
            return nullptr;
        }
        updateLitPBRDescriptorSet(slot->frame);
        updateLitPhongDescriptorSet(slot->frame);
        updateLitUnlitDescriptorSet(slot->frame);
    }

    if (!_viewBindings.commitNextView(submission.flightSlot())) {
        return nullptr;
    }

    view.viewSlot = viewSlot;
    return &_viewBindings.getView(submission.flightSlot(), viewSlot)->frame;
}

const DeferredFrameResourceSet::Binding* DeferredFrameResourceSet::getViewBinding(
    uint32_t flightSlot,
    uint32_t viewSlot) const
{
    const ViewResources* resources = _viewBindings.getView(flightSlot, viewSlot);
    return resources ? &resources->frame : nullptr;
}

const DeferredFrameResourceSet::ViewResources* DeferredFrameResourceSet::getViewResources(
    uint32_t flightSlot,
    uint32_t viewSlot) const
{
    return _viewBindings.getView(flightSlot, viewSlot);
}

DeferredFrameResourceSet::ViewResources* DeferredFrameResourceSet::mutableViewResources(
    uint32_t flightSlot,
    uint32_t viewSlot)
{
    return _viewBindings.getView(flightSlot, viewSlot);
}

uint32_t DeferredFrameResourceSet::liveViewCount(uint32_t flightSlot) const
{
    return _viewBindings.liveViewCount(flightSlot);
}

} // namespace ya
