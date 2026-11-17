#include "Resource/Core/Meta/AssetDecoder.h"

#include "Core/Common/AssetSlot.h"
#include "Core/Log.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/EngineMeshData.h"
#include "Resource/Core/Skeleton.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"
#include "Resource/Mesh.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstring>
#include <memory>

namespace ya
{

namespace
{

const unsigned char* accessorBytes(const tinygltf::Model& model, const tinygltf::Accessor& accessor,
                                   size_t expectedElementSize)
{
    if (accessor.bufferView < 0 || accessor.bufferView >= static_cast<int>(model.bufferViews.size())) {
        return nullptr;
    }
    const tinygltf::BufferView& view = model.bufferViews[static_cast<size_t>(accessor.bufferView)];
    if (view.buffer < 0 || view.buffer >= static_cast<int>(model.buffers.size())) {
        return nullptr;
    }
    const tinygltf::Buffer& buffer = model.buffers[static_cast<size_t>(view.buffer)];
    const size_t offset = static_cast<size_t>(view.byteOffset) + accessor.byteOffset;
    const size_t stride = accessor.ByteStride(view) > 0 ? static_cast<size_t>(accessor.ByteStride(view))
                                                        : expectedElementSize;
    const size_t end = offset + stride * (accessor.count == 0 ? 0 : accessor.count - 1) + expectedElementSize;
    const size_t viewEnd = static_cast<size_t>(view.byteOffset) + view.byteLength;
    if (end > buffer.data.size() || end > viewEnd) {
        return nullptr;
    }
    return buffer.data.data() + offset;
}

template <typename T, int Components>
bool readAccessor(const tinygltf::Model& model, int index, std::vector<glm::vec<Components, T>>& out)
{
    if (index < 0 || index >= static_cast<int>(model.accessors.size())) return false;
    const tinygltf::Accessor& accessor = model.accessors[static_cast<size_t>(index)];
    if (accessor.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT &&
        accessor.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT &&
        accessor.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT &&
        accessor.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
        return false;
    }
    if (accessor.type != (Components == 4   ? TINYGLTF_TYPE_VEC4
                          : Components == 3 ? TINYGLTF_TYPE_VEC3
                          : Components == 2 ? TINYGLTF_TYPE_VEC2
                                            : TINYGLTF_TYPE_SCALAR)) {
        return false;
    }
    const size_t elementSize = static_cast<size_t>(Components) * sizeof(T);
    const size_t sourceElementSize =
        static_cast<size_t>(Components) * tinygltf::GetComponentSizeInBytes(accessor.componentType);
    const unsigned char* data = accessorBytes(model, accessor, sourceElementSize);
    if (data == nullptr) return false;
    const size_t stride = accessor.ByteStride(model.bufferViews[static_cast<size_t>(accessor.bufferView)]) > 0
                              ? static_cast<size_t>(
                                    accessor.ByteStride(model.bufferViews[static_cast<size_t>(accessor.bufferView)]))
                              : sourceElementSize;
    out.resize(accessor.count);
    for (size_t i = 0; i < accessor.count; ++i) {
        const unsigned char* source = data + i * stride;
        if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_FLOAT) {
            std::memcpy(&out[i], source, elementSize);
        }
        else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) {
            for (int c = 0; c < Components; ++c) {
                uint16_t value = 0;
                std::memcpy(&value, source + c * sizeof(uint16_t), sizeof(uint16_t));
                out[i][c] = static_cast<T>(value);
            }
        }
        else if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) {
            for (int c = 0; c < Components; ++c) {
                out[i][c] = static_cast<T>(source[c]);
            }
        }
        else {
            for (int c = 0; c < Components; ++c) {
                uint32_t value = 0;
                std::memcpy(&value, source + c * sizeof(uint32_t), sizeof(uint32_t));
                out[i][c] = static_cast<T>(value);
            }
        }
    }
    return true;
}

bool readIndices(const tinygltf::Model& model, int index, std::vector<uint32_t>& out)
{
    if (index < 0) return false;
    const tinygltf::Accessor& accessor = model.accessors[static_cast<size_t>(index)];
    if (accessor.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) {
        std::vector<glm::uvec1> values;
        if (!readAccessor(model, index, values)) return false;
        out.resize(values.size());
        for (size_t i = 0; i < values.size(); ++i) out[i] = values[i].x;
        return true;
    }
    std::vector<glm::u16vec1> values;
    if (!readAccessor(model, index, values)) return false;
    out.resize(values.size());
    for (size_t i = 0; i < values.size(); ++i) out[i] = values[i].x;
    return true;
}

glm::mat4 nodeMatrix(const tinygltf::Node& node)
{
    if (node.matrix.size() == 16) {
        glm::mat4 matrix(1.0f);
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                matrix[column][row] = static_cast<float>(node.matrix[static_cast<size_t>(column * 4 + row)]);
            }
        }
        return matrix;
    }
    glm::mat4 matrix(1.0f);
    if (node.translation.size() == 3) {
        matrix = glm::translate(matrix, glm::vec3(static_cast<float>(node.translation[0]),
                                                  static_cast<float>(node.translation[1]),
                                                  static_cast<float>(node.translation[2])));
    }
    if (node.rotation.size() == 4) {
        const glm::quat rotation(static_cast<float>(node.rotation[3]), static_cast<float>(node.rotation[0]),
                                 static_cast<float>(node.rotation[1]), static_cast<float>(node.rotation[2]));
        matrix *= glm::mat4_cast(rotation);
    }
    if (node.scale.size() == 3) {
        matrix = glm::scale(matrix, glm::vec3(static_cast<float>(node.scale[0]),
                                              static_cast<float>(node.scale[1]),
                                              static_cast<float>(node.scale[2])));
    }
    return matrix;
}

bool loadGlb(const std::string& path, tinygltf::TinyGLTF& loader, tinygltf::Model& model)
{
    std::string error;
    std::string warning;
    return loader.LoadBinaryFromFile(&model, &error, &warning, path);
}

AssetSlotHandle decodeMesh(const FAssetDecodeRequest& request, const tinygltf::Model& model)
{
    const int entry = request.product != nullptr ? request.product->entry
                                                 : static_cast<int>(request.record->packagedEntry);
    if (entry < 0 || entry >= static_cast<int>(model.meshes.size())) {
        return {};
    }
    IRender* render = AssetManager::get() != nullptr ? AssetManager::get()->getRender() : nullptr;
    if (render == nullptr) {
        return {};
    }
    EngineMeshData data;
    const tinygltf::Mesh& mesh = model.meshes[static_cast<size_t>(entry)];
    data.name = mesh.name;
    for (const tinygltf::Primitive& primitive : mesh.primitives) {
        if (primitive.mode != TINYGLTF_MODE_TRIANGLES && primitive.mode != -1) {
            continue;
        }
        std::vector<glm::vec3> positions;
        std::vector<glm::vec3> normals;
        std::vector<glm::vec2> uvs;
        std::vector<glm::u16vec4> joints;
        std::vector<glm::vec4> weights;
        const auto attribute = [&](const char* name) {
            const auto it = primitive.attributes.find(name);
            return it == primitive.attributes.end() ? -1 : it->second;
        };
        if (!readAccessor(model, attribute("POSITION"), positions)) return {};
        readAccessor(model, attribute("NORMAL"), normals);
        readAccessor(model, attribute("TEXCOORD_0"), uvs);
        readAccessor(model, attribute("JOINTS_0"), joints);
        readAccessor(model, attribute("WEIGHTS_0"), weights);
        std::vector<uint32_t> indices;
        readIndices(model, primitive.indices, indices);
        if (indices.empty()) {
            indices.resize(positions.size());
            for (size_t i = 0; i < positions.size(); ++i) indices[i] = static_cast<uint32_t>(i);
        }
        // glTF NORMAL is optional. Without it the shader would normalize a
        // zero vector and emit NaN lighting; derive area-weighted face normals
        // and an orthogonal tangent so every vertex has a usable basis.
        std::vector<glm::vec3> generatedNormals(positions.size(), glm::vec3(0.0f));
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            const uint32_t i0 = indices[i];
            const uint32_t i1 = indices[i + 1];
            const uint32_t i2 = indices[i + 2];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) continue;
            const glm::vec3 face = glm::cross(positions[i1] - positions[i0], positions[i2] - positions[i0]);
            if (glm::dot(face, face) <= 1.0e-20f) continue;
            generatedNormals[i0] += face;
            generatedNormals[i1] += face;
            generatedNormals[i2] += face;
        }
        for (glm::vec3& normal : generatedNormals) {
            normal = glm::dot(normal, normal) > 1.0e-20f ? glm::normalize(normal) : glm::vec3(0.0f, 0.0f, 1.0f);
        }
        const uint32_t base = static_cast<uint32_t>(data.vertices.size());
        data.vertices.reserve(data.vertices.size() + positions.size());
        for (size_t i = 0; i < positions.size(); ++i) {
            Vertex vertex;
            vertex.position = positions[i];
            glm::vec3 normal = i < normals.size() && glm::dot(normals[i], normals[i]) > 1.0e-20f
                                   ? glm::normalize(normals[i])
                                   : generatedNormals[i];
            vertex.normal = normal;
            glm::vec3 tangent = std::abs(normal.y) < 0.99f
                                    ? glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), normal)
                                    : glm::vec3(1.0f, 0.0f, 0.0f);
            vertex.tangent = glm::dot(tangent, tangent) > 1.0e-20f ? glm::normalize(tangent) : glm::vec3(1.0f, 0.0f, 0.0f);
            if (i < uvs.size()) vertex.texCoord0 = uvs[i];
            data.vertices.push_back(vertex);
        }
        if (!joints.empty() && joints.size() == positions.size()) {
            data.skeletonVertices.reserve(data.skeletonVertices.size() + positions.size());
            for (size_t i = 0; i < positions.size(); ++i) {
                SkeletonMeshVertex vertex;
                vertex.boneIDs = glm::ivec4(joints[i].x, joints[i].y, joints[i].z, joints[i].w);
                if (i < weights.size()) vertex.weights = weights[i];
                data.skeletonVertices.push_back(vertex);
            }
        }
        data.indices.reserve(data.indices.size() + indices.size());
        for (uint32_t index : indices) data.indices.push_back(base + index);
    }
    if (data.vertices.empty()) return {};
    auto meshResource = Mesh::create(*render, data);
    if (!meshResource) return {};
    auto slot        = std::make_shared<AssetSlot<Mesh>>();
    slot->resource   = std::move(meshResource);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

AssetSlotHandle decodeSkin(const FAssetDecodeRequest& request, const tinygltf::Model& model)
{
    const int entry = request.product != nullptr ? request.product->entry
                                                 : static_cast<int>(request.record->packagedEntry);
    if (entry < 0 || entry >= static_cast<int>(model.skins.size())) {
        return {};
    }
    const tinygltf::Skin& skin = model.skins[static_cast<size_t>(entry)];
    auto skeleton              = std::make_shared<Skeleton>();
    skeleton->name             = skin.name;

    std::vector<int> parentOf(model.nodes.size(), -1);
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        for (int child : model.nodes[i].children) {
            if (child >= 0 && child < static_cast<int>(model.nodes.size())) parentOf[static_cast<size_t>(child)] = static_cast<int>(i);
        }
    }
    skeleton->nodes.resize(model.nodes.size());
    std::vector<glm::mat4> global(model.nodes.size(), glm::mat4(1.0f));
    for (size_t i = 0; i < model.nodes.size(); ++i) {
        SkeletonNodeInfo node;
        node.name          = FName(model.nodes[i].name);
        node.parentIndex   = parentOf[i] < 0 ? INVALID_SKELETON_NODE_INDEX : static_cast<uint32_t>(parentOf[i]);
        node.localTransform = nodeMatrix(model.nodes[i]);
        global[i]          = (parentOf[i] < 0 ? glm::mat4(1.0f) : global[static_cast<size_t>(parentOf[i])]) *
                             node.localTransform;
        node.globalTransform = global[i];
        skeleton->nodes[i]   = std::move(node);
        skeleton->nameToNodeIndex.emplace(skeleton->nodes[i].name, static_cast<uint32_t>(i));
        if (parentOf[i] < 0) skeleton->rootNodeIndex = static_cast<uint32_t>(i);
    }

    std::vector<glm::mat4> inverseBind;
    if (skin.inverseBindMatrices >= 0) {
        std::vector<glm::vec4> raw;
        if (readAccessor(model, skin.inverseBindMatrices, raw)) {
            const size_t matrices = raw.size() / 4;
            inverseBind.resize(matrices, glm::mat4(1.0f));
            for (size_t i = 0; i < matrices; ++i) {
                for (int column = 0; column < 4; ++column) {
                    inverseBind[i][column] = raw[i * 4 + static_cast<size_t>(column)];
                }
            }
        }
    }
    for (size_t i = 0; i < skin.joints.size(); ++i) {
        const int nodeIndex = skin.joints[i];
        if (nodeIndex < 0 || nodeIndex >= static_cast<int>(model.nodes.size())) continue;
        SkeletonBoneInfo bone;
        bone.id        = static_cast<uint32_t>(i);
        bone.nodeIndex = static_cast<uint32_t>(nodeIndex);
        bone.name      = FName(model.nodes[static_cast<size_t>(nodeIndex)].name);
        bone.offsetMatrix = i < inverseBind.size() ? inverseBind[i] : glm::mat4(1.0f);
        bone.inverseBindMatrix = bone.offsetMatrix;
        bone.localBindTransform = nodeMatrix(model.nodes[static_cast<size_t>(nodeIndex)]);
        bone.globalBindTransform = global[static_cast<size_t>(nodeIndex)];
        skeleton->bones.push_back(std::move(bone));
        skeleton->nameToBoneIndex.emplace(skeleton->bones.back().name, static_cast<uint32_t>(i));
    }
    skeleton->rootBoneIndex = skeleton->bones.empty() ? INVALID_SKELETON_BONE_INDEX : 0;

    auto slot        = std::make_shared<AssetSlot<Skeleton>>();
    slot->resource   = std::move(skeleton);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

AssetSlotHandle decodeAnimation(const FAssetDecodeRequest& request, const tinygltf::Model& model)
{
    const int entry = request.product != nullptr ? request.product->entry
                                                 : static_cast<int>(request.record->packagedEntry);
    if (entry < 0 || entry >= static_cast<int>(model.animations.size())) {
        return {};
    }
    const tinygltf::Animation& animation = model.animations[static_cast<size_t>(entry)];
    auto clip                            = std::make_shared<SkeletonAnimationClip>();
    clip->name                           = animation.name;
    for (const tinygltf::AnimationChannel& channel : animation.channels) {
        if (channel.sampler < 0 || channel.sampler >= static_cast<int>(animation.samplers.size())) continue;
        const tinygltf::AnimationSampler& sampler = animation.samplers[static_cast<size_t>(channel.sampler)];
        std::vector<glm::vec1> times;
        if (!readAccessor(model, sampler.input, times)) continue;
        SkeletonAnimationChannel output;
        output.nodeIndex = channel.target_node < 0 ? INVALID_SKELETON_NODE_INDEX
                                                   : static_cast<uint32_t>(channel.target_node);
        if (channel.target_node >= 0 && channel.target_node < static_cast<int>(model.nodes.size())) {
            output.targetName = FName(model.nodes[static_cast<size_t>(channel.target_node)].name);
        }
        if (channel.target_path == "translation") {
            std::vector<glm::vec3> values;
            if (!readAccessor(model, sampler.output, values)) continue;
            for (size_t i = 0; i < times.size() && i < values.size(); ++i) {
                output.positionKeys.push_back({times[i].x, values[i]});
            }
        }
        else if (channel.target_path == "rotation") {
            std::vector<glm::vec4> values;
            if (!readAccessor(model, sampler.output, values)) continue;
            for (size_t i = 0; i < times.size() && i < values.size(); ++i) {
                output.rotationKeys.push_back(
                    {times[i].x, glm::quat(values[i].w, values[i].x, values[i].y, values[i].z)});
            }
        }
        else if (channel.target_path == "scale") {
            std::vector<glm::vec3> values;
            if (!readAccessor(model, sampler.output, values)) continue;
            for (size_t i = 0; i < times.size() && i < values.size(); ++i) {
                output.scaleKeys.push_back({times[i].x, values[i]});
            }
        }
        else {
            continue;
        }
        if (!times.empty()) clip->duration = std::max(clip->duration, static_cast<double>(times.back().x));
        clip->channels.push_back(std::move(output));
    }
    auto slot        = std::make_shared<AssetSlot<SkeletonAnimationClip>>();
    slot->resource   = std::move(clip);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

AssetSlotHandle decodeGltfProduct(const FAssetDecodeRequest& request)
{
    if (request.record == nullptr) return {};
    tinygltf::TinyGLTF loader;
    tinygltf::Model    model;
    std::string        error;
    std::string        warning;
    if (!loader.LoadBinaryFromFile(&model, &error, &warning, request.payloadPath.string())) {
        return {};
    }
    if (request.record->type == "Mesh") return decodeMesh(request, model);
    if (request.record->type == "Skin") return decodeSkin(request, model);
    if (request.record->type == "Animation") return decodeAnimation(request, model);
    return {};
}

struct GltfProductDecoderRegistration
{
    GltfProductDecoderRegistration()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("glb-v1", &decodeGltfProduct);
    }
};

const GltfProductDecoderRegistration g_gltfProductDecoderRegistration;

} // namespace

} // namespace ya
