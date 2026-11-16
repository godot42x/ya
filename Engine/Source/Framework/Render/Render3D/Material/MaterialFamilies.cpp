#include "Render3D/Material/MaterialFamilies.h"

#include "Core/Math/Math.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Render/Resources/TextureSlotBinding.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <utility>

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
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(bNormal)
                                                                     : failedSlotFallback());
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
    material.setTextureBinding(resource, slot.textureRef.isLoading()
                                           ? loadingSlotFallback(resource == PhongMaterial::NormalTexture)
                                           : failedSlotFallback());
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
    material.setTextureBinding(resource, slot.textureRef.isLoading() ? loadingSlotFallback(false)
                                                                     : failedSlotFallback());
    material.setTextureParam(resource, slot.isEnabledEffective(), uv);
}

void applyPBRParams(PBRMaterial& material, const FPBRFamilyParams& values)
{
    material.getParamsMut().albedo    = values.albedo;
    material.getParamsMut().metallic  = values.metallic;
    material.getParamsMut().roughness = values.roughness;
    material.getParamsMut().ao             = values.ao;
    material.getParamsMut().emissiveFactor = values.emissiveFactor;
    material.getParamsMut().alphaCutoff    = values.alphaCutoff;
    material.getParamsMut().alphaMode      = values.alphaMode == "MASK"
                                                  ? 1
                                                  : (values.alphaMode == "BLEND" ? 2 : 0);
    applyPBRTexture(material, PBRMaterial::AlbedoTexture, values.albedoSlot, false);
    applyPBRTexture(material, PBRMaterial::NormalTexture, values.normalSlot, true);
    applyPBRTexture(material, PBRMaterial::MetallicTexture, values.metallicSlot, false);
    applyPBRTexture(material, PBRMaterial::RoughnessTexture, values.roughnessSlot, false);
    applyPBRTexture(material, PBRMaterial::MetallicRoughnessTexture, values.metallicRoughnessSlot, false);
    applyPBRTexture(material, PBRMaterial::AOTexture, values.aoSlot, false);
    applyPBRTexture(material, PBRMaterial::EmissiveTexture, values.emissiveSlot, false);
    material.setParamDirty();
}

void applyPhongParams(PhongMaterial& material, const FPhongFamilyParams& values)
{
    material.getParamsMut().ambient   = values.ambient;
    material.getParamsMut().diffuse   = values.diffuse;
    material.getParamsMut().specular  = values.specular;
    material.getParamsMut().shininess = values.shininess;
    applyPhongTexture(material, PhongMaterial::DiffuseTexture, values.diffuseSlot);
    applyPhongTexture(material, PhongMaterial::SpecularTexture, values.specularSlot);
    applyPhongTexture(material, PhongMaterial::ReflectionTexture, values.reflectionSlot);
    applyPhongTexture(material, PhongMaterial::NormalTexture, values.normalSlot);
    material.setParamDirty();
}

void applyUnlitParams(UnlitMaterial& material, const FUnlitFamilyParams& values)
{
    material.getParamsMut().baseColor0 = values.baseColor0;
    material.getParamsMut().baseColor1 = values.baseColor1;
    material.getParamsMut().mixValue   = values.mixValue;
    applyUnlitTexture(material, UnlitMaterial::BaseColor0, values.baseColor0Slot);
    applyUnlitTexture(material, UnlitMaterial::BaseColor1, values.baseColor1Slot);
    material.setParamDirty();
}

Material* encodePBR(const void* params, const std::string& label)
{
    auto* material = MaterialFactory::get()->createMaterial<PBRMaterial>(label);
    if (material == nullptr) {
        return nullptr;
    }
    applyPBRParams(*material, *static_cast<const FPBRFamilyParams*>(params));
    return material;
}

Material* encodePhong(const void* params, const std::string& label)
{
    auto* material = MaterialFactory::get()->createMaterial<PhongMaterial>(label);
    if (material == nullptr) {
        return nullptr;
    }
    applyPhongParams(*material, *static_cast<const FPhongFamilyParams*>(params));
    return material;
}

Material* encodeUnlit(const void* params, const std::string& label)
{
    auto* material = MaterialFactory::get()->createMaterial<UnlitMaterial>(label);
    if (material == nullptr) {
        return nullptr;
    }
    applyUnlitParams(*material, *static_cast<const FUnlitFamilyParams*>(params));
    return material;
}

bool updatePBR(const void* params, Material* material)
{
    auto* target = dynamic_cast<PBRMaterial*>(material);
    if (target == nullptr) {
        return false;
    }
    applyPBRParams(*target, *static_cast<const FPBRFamilyParams*>(params));
    return true;
}

bool updatePhong(const void* params, Material* material)
{
    auto* target = dynamic_cast<PhongMaterial*>(material);
    if (target == nullptr) {
        return false;
    }
    applyPhongParams(*target, *static_cast<const FPhongFamilyParams*>(params));
    return true;
}

bool updateUnlit(const void* params, Material* material)
{
    auto* target = dynamic_cast<UnlitMaterial*>(material);
    if (target == nullptr) {
        return false;
    }
    applyUnlitParams(*target, *static_cast<const FUnlitFamilyParams*>(params));
    return true;
}

} // namespace

FMaterialFamilyEncoderRegistry& FMaterialFamilyEncoderRegistry::instance()
{
    static FMaterialFamilyEncoderRegistry registry;
    return registry;
}

void FMaterialFamilyEncoderRegistry::registerEncoder(std::string family, FnMaterialFamilyEncoder encoder,
                                                     FnMaterialFamilyUpdater updater)
{
    if (family.empty() || !encoder) {
        return;
    }
    for (Entry& entry : _encoders) {
        if (entry.family == family) {
            entry.encoder = std::move(encoder);
            entry.updater = std::move(updater);
            return;
        }
    }
    _encoders.push_back(Entry{std::move(family), std::move(encoder), std::move(updater)});
}

const FnMaterialFamilyEncoder* FMaterialFamilyEncoderRegistry::find(std::string_view family) const
{
    for (const Entry& entry : _encoders) {
        if (entry.family == family) {
            return &entry.encoder;
        }
    }
    return nullptr;
}

const FnMaterialFamilyUpdater* FMaterialFamilyEncoderRegistry::findUpdater(std::string_view family) const
{
    for (const Entry& entry : _encoders) {
        if (entry.family == family) {
            return &entry.updater;
        }
    }
    return nullptr;
}

void registerBuiltinMaterialFamilyEncoders()
{
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;

    registerBuiltinMaterialFamilies();

    auto& encoders = FMaterialFamilyEncoderRegistry::instance();
    encoders.registerEncoder("pbr", &encodePBR, &updatePBR);
    encoders.registerEncoder("phong", &encodePhong, &updatePhong);
    encoders.registerEncoder("unlit", &encodeUnlit, &updateUnlit);
}

namespace
{

struct BuiltinMaterialFamilyRegistration
{
    BuiltinMaterialFamilyRegistration()
    {
        reflection::deferStaticInit([] { registerBuiltinMaterialFamilyEncoders(); });
    }
};

const BuiltinMaterialFamilyRegistration g_builtinMaterialFamilyRegistration;

} // namespace

} // namespace ya
