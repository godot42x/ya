#include "Resource/Core/Meta/AssetIndex.h"

#include <algorithm>
#include <unordered_set>

namespace ya
{

AssetNodeKey AssetNodeKey::ofAsset(const AssetId& id)
{
    return AssetNodeKey(std::variant<AssetId, std::string>(id));
}

AssetNodeKey AssetNodeKey::ofPath(std::string path)
{
    return AssetNodeKey(std::variant<AssetId, std::string>(std::move(path)));
}

bool AssetNodeKey::operator<(const AssetNodeKey& other) const
{
    if (isAsset() != other.isAsset()) {
        return isAsset(); // assets sort before plain paths
    }
    if (isAsset()) {
        return assetId() < other.assetId();
    }
    return path() < other.path();
}

std::size_t AssetNodeKeyHash::operator()(const AssetNodeKey& key) const
{
    if (key.isAsset()) {
        return std::hash<AssetId>{}(key.assetId());
    }
    return std::hash<std::string>{}(key.path()) ^ 0x9e3779b97f4a7c15ULL;
}

void AssetIndex::setDependencies(const AssetNodeKey& owner, Edges dependencies)
{
    std::sort(dependencies.begin(), dependencies.end());
    dependencies.erase(std::unique(dependencies.begin(), dependencies.end()), dependencies.end());

    std::unique_lock lock(_mutex);
    dropReverse(owner);
    _dependencies[owner] = dependencies;
    for (const AssetNodeKey& dependency : _dependencies[owner]) {
        _referencers[dependency].push_back(owner);
    }
}

void AssetIndex::dropReverse(const AssetNodeKey& owner)
{
    const auto found = _dependencies.find(owner);
    if (found == _dependencies.end()) {
        return;
    }
    for (const AssetNodeKey& dependency : found->second) {
        const auto referencers = _referencers.find(dependency);
        if (referencers == _referencers.end()) {
            continue;
        }
        std::vector<AssetNodeKey>& owners = referencers->second;
        owners.erase(std::remove(owners.begin(), owners.end(), owner), owners.end());
        if (owners.empty()) {
            _referencers.erase(referencers);
        }
    }
}

void AssetIndex::remove(const AssetNodeKey& owner)
{
    std::unique_lock lock(_mutex);
    dropReverse(owner);
    _dependencies.erase(owner);
}

AssetIndex::Edges AssetIndex::dependenciesOf(const AssetNodeKey& owner) const
{
    std::shared_lock lock(_mutex);
    const auto found = _dependencies.find(owner);
    return found == _dependencies.end() ? Edges{} : found->second;
}

AssetIndex::Edges AssetIndex::referencersOf(const AssetNodeKey& node) const
{
    std::shared_lock lock(_mutex);
    const auto found = _referencers.find(node);
    if (found == _referencers.end()) {
        return {};
    }
    Edges owners = found->second;
    std::sort(owners.begin(), owners.end());
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
    return owners;
}

std::vector<AssetNodeKey> AssetIndex::closureOf(const Edges& roots) const
{
    std::shared_lock lock(_mutex);
    std::vector<AssetNodeKey>                       result;
    std::unordered_set<AssetNodeKey, AssetNodeKeyHash> visited;
    std::vector<AssetNodeKey>                       pending(roots.begin(), roots.end());

    while (!pending.empty()) {
        const AssetNodeKey node = pending.back();
        pending.pop_back();
        if (!visited.insert(node).second) {
            continue;
        }
        result.push_back(node);
        const auto found = _dependencies.find(node);
        if (found != _dependencies.end()) {
            pending.insert(pending.end(), found->second.begin(), found->second.end());
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<AssetNodeKey> AssetIndex::unreferencedAssets() const
{
    std::shared_lock lock(_mutex);
    std::vector<AssetNodeKey> out;
    for (const auto& [node, edges] : _dependencies) {
        (void)edges;
        if (_referencers.find(node) == _referencers.end()) {
            out.push_back(node);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<AssetNodeKey> AssetIndex::nodes() const
{
    std::shared_lock lock(_mutex);
    std::vector<AssetNodeKey> out;
    out.reserve(_dependencies.size() + _referencers.size());
    for (const auto& [node, edges] : _dependencies) {
        (void)edges;
        out.push_back(node);
    }
    for (const auto& [node, owners] : _referencers) {
        (void)owners;
        out.push_back(node);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::size_t AssetIndex::assetCount() const
{
    return nodes().size();
}

std::size_t AssetIndex::edgeCount() const
{
    std::shared_lock lock(_mutex);
    std::size_t total = 0;
    for (const auto& [owner, edges] : _dependencies) {
        (void)owner;
        total += edges.size();
    }
    return total;
}

void AssetIndex::clear()
{
    std::unique_lock lock(_mutex);
    _dependencies.clear();
    _referencers.clear();
}

} // namespace ya
