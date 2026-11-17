#include "Resource/Import/AssimpAssetImporter.h"

#include "Core/Log.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "ECS/Component/RenderComponent.h"
#include "ECS/Systems/AnimatorComponent.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Model/ModelImporterCommon.h"
#include "Resource/Import/ModelProductHelpers.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene3D/TransformComponent.h"

#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/metadata.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{
namespace fs = std::filesystem;

using model_products::FSubassetLabeler;
using model_products::nodeId;
using model_products::sanitizeName;

namespace
{

glm::mat4 toGlmMat4(const aiMatrix4x4& matrix)
{
    return {
        {matrix.a1, matrix.b1, matrix.c1, matrix.d1},
        {matrix.a2, matrix.b2, matrix.c2, matrix.d2},
        {matrix.a3, matrix.b3, matrix.c3, matrix.d3},
        {matrix.a4, matrix.b4, matrix.c4, matrix.d4},
    };
}

glm::vec3 flipHandedness(const glm::vec3& value)
{
    return {value.x, value.y, -value.z};
}

glm::quat flipHandedness(const glm::quat& value)
{
    // S * q * S, where S mirrors Z. This keeps the rotation's X/Y action and
    // reverses its Z action, matching the position and vertex mirror.
    return {-value.z, value.w, -value.y, value.x};
}

/// FBX stores its axis in scene metadata and Assimp does not convert it, so
/// that metadata is the authority. Wavefront OBJ and Collada have no axis
/// metadata; their specifications fix them as right-handed, which is recorded
/// here rather than guessed per file. Every other format fails closed.
bool readSourceHandedness(const aiScene& scene, const std::string& sourcePath,
                          CoordinateSystem& out, std::string& error)
{
    const std::string extension = model_importer::detail::getNormalizedModelExtension(sourcePath);
    if (extension == ".obj" || extension == ".dae" || extension == ".collada") {
        out = CoordinateSystem::RightHanded;
        return true;
    }
    if (scene.mMetaData == nullptr) {
        error = "model '" + sourcePath + "' has no axis metadata, so its coordinate handedness is unknown";
        return false;
    }
    int upAxis = 1;
    if (!scene.mMetaData->Get("UpAxis", upAxis)) {
        error = "model scene metadata has no UpAxis, so its coordinate handedness is unknown";
        return false;
    }
    int upSign    = 1;
    int frontAxis = 2;
    int frontSign = 1;
    int coordAxis = 0;
    int coordSign = 1;
    scene.mMetaData->Get("UpAxisSign", upSign);
    scene.mMetaData->Get("FrontAxis", frontAxis);
    scene.mMetaData->Get("FrontAxisSign", frontSign);
    scene.mMetaData->Get("CoordAxis", coordAxis);
    scene.mMetaData->Get("CoordAxisSign", coordSign);
    if (upAxis < 0 || upAxis > 2 || frontAxis < 0 || frontAxis > 2 || coordAxis < 0 || coordAxis > 2 ||
        upAxis == frontAxis || frontAxis == coordAxis || coordAxis == upAxis) {
        error = "model scene metadata has an invalid axis triple";
        return false;
    }
    // FBX: 0=X, 1=Y, 2=Z. Right-handed means Up x Front points along CoordAxis.
    const int  crossAxis   = 3 - upAxis - frontAxis;
    const int  crossSign   = upSign * frontSign * ((upAxis + 1) % 3 == frontAxis ? 1 : -1);
    const bool rightHanded = crossAxis == coordAxis && crossSign == coordSign;
    out                    = rightHanded ? CoordinateSystem::RightHanded : CoordinateSystem::LeftHanded;
    return true;
}

int appendBufferView(tinygltf::Model& model, const void* data, size_t bytes, int target)
{
    tinygltf::BufferView view;
    view.buffer              = 0;
    view.byteOffset          = model.buffers[0].data.size();
    view.byteLength          = bytes;
    view.target              = target;
    const unsigned char* raw = static_cast<const unsigned char*>(data);
    model.buffers[0].data.insert(model.buffers[0].data.end(), raw, raw + bytes);
    while (model.buffers[0].data.size() % 4u != 0u) {
        model.buffers[0].data.push_back(0);
    }
    model.bufferViews.push_back(view);
    return static_cast<int>(model.bufferViews.size()) - 1;
}

int addFloatAccessor(tinygltf::Model& model, const std::vector<float>& values, int components, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(float), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
    accessor.count         = components > 0 ? values.size() / static_cast<size_t>(components) : 0;
    accessor.type          = components == 2 ? TINYGLTF_TYPE_VEC2
                           : components == 3 ? TINYGLTF_TYPE_VEC3
                           : components == 4 ? TINYGLTF_TYPE_VEC4
                                             : TINYGLTF_TYPE_SCALAR;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

int addUShort4Accessor(tinygltf::Model& model, const std::vector<unsigned short>& values, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(unsigned short), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT;
    accessor.count         = values.size() / 4u;
    accessor.type          = TINYGLTF_TYPE_VEC4;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

int addUIntAccessor(tinygltf::Model& model, const std::vector<unsigned int>& values, int target)
{
    const int          view = appendBufferView(model, values.data(), values.size() * sizeof(unsigned int), target);
    tinygltf::Accessor accessor;
    accessor.bufferView    = view;
    accessor.byteOffset    = 0;
    accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
    accessor.count         = values.size();
    accessor.type          = TINYGLTF_TYPE_SCALAR;
    model.accessors.push_back(accessor);
    return static_cast<int>(model.accessors.size()) - 1;
}

std::string assimpExternalUriHint(const std::string& sourceSpelling, const std::string& uri)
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

std::string_view AssimpAssetImporter::typeName() const { return "model"; }
uint32_t         AssimpAssetImporter::version() const { return 1; }
type_index_t     AssimpAssetImporter::settingsType() const { return type_index_v<FModelImportSettings>; }

bool AssimpAssetImporter::import(FAssetImportContext& context, std::string& error) const
{
    reflection::ensureRegistryReady();
    const std::string source = context.asset.sourcePath;
    if (source.empty()) {
        error = "model source path is empty";
        return false;
    }

    Assimp::Importer   importer;
    const unsigned int flags = aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_CalcTangentSpace |
                               aiProcess_JoinIdenticalVertices | aiProcess_ImproveCacheLocality |
                               aiProcess_FindDegenerates | aiProcess_SortByPType | aiProcess_FindInvalidData |
                               aiProcess_ValidateDataStructure | aiProcess_LimitBoneWeights;
    const aiScene*     scene = importer.ReadFile(source, flags);
    if (scene == nullptr || scene->mRootNode == nullptr) {
        error = importer.GetErrorString();
        if (error.empty()) error = "assimp could not load '" + source + "'";
        return false;
    }

    // Handedness comes from the scene metadata, never from the file extension.
    // Left-handed sources negate Z (position, scale, rotation) and reverse
    // triangle winding so the glb-v1 product stays in the engine basis.
    CoordinateSystem coordSystem = ENGINE_COORDINATE_SYSTEM;
    if (!readSourceHandedness(*scene, source, coordSystem, error)) return false;
    const bool bFlip = coordSystem != ENGINE_COORDINATE_SYSTEM;

    FSubassetLabeler labels;
    const auto       subassetHint = [&](const std::string& label)
    { return context.sourceSpelling + "#" + label; };

    // A .obj keeps colours and map paths in its .mtl. That file is a real input:
    // editing only the .mtl must invalidate the model's build key, so declare it.
    {
        std::string ext = fs::path(source).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch)
                       { return static_cast<char>(std::tolower(ch)); });
        if (ext == ".obj") {
            std::ifstream objStream(source);
            std::string   line;
            while (std::getline(objStream, line)) {
                if (line.rfind("mtllib", 0) != 0) continue;
                std::istringstream tokens(line.substr(6));
                std::string        mtlName;
                while (tokens >> mtlName) {
                    const fs::path  mtlPath = (fs::path(source).parent_path() / mtlName).lexically_normal();
                    std::error_code ec;
                    if (!fs::is_regular_file(mtlPath, ec) || ec) continue;
                    if (!context.addInput(mtlPath, mtlPath.generic_string(), error)) return false;
                }
            }
        }
    }

    tinygltf::Model model;
    model.asset.version = "2.0";
    model.buffers.emplace_back(); // buffer 0 carries the BIN chunk

    std::map<const aiNode*, int>         nodeIndexByPtr;
    std::map<std::string, int>           nodeIndexByName;
    std::map<const aiNode*, std::string> prefabIdByNode;

    std::function<void(const aiNode*)> buildNode = [&](const aiNode* node)
    {
        tinygltf::Node created;
        created.name     = node->mName.C_Str();
        glm::mat4 matrix = toGlmMat4(node->mTransformation);
        glm::vec3 scale(1.0f);
        glm::vec3 position(0.0f);
        glm::vec3 skew(0.0f);
        glm::vec4 perspective(0.0f);
        glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
        glm::decompose(matrix, scale, rotation, position, skew, perspective);
        if (bFlip) {
            position = flipHandedness(position);
            rotation = flipHandedness(rotation);
        }
        created.translation = {position.x, position.y, position.z};
        created.rotation    = {rotation.x, rotation.y, rotation.z, rotation.w};
        created.scale       = {scale.x, scale.y, scale.z};

        const int myIndex = static_cast<int>(model.nodes.size());
        model.nodes.push_back(created);
        nodeIndexByPtr[node] = myIndex;
        if (!created.name.empty()) {
            nodeIndexByName.emplace(created.name, myIndex);
        }
        for (uint32_t child = 0; child < node->mNumChildren; ++child) {
            buildNode(node->mChildren[child]);
            model.nodes[myIndex].children.push_back(nodeIndexByPtr[node->mChildren[child]]);
        }
    };
    buildNode(scene->mRootNode);

    // ---- geometry -------------------------------------------------------
    std::vector<AssetId>          meshIds(scene->mNumMeshes);
    std::vector<std::string>      meshLabels(scene->mNumMeshes);
    std::vector<int>              skinForMesh(scene->mNumMeshes, -1);
    std::vector<std::vector<int>> boneToJoint(scene->mNumMeshes);
    std::vector<AssetId>          skinIds;
    std::vector<std::string>      skinLabels;

    for (uint32_t meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex) {
        const aiMesh* mesh = scene->mMeshes[meshIndex];

        if (mesh->mNumBones > 0) {
            tinygltf::Skin skin;
            skin.name = mesh->mName.C_Str();
            std::vector<float> inverseBind;
            std::vector<int>   joints;
            boneToJoint[meshIndex].resize(mesh->mNumBones, -1);
            for (uint32_t boneIndex = 0; boneIndex < mesh->mNumBones; ++boneIndex) {
                const aiBone* bone = mesh->mBones[boneIndex];
                if (bone == nullptr) continue;
                const auto found = nodeIndexByName.find(bone->mName.C_Str());
                if (found == nodeIndexByName.end()) {
                    continue;
                }
                boneToJoint[meshIndex][boneIndex] = static_cast<int>(joints.size());
                joints.push_back(found->second);
                const glm::mat4 offset = toGlmMat4(bone->mOffsetMatrix);
                for (int column = 0; column < 4; ++column) {
                    for (int row = 0; row < 4; ++row) {
                        inverseBind.push_back(offset[column][row]);
                    }
                }
            }
            if (!joints.empty()) {
                skin.joints              = joints;
                skin.inverseBindMatrices = addFloatAccessor(model, inverseBind, 4, 0);
                skin.skeleton            = joints.front();
                skinForMesh[meshIndex]   = static_cast<int>(model.skins.size());
                model.skins.push_back(skin);
                skinLabels.push_back(labels.make("Skin", mesh->mName.C_Str(), static_cast<int>(meshIndex)));
                skinIds.push_back(context.claimSubasset(skinLabels.back()));
            }
        }

        tinygltf::Mesh gltfMesh;
        gltfMesh.name = mesh->mName.C_Str();
        tinygltf::Primitive primitive;
        primitive.mode     = TINYGLTF_MODE_TRIANGLES;
        primitive.material = -1;

        std::vector<float> positions;
        positions.reserve(mesh->mNumVertices * 3u);
        glm::vec3 minimum(std::numeric_limits<float>::max());
        glm::vec3 maximum(std::numeric_limits<float>::lowest());
        for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
            glm::vec3 position(mesh->mVertices[v].x, mesh->mVertices[v].y, mesh->mVertices[v].z);
            if (bFlip) position = flipHandedness(position);
            minimum = glm::min(minimum, position);
            maximum = glm::max(maximum, position);
            positions.push_back(position.x);
            positions.push_back(position.y);
            positions.push_back(position.z);
        }
        const int positionAccessor                                       = addFloatAccessor(model, positions, 3, TINYGLTF_TARGET_ARRAY_BUFFER);
        model.accessors[static_cast<size_t>(positionAccessor)].minValues = {minimum.x, minimum.y, minimum.z};
        model.accessors[static_cast<size_t>(positionAccessor)].maxValues = {maximum.x, maximum.y, maximum.z};
        primitive.attributes["POSITION"]                                 = positionAccessor;

        if (mesh->HasNormals()) {
            std::vector<float> normals;
            normals.reserve(mesh->mNumVertices * 3u);
            for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
                glm::vec3 normal(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
                if (bFlip) normal = flipHandedness(normal);
                normals.push_back(normal.x);
                normals.push_back(normal.y);
                normals.push_back(normal.z);
            }
            primitive.attributes["NORMAL"] = addFloatAccessor(model, normals, 3, TINYGLTF_TARGET_ARRAY_BUFFER);
        }

        if (mesh->HasTextureCoords(0)) {
            std::vector<float> uvs;
            uvs.reserve(mesh->mNumVertices * 2u);
            for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
                uvs.push_back(mesh->mTextureCoords[0][v].x);
                uvs.push_back(context.settings.value("flipTextureV", false) ? 1.0f - mesh->mTextureCoords[0][v].y
                                                                            : mesh->mTextureCoords[0][v].y);
            }
            primitive.attributes["TEXCOORD_0"] = addFloatAccessor(model, uvs, 2, TINYGLTF_TARGET_ARRAY_BUFFER);
        }

        if (mesh->HasTangentsAndBitangents() && mesh->HasNormals()) {
            std::vector<float> tangents;
            tangents.reserve(mesh->mNumVertices * 4u);
            for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
                const glm::vec3 normal(mesh->mNormals[v].x, mesh->mNormals[v].y, mesh->mNormals[v].z);
                glm::vec3       tangent(mesh->mTangents[v].x, mesh->mTangents[v].y, mesh->mTangents[v].z);
                const glm::vec3 bitangent(mesh->mBitangents[v].x, mesh->mBitangents[v].y, mesh->mBitangents[v].z);
                // glTF tangent w is the bitangent handedness, independent of the
                // axis flip we may apply to the stored direction.
                const float handedness = glm::dot(glm::cross(normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
                if (bFlip) tangent = flipHandedness(tangent);
                tangents.push_back(tangent.x);
                tangents.push_back(tangent.y);
                tangents.push_back(tangent.z);
                tangents.push_back(handedness);
            }
            primitive.attributes["TANGENT"] = addFloatAccessor(model, tangents, 4, TINYGLTF_TARGET_ARRAY_BUFFER);
        }

        if (mesh->mNumBones > 0 && skinForMesh[meshIndex] >= 0) {
            std::vector<unsigned short> jointIds(mesh->mNumVertices * 4u, 0u);
            std::vector<float>          weights(mesh->mNumVertices * 4u, 0.0f);
            for (uint32_t boneIndex = 0; boneIndex < mesh->mNumBones; ++boneIndex) {
                const aiBone* bone = mesh->mBones[boneIndex];
                if (bone == nullptr || boneToJoint[meshIndex][boneIndex] < 0) continue;
                const unsigned short joint = static_cast<unsigned short>(boneToJoint[meshIndex][boneIndex]);
                for (uint32_t w = 0; w < bone->mNumWeights; ++w) {
                    const aiVertexWeight& weight = bone->mWeights[w];
                    if (weight.mVertexId >= mesh->mNumVertices) continue;
                    const size_t base = static_cast<size_t>(weight.mVertexId) * 4u;
                    for (size_t slot = 0; slot < 4u; ++slot) {
                        if (weights[base + slot] == 0.0f) {
                            jointIds[base + slot] = joint;
                            weights[base + slot]  = weight.mWeight;
                            break;
                        }
                    }
                }
            }
            primitive.attributes["JOINTS_0"]  = addUShort4Accessor(model, jointIds, TINYGLTF_TARGET_ARRAY_BUFFER);
            primitive.attributes["WEIGHTS_0"] = addFloatAccessor(model, weights, 4, TINYGLTF_TARGET_ARRAY_BUFFER);
        }

        std::vector<unsigned int> indices;
        indices.reserve(mesh->mNumFaces * 3u);
        for (uint32_t faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
            const aiFace& face = mesh->mFaces[faceIndex];
            for (uint32_t i = 0; i < face.mNumIndices; ++i) {
                indices.push_back(face.mIndices[i]);
            }
            if (bFlip && face.mNumIndices == 3) {
                std::swap(indices[indices.size() - 1], indices[indices.size() - 3]);
            }
        }
        primitive.indices = addUIntAccessor(model, indices, TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER);

        gltfMesh.primitives.push_back(std::move(primitive));
        model.meshes.push_back(std::move(gltfMesh));

        meshLabels[meshIndex] = labels.make("Mesh", mesh->mName.C_Str(), static_cast<int>(meshIndex));
        meshIds[meshIndex]    = context.claimSubasset(meshLabels[meshIndex]);
    }

    // ---- animations -----------------------------------------------------
    std::vector<AssetId>     animationIds;
    std::vector<std::string> animationLabels;
    for (uint32_t animIndex = 0; animIndex < scene->mNumAnimations; ++animIndex) {
        const aiAnimation* raw = scene->mAnimations[animIndex];
        if (raw == nullptr) continue;
        tinygltf::Animation animation;
        animation.name           = raw->mName.C_Str();
        const double ticksPerSec = raw->mTicksPerSecond > 0.0 ? raw->mTicksPerSecond : 1.0;
        for (uint32_t channelIndex = 0; channelIndex < raw->mNumChannels; ++channelIndex) {
            const aiNodeAnim* channel = raw->mChannels[channelIndex];
            if (channel == nullptr) continue;
            const auto node = nodeIndexByName.find(channel->mNodeName.C_Str());
            if (node == nodeIndexByName.end()) continue;

            const auto addChannel = [&](const char* path, const std::vector<float>& times, const std::vector<float>& values, int components)
            {
                if (times.empty() || values.empty()) return;
                tinygltf::AnimationSampler sampler;
                sampler.input  = addFloatAccessor(model, times, 1, 0);
                sampler.output = addFloatAccessor(model, values, components, 0);
                animation.samplers.push_back(sampler);
                tinygltf::AnimationChannel outChannel;
                outChannel.sampler     = static_cast<int>(animation.samplers.size()) - 1;
                outChannel.target_node = node->second;
                outChannel.target_path = path;
                animation.channels.push_back(outChannel);
            };

            if (channel->mNumPositionKeys > 0) {
                std::vector<float> times;
                std::vector<float> values;
                for (uint32_t k = 0; k < channel->mNumPositionKeys; ++k) {
                    times.push_back(static_cast<float>(channel->mPositionKeys[k].mTime / ticksPerSec));
                    glm::vec3 value(channel->mPositionKeys[k].mValue.x, channel->mPositionKeys[k].mValue.y, channel->mPositionKeys[k].mValue.z);
                    if (bFlip) value = flipHandedness(value);
                    values.push_back(value.x);
                    values.push_back(value.y);
                    values.push_back(value.z);
                }
                addChannel("translation", times, values, 3);
            }
            if (channel->mNumRotationKeys > 0) {
                std::vector<float> times;
                std::vector<float> values;
                for (uint32_t k = 0; k < channel->mNumRotationKeys; ++k) {
                    times.push_back(static_cast<float>(channel->mRotationKeys[k].mTime / ticksPerSec));
                    const aiQuaternion& raw = channel->mRotationKeys[k].mValue;
                    glm::quat           q   = bFlip ? flipHandedness(glm::quat(raw.w, raw.x, raw.y, raw.z))
                                                    : glm::quat(raw.w, raw.x, raw.y, raw.z);
                    values.push_back(q.x);
                    values.push_back(q.y);
                    values.push_back(q.z);
                    values.push_back(q.w);
                }
                addChannel("rotation", times, values, 4);
            }
            if (channel->mNumScalingKeys > 0) {
                std::vector<float> times;
                std::vector<float> values;
                for (uint32_t k = 0; k < channel->mNumScalingKeys; ++k) {
                    times.push_back(static_cast<float>(channel->mScalingKeys[k].mTime / ticksPerSec));
                    const aiVector3D& value = channel->mScalingKeys[k].mValue;
                    values.push_back(value.x);
                    values.push_back(value.y);
                    values.push_back(value.z);
                }
                addChannel("scale", times, values, 3);
            }
        }
        if (animation.channels.empty()) continue;
        animationLabels.push_back(labels.make("Animation", raw->mName.C_Str(), static_cast<int>(animIndex)));
        animationIds.push_back(context.claimSubasset(animationLabels.back()));
        model.animations.push_back(std::move(animation));
    }

    // ---- assign node meshes / skin (node tree already exists) -----------
    for (const auto& [nodePtr, nodeIndex] : nodeIndexByPtr) {
        const aiNode* node = nodePtr;
        if (node->mNumMeshes == 1) {
            const unsigned int meshIndex                     = node->mMeshes[0];
            model.nodes[static_cast<size_t>(nodeIndex)].mesh = static_cast<int>(meshIndex);
            if (skinForMesh[meshIndex] >= 0) {
                model.nodes[static_cast<size_t>(nodeIndex)].skin = skinForMesh[meshIndex];
            }
        }
        else if (node->mNumMeshes > 1) {
            for (uint32_t m = 0; m < node->mNumMeshes; ++m) {
                const unsigned int meshIndex = node->mMeshes[m];
                tinygltf::Node     child;
                child.name = std::string(node->mName.C_Str()) + "_mesh" + std::to_string(m);
                child.mesh = static_cast<int>(meshIndex);
                if (skinForMesh[meshIndex] >= 0) child.skin = skinForMesh[meshIndex];
                const int childIndex = static_cast<int>(model.nodes.size());
                model.nodes.push_back(child);
                model.nodes[static_cast<size_t>(nodeIndex)].children.push_back(childIndex);
            }
        }
    }

    model.scenes.emplace_back();
    model.scenes[0].nodes.push_back(nodeIndexByPtr[scene->mRootNode]);
    model.defaultScene = 0;

    // ---- materials ------------------------------------------------------
    std::vector<AssetId>       materialSlotIds(scene->mNumMaterials);
    std::vector<std::string>   materialSlotHints(scene->mNumMaterials);
    std::map<int, AssetId>     embeddedImageIds;
    std::map<int, std::string> embeddedImageHints;
    std::set<std::string>      externalInputs;

    const auto resolveTexture = [&](const aiMaterial* material, aiTextureType type, AssetId& outId, std::string& outHint) -> bool
    {
        outId = AssetId{};
        outHint.clear();
        if (material == nullptr || material->GetTextureCount(type) == 0) return true;
        aiString rawPath;
        if (material->GetTexture(type, 0, &rawPath) != AI_SUCCESS) return true;
        const std::string texturePath = rawPath.C_Str();
        if (texturePath.empty()) return true;

        if (texturePath.front() == '*') {
            int textureIndex = 0;
            try {
                textureIndex = std::stoi(texturePath.substr(1));
            }
            catch (...) {
                error = "malformed embedded texture reference '" + texturePath + "'";
                return false;
            }
            if (textureIndex < 0 || textureIndex >= static_cast<int>(scene->mNumTextures)) {
                error = "embedded texture index out of range '" + texturePath + "'";
                return false;
            }
            const auto cached = embeddedImageIds.find(textureIndex);
            if (cached != embeddedImageIds.end()) {
                outId   = cached->second;
                outHint = embeddedImageHints[textureIndex];
                return true;
            }
            const aiTexture* texture = scene->mTextures[textureIndex];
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
                stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) ==
                    0 ||
                width <= 0 || height <= 0) {
                error = "embedded texture does not decode";
                return false;
            }
            const std::string label = labels.make("Texture", texture->mFilename.C_Str(), textureIndex);
            const AssetId     id    = context.claimSubasset(label);
            const std::string file  = id.toString() + (mime == "image/png" ? ".png" : ".jpg");
            if (!context.writeProduct(file,
                                      std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
                                      error)) {
                return false;
            }
            if (!context.addProduct(id, {.label = label, .kind = "Texture", .format = "image-v1", .file = file, .entry = 0}, error)) {
                return false;
            }
            embeddedImageIds[textureIndex]   = id;
            embeddedImageHints[textureIndex] = subassetHint(label);
            outId                            = id;
            outHint                          = embeddedImageHints[textureIndex];
            return true;
        }

        const fs::path resolved =
            (fs::path(source).parent_path() / fs::path(texturePath)).lexically_normal();
        fs::path boundary;
        if (auto* vfs = VirtualFileSystem::get()) {
            const std::string spelling = vfs->toVfsPath(source);
            const size_t      scheme   = spelling.find("://");
            if (scheme != std::string::npos) {
                if (const FMountPoint* mount = vfs->getMountPoint(std::string_view(spelling).substr(0, scheme))) {
                    boundary = mount->root;
                }
            }
        }
        if (boundary.empty()) {
            boundary = fs::path(source).parent_path();
        }
        const fs::path relative = resolved.lexically_relative(boundary.lexically_normal());
        if (relative.empty() || *relative.begin() == "..") {
            error = "external texture '" + texturePath + "' escapes the source mount";
            return false;
        }
        AssetId textureUuid;
        if (context.registry != nullptr) {
            if (const AssetRecord* record = context.registry->findByPath(resolved.string())) {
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
        context.externalUris[texturePath] = textureUuid.toString();
        if (externalInputs.insert(resolved.string()).second) {
            if (!context.addInput(resolved, assimpExternalUriHint(context.sourceSpelling, texturePath), error)) {
                return false;
            }
        }
        outId   = textureUuid;
        outHint = assimpExternalUriHint(context.sourceSpelling, texturePath);
        return true;
    };

    const std::string family = context.settings.value("materialFamily", std::string("pbr"));
    for (uint32_t materialIndex = 0; materialIndex < scene->mNumMaterials; ++materialIndex) {
        const aiMaterial* material = scene->mMaterials[materialIndex];
        aiString          rawName;
        if (material != nullptr) material->Get(AI_MATKEY_NAME, rawName);
        const std::string label          = labels.make("Material", rawName.C_Str(), static_cast<int>(materialIndex));
        const AssetId     id             = context.claimSubasset(label);
        materialSlotIds[materialIndex]   = context.effectiveMaterialUuid(label);
        materialSlotHints[materialIndex] = subassetHint(label);

        FMaterialDocument document;
        document.header.type    = "material";
        document.header.version = 1;
        document.header.uuid    = id;
        if (!document.material.setFamily(family, error)) return false;

        if (family == "phong") {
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
                if (material->Get(AI_MATKEY_COLOR_AMBIENT, ambient) == AI_SUCCESS)
                    params->ambient = glm::vec3(ambient.r, ambient.g, ambient.b);
                if (material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS)
                    params->diffuse = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
                if (material->Get(AI_MATKEY_COLOR_SPECULAR, specular) == AI_SUCCESS)
                    params->specular = glm::vec3(specular.r, specular.g, specular.b);
                if (material->Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS) params->shininess = shininess;
            }
            AssetId     textureId;
            std::string textureHint;
            if (!resolveTexture(material, aiTextureType_DIFFUSE, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->diffuseSlot.textureRef.setAssetId(textureId, textureHint);
                params->diffuseSlot.bEnable = true;
            }
            if (!resolveTexture(material, aiTextureType_SPECULAR, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->specularSlot.textureRef.setAssetId(textureId, textureHint);
                params->specularSlot.bEnable = true;
            }
            if (!resolveTexture(material, aiTextureType_REFLECTION, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->reflectionSlot.textureRef.setAssetId(textureId, textureHint);
                params->reflectionSlot.bEnable = true;
            }
            if (!resolveTexture(material, aiTextureType_NORMALS, textureId, textureHint)) return false;
            if (textureId.isNil()) {
                // MTL map_Bump lands on HEIGHT; treat it as the normal map.
                if (!resolveTexture(material, aiTextureType_HEIGHT, textureId, textureHint)) return false;
            }
            if (!textureId.isNil()) {
                params->normalSlot.textureRef.setAssetId(textureId, textureHint);
                params->normalSlot.bEnable = true;
            }
        }
        else if (auto* params = document.material.paramsAs<FPBRFamilyParams>()) {
            float metallic  = 0.0f;
            float roughness = 0.5f;
            if (material != nullptr) {
                aiColor4D diffuse;
                if (material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
                    params->albedo = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
                }
                float value = 0.0f;
                if (material->Get(AI_MATKEY_METALLIC_FACTOR, value) == AI_SUCCESS) metallic = value;
                if (material->Get(AI_MATKEY_ROUGHNESS_FACTOR, value) == AI_SUCCESS) roughness = value;
            }
            params->metallic  = metallic;
            params->roughness = roughness;
            AssetId     textureId;
            std::string textureHint;
            if (!resolveTexture(material, aiTextureType_DIFFUSE, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->albedoSlot.textureRef.setAssetId(textureId, textureHint);
                params->albedoSlot.bEnable = true;
            }
            if (!resolveTexture(material, aiTextureType_NORMALS, textureId, textureHint)) return false;
            if (textureId.isNil()) {
                // MTL map_Bump lands on HEIGHT; treat it as the normal map.
                if (!resolveTexture(material, aiTextureType_HEIGHT, textureId, textureHint)) return false;
            }
            if (!textureId.isNil()) {
                params->normalSlot.textureRef.setAssetId(textureId, textureHint);
                params->normalSlot.bEnable = true;
            }
            if (!resolveTexture(material, aiTextureType_EMISSIVE, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->emissiveSlot.textureRef.setAssetId(textureId, textureHint);
                params->emissiveSlot.bEnable = true;
            }
        }
        else if (auto* params = document.material.paramsAs<FUnlitFamilyParams>()) {
            aiColor4D diffuse;
            if (material != nullptr && material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS) {
                params->baseColor0 = glm::vec3(diffuse.r, diffuse.g, diffuse.b);
            }
            AssetId     textureId;
            std::string textureHint;
            if (!resolveTexture(material, aiTextureType_DIFFUSE, textureId, textureHint)) return false;
            if (!textureId.isNil()) {
                params->baseColor0Slot.textureRef.setAssetId(textureId, textureHint);
                params->baseColor0Slot.bEnable = true;
            }
        }
        else {
            error = "material family '" + family + "' has no importer";
            return false;
        }

        const nlohmann::json json = serializeMaterialDocumentJson(document);
        const std::string    file = id.toString() + ".ya.material.json";
        if (!context.writeProduct(file, json.dump(2) + "\n", error)) return false;
        if (!context.addProduct(id, {.label = label, .kind = "Material", .format = "material-v1", .file = file, .entry = 0}, error)) {
            return false;
        }
    }

    // ---- write the geometry GLB -----------------------------------------
    tinygltf::TinyGLTF writer;
    if (!writer.WriteGltfSceneToFile(&model, context.productPath("model.glb").string(), true, true, false, true)) {
        error = "failed to write normalized GLB";
        return false;
    }
    for (uint32_t meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex) {
        if (!context.addProduct(meshIds[meshIndex],
                                {.label = meshLabels[meshIndex], .kind = "Mesh", .format = "glb-v1", .file = "model.glb", .entry = static_cast<int>(meshIndex)},
                                error)) {
            return false;
        }
    }
    for (size_t skinIndex = 0; skinIndex < skinIds.size(); ++skinIndex) {
        if (!context.addProduct(skinIds[skinIndex],
                                {.label = skinLabels[skinIndex], .kind = "Skin", .format = "glb-v1", .file = "model.glb", .entry = static_cast<int>(skinIndex)},
                                error)) {
            return false;
        }
    }
    for (size_t animIndex = 0; animIndex < animationIds.size(); ++animIndex) {
        if (!context.addProduct(animationIds[animIndex],
                                {.label = animationLabels[animIndex], .kind = "Animation", .format = "glb-v1", .file = "model.glb", .entry = static_cast<int>(animIndex)},
                                error)) {
            return false;
        }
    }

    // ---- prefab ---------------------------------------------------------
    FPrefabDocument prefab;
    prefab.header.type    = "prefab";
    prefab.header.version = 1;
    prefab.header.uuid    = context.claimSubasset("Prefab");

    const auto attachMesh = [&](FPrefabNode& out, unsigned int meshIndex)
    {
        out.components["RenderComponent"] = ReflectionSerializer::serializeByRuntimeReflection(RenderComponent{});
        std::vector<FMaterialSlot> slots;
        const aiMesh*              mesh = meshIndex < scene->mNumMeshes ? scene->mMeshes[meshIndex] : nullptr;
        if (mesh != nullptr && mesh->mMaterialIndex < scene->mNumMaterials) {
            FMaterialSlot slot;
            slot.asset.setAssetId(materialSlotIds[mesh->mMaterialIndex], materialSlotHints[mesh->mMaterialIndex]);
            slots.push_back(std::move(slot));
        }
        if (skinForMesh[meshIndex] >= 0) {
            SkinnedMeshRendererComponent renderer;
            renderer.mesh.setAssetId(meshIds[meshIndex], subassetHint(meshLabels[meshIndex]));
            renderer.skin.setAssetId(skinIds[static_cast<size_t>(skinForMesh[meshIndex])],
                                     subassetHint(skinLabels[static_cast<size_t>(skinForMesh[meshIndex])]));
            renderer.materials = std::move(slots);
            out.components["SkinnedMeshRendererComponent"] =
                ReflectionSerializer::serializeByRuntimeReflection(renderer);
        }
        else {
            MeshRendererComponent renderer;
            renderer.mesh.setAssetId(meshIds[meshIndex], subassetHint(meshLabels[meshIndex]));
            renderer.materials                      = std::move(slots);
            out.components["MeshRendererComponent"] = ReflectionSerializer::serializeByRuntimeReflection(renderer);
        }
    };

    std::function<void(const aiNode*, const std::string&)> buildPrefab = [&](const aiNode*      node,
                                                                             const std::string& parent)
    {
        std::string name = sanitizeName(node->mName.C_Str());
        if (name.empty()) name = "~" + std::to_string(prefab.nodes.size());
        const std::string id = nodeId(parent, name);
        prefabIdByNode[node] = id;

        FPrefabNode out;
        out.id   = id;
        out.name = name;
        if (!parent.empty()) out.parent = parent;

        glm::mat4 matrix = toGlmMat4(node->mTransformation);
        glm::vec3 scale(1.0f);
        glm::vec3 position(0.0f);
        glm::vec3 skew(0.0f);
        glm::vec4 perspective(0.0f);
        glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
        glm::decompose(matrix, scale, rotation, position, skew, perspective);
        if (bFlip) {
            position = flipHandedness(position);
            rotation = flipHandedness(rotation);
        }
        TransformComponent transform;
        transform._position                  = position;
        transform._rotation                  = glm::degrees(glm::eulerAngles(rotation));
        transform._scale                     = scale;
        out.components["TransformComponent"] = ReflectionSerializer::serializeByRuntimeReflection(transform);

        if (node->mNumMeshes == 1) {
            attachMesh(out, node->mMeshes[0]);
        }
        prefab.nodes.push_back(out);

        if (node->mNumMeshes > 1) {
            for (uint32_t m = 0; m < node->mNumMeshes; ++m) {
                const unsigned int meshIndex = node->mMeshes[m];
                std::string        meshName  = sanitizeName(scene->mMeshes[meshIndex]->mName.C_Str());
                if (meshName.empty()) meshName = name + "_mesh" + std::to_string(m);
                FPrefabNode child;
                child.id     = nodeId(id, meshName);
                child.name   = meshName;
                child.parent = id;
                TransformComponent childTransform;
                child.components["TransformComponent"] =
                    ReflectionSerializer::serializeByRuntimeReflection(childTransform);
                attachMesh(child, meshIndex);
                prefab.nodes.push_back(std::move(child));
            }
        }

        for (uint32_t child = 0; child < node->mNumChildren; ++child) {
            buildPrefab(node->mChildren[child], id);
        }
    };
    buildPrefab(scene->mRootNode, {});
    if (prefab.nodes.empty()) {
        error = "model scene has no root node";
        return false;
    }
    prefab.root = prefabIdByNode[scene->mRootNode];

    if (!animationIds.empty() && !skinIds.empty()) {
        for (FPrefabNode& node : prefab.nodes) {
            if (node.id != prefab.root) continue;
            AnimatorComponent animator;
            animator.skin.setAssetId(skinIds.front(), subassetHint(skinLabels.front()));
            for (size_t i = 0; i < animationIds.size(); ++i) {
                AnimationAssetRef clip;
                clip.setAssetId(animationIds[i], subassetHint(animationLabels[i]));
                animator.clips.push_back(std::move(clip));
            }
            animator.currentClip                 = scene->mNumAnimations > 0 ? scene->mAnimations[0]->mName.C_Str() : std::string{};
            node.components["AnimatorComponent"] = ReflectionSerializer::serializeByRuntimeReflection(animator);
            break;
        }
    }

    const nlohmann::json prefabJson = serializePrefabDocumentJson(prefab);
    if (!context.writeProduct("prefab.json", prefabJson.dump(2) + "\n", error)) return false;
    if (!context.addProduct(prefab.header.uuid,
                            {.label = "Prefab", .kind = "Prefab", .format = "prefab-v1", .file = "prefab.json", .entry = 0},
                            error)) {
        return false;
    }
    return true;
}

void registerAssimpAssetImporter()
{
    AssetImporterRegistry::get().registerImporter(std::make_unique<AssimpAssetImporter>());
}

} // namespace ya
