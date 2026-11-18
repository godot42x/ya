#include "AssimpImportInternal.h"

#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Import/ModelProductHelpers.h"

#include <assimp/material.h>
#include <assimp/scene.h>
#include <stb_image.h>

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ya::assimp_import
{
namespace fs = std::filesystem;

namespace
{

std::string assimpExternalUriHint(const std::string& sourceSpelling, const std::string& uri)
{
    const size_t scheme = sourceSpelling.find("://");
    if (scheme == std::string::npos) {
        return uri;
    }
    const std::string prefix = sourceSpelling.substr(0, scheme + 3);
    const std::string dir    = std::string(fs::path(sourceSpelling.substr(scheme + 3)).parent_path().generic_string());
    std::string       base   = prefix + dir;
    if (base.empty() || base.back() != '/') {
        base.push_back('/');
    }
    return base + uri;
}

struct TextureResolveState
{
    AssimpImportState&         import;
    std::map<int, AssetId>     embeddedImageIds;
    std::map<int, std::string> embeddedImageHints;
    std::set<std::string>      externalInputs;
};

bool resolveTexture(TextureResolveState& textures, const aiMaterial* material, aiTextureType type, AssetId& outId,
                    std::string& outHint, std::string& error);

bool enableTextureSlot(TextureResolveState& textures, const aiMaterial* material, aiTextureType type,
                       TextureSlot& slot, std::string& error)
{
    AssetId     textureId;
    std::string textureHint;
    if (!resolveTexture(textures, material, type, textureId, textureHint, error)) {
        return false;
    }
    if (!textureId.isNil()) {
        slot.textureRef.setAssetId(textureId, textureHint);
        slot.bEnable = true;
    }
    return true;
}

bool resolveNormalTexture(TextureResolveState& textures, const aiMaterial* material, TextureSlot& slot,
                          std::string& error)
{
    AssetId     textureId;
    std::string textureHint;
    if (!resolveTexture(textures, material, aiTextureType_NORMALS, textureId, textureHint, error)) {
        return false;
    }
    if (textureId.isNil()) {
        // MTL map_Bump lands on HEIGHT; treat it as the normal map.
        if (!resolveTexture(textures, material, aiTextureType_HEIGHT, textureId, textureHint, error)) {
            return false;
        }
    }
    if (!textureId.isNil()) {
        slot.textureRef.setAssetId(textureId, textureHint);
        slot.bEnable = true;
    }
    return true;
}

bool resolveEmbeddedTexture(TextureResolveState& textures, int textureIndex, const std::string& texturePath,
                            AssetId& outId, std::string& outHint, std::string& error)
{
    AssimpImportState& state = textures.import;
    if (textureIndex < 0 || textureIndex >= static_cast<int>(state.scene.mNumTextures)) {
        error = "embedded texture index out of range '" + texturePath + "'";
        return false;
    }
    const auto cached = textures.embeddedImageIds.find(textureIndex);
    if (cached != textures.embeddedImageIds.end()) {
        outId   = cached->second;
        outHint = textures.embeddedImageHints[textureIndex];
        return true;
    }
    const aiTexture* texture = state.scene.mTextures[textureIndex];
    if (texture == nullptr || texture->mHeight != 0) {
        error = "raw ARGB embedded textures are not supported";
        return false;
    }
    std::vector<unsigned char> bytes;
    const unsigned char*       data = reinterpret_cast<const unsigned char*>(texture->pcData);
    bytes.assign(data, data + texture->mWidth);
    const std::string mime  = model_products::imageMimeFromBytes(bytes);
    int               width = 0, height = 0, channels = 0;
    if (mime.empty() ||
        stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) == 0 ||
        width <= 0 || height <= 0) {
        error = "embedded texture does not decode";
        return false;
    }
    const std::string label = state.labels.make("Texture", texture->mFilename.C_Str(), textureIndex);
    const AssetId     id    = state.context.claimSubasset(label);
    const std::string file  = id.toString() + (mime == "image/png" ? ".png" : ".jpg");
    if (!state.context.writeProduct(
            file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), error)) {
        return false;
    }
    if (!state.context.addProduct(
            id, {.label = label, .kind = "Texture", .format = "image-v1", .file = file, .entry = 0}, error)) {
        return false;
    }
    textures.embeddedImageIds[textureIndex]   = id;
    textures.embeddedImageHints[textureIndex] = subassetHint(state.context, label);
    outId                                     = id;
    outHint                                   = textures.embeddedImageHints[textureIndex];
    return true;
}

bool resolveExternalTexture(TextureResolveState& textures, const std::string& texturePath, AssetId& outId,
                            std::string& outHint, std::string& error)
{
    AssimpImportState& state    = textures.import;
    const fs::path     resolved = (fs::path(state.source).parent_path() / fs::path(texturePath)).lexically_normal();
    fs::path           boundary;
    if (auto* vfs = VirtualFileSystem::get()) {
        const std::string spelling = vfs->toVfsPath(state.source);
        const size_t      scheme   = spelling.find("://");
        if (scheme != std::string::npos) {
            if (const FMountPoint* mount = vfs->getMountPoint(std::string_view(spelling).substr(0, scheme))) {
                boundary = mount->root;
            }
        }
    }
    if (boundary.empty()) {
        boundary = fs::path(state.source).parent_path();
    }
    const fs::path relative = resolved.lexically_relative(boundary.lexically_normal());
    if (relative.empty() || *relative.begin() == "..") {
        error = "external texture '" + texturePath + "' escapes the source mount";
        return false;
    }
    AssetId textureUuid;
    if (state.context.registry != nullptr) {
        if (const AssetRecord* record = state.context.registry->findByPath(resolved.string())) {
            textureUuid = record->uuid;
        }
    }
    if (textureUuid.isNil()) {
        textureUuid = AssetMeta::loadFromFile(AssetMeta::metaPathFor(resolved.string())).uuid;
    }
    if (textureUuid.isNil()) {
        error = "external texture '" + texturePath + "' has no sidecar identity";
        return false;
    }
    state.context.externalUris[texturePath] = textureUuid.toString();
    if (textures.externalInputs.insert(resolved.string()).second) {
        if (!state.context.addInput(resolved, assimpExternalUriHint(state.context.sourceSpelling, texturePath), error)) {
            return false;
        }
    }
    outId   = textureUuid;
    outHint = assimpExternalUriHint(state.context.sourceSpelling, texturePath);
    return true;
}

bool resolveTexture(TextureResolveState& textures, const aiMaterial* material, aiTextureType type, AssetId& outId,
                    std::string& outHint, std::string& error)
{
    outId = AssetId{};
    outHint.clear();
    if (material == nullptr || material->GetTextureCount(type) == 0) {
        return true;
    }
    aiString rawPath;
    if (material->GetTexture(type, 0, &rawPath) != AI_SUCCESS) {
        return true;
    }
    const std::string texturePath = rawPath.C_Str();
    if (texturePath.empty()) {
        return true;
    }

    if (texturePath.front() == '*') {
        int textureIndex = 0;
        try {
            textureIndex = std::stoi(texturePath.substr(1));
        }
        catch (...) {
            error = "malformed embedded texture reference '" + texturePath + "'";
            return false;
        }
        return resolveEmbeddedTexture(textures, textureIndex, texturePath, outId, outHint, error);
    }
    return resolveExternalTexture(textures, texturePath, outId, outHint, error);
}

bool writePhongMaterial(TextureResolveState& textures, const aiMaterial* material, FMaterialDocument& document,
                        std::string& error)
{
    auto* params = document.material.paramsAs<FPhongFamilyParams>();
    if (params == nullptr) {
        error = "material family 'phong' has no phong parameters";
        return false;
    }
    aiColor4D ambient;
    aiColor4D diffuse;
    aiColor4D specular;
    float     shininess = 32.0f;
    if (material != nullptr) {
        if (material->Get(AI_MATKEY_COLOR_AMBIENT, ambient) == AI_SUCCESS) {
            params->ambient = glm::vec3(ambient.r, ambient.g, ambient.b);
        }
        if (material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
            params->diffuse = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
        }
        if (material->Get(AI_MATKEY_COLOR_SPECULAR, specular) == AI_SUCCESS) {
            params->specular = glm::vec3(specular.r, specular.g, specular.b);
        }
        if (material->Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS) {
            params->shininess = shininess;
        }
    }
    if (!enableTextureSlot(textures, material, aiTextureType_DIFFUSE, params->diffuseSlot, error)) {
        return false;
    }
    if (!enableTextureSlot(textures, material, aiTextureType_SPECULAR, params->specularSlot, error)) {
        return false;
    }
    if (!enableTextureSlot(textures, material, aiTextureType_REFLECTION, params->reflectionSlot, error)) {
        return false;
    }
    return resolveNormalTexture(textures, material, params->normalSlot, error);
}

bool writePbrMaterial(TextureResolveState& textures, const aiMaterial* material, FMaterialDocument& document,
                      std::string& error)
{
    auto* params = document.material.paramsAs<FPBRFamilyParams>();
    if (params == nullptr) {
        return false;
    }
    float metallic  = 0.0f;
    float roughness = 0.5f;
    if (material != nullptr) {
        aiColor4D diffuse;
        if (material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
            params->albedo = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
        }
        float value = 0.0f;
        if (material->Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS) {
            metallic = value;
        }
        if (material->Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS) {
            roughness = value;
        }
    }
    params->metallic  = metallic;
    params->roughness = roughness;
    if (!enableTextureSlot(textures, material, aiTextureType_DIFFUSE, params->albedoSlot, error)) {
        return false;
    }
    if (!resolveNormalTexture(textures, material, params->normalSlot, error)) {
        return false;
    }
    return enableTextureSlot(textures, material, aiTextureType_EMISSIVE, params->emissiveSlot, error);
}

bool writeUnlitMaterial(TextureResolveState& textures, const aiMaterial* material, FMaterialDocument& document,
                        std::string& error)
{
    auto* params = document.material.paramsAs<FUnlitFamilyParams>();
    if (params == nullptr) {
        return false;
    }
    aiColor4D diffuse;
    if (material != nullptr && material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
        params->baseColor0 = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
    }
    return enableTextureSlot(textures, material, aiTextureType_DIFFUSE, params->baseColor0Slot, error);
}

} // namespace

bool writeMaterials(AssimpImportState& state, std::string& error)
{
    const aiScene& scene = state.scene;
    state.materialSlotIds.assign(scene.mNumMaterials, {});
    state.materialSlotHints.resize(scene.mNumMaterials);

    TextureResolveState textures{.import = state};

    const std::string family = state.context.settings.value("materialFamily", std::string(FPBRFamilyParams::familyName));
    for (uint32_t materialIndex = 0; materialIndex < scene.mNumMaterials; ++materialIndex) {
        const aiMaterial* material = scene.mMaterials[materialIndex];
        aiString          rawName;
        if (material != nullptr) {
            material->Get(AI_MATKEY_NAME, rawName);
        }
        const std::string label                = state.labels.make("Material", rawName.C_Str(), static_cast<int>(materialIndex));
        const AssetId     id                   = state.context.claimSubasset(label);
        state.materialSlotIds[materialIndex]   = state.context.effectiveMaterialUuid(label);
        state.materialSlotHints[materialIndex] = subassetHint(state.context, label);

        FMaterialDocument document;
        document.header.type    = "material";
        document.header.version = 1;
        document.header.uuid    = id;
        if (!document.material.setFamily(family, error)) {
            return false;
        }

        if (family == FPhongFamilyParams::familyName) {
            if (!writePhongMaterial(textures, material, document, error)) {
                return false;
            }
        }
        else if (document.material.paramsAs<FPBRFamilyParams>() != nullptr) {
            if (!writePbrMaterial(textures, material, document, error)) {
                return false;
            }
        }
        else if (document.material.paramsAs<FUnlitFamilyParams>() != nullptr) {
            if (!writeUnlitMaterial(textures, material, document, error)) {
                return false;
            }
        }
        else {
            error = "material family '" + family + "' has no importer";
            return false;
        }

        const nlohmann::json json = serializeMaterialDocumentJson(document);
        const std::string    file = id.toString() + ".ya.material.json";
        if (!state.context.writeProduct(file, json.dump(2) + "\n", error)) {
            return false;
        }
        if (!state.context.addProduct(
                id, {.label = label, .kind = "Material", .format = "material-v1", .file = file, .entry = 0}, error)) {
            return false;
        }
    }
    return true;
}

} // namespace ya::assimp_import
