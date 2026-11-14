// The closure test for D5: a ref type declared entirely in this test must be
// collected from ClassRegistry, get its JSON facet, and resolve through the
// type-indexed resolver without Core naming it anywhere.

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/ReflectionSerializer.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

namespace ya
{
namespace
{

struct SeamAsset
{
    int32_t value = 11;
};

struct SeamAssetRef : AssetRef<SeamAsset>
{
    YA_REFLECT_BEGIN(SeamAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    SeamAssetRef() = default;
    explicit SeamAssetRef(const std::string& path) : AssetRef<SeamAsset>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "SeamAsset",
            .displayName  = "Select Seam Asset",
            .extensions   = {".seam.json"},
            .refType      = type_index_v<SeamAssetRef>,
            .resourceType = type_index_v<SeamAsset>,
        };
    }
};

struct SeamHolder
{
    SeamAssetRef asset;
    int32_t       marker = 5;

    YA_REFLECT_BEGIN(SeamHolder)
    YA_REFLECT_FIELD(asset)
    YA_REFLECT_FIELD(marker)
    YA_REFLECT_END()
};

struct SeamResolver final : IAssetRefResolver
{
    AssetSlot<SeamAsset>             slot;
    mutable std::map<AssetId, std::string> idToPath;
    mutable std::map<std::string, AssetId> pathToId;

    SeamResolver()
    {
        slot.state    = EAssetSlotState::Ready;
        slot.resource = std::make_shared<SeamAsset>();
    }

    AssetSlotHandle acquire(type_index_t refType, const AssetId&) const override
    {
        if (refType == type_index_v<SeamAssetRef>) {
            return AssetHandle<SeamAsset>(&slot, [](const AssetSlot<SeamAsset>*) {});
        }
        return {};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        const auto it = idToPath.find(id);
        return it == idToPath.end() ? std::nullopt : std::optional<std::string>(it->second);
    }

    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        const auto it = pathToId.find(path);
        if (it != pathToId.end()) {
            return it->second;
        }
        const AssetId id = AssetId::generate();
        pathToId[path]  = id;
        idToPath[id]    = path;
        return id;
    }
};

class AssetRefSeamTest : public ::testing::Test
{
  protected:
    void SetUp() override { reflection::DeferredInitializerQueue::instance().executeAll(); }
};

TEST_F(AssetRefSeamTest, TestDeclaredRefIsCollectedAndSerializable)
{
    const std::optional<AssetTypeDesc> desc =
        AssetTypeRegistry::get().findByRefType(type_index_v<SeamAssetRef>);
    ASSERT_TRUE(desc.has_value());
    EXPECT_EQ(desc->name, "SeamAsset");
    EXPECT_EQ(desc->extensions, std::vector<std::string>{".seam.json"});
    EXPECT_TRUE(isAssetRefType(type_index_v<SeamAssetRef>));

    const IAssetRefResolver* previous = getAssetRefResolver();
    SeamResolver             resolver;
    setAssetRefResolver(&resolver);

    SeamHolder holder;
    const AssetId id = resolver.uuidForPath("ProjectContent://Seam/x.seam.json").value();
    holder.asset.setAssetId(id, "ProjectContent://Seam/x.seam.json");
    EXPECT_EQ(holder.asset.getResolveState(), EAssetResolveState::Ready);
    ASSERT_NE(holder.asset.get(), nullptr);
    EXPECT_EQ(holder.asset.get()->value, 11);

    const nlohmann::json json = ReflectionSerializer::serializeByRuntimeReflection(holder, "SeamHolder");
    EXPECT_EQ(json["asset"]["uuid"], id.toString());
    EXPECT_EQ(json["asset"]["hint"], "ProjectContent://Seam/x.seam.json");
    EXPECT_EQ(json["marker"], 5);

    SeamHolder loaded;
    ReflectionSerializer::deserializeByRuntimeReflection(loaded, json, "SeamHolder");
    EXPECT_EQ(loaded.asset.getAssetId(), id);
    EXPECT_EQ(loaded.asset.getHint(), "ProjectContent://Seam/x.seam.json");
    EXPECT_EQ(loaded.asset.getResolveState(), EAssetResolveState::Ready);
    ASSERT_NE(loaded.asset.get(), nullptr);
    EXPECT_EQ(loaded.asset.get()->value, 11);
    EXPECT_EQ(loaded.marker, 5);

    setAssetRefResolver(previous);
}

} // namespace
} // namespace ya
