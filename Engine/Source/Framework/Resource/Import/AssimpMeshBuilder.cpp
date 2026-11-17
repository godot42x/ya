#include "AssimpImportInternal.h"

#include <assimp/scene.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <limits>
#include <string>
#include <vector>

namespace ya::assimp_import
{
namespace
{

void buildNode(AssimpImportState& state, const aiNode* node)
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
    if (state.bFlip) {
        position = flipHandedness(position);
        rotation = flipHandedness(rotation);
    }
    created.translation = {position.x, position.y, position.z};
    created.rotation    = {rotation.x, rotation.y, rotation.z, rotation.w};
    created.scale       = {scale.x, scale.y, scale.z};

    const int myIndex = static_cast<int>(state.model.nodes.size());
    state.model.nodes.push_back(created);
    state.nodeIndexByPtr[node] = myIndex;
    if (!created.name.empty()) {
        state.nodeIndexByName.emplace(created.name, myIndex);
    }
    for (uint32_t child = 0; child < node->mNumChildren; ++child) {
        buildNode(state, node->mChildren[child]);
        state.model.nodes[myIndex].children.push_back(state.nodeIndexByPtr[node->mChildren[child]]);
    }
}

glm::vec3 importedVec3(bool bFlip, const aiVector3D& value)
{
    glm::vec3 result(value.x, value.y, value.z);
    if (bFlip) {
        result = flipHandedness(result);
    }
    return result;
}

std::vector<int> appendSkin(AssimpImportState& state, uint32_t meshIndex)
{
    const aiMesh* mesh = state.scene.mMeshes[meshIndex];
    if (mesh->mNumBones == 0) {
        return {};
    }

    tinygltf::Skin skin;
    skin.name = mesh->mName.C_Str();
    std::vector<float> inverseBind;
    std::vector<int>   joints;
    std::vector<int>   boneToJoint(mesh->mNumBones, -1);
    for (uint32_t boneIndex = 0; boneIndex < mesh->mNumBones; ++boneIndex) {
        const aiBone* bone = mesh->mBones[boneIndex];
        if (bone == nullptr) {
            continue;
        }
        const auto found = state.nodeIndexByName.find(bone->mName.C_Str());
        if (found == state.nodeIndexByName.end()) {
            continue;
        }
        boneToJoint[boneIndex] = static_cast<int>(joints.size());
        joints.push_back(found->second);
        const glm::mat4 offset = toGlmMat4(bone->mOffsetMatrix);
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                inverseBind.push_back(offset[column][row]);
            }
        }
    }
    if (joints.empty()) {
        return {};
    }
    skin.joints                  = joints;
    skin.inverseBindMatrices     = addFloatAccessor(state.model, inverseBind, 4, 0);
    skin.skeleton                = joints.front();
    state.skinForMesh[meshIndex] = static_cast<int>(state.model.skins.size());
    state.model.skins.push_back(skin);
    state.skinLabels.push_back(state.labels.make("Skin", mesh->mName.C_Str(), static_cast<int>(meshIndex)));
    state.skinIds.push_back(state.context.claimSubasset(state.skinLabels.back()));
    return boneToJoint;
}

void appendJointAttributes(AssimpImportState& state, uint32_t meshIndex, tinygltf::Primitive& primitive,
                           const std::vector<int>& boneToJoint)
{
    const aiMesh* mesh = state.scene.mMeshes[meshIndex];
    if (mesh->mNumBones == 0 || state.skinForMesh[meshIndex] < 0) {
        return;
    }
    std::vector<unsigned short> jointIds(mesh->mNumVertices * 4u, 0u);
    std::vector<float>          weights(mesh->mNumVertices * 4u, 0.0f);
    for (uint32_t boneIndex = 0; boneIndex < mesh->mNumBones; ++boneIndex) {
        const aiBone* bone = mesh->mBones[boneIndex];
        if (bone == nullptr || boneToJoint[boneIndex] < 0) {
            continue;
        }
        const unsigned short joint = static_cast<unsigned short>(boneToJoint[boneIndex]);
        for (uint32_t w = 0; w < bone->mNumWeights; ++w) {
            const aiVertexWeight& weight = bone->mWeights[w];
            if (weight.mVertexId >= mesh->mNumVertices) {
                continue;
            }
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
    primitive.attributes["JOINTS_0"] =
        addUShort4Accessor(state.model, jointIds, TINYGLTF_TARGET_ARRAY_BUFFER);
    primitive.attributes["WEIGHTS_0"] =
        addFloatAccessor(state.model, weights, 4, TINYGLTF_TARGET_ARRAY_BUFFER);
}

void appendIndices(AssimpImportState& state, uint32_t meshIndex, tinygltf::Primitive& primitive)
{
    const aiMesh*             mesh = state.scene.mMeshes[meshIndex];
    std::vector<unsigned int> indices;
    indices.reserve(mesh->mNumFaces * 3u);
    for (uint32_t faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
        const aiFace& face = mesh->mFaces[faceIndex];
        for (uint32_t i = 0; i < face.mNumIndices; ++i) {
            indices.push_back(face.mIndices[i]);
        }
        if (state.bFlip && face.mNumIndices == 3) {
            std::swap(indices[indices.size() - 1], indices[indices.size() - 3]);
        }
    }
    primitive.indices = addUIntAccessor(state.model, indices, TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER);
}

void appendPrimitiveAttributes(AssimpImportState& state, uint32_t meshIndex, tinygltf::Primitive& primitive,
                               const std::vector<int>& boneToJoint)
{
    const aiMesh* mesh = state.scene.mMeshes[meshIndex];

    std::vector<float> positions;
    positions.reserve(mesh->mNumVertices * 3u);
    glm::vec3 minimum(std::numeric_limits<float>::max());
    glm::vec3 maximum(std::numeric_limits<float>::lowest());
    for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
        const glm::vec3 position = importedVec3(state.bFlip, mesh->mVertices[v]);
        minimum                  = glm::min(minimum, position);
        maximum                  = glm::max(maximum, position);
        positions.push_back(position.x);
        positions.push_back(position.y);
        positions.push_back(position.z);
    }
    const int positionAccessor                                             = addFloatAccessor(state.model, positions, 3, TINYGLTF_TARGET_ARRAY_BUFFER);
    state.model.accessors[static_cast<size_t>(positionAccessor)].minValues = {minimum.x, minimum.y, minimum.z};
    state.model.accessors[static_cast<size_t>(positionAccessor)].maxValues = {maximum.x, maximum.y, maximum.z};
    primitive.attributes["POSITION"]                                       = positionAccessor;

    if (mesh->HasNormals()) {
        std::vector<float> normals;
        normals.reserve(mesh->mNumVertices * 3u);
        for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
            const glm::vec3 normal = importedVec3(state.bFlip, mesh->mNormals[v]);
            normals.push_back(normal.x);
            normals.push_back(normal.y);
            normals.push_back(normal.z);
        }
        primitive.attributes["NORMAL"] =
            addFloatAccessor(state.model, normals, 3, TINYGLTF_TARGET_ARRAY_BUFFER);
    }

    if (mesh->HasTextureCoords(0)) {
        std::vector<float> uvs;
        uvs.reserve(mesh->mNumVertices * 2u);
        const bool bFlipV = state.context.settings.value("flipTextureV", false);
        for (uint32_t v = 0; v < mesh->mNumVertices; ++v) {
            uvs.push_back(mesh->mTextureCoords[0][v].x);
            uvs.push_back(bFlipV ? 1.0f - mesh->mTextureCoords[0][v].y : mesh->mTextureCoords[0][v].y);
        }
        primitive.attributes["TEXCOORD_0"] =
            addFloatAccessor(state.model, uvs, 2, TINYGLTF_TARGET_ARRAY_BUFFER);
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
            if (state.bFlip) {
                tangent = flipHandedness(tangent);
            }
            tangents.push_back(tangent.x);
            tangents.push_back(tangent.y);
            tangents.push_back(tangent.z);
            tangents.push_back(handedness);
        }
        primitive.attributes["TANGENT"] =
            addFloatAccessor(state.model, tangents, 4, TINYGLTF_TARGET_ARRAY_BUFFER);
    }

    appendJointAttributes(state, meshIndex, primitive, boneToJoint);
    appendIndices(state, meshIndex, primitive);
}

void appendNodeMeshes(AssimpImportState& state)
{
    for (const auto& [nodePtr, nodeIndex] : state.nodeIndexByPtr) {
        const aiNode* node = nodePtr;
        if (node->mNumMeshes == 1) {
            const unsigned int meshIndex                           = node->mMeshes[0];
            state.model.nodes[static_cast<size_t>(nodeIndex)].mesh = static_cast<int>(meshIndex);
            if (state.skinForMesh[meshIndex] >= 0) {
                state.model.nodes[static_cast<size_t>(nodeIndex)].skin = state.skinForMesh[meshIndex];
            }
        }
        else if (node->mNumMeshes > 1) {
            for (uint32_t m = 0; m < node->mNumMeshes; ++m) {
                const unsigned int meshIndex = node->mMeshes[m];
                tinygltf::Node     child;
                child.name = std::string(node->mName.C_Str()) + "_mesh" + std::to_string(m);
                child.mesh = static_cast<int>(meshIndex);
                if (state.skinForMesh[meshIndex] >= 0) {
                    child.skin = state.skinForMesh[meshIndex];
                }
                const int childIndex = static_cast<int>(state.model.nodes.size());
                state.model.nodes.push_back(child);
                state.model.nodes[static_cast<size_t>(nodeIndex)].children.push_back(childIndex);
            }
        }
    }
}

} // namespace

bool buildMeshes(AssimpImportState& state, std::string& error)
{
    (void)error;
    const aiScene& scene = state.scene;

    state.model.asset.version = "2.0";
    state.model.buffers.emplace_back(); // buffer 0 carries the BIN chunk

    buildNode(state, scene.mRootNode);

    state.meshIds.assign(scene.mNumMeshes, {});
    state.meshLabels.resize(scene.mNumMeshes);
    state.skinForMesh.assign(scene.mNumMeshes, -1);

    for (uint32_t meshIndex = 0; meshIndex < scene.mNumMeshes; ++meshIndex) {
        const aiMesh* mesh = scene.mMeshes[meshIndex];

        tinygltf::Mesh gltfMesh;
        gltfMesh.name = mesh->mName.C_Str();
        tinygltf::Primitive primitive;
        primitive.mode     = TINYGLTF_MODE_TRIANGLES;
        primitive.material = -1;

        const std::vector<int> boneToJoint = appendSkin(state, meshIndex);
        appendPrimitiveAttributes(state, meshIndex, primitive, boneToJoint);

        gltfMesh.primitives.push_back(std::move(primitive));
        state.model.meshes.push_back(std::move(gltfMesh));

        state.meshLabels[meshIndex] = state.labels.make("Mesh", mesh->mName.C_Str(), static_cast<int>(meshIndex));
        state.meshIds[meshIndex]    = state.context.claimSubasset(state.meshLabels[meshIndex]);
    }

    appendNodeMeshes(state);

    state.model.scenes.emplace_back();
    state.model.scenes[0].nodes.push_back(state.nodeIndexByPtr[scene.mRootNode]);
    state.model.defaultScene = 0;
    return true;
}

} // namespace ya::assimp_import
