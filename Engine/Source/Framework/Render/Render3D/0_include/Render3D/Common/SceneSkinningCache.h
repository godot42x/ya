#pragma once

#include "Core/Common/Types.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/RenderDefines.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ya
{

/// The palette image's width: one matrix is four texels, one matrix column each. It is a constant of
/// the format -- `Common/Skinning.slang` indexes x = boneID * 4 + column, y = palette -- not a
/// property of a device or a scene, so nothing asks the driver for it.
inline constexpr uint32_t kSkinningTexelWidth = MAX_BONE_COUNT * 4;

/// The palettes a compatible device reads: a float32x4 image plus the sampler a combined-image
/// binding names. Both are owned by the cache, like the buffer the other devices read.
struct SceneSkinningTexels
{
    stdptr<ImageResource> image;
    stdptr<Sampler>       sampler;

    [[nodiscard]] bool isValid() const { return image != nullptr && sampler != nullptr; }
};

struct IBuffer;
struct IRender;
struct IRenderResourceFactory;
struct RenderSkinningPalette;
struct Scene;

struct SceneSkinningCacheKey
{
    Scene*   scene         = nullptr;
    uint64_t sceneRevision = 0;

    bool operator==(const SceneSkinningCacheKey&) const = default;
};

struct SceneSkinningCacheKeyHash
{
    size_t operator()(const SceneSkinningCacheKey& key) const
    {
        size_t hash = std::hash<const Scene*>{}(key.scene);
        hash ^= std::hash<uint64_t>{}(key.sceneRevision) + static_cast<size_t>(0x9e3779b9u) +
                (hash << 6u) + (hash >> 2u);
        return hash;
    }
};

class YA_RENDER_3D_API SceneSkinningCache
{
    struct FlightSlot
    {
        stdptr<IBuffer>        buffer;
        /// The same palettes as texels, for a device without storage buffers: the bytes are
        /// identical (a palette is eighty-four columns of four floats) and only the reader differs.
        SceneSkinningTexels   texels;
        uint32_t               capacity = 0;
        std::vector<uint8_t>   uploadedBytes;
    };

    struct Entry
    {
        Scene*                                        scene         = nullptr;
        uint64_t                                      sceneRevision = 0;
        std::array<FlightSlot, MAX_FLIGHTS_IN_FLIGHT> flights{};
    };

    std::unordered_map<SceneSkinningCacheKey, Entry, SceneSkinningCacheKeyHash> _entries;

    /// The entry for this Scene at this revision, with every superseded revision of the same Scene
    /// retired first: one revision per Scene may keep GPU palettes.
    [[nodiscard]] Entry& entryFor(Scene* scene, uint64_t sceneRevision);

  public:
    SceneSkinningCache()  = default;
    ~SceneSkinningCache();

    SceneSkinningCache(const SceneSkinningCache&)            = delete;
    SceneSkinningCache& operator=(const SceneSkinningCache&) = delete;

    /// The palettes as a float32x4 image: x = boneID * 4 + column, y = palette index. For a backend
    /// with no storage buffer, which reads a matrix four texels at a time (see Skinning.slang).
    [[nodiscard]] SceneSkinningTexels resolveTexels(Scene*                       scene,
                                                      uint64_t                     sceneRevision,
                                                      const RenderSkinningPalette* palettes,
                                                      uint32_t                     paletteCount,
                                                      uint32_t                     flightSlot,
                                                    IRenderResourceFactory&      factory,
                                                    IRender&                     render,
                                                    std::string_view             label);

    [[nodiscard]] stdptr<IBuffer> resolve(Scene*                       scene,
                                          uint64_t                     sceneRevision,
                                          const RenderSkinningPalette* palettes,
                                          uint32_t                     paletteCount,
                                          uint32_t                     flightSlot,
                                          IRenderResourceFactory&      factory,
                                          std::string_view             label);

    void dropScenesAbsentFrom(std::span<Scene* const> scenes);

    void clear();

    [[nodiscard]] size_t entryCount() const { return _entries.size(); }
};

} // namespace ya
