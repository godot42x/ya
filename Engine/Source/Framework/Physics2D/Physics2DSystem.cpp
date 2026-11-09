#include "Physics2D/Physics2DSystem.h"

#include "Core/Common/AppState.h"

#include "Core/Delegate.h"
#include "Core/Log.h"
#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"
#include "Scene3D/TransformComponent.h"

// Box2D headers stay inside this translation unit (behind the World pimpl).
#include <box2d/box2d.h>

#include <algorithm>
#include <optional>

namespace ya
{

namespace
{

// Max physics time buffered across frames; above this we drop simulation time
// instead of entering a catch-up spiral after a hitch.
constexpr float kMaxBufferedTime = 0.25f;

b2BodyType toBox2D(EBody2DType type)
{
    switch (type) {
    case EBody2DType::Static:
        return b2_staticBody;
    case EBody2DType::Kinematic:
        return b2_kinematicBody;
    case EBody2DType::Dynamic:
        break;
    }
    return b2_dynamicBody;
}

} // namespace

struct Physics2DSystem::World
{
    b2WorldId                     world     = b2_nullWorldId;
    bool                          bCreated  = false;
    std::vector<Contact2D>        contacts;                 ///< this frame's begin/end events
    std::unordered_map<uint32_t, b2BodyId>      bodyIds;    ///< entity handle -> body
    std::unordered_map<uint64_t, uint32_t>      shapeOwner; ///< packed shape id -> entity handle
    /// Gravity direction; down the world -y, matching screen "up".
    b2Vec2 gravity{0.0f, -9.81f};
};

Physics2DSystem::Physics2DSystem()  = default;
Physics2DSystem::~Physics2DSystem()
{
    shutdown();
}

void Physics2DSystem::init()
{
    if (!_world) {
        _world = std::make_unique<World>();
    }
    if (!_world->bCreated) {
        b2WorldDef def   = b2DefaultWorldDef();
        def.gravity      = _world->gravity;
        _world->world    = b2CreateWorld(&def);
        _world->bCreated = true;
    }
    // Scene lifecycle events drive body cleanup, exactly like the 3D system.
    if (_appStateChangedSource) {
        _onAppStateChangedHandle = _appStateChangedSource->addLambda(
            this, [this](AppState state) { onAppStateChanged(state); });
    }
    if (_sceneManager) {
        _onSceneActivatedHandle = _sceneManager->onSceneActivated.addLambda(
            this, [this](Scene* scene) { onSceneActivated(scene); });
        _onSceneDestroyHandle = _sceneManager->onSceneDestroy.addLambda(
            this, [this](Scene* scene) { onSceneDestroyed(scene); });
    }
}

void Physics2DSystem::shutdown()
{
    clearAllBodies();
    _bodyOwnerScene = nullptr;
    _accumulator    = 0.0f;
    if (_world && _world->bCreated) {
        b2DestroyWorld(_world->world);
        _world->bCreated = false;
    }
    if (_appStateChangedSource && _onAppStateChangedHandle != INVALID_HANDLE) {
        _appStateChangedSource->remove(_onAppStateChangedHandle);
        _onAppStateChangedHandle = INVALID_HANDLE;
    }
    if (_sceneManager) {
        if (_onSceneActivatedHandle != INVALID_HANDLE) {
            _sceneManager->onSceneActivated.remove(_onSceneActivatedHandle);
            _onSceneActivatedHandle = INVALID_HANDLE;
        }
        if (_onSceneDestroyHandle != INVALID_HANDLE) {
            _sceneManager->onSceneDestroy.remove(_onSceneDestroyHandle);
            _onSceneDestroyHandle = INVALID_HANDLE;
        }
    }
}

const std::vector<Contact2D>& Physics2DSystem::contacts() const
{
    static const std::vector<Contact2D> empty;
    return _world ? _world->contacts : empty;
}

entt::registry* Physics2DSystem::adoptActiveScene()
{
    if (!_world || !_world->bCreated) {
        return nullptr;
    }
    // An app-state source that says "stopped" is authoritative: do not adopt a
    // scene only because the manager still has one, or a stopped game would
    // keep creating bodies behind the editor.
    if (_appStateChangedSource && !_bSimulationActive) {
        return nullptr;
    }
    Scene* const scene = _sceneManager ? _sceneManager->getActiveScene() : nullptr;
    if (scene == nullptr) {
        return nullptr;
    }
    if (_bodyOwnerScene != scene) {
        clearAllBodies();
        _bodyOwnerScene = scene;
    }
    return &scene->getRegistry();
}

void Physics2DSystem::syncSceneState()
{
    entt::registry* registry = adoptActiveScene();
    if (registry == nullptr) {
        return;
    }
    // Bodies are created/destroyed and transform edits pushed in before anything
    // reads them. This is the paused-frame half of the contract: there is no
    // step below, but the physics world still matches the scene.
    reconcileBodies(*registry);
    // A frame that does not step has no contacts. Clearing here keeps a stale
    // list from being read as this frame's collisions.
    _world->contacts.clear();
    // Body-authored changes (teleport/impulse) become visible without a step.
    // writebackTransforms skips unchanged x/y, so this is not scene churn.
    writebackTransforms(*registry);
}

void Physics2DSystem::onUpdate(float dt)
{
    entt::registry* registry = adoptActiveScene();
    if (registry == nullptr) {
        return;
    }
    reconcileBodies(*registry);

    _world->contacts.clear();
    // The accumulator is deliberately not reset by syncSceneState: a pause
    // interrupts a sub-step, and resuming must finish it rather than replay the
    // wall time. The same is true of the loop below.
    _accumulator = std::min(_accumulator + dt, kMaxBufferedTime);
    while (_accumulator >= kFixedDeltaTime) {
        b2World_Step(_world->world, kFixedDeltaTime, 4);
        collectContacts();
        _accumulator -= kFixedDeltaTime;
    }

    writebackTransforms(*registry);
}

void Physics2DSystem::onAppStateChanged(AppState state)
{
    _bSimulationActive = (state == AppState::Runtime || state == AppState::Simulation);
    if (!_bSimulationActive) {
        clearAllBodies();
        _bodyOwnerScene = nullptr;
        _accumulator    = 0.0f;
    }
}

void Physics2DSystem::onSceneActivated(Scene* scene)
{
    if (_bodyOwnerScene != nullptr && scene != _bodyOwnerScene) {
        clearAllBodies();
    }
    _bodyOwnerScene = scene;
}

void Physics2DSystem::onSceneDestroyed(Scene* scene)
{
    if (_bodyOwnerScene == scene) {
        clearAllBodies();
        _bodyOwnerScene = nullptr;
    }
}

void Physics2DSystem::reconcileBodies(entt::registry& registry)
{
    if (!_world) {
        return;
    }
    // Destroy a body whose entity lost its transform or rigid body.
    for (auto it = _world->bodyIds.begin(); it != _world->bodyIds.end();) {
        const bool bHasBody =
            registry.all_of<TransformComponent, RigidBody2DComponent>(static_cast<entt::entity>(it->first));
        if (!bHasBody) {
            const uint32_t entityId = it->first;
            // A body's shapes die with it. Drop their owner entries now: keeping
            // packed ids of dead shapes would make shapeOwner grow for the life
            // of the scene and could map a future shape id to the old entity.
            for (auto shapeIt = _world->shapeOwner.begin(); shapeIt != _world->shapeOwner.end();) {
                if (shapeIt->second == entityId) {
                    shapeIt = _world->shapeOwner.erase(shapeIt);
                } else {
                    ++shapeIt;
                }
            }
            b2DestroyBody(it->second);
            it = _world->bodyIds.erase(it);
        } else {
            ++it;
        }
    }
    // Create a body for every entity that has one and no body yet.
    for (auto [handle, transform, body] : registry.view<TransformComponent, RigidBody2DComponent>().each()) {
        const uint32_t id = static_cast<uint32_t>(handle);
        if (_world->bodyIds.contains(id)) {
            continue;
        }
        const glm::vec3 position = transform.getPosition();
        b2BodyDef       def      = b2DefaultBodyDef();
        def.type                 = toBox2D(body.type);
        def.position             = {position.x, position.y};
        def.gravityScale         = body.gravityScale;
        def.fixedRotation        = body.fixedRotation;
        def.linearDamping        = body.linearDamping;
        const b2BodyId bodyId    = b2CreateBody(_world->world, &def);

        if (const Collider2DComponent* collider = registry.try_get<Collider2DComponent>(handle)) {
            b2ShapeDef shapeDef       = b2DefaultShapeDef();
            shapeDef.isSensor         = collider->bSensor;
            // Box2D v3 carries friction/restitution in the surface material.
            shapeDef.material.friction    = collider->friction;
            shapeDef.material.restitution = collider->restitution;
            shapeDef.filter.categoryBits = collider->categoryBits;
            shapeDef.filter.maskBits     = collider->maskBits;
            // Two event channels, and they are not the same switch: a sensor
            // (pressure plate, hazard zone) reports through sensor events --
            // contact events are ignored for sensors entirely -- while a rigid
            // collision reports through contact events. collectContacts reads
            // both, so both flags are set here.
            shapeDef.enableSensorEvents  = true;
            shapeDef.enableContactEvents = true;
            const b2Vec2 offset{collider->offset.x, collider->offset.y};
            b2ShapeId    shapeId{};
            if (collider->shape == ECollider2DShape::Circle) {
                b2Circle circle{offset, std::max(collider->size.x, 0.001f)};
                shapeId = b2CreateCircleShape(bodyId, &shapeDef, &circle);
            } else {
                b2Polygon box = b2MakeOffsetBox(std::max(collider->size.x, 0.001f),
                                                std::max(collider->size.y, 0.001f), offset, b2MakeRot(0.0f));
                shapeId       = b2CreatePolygonShape(bodyId, &shapeDef, &box);
            }
            _world->shapeOwner[b2StoreShapeId(shapeId)] = id;
        }
        _world->bodyIds[id] = bodyId;
    }
}

void Physics2DSystem::writebackTransforms(entt::registry& registry)
{
    if (!_world) {
        return;
    }
    for (auto& [id, bodyId] : _world->bodyIds) {
        const entt::entity handle = static_cast<entt::entity>(id);
        if (!registry.valid(handle)) {
            continue;
        }
        TransformComponent* transform = registry.try_get<TransformComponent>(handle);
        if (transform == nullptr) {
            continue;
        }
        const b2Vec2 position = b2Body_GetPosition(bodyId);
        glm::vec3    current  = transform->getPosition();
        // z is the authoring depth (sprite ordering / 3D occlusion); the body
        // owns only the plane. Writing an unchanged value would still dirty the
        // transform, which matters on a frame that did not step: a paused world
        // syncs bodies every frame and must not churn the whole scene for it.
        if (position.x == current.x && position.y == current.y) {
            continue;
        }
        transform->setPosition({position.x, position.y, current.z});
    }
}

void Physics2DSystem::collectContacts()
{
    if (!_world) {
        return;
    }
    // An entity id is what it is: the first entity a scene creates has id 0, so
    // "no owner" cannot be spelled 0. Resolve through an optional instead, or a
    // contact involving that first entity is silently dropped.
    const auto ownerOf = [this](b2ShapeId shape) -> std::optional<uint32_t> {
        const auto it = _world->shapeOwner.find(b2StoreShapeId(shape));
        if (it == _world->shapeOwner.end()) {
            return std::nullopt;
        }
        return it->second;
    };
    const auto push = [this](const std::optional<uint32_t>& a, const std::optional<uint32_t>& b, bool bBegan) {
        if (!a || !b) {
            return;
        }
        _world->contacts.push_back(Contact2D{.a = *a, .b = *b, .bBegan = bBegan});
    };

    // Sensor overlaps and rigid collisions arrive on separate channels -- Box2D
    // ignores contact events for a sensor, and a sensor is exactly what a
    // pressure plate or a hazard zone is -- so both are read into one list. A
    // gameplay script asks "what began touching me", not "which channel did it
    // come in on".
    const b2SensorEvents sensors = b2World_GetSensorEvents(_world->world);
    for (int i = 0; i < sensors.beginCount; ++i) {
        const b2SensorBeginTouchEvent& e = sensors.beginEvents[i];
        push(ownerOf(e.sensorShapeId), ownerOf(e.visitorShapeId), true);
    }
    for (int i = 0; i < sensors.endCount; ++i) {
        const b2SensorEndTouchEvent& e = sensors.endEvents[i];
        push(ownerOf(e.sensorShapeId), ownerOf(e.visitorShapeId), false);
    }

    const b2ContactEvents events = b2World_GetContactEvents(_world->world);
    for (int i = 0; i < events.beginCount; ++i) {
        const b2ContactBeginTouchEvent& e = events.beginEvents[i];
        push(ownerOf(e.shapeIdA), ownerOf(e.shapeIdB), true);
    }
    for (int i = 0; i < events.endCount; ++i) {
        const b2ContactEndTouchEvent& e = events.endEvents[i];
        push(ownerOf(e.shapeIdA), ownerOf(e.shapeIdB), false);
    }
}

void Physics2DSystem::clearAllBodies()
{
    if (!_world) {
        return;
    }
    for (auto& [id, bodyId] : _world->bodyIds) {
        b2DestroyBody(bodyId);
    }
    _world->bodyIds.clear();
    _world->shapeOwner.clear();
    _world->contacts.clear();
}

void Physics2DSystem::applyImpulse(uint32_t entityId, glm::vec2 impulse)
{
    if (!_world) {
        return;
    }
    const auto it = _world->bodyIds.find(entityId);
    if (it == _world->bodyIds.end() || b2Body_GetType(it->second) != b2_dynamicBody) {
        return;
    }
    b2Body_ApplyLinearImpulseToCenter(it->second, {impulse.x, impulse.y}, true);
}

void Physics2DSystem::setBodyPosition(uint32_t entityId, glm::vec2 position)
{
    if (!_world) {
        return;
    }
    const auto it = _world->bodyIds.find(entityId);
    if (it == _world->bodyIds.end()) {
        return;
    }
    b2Body_SetTransform(it->second, {position.x, position.y}, b2Body_GetRotation(it->second));
}

glm::vec2 Physics2DSystem::bodyVelocity(uint32_t entityId) const
{
    if (!_world) {
        return {0.0f, 0.0f};
    }
    const auto it = _world->bodyIds.find(entityId);
    if (it == _world->bodyIds.end()) {
        return {0.0f, 0.0f};
    }
    const b2Vec2 v = b2Body_GetLinearVelocity(it->second);
    return {v.x, v.y};
}

void Physics2DSystem::setBodyVelocity(uint32_t entityId, glm::vec2 velocity)
{
    if (!_world) {
        return;
    }
    const auto it = _world->bodyIds.find(entityId);
    if (it == _world->bodyIds.end()) {
        return;
    }
    b2Body_SetLinearVelocity(it->second, {velocity.x, velocity.y});
}

} // namespace ya
