#include "Core/Scripting/ScriptApiRegistry.h"
#include "Core/Scripting/ScriptBindings.h"

#include "App/Control/GuiEventDriver.h"
#include "Core/FName.h"
#include "Core/Os/OsEvent.h"
#include "ECS/ComponentJson.h"
#include "ECS/ECSRegistry.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GameRuntime/App.h"
#include "GameRuntime/GUI/GameUI/GameUIHost.h"
#include "GUI/Host/NativeWindowManager.h"
#include "Scene/Core/SceneWidgetEntry.h"
#include "GUI/Widgets/UITypeRegistry.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameRuntime/Script/CommandScene.h"
#include "Render/Adapters/Companion/CompanionManager.h"
#include "Scene3D/Node3D.h"
#include "Scene3D/TransformComponent.h"
#include "Scene/Core/Scene.h"

#include <glm/gtx/norm.hpp>

#include <algorithm>
#include <format>
#include <limits>
#include <optional>
#include <unordered_map>

namespace ya
{

namespace
{

using Json = ScriptApiRegistry::Json;
using Error = ScriptApiRegistry::Error;

/// `uuid` is the stable address (it survives the play copy and a reload); `id` is
/// the scene-local handle and only means something inside the scene it came from.
entt::entity requireEntityId(const Json& args, Scene& scene)
{
    if (args.contains("uuid")) {
        const uint64_t uuid   = args.at("uuid").get<uint64_t>();
        Entity*        entity = scene.getEntityByUUID(uuid);
        if (entity == nullptr) {
            throw Error(std::format("entity uuid {} not found in scene {}", uuid, scene.getInstanceId()));
        }
        return entity->getHandle();
    }
    const uint32_t id     = args.value("id", 0u);
    Entity*        entity = scene.getEntityByEnttID(entt::entity{id});
    if (entity == nullptr) {
        throw Error(std::format("entity {} not found", id));
    }
    return entity->getHandle();
}

uint64_t entityUuid(const Entity& entity)
{
    const auto* idComponent = const_cast<Entity&>(entity).getComponent<IDComponent>();
    return idComponent ? idComponent->_id.value : 0;
}

// Script widget handles: widgets created via ui.create are retained by the
// script session (detached by default); the Game UI service mounts/unmounts
// them into the presented world's WidgetTree.
using ScriptWidgetHandle = uint64_t;

std::unordered_map<ScriptWidgetHandle, UIElementRef>& scriptWidgets()
{
    // global-owner-waiver: script handles are process-wide; ui.destroy erases the entry.
    static std::unordered_map<ScriptWidgetHandle, UIElementRef> widgets;
    return widgets;
}

ScriptWidgetHandle nextScriptWidgetHandle()
{
    static ScriptWidgetHandle next = 1;
    return next++;
}

UIElementRef requireScriptWidget(const Json& args)
{
    const auto handle = args.value("handle", 0ull);
    const auto it     = scriptWidgets().find(handle);
    if (it == scriptWidgets().end()) {
        throw Error(std::format("ui widget handle {} not found", handle));
    }
    return it->second;
}

std::vector<std::string> listRegisteredComponentTypes()
{
    std::vector<std::string> names;
    for (const auto& [fname, typeIndex] : ECSRegistry::get().getTypeIndexCache()) {
        (void)typeIndex;
        names.push_back(fname.toString());
    }
    std::sort(names.begin(), names.end());
    return names;
}

Json serializeComponent(const Scene& scene, entt::entity entity, const std::string& typeName)
{
    auto&       ecs       = ECSRegistry::get();
    const auto  typeIndex = ecs.getTypeIndex(FName(typeName));
    if (!typeIndex) {
        throw Error("unknown component type: " + typeName);
    }
    void* const ptr = ecs.getComponent(*typeIndex, scene.getRegistry(), entity);
    if (ptr == nullptr) {
        throw Error(std::format("entity does not have component '{}'", typeName));
    }
    return assembleComponentJson(ptr, *typeIndex, typeName);
}

/// `components` null = every component the entity has; an empty list = none.
Json entityToJson(const Scene& scene, const Entity& entity, const std::vector<std::string>* components = nullptr)
{
    Json bodies = Json::object();
    for (const std::string& typeName : components ? *components : listRegisteredComponentTypes()) {
        if (ECSRegistry::get().hasComponent(FName(typeName), scene.getRegistry(), entity.getHandle())) {
            bodies[typeName] = serializeComponent(scene, entity.getHandle(), typeName);
        }
    }
    Json result{
        {"id", static_cast<uint32_t>(entity.getHandle())},
        {"uuid", entityUuid(entity)},
        {"name", entity.getName()},
        {"components", std::move(bodies)},
    };
    if (const auto* transform = const_cast<Entity&>(entity).getComponent<TransformComponent>()) {
        const glm::vec3 world = transform->getWorldPosition();
        result["worldPosition"] = Json::array({world.x, world.y, world.z});
    }
    if (const Entity* host = CompanionManager::hostOf(entity)) {
        result["companionOf"] = entityUuid(*host);
    }
    return result;
}

std::optional<glm::vec3> parseVec3(const Json& value)
{
    if (!value.is_array() || value.size() != 3) {
        return std::nullopt;
    }
    for (const auto& component : value) {
        if (!component.is_number()) {
            return std::nullopt;
        }
    }
    return glm::vec3(value[0].get<float>(), value[1].get<float>(), value[2].get<float>());
}

Json nodeToJson(const Scene& scene, const Node* node)
{
    Json entry{
        {"path", scene.getNodePath(node)},
        {"name", node->getName()},
    };

    if (const Entity* entity = node->getEntity()) {
        entry["type"]      = "Node3D";
        entry["entity_id"] = static_cast<uint32_t>(entity->getHandle());
    }
    else {
        entry["type"] = "Node";
    }

    Json children = Json::array();
    for (const Node* child : node->getChildren()) {
        children.push_back(nodeToJson(scene, child));
    }
    if (!children.empty()) {
        entry["children"] = std::move(children);
    }
    return entry;
}

Node* requireNodeByPath(Scene& scene, const Json& args)
{
    const std::string path = args.at("path").get<std::string>();
    Node* const       node = scene.findNodeByPath(path);
    if (!node) {
        throw Error(std::format("node path not found: {}", path));
    }
    return node;
}

} // namespace

void registerCoreScriptApis(ScriptApiRegistry& registry)
{
    static bool bRegistered = false;
    if (bRegistered) {
        return;
    }
    bRegistered = true;

    // ========================================================================
    // Scene
    // ========================================================================
    registry.registerFunction(
        "scene.get_active",
        "Returns the active scene summary {name, entityCount}, or null when no scene is active.",
        Json::object(),
        [](const Json&) -> Json {
            Scene* scene = ScriptApiRegistry::get().getActiveScene();
            if (scene == nullptr) {
                return Json(nullptr);
            }
            return Json{
                {"scene", scene->getInstanceId()},
                {"name", scene->getName()},
                {"entityCount", scene->_entityMap.size()},
            };
        });

    registry.registerFunction(
        "scene.list",
        "Lists every scene a command can address: [{scene, name, active, roles, entityCount}]. "
        "`active` is the scene the main viewport shows and the default for every command that "
        "takes {scene?}; roles name what an owner uses the scene for (authoring, play).",
        Json::object(),
        [](const Json&) -> Json {
            Json scenes = Json::array();
            for (const CommandSceneEntry& entry : listCommandScenes()) {
                scenes.push_back(describeCommandScene(entry));
            }
            return scenes;
        });

    registry.registerFunction(
        "scene.save",
        "Serializes the active scene to the given path.",
        Json{{"path", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene&    scene = resolveCommandScene(args);
            const auto path = args.at("path").get<std::string>();
            if (!ScriptApiRegistry::get().saveScene(path, scene)) {
                throw Error("scene.save failed");
            }
            return Json{{"saved", true}, {"path", path}};
        });

    registry.registerFunction(
        "scene.load",
        "Loads a scene from the given path and activates it, keeping the run mode "
        "from before the call. Play restarts on the new scene so scripts init and "
        "tick; an edit session stays stopped.",
        Json{{"path", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            const auto path = args.at("path").get<std::string>();
            if (!ScriptApiRegistry::get().loadScene(path)) {
                throw Error("scene.load failed");
            }
            return Json{{"loaded", true}, {"path", path}};
        });

    // ========================================================================
    // Entity
    // ========================================================================
    registry.registerFunction(
        "entity.create",
        "Creates an entity in the active scene. Args: {name}. Returns {id, name}.",
        Json{{"name", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene&    scene = resolveCommandScene(args);
            const auto name = args.value("name", "Entity");
            // createEntity is private to internal systems; scripts create a
            // node-backed entity through the public API instead.
            Entity* entity = scene.createNode3D(name)->getEntity();
            return Json{
                {"id", static_cast<uint32_t>(entity->getHandle())},
                {"name", entity->getName()},
            };
        });

    registry.registerFunction(
        "entity.destroy",
        "Destroys the entity with the given id. Args: {id}.",
        Json{{"id", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            Scene&  scene = resolveCommandScene(args);
            Entity* entity = scene.getEntityByEnttID(entt::entity{args.at("id").get<uint32_t>()});
            if (entity == nullptr) {
                throw Error("entity not found");
            }
            scene.destroyEntity(entity);
            return Json{{"destroyed", true}};
        });

    registry.registerFunction(
        "entity.list",
        "Lists every entity: [{id, uuid, name, worldPosition?, companionOf?, components:{TypeName: fields}}]. "
        "Args: {scene?}.",
        Json{{"scene", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            Json   entities = Json::array();
            for (const auto& [handle, entity] : scene._entityMap) {
                (void)handle;
                entities.push_back(entityToJson(scene, entity));
            }
            return entities;
        });

    registry.registerFunction(
        "entity.query",
        "Entities that have every listed component, optionally within `radius` of `near` (world space), "
        "nearest first when `near` is given. Only the listed components are serialized. "
        "Args: {with:[TypeName], near?:[x,y,z], radius?, name?, scene?}.",
        Json{{"with", {{"type", "array"}}},
             {"near", {{"type", "array"}}},
             {"radius", {{"type", "number"}}},
             {"name", {{"type", "string"}}},
             {"scene", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            auto&  ecs   = ECSRegistry::get();

            std::vector<std::string> with;
            if (args.contains("with")) {
                for (const auto& type : args.at("with")) {
                    const std::string typeName = type.get<std::string>();
                    if (!ecs.getTypeIndex(FName(typeName))) {
                        throw Error("unknown component type: " + typeName);
                    }
                    with.push_back(typeName);
                }
            }
            const std::optional<glm::vec3> near = args.contains("near") ? parseVec3(args.at("near")) : std::nullopt;
            if (args.contains("near") && !near) {
                throw Error("entity.query: near must be [x, y, z]");
            }
            const float       radius = args.value("radius", std::numeric_limits<float>::infinity());
            const std::string name   = args.value("name", std::string{});

            std::vector<std::pair<float, const Entity*>> hits;
            for (const auto& [handle, entity] : scene._entityMap) {
                if (!name.empty() && entity.getName() != name) {
                    continue;
                }
                const bool hasAll = std::all_of(with.begin(), with.end(), [&](const std::string& typeName) {
                    return ecs.hasComponent(FName(typeName), scene.getRegistry(), handle);
                });
                if (!hasAll) {
                    continue;
                }
                float distance = 0.0f;
                if (near) {
                    const auto* transform = const_cast<Entity&>(entity).getComponent<TransformComponent>();
                    if (transform == nullptr) {
                        continue;
                    }
                    distance = glm::length(transform->getWorldPosition() - *near);
                    if (distance > radius) {
                        continue;
                    }
                }
                hits.emplace_back(distance, &entity);
            }
            if (near) {
                std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            }

            Json entities = Json::array();
            for (const auto& [distance, entity] : hits) {
                Json entry = entityToJson(scene, *entity, &with);
                if (near) {
                    entry["distance"] = distance;
                }
                entities.push_back(std::move(entry));
            }
            return entities;
        });

    registry.registerFunction(
        "entity.get",
        "Returns one entity: {id, uuid, name, worldPosition?, companionOf?, components:{TypeName: fields}}. "
        "Args: {uuid | id | name, scene?}.",
        Json{{"uuid", {{"type", "integer"}}},
             {"id", {{"type", "integer"}}},
             {"name", {{"type", "string"}}},
             {"scene", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            if (args.contains("name") && !args.contains("uuid") && !args.contains("id")) {
                Entity* const entity = scene.getEntityByName(args.at("name").get<std::string>());
                if (entity == nullptr) {
                    throw Error(std::format("entity named '{}' not found", args.at("name").get<std::string>()));
                }
                return entityToJson(scene, *entity);
            }
            return entityToJson(scene, *scene.getEntityByEnttID(requireEntityId(args, scene)));
        });

    // ========================================================================
    // Component
    // ========================================================================
    registry.registerFunction(
        "component.list_types",
        "Lists every component type registered in the engine.",
        Json::object(),
        [](const Json&) -> Json {
            Json types = Json::array();
            for (const std::string& name : listRegisteredComponentTypes()) {
                types.push_back(name);
            }
            return types;
        });

    registry.registerFunction(
        "component.add",
        "Adds a component to an entity. Args: {id, type}. Returns reflected fields (when the type uses reflection) and custom data.",
        Json{{"id", {{"type", "integer"}}}, {"type", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            const entt::entity handle = requireEntityId(args, scene);
            const std::string  typeName = args.at("type").get<std::string>();
            auto&              ecs      = ECSRegistry::get();
            const auto         typeIndex = ecs.getTypeIndex(FName(typeName));
            if (!typeIndex) {
                throw Error("unknown component type: " + typeName);
            }
            void* ptr = ecs.getComponent(*typeIndex, scene.getRegistry(), handle);
            if (ptr == nullptr) {
                // A component belongs to the entity it was added to; scripts can
                // read a component back through the Entity side, so the same
                // entity has to be the owner here.
                ptr = ecs.addComponent(*typeIndex, scene.getRegistry(), handle, scene.getEntityByEnttID(handle));
            }
            if (ptr == nullptr) {
                throw Error(std::format("failed to add component '{}'", typeName));
            }
            return serializeComponent(scene, handle, typeName);
        });

    registry.registerFunction(
        "component.remove",
        "Removes a component from an entity. Args: {id, type}. Returns {removed}.",
        Json{{"id", {{"type", "integer"}}}, {"type", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            const entt::entity handle = requireEntityId(args, scene);
            const std::string  typeName = args.at("type").get<std::string>();
            const bool removed = ECSRegistry::get().removeComponent(FName(typeName), scene.getRegistry(), handle);
            return Json{{"removed", removed}};
        });

    registry.registerFunction(
        "component.get",
        "Returns reflected fields (when the type uses reflection) and custom data. Args: {id, type}.",
        Json{{"id", {{"type", "integer"}}}, {"type", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            const entt::entity handle = requireEntityId(args, scene);
            return serializeComponent(scene, handle, args.at("type").get<std::string>());
        });

    registry.registerFunction(
        "component.set",
        "Merges fields into the component document (reflected fields when the type uses reflection, plus custom data) and writes it back. Args: {id, type, fields:{name: value}}.",
        Json{{"id", {{"type", "integer"}}}, {"type", {{"type", "string"}}}, {"fields", {{"type", "object"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            const entt::entity handle = requireEntityId(args, scene);
            const std::string  typeName = args.at("type").get<std::string>();

            auto&      ecs       = ECSRegistry::get();
            const auto typeIndex = ecs.getTypeIndex(FName(typeName));
            if (!typeIndex) {
                throw Error("unknown component type: " + typeName);
            }
            void* const ptr = ecs.getComponent(*typeIndex, scene.getRegistry(), handle);
            if (ptr == nullptr) {
                throw Error(std::format("entity does not have component '{}'", typeName));
            }

            // Merge into the current document, then write it the way a scene loads:
            // reflection when the component uses it, then custom data.
            Json merged = assembleComponentJson(ptr, *typeIndex, typeName);
            for (const auto& [key, value] : args.at("fields").items()) {
                merged[key] = value;
            }
            readComponentJson(ptr, *typeIndex, merged, typeName);
            static_cast<IComponent*>(ptr)->onPostSerialize();
            // The write landed outside any typed setter: route it through the
            // scene edit funnel so derived-work processors pick it up.
            scene.notifyComponentEdited(handle, *typeIndex);
            return merged;
        });

    // ========================================================================
    // Scene tree (world nodes, path-addressed). Game UI authoring uses the
    // ui.* service (WidgetTree); a scene mounts Game UI through
    // SceneWidgetEntry::documentPath (a .yaui document in UIDocumentStore).
    // ========================================================================

    registry.registerFunction(
        "node.list",
        "Lists the world scene tree: [{path, name, type, entity_id?, children?}].",
        Json::object(),
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            Json   tree  = Json::array();
            for (Node* child : scene.getRootNode()->getChildren()) {
                tree.push_back(nodeToJson(scene, child));
            }
            return Json{{"count", tree.size()}, {"nodes", std::move(tree)}};
        });

    registry.registerFunction(
        "node.get",
        "Returns one scene-tree node by slash path, e.g. /Root/Cube.",
        Json{{"path", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            return nodeToJson(scene, requireNodeByPath(scene, args));
        });

    registry.registerFunction(
        "node.move",
        "Moves a node. Args: {path, parent_path?, index?} (root when parent_path omitted), "
        "or relative placement {path, before_path} / {path, after_path} against a sibling.",
        Json{{"path", {{"type", "string"}}},
             {"parent_path", {{"type", "string"}}},
             {"index", {{"type", "integer"}}},
             {"before_path", {{"type", "string"}}},
             {"after_path", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            Node*  node  = requireNodeByPath(scene, args);

            // Relative placement against a sibling (same parent).
            if (args.contains("before_path") || args.contains("after_path")) {
                const bool     bBefore  = args.contains("before_path");
                const std::string relPath = args.value(bBefore ? "before_path" : "after_path", "");
                Node* const    sibling = scene.findNodeByPath(relPath);
                if (!sibling) {
                    throw Error(std::format("sibling path not found: {}", relPath));
                }
                Node* parent = sibling->getParent() ? sibling->getParent() : scene.getRootNode();
                size_t index = parent->getChildIndex(sibling);
                if (index == Node::NPOS) {
                    index = parent->getChildCount();
                }
                else if (!bBefore) {
                    ++index;
                }
                if (!scene.moveNode(node, parent, index)) {
                    throw Error(std::format("failed to move node '{}'", args.at("path").get<std::string>()));
                }
                return Json{{"path", scene.getNodePath(node)}};
            }

            Node*  parent = nullptr;
            if (const auto it = args.find("parent_path"); it != args.end() && !it->is_null()) {
                parent = scene.findNodeByPath(it->get<std::string>());
                if (!parent) {
                    throw Error(std::format("parent_path not found: {}", it->get<std::string>()));
                }
            }
            const size_t index = args.contains("index")
                                     ? args.at("index").get<size_t>()
                                     : (parent ? parent->getChildCount() : scene.getRootNode()->getChildCount());
            if (!scene.moveNode(node, parent, index)) {
                throw Error(std::format("failed to move node '{}'", args.at("path").get<std::string>()));
            }
            return Json{{"path", scene.getNodePath(node)}};
        });

    registry.registerFunction(
        "node.destroy",
        "Destroys a scene-tree node by path (entity-backed).",
        Json{{"path", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            Scene& scene = resolveCommandScene(args);
            Node*  node  = requireNodeByPath(scene, args);
            scene.destroyNode(node);
            return Json{{"destroyed", true}};
        });

    // ========================================================================
    // Game UI (WidgetTree / GameUIHost); scripts author UI through this
    // service.
    // ========================================================================
    registry.registerFunction(
        "ui.types",
        "Lists every registered Game UI widget type (stable registry type IDs).",
        Json::object(),
        [](const Json&) -> Json {
            Json types = Json::array();
            for (const std::string& typeId : UITypeRegistry::instance().getTypeIds()) {
                types.push_back(typeId);
            }
            return types;
        });

    registry.registerFunction(
        "ui.create",
        "Creates a detached Game UI widget. Args: {type, name?}. Returns a script handle.",
        Json{{"type", {{"type", "string"}}}, {"name", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            const std::string typeId = args.at("type").get<std::string>();
            UIElementRef widget = UITypeRegistry::instance().createInstance(typeId);
            if (!widget) {
                throw Error(std::format("unknown Game UI type '{}' (see ui.types)", typeId));
            }
            if (const auto it = args.find("name"); it != args.end() && !it->is_null()) {
                widget->_name = it->get<std::string>();
            }
            const ScriptWidgetHandle handle = nextScriptWidgetHandle();
            scriptWidgets().emplace(handle, widget);
            return Json{{"handle", handle}, {"type", typeId}, {"name", widget->_name}};
        });

    registry.registerFunction(
        "ui.set",
        "Updates reflected fields of a script widget. Args: {handle, fields:{name: value}}.",
        Json{{"handle", {{"type", "integer"}}}, {"fields", {{"type", "object"}}}},
        [](const Json& args) -> Json {
            UIElementRef widget = requireScriptWidget(args);
            UIInstanceOverrideSet overrides = UIInstanceOverrideSet::fromJson(args.at("fields"));
            if (!overrides.applyTo(*widget)) {
                throw Error(std::format("ui.set: one or more fields do not exist on type '{}'",
                                        widget->_typeId));
            }
            return Json{{"handle", args.at("handle").get<uint64_t>()}, {"type", widget->_typeId}};
        });

    registry.registerFunction(
        "ui.add_to_world",
        "Joins the widget to the active world's Game UI content layer. "
        "Args: {handle}. Unmounted automatically when the scene deactivates.",
        Json{{"handle", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            UIElementRef widget = requireScriptWidget(args);
            Scene*       scene  = ScriptApiRegistry::get().getActiveScene();
            App*         app    = App::get();
            if (!scene || !app || !app->getGameUIHost()) {
                throw Error("ui.add_to_world: no active world/game UI host");
            }
            const WidgetAttachment attachment = app->getGameUIHost()->addToWorld(*scene, widget);
            if (!attachment.valid()) {
                throw Error("ui.add_to_world: the active world is not presented");
            }
            return Json{{"handle", args.at("handle").get<uint64_t>()}, {"mounted", true}};
        });

    registry.registerFunction(
        "ui.detach",
        "Unmounts a script widget from its tree (widget stays alive). Args: {handle}.",
        Json{{"handle", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            UIElementRef widget = requireScriptWidget(args);
            if (WidgetTree* tree = widget->getTree()) {
                tree->detach(*widget);
            }
            return Json{{"handle", args.at("handle").get<uint64_t>()}, {"detached", true}};
        });

    registry.registerFunction(
        "ui.destroy",
        "Detaches and releases a script widget. Args: {handle}.",
        Json{{"handle", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            const auto handle = args.at("handle").get<uint64_t>();
            UIElementRef widget = requireScriptWidget(args);
            if (WidgetTree* tree = widget->getTree()) {
                tree->detach(*widget);
            }
            scriptWidgets().erase(handle);
            return Json{{"destroyed", true}};
        });

    registry.registerFunction(
        "ui.mount_document",
        "Mounts a Game UI document asset into the active scene as an auto-mount "
        "authoring entry. The entry stores the document PATH; the runtime "
        "instantiates it on scene activation, so editing the document updates "
        "every scene that mounts it. Args: {path, name?, zOrder?}.",
        Json{{"path", {{"type", "string"}}},
             {"name", {{"type", "string"}}},
             {"zOrder", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            Scene&            scene = resolveCommandScene(args);
            const std::string path  = args.at("path").get<std::string>();
            if (path.empty()) {
                throw Error("ui.mount_document: empty document path");
            }

            // Default entry id is the document stem ("Content/UI/HUD.yaui" ->
            // "HUD"), made unique within the scene.
            std::string entryId;
            if (const auto it = args.find("name"); it != args.end() && !it->is_null()) {
                entryId = it->get<std::string>();
            }
            else {
                const size_t slash = path.find_last_of('/');
                const size_t dot   = path.find_last_of('.');
                const size_t begin = slash == std::string::npos ? 0 : slash + 1;
                const size_t end   = dot == std::string::npos || dot < begin ? path.size() : dot;
                entryId            = path.substr(begin, end - begin);
            }
            if (entryId.empty()) {
                throw Error(std::format(
                    "ui.mount_document: cannot derive an entry id from '{}'; pass name", path));
            }

            const auto& entries = scene.getWidgetEntries();
            const auto  bTaken  = [&](const std::string& id) {
                for (const auto& entry : entries) {
                    if (entry.entryId == id) {
                        return true;
                    }
                }
                return false;
            };
            const std::string baseId = entryId;
            for (int suffix = 1; bTaken(entryId); ++suffix) {
                entryId = baseId + "_" + std::to_string(suffix);
            }

            SceneWidgetEntry entry;
            entry.entryId      = entryId;
            entry.documentPath = path;
            entry.zOrder       = args.value("zOrder", 0);
            entry.autoMount    = true;
            scene.addWidgetEntry(std::move(entry));
            return Json{{"entryId", entryId}, {"document", path}, {"mounted", true}};
        });

    registry.registerFunction(
        "ui.query",
        "Reads a mounted Game UI entry. Args: {entry, widget?}. "
        "Returns {name, visible, rect}; text widgets also return {text}. "
        "visible is false when the widget or an ancestor is hidden.",
        Json{{"entry", {{"type", "string"}}}, {"widget", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            App* const app = App::get();
            GameUIHost* const host = app ? app->getGameUIHost() : nullptr;
            if (!host) {
                throw Error("ui.query: no game UI host");
            }
            const std::string entryId = args.at("entry").get<std::string>();
            UIElementRef root = host->findEntryRoot(entryId);
            if (!root) {
                throw Error(std::format("ui.query: entry '{}' is not mounted", entryId));
            }
            UIElement* widget = root.get();
            if (const auto it = args.find("widget"); it != args.end() && it->is_string()) {
                UIElementRef found = host->findInEntry(*root, it->get<std::string>());
                if (!found) {
                    throw Error(std::format("ui.query: widget '{}' not found in '{}'",
                                            it->get<std::string>(), entryId));
                }
                widget = found.get();
            }
            const Rect2D& rect = widget->getLayoutRect();
            Json out{
                {"name", widget->_name},
                {"visible", widget->isVisibleInTree()},
                {"rect",
                 {{"x", rect.pos.x}, {"y", rect.pos.y}, {"w", rect.extent.x}, {"h", rect.extent.y}}},
            };
            if (const auto* text = dynamic_cast<const UIText*>(widget)) {
                out["text"] = text->getText();
            }
            return out;
        });

    registry.registerFunction(
        "ui.click",
        "Activates a mounted button the way a focused Enter does. "
        "Args: {entry, widget}.",
        Json{{"entry", {{"type", "string"}}}, {"widget", {{"type", "string"}}}},
        [](const Json& args) -> Json {
            App* const app = App::get();
            GameUIHost* const host = app ? app->getGameUIHost() : nullptr;
            if (!host) {
                throw Error("ui.click: no game UI host");
            }
            const std::string entryId = args.at("entry").get<std::string>();
            const std::string widgetName = args.at("widget").get<std::string>();
            UIElementRef root = host->findEntryRoot(entryId);
            if (!root) {
                throw Error(std::format("ui.click: entry '{}' is not mounted", entryId));
            }
            UIElementRef found = host->findInEntry(*root, widgetName);
            if (!found) {
                throw Error(std::format("ui.click: widget '{}' not found in '{}'", widgetName, entryId));
            }
            auto* button = dynamic_cast<UIButton*>(found.get());
            if (!button) {
                throw Error(std::format("ui.click: '{}' in '{}' is not a button", widgetName, entryId));
            }
            WidgetTree* tree = button->getTree();
            if (!tree) {
                throw Error(std::format("ui.click: '{}' in '{}' is not in a tree", widgetName, entryId));
            }
            // The injection itself (and its dispatch-time refusal) lives on the
            // tree: automation is a real driver of this entry point, not a caller
            // that has to re-implement the guard.
            try {
                tree->injectClick(*button);
            }
            catch (const ScriptApiRegistry::Error& error) {
                throw Error(std::format("ui.click: {}", error.what()));
            }
            return Json{{"clicked", true}, {"entry", entryId}, {"widget", widgetName}};
        });

    // ========================================================================
    // Input mode (game / UI routing + cursor baseline)
    // ========================================================================
    auto& api = registry;
    const auto parseInputMode = [](const std::string& mode) -> EInputMode {
        if (mode == "gameandui") {
            return EInputMode::GameAndUI;
        }
        if (mode == "gameonly") {
            return EInputMode::GameOnly;
        }
        if (mode == "uionly") {
            return EInputMode::UIOnly;
        }
        throw Error("input mode must be 'gameandui' | 'gameonly' | 'uionly'");
    };
    const auto modeToString = [](EInputMode mode) -> std::string {
        switch (mode) {
            case EInputMode::GameAndUI: return "gameandui";
            case EInputMode::GameOnly: return "gameonly";
            case EInputMode::UIOnly: return "uionly";
        }
        return "gameandui";
    };
    const auto requireApp = []() -> App& {
        App* app = App::get();
        if (!app) {
            throw Error("input.*: app not available");
        }
        return *app;
    };

    api.registerFunction(
        "input.set_mode",
        "Hard-sets the runtime input mode ('gameandui'|'gameonly'|'uionly') and clears the mode stack.",
        Json{{"mode", {{"type", "string"}}}},
        [&](const Json& args) -> Json {
            App& app = requireApp();
            app.setInputMode(parseInputMode(args.value("mode", "gameandui")));
            return Json{{"mode", modeToString(app.getInputMode())}};
        });

    api.registerFunction(
        "input.push_mode",
        "Pushes a runtime input mode (e.g. 'uionly' for a pause menu); pop restores the previous one.",
        Json{{"mode", {{"type", "string"}}}},
        [&](const Json& args) -> Json {
            App& app = requireApp();
            app.pushInputMode(parseInputMode(args.value("mode", "gameandui")));
            return Json{{"mode", modeToString(app.getInputMode())}};
        });

    api.registerFunction(
        "input.pop_mode",
        "Restores the input mode active before the last push.",
        Json::object(),
        [&](const Json&) -> Json {
            App& app = requireApp();
            app.popInputMode();
            return Json{{"mode", modeToString(app.getInputMode())}};
        });

    api.registerFunction(
        "input.get_mode",
        "Returns the current runtime input mode: {mode: 'gameandui'|'gameonly'|'uionly'}.",
        Json::object(),
        [&](const Json&) -> Json {
            return Json{{"mode", modeToString(requireApp().getInputMode())}};
        });

    api.registerFunction(
        "input.get_mouse_position",
        "Returns the polled pointer position in window logical points: {x, y}.",
        Json::object(),
        [&](const Json&) -> Json {
            App& app = requireApp();
            const glm::vec2 pos = app.getInputManager().getMousePosition();
            return Json{{"x", pos.x}, {"y", pos.y}};
        });

    api.registerFunction(
        "input.inject_mouse",
        "Feeds a mouse move/button through the same event path as the physical mouse. "
        "Args: {x, y} for a move (window pixels, y down); {x, y, button:'left'|'right', "
        "action:'down'|'up'} for a button. Coordinates go through the same presentation mapping "
        "as real events. The move also warps the OS pointer (global coords + window offset), so "
        "hover, polling, and the window enter/leave state all agree — a synthetic move without "
        "the warp fights the platform's leave-marker path. Pass warp:false to send the same "
        "events without touching the OS pointer, for callers that must leave the desktop alone.",
        Json{{"x", {{"type", "number"}}},
             {"y", {{"type", "number"}}},
             {"button", {{"type", "string"}}},
             {"action", {{"type", "string"}}},
             {"warp", {{"type", "boolean"}}}},
        [](const Json& args) -> Json {
            App& app = []() -> App& {
                App* current = App::get();
                if (!current) {
                    throw Error("input.inject_mouse: app not available");
                }
                return *current;
            }();
            const float x = args.at("x").get<float>();
            const float y = args.at("y").get<float>();

            // Warp the real pointer to the same place first: SDL keeps its own
            // enter/leave bookkeeping, and a window the platform thinks the
            // pointer left answers every synthetic position with the
            // -1000000 leave marker (SdlEventSource), poisoning the poll.
            if (args.value("warp", true)) {
                int winX = 0;
                int winY = 0;
                if (NativeWindowManager* nwm = app.getNativeWindowManager()) {
                    if (INativeWindow* window = nwm->getMainWindow()) {
                        window->getWindowPosition(winX, winY);
                    }
                }
                OsEventPump::warpGlobalMouse(static_cast<float>(winX) + x, static_cast<float>(winY) + y);
            }

            const auto emitNow = [&app](const Event& event) { app.dispatchEvent(event); };
            OsEventPump::emitMouseMotion(emitNow, x, y);

            const std::string button = args.value("button", "");
            const std::string action = args.value("action", "");
            if (button.empty() && action.empty()) {
                Json out{{"x", x}, {"y", y}, {"moved", true}};
                return out;
            }
            if (button.empty() || action.empty()) {
                throw Error("input.inject_mouse: button and action go together");
            }
            EMouse::T which = EMouse::Left;
            if (button == "left") {
                which = EMouse::Left;
            }
            else if (button == "right") {
                which = EMouse::Right;
            }
            else if (button == "middle") {
                which = EMouse::Middle;
            }
            else {
                throw Error(std::format("input.inject_mouse: unknown button '{}'", button));
            }
            if (action != "down" && action != "up") {
                throw Error("input.inject_mouse: action must be 'down' or 'up'");
            }
            OsEventPump::emitMouseButton(emitNow, which, x, y, action == "down");
            return Json{{"x", x}, {"y", y}, {"button", button}, {"action", action}};
        });

    api.registerFunction(
        "input.inject_wheel",
        "Feeds a wheel step through the same event path as a physical wheel. "
        "Args: {x, y, dx?, dy?} (window pixels, y down; dy > 0 scrolls down). "
        "The pointer moves to x/y first, then the wheel offset is dispatched there — "
        "the wheel event carries no position, so the scrollable viewport under the "
        "pointer is whoever the move just hovered.",
        Json{{"x", {{"type", "number"}}},
             {"y", {{"type", "number"}}},
             {"dx", {{"type", "number"}}},
             {"dy", {{"type", "number"}}}},
        [](const Json& args) -> Json {
            App& app = []() -> App& {
                App* current = App::get();
                if (!current) {
                    throw Error("input.inject_wheel: app not available");
                }
                return *current;
            }();
            const float x  = args.at("x").get<float>();
            const float y  = args.at("y").get<float>();
            const float dx = args.value("dx", 0.0f);
            const float dy = args.value("dy", 0.0f);
            if (dx == 0.0f && dy == 0.0f) {
                throw Error("input.inject_wheel: dx and dy are both zero");
            }

            int winX = 0;
            int winY = 0;
            if (NativeWindowManager* nwm = app.getNativeWindowManager()) {
                if (INativeWindow* window = nwm->getMainWindow()) {
                    window->getWindowPosition(winX, winY);
                }
            }
            OsEventPump::warpGlobalMouse(static_cast<float>(winX) + x, static_cast<float>(winY) + y);

            const auto emitNow = [&app](const Event& event) { app.dispatchEvent(event); };
            OsEventPump::emitMouseScroll(emitNow, x, y, dx, dy);
            return Json{{"x", x}, {"y", y}, {"dx", dx}, {"dy", dy}};
        });

    api.registerFunction(
        "input.inject_drag",
        "Injects one drag as the events a hand produces: move onto from, press, `slices` moves "
        "up to to, release — all through the same App::dispatchEvent path the pump uses. "
        "Args: {from:{x,y}, to:{x,y}, slices?, button?, warp?}. slices defaults to 8 because a "
        "splitter follows every move and clamps per move. warp (default true) moves the OS "
        "pointer with the stream like input.inject_mouse; pass false to leave the desktop alone. "
        "Returns the corner points it emitted.",
        Json{{"from", {{"type", "object"}}},
             {"to", {{"type", "object"}}},
             {"slices", {{"type", "integer"}}},
             {"button", {{"type", "string"}}},
             {"warp", {{"type", "boolean"}}}},
        [](const Json& args) -> Json {
            App& app = []() -> App& {
                App* current = App::get();
                if (!current) {
                    throw Error("input.inject_drag: app not available");
                }
                return *current;
            }();
            const Json& from = args.at("from");
            const Json& to   = args.at("to");
            const float fromX = from.at("x").get<float>();
            const float fromY = from.at("y").get<float>();
            const float toX   = to.at("x").get<float>();
            const float toY   = to.at("y").get<float>();

            EMouse::T which = EMouse::Left;
            const std::string button = args.value("button", "left");
            if (button == "right") {
                which = EMouse::Right;
            }
            else if (button == "middle") {
                which = EMouse::Middle;
            }
            else if (button != "left") {
                throw Error(std::format("input.inject_drag: unknown button '{}'", button));
            }
            const uint32_t slices = args.value("slices", 8u);

            if (args.value("warp", true)) {
                int winX = 0;
                int winY = 0;
                if (NativeWindowManager* nwm = app.getNativeWindowManager()) {
                    if (INativeWindow* window = nwm->getMainWindow()) {
                        window->getWindowPosition(winX, winY);
                    }
                }
                OsEventPump::warpGlobalMouse(static_cast<float>(winX) + fromX, static_cast<float>(winY) + fromY);
            }

            const auto emitNow = [&app](const Event& event) { app.dispatchEvent(event); };
            OsEventPump::emitMouseDrag(emitNow, fromX, fromY, toX, toY, which, slices);
            return Json{{"from", {{"x", fromX}, {"y", fromY}}},
                        {"to", {{"x", toX}, {"y", toY}}},
                        {"slices", slices}};
        });

    api.registerFunction(
        "input.inject_key",
        "Feeds a key through the same event path as a physical key. "
        "Args: {key, action:'down'|'up'|'hold', frames?}. "
        "Names match the GUI scenario parser (Right, Space, W, ...). "
        "down/up dispatch immediately, so this frame's scripts see them. "
        "hold presses now and releases after `frames` logic frames (frames >= 1).",
        Json{{"key", {{"type", "string"}}},
             {"action", {{"type", "string"}}},
             {"frames", {{"type", "integer"}}}},
        [](const Json& args) -> Json {
            App& app = []() -> App& {
                App* current = App::get();
                if (!current) {
                    throw Error("input.inject_key: app not available");
                }
                return *current;
            }();
            const std::string keyName = args.at("key").get<std::string>();
            const EKey::T key = keyFromName(keyName);
            if (key == EKey::NONE) {
                throw Error(std::format("input.inject_key: unknown key '{}'", keyName));
            }
            const std::string action = args.at("action").get<std::string>();
            const bool bDown = action == "down" || action == "hold";
            const bool bUp   = action == "up";
            if (!bDown && !bUp) {
                throw Error("input.inject_key: action must be 'down', 'up', or 'hold'");
            }
            uint32_t frames = 0;
            if (action == "hold") {
                const auto it = args.find("frames");
                if (it == args.end() || !it->is_number_integer() || it->get<int64_t>() < 1) {
                    throw Error("input.inject_key: hold requires frames >= 1");
                }
                frames = it->get<uint32_t>();
            }

            // This command runs after the frame's poll and before scripts, so a
            // press queued for the next poll would miss this frame. Dispatch
            // now through the same App::dispatchEvent the pump uses.
            const auto emitNow = [&app](const Event& event) { app.dispatchEvent(event); };
            OsEventPump::emitKey(emitNow, key, bDown);
            if (action == "hold") {
                // Release at the poll `frames` boundaries later, after preUpdate
                // has turned this press into a held key.
                OsEventPump::enqueueKey(key, false, frames - 1);
            }
            Json out{
                {"key", keyName},
                {"action", action},
                {"down", app.getInputManager().isKeyPressed(key)},
                {"edge", app.getInputManager().wasKeyPressed(key)},
            };
            if (action == "hold") {
                out["frames"] = frames;
            }
            return out;
        });

    // The script API surface as data: the Lua stub generator reads this. It is the same registry
    // the Lua and JS frontends project, so a stub can never drift from the binding it documents.
    registry.registerFunction(
        "script.apiList",
        "Lists the script module functions: [{module, name, params, types, summary}].",
        Json::object(),
        [](const Json&) -> Json {
            Json functions = Json::array();
            script::forEachModuleFunction([&](const script::ScriptModuleFunction& entry) {
                Json types = Json::array();
                for (const type_index_t type : entry.argumentTypes) {
                    types.push_back(script::typeLabel(type));
                }
                // Names come from the registration docs, or are synthesized as argN when a
                // reflected signature carries no names. Types are always derived from the
                // signature; a type-derived minArity would mis-mark types-only registrations.
                functions.push_back(Json{
                    {"module", entry.module},
                    {"name", entry.name},
                    {"params", script::moduleFunctionParamNames(entry)},
                    {"types", types},
                    {"minArity", script::moduleFunctionMinArity(entry)},
                    {"summary", entry.doc.summary},
                });
            });
            return functions;
        });
}

} // namespace ya
