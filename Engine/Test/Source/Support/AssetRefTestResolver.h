#pragma once

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetRefJson.h"

#include <map>
#include <optional>
#include <string>
#include <utility>

namespace ya::test
{

// Test resolver that maps a path to a stable generated AssetId (and back).
// It hands out no slots: tests that need a bound handle use a slot resolver.
struct FPathIdTestResolver final : IAssetRefResolver
{
    mutable std::map<std::string, AssetId> pathToId;
    mutable std::map<AssetId, std::string> idToPath;

    AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
    {
        const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
        if (!desc || desc->store == nullptr) {
            return {};
        }
        const std::optional<std::string> path = pathForUuid(id);
        return path ? desc->store->acquireErased(*path) : AssetSlotHandle{};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        const auto it = idToPath.find(id);
        return it == idToPath.end() ? std::nullopt : std::optional<std::string>(it->second);
    }
    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        // Mount spellings are the registry's business; two spellings of one
        // file must reach one id, so key the map on the canonical spelling.
        const std::string canonical = canonicalizeAssetPath(path);
        const auto it = pathToId.find(canonical);
        if (it != pathToId.end()) {
            return it->second;
        }
        const AssetId id = AssetId::generate();
        pathToId[canonical] = id;
        idToPath[id]        = canonical;
        return id;
    }
};

// A ref whose uuid is non-nil must actually survive the wire form. A test
// that only compares getPath()/hint cannot see encodeAssetRef() dropping the
// identity, so use this assertion wherever the test claims an asset is bound.
inline bool writesIdentity(const AssetRefBase& ref)
{
    if (ref.getAssetId().isNil()) {
        return false;
    }
    const nlohmann::json json = serializeAssetRefJson(ref);
    return json.is_object() && json.contains("uuid") && json["uuid"] == ref.getAssetId().toString();
}

struct FPathIdTestScope
{
    const IAssetRefResolver* previous = nullptr;
    explicit FPathIdTestScope(const IAssetRefResolver* next) : previous(getAssetRefResolver()) { setAssetRefResolver(next); }
    ~FPathIdTestScope() { setAssetRefResolver(previous); }
};

} // namespace ya::test
