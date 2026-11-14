#include "Core/Common/AssetRefJson.h"

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Log.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/ValueFacets.h"

#include <reflects-core/lib.h>

#include <stdexcept>

namespace ya
{

namespace
{

nlohmann::json encodeAssetRef(const AssetRefBase& ref)
{
    nlohmann::json j = nlohmann::json::object();
    if (ref.getAssetId().isNil()) {
        return j;
    }
    j["uuid"] = ref.getAssetId().toString();
    const std::string path = ref.getPath(); // resolver-refreshed, hint fallback
    if (!path.empty()) {
        j["hint"] = path;
    }
    return j;
}

// The one reader of the reference wire form. A live ref and an offline
// identity read must agree on what a valid reference looks like, so both go
// through here; only the failure channel differs (throw vs bool + error).
bool readRefFields(const nlohmann::json& j, AssetId& id, std::string& hint, std::string& error)
{
    id = AssetId{};
    hint.clear();
    if (!j.is_object()) {
        error = "asset ref must be a JSON object";
        return false;
    }
    if (j.empty()) {
        return true;
    }
    bool hasUuid = false;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const std::string& key = it.key();
        if (key == "uuid") {
            if (!it.value().is_string()) {
                error = "asset ref uuid must be a string";
                return false;
            }
            std::string uuidError;
            if (!AssetId::parse(it.value().get<std::string>(), id, uuidError)) {
                error = "invalid asset ref uuid: " + uuidError;
                return false;
            }
            hasUuid = true;
        }
        else if (key == "hint") {
            if (!it.value().is_string()) {
                error = "asset ref hint must be a string";
                return false;
            }
            hint = it.value().get<std::string>();
        }
        else {
            error = "unexpected asset ref key '" + key + "'";
            return false;
        }
    }
    if (!hasUuid) {
        error = "asset ref missing uuid";
        return false;
    }
    return true;
}

void decodeAssetRef(AssetRefBase& ref, const nlohmann::json& j)
{
    AssetId     id{};
    std::string hint;
    std::string error;
    if (!readRefFields(j, id, hint, error)) {
        throw std::runtime_error(error);
    }
    ref.setAssetId(id, hint);
}

} // namespace

nlohmann::json serializeAssetRefJson(const AssetRefBase& ref)
{
    return encodeAssetRef(ref);
}

void deserializeAssetRefJson(AssetRefBase& ref, const nlohmann::json& json)
{
    decodeAssetRef(ref, json);
}

bool readAssetRefIdentity(const nlohmann::json& json, AssetId& out, std::string& hint, std::string& error)
{
    AssetId     id{};
    std::string readError;
    if (!readRefFields(json, id, hint, readError)) {
        error = std::move(readError);
        return false;
    }
    out  = id;
    error.clear();
    return true;
}

void registerAssetRefJsonFacetNow(type_index_t refType)
{
    // The ref classes register through ClassRegistry; refl::TypeRegistry only
    // holds value types, so a find() check here would silently skip every
    // reflection-backed AssetRef and serialize it as an empty object.
    refl::TypeRegistry::instance().setFacet<reflection::FJsonFacet>(
        refType,
        reflection::FJsonFacet{
            .serialize = [](const void* value) {
                return serializeAssetRefJson(*static_cast<const AssetRefBase*>(value));
            },
            .deserialize = [](void* value, const nlohmann::json& json) {
                deserializeAssetRefJson(*static_cast<AssetRefBase*>(value), json);
            },
        });
}

void registerAssetRefJsonFacet(type_index_t refType)
{
    reflection::deferStaticInit([refType] { registerAssetRefJsonFacetNow(refType); });
}

} // namespace ya
