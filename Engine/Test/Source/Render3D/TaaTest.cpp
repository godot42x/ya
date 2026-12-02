#include "Render3D/Common/TaaStage.h"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <cmath>

namespace ya
{
namespace
{

constexpr Extent2D kExtent{.width = 480, .height = 320};

glm::vec3 projectToNdc(const glm::mat4& projection, const glm::vec3& viewPosition)
{
    const glm::vec4 clip = projection * glm::vec4(viewPosition, 1.0f);
    return glm::vec3(clip) / clip.w;
}

/// A scene pointer the decisions can compare without building one: the rule only
/// asks "is this the same Scene", so the identity is the value.
const Scene* const kSceneA = reinterpret_cast<const Scene*>(0x1000);
const Scene* const kSceneB = reinterpret_cast<const Scene*>(0x2000);

TaaViewHistory usableHistory()
{
    TaaViewHistory history{};
    history.generation          = 7;
    history.scene               = kSceneA;
    history.extent              = kExtent;
    history.format              = EFormat::R16G16B16A16_SFLOAT;
    history.previousCameraPos   = glm::vec3(0.0f);
    history.previousViewProjection = glm::mat4(1.0f);
    history.writeIndex          = 0;
    history.resolvedFrames      = 3;
    return history;
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════
// Jitter
// ═══════════════════════════════════════════════════════════════════════

/// The jitter is inside one pixel, deterministic per tick, and actually moves
/// between ticks. All three are what makes "the same scene resolves the same
/// image twice" and "the samples cover the pixel" true at the same time.
TEST(TaaJitterTest, StaysInsideOnePixelAndVariesPerTick)
{
    glm::vec2 seen[16];
    for (uint64_t tick = 0; tick < 16; ++tick)
    {
        const TaaJitter jitter = makeTaaJitter(tick, kExtent);
        EXPECT_LE(std::abs(jitter.pixels.x), 0.5f + 1e-6f);
        EXPECT_LE(std::abs(jitter.pixels.y), 0.5f + 1e-6f);
        // NDC is derived from the pixel offset and the View's extent, so the two
        // halves of the struct cannot drift.
        EXPECT_FLOAT_EQ(jitter.ndc.x, jitter.pixels.x * 2.0f / static_cast<float>(kExtent.width));
        EXPECT_FLOAT_EQ(jitter.ndc.y, jitter.pixels.y * 2.0f / static_cast<float>(kExtent.height));

        // Same tick, same offset: the frame is reproducible.
        const TaaJitter again = makeTaaJitter(tick, kExtent);
        EXPECT_EQ(jitter.pixels, again.pixels);

        seen[tick] = jitter.pixels;
    }

    // A sequence that returned one fixed offset would be "inside one pixel" too,
    // and would do nothing a slightly different projection does not already do.
    bool bAnyDifferent = false;
    for (uint64_t tick = 1; tick < 16; ++tick)
    {
        bAnyDifferent = bAnyDifferent || (seen[tick] != seen[0]);
    }
    EXPECT_TRUE(bAnyDifferent);
}

TEST(TaaJitterTest, IgnoresAnEmptyView)
{
    const TaaJitter jitter = makeTaaJitter(3, Extent2D{});
    EXPECT_EQ(jitter.pixels, glm::vec2(0.0f));
    EXPECT_EQ(jitter.ndc, glm::vec2(0.0f));
}

/// The projection shift has to move the perspective divide's result by exactly
/// the NDC offset asked for -- that is the contract every jittered pass relies on,
/// and the one the resolve inverts when it unprojects the depth buffer.
TEST(TaaJitterTest, ShiftsThePerspectiveDivideByTheRequestedNdc)
{
    const glm::mat4 projection = FMath::perspective(glm::radians(60.0f), 1.5f, 0.1f, 100.0f);
    const glm::vec3 viewPoints[] = {
        glm::vec3(0.0f, 0.0f, -1.0f),
        glm::vec3(0.5f, -0.25f, -4.0f),
        glm::vec3(-3.0f, 2.0f, -20.0f),
    };
    const glm::vec2 offsets[] = {
        glm::vec2(0.25f, -0.5f),
        glm::vec2(-0.001f, 0.002f),
    };

    for (const glm::vec2 offset : offsets)
    {
        const glm::mat4 jittered = applyTaaJitter(projection, offset);
        for (const glm::vec3& viewPosition : viewPoints)
        {
            const glm::vec3 base   = projectToNdc(projection, viewPosition);
            const glm::vec3 shifted = projectToNdc(jittered, viewPosition);
            EXPECT_NEAR(shifted.x - base.x, offset.x, 1e-5f);
            EXPECT_NEAR(shifted.y - base.y, offset.y, 1e-5f);
            // The shift is a screen-space move, not a depth change.
            EXPECT_NEAR(shifted.z, base.z, 1e-6f);
        }
    }
}

/// An orthographic projection carries its w in column 3, so the shift has to
/// extend that column as well. This is the branch a single-matrix assumption
/// silently gets wrong.
TEST(TaaJitterTest, ShiftsAnOrthographicProjectionToo)
{
    const glm::mat4 projection = FMath::orthographic(-2.0f, 2.0f, -1.0f, 1.0f, 0.1f, 50.0f);
    const glm::vec2 offset     = glm::vec2(0.125f, -0.375f);
    const glm::mat4 jittered   = applyTaaJitter(projection, offset);

    const glm::vec3 viewPosition(0.5f, -0.25f, -3.0f);
    const glm::vec3 base        = projectToNdc(projection, viewPosition);
    const glm::vec3 shifted     = projectToNdc(jittered, viewPosition);
    EXPECT_NEAR(shifted.x - base.x, offset.x, 1e-5f);
    EXPECT_NEAR(shifted.y - base.y, offset.y, 1e-5f);
}

// ═══════════════════════════════════════════════════════════════════════
// History policy
// ═══════════════════════════════════════════════════════════════════════

TEST(TaaHistoryTest, KeepsAHistoryThatStillDescribesTheFrame)
{
    const TaaViewHistory history  = usableHistory();
    const TaaViewDecision decision = decideTaaHistory(history,
                                                      /*generation=*/7,
                                                      kSceneA,
                                                      kExtent,
                                                      EFormat::R16G16B16A16_SFLOAT,
                                                      glm::vec3(0.5f, 0.0f, 0.0f),
                                                      TaaStage::kDefaultMaxCameraJump);
    EXPECT_TRUE(decision.bValid);
    EXPECT_EQ(decision.reason, ETaaInvalidation::None);
    // This frame writes the slot that was the read slot last frame, and reads the
    // one it wrote: a pure exchange, no copy.
    EXPECT_EQ(decision.writeIndex, 0u);
    EXPECT_EQ(decision.readIndex, 1u);
}

TEST(TaaHistoryTest, DropsTheHistoryForEachNamedReason)
{
    TaaViewHistory history = usableHistory();

    // First use: nothing has ever been resolved.
    TaaViewHistory fresh = history;
    fresh.resolvedFrames = 0;
    EXPECT_EQ(decideTaaHistory(fresh, 7, kSceneA, kExtent, EFormat::R16G16B16A16_SFLOAT,
                               glm::vec3(0.0f), TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::FirstUse);

    // Resized: the stored image no longer lines up with the View.
    EXPECT_EQ(decideTaaHistory(history, 7, kSceneA, Extent2D{.width = 640, .height = 320},
                               EFormat::R16G16B16A16_SFLOAT, glm::vec3(0.0f),
                               TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::Resized);

    // Format changed: same size, different encoding.
    EXPECT_EQ(decideTaaHistory(history, 7, kSceneA, kExtent, EFormat::R8G8B8A8_UNORM,
                               glm::vec3(0.0f), TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::FormatChanged);

    // The View's targets were re-created: a pipeline switch or an attachment-set
    // change. The old history belongs to an image this View no longer owns.
    EXPECT_EQ(decideTaaHistory(history, 8, kSceneA, kExtent, EFormat::R16G16B16A16_SFLOAT,
                               glm::vec3(0.0f), TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::ViewTargetsRecreated);

    // A different Scene.
    EXPECT_EQ(decideTaaHistory(history, 7, kSceneB, kExtent, EFormat::R16G16B16A16_SFLOAT,
                               glm::vec3(0.0f), TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::SceneChanged);

    // The camera cut. Past the threshold the reprojection is no longer "the same
    // shot", so the whole history goes instead of being dragged across the screen.
    EXPECT_EQ(decideTaaHistory(history, 7, kSceneA, kExtent, EFormat::R16G16B16A16_SFLOAT,
                               glm::vec3(TaaStage::kDefaultMaxCameraJump * 2.0f, 0.0f, 0.0f),
                               TaaStage::kDefaultMaxCameraJump)
                  .reason,
              ETaaInvalidation::CameraJump);
}

/// An invalidated history restarts the ping-pong at slot 0 rather than inheriting
/// whichever slot the broken state named: the pattern after a cut is then the same
/// as the pattern after startup, which is what makes the two comparable.
TEST(TaaHistoryTest, ADroppedHistoryRestartsTheExchange)
{
    TaaViewHistory history = usableHistory();
    history.writeIndex     = 1;

    const TaaViewDecision decision = decideTaaHistory(history, 99, kSceneA, kExtent,
                                                      EFormat::R16G16B16A16_SFLOAT, glm::vec3(0.0f),
                                                      TaaStage::kDefaultMaxCameraJump);
    EXPECT_FALSE(decision.bValid);
    EXPECT_EQ(decision.reason, ETaaInvalidation::ViewTargetsRecreated);
    EXPECT_EQ(decision.writeIndex, 0u);
    EXPECT_EQ(decision.readIndex, 1u);
}

/// A threshold of zero means "never invalidate on camera motion", which is what a
/// caller that owns its own cut detection passes.
TEST(TaaHistoryTest, AZeroThresholdDisablesTheCameraJumpRule)
{
    const TaaViewHistory history = usableHistory();
    const TaaViewDecision decision = decideTaaHistory(history, 7, kSceneA, kExtent,
                                                      EFormat::R16G16B16A16_SFLOAT,
                                                      glm::vec3(1.0e6f, 0.0f, 0.0f), 0.0f);
    EXPECT_TRUE(decision.bValid);
}

// ═══════════════════════════════════════════════════════════════════════
// Stage without a device
// ═══════════════════════════════════════════════════════════════════════

TEST(TaaStageTest, StartsDisabledAndReportsItsSettings)
{
    TaaStage stage;
    EXPECT_FALSE(stage.isEnabled());
    EXPECT_FLOAT_EQ(stage.getHistoryBlend(), 0.9f);
    EXPECT_FLOAT_EQ(stage.getVarianceClipGamma(), 1.25f);
    EXPECT_FLOAT_EQ(stage.getMaxCameraJump(), TaaStage::kDefaultMaxCameraJump);

    stage.setEnabled(true);
    stage.setHistoryBlend(2.0f);   // clamped: all history is not a usable filter
    stage.setVarianceClipGamma(-1.0f);
    EXPECT_TRUE(stage.isEnabled());
    EXPECT_LE(stage.getHistoryBlend(), 0.99f);
    EXPECT_FLOAT_EQ(stage.getVarianceClipGamma(), 0.0f);
}

TEST(TaaStageTest, RefusesToAppendWithoutADevice)
{
    TaaStage stage;
    stage.setEnabled(true);
    RenderGraph graph;
    RenderStageContext context{};
    TaaPassContext passContext{
        .graph      = graph,
        .stageCtx   = context,
        .viewId     = 7,
        .viewExtent = kExtent,
    };
    RGTextureHandle resolved{};
    // No render backend, so no PSO and no history images: the caller keeps its
    // stream instead of getting a half-applied effect.
    EXPECT_FALSE(stage.appendGraphPass(passContext, resolved));
    EXPECT_FALSE(resolved.isValid());
    EXPECT_EQ(stage.getAppendedPassCount(), 0u);
}

} // namespace ya
