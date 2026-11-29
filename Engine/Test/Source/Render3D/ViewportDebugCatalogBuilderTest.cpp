#include "Render3D/Debug/ViewportDebugCatalogBuilder.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"
#include "Render3D/Common/RenderViewportSnapshot.h"

#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"

#include <gtest/gtest.h>

#include <array>
#include <memory>

namespace ya
{
namespace
{

/// A shadow target is described by handles, and the catalog only asks a handle
/// whether it exists. Two stubs are therefore enough, and they keep this test
/// off the device: the property under test -- "this set of handles produces
/// these slots" -- is a question no GPU can change.
struct StubImage final : IImage
{
    [[nodiscard]] ImageHandle     getHandle() const override { return {}; }
    [[nodiscard]] uint32_t        getWidth() const override { return 1024; }
    [[nodiscard]] uint32_t        getHeight() const override { return 1024; }
    [[nodiscard]] EFormat::T      getFormat() const override { return EFormat::Undefined; }
    [[nodiscard]] uint32_t        getMipLevels() const override { return 1; }
    [[nodiscard]] uint32_t        getArrayLayers() const override { return 6; }
    [[nodiscard]] EImageUsage::T  getUsage() const override { return {}; }
    [[nodiscard]] EImageLayout::T getCompatibilityLayout() const override { return {}; }
    void                          setDebugName(const std::string&) override {}
};

struct StubImageView final : IImageView
{
    [[nodiscard]] ImageViewHandle getHandle() const override { return {}; }
    void                          setDebugName(const std::string&) override {}
};

/// One shadow map as a strategy publishes it: a depth image, the directional
/// view into it and one light's face views. facesPerLight says how much of the
/// array exists, which is exactly what the catalog's slot list follows.
struct ShadowFixture
{
    std::shared_ptr<StubImage>     directionalImage = std::make_shared<StubImage>();
    std::shared_ptr<StubImage>     pointImage       = std::make_shared<StubImage>();
    std::shared_ptr<StubImage>     spotImage        = std::make_shared<StubImage>();
    std::shared_ptr<StubImageView> directional = std::make_shared<StubImageView>();
    std::array<std::array<std::shared_ptr<StubImageView>, 6>, MAX_POINT_LIGHTS> faces{};
    ShadowMapResources             resources;

    ShadowFixture(uint32_t shadowedLights, uint32_t facesPerLight)
    {
        resources.directionalResource = wrapImageResource(directionalImage, directional, "ShadowFixture.Directional");
        resources.pointResource       = wrapImageResource(pointImage, std::make_shared<StubImageView>(), "ShadowFixture.Point");
        resources.spotResource        = wrapImageResource(spotImage, std::make_shared<StubImageView>(), "ShadowFixture.Spot");
        for (uint32_t lightIndex = 0; lightIndex < shadowedLights && lightIndex < MAX_POINT_LIGHTS; ++lightIndex) {
            for (uint32_t faceIndex = 0; faceIndex < facesPerLight && faceIndex < 6; ++faceIndex) {
                faces[lightIndex][faceIndex]                  = std::make_shared<StubImageView>();
                resources.pointFaceIVs[lightIndex][faceIndex] = faces[lightIndex][faceIndex];
            }
        }
    }
};

ViewportDebugCatalogInput makeForwardInput(const ShadowMapResources* shadowMaps)
{
    ViewportDebugCatalogInput input;
    input.bForwardPipeline                   = true;
    input.debugOutputs.bShadowMappingEnabled = shadowMaps != nullptr;
    input.debugOutputs.shadowMaps            = shadowMaps;
    return input;
}

uint32_t countShadowSlots(const RenderViewportDebugCatalog& catalog)
{
    uint32_t count = 0;
    for (const auto& slot : catalog.slots) {
        if (slot.categoryIndex == 0) {
            ++count;
        }
    }
    return count;
}

} // namespace

/// The directional view and one light's six faces is what the editor addresses
/// individually. Each published view is one slot; a view the strategy does not
/// have is one slot fewer, never a slot that points nowhere.
TEST(ViewportDebugCatalogBuilderTest, PublishesOneSlotPerShadowView)
{
    ShadowFixture fixture(/*shadowedLights=*/1, /*facesPerLight=*/6);

    const auto catalog = buildViewportDebugCatalog(makeForwardInput(&fixture.resources));

    EXPECT_EQ(countShadowSlots(catalog), 1u + 6u);
    ASSERT_EQ(catalog.categories.empty(), false);
    EXPECT_EQ(catalog.categories[0].id, "shadow");

    // The faces are one navigable cubemap, not six unrelated tiles.
    ASSERT_EQ(catalog.groups.size(), 1u);
    EXPECT_EQ(catalog.groups[0].label, "Point Shadow Cubemap");
    EXPECT_EQ(catalog.groups[0].slotCount, 6u);
}

/// A partial shadow map -- shadows off, or a light that is not shadowed -- is
/// fewer slots. It must never be a slot whose view is null.
TEST(ViewportDebugCatalogBuilderTest, SkipsViewsTheStrategyDoesNotHave)
{
    ShadowFixture fixture(/*shadowedLights=*/1, /*facesPerLight=*/3);

    const auto catalog = buildViewportDebugCatalog(makeForwardInput(&fixture.resources));

    EXPECT_EQ(countShadowSlots(catalog), 1u + 3u);
    // Three of six faces is not a cubemap anyone can flip through, so the faces
    // stay individual slots rather than becoming a navigable group.
    EXPECT_TRUE(catalog.groups.empty());
}

TEST(ViewportDebugCatalogBuilderTest, NoShadowResourcesIsNoShadowSlots)
{
    const auto catalog = buildViewportDebugCatalog(makeForwardInput(nullptr));

    EXPECT_EQ(countShadowSlots(catalog), 0u);
    EXPECT_TRUE(catalog.groups.empty());
}

/// The catalog is cached by this digest, so the digest has to answer "did the
/// set of targets change". If a view appearing moved no digest, the panel would
/// keep the older slot list and lose the target.
TEST(ViewportDebugCatalogBuilderTest, DigestFollowsTheSetOfShadowViews)
{
    ShadowFixture withoutFaces(/*shadowedLights=*/0, /*facesPerLight=*/0);
    const size_t before = viewportDebugCatalogSignature(makeForwardInput(&withoutFaces.resources));

    withoutFaces.faces[0][0]                  = std::make_shared<StubImageView>();
    withoutFaces.resources.pointFaceIVs[0][0] = withoutFaces.faces[0][0];
    const size_t after                       = viewportDebugCatalogSignature(makeForwardInput(&withoutFaces.resources));

    EXPECT_NE(before, after);

    // ... and it has to stop moving when nothing changed, or every frame would
    // rebuild the catalog the cache exists to avoid rebuilding.
    EXPECT_EQ(after, viewportDebugCatalogSignature(makeForwardInput(&withoutFaces.resources)));
}

/// An unchanged frame must not re-describe the slots: that is a label format per
/// slot and a rebuilt list for a panel that would show exactly the same thing.
/// The entry is reused as one value, images included.
TEST(ViewportDebugCatalogBuilderTest, CacheReusesSlotsForAnUnchangedFrame)
{
    ShadowFixture fixture(/*shadowedLights=*/1, /*facesPerLight=*/6);
    ViewportDebugCatalogCache cache;

    const auto& first  = cache.get(makeForwardInput(&fixture.resources));
    const auto& second = cache.get(makeForwardInput(&fixture.resources));

    // The same catalog object behind both reads: an unchanged frame did not
    // re-describe the slots.
    ASSERT_NE(first.catalog, nullptr);
    EXPECT_EQ(first.catalog.get(), second.catalog.get());
    EXPECT_EQ(first.images.size(), first.catalog->slots.size());
    EXPECT_EQ(first.images.size(), 1u + 6u);
}

/// A rebuilt resource keeps the shape and swaps the handles. The digest has to
/// move anyway, or the panel would keep showing the images from before it was
/// rebuilt -- which is why it hashes addresses, not just "a handle exists".
TEST(ViewportDebugCatalogBuilderTest, CacheRebuildsWhenTheHandlesBehindTheShapeChange)
{
    ShadowFixture fixture(/*shadowedLights=*/1, /*facesPerLight=*/6);
    ViewportDebugCatalogCache cache;

    const auto&  before        = cache.get(makeForwardInput(&fixture.resources));
    const auto*  beforeCatalog = before.catalog.get();
    const size_t beforeDigest  = viewportDebugCatalogSignature(makeForwardInput(&fixture.resources));

    fixture.faces[0][0]                  = std::make_shared<StubImageView>();
    fixture.resources.pointFaceIVs[0][0] = fixture.faces[0][0];

    const auto& after = cache.get(makeForwardInput(&fixture.resources));

    // A new catalog object, and a digest that moved with the handle behind it.
    EXPECT_NE(beforeCatalog, after.catalog.get());
    EXPECT_NE(beforeDigest, viewportDebugCatalogSignature(makeForwardInput(&fixture.resources)));
}

} // namespace ya
