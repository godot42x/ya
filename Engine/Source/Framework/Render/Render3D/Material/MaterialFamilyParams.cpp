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

#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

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

/// Writes one parameter-table row into the UBO image at the row's byte offset.
/// The value comes from the document struct through the reflection serializer,
/// so a field added to the shader struct and to FPBRFamilyParams needs no new
/// hand-written assignment here. Enum rows arrive as their document spelling and
/// go through the generated name<->value table; an unknown spelling fails
/// instead of silently becoming OPAQUE.
bool writePBRParamRow(void* base, const material_types::FParamDesc& row, const nlohmann::json& value, std::string& error)
{
    auto* dest = static_cast<std::byte*>(base) + row.offset;
    switch (row.kind) {
        case material_types::EParamKind::Float: {
            const auto number = value.get<float>();
            std::memcpy(dest, &number, sizeof(number));
            return true;
        }
        case material_types::EParamKind::Int: {
            int32_t number = 0;
            if (value.is_string()) {
                const auto parsed = slang_types::DeferredRender::GBufferPass_PBR::parseAlphaMode(value.get<std::string>());
                if (!parsed.has_value()) {
                    error = "parameter '" + std::string(row.name) + "' has unknown enum name '" + value.get<std::string>() + "'";
                    return false;
                }
                number = *parsed;
            }
            else {
                number = value.get<int32_t>();
            }
            std::memcpy(dest, &number, sizeof(number));
            return true;
        }
        case material_types::EParamKind::Bool: {
            const uint32_t number = value.get<bool>() ? 1u : 0u;
            std::memcpy(dest, &number, sizeof(number));
            return true;
        }
        case material_types::EParamKind::Vec2:
        case material_types::EParamKind::Vec3:
        case material_types::EParamKind::Vec4: {
            const size_t components = row.kind == material_types::EParamKind::Vec2 ? 2
                                    : row.kind == material_types::EParamKind::Vec3 ? 3
                                                                                   : 4;
            if (!value.is_array() || value.size() != components) {
                error = "parameter '" + std::string(row.name) + "' is not a " + std::to_string(components) + "-component vector";
                return false;
            }
            float elements[4] = {};
            for (size_t index = 0; index < components; ++index) {
                elements[index] = value.at(index).get<float>();
            }
            std::memcpy(dest, elements, row.size);
            return true;
        }
        case material_types::EParamKind::Mat4: {
            if (!value.is_array() || value.size() != 4) {
                error = "parameter '" + std::string(row.name) + "' is not a 4x4 matrix";
                return false;
            }
            float elements[16] = {};
            for (size_t column = 0; column < 4; ++column) {
                for (size_t rowIndex = 0; rowIndex < 4; ++rowIndex) {
                    elements[column * 4 + rowIndex] = value.at(column).at(rowIndex).get<float>();
                }
            }
            std::memcpy(dest, elements, row.size);
            return true;
        }
        case material_types::EParamKind::Other:
        default:
            error = "parameter '" + std::string(row.name) + "' has an unsupported kind";
            return false;
    }
}

} // namespace

bool PBRMaterial::applyParamTable(ParamUBO& dst, const FPBRFamilyParams& values)
{
    const Class* sourceClass = ClassRegistry::instance().getClass(type_index_v<FPBRFamilyParams>);
    if (sourceClass == nullptr) {
        YA_CORE_ERROR("PBR material: FPBRFamilyParams is not registered");
        return false;
    }

    // Write into a copy so a rejected row leaves the previous UBO untouched.
    ParamUBO next = dst;
    for (const auto& row : material_types::kParamsOf<ParamUBO>) {
        const Property* property = sourceClass->findPropertyRecursive(std::string(row.name));
        if (property == nullptr) {
            YA_CORE_ERROR("PBR material: parameter '{}' has no matching field in FPBRFamilyParams", row.name);
            return false;
        }
        const nlohmann::json value = ReflectionSerializer::serializeProperty(&values, *property);
        std::string          error;
        if (!writePBRParamRow(&next, row, value, error)) {
            YA_CORE_ERROR("PBR material: {}", error);
            return false;
        }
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
    if (!applyParamTable(_params, values)) {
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
