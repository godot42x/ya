#include "Resource/Import/GltfAssetImporter.h"

#include "Core/Log.h"
#include "Core/Os/File.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/PathUtils.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene3D/TransformComponent.h"
#include "ECS/Systems/AnimatorComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/RenderComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ya
{
namespace fs = std::filesystem;
namespace
{

std::string sanitizeName(std::string name)
{
    for (char& ch : name) {
        if (ch == '/' || ch == '#' || ch == '~') {
            ch = '_';
        }
    }
    return name;
}

class FSubassetLabeler
{
  private:
    std::map<std::string, int> _counts;

  public:
    std::string make(const std::string& kind, std::string name, int index)
    {
        name = sanitizeName(std::move(name));
        if (name.empty()) {
            name = "~" + std::to_string(index);
        }
        const std::string base = kind + "/" + name;
        int&              count = _counts[base];
        ++count;
        return count == 1 ? base : base + "~" + std::to_string(count);
    }
};

std::string nodeId(const std::string& parent, const std::string& name)
{
    return parent.empty() ? name : parent + "/" + name;
}

const unsigned char* bufferViewBytes(const tinygltf::Model& model, int viewIndex, size_t& size)
{
    size = 0;
    if (viewIndex < 0 || viewIndex >= static_cast<int>(model.bufferViews.size())) return nullptr;
    const tinygltf::BufferView& view = model.bufferViews[static_cast<size_t>(viewIndex)];
    if (view.buffer < 0 || view.buffer >= static_cast<int>(model.buffers.size())) return nullptr;
    const tinygltf::Buffer& buffer = model.buffers[static_cast<size_t>(view.buffer)];
    if (view.byteOffset + view.byteLength > buffer.data.size()) return nullptr;
    size = view.byteLength;
    return buffer.data.data() + view.byteOffset;
}

bool decodeBase64(std::string_view text, std::vector<unsigned char>& out)
{
    static constexpr signed char table[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
    int  value = 0;
    int  bits  = -8;
    for (unsigned char ch : text) {
        if (ch == '=') break;
        const int decoded = table[ch];
        if (decoded < 0) return false;
        value = (value << 6) + decoded;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<unsigned char>((value >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return true;
}

bool imageBytes(const tinygltf::Model& model, const tinygltf::Image& image, std::vector<unsigned char>& out)
{
    if (!image.image.empty()) {
        out = image.image;
        return true;
    }
    if (image.bufferView >= 0) {
        size_t               size = 0;
        const unsigned char* data = bufferViewBytes(model, image.bufferView, size);
        if (data == nullptr) return false;
        out.assign(data, data + size);
        return true;
    }
    constexpr std::string_view prefix = "data:";
    if (image.uri.rfind(prefix, 0) == 0) {
        const size_t comma = image.uri.find(',');
        if (comma == std::string::npos) return false;
        const std::string_view header(image.uri.data(), comma);
        if (header.find(";base64") == std::string_view::npos) return false;
        return decodeBase64(std::string_view(image.uri).substr(comma + 1), out);
    }
    return false;
}

std::string imageMime(const std::vector<unsigned char>& bytes)
{
    if (bytes.size() >= 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
        return "image/png";
    }
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF) {
        return "image/jpeg";
    }
    return {};
}

std::string externalUriSpelling(const std::string& sourcePath, const std::string& uri)
{
    return (fs::path(sourcePath).parent_path() / fs::path(uri)).lexically_normal().generic_string();
}

/// Readable canonical spelling for an external URI: keep the source asset's
/// mount spelling instead of leaking the host path into product hints.
std::string externalUriHintSpelling(const std::string& sourceSpelling, const std::string& uri)
{
    const size_t scheme = sourceSpelling.find("://");
    if (scheme == std::string::npos) return uri;
    const std::string prefix = sourceSpelling.substr(0, scheme + 3);
    const std::string dir    = std::string(fs::path(sourceSpelling.substr(scheme + 3)).parent_path().generic_string());
    std::string       base   = prefix + dir;
    if (base.empty() || base.back() != '/') base.push_back('/');
    return base + uri;
}

} // namespace

std::string_view GltfAssetImporter::typeName() const { return "gltf"; }
uint32_t         GltfAssetImporter::version() const { return 1; }
type_index_t     GltfAssetImporter::settingsType() const { return type_index_v<FModelImportSettings>; }

bool GltfAssetImporter::import(FAssetImportContext& context, std::string& error) const
{
    reflection::ensureRegistryReady();
    const std::string source = context.asset.sourcePath;
    if (source.empty()) {
        error = "model source path is empty";
        return false;
    }

    tinygltf::TinyGLTF loader;
    tinygltf::Model    model;
    std::string        warn;
    // Images are validated and decoded by this importer, so TinyGLTF only has
    // to accept the embedded bytes without its own image loader.
    loader.SetImageLoader(
        [](tinygltf::Image* image, const int, std::string*, std::string*, int, int, const unsigned char* data,
           int size, void*) {
            if (image == nullptr || data == nullptr || size <= 0) return false;
            image->image.assign(data, data + size);
            return true;
        },
        nullptr);
    const std::string  extension = fs::path(source).extension().string();
    const bool loaded = extension == ".glb" || extension == ".GLB"
                            ? loader.LoadBinaryFromFile(&model, &error, &warn, source)
                            : loader.LoadASCIIFromFile(&model, &error, &warn, source);
    if (!loaded) {
        if (error.empty()) error = "TinyGLTF could not load '" + source + "'";
        return false;
    }
    if (!model.extensionsRequired.empty()) {
        error = "unsupported required extension '" + model.extensionsRequired.front() + "'";
        return false;
    }
    for (const tinygltf::Accessor& accessor : model.accessors) {
        if (accessor.sparse.isSparse) {
            error = "sparse accessors are not supported";
            return false;
        }
    }
    if (model.scenes.empty() || model.defaultScene < 0 ||
        model.defaultScene >= static_cast<int>(model.scenes.size())) {
        error = "model has no default scene";
        return false;
    }

    FSubassetLabeler labels;
    const auto       subassetHint = [&](std::string_view label) {
        return context.sourceSpelling + "#" + std::string(label);
    };
    auto             addInput = [&](const fs::path& path, const std::string& spelling) {
        return context.addInput(path, spelling, error);
    };
    if (!addInput(source, context.sourceSpelling)) return false;
    for (const tinygltf::Buffer& buffer : model.buffers) {
        if (buffer.uri.empty() || buffer.uri.rfind("data:", 0) == 0) continue;
        const fs::path bufferPath = fs::path(source).parent_path() / fs::path(buffer.uri);
        if (!addInput(bufferPath, bufferPath.generic_string())) return false;
    }

    std::vector<AssetId>     imageIds(model.images.size());
    std::vector<std::string> imageHints(model.images.size());
    for (size_t i = 0; i < model.images.size(); ++i) {
        const tinygltf::Image& image = model.images[i];
        std::vector<unsigned char> bytes;
        if (!imageBytes(model, image, bytes)) {
            if (image.uri.empty() || image.uri.rfind("data:", 0) == 0) {
                error = "embedded image has no bytes";
                return false;
            }
            const std::string path = externalUriSpelling(source, image.uri);
            const AssetMeta  meta = AssetMeta::loadFromFile(AssetMeta::metaPathFor(path));
            if (meta.uuid.isNil()) {
                error = "external image '" + image.uri + "' has no sidecar identity";
                return false;
            }
            context.externalUris[image.uri] = meta.uuid.toString();
            if (!addInput(path, path)) return false;
            imageIds[i]  = meta.uuid;
            imageHints[i] = externalUriHintSpelling(context.sourceSpelling, image.uri);
            continue;
        }
        const std::string mime = imageMime(bytes);
        if (mime.empty() || (!image.mimeType.empty() && image.mimeType != mime)) {
            error = "image mime does not match its bytes";
            return false;
        }
        int width = 0, height = 0, channels = 0;
        if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) == 0 ||
            width <= 0 || height <= 0) {
            error = "embedded image does not decode";
            return false;
        }
        const std::string label = labels.make("Texture", image.name, static_cast<int>(i));
        const AssetId     id    = context.claimSubasset(label);
        imageHints[i]           = subassetHint(label);
        const std::string file  = id.toString() + (mime == "image/png" ? ".png" : ".jpg");
        if (!context.writeProduct(file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
                                  error)) {
            return false;
        }
        if (!context.addProduct(id,
                                {.label = label, .kind = "Texture", .format = "image-v1", .file = file, .entry = 0},
                                error)) {
            return false;
        }
        imageIds[i] = id;
    }

    std::vector<AssetId>     textureIds(model.textures.size());
    std::vector<std::string> textureHints(model.textures.size());
    for (size_t i = 0; i < model.textures.size(); ++i) {
        const int sourceIndex = model.textures[i].source;
        if (sourceIndex >= 0 && sourceIndex < static_cast<int>(imageIds.size())) {
            textureIds[i]   = imageIds[static_cast<size_t>(sourceIndex)];
            textureHints[i] = imageHints[static_cast<size_t>(sourceIndex)];
        }
    }

    const auto textureSlot = [&](int textureIndex, TextureSlot& slot) {
        if (textureIndex < 0 || textureIndex >= static_cast<int>(textureIds.size())) return;
        const AssetId id = textureIds[static_cast<size_t>(textureIndex)];
        if (id.isNil()) return;
        slot.textureRef.setAssetId(id, textureHints[static_cast<size_t>(textureIndex)]);
        slot.bEnable = true;
    };

    std::vector<AssetId>     materialIds(model.materials.size());
    std::vector<std::string> materialHints(model.materials.size());
    for (size_t i = 0; i < model.materials.size(); ++i) {
        const tinygltf::Material& material = model.materials[i];
        const std::string label = labels.make("Material", material.name, static_cast<int>(i));
        const AssetId     id    = context.claimSubasset(label);
        materialIds[i]          = context.effectiveMaterialUuid(label);
        materialHints[i]        = subassetHint(label);

        FMaterialDocument document;
        document.header.type    = "material";
        document.header.version = 1;
        document.header.uuid    = id;
        if (!document.material.setFamily(context.settings.value("materialFamily", std::string("pbr")), error)) {
            return false;
        }
        if (auto* params = document.material.paramsAs<FPBRFamilyParams>()) {
            const auto& pbr = material.pbrMetallicRoughness;
            params->albedo    = glm::vec3(static_cast<float>(pbr.baseColorFactor[0]),
                                          static_cast<float>(pbr.baseColorFactor[1]),
                                          static_cast<float>(pbr.baseColorFactor[2]));
            params->metallic  = static_cast<float>(pbr.metallicFactor);
            params->roughness = static_cast<float>(pbr.roughnessFactor);
            textureSlot(pbr.baseColorTexture.index, params->albedoSlot);
            textureSlot(pbr.metallicRoughnessTexture.index, params->metallicRoughnessSlot);
            textureSlot(material.normalTexture.index, params->normalSlot);
            textureSlot(material.occlusionTexture.index, params->aoSlot);
            textureSlot(material.emissiveTexture.index, params->emissiveSlot);
            params->emissiveFactor = glm::vec3(static_cast<float>(material.emissiveFactor[0]),
                                               static_cast<float>(material.emissiveFactor[1]),
                                               static_cast<float>(material.emissiveFactor[2]));
            params->alphaMode    = material.alphaMode;
            params->alphaCutoff  = static_cast<float>(material.alphaCutoff);
            params->doubleSided = material.doubleSided;
        }
        const nlohmann::json json = serializeMaterialDocumentJson(document);
        const std::string    file = id.toString() + ".material.json";
        if (!context.writeProduct(file, json.dump(2) + "\n", error)) return false;
        if (!context.addProduct(id,
                                {.label = label, .kind = "Material", .format = "material-v1", .file = file, .entry = 0},
                                error)) {
            return false;
        }
    }

    std::vector<AssetId>     meshIds(model.meshes.size());
    std::vector<std::string> meshLabels(model.meshes.size());
    for (size_t i = 0; i < model.meshes.size(); ++i) {
        meshLabels[i] = labels.make("Mesh", model.meshes[i].name, static_cast<int>(i));
        meshIds[i]    = context.claimSubasset(meshLabels[i]);
    }
    std::vector<AssetId>     skinIds(model.skins.size());
    std::vector<std::string> skinLabels(model.skins.size());
    for (size_t i = 0; i < model.skins.size(); ++i) {
        skinLabels[i] = labels.make("Skin", model.skins[i].name, static_cast<int>(i));
        skinIds[i]    = context.claimSubasset(skinLabels[i]);
    }
    std::vector<AssetId>     animationIds(model.animations.size());
    std::vector<std::string> animationLabels(model.animations.size());
    for (size_t i = 0; i < model.animations.size(); ++i) {
        animationLabels[i] = labels.make("Animation", model.animations[i].name, static_cast<int>(i));
        animationIds[i]    = context.claimSubasset(animationLabels[i]);
    }

    tinygltf::Model stripped = model;
    stripped.materials.clear();
    stripped.textures.clear();
    stripped.images.clear();
    stripped.samplers.clear();
    for (tinygltf::Mesh& mesh : stripped.meshes) {
        for (tinygltf::Primitive& primitive : mesh.primitives) {
            primitive.material = -1;
        }
    }
    if (!loader.WriteGltfSceneToFile(&stripped, context.productPath("model.glb").string(), true, true, false, true)) {
        error = "failed to write normalized GLB";
        return false;
    }
    for (size_t i = 0; i < meshIds.size(); ++i) {
        if (!context.addProduct(meshIds[i],
                                {.label = meshLabels[i], .kind = "Mesh", .format = "glb-v1", .file = "model.glb",
                                 .entry = static_cast<int>(i)},
                                error)) {
            return false;
        }
    }
    for (size_t i = 0; i < skinIds.size(); ++i) {
        if (!context.addProduct(skinIds[i],
                                {.label = skinLabels[i], .kind = "Skin", .format = "glb-v1", .file = "model.glb",
                                 .entry = static_cast<int>(i)},
                                error)) {
            return false;
        }
    }
    for (size_t i = 0; i < animationIds.size(); ++i) {
        if (!context.addProduct(animationIds[i],
                                {.label = animationLabels[i], .kind = "Animation", .format = "glb-v1",
                                 .file = "model.glb", .entry = static_cast<int>(i)},
                                error)) {
            return false;
        }
    }

    FPrefabDocument prefab;
    prefab.header.type    = "prefab";
    prefab.header.version = 1;
    prefab.header.uuid    = context.claimSubasset("Prefab");
    std::map<int, std::string> nodeIds;
    const tinygltf::Scene&     scene = model.scenes[static_cast<size_t>(model.defaultScene)];
    std::function<void(int, const std::string&)> visit = [&](int nodeIndex, const std::string& parent) {
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(model.nodes.size())) return;
        const tinygltf::Node& node = model.nodes[static_cast<size_t>(nodeIndex)];
        std::string           name = sanitizeName(node.name);
        if (name.empty()) name = "~" + std::to_string(nodeIndex);
        const std::string id = nodeId(parent, name);
        nodeIds[nodeIndex]    = id;

        FPrefabNode out;
        out.id   = id;
        out.name = name;
        if (!parent.empty()) out.parent = parent;

        TransformComponent transform;
        if (node.matrix.size() == 16) {
            glm::mat4 matrix(1.0f);
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 4; ++row) {
                    matrix[column][row] = static_cast<float>(node.matrix[static_cast<size_t>(column * 4 + row)]);
                }
            }
            glm::vec3 skew;
            glm::vec4 perspective;
            glm::quat rotation;
            glm::decompose(matrix, transform._scale, rotation, transform._position, skew, perspective);
            transform._rotation = glm::degrees(glm::eulerAngles(rotation));
        }
        else {
            for (size_t i = 0; i < node.translation.size(); ++i) transform._position[i] = static_cast<float>(node.translation[i]);
            for (size_t i = 0; i < node.scale.size(); ++i) transform._scale[i] = static_cast<float>(node.scale[i]);
            if (node.rotation.size() == 4) {
                const glm::quat rotation(static_cast<float>(node.rotation[3]), static_cast<float>(node.rotation[0]),
                                         static_cast<float>(node.rotation[1]), static_cast<float>(node.rotation[2]));
                transform._rotation = glm::degrees(glm::eulerAngles(rotation));
            }
        }
        out.components["TransformComponent"] =
            ReflectionSerializer::serializeByRuntimeReflection(transform);
        if (node.mesh >= 0 && node.mesh < static_cast<int>(meshIds.size())) {
            out.components["RenderComponent"] =
                ReflectionSerializer::serializeByRuntimeReflection(RenderComponent{});
            const tinygltf::Mesh&      mesh = model.meshes[static_cast<size_t>(node.mesh)];
            std::vector<FMaterialSlot> slots;
            for (const tinygltf::Primitive& primitive : mesh.primitives) {
                FMaterialSlot slot;
                if (primitive.material >= 0 && primitive.material < static_cast<int>(materialIds.size())) {
                    slot.asset.setAssetId(materialIds[static_cast<size_t>(primitive.material)],
                                          materialHints[static_cast<size_t>(primitive.material)]);
                }
                slots.push_back(std::move(slot));
            }
            if (node.skin >= 0 && node.skin < static_cast<int>(skinIds.size())) {
                SkinnedMeshRendererComponent renderer;
                renderer.mesh.setAssetId(meshIds[static_cast<size_t>(node.mesh)],
                                         subassetHint(meshLabels[static_cast<size_t>(node.mesh)]));
                renderer.skin.setAssetId(skinIds[static_cast<size_t>(node.skin)],
                                         subassetHint(skinLabels[static_cast<size_t>(node.skin)]));
                renderer.materials = std::move(slots);
                out.components["SkinnedMeshRendererComponent"] =
                    ReflectionSerializer::serializeByRuntimeReflection(renderer);
            }
            else {
                MeshRendererComponent renderer;
                renderer.mesh.setAssetId(meshIds[static_cast<size_t>(node.mesh)],
                                         subassetHint(meshLabels[static_cast<size_t>(node.mesh)]));
                renderer.materials = std::move(slots);
                out.components["MeshRendererComponent"] =
                    ReflectionSerializer::serializeByRuntimeReflection(renderer);
            }
        }
        prefab.nodes.push_back(std::move(out));
        for (int child : node.children) visit(child, id);
    };
    for (int nodeIndex : scene.nodes) {
        visit(nodeIndex, {});
        if (prefab.root.empty() && nodeIndex >= 0 && nodeIndex < static_cast<int>(model.nodes.size())) {
            prefab.root = nodeIds[nodeIndex];
        }
    }
    if (prefab.root.empty()) {
        error = "model scene has no root node";
        return false;
    }
    // The prefab contract puts the sampling state on the instance root; every
    // skinned child resolves it through PrefabNodeComponent::instanceRoot.
    if (!animationIds.empty() && !skinIds.empty()) {
        for (FPrefabNode& rootNode : prefab.nodes) {
            if (rootNode.id != prefab.root) continue;
            AnimatorComponent animator;
            animator.skin.setAssetId(skinIds.front(), skinLabels.empty() ? std::string{} : subassetHint(skinLabels.front()));
            for (size_t i = 0; i < animationIds.size(); ++i) {
                AnimationAssetRef clip;
                clip.setAssetId(animationIds[i], subassetHint(animationLabels[i]));
                animator.clips.push_back(std::move(clip));
            }
            animator.currentClip = model.animations.front().name;
            rootNode.components["AnimatorComponent"] =
                ReflectionSerializer::serializeByRuntimeReflection(animator);
            break;
        }
    }
    const nlohmann::json prefabJson = serializePrefabDocumentJson(prefab);
    if (!context.writeProduct("prefab.json", prefabJson.dump(2) + "\n", error)) return false;
    if (!context.addProduct(prefab.header.uuid,
                            {.label = "Prefab", .kind = "Prefab", .format = "prefab-v1", .file = "prefab.json",
                             .entry = 0},
                            error)) {
        return false;
    }
    return true;
}

void registerGltfAssetImporter()
{
    AssetImporterRegistry::get().registerImporter(std::make_unique<GltfAssetImporter>());
}

} // namespace ya
