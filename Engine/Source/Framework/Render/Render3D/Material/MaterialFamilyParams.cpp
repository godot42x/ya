#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"

#include "Core/Log.h"
#include "Core/Math/Math.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/TypeIndex.h"
#include "Render/Resources/TextureSlotBinding.h"
#include "Resource/Core/Material/MaterialFamilies.h"

#include <string>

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

bool PBRMaterial::applyReflectedParams(ParamUBO& dst, const FPBRFamilyParams& values)
{
    static const Class* sourceClass = []()
    {
        reflection::ensureRegistryReady();
        return ClassRegistry::instance().getClass(type_index_v<FPBRFamilyParams>);
    }();
    static const Class* paramClass = []()
    {
        reflection::ensureRegistryReady();
        return ClassRegistry::instance().getClass(type_index_v<ParamUBO>);
    }();
    if (sourceClass == nullptr || paramClass == nullptr) {
        YA_CORE_ERROR("PBR material: FPBRFamilyParams or ParamUBO is not registered");
        return false;
    }

    // Write into a copy so a rejected field leaves the previous UBO untouched.
    ParamUBO next = dst;
    for (const std::string& name : paramClass->propertyOrder()) {
        const Property& targetProperty = paramClass->properties().at(name);
        const Property* sourceProperty = sourceClass->findPropertyRecursive(name);
        if (sourceProperty == nullptr) {
            YA_CORE_ERROR("PBR material: parameter '{}' has no matching field in FPBRFamilyParams", name);
            return false;
        }
        nlohmann::json value = ReflectionSerializer::serializeProperty(&values, *sourceProperty);
        if (value.is_string()) {
            // Enum spellings live in EnumRegistry; an unknown name must fail
            // instead of reaching the serializer's silent warn-and-return path.
            const Enum* enumInfo = EnumRegistry::instance().getEnum(targetProperty.typeIndex);
            if (enumInfo == nullptr) {
                YA_CORE_ERROR("PBR material: parameter '{}' has a string value but is not a reflected enum", name);
                return false;
            }
            const std::string text = value.get<std::string>();
            if (!enumInfo->hasName(text)) {
                YA_CORE_ERROR("PBR material: parameter '{}' has unknown enum name '{}'", name, text);
                return false;
            }
            value = enumInfo->getValue(text);
        }
        ReflectionSerializer::deserializeProperty(targetProperty, &next, value);
    }
    dst = next;
    return true;
}

bool PBRMaterial::applyFamilyParams(const void* params, type_index_t paramsType)
{
    if (paramsType != type_index_v<FPBRFamilyParams>) {
        return false;
    }
    const auto& values = *static_cast<const FPBRFamilyParams*>(params);
    if (!applyReflectedParams(_params, values)) {
        return false;
    }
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
