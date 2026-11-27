#pragma once

#include "Core/Common/TextureSlot.h"
#include "Core/TypeIndex.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace ya
{

/// Shading bucket a material belongs to. Render extraction routes a draw item
/// by this value instead of re-deriving the family from its name.
/// Surface alpha semantics the renderer routes on. Values match the shader
/// EAlphaMode declarations in every family, so a material does not have to be
/// cast to its concrete type before the draw path can make a decision.
enum class ESurfaceAlphaMode : uint8_t
{
    Opaque = 0,
    Mask   = 1,
    Blend  = 2,
};

inline ESurfaceAlphaMode surfaceAlphaModeFromValue(int32_t value)
{
    switch (value) {
    case 1: return ESurfaceAlphaMode::Mask;
    case 2: return ESurfaceAlphaMode::Blend;
    default: return ESurfaceAlphaMode::Opaque;
    }
}

enum class EMaterialBucket : uint8_t
{
    None = 0,
    PBR,
    Phong,
    Unlit,
};

/// The identity a concrete material exposes to render extraction. The bucket is
/// part of the type, not a string branch in the consumer; slot tables and UBO
/// metadata stay on the concrete material until M6a finishes their migration.
struct MaterialType
{
    std::string_view name;
    EMaterialBucket  bucket = EMaterialBucket::None;
};

namespace detail
{

/**
 * @brief Global monotonically-increasing version counter for material dirty tracking.
 *
 * Every newly constructed Material gets a unique initial version for both its
 * param and resource versions.  This guarantees that MaterialDescPool (which
 * caches the last-uploaded version per slot) will always detect a version
 * mismatch when a new material occupies an existing slot — even if the pool
 * was not rebuilt in between.
 */
inline uint64_t nextMaterialVersion()
{
    // YA_PER_IMAGE_STATIC: version numbers are compared within one image
    static std::atomic<uint64_t> s_counter{0};
    return s_counter.fetch_add(1, std::memory_order_relaxed) + 1; // 1-based
}

} // namespace detail

/**
 * @brief Serializable texture slot for material serialization
 * Stores texture path and UV transform parameters
 */
//  MARK: Material
/**
 * @brief Material base class - Serializable material data
 *
 * Design:
 * - Component layer holds Material reference (serializable path/params)
 * - Material class is the actual data storage
 * - GameplayResourceBinding handles all resource loading
 *
 * Derived classes should:
 * 1. Define their EResource enum for texture slots
 * 2. Define ParamUBO struct for uniform parameters
 * 3. Override getTextureSlotName() for serialization
 */
struct Material
{
    YA_REFLECT_BEGIN(Material)
    YA_REFLECT_FIELD(_label)
    YA_REFLECT_FIELD(_instanceIndex)
    YA_REFLECT_FIELD(_typeID)
    YA_REFLECT_FIELD(_sourcePath)
    YA_REFLECT_END()

    // ========================================
    // Serializable Data
    // ========================================
    std::string _label         = "MaterialNone";
    uint32_t    _typeID        = 0;
    std::string _sourcePath    = "";
    int32_t     _instanceIndex = -1;

    // ========================================
    // Runtime State (Not Serialized)
    // ========================================
    bool     _bDoubleSided    = false; ///< Render-ready copy of the authoring field; culling is pipeline state, not UBO data.
    ESurfaceAlphaMode _surfaceAlphaMode = ESurfaceAlphaMode::Opaque; ///< Render-ready copy of the authored mode.
    bool     _bParamDirty     = true; ///< Compatibility flag for legacy callers
    bool     _bResourceDirty  = true; ///< Compatibility flag for legacy callers
    uint64_t _paramVersion    = detail::nextMaterialVersion();
    uint64_t _resourceVersion = detail::nextMaterialVersion();

    /// Identity used by render extraction. A material that does not expose a
    /// typed family stays in the fallback bucket instead of guessing by name.
    [[nodiscard]] virtual const MaterialType& getMaterialType() const
    {
        static const MaterialType unknown{};
        return unknown;
    }

    std::string getLabel() const { return _label; }
    void        setLabel(const std::string& label) { _label = label; }

    [[nodiscard]] int32_t getIndex() const { return _instanceIndex; }
    void                  setIndex(int32_t index) { _instanceIndex = index; }

    [[nodiscard]] uint32_t getTypeID() const { return _typeID; }
    void                   setTypeID(const uint32_t& typeID) { _typeID = typeID; }

    void setParamDirty(bool bInDirty = true)
    {
        _bParamDirty = bInDirty;
        if (bInDirty) {
            ++_paramVersion;
        }
    }
    [[nodiscard]] bool     isParamDirty() const { return _bParamDirty; }

    /// Authoring lives on the family params; the renderer reads this copy per
    /// draw to pick a culling state, so it must not be re-derived from a name.
    [[nodiscard]] bool isDoubleSided() const { return _bDoubleSided; }
    void               setDoubleSided(bool bInDoubleSided) { _bDoubleSided = bInDoubleSided; }

    /// Opaque, masked and blended are routed differently: blended surfaces do
    /// not belong in the GBuffer. The copy is refreshed by applyFamilyParams.
    [[nodiscard]] ESurfaceAlphaMode getSurfaceAlphaMode() const { return _surfaceAlphaMode; }
    void setSurfaceAlphaMode(ESurfaceAlphaMode mode) { _surfaceAlphaMode = mode; }
    [[nodiscard]] uint64_t getParamVersion() const { return _paramVersion; }

    void setResourceDirty(bool bInDirty = true)
    {
        _bResourceDirty = bInDirty;
        if (bInDirty) {
            ++_resourceVersion;
        }
    }
    [[nodiscard]] bool     isResourceDirty() const { return _bResourceDirty; }
    [[nodiscard]] uint64_t getResourceVersion() const { return _resourceVersion; }



    /**
     * @brief Get resource enum from slot name (for deserialization)
     * @param name The slot name from JSON
     * @return Resource enum value, or -1 if not found
     */
    virtual int getTextureSlotEnum(const std::string& name) const
    {
        (void)name;
        return -1;
    }

    /**
     * @brief Resolve all texture resources
     * @return true if all resources resolved successfully
     */
    virtual bool resolveTextures() { return true; }

    /**
     * @brief Transfer one material family's parameters into this material.
     * @param params     Reflected parameters of the family, owned by the caller.
     * @param paramsType Reflected type of @p params.
     * @return false when the parameters describe another family, so the
     *         caller can keep looking instead of writing mismatched data.
     */
    virtual bool applyFamilyParams(const void* params, type_index_t paramsType)
    {
        (void)params;
        (void)paramsType;
        return false;
    }

    virtual ~Material() = default;

    // ========================================
    // Type Casting Helper
    // ========================================
    template <typename T>
    T* as()
    {
        static_assert(std::is_base_of<Material, T>::value, "T must be derived from Material");
        return static_cast<T*>(this);
    }
};

} // namespace ya
