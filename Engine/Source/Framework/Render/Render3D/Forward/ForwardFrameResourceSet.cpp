#include "Render3D/Forward/ForwardFrameResourceSet.h"

#include "Core/Log.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Render.h"
#include "Render3D/Common/FrameResourceSubmission.h"
#include "Render3D/Common/SceneFamilyResources.h"

#include <algorithm>

namespace ya
{

void ForwardFrameResourceSet::init(IRender* render)
{
    destroy();
    YA_CORE_ASSERT(render != nullptr, "ForwardFrameResourceSet requires a render backend");

    initSkinningLayout(render, "Forward", "Forward_Skinning_DSL", 5);

    _pbrFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdPBR_Frame_DSL",
            .set      = 0,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _phongFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdPhong_Frame_DSL",
            .set      = 0,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
            },
        });

    _unlitFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdUnlit_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
        });

    _skyboxFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdSkybox_PerFrame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex}},
        });

    YA_CORE_ASSERT(_skyboxFrameDSL != nullptr, "ForwardFrameResourceSet failed to create skybox frame layout");
}

void ForwardFrameResourceSet::destroy()
{
    _viewBindings.clear();
    destroySkinningLayout();
    _pbrFrameDSL.reset();
    _phongFrameDSL.reset();
    _unlitFrameDSL.reset();
    _skyboxFrameDSL.reset();
}

bool ForwardFrameResourceSet::ensureViewDescriptors(FrameRecording& submission, Binding& binding)
{
    if (binding.pbrFrameDescriptorSet && binding.phongFrameDescriptorSet &&
        binding.unlitFrameDescriptorSet && binding.skyboxFrameDescriptorSet) {
        return true;
    }

    if (!binding.pbrFrameDescriptorSet) {
        binding.pbrFrameDescriptorSet = submission.allocateDescriptorSet(_pbrFrameDSL, 2);
    }
    if (!binding.phongFrameDescriptorSet) {
        binding.phongFrameDescriptorSet = submission.allocateDescriptorSet(_phongFrameDSL, 3);
    }
    if (!binding.unlitFrameDescriptorSet) {
        binding.unlitFrameDescriptorSet = submission.allocateDescriptorSet(_unlitFrameDSL, 1);
    }
    if (!binding.skyboxFrameDescriptorSet) {
        binding.skyboxFrameDescriptorSet = submission.allocateDescriptorSet(_skyboxFrameDSL, 1);
    }

    return binding.pbrFrameDescriptorSet && binding.phongFrameDescriptorSet &&
           binding.unlitFrameDescriptorSet && binding.skyboxFrameDescriptorSet;
}

bool ForwardFrameResourceSet::writeViewPayloads(
    FrameUploadArena& arena,
    uint32_t          flightSlot,
    uint32_t          alignment,
    const FramePayloads& payloads,
    Binding&          binding)
{
    if (flightSlot >= MAX_FLIGHTS_IN_FLIGHT || alignment == 0) {
        return false;
    }

    auto pbrFrame = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.pbrFrame, sizeof(payloads.lit.pbrFrame));
    auto pbrLight = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.pbrLight, sizeof(payloads.lit.pbrLight));
    auto phongFrame = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.phongFrame, sizeof(payloads.lit.phongFrame));
    auto phongLight = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.phongLight, sizeof(payloads.lit.phongLight));
    auto phongDebug = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.phongDebug, sizeof(payloads.lit.phongDebug));
    auto unlitFrame = writeUploadSlice(arena, flightSlot, alignment, &payloads.lit.unlitFrame, sizeof(payloads.lit.unlitFrame));
    auto skyboxFrame = writeUploadSlice(arena, flightSlot, alignment, &payloads.skyboxFrame, sizeof(payloads.skyboxFrame));
    if (!pbrFrame || !pbrLight || !phongFrame || !phongLight || !phongDebug || !unlitFrame || !skyboxFrame) {
        return false;
    }

    binding.pbrFrame    = *pbrFrame;
    binding.pbrLight    = *pbrLight;
    binding.phongFrame  = *phongFrame;
    binding.phongLight  = *phongLight;
    binding.phongDebug  = *phongDebug;
    binding.unlitFrame  = *unlitFrame;
    binding.skyboxFrame = *skyboxFrame;
    return true;
}

bool ForwardFrameResourceSet::writeViewPayloads(
    FrameRecording&    submission,
    uint32_t             alignment,
    const FramePayloads& payloads,
    Binding&             binding)
{
    if (!submission.isRecording() || alignment == 0) {
        return false;
    }

    auto pbrFrame    = writeUploadSlice(submission, alignment, &payloads.lit.pbrFrame, sizeof(payloads.lit.pbrFrame));
    auto pbrLight    = writeUploadSlice(submission, alignment, &payloads.lit.pbrLight, sizeof(payloads.lit.pbrLight));
    auto phongFrame  = writeUploadSlice(submission, alignment, &payloads.lit.phongFrame, sizeof(payloads.lit.phongFrame));
    auto phongLight  = writeUploadSlice(submission, alignment, &payloads.lit.phongLight, sizeof(payloads.lit.phongLight));
    auto phongDebug  = writeUploadSlice(submission, alignment, &payloads.lit.phongDebug, sizeof(payloads.lit.phongDebug));
    auto unlitFrame  = writeUploadSlice(submission, alignment, &payloads.lit.unlitFrame, sizeof(payloads.lit.unlitFrame));
    auto skyboxFrame = writeUploadSlice(submission, alignment, &payloads.skyboxFrame, sizeof(payloads.skyboxFrame));
    if (!pbrFrame || !pbrLight || !phongFrame || !phongLight || !phongDebug || !unlitFrame || !skyboxFrame) {
        return false;
    }

    binding.pbrFrame    = *pbrFrame;
    binding.pbrLight    = *pbrLight;
    binding.phongFrame  = *phongFrame;
    binding.phongLight  = *phongLight;
    binding.phongDebug  = *phongDebug;
    binding.unlitFrame  = *unlitFrame;
    binding.skyboxFrame = *skyboxFrame;
    return true;
}

bool ForwardFrameResourceSet::prepareSkinning(
    FrameRecording&                 submission,
    const RenderViewRecordingContext& view)
{
    SceneFamilyResources* family = allocateSceneFamilyForView(submission, view);
    if (!family || !view.frameData) {
        return false;
    }
    return prepareSceneFamilySkinning(
        submission, *family, view.frameData->sceneResources.skinningBuffer, _render, _skinningDSL);
}

const ForwardFrameResourceSet::Binding* ForwardFrameResourceSet::beginView(
    FrameRecording&           submission,
    RenderViewRecordingContext& view,
    const FramePayloads&        payloads)
{
    if (!_render || !submission.isRecording()) {
        return nullptr;
    }
    if (!beginViewBindingTable(_viewBindings, submission)) {
        return nullptr;
    }

    ViewResources* slot = _viewBindings.mutableNextView(submission.flightSlot());
    if (!slot) {
        YA_CORE_ERROR("Forward beginView requires a recording submission on flight {}", submission.flightSlot());
        return nullptr;
    }

    const uint32_t viewSlot = _viewBindings.liveViewCount(submission.flightSlot());
    if (!prepareSkinning(submission, view)) {
        YA_CORE_ERROR("Forward beginView failed to prepare scene-family skinning");
        return nullptr;
    }
    SceneFamilyResources* family = allocateSceneFamilyForView(submission, view);
    if (!family) {
        return nullptr;
    }
    slot->frame.skinningDescriptorSet = family->skinningDescriptorSet(_skinningDSL.get());
    slot->frame.skinningBuffer        = view.frameData->sceneResources.skinningBuffer;

    if (!ensureViewDescriptors(submission, slot->frame)) {
        YA_CORE_ERROR("Forward beginView failed to allocate view descriptor sets");
        return nullptr;
    }

    const uint32_t alignment = std::max(_render->getUniformBufferOffsetAlignment(), 1u);
    if (!writeViewPayloads(submission, alignment, payloads, slot->frame)) {
        YA_CORE_ERROR("Forward beginView failed to upload view payloads");
        return nullptr;
    }

    updatePBRFrameDescriptorSet(slot->frame);
    updatePhongFrameDescriptorSet(slot->frame);
    updateUnlitFrameDescriptorSet(slot->frame);
    updateSkyboxFrameDescriptorSet(slot->frame);

    if (!_viewBindings.commitNextView(submission.flightSlot())) {
        return nullptr;
    }

    view.viewSlot = viewSlot;
    return &_viewBindings.getView(submission.flightSlot(), viewSlot)->frame;
}

const ForwardFrameResourceSet::Binding* ForwardFrameResourceSet::getViewBinding(
    uint32_t flightSlot,
    uint32_t viewSlot) const
{
    const ViewResources* resources = _viewBindings.getView(flightSlot, viewSlot);
    return resources ? &resources->frame : nullptr;
}

const ForwardFrameResourceSet::ViewResources* ForwardFrameResourceSet::getViewResources(
    uint32_t flightSlot,
    uint32_t viewSlot) const
{
    return _viewBindings.getView(flightSlot, viewSlot);
}

ForwardFrameResourceSet::ViewResources* ForwardFrameResourceSet::mutableViewResources(
    uint32_t flightSlot,
    uint32_t viewSlot)
{
    return _viewBindings.getView(flightSlot, viewSlot);
}

uint32_t ForwardFrameResourceSet::liveViewCount(uint32_t flightSlot) const
{
    return _viewBindings.liveViewCount(flightSlot);
}

void ForwardFrameResourceSet::updatePBRFrameDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.pbrFrameDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.pbrFrame.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(
            binding.pbrFrameDescriptorSet,
            1,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.pbrLight.descriptor()}),
    });
}

void ForwardFrameResourceSet::updatePhongFrameDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.phongFrameDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.phongFrame.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(
            binding.phongFrameDescriptorSet,
            1,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.phongLight.descriptor()}),
        IDescriptorSetHelper::genBufferWrite(
            binding.phongFrameDescriptorSet,
            2,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.phongDebug.descriptor()}),
    });
}

void ForwardFrameResourceSet::updateUnlitFrameDescriptorSet(const Binding& binding)
{
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(
            binding.unlitFrameDescriptorSet,
            0,
            0,
            EPipelineDescriptorType::UniformBuffer,
            {binding.unlitFrame.descriptor()}),
    });
}

void ForwardFrameResourceSet::updateSkyboxFrameDescriptorSet(const Binding& binding)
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

} // namespace ya
