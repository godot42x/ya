#pragma once

#include "Core/Api.h"
#include "Core/Common/TextureSlot.h"
#include "Core/Reflection/Reflection.h"

#include <glm/glm.hpp>

namespace ya
{

/// Reflected authoring params for the built-in families. These live in
/// Resource/Core because .ya.material.json parsing (including `ya asset check`)
/// must know the schema without linking Render3D. GPU encoders stay in Render3D.
struct YA_RESOURCE_CORE_API FPBRFamilyParams
{
    YA_REFLECT_BEGIN_NAMED(FPBRFamilyParams, "MaterialFamily::pbr")
    YA_REFLECT_FIELD(albedo, .color())
    YA_REFLECT_FIELD(metallic, .manipulate(0.0f, 1.0f))
    YA_REFLECT_FIELD(roughness, .manipulate(0.0f, 1.0f))
    YA_REFLECT_FIELD(ao, .manipulate(0.0f, 1.0f))
    YA_REFLECT_FIELD(albedoSlot)
    YA_REFLECT_FIELD(normalSlot)
    YA_REFLECT_FIELD(metallicSlot)
    YA_REFLECT_FIELD(roughnessSlot)
    YA_REFLECT_FIELD(aoSlot)
    YA_REFLECT_END()

    glm::vec3 albedo{1.0f};
    float     metallic{0.0f};
    float     roughness{0.5f};
    float     ao{1.0f};

    TextureSlot albedoSlot;
    TextureSlot normalSlot;
    TextureSlot metallicSlot;
    TextureSlot roughnessSlot;
    TextureSlot aoSlot;
};

struct YA_RESOURCE_CORE_API FPhongFamilyParams
{
    YA_REFLECT_BEGIN_NAMED(FPhongFamilyParams, "MaterialFamily::phong")
    YA_REFLECT_FIELD(ambient, .color())
    YA_REFLECT_FIELD(diffuse, .color())
    YA_REFLECT_FIELD(specular, .color())
    YA_REFLECT_FIELD(shininess)
    YA_REFLECT_FIELD(diffuseSlot)
    YA_REFLECT_FIELD(specularSlot)
    YA_REFLECT_FIELD(reflectionSlot)
    YA_REFLECT_FIELD(normalSlot)
    YA_REFLECT_END()

    glm::vec3 ambient{1.0f};
    glm::vec3 diffuse{1.0f};
    glm::vec3 specular{1.0f};
    float     shininess{32.0f};

    TextureSlot diffuseSlot;
    TextureSlot specularSlot;
    TextureSlot reflectionSlot;
    TextureSlot normalSlot;
};

struct YA_RESOURCE_CORE_API FUnlitFamilyParams
{
    YA_REFLECT_BEGIN_NAMED(FUnlitFamilyParams, "MaterialFamily::unlit")
    YA_REFLECT_FIELD(baseColor0, .color())
    YA_REFLECT_FIELD(baseColor1, .color())
    YA_REFLECT_FIELD(mixValue, .manipulate(0.0f, 1.0f))
    YA_REFLECT_FIELD(baseColor0Slot)
    YA_REFLECT_FIELD(baseColor1Slot)
    YA_REFLECT_END()

    glm::vec3 baseColor0{1.0f};
    glm::vec3 baseColor1{1.0f};
    float     mixValue{0.5f};

    TextureSlot baseColor0Slot;
    TextureSlot baseColor1Slot;
};

YA_RESOURCE_CORE_API void registerBuiltinMaterialFamilies();

} // namespace ya
