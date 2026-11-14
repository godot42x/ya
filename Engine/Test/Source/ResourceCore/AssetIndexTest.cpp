#include "Resource/Core/Meta/AssetIndex.h"
#include "Core/Common/AssetId.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <vector>

using ya::AssetId;
using ya::AssetIndex;
using ya::AssetNodeKey;

namespace
{
AssetNodeKey asset()
{
    return AssetNodeKey::ofAsset(AssetId::generate());
}

AssetIndex::Edges sorted(std::initializer_list<AssetNodeKey> keys)
{
    AssetIndex::Edges edges(keys);
    std::sort(edges.begin(), edges.end());
    return edges;
}
} // namespace

TEST(AssetIndexTest, ForwardAndReverseAgreeOnADiamond)
{
    const AssetNodeKey a = asset();
    const AssetNodeKey b = asset();
    const AssetNodeKey c = asset();
    const AssetNodeKey d = asset();

    AssetIndex index;
    index.setDependencies(a, {b, c});
    index.setDependencies(b, {d});
    index.setDependencies(c, {d});

    EXPECT_EQ(index.dependenciesOf(a), sorted({b, c}));
    EXPECT_EQ(index.referencersOf(d), sorted({b, c}));
    EXPECT_TRUE(index.referencersOf(a).empty());
    EXPECT_EQ(index.assetCount(), 4u);
    EXPECT_EQ(index.edgeCount(), 4u);
}

TEST(AssetIndexTest, RescanReplacesEdgesAndDropsOldReverse)
{
    const AssetNodeKey owner = asset();
    const AssetNodeKey oldTarget = asset();
    const AssetNodeKey newTarget = asset();

    AssetIndex index;
    index.setDependencies(owner, {oldTarget, oldTarget}); // duplicates collapse
    EXPECT_EQ(index.edgeCount(), 1u);

    index.setDependencies(owner, {newTarget});
    EXPECT_EQ(index.dependenciesOf(owner), sorted({newTarget}));
    EXPECT_TRUE(index.referencersOf(oldTarget).empty());
    EXPECT_EQ(index.referencersOf(newTarget), sorted({owner}));
}

TEST(AssetIndexTest, RemoveDropsForwardAndReverseButKeepsIncomingEdges)
{
    const AssetNodeKey a = asset();
    const AssetNodeKey b = asset();
    const AssetNodeKey c = asset();

    AssetIndex index;
    index.setDependencies(a, {b});
    index.setDependencies(b, {c});

    index.remove(b);
    EXPECT_TRUE(index.dependenciesOf(b).empty());
    EXPECT_TRUE(index.referencersOf(c).empty());
    EXPECT_EQ(index.referencersOf(b), sorted({a})); // a still names b honestly
}

TEST(AssetIndexTest, ClosureIsCycleSafeAndSorted)
{
    const AssetNodeKey a = asset();
    const AssetNodeKey b = asset();
    const AssetNodeKey c = asset();

    AssetIndex index;
    index.setDependencies(a, {b});
    index.setDependencies(b, {c});
    index.setDependencies(c, {a});

    EXPECT_EQ(index.closureOf({a}), sorted({a, b, c}));
    EXPECT_EQ(index.closureOf({b}), sorted({a, b, c}));
}

TEST(AssetIndexTest, UnreferencedNodesAreThePackerRoots)
{
    const AssetNodeKey scene = asset();
    const AssetNodeKey atlas = asset();
    const AssetNodeKey title = asset();

    AssetIndex index;
    index.setDependencies(scene, {atlas, title});

    EXPECT_EQ(index.unreferencedAssets(), sorted({scene}));
}

TEST(AssetIndexTest, NonAssetPathKeysCoexistWithAssetKeys)
{
    const AssetNodeKey owner = asset();
    const AssetNodeKey luaModule = AssetNodeKey::ofPath("Engine://Content/Lua/Class.lua");

    ASSERT_FALSE(luaModule.isAsset());
    ASSERT_TRUE(owner.isAsset());
    EXPECT_NE(owner, luaModule);

    AssetIndex index;
    index.setDependencies(owner, {luaModule});

    EXPECT_EQ(index.dependenciesOf(owner), sorted({luaModule}));
    EXPECT_EQ(index.referencersOf(luaModule), sorted({owner}));
    EXPECT_EQ(index.assetCount(), 2u);
    EXPECT_EQ(index.unreferencedAssets(), sorted({owner}));
}
