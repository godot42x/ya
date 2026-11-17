#include "AssimpImportInternal.h"

#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "ECS/Component/RenderComponent.h"
#include "ECS/Systems/AnimatorComponent.h"
#include "Resource/Import/ModelProductHelpers.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene3D/TransformComponent.h"

#include <assimp/scene.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include <string>

namespace ya::assimp_import
{
namespace
{

using model_products::nodeId;
using model_products::sanitizeName;

void attachMesh(AssimpImportState& state, FPrefabNode& out, unsigned int meshIndex)
{
    out.components["RenderComponent"] = ReflectionSerializer::serializeByRuntimeReflection(RenderComponent{});
    std::vector<FMaterialSlot> slots;
    const aiMesh*              mesh = meshIndex < state.scene.mNumMeshes ? state.scene.mMeshes[meshIndex] : nullptr;
    if (mesh != nullptr && mesh->mMaterialIndex < state.scene.mNumMaterials) {
        FMaterialSlot slot;
        slot.asset.setAssetId(state.materialSlotIds[mesh->mMaterialIndex],
                              state.materialSlotHints[mesh->mMaterialIndex]);
        slots.push_back(std::move(slot));
    }
    if (state.skinForMesh[meshIndex] >= 0) {
        SkinnedMeshRendererComponent renderer;
        renderer.mesh.setAssetId(state.meshIds[meshIndex], subassetHint(state.context, state.meshLabels[meshIndex]));
        renderer.skin.setAssetId(state.skinIds[static_cast<size_t>(state.skinForMesh[meshIndex])],
                                 subassetHint(state.context,
                                              state.skinLabels[static_cast<size_t>(state.skinForMesh[meshIndex])]));
        renderer.materials = std::move(slots);
        out.components["SkinnedMeshRendererComponent"] =
            ReflectionSerializer::serializeByRuntimeReflection(renderer);
    }
    else {
        MeshRendererComponent renderer;
        renderer.mesh.setAssetId(state.meshIds[meshIndex], subassetHint(state.context, state.meshLabels[meshIndex]));
        renderer.materials                      = std::move(slots);
        out.components["MeshRendererComponent"] = ReflectionSerializer::serializeByRuntimeReflection(renderer);
    }
}

void buildPrefab(AssimpImportState& state, FPrefabDocument& prefab, const aiNode* node, const std::string& parent)
{
    std::string name = sanitizeName(node->mName.C_Str());
    if (name.empty()) {
        name = "~" + std::to_string(prefab.nodes.size());
    }
    const std::string id       = nodeId(parent, name);
    state.prefabIdByNode[node] = id;

    FPrefabNode out;
    out.id   = id;
    out.name = name;
    if (!parent.empty()) {
        out.parent = parent;
    }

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
    TransformComponent transform;
    transform._position                  = position;
    transform._rotation                  = glm::degrees(glm::eulerAngles(rotation));
    transform._scale                     = scale;
    out.components["TransformComponent"] = ReflectionSerializer::serializeByRuntimeReflection(transform);

    if (node->mNumMeshes == 1) {
        attachMesh(state, out, node->mMeshes[0]);
    }
    prefab.nodes.push_back(out);

    if (node->mNumMeshes > 1) {
        for (uint32_t m = 0; m < node->mNumMeshes; ++m) {
            const unsigned int meshIndex = node->mMeshes[m];
            std::string        meshName  = sanitizeName(state.scene.mMeshes[meshIndex]->mName.C_Str());
            if (meshName.empty()) {
                meshName = name + "_mesh" + std::to_string(m);
            }
            FPrefabNode child;
            child.id     = nodeId(id, meshName);
            child.name   = meshName;
            child.parent = id;
            TransformComponent childTransform;
            child.components["TransformComponent"] =
                ReflectionSerializer::serializeByRuntimeReflection(childTransform);
            attachMesh(state, child, meshIndex);
            prefab.nodes.push_back(std::move(child));
        }
    }

    for (uint32_t child = 0; child < node->mNumChildren; ++child) {
        buildPrefab(state, prefab, node->mChildren[child], id);
    }
}

} // namespace

bool writePrefab(AssimpImportState& state, std::string& error)
{
    FPrefabDocument prefab;
    prefab.header.type    = "prefab";
    prefab.header.version = 1;
    prefab.header.uuid    = state.context.claimSubasset("Prefab");

    buildPrefab(state, prefab, state.scene.mRootNode, {});
    if (prefab.nodes.empty()) {
        error = "model scene has no root node";
        return false;
    }
    prefab.root = state.prefabIdByNode[state.scene.mRootNode];

    if (!state.animationIds.empty() && !state.skinIds.empty()) {
        for (FPrefabNode& node : prefab.nodes) {
            if (node.id != prefab.root) {
                continue;
            }
            AnimatorComponent animator;
            animator.skin.setAssetId(state.skinIds.front(), subassetHint(state.context, state.skinLabels.front()));
            for (size_t i = 0; i < state.animationIds.size(); ++i) {
                AnimationAssetRef clip;
                clip.setAssetId(state.animationIds[i], subassetHint(state.context, state.animationLabels[i]));
                animator.clips.push_back(std::move(clip));
            }
            animator.currentClip =
                state.scene.mNumAnimations > 0 ? state.scene.mAnimations[0]->mName.C_Str() : std::string{};
            node.components["AnimatorComponent"] = ReflectionSerializer::serializeByRuntimeReflection(animator);
            break;
        }
    }

    const nlohmann::json prefabJson = serializePrefabDocumentJson(prefab);
    if (!state.context.writeProduct("prefab.json", prefabJson.dump(2) + "\n", error)) {
        return false;
    }
    if (!state.context.addProduct(
            prefab.header.uuid,
            {.label = "Prefab", .kind = "Prefab", .format = "prefab-v1", .file = "prefab.json", .entry = 0},
            error)) {
        return false;
    }
    return true;
}

} // namespace ya::assimp_import
