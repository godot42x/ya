#include "Resource/Core/Material/MaterialDocument.h"

#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetDocumentHeader.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Core/Common/AssetDocumentManager.h"
#include "Core/Common/AssetReferenceWalk.h"
#include "Core/Common/AssetRefJson.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/JsonDocument.h"
#include "Core/Log.h"
#include "Core/Os/File.h"
#include "Core/System/VirtualFileSystem.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"

#include <algorithm>
#include <filesystem>
#include <cstddef>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace ya
{

namespace
{

constexpr const char* kMaterialType    = "material";
constexpr uint32_t    kMaterialVersion = 1;

const std::unordered_set<std::string>& reservedFields()
{
    static const std::unordered_set<std::string> fields = {"type", "version", "uuid", "family", "parent"};
    return fields;
}

const Class* paramsClass(type_index_t type)
{
    return ClassRegistry::instance().getClass(type);
}

const Property* findParamsProperty(type_index_t type, const std::string& key)
{
    const Class* cls = paramsClass(type);
    return cls == nullptr ? nullptr : cls->findPropertyRecursive(key);
}

nlohmann::json serializeProperty(const void* params, const Property& property)
{
    return ReflectionSerializer::serializeProperty(params, property);
}

bool validateFamilyName(std::string_view name, std::string& error)
{
    if (name.empty()) {
        error = "material family name must not be empty";
        return false;
    }
    return true;
}

void rejectReservedParams(const Class& cls, std::string_view family, std::string& error)
{
    for (const std::string& key : cls.propertyOrder()) {
        if (reservedFields().contains(key)) {
            error = "material family '" + std::string(family) + "' declares reserved field '" + key + "'";
            return;
        }
    }
}

} // namespace

bool FMaterialFamilyRegistry::registerFamilyTyped(std::string_view name, type_index_t paramsType,
                                                   std::size_t paramsSize,
                                                   std::function<void*()> create,
                                                   std::function<void*(const void*)> clone,
                                                   std::function<void(void*)> destroy,
                                                   std::function<bool(const void*, const void*)> equals,
                                                   std::string& error)
{
    error.clear();
    if (!validateFamilyName(name, error)) {
        return false;
    }
    if (paramsType == 0 || paramsSize == 0 || !create || !clone || !destroy || !equals) {
        error = "material family '" + std::string(name) + "' has no complete reflected params operations";
        return false;
    }
    for (const auto& existing : _families) {
        if (existing->name != name) {
            continue;
        }
        if (existing->paramsType != paramsType) {
            error = "material family '" + std::string(name) + "' is already registered with another params type";
            return false;
        }
        return true;
    }
    if (const Class* cls = paramsClass(paramsType); cls != nullptr) {
        rejectReservedParams(*cls, name, error);
        if (!error.empty()) {
            return false;
        }
    }
    auto desc = std::make_shared<FMaterialFamilyDesc>();
    desc->name       = std::string(name);
    desc->paramsType = paramsType;
    desc->paramsSize = paramsSize;
    desc->create     = std::move(create);
    desc->clone      = std::move(clone);
    desc->destroy    = std::move(destroy);
    desc->equals     = std::move(equals);
    _families.push_back(std::move(desc));
    return true;
}

FMaterialFamilyRegistry& FMaterialFamilyRegistry::instance()
{
    static FMaterialFamilyRegistry registry;
    return registry;
}

const FMaterialFamilyDesc* FMaterialFamilyRegistry::find(std::string_view name) const
{
    for (const auto& family : _families) {
        if (family->name == name) {
            return family.get();
        }
    }
    return nullptr;
}

std::vector<const FMaterialFamilyDesc*> FMaterialFamilyRegistry::families() const
{
    std::vector<const FMaterialFamilyDesc*> out;
    out.reserve(_families.size());
    for (const auto& family : _families) {
        out.push_back(family.get());
    }
    return out;
}

nlohmann::json FMaterialFamilyRegistry::serializeParams(const void* params, type_index_t paramsType)
{
    if (params == nullptr || paramsType == 0) {
        return nlohmann::json::object();
    }
    return ReflectionSerializer::serializeByRuntimeReflection(params, paramsType);
}

void FInPlaceMaterial::adopt(const FMaterialFamilyDesc& desc, void* raw)
{
    const FMaterialFamilyDesc* family = &desc;
    _paramsType = desc.paramsType;
    _params     = std::shared_ptr<void>(raw, [family](void* value) { family->destroy(value); });
}

FInPlaceMaterial::FInPlaceMaterial(const FInPlaceMaterial& other)
    : family(other.family)
    , parent(other.parent)
    , overriddenFields(other.overriddenFields)
    , _revision(other._revision)
{
    if (other.hasFamily()) {
        if (const FMaterialFamilyDesc* desc = FMaterialFamilyRegistry::instance().find(other.family)) {
            adopt(*desc, desc->clone(other._params.get()));
        }
    }
}

FInPlaceMaterial& FInPlaceMaterial::operator=(const FInPlaceMaterial& other)
{
    if (this == &other) {
        return *this;
    }
    FInPlaceMaterial copy(other);
    *this = std::move(copy);
    return *this;
}

bool FInPlaceMaterial::setFamily(std::string_view name, std::string& error)
{
    error.clear();
    if (!validateFamilyName(name, error)) {
        return false;
    }
    const FMaterialFamilyDesc* desc = FMaterialFamilyRegistry::instance().find(name);
    if (desc == nullptr) {
        error = "unknown material family '" + std::string(name) + "'";
        return false;
    }
    if (hasFamily() && family == name) {
        return true;
    }
    family = std::string(name);
    parent = MaterialAssetRef{};
    overriddenFields.clear();
    adopt(*desc, desc->create());
    ++_revision;
    return true;
}

void FInPlaceMaterial::reset()
{
    family.clear();
    parent = MaterialAssetRef{};
    overriddenFields.clear();
    _params.reset();
    _paramsType = 0;
    ++_revision;
}

bool deserializeInPlaceMaterialJson(FInPlaceMaterial& material, const nlohmann::json& json, std::string& error)
{
    error.clear();
    material.reset();
    if (!json.is_object()) {
        error = "material must be a JSON object";
        return false;
    }
    if (!json.contains("family") || !json["family"].is_string() || json["family"].get<std::string>().empty()) {
        error = "in-place material requires a non-empty string family";
        return false;
    }
    if (!material.setFamily(json["family"].get<std::string>(), error)) {
        return false;
    }
    if (json.contains("parent")) {
        if (!json["parent"].is_object()) {
            error = "material parent must be a JSON object";
            return false;
        }
        deserializeAssetRefJson(material.parent, json["parent"]);
        if (!material.parent.hasAsset()) {
            error = "material parent requires a uuid";
            return false;
        }
    }
    const Class* cls = paramsClass(material.paramsType());
    if (cls == nullptr) {
        error = "material family params class is not registered";
        return false;
    }
    try {
        for (auto it = json.begin(); it != json.end(); ++it) {
            if (reservedFields().contains(it.key())) {
                continue;
            }
            const Property* property = cls->findPropertyRecursive(it.key());
            if (property == nullptr) {
                error = "unknown material field '" + it.key() + "' for family '" + material.family + "'";
                return false;
            }
            ReflectionSerializer::deserializeProperty(*property, material.paramsData(), it.value());
            material.overriddenFields.insert(it.key());
        }
    }
    catch (const std::exception& e) {
        error = "invalid material field: " + std::string(e.what());
        return false;
    }
    return true;
}

namespace
{

bool composeEffective(const FInPlaceMaterial& material, const FnResolveMaterialDocument& resolveParent,
                      std::vector<AssetId>& stack, FComposedMaterialParams& out, std::string& error);

/// Base of one instance: the parent document's effective params, or the family
/// defaults when the instance has no parent.
bool composeBase(const FInPlaceMaterial& material, const FnResolveMaterialDocument& resolveParent,
                 std::vector<AssetId>& stack, FComposedMaterialParams& out, std::string& error)
{
    const FMaterialFamilyDesc* family = FMaterialFamilyRegistry::instance().find(material.family);
    if (family == nullptr || !material.hasFamily()) {
        error = "unknown or empty material family '" + material.family + "'";
        return false;
    }
    if (material.parent.hasAsset()) {
        const AssetId parentId = material.parent.getAssetId();
        if (std::find(stack.begin(), stack.end(), parentId) != stack.end()) {
            error = "material parent cycle through '" + parentId.toString() + "'";
            return false;
        }
        const FMaterialDocument* parent = resolveParent ? resolveParent(parentId) : nullptr;
        if (parent == nullptr) {
            error = "material parent '" + parentId.toString() + "' is not loaded";
            return false;
        }
        if (parent->material.family != material.family) {
            error = "material parent family '" + parent->material.family + "' does not match '" + material.family + "'";
            return false;
        }
        stack.push_back(parentId);
        FComposedMaterialParams parentParams;
        if (!composeEffective(parent->material, resolveParent, stack, parentParams, error)) {
            stack.pop_back();
            return false;
        }
        stack.pop_back();
        out.paramsType = family->paramsType;
        out.storage    = std::shared_ptr<void>(family->clone(parentParams.storage.get()),
                                             [family](void* value) { family->destroy(value); });
        return true;
    }

    out.paramsType = family->paramsType;
    out.storage    = std::shared_ptr<void>(family->create(), [family](void* value) { family->destroy(value); });
    return true;
}

/// Applies the fields this instance overrides onto its base. A field counts as
/// overridden when it is listed explicitly or when its value differs from the
/// family default, so programmatic edits are not silently discarded.
bool applyOverrides(const FInPlaceMaterial& material, FComposedMaterialParams& base, std::string& error)
{
    const FMaterialFamilyDesc* family = FMaterialFamilyRegistry::instance().find(material.family);
    const Class* cls = family == nullptr ? nullptr : paramsClass(family->paramsType);
    if (family == nullptr || cls == nullptr || base.storage == nullptr) {
        error = "material family params class is not registered";
        return false;
    }
    const FMaterialFamilyDesc* desc = family;
    void* defaultRaw = desc->create();
    std::shared_ptr<void> defaults(defaultRaw, [desc](void* value) { desc->destroy(value); });
    try {
        for (const std::string& key : cls->propertyOrder()) {
            const Property* property = cls->findPropertyRecursive(key);
            if (property == nullptr) {
                continue;
            }
            const bool explicitOverride = material.overriddenFields.contains(key);
            const bool changed = serializeProperty(material.paramsData(), *property) !=
                                 serializeProperty(defaults.get(), *property);
            if (!explicitOverride && !changed) {
                continue;
            }
            ReflectionSerializer::deserializeProperty(
                *property, base.storage.get(), serializeProperty(material.paramsData(), *property));
        }
    }
    catch (const std::exception& e) {
        error = "invalid material override: " + std::string(e.what());
        return false;
    }
    return true;
}

/// One instance = base (parent document or family defaults) + its overrides.
bool composeEffective(const FInPlaceMaterial& material, const FnResolveMaterialDocument& resolveParent,
                      std::vector<AssetId>& stack, FComposedMaterialParams& out, std::string& error)
{
    if (!composeBase(material, resolveParent, stack, out, error)) {
        return false;
    }
    return applyOverrides(material, out, error);
}

} // namespace

bool composeMaterialEffectiveParams(const FInPlaceMaterial& material,
                                    const FnResolveMaterialDocument& resolveParent,
                                    FComposedMaterialParams& out, std::string& error)
{
    error.clear();
    out = FComposedMaterialParams{};
    std::vector<AssetId> stack;
    return composeEffective(material, resolveParent, stack, out, error);
}

nlohmann::json serializeInPlaceMaterialJson(const FInPlaceMaterial& material,
                                             const FnResolveMaterialDocument& resolveParent)
{
    nlohmann::json out = nlohmann::json::object();
    if (!material.hasFamily()) {
        return out;
    }
    out["family"] = material.family;
    if (material.parent.hasAsset()) {
        out["parent"] = serializeAssetRefJson(material.parent);
    }
    const Class* cls = paramsClass(material.paramsType());
    if (cls == nullptr) {
        return out;
    }

    const FMaterialFamilyDesc* desc = FMaterialFamilyRegistry::instance().find(material.family);
    if (desc == nullptr) {
        return out;
    }

    if (material.parent.hasAsset()) {
        // A parented in-place material is sparse by construction: only fields
        // the user explicitly overrode are written. Unset fields inherit the
        // parent at composition time and must not leak a default value here.
        (void)resolveParent;
        for (const std::string& key : cls->propertyOrder()) {
            if (!material.overriddenFields.contains(key)) {
                continue;
            }
            if (const Property* property = cls->findPropertyRecursive(key)) {
                out[key] = serializeProperty(material.paramsData(), *property);
            }
        }
        return out;
    }

    std::shared_ptr<void> base;
    {
        void* raw = desc->create();
        base      = std::shared_ptr<void>(raw, [desc](void* value) { desc->destroy(value); });
    }

    for (const std::string& key : cls->propertyOrder()) {
        if (reservedFields().contains(key)) {
            continue;
        }
        const Property* property = cls->findPropertyRecursive(key);
        if (property == nullptr) {
            continue;
        }
        const nlohmann::json current = serializeProperty(material.paramsData(), *property);
        const nlohmann::json inherited = serializeProperty(base.get(), *property);
        if (current != inherited) {
            out[key] = current;
        }
    }
    return out;
}

nlohmann::json serializeMaterialSlotJson(const FMaterialSlot& slot)
{
    // A slot has one source. Writing both would create a document the reader
    // rejects, so the write path stops here instead of round-tripping it.
    YA_CORE_ASSERT(!(slot.hasAsset() && slot.hasInPlace()),
                   "MaterialSlot: refusing to serialize a slot with both 'asset' and 'inPlace'");
    nlohmann::json out = nlohmann::json::object();
    if (slot.asset.hasAsset()) {
        out["asset"] = serializeAssetRefJson(slot.asset);
    }
    if (slot.inPlace.hasFamily()) {
        out["inPlace"] = serializeInPlaceMaterialJson(slot.inPlace);
    }
    return out;
}

void deserializeMaterialSlotJson(FMaterialSlot& slot, const nlohmann::json& json)
{
    slot = FMaterialSlot{};
    if (json.is_null() || (json.is_object() && json.empty())) {
        return;
    }
    if (!json.is_object()) {
        throw std::runtime_error("material slot must be a JSON object");
    }
    for (auto it = json.begin(); it != json.end(); ++it) {
        if (it.key() != "asset" && it.key() != "inPlace") {
            throw std::runtime_error("unknown material slot field '" + it.key() + "'");
        }
    }
    if (json.contains("asset")) {
        deserializeAssetRefJson(slot.asset, json["asset"]);
        if (!slot.asset.hasAsset()) {
            throw std::runtime_error("material slot asset requires a uuid");
        }
    }
    if (json.contains("inPlace")) {
        std::string error;
        if (!deserializeInPlaceMaterialJson(slot.inPlace, json["inPlace"], error)) {
            throw std::runtime_error(error);
        }
    }
    if (slot.hasAsset() && slot.hasInPlace()) {
        YA_CORE_ERROR("MaterialSlot: JSON carries both 'asset' and 'inPlace'; the slot has one source");
        throw std::runtime_error("material slot cannot carry both 'asset' and 'inPlace'");
    }
}

nlohmann::json serializeMaterialDocumentJson(const FMaterialDocument& document,
                                              const FnResolveMaterialDocument& resolveParent)
{
    nlohmann::json out = nlohmann::json::object();
    out["type"]    = document.header.type.empty() ? std::string(kMaterialType) : document.header.type;
    out["version"] = document.header.version == 0 ? kMaterialVersion : document.header.version;
    out["uuid"]    = document.header.uuid.toString();
    const nlohmann::json material = serializeInPlaceMaterialJson(document.material, resolveParent);
    for (auto it = material.begin(); it != material.end(); ++it) {
        out[it.key()] = it.value();
    }
    return out;
}

bool parseMaterialDocumentJson(const nlohmann::json& json, FMaterialDocument& out, std::string& error)
{
    out = FMaterialDocument{};
    error.clear();
    if (!json.is_object()) {
        error = "material document must be a JSON object";
        return false;
    }
    if (!json.contains("type") || !json["type"].is_string() || json["type"] != kMaterialType) {
        error = "material document type must be 'material'";
        return false;
    }
    if (!json.contains("version") || !json["version"].is_number_integer() ||
        json["version"].get<int64_t>() != kMaterialVersion) {
        error = "material document version must be 1";
        return false;
    }
    if (!json.contains("uuid") || !json["uuid"].is_string()) {
        error = "material document requires a string uuid";
        return false;
    }
    AssetId uuid{};
    std::string uuidError;
    if (!AssetId::parse(json["uuid"].get<std::string>(), uuid, uuidError)) {
        error = "invalid material document uuid: " + uuidError;
        return false;
    }
    if (!deserializeInPlaceMaterialJson(out.material, json, error)) {
        return false;
    }
    out.header.type    = kMaterialType;
    out.header.version = kMaterialVersion;
    out.header.uuid    = uuid;
    return true;
}

void walkMaterialSlotReferences(const nlohmann::json& json, const std::string& origin,
                                AssetReferenceWalkResult& result)
{
    if (!json.is_object() || json.empty()) {
        return;
    }
    if (json.contains("asset") && json.contains("inPlace")) {
        result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, origin,
                                 "material slot cannot carry both 'asset' and 'inPlace'"});
        return;
    }
    if (json.contains("asset")) {
        AssetId uuid;
        std::string hint;
        std::string error;
        if (!readAssetRefIdentity(json["asset"], uuid, hint, error) || uuid.isNil()) {
            result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, origin + ".asset",
                                     error.empty() ? "missing material asset uuid" : error});
        }
        else {
            result.references.push_back(AssetEdgeDeclaration{
                .kind = EAssetEdgeKind::Asset, .uuid = uuid, .origin = origin + ".asset",
                .expectedType = "material"});
        }
    }
    if (!json.contains("inPlace") || !json["inPlace"].is_object()) {
        return;
    }
    const nlohmann::json& inPlace = json["inPlace"];
    if (inPlace.contains("parent")) {
        AssetId uuid;
        std::string hint;
        std::string error;
        if (!readAssetRefIdentity(inPlace["parent"], uuid, hint, error) || uuid.isNil()) {
            result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, origin + ".inPlace.parent",
                                     error.empty() ? "missing material parent uuid" : error});
        }
        else {
            result.references.push_back(AssetEdgeDeclaration{
                .kind = EAssetEdgeKind::Asset, .uuid = uuid, .origin = origin + ".inPlace.parent",
                .expectedType = "material"});
        }
    }
    if (!inPlace.contains("family") || !inPlace["family"].is_string()) {
        return;
    }
    const FMaterialFamilyDesc* family =
        FMaterialFamilyRegistry::instance().find(inPlace["family"].get<std::string>());
    if (family == nullptr) {
        result.issues.push_back({EAssetDeclarationIssue::UnregisteredSchema, origin + ".inPlace.family",
                                 "material family is not registered"});
        return;
    }
    nlohmann::json params = nlohmann::json::object();
    for (auto it = inPlace.begin(); it != inPlace.end(); ++it) {
        if (!reservedFields().contains(it.key())) {
            params[it.key()] = it.value();
        }
    }
    const AssetReferenceWalkResult nested =
        walkReflectedAssetReferences(params, family->paramsType, origin + ".inPlace");
    result.references.insert(result.references.end(), nested.references.begin(), nested.references.end());
    result.issues.insert(result.issues.end(), nested.issues.begin(), nested.issues.end());
}

bool writeMaterialDocumentFile(const FMaterialDocument& document, std::string_view vfsPath,
                               const FnResolveMaterialDocument& resolveParent, std::string& error)
{
    error.clear();
    if (vfsPath.empty()) {
        error = "material path is empty";
        return false;
    }
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        error = "no virtual file system";
        return false;
    }
    const std::filesystem::path hostPath = vfs->translatePath(std::string(vfsPath));
    if (hostPath.empty()) {
        error = "material path '" + std::string(vfsPath) + "' has no host mapping";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(hostPath.parent_path(), ec);
    if (ec) {
        error = "cannot create material directory: " + ec.message();
        return false;
    }
    const nlohmann::json json = serializeMaterialDocumentJson(document, resolveParent);
    const std::string text = json.dump(2) + "\n";
    std::string writeError;
    if (Os::writeFileAtomically(hostPath, text, writeError) != Os::EFileWriteResult::Written) {
        error = writeError.empty() ? "cannot write material document" : writeError;
        return false;
    }
    AssetTypeRegistry::get().invalidatePath(std::string(vfsPath));
    return true;
}

std::shared_ptr<FMaterialDocument> MaterialDocumentTraits::parse(const std::string& text, std::string& error)
{
    reflection::ensureRegistryReady();
    registerBuiltinMaterialFamilies();
    error.clear();
    nlohmann::json json;
    if (!parseJsonDocument(text, json, error)) {
        return nullptr;
    }
    auto document = std::make_shared<FMaterialDocument>();
    if (!parseMaterialDocumentJson(json, *document, error)) {
        return nullptr;
    }
    return document;
}

void MaterialDocumentTraits::logCannotRead(const std::string& path)
{
    YA_CORE_ERROR("MaterialDocument: cannot read '{}'", path);
}

void MaterialDocumentTraits::logInvalid(const std::string& path, const std::string& error)
{
    YA_CORE_ERROR("MaterialDocument: '{}' is not a valid material: {}", path, error);
}

namespace
{

nlohmann::json serializeMaterialSlotThunk(const void* value)
{
    return serializeMaterialSlotJson(*static_cast<const FMaterialSlot*>(value));
}

void deserializeMaterialSlotThunk(void* value, const nlohmann::json& json)
{
    deserializeMaterialSlotJson(*static_cast<FMaterialSlot*>(value), json);
}

AssetDependencyProducerResult produceMaterialDocumentReferences(const AssetDependencyProducerInput& input)
{
    AssetDependencyProducerResult result;
    std::string error;
    const std::shared_ptr<FMaterialDocument> document = MaterialDocumentTraits::parse(input.source, error);
    if (!document) {
        result.issues.push_back({EAssetDeclarationIssue::MalformedDocument, {}, error});
        return result;
    }
    FMaterialSlot slot;
    slot.inPlace = document->material;
    AssetReferenceWalkResult walk;
    walkMaterialSlotReferences(serializeMaterialSlotJson(slot), {}, walk);
    result.edges  = std::move(walk.references);
    result.issues = std::move(walk.issues);
    return result;
}

struct FMaterialDocumentFacetRegistration
{
    FMaterialDocumentFacetRegistration()
    {
        reflection::deferStaticInit([] {
            refl::TypeRegistry::instance().registerType<FMaterialSlot>("FMaterialSlot");
            reflection::registerJsonFacet<FMaterialSlot>(&serializeMaterialSlotThunk,
                                                          &deserializeMaterialSlotThunk);
            reflection::registerAssetReferenceFacet<FMaterialSlot>(&walkMaterialSlotReferences);
            AssetTypeRegistry::registerDocument<FMaterialDocument, MaterialDocumentTraits, MaterialAssetRef>(1);
            if (!hasAssetDependencyProducer(".ya.material.json")) {
                registerAssetDependencyProducer(".ya.material.json", &produceMaterialDocumentReferences);
            }

        });
    }
};

const FMaterialDocumentFacetRegistration g_materialDocumentFacetRegistration;

} // namespace

} // namespace ya
