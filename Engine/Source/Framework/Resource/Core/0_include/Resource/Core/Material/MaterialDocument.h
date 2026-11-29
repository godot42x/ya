#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetDocumentHeader.h"
#include "Core/Common/AssetId.h"
#include "Core/Common/AssetRef.h"
#include "Core/Reflection/ValueFacets.h"
#include "Core/TypeIndex.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ya
{

struct AssetReferenceWalkResult;
struct FMaterialDocument;

struct YA_RESOURCE_CORE_API MaterialAssetRef : public AssetRef<FMaterialDocument>
{
    YA_REFLECT_BEGIN(MaterialAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    MaterialAssetRef() = default;
    explicit MaterialAssetRef(const std::string& path) : AssetRef<FMaterialDocument>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "material",
            .displayName  = "Select Material",
            .extensions   = {".ya.material.json"},
            .refType      = type_index_v<MaterialAssetRef>,
            .resourceType = type_index_v<FMaterialDocument>,
        };
    }
};

/// One reflected material-family parameter type. The family registry owns the
/// lifetime operations; FInPlaceMaterial stores the real C++ ParamsT instance,
/// never a JSON values blob.
struct FMaterialFamilyDesc
{
    std::string                            name;
    type_index_t                           paramsType = 0;
    std::size_t                            paramsSize = 0;
    std::function<void*()>                 create;
    std::function<void*(const void*)>      clone;
    std::function<void(void*)>             destroy;
    std::function<bool(const void*, const void*)> equals;
};

class YA_RESOURCE_CORE_API FMaterialFamilyRegistry
{
  private:
    std::vector<std::shared_ptr<const FMaterialFamilyDesc>> _families;

  public:
    static FMaterialFamilyRegistry& instance();

    template <typename ParamsT>
    bool registerFamily(std::string_view name, std::string& error)
    {
        return registerFamilyTyped(
            name, type_index_v<ParamsT>, sizeof(ParamsT),
            []() -> void* { return new ParamsT(); },
            [](const void* source) -> void* { return new ParamsT(*static_cast<const ParamsT*>(source)); },
            [](void* value) { delete static_cast<ParamsT*>(value); },
            [](const void* lhs, const void* rhs) {
                return serializeParams(lhs, type_index_v<ParamsT>) ==
                       serializeParams(rhs, type_index_v<ParamsT>);
            },
            error);
    }

    [[nodiscard]] const FMaterialFamilyDesc* find(std::string_view name) const;
    [[nodiscard]] std::vector<const FMaterialFamilyDesc*> families() const;

  private:
    bool registerFamilyTyped(std::string_view name, type_index_t paramsType, std::size_t paramsSize,
                             std::function<void*()> create,
                             std::function<void*(const void*)> clone,
                             std::function<void(void*)> destroy,
                             std::function<bool(const void*, const void*)> equals,
                             std::string& error);
    static nlohmann::json serializeParams(const void* params, type_index_t paramsType);
};

/// One in-place material: family + optional parent + a real reflected ParamsT
/// instance (FPBRFamilyParams / FPhongFamilyParams / FUnlitFamilyParams / ...).
/// Copying deep-clones the params through the family registry.
struct YA_RESOURCE_CORE_API FInPlaceMaterial
{
    std::string       family;
    MaterialAssetRef  parent;
    std::unordered_set<std::string> overriddenFields;

  private:
    std::shared_ptr<void> _params;
    type_index_t          _paramsType = 0;
    mutable uint64_t      _revision  = 0;

  public:
    FInPlaceMaterial() = default;
    FInPlaceMaterial(const FInPlaceMaterial& other);
    FInPlaceMaterial& operator=(const FInPlaceMaterial& other);
    FInPlaceMaterial(FInPlaceMaterial&& other) noexcept = default;
    FInPlaceMaterial& operator=(FInPlaceMaterial&& other) noexcept = default;
    ~FInPlaceMaterial() = default;

    [[nodiscard]] bool hasFamily() const { return !family.empty() && _params != nullptr; }
    [[nodiscard]] type_index_t paramsType() const { return _paramsType; }
    [[nodiscard]] void* paramsData() const { return _params.get(); }

    /// Typed view of the family params. The token must match the registered
    /// family params type; a mismatch returns nullptr instead of reinterpreting
    /// an unrelated layout.
    template <typename ParamsT>
    [[nodiscard]] ParamsT* paramsAs() const
    {
        if (_paramsType != type_index_v<ParamsT>) {
            return nullptr;
        }
        // The returned pointer is writable; mark the material dirty so a
        // runtime cache sees a direct parameter edit even without an editor
        // notification. Reads through this typed view are not on a hot path.
        ++_revision;
        return static_cast<ParamsT*>(_params.get());
    }

    bool setFamily(std::string_view name, std::string& error);
    void reset();

    /// Marks an in-place parameter edit. Runtime material caches use this
    /// revision to skip recomposition while the authored values are unchanged.
    void              touch() { ++_revision; }
    [[nodiscard]] uint64_t revision() const { return _revision; }

  private:
    void adopt(const FMaterialFamilyDesc& desc, void* raw);
};

/// One MeshRenderer material entry. Exactly one source is set: a shared
/// material asset or an in-place material. Documents reject a slot that
/// carries both; the reader never resolves that pair by preferring one.
struct FMaterialSlot
{
    MaterialAssetRef asset;
    FInPlaceMaterial inPlace;

    [[nodiscard]] bool isEmpty() const { return !asset.hasAsset() && !inPlace.hasFamily(); }
    [[nodiscard]] bool hasAsset() const { return asset.hasAsset(); }
    /// True when the slot carries its own material. Served paths: the slot
    /// read reject and write assert (a slot may not carry both sources), the
    /// runtime composer (inline-only slot, or an in-memory asset+override
    /// slot), and the shared-instance decision (an inline override makes the
    /// slot per-slot state, never the instance shared by asset users).
    [[nodiscard]] bool hasInPlace() const { return inPlace.hasFamily(); }
};

struct FMaterialDocument
{
    AssetDocumentHeader header;
    FInPlaceMaterial    material;
};

using FnResolveMaterialDocument = std::function<const FMaterialDocument*(const AssetId&)>;

struct FComposedMaterialParams
{
    type_index_t          paramsType = 0;
    std::shared_ptr<void> storage;

    [[nodiscard]] void* get() const { return storage.get(); }
};

[[nodiscard]] YA_RESOURCE_CORE_API bool composeMaterialEffectiveParams(
    const FInPlaceMaterial& material, const FnResolveMaterialDocument& resolveParent,
    FComposedMaterialParams& out, std::string& error);

[[nodiscard]] YA_RESOURCE_CORE_API nlohmann::json serializeInPlaceMaterialJson(
    const FInPlaceMaterial& material, const FnResolveMaterialDocument& resolveParent = {});
[[nodiscard]] YA_RESOURCE_CORE_API bool deserializeInPlaceMaterialJson(
    FInPlaceMaterial& material, const nlohmann::json& json, std::string& error);

[[nodiscard]] YA_RESOURCE_CORE_API nlohmann::json serializeMaterialSlotJson(const FMaterialSlot& slot);
YA_RESOURCE_CORE_API void deserializeMaterialSlotJson(FMaterialSlot& slot, const nlohmann::json& json);

[[nodiscard]] YA_RESOURCE_CORE_API nlohmann::json serializeMaterialDocumentJson(
    const FMaterialDocument& document, const FnResolveMaterialDocument& resolveParent = {});
[[nodiscard]] YA_RESOURCE_CORE_API bool parseMaterialDocumentJson(
    const nlohmann::json& json, FMaterialDocument& out, std::string& error);

/// Atomically writes one flat material document to a VFS path, creating the
/// parent directory. The document head is written from document.header, so the
/// caller owns identity (new asset: AssetId::generate(); save: the existing id).
[[nodiscard]] YA_RESOURCE_CORE_API bool writeMaterialDocumentFile(
    const FMaterialDocument& document, std::string_view vfsPath,
    const FnResolveMaterialDocument& resolveParent, std::string& error);

struct YA_RESOURCE_CORE_API MaterialDocumentTraits
{
    static std::shared_ptr<FMaterialDocument> parse(const std::string& text, std::string& error);
    static void logCannotRead(const std::string& path);
    static void logInvalid(const std::string& path, const std::string& error);
};

YA_RESOURCE_CORE_API void walkMaterialSlotReferences(const nlohmann::json& json, const std::string& origin,
                                                      AssetReferenceWalkResult& result);

} // namespace ya
