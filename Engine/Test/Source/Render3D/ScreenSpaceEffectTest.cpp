#include "Graph/RenderGraphImportUtils.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/ScreenSpace/SSRStage.h"
#include "Render3D/Deferred/DeferredRenderPipeline.h"

#include <gtest/gtest.h>

namespace ya
{

namespace
{

/// Owner-side backing for a graph import. The graph asserts that every imported
/// texture has an owner-provided image and view, so a pass-count assertion needs
/// real (if inert) ones -- no device is involved.
class PlainTestImage final : public IImage
{
  public:
    PlainTestImage(std::string label, EFormat::T format)
        : _label(std::move(label))
        , _format(format)
    {}

    ImageHandle     getHandle() const override { return ImageHandle{reinterpret_cast<void*>(0x31)}; }
    uint32_t        getWidth() const override { return 8; }
    uint32_t        getHeight() const override { return 8; }
    EFormat::T      getFormat() const override { return _format; }
    uint32_t        getMipLevels() const override { return 1; }
    uint32_t        getArrayLayers() const override { return 1; }
    EImageUsage::T  getUsage() const override { return EImageUsage::ColorAttachment | EImageUsage::Sampled; }
    EImageLayout::T getCompatibilityLayout() const override { return EImageLayout::ShaderReadOnlyOptimal; }
    void            setDebugName(const std::string& name) override { _label = name; }

  private:
    std::string _label;
    EFormat::T  _format = EFormat::Undefined;
};

class PlainTestImageView final : public IImageView
{
  public:
    PlainTestImageView(IImage* image, uint32_t layerCount)
    {
        _image = image;
        _subresourceRange = ImageSubresourceRange{
            .aspectMask     = EImageAspect::Color,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = layerCount,
        };
    }

    ImageViewHandle getHandle() const override { return ImageViewHandle{reinterpret_cast<void*>(0x32)}; }
    EFormat::T      getFormat() const override { return _image ? _image->getFormat() : EFormat::Undefined; }
    void            setDebugName(const std::string&) override {}
};

RGTextureHandle importBackedTestTexture(RenderGraph& graph, std::string label, EFormat::T format)
{
    auto image = std::make_shared<PlainTestImage>(label, format);
    auto view  = std::make_shared<PlainTestImageView>(image.get(), 1);
    auto resource      = std::make_shared<ImageResource>();
    resource->image        = image;
    resource->defaultView  = view;
    return graph.importTexture(makeImportedTextureDesc(resource, label, EImageLayout::ShaderReadOnlyOptimal));
}

} // namespace

/// The pipeline's own View-setup hook is where the fixed point runs, so the
/// enable gate is asserted by calling it with a graph and counting the passes
/// around the call.
class DeferredRenderPipelineTestAccess
{
  public:
    /// The pipeline's own registry -- the same list the view build walks, so
    /// the test registers where the pipeline would and does not build a second
    /// one that nothing reads.
    static ScreenSpaceEffectRegistry& screenSpaceEffects(DeferredRenderPipeline& pipeline)
    {
        return pipeline._screenSpaceEffects;
    }

    static RGTextureHandle applyAfterLightingScreenSpaceEffects(DeferredRenderPipeline& pipeline,
                                                               RenderGraph& graph,
                                                               const RenderStageContext& stageCtx,
                                                               FrameRecording* submission,
                                                               const DeferredFrameGraphResources& graphResources,
                                                               uint64_t viewId,
                                                               Extent2D viewExtent,
                                                               bool bExportDebugTargets = false)
    {
        return pipeline.applyAfterLightingScreenSpaceEffects(graph, stageCtx, submission, graphResources, viewId, viewExtent,
                                                              bExportDebugTargets);
    }
};

namespace
{

/// A minimal stand-in for a real screen-space effect: it records that the fixed
/// point ran it, and it hands back a different colour stream so the walk's
/// "replace the stream" contract is observable without a device.
class RecordingScreenSpaceEffect final : public IScreenSpaceEffect
{
  public:
    RecordingScreenSpaceEffect(EScreenSpacePoint point, bool bEnabled)
        : _point(point)
        , _bEnabled(bEnabled)
    {}

    /// What the effect saw when the walk ran it. Copied out because the
    /// context itself holds references and only lives for the walk.
    struct Observation
    {
        uint64_t        viewId = 0;
        Extent2D        viewExtent{};
        RGTextureHandle color{};
    };

    uint32_t                   appends = 0;
    RGTextureHandle            replacement{};
    std::optional<Observation> seen{};
    /// Append a real graph pass, the way every real effect does at the point.
    bool bAppendRealPass = false;

    void setEnabled(bool bEnabled) { _bEnabled = bEnabled; }

    [[nodiscard]] EScreenSpacePoint point() const override { return _point; }
    [[nodiscard]] bool             isEnabled() const override { return _bEnabled; }

    std::optional<RGTextureHandle> appendGraphPasses(ScreenSpaceEffectContext& ctx) override
    {
        ++appends;
        seen = Observation{.viewId = ctx.viewId, .viewExtent = ctx.viewExtent, .color = ctx.color};
        if (bAppendRealPass) {
            // One raster pass over the colour stream the walk handed over --
            // the shape every real effect at this point has.
            const auto output     = ctx.color;
            const auto viewExtent = ctx.viewExtent;
            ctx.graph.addPass(
                "ScreenSpaceEffectTest Pass",
                [output, viewExtent](RGPassBuilder& passBuilder) {
                    passBuilder.declareRaster({
                        .renderArea = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(viewExtent.width, viewExtent.height)},
                        .layerCount = 1,
                        .colors     = {{.color = output,
                                        .loadOp      = EAttachmentLoadOp::Load,
                                        .storeOp     = EAttachmentStoreOp::Store,
                                        .finalLayout = EImageLayout::ShaderReadOnlyOptimal}},
                    });
                });
        }
        if (!replacement.isValid()) {
            return std::nullopt;
        }
        return replacement;
    }

  private:
    EScreenSpacePoint _point;
    bool              _bEnabled;
};

} // namespace

/// The point is the enum plus one walk: a registered+enabled AfterLighting
/// effect runs and may replace the colour stream, and an effect that is
/// disabled or registered at a different point is not run at all.
TEST(ScreenSpaceEffectTest, PointRunsOnlyEnabledEffectsAtAfterLightingAndAcceptsTheirReplacement)
{
    RenderGraph graph;
    RenderStageContext stageCtx{};
    ScreenSpaceEffectContext ctx{
        .graph      = graph,
        .stageCtx   = stageCtx,
        .viewId     = 7,
        .viewExtent = {.width = 320, .height = 240},
        .color      = RGTextureHandle{.index = 1, .generation = 1},
        .depth      = RGTextureHandle{.index = 2, .generation = 1},
        .normals    = RGTextureHandle{.index = 3, .generation = 1},
    };

    RecordingScreenSpaceEffect disabled(EScreenSpacePoint::AfterLighting, false);
    RecordingScreenSpaceEffect enabled(EScreenSpacePoint::AfterLighting, true);

    ScreenSpaceEffectRegistry registry;
    registry.add(&disabled);
    registry.add(&enabled);
    ASSERT_EQ(registry.size(), 2u);

    const RGTextureHandle original = ctx.color;
    const RGTextureHandle replaced = RGTextureHandle{.index = 4, .generation = 2};
    enabled.replacement            = replaced;

    const RGTextureHandle colorStream = registry.applyAfterLighting(ctx, original);

    EXPECT_EQ(disabled.appends, 0u);
    EXPECT_EQ(enabled.appends, 1u);
    EXPECT_EQ(colorStream, replaced);
    EXPECT_EQ(ctx.color, replaced);
    ASSERT_TRUE(enabled.seen.has_value());
    EXPECT_EQ(enabled.seen->viewId, 7u);
    EXPECT_EQ(enabled.seen->viewExtent.width, 320u);
    EXPECT_EQ(enabled.seen->viewExtent.height, 240u);
    EXPECT_EQ(enabled.seen->color, original);
}

/// No replacement means the stream is simply passed through; and an effect
/// registered at a point the walk is not running is skipped even when enabled.
TEST(ScreenSpaceEffectTest, KeepsTheColourStreamWhenNothingReplacesIt)
{
    RenderGraph             graph;
    RenderStageContext      stageCtx{};
    const RGTextureHandle   original = RGTextureHandle{.index = 5, .generation = 3};
    ScreenSpaceEffectContext ctx{
        .graph      = graph,
        .stageCtx   = stageCtx,
        .color      = original,
        .depth      = RGTextureHandle{.index = 6, .generation = 3},
        .normals    = RGTextureHandle{.index = 7, .generation = 3},
    };

    RecordingScreenSpaceEffect passthrough(EScreenSpacePoint::AfterLighting, true);
    ScreenSpaceEffectRegistry  registry;
    registry.add(&passthrough);

    EXPECT_EQ(registry.applyAfterLighting(ctx, original), original);
    EXPECT_EQ(passthrough.appends, 1u);
    EXPECT_EQ(ctx.color, original);

    ScreenSpaceEffectRegistry emptyRegistry;
    EXPECT_EQ(emptyRegistry.applyAfterLighting(ctx, original), original);
    EXPECT_EQ(passthrough.appends, 1u);
}

/// The deferred pipeline's default is the gate's other half: default off. The
/// registration and the switch are covered by
/// `ScreenSpaceEffectTest.PointRunsOnlyEnabledEffectsAtAfterLightingAndAcceptsTheirReplacement`
/// for the walk itself; this pins the default that makes the parity fingerprint
/// a no-op.
TEST(SSRStageTest, IsOffByDefaultAndRegisteredOnlyOnceTheStageIsInitialized)
{
    SSRStage stage;
    EXPECT_FALSE(stage.isEnabled());
    EXPECT_EQ(stage.point(), EScreenSpacePoint::AfterLighting);
    EXPECT_EQ(stage.getAppendedPassCount(), 0u);

    // Enable/disable is the gate the walk reads; no device is needed for it.
    stage.setEnabled(true);
    EXPECT_TRUE(stage.isEnabled());

    DeferredRenderPipeline pipeline;
    const auto             defaults = pipeline.buildSettingsSnapshot();
    EXPECT_FALSE(defaults.bSSREnabled);
    EXPECT_FALSE(pipeline.isSSREnabled());
    // Before initStages there is no device object, so nothing is registered.
    EXPECT_EQ(pipeline.getScreenSpaceEffectCount(), 0u);

    auto requested        = defaults;
    requested.bSSREnabled = true;
    pipeline.requestSettings(requested);
    EXPECT_TRUE(pipeline.resolveSettings().bSSREnabled);
}

/// The enable gate, observed on the real walk the deferred pipeline calls:
/// "the point inserted a pass when on and not when off" is exactly the graph's
/// pass count around the same call, because appending a pass is the effect's
/// only work at that point.
TEST(ScreenSpaceEffectTest, DeferredAfterLightingWalkInsertsThePassOnlyWhenTheEffectIsEnabled)
{
    RenderGraph              graph;
    RenderStageContext       stageCtx{};
    DeferredFrameGraphResources resources{};
    resources.textures.viewColor    = importBackedTestTexture(graph, "test.ViewColor", EFormat::R16G16B16A16_SFLOAT);
    resources.textures.gBufferColors[1] = importBackedTestTexture(graph, "test.GBuffer1", EFormat::R16G16B16A16_SFLOAT);
    resources.textures.gBufferDepth = importBackedTestTexture(graph, "test.Depth", EFormat::D32_SFLOAT);

    const RGTextureHandle originalColor = resources.textures.viewColor;
    const uint32_t        passesBefore  = static_cast<uint32_t>(graph.getPasses().size());

    // Off: the pipeline registers the effect, the walk still runs it, and it
    // appends nothing.
    RecordingScreenSpaceEffect effect(EScreenSpacePoint::AfterLighting, false);
    effect.bAppendRealPass = true;

    DeferredRenderPipeline pipeline;
    DeferredRenderPipelineTestAccess::screenSpaceEffects(pipeline).add(&effect);
    ASSERT_EQ(pipeline.getScreenSpaceEffectCount(), 1u);
    const auto colorOff = DeferredRenderPipelineTestAccess::applyAfterLightingScreenSpaceEffects(
        pipeline, graph, stageCtx, nullptr, resources, 3, Extent2D{.width = 8, .height = 8});

    EXPECT_EQ(effect.appends, 0u);
    EXPECT_EQ(graph.getPasses().size(), passesBefore);
    EXPECT_EQ(colorOff, originalColor);

    // On: the same call appends exactly one pass and reports the colour stream
    // downstream must use.
    effect.setEnabled(true);
    const auto colorOn = DeferredRenderPipelineTestAccess::applyAfterLightingScreenSpaceEffects(
        pipeline, graph, stageCtx, nullptr, resources, 3, Extent2D{.width = 8, .height = 8});

    EXPECT_EQ(effect.appends, 1u);
    EXPECT_EQ(graph.getPasses().size(), passesBefore + 1u);
    EXPECT_EQ(colorOn, originalColor);
}

} // namespace ya
