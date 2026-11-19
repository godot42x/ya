#pragma once

#include "Core/Common/AssetRef.h"
#include "Core/Reflection/Reflection.h"
#include "Render3D/Material/Material.h"
#include "RHI/Core/Std140Types.h"
#include "RHI/Core/Texture.h"

#include "Unlit.slang.h"
#include "DeferredRender.GBufferPass_Unlit.slang.h"
#include "DeferredRender.UnlitParams.authoring.h"

namespace ya
{

/**
 * @brief UnlitMaterial - Unlit material for rendering (no lighting)
 *
 * Design:
 * - The material slot on MeshRendererComponent holds the serializable data
 *   (family parameters + texture slots)
 * - Material (UnlitMaterial) manages runtime rendering state (texture views)
 * - Data sync happens automatically during resolve()
 *
 * Memory: ~48 bytes (only texture views cache, no duplicate params)
 */
struct UnlitMaterial : public Material
{
    // ========================================
    // Nested Types
    // ========================================

    using TextureParam = slang_types::DeferredRender::GBufferPass_Unlit::TextureParams;

    /// Texture resource enum
    enum EResource : int
    {
        BaseColor0 = 0,
        BaseColor1 = 1,
        Count,
    };

    /// GPU UBO is the shader-generated UnlitParamsData; no handwritten mirror.
    using ParamUBO = slang_types::DeferredRender::GBufferPass_Unlit::UnlitParamsData;

    // ========================================
    // Reflection Registration
    // ========================================
    YA_REFLECT_BEGIN(UnlitMaterial, Material)
    YA_REFLECT_FIELD(_params)
    YA_REFLECT_END()

    // ========================================
    // Runtime State (Not Serialized)
    // ========================================
    ParamUBO _params;

  public:
    [[nodiscard]] const MaterialType& getMaterialType() const override
    {
        static const MaterialType type{FUnlitFamilyParams::familyName, EMaterialBucket::Unlit};
        return type;
    }

    // ========================================
    // Parameter Accessors
    // ========================================
    [[nodiscard]] const ParamUBO& getParams() const { return _params; }
    ParamUBO&                     getParamsMut() { return _params; }

    /// Copy the document/reflected fields into the shader-side block. Texture
    /// bindings are deliberately not touched here; applyFamilyParams owns them.
    static bool applyReflectedParams(ParamUBO& dst, const FUnlitFamilyParams& values);

    void setTextureParam(EResource type, bool bEnable, const glm::mat3& uvTransform)
    {
        auto& param        = _params.textures[static_cast<size_t>(type)];
        param.bEnable      = bEnable;
        param.uvTransform  = uvTransform;
        setParamDirty();
    }

    void disableTextureParam(EResource type)
    {
        setTextureParam(type, false, glm::mat3(1.0f));
    }

    // ========================================
    // Runtime TextureBinding (Replaces TextureView)
    // ========================================
    std::array<TextureBinding, EResource::Count> _textureBindings;

    /**
     * @brief Get texture binding for a resource slot
     */
    [[nodiscard]] const TextureBinding& getTextureBinding(EResource type) const
    {
        return _textureBindings[static_cast<size_t>(type)];
    }

    [[nodiscard]] TextureBinding& getTextureBindingMut(EResource type)
    {
        return _textureBindings[static_cast<size_t>(type)];
    }

    /**
     * @brief Set texture binding (called by Component/Resolver)
     */
    void setTextureBinding(EResource type, const TextureBinding& tb)
    {
        _textureBindings[static_cast<size_t>(type)] = tb;
        setResourceDirty();
    }

    void clearTextureBinding(EResource type)
    {
        _textureBindings[static_cast<size_t>(type)].clear();
        setResourceDirty();
    }

    /**
     * @brief Clear all texture bindings (called on re-resolve)
     */
    void clearTextureBindings()
    {
        for (auto& tb : _textureBindings) {
            tb.clear();
        }
        setResourceDirty();
    }

    /**
     * @brief Get GPU image-view handle with fallback (white texture)
     */
    [[nodiscard]] ImageViewHandle getImageViewHandle(EResource type) const
    {
        return _textureBindings[static_cast<size_t>(type)].getImageViewHandle();
    }

    /**
     * @brief Get GPU sampler handle with fallback (default sampler)
     */
    [[nodiscard]] SamplerHandle getSamplerHandle(EResource type) const
    {
        return _textureBindings[static_cast<size_t>(type)].getSamplerHandle();
    }

    // ========================================
    // Virtual Interface Implementation
    // ========================================

    int getTextureSlotEnum(const std::string& name) const override
    {
        if (name == "baseColor0") return BaseColor0;
        if (name == "baseColor1") return BaseColor1;
        return -1;
    }

    bool resolveTextures() override { return true; /* Needs sampler, use overload */ }

    bool applyFamilyParams(const void* params, type_index_t paramsType) override;
};

} // namespace ya



YA_REFLECT_BEGIN_EXTERNAL(ya::UnlitMaterial::TextureParam)
YA_REFLECT_FIELD(bEnable)
YA_REFLECT_FIELD(uvTransform)
YA_REFLECT_END_EXTERNAL()

YA_REFLECT_BEGIN_EXTERNAL(ya::UnlitMaterial::ParamUBO)
YA_REFLECT_FIELD(baseColor0, .color())
YA_REFLECT_FIELD(baseColor1, .color())
YA_REFLECT_FIELD(mixValue, .manipulate(0.0f, 1.0f))
YA_REFLECT_FIELD(textures)
YA_REFLECT_END_EXTERNAL()
