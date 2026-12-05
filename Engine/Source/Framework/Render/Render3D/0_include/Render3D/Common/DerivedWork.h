#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Core/Api.h"
#include "entt/entt.hpp"

namespace ya
{
struct Scene;

/// What every derived-resource processor keeps per Scene.
///
/// The instance id is the identity, not the address: the allocator hands a
/// freshly loaded Scene the storage a destroyed one just released, and work
/// keyed by address would answer for a Scene it never prepared.
struct DerivedSceneWork
{
    Scene*          scene      = nullptr;
    entt::registry* registry   = nullptr;
    uint64_t        instanceId = 0;
    bool            bSeeded    = false;
};

namespace derived_work
{
/// The instance ids these Scenes answer to today, skipping nulls.
std::vector<uint64_t> instanceIds(std::span<Scene* const> scenes);

uint64_t instanceId(const Scene& scene);

void bind(DerivedSceneWork& work, Scene& scene, uint64_t instanceId);

/// Whether this is still the live Scene carrying that instance id.
bool isLive(uint64_t instanceId, const Scene* scene);
} // namespace derived_work

/// One channel's dirty entities: one entry per entity, in the order each
/// became dirty. Every channel used to keep this pair by hand.
class YA_RENDER_3D_API DerivedDirtyQueue
{
  public:
    /// Adds the entity unless it is already queued; returns whether it was.
    bool enqueue(entt::entity entity);

    void erase(entt::entity entity);
    void clear();

    [[nodiscard]] bool         contains(entt::entity entity) const;
    [[nodiscard]] bool         empty() const;
    [[nodiscard]] std::size_t  size() const;
    [[nodiscard]] entt::entity front() const;

    void popFront();

  private:
    std::deque<entt::entity>         _order;
    std::unordered_set<entt::entity> _members;
};

/// One processor's per-Scene work, keyed by Scene instance id.
///
/// This owns the three things each derived processor used to re-implement:
/// dropping the Scenes a tick does not name, the one seed pass per Scene, and
/// resolving a bus callback's registry to its work without dereferencing a
/// Scene that is already gone.
template <typename Work>
class DerivedSceneWorkSet
{
  public:
    static_assert(std::is_base_of_v<DerivedSceneWork, Work>,
                  "Work must derive from DerivedSceneWork");

    /// Runs for a Scene's first prepare: the components that predate the bus.
    using SeedPass = std::function<void(Work&)>;
    /// Runs before a Scene's work is dropped, so a processor can release what it holds.
    using DropPass = std::function<void(Work&)>;

    void setSeedPass(SeedPass pass) { _seed = std::move(pass); }
    void setDropPass(DropPass pass) { _drop = std::move(pass); }

    /// Drop every Scene this tick does not name, then ensure and seed each
    /// one it does. Naming a Scene twice still yields one entry.
    void prepare(std::span<Scene* const> scenes)
    {
        const std::vector<uint64_t> named = derived_work::instanceIds(scenes);
        for (auto it = _work.begin(); it != _work.end();) {
            if (std::ranges::find(named, it->first) != named.end()) {
                ++it;
                continue;
            }
            if (_drop) {
                _drop(it->second);
            }
            it = _work.erase(it);
        }
        for (Scene* scene : scenes) {
            if (!scene) {
                continue;
            }
            Work& work = ensure(*scene);
            if (!work.bSeeded) {
                work.bSeeded = true;
                if (_seed) {
                    _seed(work);
                }
            }
        }
    }

    Work& ensure(Scene& scene)
    {
        // try_emplace, not operator[]: Work may be move-only (a TerrainProcessor::SceneWork
        // owns an observer token), and operator[] has to be able to copy-assign a value on
        // some container implementations. try_emplace constructs in place either way.
        Work& work = _work.try_emplace(derived_work::instanceId(scene)).first->second;
        if (!work.scene) {
            derived_work::bind(work, scene, derived_work::instanceId(scene));
        }
        return work;
    }

    [[nodiscard]] Work* find(const Scene& scene)
    {
        const auto it = _work.find(derived_work::instanceId(scene));
        return it == _work.end() ? nullptr : &it->second;
    }

    [[nodiscard]] const Work* find(const Scene& scene) const
    {
        const auto it = _work.find(derived_work::instanceId(scene));
        return it == _work.end() ? nullptr : &it->second;
    }

    /// The work owning this registry, or null once its Scene is gone. A dead
    /// Scene's registry address can be handed to the next Scene, so liveness
    /// is checked against the instance id before the address is trusted.
    [[nodiscard]] Work* findByRegistry(const entt::registry* registry)
    {
        if (!registry) {
            return nullptr;
        }
        for (auto& [instanceId, work] : _work) {
            if (work.registry == registry && derived_work::isLive(instanceId, work.scene)) {
                return &work;
            }
        }
        return nullptr;
    }

    template <typename Fn>
    void forEach(Fn&& fn)
    {
        for (auto& [instanceId, work] : _work) {
            (void)instanceId;
            fn(work);
        }
    }

    void clear()
    {
        for (auto& [instanceId, work] : _work) {
            (void)instanceId;
            if (_drop) {
                _drop(work);
            }
        }
        _work.clear();
    }

    [[nodiscard]] bool        empty() const { return _work.empty(); }
    [[nodiscard]] std::size_t size() const { return _work.size(); }

    [[nodiscard]] std::unordered_map<uint64_t, Work>& work() { return _work; }

    // Movable, not copyable: _work holds Work values, which may be move-only, and the
    // seed/drop passes are bound to this instance's processor.
    DerivedSceneWorkSet() = default;
    DerivedSceneWorkSet(DerivedSceneWorkSet&&) noexcept = default;
    DerivedSceneWorkSet& operator=(DerivedSceneWorkSet&&) noexcept = default;
    DerivedSceneWorkSet(const DerivedSceneWorkSet&) = delete;
    DerivedSceneWorkSet& operator=(const DerivedSceneWorkSet&) = delete;

  private:
    std::unordered_map<uint64_t, Work> _work;

    SeedPass _seed;
    DropPass _drop;
};
} // namespace ya
