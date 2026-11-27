#include "GameEditor/UI/Ops/EditorComponentUndo.h"

#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component.h"
#include "ECS/ECSRegistry.h"
#include "ECS/Entity.h"
#include "GameEditor/UI/Ops/EditorComponentOps.h"
#include "GUI/Binding/UndoStack.h"
#include "Scene/Core/Scene.h"

#include <nlohmann/json.hpp>

namespace ya
{
namespace
{

/// One entity's component configuration at the moment of a structural edit. The entity is named by
/// the stable UUID the scene hands out, never by a pointer: a command can be replayed after the
/// scene reloaded, where every Entity* the caller held is gone.
struct FComponentSnapshot
{
    uint64_t        entityUUID = 0;
    nlohmann::json  config;
};

uint64_t stableEntityUUID(Entity& entity)
{
    const auto* id = entity.tryGetComponent<IDComponent>();
    return id ? id->_id.value : 0;
}

void* componentPointer(Entity& entity, type_index_t type)
{
    if (!entity.getRegistry()) {
        return nullptr;
    }
    return ECSRegistry::get().getComponent(type, *entity.getRegistry(), entity.getHandle());
}

/// The full reflected configuration, not the trimmed form the scene file writes: a restore has to
/// reproduce the component exactly, defaults included.
nlohmann::json captureConfiguration(Entity& entity, type_index_t type, const std::string& name)
{
    if (void* component = componentPointer(entity, type)) {
        return ReflectionSerializer::serializeByRuntimeReflection(component, type, name);
    }
    return {};
}

bool restoreComponent(Entity& entity, type_index_t type, const std::string& name,
                      const nlohmann::json& config)
{
    // The same gate the Add menu uses: a component that was removed from an entity which has
    // since become a generated companion / model instance must not be resurrected into it.
    if (!canAddAuthoringComponent(entity, type)) {
        return false;
    }
    // Creation funnel: emplace + setOwner + SceneBus::onComponentAdded. Restoring through it is
    // what keeps subscribers correct; writing the registry directly would skip all three.
    void* created = entity.addComponentByName(name);
    if (!created) {
        return false;
    }
    if (config.is_object() && !config.empty()) {
        ReflectionSerializer::deserializeByRuntimeReflection(created, type, config, name);
    }
    if (auto* component = static_cast<IComponent*>(created)) {
        // What the scene loader runs after writing fields; a component rebuilt from JSON needs the
        // same cache-drop/derived-work pass.
        component->onPostSerialize();
    }
    if (Scene* scene = entity.getScene()) {
        // Edit funnel for listeners that only hear about in-place edits (registry.patch).
        scene->notifyComponentEdited(entity.getHandle(), type);
    }
    return true;
}

bool removeComponent(Entity& entity, type_index_t type, const std::string& name)
{
    if (!canRemoveAuthoringComponent(entity, type)) {
        return false;
    }
    // Removal funnel: prepareForRemove() + SceneBus::onComponentRemoved.
    return entity.removeComponentByName(name);
}

void notifyChanged(const FEditorComponentStructureChanged& onChanged)
{
    if (onChanged) {
        onChanged();
    }
}

bool restoreComponents(Scene* scene, type_index_t type, const std::string& name,
                       const std::vector<FComponentSnapshot>& snapshots,
                       const FEditorComponentStructureChanged& onChanged)
{
    if (!scene) {
        return false;
    }
    bool any = false;
    for (const FComponentSnapshot& snapshot : snapshots) {
        Entity* entity = scene->getEntityByUUID(snapshot.entityUUID);
        if (!entity || !entity->isValid()) {
            continue;
        }
        any = restoreComponent(*entity, type, name, snapshot.config) || any;
    }
    if (any) {
        notifyChanged(onChanged);
    }
    return any;
}

bool removeComponents(Scene* scene, type_index_t type, const std::string& name,
                      const std::vector<uint64_t>& entityUUIDs,
                      const FEditorComponentStructureChanged& onChanged)
{
    if (!scene) {
        return false;
    }
    bool any = false;
    for (uint64_t uuid : entityUUIDs) {
        Entity* entity = scene->getEntityByUUID(uuid);
        if (!entity || !entity->isValid()) {
            continue;
        }
        any = removeComponent(*entity, type, name) || any;
    }
    if (any) {
        notifyChanged(onChanged);
    }
    return any;
}

std::vector<uint64_t> uuidsOf(const std::vector<FComponentSnapshot>& snapshots)
{
    std::vector<uint64_t> uuids;
    uuids.reserve(snapshots.size());
    for (const FComponentSnapshot& snapshot : snapshots) {
        uuids.push_back(snapshot.entityUUID);
    }
    return uuids;
}

} // namespace

bool removeAuthoringComponentUndoable(Scene& scene,
                                      const std::vector<Entity*>& entities,
                                      type_index_t type,
                                      UndoStack* undo,
                                      FEditorComponentStructureChanged onChanged)
{
    const std::string name = authoringComponentTypeName(type);
    if (name.empty()) {
        return false;
    }

    std::vector<Entity*>           affected;
    std::vector<FComponentSnapshot> before;
    for (Entity* entity : entities) {
        if (!entity || !canRemoveAuthoringComponent(*entity, type)) {
            continue;
        }
        const uint64_t uuid = stableEntityUUID(*entity);
        if (uuid == 0) {
            continue;
        }
        affected.push_back(entity);
        before.push_back({uuid, captureConfiguration(*entity, type, name)});
    }
    if (affected.empty()) {
        return false;
    }

    if (!removeAuthoringComponent(affected, type)) {
        return false;
    }

    // Only entities that actually lost the component belong in the command. A planned removal
    // that the entity refused (ownership changed between the gate and the call) must not leave
    // a snapshot behind: undo would otherwise claim to restore something it never removed.
    std::vector<FComponentSnapshot> removed;
    removed.reserve(before.size());
    for (const FComponentSnapshot& snapshot : before) {
        Entity* entity = scene.getEntityByUUID(snapshot.entityUUID);
        if (entity && entity->isValid() && componentPointer(*entity, type) == nullptr) {
            removed.push_back(snapshot);
        }
    }
    if (removed.empty()) {
        return false;
    }

    if (undo) {
        const std::vector<uint64_t> uuids = uuidsOf(removed);
        (void)undo->push({
            .label = "Remove " + name,
            .undo  = [scene = &scene, type, name, removed, onChanged]() {
                (void)restoreComponents(scene, type, name, removed, onChanged);
            },
            .redo  = [scene = &scene, type, name, uuids, onChanged]() {
                (void)removeComponents(scene, type, name, uuids, onChanged);
            },
        });
    }
    notifyChanged(onChanged);
    return true;
}

bool addAuthoringComponentUndoable(Scene& scene,
                                   const std::vector<Entity*>& entities,
                                   type_index_t type,
                                   UndoStack* undo,
                                   FEditorComponentStructureChanged onChanged)
{
    const std::string name = authoringComponentTypeName(type);
    if (name.empty()) {
        return false;
    }

    std::vector<Entity*> affected;
    for (Entity* entity : entities) {
        if (!entity || !canAddAuthoringComponent(*entity, type)) {
            continue;
        }
        if (stableEntityUUID(*entity) == 0) {
            continue;
        }
        affected.push_back(entity);
    }
    if (affected.empty()) {
        return false;
    }

    if (!addAuthoringComponent(affected, type)) {
        return false;
    }

    if (undo) {
        // Capture what the creation actually produced (owner defaults, derived companions): redo
        // has to rebuild that state, not a second guess at the defaults. Only entities whose
        // component exists now are in the command; a skipped creation is not an undo step.
        std::vector<FComponentSnapshot> after;
        after.reserve(affected.size());
        for (Entity* entity : affected) {
            if (componentPointer(*entity, type) != nullptr) {
                after.push_back({stableEntityUUID(*entity), captureConfiguration(*entity, type, name)});
            }
        }
        if (after.empty()) {
            return false;
        }
        const std::vector<uint64_t> uuids = uuidsOf(after);
        (void)undo->push({
            .label = "Add " + name,
            .undo  = [scene = &scene, type, name, uuids, onChanged]() {
                (void)removeComponents(scene, type, name, uuids, onChanged);
            },
            .redo  = [scene = &scene, type, name, after, onChanged]() {
                (void)restoreComponents(scene, type, name, after, onChanged);
            },
        });
    }
    notifyChanged(onChanged);
    return true;
}

} // namespace ya