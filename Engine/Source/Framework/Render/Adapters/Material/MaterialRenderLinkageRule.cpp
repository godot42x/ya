#include "Render/Adapters/Material/MaterialRenderLinkageRule.h"

#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "ECS/Component/RenderComponent.h"
#include "ECS/Linkage/LinkageFramework.h"
#include "Scene/Core/Scene.h"

namespace ya
{

namespace
{

bool hasAnyMaterialComponent(entt::registry& reg, const entt::entity entity)
{
    return reg.any_of<MeshRendererComponent, SkinnedMeshRendererComponent, TerrainComponent>(entity);
}

void applyMaterialLinkage(Scene* scene, const entt::entity entity)
{
    if (!scene) {
        return;
    }

    auto& reg = scene->getRegistry();
    if (!reg.valid(entity)) {
        return;
    }

    if (hasAnyMaterialComponent(reg, entity)) {
        if (!reg.all_of<RenderComponent>(entity)) {
            scene->addComponent<RenderComponent>(entity);
        }
    }
    else {
        if (reg.all_of<RenderComponent>(entity)) {
            scene->removeComponent<RenderComponent>(entity);
        }
    }
}

} // namespace

MaterialRenderLinkageRule::MaterialRenderLinkageRule(LinkageFramework* framework)
    : _framework(framework)
{
}

MaterialRenderLinkageRule::~MaterialRenderLinkageRule()
{
    // The rule may be destroyed while scenes are still alive (framework
    // shutdown before scene teardown); disconnect every registry we wired so
    // entt teardown signals never reach a dangling `this`.
    const auto connected = _connectedRegistries;
    for (auto* registry : connected) {
        disconnectScene(*registry);
    }
}

void MaterialRenderLinkageRule::disconnectScene(entt::registry& registry)
{
    registry.on_construct<MeshRendererComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<MeshRendererComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<MeshRendererComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_construct<SkinnedMeshRendererComponent>()
        .disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<SkinnedMeshRendererComponent>()
        .disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<SkinnedMeshRendererComponent>()
        .disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_construct<TerrainComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<TerrainComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<TerrainComponent>().disconnect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    _connectedRegistries.erase(&registry);
}

void MaterialRenderLinkageRule::onSceneInit(Scene* scene)
{
    if (!scene || !_framework) {
        return;
    }

    auto& registry = scene->getRegistry();

    registry.on_construct<MeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<MeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<MeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_construct<SkinnedMeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<SkinnedMeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<SkinnedMeshRendererComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_construct<TerrainComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_update<TerrainComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    registry.on_destroy<TerrainComponent>().connect<&MaterialRenderLinkageRule::onMaterialEvent>(this);
    _connectedRegistries.insert(&registry);

    for (const auto [entity, material] : registry.view<MeshRendererComponent>().each()) {
        (void)material;
        onMaterialEvent(registry, entity);
    }
    for (const auto [entity, material] : registry.view<SkinnedMeshRendererComponent>().each()) {
        (void)material;
        onMaterialEvent(registry, entity);
    }
    for (const auto [entity, material] : registry.view<TerrainComponent>().each()) {
        (void)material;
        onMaterialEvent(registry, entity);
    }
}

void MaterialRenderLinkageRule::onSceneUnload(Scene* scene)
{
    if (scene && _connectedRegistries.contains(&scene->getRegistry())) {
        disconnectScene(scene->getRegistry());
    }
}

void MaterialRenderLinkageRule::onComponentRemoved(entt::registry& reg, entt::entity entity, ya::type_index_t type)
{
    if (!_framework) {
        return;
    }

    if (type == ya::type_index_v<MeshRendererComponent> ||
        type == ya::type_index_v<SkinnedMeshRendererComponent> ||
        type == ya::type_index_v<TerrainComponent>)
    {
        onMaterialEvent(reg, entity);
    }
}

void MaterialRenderLinkageRule::onMaterialEvent(entt::registry& reg, entt::entity entity)
{
    if (!_framework) {
        return;
    }
    Scene* scene = _framework->findScene(reg);
    if (!scene) {
        return;
    }
    _framework->scheduleDeferred(scene, [scene, entity]() {
        applyMaterialLinkage(scene, entity);
    });
}

} // namespace ya
