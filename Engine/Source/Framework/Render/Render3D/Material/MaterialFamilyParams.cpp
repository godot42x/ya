#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"

#include "Core/Math/Math.h"
#include "Core/TypeIndex.h"
#include "Render/Resources/TextureSlotBinding.h"
#include "Resource/Core/Material/MaterialFamilies.h"

namespace ya
{

namespace
{

void applyPBRTexture(PBRMaterial& material, PBRMaterial::EResource resource, const TextureSlot& slot, bool bNormal)
{
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot);
        return;
    }
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParams(resource);
        return;
    }
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(bNormal) : failedSlotFallback());
    material.setTextureParam(resource, slot);
}

void applyPhongTexture(PhongMaterial& material, PhongMaterial::EResource resource, const TextureSlot& slot)
{
    const glm::mat3 uv = FMath::build_transform_mat3(slot.uvOffset, slot.uvRotation, slot.uvScale);
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot.isEnabledEffective(), uv);
        return;
    }
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParam(resource);
        return;
    }
    const bool bNormal = resource == PhongMaterial::NormalTexture;
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(bNormal) : failedSlotFallback());
    material.setTextureParam(resource, slot.isEnabledEffective(), uv);
}

void applyUnlitTexture(UnlitMaterial& material, UnlitMaterial::EResource resource, const TextureSlot& slot)
{
    const glm::mat3 uv = FMath::build_transform_mat3(slot.uvOffset, slot.uvRotation, slot.uvScale);
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot.isEnabledEffective(), uv);
        return;
    }
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParam(resource);
        return;
    }
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(false) : failedSlotFallback());
    material.setTextureParam(resource, slot.isEnabledEffective(), uv);
}

} // namespace

bool PBRMaterial::applyFamilyParams(const void* params, type_index_t paramsType)
{
    if (paramsType != type_index_v<FPBRFamilyParams>) {
        return false;
    }
    const auto& values = *static_cast<const FPBRFamilyParams*>(params);
    _params.albedo         = values.albedo;
    _params.metallic       = values.metallic;
    _params.roughness      = values.roughness;
    _params.ao             = values.ao;
    _params.emissiveFactor = values.emissiveFactor;
    _params.alphaCutoff    = values.alphaCutoff;
    _params.alphaMode      = values.alphaMode == "MASK" ? 1 : (values.alphaMode == "BLEND" ? 2 : 0);
    applyPBRTexture(*this, PBRMaterial::AlbedoTexture, values.albedoSlot, false);
    applyPBRTexture(*this, PBRMaterial::NormalTexture, values.normalSlot, true);
    applyPBRTexture(*this, PBRMaterial::MetallicTexture, values.metallicSlot, false);
    applyPBRTexture(*this, PBRMaterial::RoughnessTexture, values.roughnessSlot, false);
    applyPBRTexture(*this, PBRMaterial::MetallicRoughnessTexture, values.metallicRoughnessSlot, false);
    applyPBRTexture(*this, PBRMaterial::AOTexture, values.aoSlot, false);
    applyPBRTexture(*this, PBRMaterial::EmissiveTexture, values.emissiveSlot, false);
    setParamDirty();
    return true;
}

bool PhongMaterial::applyFamilyParams(const void* params, type_index_t paramsType)
{
    if (paramsType != type_index_v<FPhongFamilyParams>) {
        return false;
    }
    const auto& values = *static_cast<const FPhongFamilyParams*>(params);
    _params.ambient   = values.ambient;
    _params.diffuse   = values.diffuse;
    _params.specular  = values.specular;
    _params.shininess = values.shininess;
    applyPhongTexture(*this, PhongMaterial::DiffuseTexture, values.diffuseSlot);
    applyPhongTexture(*this, PhongMaterial::SpecularTexture, values.specularSlot);
    applyPhongTexture(*this, PhongMaterial::ReflectionTexture, values.reflectionSlot);
    applyPhongTexture(*this, PhongMaterial::NormalTexture, values.normalSlot);
    setParamDirty();
    return true;
}

bool UnlitMaterial::applyFamilyParams(const void* params, type_index_t paramsType)
{
    if (paramsType != type_index_v<FUnlitFamilyParams>) {
        return false;
    }
    const auto& values = *static_cast<const FUnlitFamilyParams*>(params);
    _params.baseColor0 = values.baseColor0;
    _params.baseColor1 = values.baseColor1;
    _params.mixValue   = values.mixValue;
    applyUnlitTexture(*this, UnlitMaterial::BaseColor0, values.baseColor0Slot);
    applyUnlitTexture(*this, UnlitMaterial::BaseColor1, values.baseColor1Slot);
    setParamDirty();
    return true;
}

} // namespace ya
