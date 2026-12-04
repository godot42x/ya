#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace ya
{
/// Content-keyed derived resources, with the lifetime rule the processors share:
/// an entry survives while its sources are unchanged, and is collected a delay
/// after its last use, so a Scene switch rebuilds nothing that is still warm.
///
/// The key is what the resource was built from, not which Scene asked for it:
/// two Scenes referring to the same sources share one entry.
template <typename Resource>
class DerivedCache
{
  public:
    using Key = std::string;
    /// Runs with the entry about to be forgotten, so a processor can release
    /// what it derived from it before the last reference goes.
    using EvictPass = std::function<void(const std::shared_ptr<Resource>&)>;

    void setEvictPass(EvictPass pass) { _evict = std::move(pass); }

    /// The entry for this key, or null. Does not mark it used: an entry that
    /// turns out unusable must not be kept alive by the attempt.
    [[nodiscard]] std::shared_ptr<Resource> find(const Key& key) const
    {
        const auto it = _entries.find(key);
        return it == _entries.end() ? nullptr : it->second.resource;
    }

    void put(const Key& key, std::shared_ptr<Resource> resource, uint64_t tick)
    {
        if (!resource) {
            return;
        }
        Entry& entry        = _entries[key];
        entry.resource      = std::move(resource);
        entry.lastUsedTick  = tick;
    }

    void touch(const Key& key, uint64_t tick)
    {
        if (const auto it = _entries.find(key); it != _entries.end()) {
            it->second.lastUsedTick = tick;
        }
    }

    /// Drop every entry whose last use is older than the delay.
    void gc(uint64_t tick, uint64_t delayTicks)
    {
        for (auto it = _entries.begin(); it != _entries.end();) {
            if (it->second.lastUsedTick + delayTicks > tick) {
                ++it;
                continue;
            }
            evict(it->second.resource);
            it = _entries.erase(it);
        }
    }

    void clear()
    {
        for (auto& [key, entry] : _entries) {
            (void)key;
            evict(entry.resource);
        }
        _entries.clear();
    }

    template <typename Fn>
    void forEach(Fn&& fn)
    {
        for (auto& [key, entry] : _entries) {
            fn(key, entry.resource);
        }
    }

    [[nodiscard]] std::size_t size() const { return _entries.size(); }

  private:
    struct Entry
    {
        std::shared_ptr<Resource> resource;
        uint64_t                  lastUsedTick = 0;
    };

    void evict(const std::shared_ptr<Resource>& resource)
    {
        if (_evict && resource) {
            _evict(resource);
        }
    }

    std::unordered_map<Key, Entry> _entries;
    EvictPass                      _evict;
};
} // namespace ya
