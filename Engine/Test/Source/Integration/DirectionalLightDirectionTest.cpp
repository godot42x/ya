#include "Core/Reflection/ReflectionSerializer.h"

#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "GameRuntime/Render/RenderFrameExtractor.h"
#include "Render3D/SceneRenderData.h"
#include "Scene/Core/Scene.h"
#include "Scene3D/Node3D.h"
#include "Scene3D/TransformComponent.h"

#include <glm/glm.hpp>
#include <gtest/gtest.h>

namespace ya
{
namespace
{

constexpr float kTolerance = 1.0e-4f;

struct DirectionalLightRig
{
    Node3D*                    node      = nullptr;
    DirectionalLightComponent* light     = nullptr;
    TransformComponent*        transform = nullptr;
};

DirectionalLightRig createDirectionalLight(Scene& scene)
{
    DirectionalLightRig rig;
    rig.node = scene.createNode3D("Directional Light");
    if (!rig.node || !rig.node->getEntity()) {
        return rig;
    }
    rig.light     = rig.node->getEntity()->addComponent<DirectionalLightComponent>();
    rig.transform = rig.node->getEntity()->getComponent<TransformComponent>();
    return rig;
}

glm::vec3 extractDirection(Scene& scene, bool& bHasLight)
{
    SceneSnapshot snapshot;
    RenderFrameExtractor::extractSceneSnapshot(RenderFrameExtractor::SceneExtractInput{.scene = &scene}, snapshot);
    bHasLight = snapshot.bHasDirectionalLight;
    return snapshot.directionalLightSource.direction;
}

} // namespace

/// The component is a light, not a second orientation: a direction stored on it
/// would be a writable source the transform cannot keep in sync. Serialization is
/// what makes such a field real -- it survives a save/load round trip.
TEST(DirectionalLightDirectionTest, SerializedLightCarriesNoDirectionField)
{
    DirectionalLightComponent light;
    const nlohmann::json      json = ReflectionSerializer::serializeByRuntimeReflection(light);

    EXPECT_TRUE(json.contains("_color")) << "the component must still serialize its own fields";
    EXPECT_TRUE(json.contains("intensity"));
    EXPECT_FALSE(json.contains("_direction"))
        << "a directional light's direction comes from its transform; storing it on the component makes a second "
           "writable source that no code keeps in sync";
}

/// Rotating the light is what turns it: extraction reads the transform every time,
/// so a rotation applied after one extraction shows up in the next.
TEST(DirectionalLightDirectionTest, RotationDrivesTheExtractedDirection)
{
    Scene              scene("Direction");
    DirectionalLightRig rig = createDirectionalLight(scene);
    ASSERT_NE(rig.light, nullptr);
    ASSERT_NE(rig.transform, nullptr);

    rig.transform->setRotation(glm::vec3(-45.0f, 45.0f, 0.0f));
    bool            bHasLight = false;
    const glm::vec3 first     = extractDirection(scene, bHasLight);
    ASSERT_TRUE(bHasLight);
    EXPECT_NEAR(glm::length(first - glm::normalize(rig.transform->getForward())), 0.0f, kTolerance)
        << "the extracted direction is the transform's forward axis";

    rig.transform->setRotation(glm::vec3(0.0f, 90.0f, 0.0f));
    const glm::vec3 second = extractDirection(scene, bHasLight);
    ASSERT_TRUE(bHasLight);
    EXPECT_NEAR(second.x, -1.0f, 1.0e-3f);
    EXPECT_NEAR(second.y, 0.0f, 1.0e-3f);
    EXPECT_NEAR(second.z, 0.0f, 1.0e-3f);
    EXPECT_GT(glm::length(second - first), 0.1f) << "the next extraction must follow the new rotation";
}

} // namespace ya
