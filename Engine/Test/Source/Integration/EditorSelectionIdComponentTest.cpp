#include "GameEditor/EditorLayer.h"

#include "ECS/Component.h"
#include "Hierarchy/Node.h"
#include "Scene/Core/Scene.h"

#include <gtest/gtest.h>

namespace ya
{

// Selection is a view-state bus: it accepts any live entity, so it must not
// assume every entity carries an IDComponent. Camera-like entities and raw
// engine entities can be valid without one, and selecting them used to abort
// inside getComponent's absent-component assert.
TEST(EditorSelectionIdComponentTest, SelectingEntityWithoutIdComponentKeepsUuidZero)
{
    Scene scene("IdComponentSelection");
    Node* node = scene.createNode("Camera");
    ASSERT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    ASSERT_NE(entity, nullptr);

    entity->removeComponent<IDComponent>();
    ASSERT_TRUE(entity->isValid());
    ASSERT_FALSE(entity->hasComponent<IDComponent>());

    EditorLayer layer(nullptr);
    layer.setSelectedEntity(entity);

    EXPECT_EQ(layer.getSelectedEntity(), entity);
    EXPECT_EQ(layer.getSelectedEntityUUID(), 0u);
}

TEST(EditorSelectionIdComponentTest, SelectingEntityWithIdComponentReportsItsUuid)
{
    Scene scene("IdComponentSelectionKept");
    Node* node = scene.createNode("Carrier");
    ASSERT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    ASSERT_NE(entity, nullptr);
    const IDComponent* id = entity->tryGetComponent<IDComponent>();
    ASSERT_NE(id, nullptr);

    EditorLayer layer(nullptr);
    layer.setSelectedEntity(entity);

    EXPECT_EQ(layer.getSelectedEntityUUID(), id->_id.value);
}

} // namespace ya
