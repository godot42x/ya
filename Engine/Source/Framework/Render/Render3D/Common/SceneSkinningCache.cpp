#include "Render3D/Common/SceneSkinningCache.h"

#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Log.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "Render3D/Common/SceneFamilyResources.h"
#include "Render3D/ViewRenderData.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace ya
{

SceneSkinningCache::~SceneSkinningCache() = default;

SceneSkinningCache::Entry& SceneSkinningCache::entryFor(Scene* scene, uint64_t sceneRevision)
{
    // A Scene gets a new revision when its authored content changes. Only the
    // current revision is allowed to keep GPU palettes: an entry per revision
    // would retain one palette buffer per flight forever, because the scene is
    // still present in the tick's scene list.
    for (auto stale = _entries.begin(); stale != _entries.end();) {
        if (stale->first.scene == scene && stale->first.sceneRevision != sceneRevision) {
            for (auto& slot : stale->second.flights) {
                if (slot.buffer) {
                    DeferredDeletionQueue::get().retire(std::move(slot.buffer));
                }
                slot.texels = {};
            }
            stale = _entries.erase(stale);
        }
        else {
            ++stale;
        }
    }

    const SceneSkinningCacheKey key{.scene = scene, .sceneRevision = sceneRevision};
    return _entries.try_emplace(key, Entry{.scene = scene, .sceneRevision = sceneRevision}).first->second;
}

stdptr<IBuffer> SceneSkinningCache::resolve(Scene*                       scene,
                                             uint64_t                     sceneRevision,
                                             const RenderSkinningPalette* palettes,
                                             uint32_t                     paletteCount,
                                             uint32_t                     flightSlot,
                                             IRenderResourceFactory&      factory,
                                             std::string_view             label)
{
    if (flightSlot >= MAX_FLIGHTS_IN_FLIGHT) {
        YA_CORE_ERROR("SceneSkinningCache::resolve flight {} out of range", flightSlot);
        return nullptr;
    }

    FlightSlot& slot = entryFor(scene, sceneRevision).flights[flightSlot];

    const uint32_t requiredCount = std::max(1u, paletteCount);
    if (!slot.buffer || slot.capacity < requiredCount) {
        const auto nextCapacity = calculateSceneFamilySkinningCapacity(slot.capacity, paletteCount);
        if (!nextCapacity.has_value()) {
            YA_CORE_ERROR("SceneSkinningCache palette count {} exceeds buffer size limit", paletteCount);
            return nullptr;
        }

        auto nextBuffer = factory.createBuffer(BufferCreateInfo{
            .label       = std::format("{}_Skinning_SSBO.flight{}", label, flightSlot),
            .usage       = EBufferUsage::StorageBuffer,
            .size        = static_cast<uint32_t>(*nextCapacity * sizeof(RenderSkinningPalette)),
            .memoryUsage = EMemoryUsage::CpuToGpu,
        });
        if (!nextBuffer) {
            YA_CORE_ERROR("SceneSkinningCache failed to create skinning buffer");
            return nullptr;
        }

        if (slot.buffer) {
            DeferredDeletionQueue::get().retire(std::move(slot.buffer));
        }
        slot.buffer   = std::move(nextBuffer);
        slot.capacity = *nextCapacity;
        slot.uploadedBytes.clear();
    }

    const size_t   byteCount = static_cast<size_t>(paletteCount) * sizeof(RenderSkinningPalette);
    const uint8_t* bytes     = reinterpret_cast<const uint8_t*>(palettes);
    const bool     bSame =
        slot.uploadedBytes.size() == byteCount &&
        (byteCount == 0 || std::memcmp(slot.uploadedBytes.data(), bytes, byteCount) == 0);
    if (!bSame) {
        if (byteCount > 0 &&
            (!slot.buffer->writeData(bytes, static_cast<uint32_t>(byteCount), 0) ||
             !slot.buffer->flush(static_cast<uint32_t>(byteCount), 0))) {
            YA_CORE_ERROR("SceneSkinningCache failed to upload skinning palettes");
            return nullptr;
        }
        slot.uploadedBytes.assign(bytes, bytes + byteCount);
    }
    return slot.buffer;
}

SceneSkinningTexels SceneSkinningCache::resolveTexels(Scene*                       scene,
                                                        uint64_t                     sceneRevision,
                                                        const RenderSkinningPalette* palettes,
                                                        uint32_t                     paletteCount,
                                                        uint32_t                     flightSlot,
                                                        IRenderResourceFactory&      factory,
                                                        IRender&                     render,
                                                        std::string_view             label)
{
    if (flightSlot >= MAX_FLIGHTS_IN_FLIGHT) {
        YA_CORE_ERROR("SceneSkinningCache::resolveTexels flight {} out of range", flightSlot);
        return {};
    }

    FlightSlot& slot = entryFor(scene, sceneRevision).flights[flightSlot];

    // A palette is a row of the image: MAX_BONE_COUNT matrices, each four texels wide. The texels of
    // one palette are therefore its bytes in memory, which is why nothing is transposed here.
    constexpr uint32_t kTexelWidth = kSkinningTexelWidth;

    const uint32_t requiredCount = std::max(1u, paletteCount);
    if (!slot.texels.isValid() || slot.capacity < requiredCount) {
        const auto nextCapacity = calculateSceneFamilySkinningCapacity(slot.capacity, paletteCount);
        if (!nextCapacity.has_value()) {
            YA_CORE_ERROR("SceneSkinningCache palette count {} exceeds texel image size limit", paletteCount);
            return {};
        }

        auto nextTexels = createImageResource(
            factory,
            ImageResourceCreateInfo{
                .label  = std::format("{}_Skinning_Texels.flight{}", label, flightSlot),
                .width  = kTexelWidth,
                .height = *nextCapacity,
                .format = EFormat::R32G32B32A32_SFLOAT,
                .usage  = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
            });
        if (!nextTexels || !nextTexels->isValid()) {
            YA_CORE_ERROR("SceneSkinningCache failed to create the skinning texel image");
            return {};
        }

        // The palette is read with texelFetch, which filters nothing: nearest sampling states that
        // the sampler is present to satisfy the binding, not to interpolate a matrix.
        auto nextSampler = factory.createSampler(SamplerDesc{
            .label         = std::format("{}_Skinning_TexelsSampler.flight{}", label, flightSlot),
            .minFilter     = EFilter::Nearest,
            .magFilter     = EFilter::Nearest,
            .addressModeU  = ESamplerAddressMode::ClampToEdge,
            .addressModeV  = ESamplerAddressMode::ClampToEdge,
            .addressModeW  = ESamplerAddressMode::ClampToEdge,
        });
        if (!nextSampler) {
            YA_CORE_ERROR("SceneSkinningCache failed to create the skinning texel sampler");
            return {};
        }

        slot.texels.image   = std::move(nextTexels);
        slot.texels.sampler = std::move(nextSampler);
        slot.capacity       = *nextCapacity;
        slot.uploadedBytes.clear();
    }

    const size_t   byteCount = static_cast<size_t>(paletteCount) * sizeof(RenderSkinningPalette);
    const uint8_t* bytes     = reinterpret_cast<const uint8_t*>(palettes);
    const bool     bSame =
        slot.uploadedBytes.size() == byteCount &&
        (byteCount == 0 || std::memcmp(slot.uploadedBytes.data(), bytes, byteCount) == 0);
    if (!bSame) {
        if (byteCount > 0 && !writeImageRegion(render,
                                               *slot.texels.image,
                                               0,
                                               0,
                                               kTexelWidth,
                                               std::max(1u, paletteCount),
                                               bytes)) {
            YA_CORE_ERROR("SceneSkinningCache failed to upload skinning texels");
            return {};
        }
        slot.uploadedBytes.assign(bytes, bytes + byteCount);
    }
    return slot.texels;
}

void SceneSkinningCache::dropScenesAbsentFrom(std::span<Scene* const> scenes)
{
    for (auto it = _entries.begin(); it != _entries.end();) {
        if (std::find(scenes.begin(), scenes.end(), it->first.scene) != scenes.end()) {
            ++it;
            continue;
        }
        for (auto& slot : it->second.flights) {
            if (slot.buffer) {
                DeferredDeletionQueue::get().retire(std::move(slot.buffer));
            }
            slot.texels   = {};
            slot.capacity = 0;
            slot.uploadedBytes.clear();
        }
        it = _entries.erase(it);
    }
}

void SceneSkinningCache::clear()
{
    for (auto& [_, entry] : _entries) {
        for (auto& slot : entry.flights) {
            if (slot.buffer) {
                DeferredDeletionQueue::get().retire(std::move(slot.buffer));
            }
            slot.texels = {};
        }
    }
    _entries.clear();
}

} // namespace ya
