#include "Render3D/Common/DerivedWork.h"

#include "Scene/Core/Scene.h"

namespace ya
{
namespace derived_work
{
std::vector<uint64_t> instanceIds(std::span<Scene* const> scenes)
{
    std::vector<uint64_t> ids;
    ids.reserve(scenes.size());
    for (const Scene* scene : scenes) {
        if (scene) {
            ids.push_back(scene->getInstanceId());
        }
    }
    return ids;
}

uint64_t instanceId(const Scene& scene)
{
    return scene.getInstanceId();
}

void bind(DerivedSceneWork& work, Scene& scene, uint64_t instanceId)
{
    work.scene      = &scene;
    work.registry   = &scene.getRegistry();
    work.instanceId = instanceId;
}

bool isLive(uint64_t instanceId, const Scene* scene)
{
    return scene != nullptr && Scene::findByInstanceId(instanceId) == scene;
}
} // namespace derived_work

bool DerivedDirtyQueue::enqueue(entt::entity entity)
{
    if (!_members.insert(entity).second) {
        return false;
    }
    _order.push_back(entity);
    return true;
}

void DerivedDirtyQueue::erase(entt::entity entity)
{
    if (_members.erase(entity) == 0) {
        return;
    }
    _order.erase(std::remove(_order.begin(), _order.end(), entity), _order.end());
}

void DerivedDirtyQueue::clear()
{
    _order.clear();
    _members.clear();
}

bool DerivedDirtyQueue::contains(entt::entity entity) const
{
    return _members.contains(entity);
}

bool DerivedDirtyQueue::empty() const
{
    return _order.empty();
}

std::size_t DerivedDirtyQueue::size() const
{
    return _order.size();
}

entt::entity DerivedDirtyQueue::front() const
{
    return _order.front();
}

void DerivedDirtyQueue::popFront()
{
    if (_order.empty()) {
        return;
    }
    _members.erase(_order.front());
    _order.pop_front();
}
} // namespace ya
