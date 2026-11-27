#include "Render3D/Services/GameplayResourceBinding.h"

#include "ECS/Component/2D/BillboardComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "ECS/SceneBus.h"
#include "Render3D/ResourceResolveProbe.h"
#include "Render3D/Services/MaterialRuntimeCache.h"
#include "Scene/Core/Scene.h"

#include <algorithm>
#include <type_traits>
#include <vector>

namespace ya
{

namespace
{

#ifdef YA_BUILD_DEBUG
constexpr uint64_t CONSISTENCY_AUDIT_INTERVAL_TICKS = 120;
#endif

bool isWatchedType(ya::type_index_t typeIndex)
{
    return typeIndex == type_index_v<BillboardComponent> || typeIndex == type_index_v<TerrainComponent>;
}

template <typename Component, typename Fn>
void forEachTextureSlot(Component&& component, Fn&& fn)
{
    using ComponentT = std::remove_cv_t<std::remove_reference_t<Component>>;
    if constexpr (std::is_same_v<ComponentT, BillboardComponent>) {
        fn(component.image);
    }
    else {
        for (size_t index = 0; index < static_cast<size_t>(ComponentT::slot_enum_t::Count); ++index) {
            if (auto* slot = component.getTextureSlot(static_cast<typename ComponentT::slot_enum_t>(index))) {
                fn(*slot);
            }
        }
    }
}

} // namespace

void GameplayResourceBinding::init()
{
    if (bBusSubscribed) {
        return;
    }
    SceneBus& bus = SceneBus::get();
    _componentAddedHandle =
        bus.onComponentAdded.addLambda([this](entt::registry& reg, entt::entity entity, ya::type_index_t type) {
            onComponentAdded(reg, entity, type);
        });
    _componentEditedHandle =
        bus.onComponentEdited.addLambda([this](entt::registry& reg, entt::entity entity, ya::type_index_t type) {
            onComponentEdited(reg, entity, type);
        });
    _componentRemovedHandle =
        bus.onComponentRemoved.addLambda([this](entt::registry& reg, entt::entity entity, ya::type_index_t type) {
            onComponentRemoved(reg, entity, type);
        });
    bBusSubscribed = true;
}

void GameplayResourceBinding::shutdown()
{
    dropAllWork();
    if (bBusSubscribed) {
        SceneBus& bus = SceneBus::get();
        bus.onComponentAdded.remove(_componentAddedHandle);
        bus.onComponentEdited.remove(_componentEditedHandle);
        bus.onComponentRemoved.remove(_componentRemovedHandle);
        _componentAddedHandle = _componentEditedHandle = _componentRemovedHandle = INVALID_HANDLE;
        bBusSubscribed = false;
    }
}

void GameplayResourceBinding::onComponentAdded(entt::registry& registry, entt::entity entity, ya::type_index_t typeIndex)
{
    SceneWork* work = findWork(&registry);
    if (!work) {
        return;
    }
    if (typeIndex == type_index_v<BillboardComponent>) {
        enqueueBillboard(*work, entity);
    }
}

void GameplayResourceBinding::onComponentEdited(entt::registry& registry, entt::entity entity, ya::type_index_t typeIndex)
{
    onComponentAdded(registry, entity, typeIndex);
}

void GameplayResourceBinding::onComponentRemoved(entt::registry& registry, entt::entity entity, ya::type_index_t typeIndex)
{
    if (!isWatchedType(typeIndex)) {
        return;
    }
    if (SceneWork* work = findWork(&registry)) {
        if (typeIndex == type_index_v<TerrainComponent> && work->scene != nullptr) {
            MaterialRuntimeCache::releaseTerrain(*work->scene, entity);
        }
        dropEntityWork(*work, entity);
    }
}

GameplayResourceBinding::SceneWork* GameplayResourceBinding::findWork(const entt::registry* registry)
{
    auto it = _sceneWork.find(registry);
    return it != _sceneWork.end() ? &it->second : nullptr;
}

void GameplayResourceBinding::prepareScenes(std::span<Scene* const> scenes, float dt)
{
    YA_PROFILE_FUNCTION();

    (void)dt;

    // A Scene this tick does not prepare is not one of the Scenes the last
    // tick left behind, so its work goes here. Preparing one Scene can
    // therefore never take another Scene's work with it.
    dropScenesAbsentFrom(scenes);

    for (Scene* scene : scenes) {
        if (!scene) {
            continue;
        }

        SceneWork& work = ensureWork(*scene);
        if (!work.bSeeded) {
            work.bSeeded = true;
            seedSceneResolveWork(work);
        }

        {
            YA_PROFILE_SCOPE("ResourceResolve/Billboards");
            resolvePendingBillboards(work);
        }
#ifdef YA_BUILD_DEBUG
        // Interval lives inside the audit. The walk is a consistency check,
        // not derived work, so it does not count on the resolve probe.
        auditSlotSubscriptions(work);
#endif
    }
}

GameplayResourceBinding::SceneWork& GameplayResourceBinding::ensureWork(Scene& scene)
{
    SceneWork& work = _sceneWork[&scene.getRegistry()];
    work.registry   = &scene.getRegistry();
    work.scene      = &scene;
    return work;
}

void GameplayResourceBinding::dropScenesAbsentFrom(std::span<Scene* const> scenes)
{
    for (auto it = _sceneWork.begin(); it != _sceneWork.end();) {
        if (std::ranges::find(scenes, it->second.scene) != scenes.end()) {
            ++it;
            continue;
        }
        if (it->second.scene != nullptr) {
            MaterialRuntimeCache::releaseSceneTerrains(*it->second.scene);
        }
        dropWork(it->second);
        it = _sceneWork.erase(it);
    }
}

void GameplayResourceBinding::dropWork(SceneWork& work)
{
    work.dirtyBillboardQueue.clear();
    work.dirtyBillboardSet.clear();
    work.entityWork.clear();
}

void GameplayResourceBinding::dropEntityWork(SceneWork& work, entt::entity entity)
{
    work.dirtyBillboardSet.erase(entity);
    std::erase(work.dirtyBillboardQueue, entity);
    work.entityWork.erase(entity);
}

void GameplayResourceBinding::dropAllWork()
{
    for (auto& [registry, work] : _sceneWork) {
        (void)registry;
        if (work.scene != nullptr) {
            MaterialRuntimeCache::releaseSceneTerrains(*work.scene);
        }
        dropWork(work);
    }
    _sceneWork.clear();
}

void GameplayResourceBinding::seedSceneResolveWork(SceneWork& work)
{
    auto& registry = *work.registry;
    noteResourceResolveView();
    for (auto&& [entity, unused] : registry.view<BillboardComponent>().each()) {
        (void)unused;
        enqueueBillboard(work, entity);
    }
}

void GameplayResourceBinding::enqueueBillboard(SceneWork& work, entt::entity entity)
{
    auto& registry = *work.registry;
    if (!registry.valid(entity) || !registry.all_of<BillboardComponent>(entity)) {
        return;
    }
    if (work.dirtyBillboardSet.insert(entity).second) {
        work.dirtyBillboardQueue.push_back(entity);
    }
}

void GameplayResourceBinding::enqueueFromSlotUpdate(const entt::registry* registry, entt::entity entity, EDirtyWork kind)
{
    // The scene may already be destroyed: look the work up by pointer value
    // and touch nothing else when it is gone. The caller's next prepare drops
    // absent scenes before it pumps, so a surviving entry is a live registry.
    SceneWork* work = findWork(registry);
    if (!work) {
        return;
    }
    (void)kind;
    if (work->dirtyBillboardSet.insert(entity).second) {
        work->dirtyBillboardQueue.push_back(entity);
    }
}

template <typename Component>
void GameplayResourceBinding::subscribeSlotObservers(SceneWork& work, entt::entity entity, Component& component)
{
    auto& entityWork = work.entityWork[entity];
    forEachTextureSlot(component, [&](TextureSlot& slot) {
        if (!slot.hasPath()) {
            return;
        }
        const AssetHandle<Texture>& handle = slot.textureRef._handle;
        if (!handle) {
            return;
        }
        auto callback = [this, registry = work.registry, entity]()
        {
            // Slot updates land on the game thread; the callback only enqueues.
            enqueueFromSlotUpdate(registry, entity, EDirtyWork::Billboard);
        };
        entityWork.slotTokens.push_back(SlotSubscription{handle, handle->observers.subscribe(std::move(callback))});
    });
}

void GameplayResourceBinding::resolvePendingBillboards(SceneWork& work)
{
    auto& registry = *work.registry;

    while (!work.dirtyBillboardQueue.empty()) {
        const auto entity = work.dirtyBillboardQueue.front();
        work.dirtyBillboardQueue.pop_front();
        work.dirtyBillboardSet.erase(entity);
        if (!registry.valid(entity)) {
            work.entityWork.erase(entity);
            continue;
        }

        // Drop the previous fill subscriptions first: resolve may have rebound
        // the image to a different slot.
        work.entityWork[entity].slotTokens.clear();
        if (auto* billboard = registry.try_get<BillboardComponent>(entity)) {
            billboard->resolve();
            subscribeSlotObservers(work, entity, *billboard);
        }
        else {
            work.entityWork.erase(entity);
        }
    }
}

#ifdef YA_BUILD_DEBUG
void GameplayResourceBinding::auditSlotSubscriptions(SceneWork& work)
{
    const uint64_t currentTick = _getHostTick ? _getHostTick() : 0;
    if (work.nextConsistencyAuditTick != 0 && currentTick < work.nextConsistencyAuditTick) {
        return;
    }
    work.nextConsistencyAuditTick = currentTick + CONSISTENCY_AUDIT_INTERVAL_TICKS;

    auto& registry = *work.registry;
    const auto auditComponent = [&](auto&& view, auto&& anySlotLoading) {
        for (auto&& [entity, component] : view.each()) {
            if (!anySlotLoading(component)) {
                continue;
            }
            // A loading slot must be queued or covered by a held subscription.
            // The assert is the report. Re-queueing would hide the miss.
            if (!work.entityWork.contains(entity) && !work.dirtyBillboardSet.contains(entity)) {
                YA_CORE_ASSERT(false, "ResourceResolve audit: loading asset slot is neither queued nor subscribed");
            }
        }
    };
    const auto anyTextureSlotLoading = [](const auto& component) {
        bool bLoading = false;
        forEachTextureSlot(component, [&](const TextureSlot& slot) {
            if (slot.textureRef.isLoading()) {
                bLoading = true;
            }
        });
        return bLoading;
    };
    auditComponent(registry.view<BillboardComponent>(), anyTextureSlotLoading);
}
#endif

} // namespace ya
