#include "Render/Adapters/Companion/RenderCompanionSpecs.h"

#include "Core/Common/AssetId.h"
#include "Core/Log.h"
#include "ECS/Component/2D/BillboardComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Entity.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "ECS/Systems/Components/PointLightComponent.h"
#include "ECS/Systems/Components/SpotLightComponent.h"
#include "ECS/Systems/TransformSystem.h"
#include "Hierarchy/Node.h"
#include "Render/Adapters/Companion/CompanionManager.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Scene/Core/Scene.h"
#include "Scene3D/TransformComponent.h"

#include <algorithm>
#include <format>
#include <limits>

namespace ya
{

namespace
{

constexpr const char* kCameraBodySuffix = "_CameraBody";
constexpr const char* kLightIconSuffix  = "_LightIcon";

/// Imported engine-content mesh subasset of Editor/Gizmos/camera_body.obj.
/// The sidecar owns this identity (Mesh/camera_body); the readable spelling
/// recorded by the importer is what a save writes back.
constexpr const char* kCameraBodyMeshUuid = "812ea312-6f3a-4ce2-84ea-e689544633b3";

/// Companion nodes are children of the host node, so the host transform (and
/// every later move or rotation) applies through the node hierarchy without
/// the companion tracking anything itself.
Entity* createCompanionNode(Scene& scene, Entity& host, const char* suffix)
{
    Node* hostNode = scene.getNodeByEntity(&host);
    if (!hostNode) {
        return nullptr;
    }

    Node* node = scene.createNode3D(std::format("{}{}", host.getName(), suffix), hostNode);
    return node ? node->getEntity() : nullptr;
}

void applyBillboardDefaults(BillboardComponent& billboard, const LightBillboardConfig& config)
{
    // Declaration owns the boundary: a light icon is an editor companion, so it
    // belongs to the gizmo feature set and only gizmo-drawing views show it.
    billboard.features         = renderFeatureMaskOf(ECompanionKind::EditorGizmo);
    billboard.bVisible         = config.enabled;
    billboard.screenSizePixels = config.screenSizePixels;
    billboard.minWorldScale    = config.minWorldScale;
    billboard.tint             = config.tint;
    if (!billboard.image.hasPath() && billboard.image.textureRef.getPath() != config.texturePath) {
        billboard.image.textureRef.setPath(config.texturePath);
    }
}

/// Host orientation, falling back to the component's authored direction.
glm::vec3 resolveHostForward(entt::registry& reg, entt::entity entity, const glm::vec3& fallback)
{
    if (auto* transform = reg.try_get<TransformComponent>(entity)) {
        TransformSystem::computeWorldMatrix(transform);
        const glm::vec3 forward = transform->getForward();
        if (glm::length2(forward) > std::numeric_limits<float>::epsilon()) {
            return glm::normalize(forward);
        }
    }

    if (glm::length2(fallback) > std::numeric_limits<float>::epsilon()) {
        return glm::normalize(fallback);
    }
    return glm::vec3(0.0f, 0.0f, -1.0f);
}

/// Shared shape of both light companions: a billboard child whose tint and
/// orientation follow the host light.
CompanionSpec makeLightCompanionSpec(const LightBillboardConfig& config, bool bDirectional)
{
    CompanionSpec spec;
    spec.kind                  = ECompanionKind::EditorGizmo;
    spec.bAuthorEditable       = false;
    spec.packClass             = EAssetPackClass::EditorOnly;
    // Rotating a directional light changes the icon's orientation, so host
    // transform changes have to refresh it.
    spec.bFollowsHostTransform = true;

    spec.onCreate = [config](Scene& scene, Entity& host) -> Entity* {
        // Legacy scene files stored the icon on the light entity itself (the old
        // rule kept a billboard component on the host). The declaration says it
        // belongs to the companion now, so drop the old copy: left in place it
        // would read as authored content and keep drawing in every view next to
        // the new icon. Removing it here means a save also cleans the file.
        if (host.hasComponent<BillboardComponent>()) {
            scene.removeComponent<BillboardComponent>(host.getHandle());
        }

        Entity* companion = createCompanionNode(scene, host, kLightIconSuffix);
        if (!companion) {
            return nullptr;
        }

        auto* billboard = companion->addComponent<BillboardComponent>();
        if (!billboard) {
            return nullptr;
        }
        applyBillboardDefaults(*billboard, config);
        return companion;
    };

    spec.onUpdateHost = [config, bDirectional](Scene& scene, Entity& host, Entity& companion) {
        if (!companion.hasComponent<BillboardComponent>()) {
            return;
        }
        auto* billboard = companion.getComponent<BillboardComponent>();

        applyBillboardDefaults(*billboard, config);
        // Out-of-band writes on an existing component go through the scene
        // edit funnel; the light-field writes below are covered by the notify
        // at the end of this lambda.
        scene.notifyComponentEdited(companion.getHandle(), type_index_v<BillboardComponent>);

        entt::registry& reg    = scene.getRegistry();
        const auto      handle = host.getHandle();

        if (bDirectional) {
            const auto* light = reg.try_get<DirectionalLightComponent>(handle);
            if (!light) {
                return;
            }
            billboard->tint           = glm::vec4(light->_color * std::max(light->intensity, 0.2f), 1.0f);
            billboard->worldDirection = resolveHostForward(reg, handle, light->_direction);
        }
        else if (const auto* light = reg.try_get<PointLightComponent>(handle)) {
            billboard->tint           = glm::vec4(light->color * std::max(light->intensity, 0.2f), 1.0f);
            billboard->worldDirection = glm::vec3(0.0f, 0.0f, -1.0f);
        }
        else if (const auto* light = reg.try_get<SpotLightComponent>(handle)) {
            billboard->tint           = glm::vec4(light->color * std::max(light->intensity, 0.2f), 1.0f);
            billboard->worldDirection = glm::vec3(0.0f, 0.0f, -1.0f);
        }
        else {
            return;
        }
        scene.notifyComponentEdited(companion.getHandle(), type_index_v<BillboardComponent>);
    };

    return spec;
}

} // namespace

CompanionSpec makeCameraCompanionSpec(const CameraCompanionPolicy& policy)
{
    CompanionSpec spec;
    spec.kind            = ECompanionKind::EditorGizmo;
    spec.bAuthorEditable = false;
    spec.packClass       = EAssetPackClass::EditorOnly;

    spec.onCreate = [policy](Scene& scene, Entity& host) -> Entity* {
        Entity* companion = createCompanionNode(scene, host, kCameraBodySuffix);
        if (!companion) {
            return nullptr;
        }

        AssetId     meshId;
        std::string parseError;
        if (!AssetId::parse(kCameraBodyMeshUuid, meshId, parseError)) {
            YA_CORE_ERROR("Camera companion: invalid camera_body mesh id: {}", parseError);
            return nullptr;
        }

        // Shaded, not tinted flat: the body has to read as a solid with
        // surfaces, so it takes the scene's lighting like any other mesh. The
        // look rides on one in-place phong slot rather than a material asset
        // that only this gizmo would ever reference.
        if (auto* renderer = companion->addComponent<MeshRendererComponent>()) {
            renderer->mesh.setAssetId(
                meshId, engineContentSpelling("Editor/Gizmos/camera_body.obj") + "#Mesh/camera_body");

            FMaterialSlot slot;
            std::string   materialError;
            if (slot.inPlace.setFamily(FPhongFamilyParams::familyName, materialError)) {
                if (auto* params = slot.inPlace.paramsAs<FPhongFamilyParams>()) {
                    params->ambient   = policy.ambient;
                    params->diffuse   = policy.diffuse;
                    params->specular  = policy.specular;
                    params->shininess = policy.shininess;
                }
                renderer->materials.push_back(std::move(slot));
            }
            else {
                YA_CORE_WARN("Camera companion: cannot create the body material: {}", materialError);
            }
        }
        if (auto* transform = companion->getComponent<TransformComponent>()) {
            transform->setScale(glm::vec3(policy.scale));
        }
        return companion;
    };

    return spec;
}

CompanionSpec makePointLightCompanionSpec(const LightBillboardConfig& config)
{
    return makeLightCompanionSpec(config, false);
}

CompanionSpec makeSpotLightCompanionSpec(const LightBillboardConfig& config)
{
    return makeLightCompanionSpec(config, false);
}

CompanionSpec makeDirectionalLightCompanionSpec(const LightBillboardConfig& config)
{
    return makeLightCompanionSpec(config, true);
}

} // namespace ya
