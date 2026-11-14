#include "Core/Common/AssetRef.h"
#include "AssetRefTestResolver.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/ReflectionSerializer.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

struct FAssetRefJsonHolder
{
    TextureRef texture;
    int32_t    marker = 0;

    YA_REFLECT_BEGIN(FAssetRefJsonHolder)
    YA_REFLECT_FIELD(texture)
    YA_REFLECT_FIELD(marker)
    YA_REFLECT_END()
};

class AssetRefJsonTest : public ::testing::Test
{
  protected:
    void SetUp() override { reflection::DeferredInitializerQueue::instance().executeAll(); }
};

TEST_F(AssetRefJsonTest, ReflectionSerializerUsesTheRegisteredFacet)
{
    FAssetRefJsonHolder holder;
    const AssetId       id = AssetId::generate();
    holder.marker          = 7;
    holder.texture.setAssetId(id, "ProjectContent://Textures/hero_walk.png");

    const nlohmann::json json = ReflectionSerializer::serializeByRuntimeReflection(holder, "FAssetRefJsonHolder");
    EXPECT_EQ(json["texture"]["uuid"], id.toString());
    EXPECT_EQ(json["texture"]["hint"], "ProjectContent://Textures/hero_walk.png");

    FAssetRefJsonHolder again;
    ReflectionSerializer::deserializeByRuntimeReflection(again, json, "FAssetRefJsonHolder");
    EXPECT_EQ(again.texture.getAssetId(), id);
    EXPECT_EQ(again.texture.getHint(), "ProjectContent://Textures/hero_walk.png");
    EXPECT_EQ(again.marker, 7);
}

TEST_F(AssetRefJsonTest, EmptyRefIsAnEmptyObject)
{
    FAssetRefJsonHolder holder;
    const nlohmann::json json = ReflectionSerializer::serializeByRuntimeReflection(holder, "FAssetRefJsonHolder");
    EXPECT_TRUE(json["texture"].is_object());
    EXPECT_TRUE(json["texture"].empty());

    FAssetRefJsonHolder again;
    again.texture.setAssetId(AssetId::generate(), "Content/Textures/old.png");
    ReflectionSerializer::deserializeByRuntimeReflection(again, json, "FAssetRefJsonHolder");
    EXPECT_TRUE(again.texture.getAssetId().isNil());
    EXPECT_TRUE(again.texture.getHint().empty());
}

} // namespace
TEST_F(AssetRefJsonTest, BarePathWithoutResolverHasNoIdentity)
{
    const IAssetRefResolver* previous = getAssetRefResolver();
    setAssetRefResolver(nullptr);
    TextureRef ref;
    testing::internal::CaptureStdout();
    ref.setPath("Content/not-an-asset.png");
    const std::string warning = testing::internal::GetCapturedStdout();
    EXPECT_NE(warning.find("has no identity"), std::string::npos);
    EXPECT_TRUE(ref.getAssetId().isNil());
    EXPECT_FALSE(ref.hasAsset());
    EXPECT_EQ(ref.getHint(), "Content/not-an-asset.png");
    setAssetRefResolver(previous);
}

TEST_F(AssetRefJsonTest, DeclarationWithResolverGetsIdentity)
{
    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    scope(&resolver);
    TextureRef ref;
    ref.setPath("ProjectContent://Textures/known.png");
    EXPECT_TRUE(test::writesIdentity(ref));
    EXPECT_FALSE(ref.getAssetId().isNil());
    EXPECT_TRUE(ref.hasAsset());
}

} // namespace ya
