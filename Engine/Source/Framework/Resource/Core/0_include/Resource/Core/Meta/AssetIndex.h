#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"

#include <cstddef>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace ya
{

// Node identity in the dependency graph: a typed asset (AssetId) or a plain
// non-asset path (Lua module, shader, font, glTF .bin). Assets are keyed by
// identity; non-assets only ever appear as path literals. Two spellings of the
// same file must be canonically equal before reaching the index.
class YA_RESOURCE_CORE_API AssetNodeKey
{
  public:
    static AssetNodeKey ofAsset(const AssetId& id);
    static AssetNodeKey ofPath(std::string path);

    [[nodiscard]] bool isAsset() const { return std::holds_alternative<AssetId>(_value); }
    [[nodiscard]] const AssetId&    assetId() const { return std::get<AssetId>(_value); }   // pre: isAsset()
    [[nodiscard]] const std::string& path() const { return std::get<std::string>(_value); } // pre: !isAsset()

    bool operator==(const AssetNodeKey& other) const { return _value == other._value; }
    bool operator!=(const AssetNodeKey& other) const { return !(*this == other); }
    bool operator<(const AssetNodeKey& other) const;

  private:
    explicit AssetNodeKey(std::variant<AssetId, std::string> value) : _value(std::move(value)) {}
    std::variant<AssetId, std::string> _value;
};

struct AssetNodeKeyHash
{
    std::size_t operator()(const AssetNodeKey& key) const;
};

// The dependency graph: who references whom. One authority for edges.
//
// Forward edges are SET by whoever knows them (a format parser, the reflection
// walk, an importer); the reverse table is derived here and never written from
// outside. Only forward edges are ever declared; everything else is computed.
//
// This is deliberately not a catalog: it holds no kind, no path<->uuid mapping
// and no file contents -- that is AssetRegistry's job. Node keys are AssetId for
// assets and a non-asset path otherwise.
class YA_RESOURCE_CORE_API AssetIndex
{
  public:
    using Edges = std::vector<AssetNodeKey>;

    // Replace the forward edges of `owner` (a rescan must not accumulate old
    // edges). Duplicate edges are collapsed; order does not matter.
    void setDependencies(const AssetNodeKey& owner, Edges dependencies);

    // Forget `owner`'s forward edges and drop it from every reverse list. Edges
    // that other nodes still point at `owner` are kept: the owner may be gone
    // from disk, but those edges still name it honestly.
    void remove(const AssetNodeKey& owner);

    [[nodiscard]] Edges dependenciesOf(const AssetNodeKey& owner) const;
    [[nodiscard]] Edges referencersOf(const AssetNodeKey& node) const;

    // Everything reachable from `roots` (roots included); cycle-safe; sorted.
    [[nodiscard]] std::vector<AssetNodeKey> closureOf(const Edges& roots) const;

    // Nodes that no edge references: the packer roots. Sorted.
    [[nodiscard]] std::vector<AssetNodeKey> unreferencedAssets() const;

    // Every known node (owners and the targets only others name), sorted.
    [[nodiscard]] std::vector<AssetNodeKey> nodes() const;

    [[nodiscard]] std::size_t assetCount() const;
    [[nodiscard]] std::size_t edgeCount() const;
    void                      clear();

  private:
    void dropReverse(const AssetNodeKey& owner);

    mutable std::shared_mutex _mutex;
    std::unordered_map<AssetNodeKey, Edges, AssetNodeKeyHash>                    _dependencies;
    std::unordered_map<AssetNodeKey, std::vector<AssetNodeKey>, AssetNodeKeyHash> _referencers;
};

} // namespace ya
