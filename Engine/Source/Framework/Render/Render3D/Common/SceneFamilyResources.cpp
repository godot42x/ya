#include "Render3D/Common/SceneFamilyResources.h"

#include "Core/Log.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/ViewRenderData.h"

#include <algorithm>

namespace ya
{

std::optional<uint32_t> calculateSceneFamilySkinningCapacity(
    uint32_t currentCapacity,
    uint32_t paletteCount)
{
    constexpr uint32_t maxPaletteCount =
        std::numeric_limits<uint32_t>::max() / sizeof(RenderSkinningPalette);
    const uint32_t requiredCount = std::max(1u, paletteCount);
    if (requiredCount > maxPaletteCount) {
        return std::nullopt;
    }

    uint32_t nextCapacity = currentCapacity == 0 ? 16u : currentCapacity;
    if (nextCapacity > maxPaletteCount) {
        return std::nullopt;
    }
    while (nextCapacity < requiredCount) {
        if (nextCapacity > maxPaletteCount / 2u) {
            nextCapacity = requiredCount;
            break;
        }
        nextCapacity *= 2u;
    }
    return nextCapacity;
}

SceneFamilyResources* allocateSceneFamilyForView(
    FrameRecording&                 submission,
    const RenderViewRecordingContext& view)
{
    if (view.task) {
        return submission.allocateSceneFamily(makeSceneViewFamilyKey(*view.task));
    }
    return submission.allocateSceneFamily(SceneViewFamilyKey{});
}

bool prepareSceneFamilySkinning(
    FrameRecording&                     submission,
    SceneFamilyResources&               family,
    const stdptr<IBuffer>&              skinningBuffer,
    const SceneSkinningTexels&          skinningTexels,
    IRender*                            render,
    const stdptr<IDescriptorSetLayout>& layout)
{
    if (!submission.isRecording()) {
        return false;
    }

    // The device decides which of the two the palettes arrive as: the buffer everywhere it exists,
    // texels where it does not. Both are resolved before recording, so only one of them is set.
    const bool asTexels = render != nullptr && !render->getCapabilities().storageBuffer;
    if (asTexels ? !skinningTexels.isValid() : !skinningBuffer) {
        return false;
    }

    if (!render || !layout) {
        return true;
    }

    const EPipelineDescriptorType::T type =
        asTexels ? EPipelineDescriptorType::CombinedImageSampler : EPipelineDescriptorType::StorageBuffer;

    DescriptorSetHandle set = family.skinningDescriptorSet(layout.get());
    if (!set) {
        set = submission.allocateDescriptorSet(layout, 1, type);
        if (!set) {
            YA_CORE_ERROR("Failed to allocate scene-family skinning descriptor set");
            return false;
        }
        family.storeSkinningDescriptorSet(layout.get(), set);
    }

    if (asTexels) {
        render->getDescriptorHelper()->updateDescriptorSets(
            {IDescriptorSetHelper::writeOneImage(
                set, 0, skinningTexels.image->getImageView(), skinningTexels.sampler.get())},
            {});
    }
    else {
        render->getDescriptorHelper()->updateDescriptorSets(
            {IDescriptorSetHelper::genSingleBufferWrite(
                set,
                0,
                EPipelineDescriptorType::StorageBuffer,
                skinningBuffer.get())},
            {});
    }
    return true;
}

} // namespace ya
