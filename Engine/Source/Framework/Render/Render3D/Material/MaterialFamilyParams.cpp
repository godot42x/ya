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

// TextureSlot::isReady() means "nothing to wait for", so it is true for a slot
// that has no path at all. hasPath() must be tested first: an untextured slot
// is not a bindable one, and letting it through binds the white fallback with
// bEnable still true (a white normal map becomes (1,1,1) after *2-1 and the
// TBN mix turns every face normal into a diagonal).

void applyPBRTexture(PBRMaterial& material, PBRMaterial::EResource resource, const TextureSlot& slot, bool bNormal)
{
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParams(resource);
        return;
    }
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot);
        return;
    }
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(bNormal) : failedSlotFallback());
    material.setTextureParam(resource, slot);
}

void applyPhongTexture(PhongMaterial& material, PhongMaterial::EResource resource, const TextureSlot& slot)
{
    const glm::mat3 uv = FMath::build_transform_mat3(slot.uvOffset, slot.uvRotation, slot.uvScale);
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParam(resource);
        return;
    }
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot.isEnabledEffective(), uv);
        return;
    }
    const bool bNormal = resource == PhongMaterial::NormalTexture;
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(bNormal) : failedSlotFallback());
    material.setTextureParam(resource, slot.isEnabledEffective(), uv);
}

void applyUnlitTexture(UnlitMaterial& material, UnlitMaterial::EResource resource, const TextureSlot& slot)
{
    const glm::mat3 uv = FMath::build_transform_mat3(slot.uvOffset, slot.uvRotation, slot.uvScale);
    if (!slot.hasPath()) {
        material.clearTextureBinding(resource);
        material.disableTextureParam(resource);
        return;
    }
    if (slot.isReady()) {
        material.setTextureBinding(resource, slotToTextureBinding(slot));
        material.setTextureParam(resource, slot.isEnabledEffective(), uv);
        return;
    }
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(false) : failedSlotFallback());
    material.setTextureParam(resource, slot.isEnabledEffective(), uv);
}

/// Copy every offset-writable field of the document params into the shader
/// block through reflection. Enum spellings are converted via the registry, so
/// an unknown name fails here instead of reaching the serializer's silent
/// warn-and-return path.
template <typename ParamT, typename ValuesT>
bool applyReflectedFields(ParamT& dst, const ValuesT& values, const char* what)
{
    static const Class* sourceClass = []()
    {
        reflection::ensureRegistryReady();
        return ClassRegistry::instance().getClass(type_index_v<ValuesT>);
    }();
    static const Class* paramClass = []()
    {
        reflection::ensureRegistryReady();
        return ClassRegistry::instance().getClass(type_index_v<ParamT>);
    }();
    if (sourceClass == nullptr || paramClass == nullptr) {
        YA_CORE_ERROR("{} material: family params or the shader block is not registered", what);
        return false;
    }

    // Write into a copy so a rejected field leaves the previous block untouched.
    ParamT next = dst;
    for (const std::string& name : paramClass->propertyOrder()) {
        const Property& targetProperty = paramClass->properties().at(name);
        const Property* sourceProperty = sourceClass->findPropertyRecursive(name);
        if (sourceProperty == nullptr) {
            // Texture arrays are applied by the per-family texture helpers below,
            // not by this parameter copy: the authoring struct names the slots
            // (albedoSlot, diffuseSlot, baseColor0Slot, ...), never "textures".
            // Without this the whole material would be rejected and fall back to
            // the default one.
            if (name == "textures") {
                continue;
            }
            YA_CORE_ERROR("{} material: parameter '{}' has no matching field in the family params", what, name);
            return false;
        }
        nlohmann::json value = ReflectionSerializer::serializeProperty(&values, *sourceProperty);
        if (value.is_string()) {
            const Enum* enumInfo = EnumRegistry::instance().getEnum(targetProperty.typeIndex);
            if (enumInfo == nullptr) {
                YA_CORE_ERROR("{} material: parameter '{}' has a string value but is not a reflected enum", what, name);
                return false;
            }
            const std::string text = value.get<std::string>();
            if (!enumInfo->hasName(text)) {
                YA_CORE_ERROR("{} material: parameter '{}' has unknown enum name '{}'", what, name, text);
                return false;
            }
            value = enumInfo->getValue(text);
        }
        ReflectionSerializer::deserializeProperty(targetProperty, &next, value);
    }
    dst = next;
    return true;
}

} // namespace

bool PBRMaterial::applyReflectedParams(ParamUBO& dst, const FPBRFamilyParams& values)
{
    return applyReflectedFields(dst, values, "PBR");
}

bool PhongMaterial::applyReflectedParams(ParamUBO& dst, const FPhongFamilyParams& values)
{
    return applyReflectedFields(dst, values, "Phong");
}

bool UnlitMaterial::applyReflectedParams(ParamUBO& dst, const FUnlitFamilyParams& values)
{
    return applyReflectedFields(dst, values, "Unlit");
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
    setDoubleSided(values.doubleSided);
    setSurfaceAlphaMode(surfaceAlphaModeFromValue(static_cast<int32_t>(_params.alphaMode)));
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
    if (!applyReflectedParams(_params, values)) {
        return false;
    }
    setDoubleSided(values.doubleSided);
    setSurfaceAlphaMode(surfaceAlphaModeFromValue(static_cast<int32_t>(_params.alphaMode)));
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
    if (!applyReflectedParams(_params, values)) {
        return false;
    }
    setDoubleSided(values.doubleSided);
    setSurfaceAlphaMode(surfaceAlphaModeFromValue(static_cast<int32_t>(_params.alphaMode)));
    applyUnlitTexture(*this, UnlitMaterial::BaseColor0, values.baseColor0Slot);
    applyUnlitTexture(*this, UnlitMaterial::BaseColor1, values.baseColor1Slot);
    setParamDirty();
    return true;
}

} // namespace ya
