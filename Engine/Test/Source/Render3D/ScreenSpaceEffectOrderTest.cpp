#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/Stage/IRenderStage.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ya
{
namespace
{

/// An effect that records when it ran and what stream it was handed, and can
/// replace the stream. Enough to pin the walk without a device.
struct RecordingEffect : IScreenSpaceEffect
{
    EScreenSpacePoint           point_  = EScreenSpacePoint::AfterLighting;
    std::string                 name;
    bool                        bEnabled = true;
    std::vector<std::string>*   log = nullptr;
    std::vector<RGTextureHandle>* sawStream = nullptr;
    RGTextureHandle             replacement{};

    [[nodiscard]] EScreenSpacePoint point() const override { return point_; }
    [[nodiscard]] bool isEnabled() const override { return bEnabled; }

    std::optional<RGTextureHandle> appendGraphPasses(ScreenSpaceEffectContext& ctx) override
    {
        if (log != nullptr) {
            log->push_back(name);
        }
        if (sawStream != nullptr) {
            sawStream->push_back(ctx.color);
        }
        if (replacement.isValid()) {
            return replacement;
        }
        return std::nullopt;
    }
};

/// The registry walks only its own point, in registration order, and hands the
/// stream each effect returned to the next one.
TEST(ScreenSpaceEffectOrder, EachPointRunsInRegistrationOrderAndPassesTheStream)
{
    std::vector<std::string>     order;
    std::vector<RGTextureHandle> streams;
    // The context holds the graph by reference, so one has to exist; nothing in
    // this test builds passes, the effects only report the stream they were handed.
    RenderGraph              graph;
    const RenderStageContext stageCtx{};
    ScreenSpaceEffectContext ctx{
        .graph    = graph,
        .stageCtx = stageCtx,
    };

    const RGTextureHandle original{1, 0};
    const RGTextureHandle fromAfter{2, 0};
    const RGTextureHandle fromBefore{3, 0};

    RecordingEffect after1;
    after1.point_     = EScreenSpacePoint::AfterLighting;
    after1.name       = "after1";
    after1.log        = &order;
    after1.sawStream  = &streams;
    after1.replacement = fromAfter;

    RecordingEffect before1;
    before1.point_     = EScreenSpacePoint::BeforeBloom;
    before1.name       = "before1";
    before1.log        = &order;
    before1.sawStream  = &streams;
    before1.replacement = fromBefore;

    RecordingEffect after2;
    after2.point_    = EScreenSpacePoint::AfterLighting;
    after2.name      = "after2";
    after2.log       = &order;
    after2.sawStream = &streams;

    ScreenSpaceEffectRegistry registry;
    registry.add(&after1);
    registry.add(&before1);
    registry.add(&after2);

    const RGTextureHandle afterResult = registry.applyAfterLighting(ctx, original);
    EXPECT_EQ(order, (std::vector<std::string>{"after1", "after2"}));
    EXPECT_EQ(afterResult, fromAfter) << "the stream flows through every effect at the point";
    EXPECT_EQ(streams.at(0), original);
    EXPECT_EQ(streams.at(1), fromAfter) << "the next effect sees the replacement, not the original";

    order.clear();
    streams.clear();
    const RGTextureHandle beforeResult = registry.applyBeforeBloom(ctx, afterResult);
    EXPECT_EQ(order, (std::vector<std::string>{"before1"})) << "the point only runs its own effects";
    EXPECT_EQ(beforeResult, fromBefore);
    ASSERT_EQ(streams.size(), 1u);
    EXPECT_EQ(streams.at(0), fromAfter) << "BeforeBloom starts from what AfterLighting produced";
}

/// A disabled effect is not run at all -- it appends nothing and cannot change
/// the stream. This is what makes "off means structurally absent" true at the
/// registry level, before any pipeline or pass is involved.
TEST(ScreenSpaceEffectOrder, DisabledEffectsAreSkippedAtBothPoints)
{
    std::vector<std::string> order;

    RecordingEffect disabled;
    disabled.point_  = EScreenSpacePoint::AfterLighting;
    disabled.name    = "disabled";
    disabled.bEnabled = false;
    disabled.log     = &order;
    disabled.replacement = RGTextureHandle{9, 0};

    ScreenSpaceEffectRegistry registry;
    registry.add(&disabled);

    RenderGraph              graph;
    const RenderStageContext stageCtx{};
    ScreenSpaceEffectContext ctx{
        .graph    = graph,
        .stageCtx = stageCtx,
    };
    const RGTextureHandle original{4, 0};

    EXPECT_EQ(registry.applyAfterLighting(ctx, original), original);
    disabled.point_ = EScreenSpacePoint::BeforeBloom;
    EXPECT_EQ(registry.applyBeforeBloom(ctx, original), original);
    EXPECT_TRUE(order.empty()) << "a disabled effect must not even be called";
}

/// An empty registry is a no-op at either point: a pipeline with no effects
/// keeps its stream and allocates nothing.
TEST(ScreenSpaceEffectOrder, EmptyRegistryReturnsTheStreamUnchanged)
{
    ScreenSpaceEffectRegistry registry;
    RenderGraph               graph;
    const RenderStageContext  stageCtx{};
    ScreenSpaceEffectContext  ctx{
        .graph    = graph,
        .stageCtx = stageCtx,
    };
    const RGTextureHandle original{5, 0};

    EXPECT_EQ(registry.applyAfterLighting(ctx, original), original);
    EXPECT_EQ(registry.applyBeforeBloom(ctx, original), original);
}

} // namespace
} // namespace ya