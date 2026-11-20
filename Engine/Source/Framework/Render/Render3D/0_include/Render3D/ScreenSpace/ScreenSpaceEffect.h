#pragma once

#include "Core/Api.h"
#include "RHI/RenderDefines.h"
#include "Graph/RenderGraph.h"
#include "Render3D/Stage/IRenderStage.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace ya
{

struct IRender;
class FrameRecording;

/// The pipeline's own declared seam. The point is a value written down in this
/// enum; the pipeline walks the registered effects exactly once per View at
/// that position and nowhere else. An effect owns its own pass, bindings and
/// settings, so adding an effect is one row in the pipeline's list, never an
/// edit to a core pass builder.
enum class EScreenSpacePoint : uint8_t
{
    /// After lighting, before everything that is drawn *on top of* the colour
    /// (skybox / transparent / sprites / entity id). The effect reads the lit
    /// colour plus normal and depth, and may replace the colour stream.
    /// Both pipelines use this one point.
    AfterLighting,

    /// The finished 3D image: opaque and transparent have both been composited,
    /// the colour is still linear HDR, and nothing has been bloomed or
    /// tone-mapped yet. UI overlays are composited *later* (Render2D is a
    /// different stream), so an effect here cannot touch them.
    ///
    /// This is the point for anything that needs the whole scene as one image:
    /// atmosphere, depth of field, a grade that must see every surface. It
    /// exists so those effects stop guessing a position -- the order above is
    /// what the point guarantees, and what the pipeline walks.
    BeforeBloom,
};

/// One View's run of the fixed point, as the effect sees it.
///
/// The context hands over the graph and the handles; it does not hand over
/// policy. `submission` is the frame recording the View is being built into,
/// which is where an effect gets its per-View descriptor sets and UBO slices
/// (the same place the pipeline's own stages get theirs).
struct ScreenSpaceEffectContext
{
    RenderGraph&              graph;
    const RenderStageContext& stageCtx;
    FrameRecording*           submission = nullptr;
    uint64_t                  viewId = 0;
    Extent2D                  viewExtent{};
    /// The current colour stream; an effect may return the replacement, and
    /// everything downstream uses the replacement.
    RGTextureHandle color{};
    /// Depth and normals. A pipeline with no normal attachment leaves `normals`
    /// invalid and the effect reconstructs normals from depth.
    RGTextureHandle depth{};
    RGTextureHandle normals{};
    /// The G-buffer surface-parameter attachment, when the pipeline has one.
    /// Locally RT0 is (position.xyz, roughness), so an effect that wants a
    /// per-pixel material response reads roughness from its alpha; invalid means
    /// "no G-buffer here" (Forward) and the effect falls back to a neutral
    /// material of its own.
    RGTextureHandle surface{};
    /// Whether this View rasterized with a vertically flipped viewport.
    ///
    /// This is a property of how the pipeline drew, not a preference: with a
    /// flipped viewport clip y = +1 lands on the first row, so the attachments
    /// are "y up" while uv is "y down", and an effect converting uv back to clip
    /// space must flip. Carrying it on the context keeps that invariant in one
    /// place instead of duplicating a setting per effect -- a mismatch shows up
    /// as vertical mirroring, never as an error.
    bool bColorStreamVerticallyFlipped = true;
    /// Whether this View asked for the effect's inspectable images. The View's own
    /// frame input: with it off an effect that owns a transient leaves it inside
    /// the graph.
    bool bExportDebugTargets = false;
};

struct IScreenSpaceEffect
{
    virtual ~IScreenSpaceEffect() = default;

    [[nodiscard]] virtual EScreenSpacePoint point() const = 0;
    [[nodiscard]] virtual bool isEnabled() const = 0;

    /// Append the effect's graph passes. The returned handle is the colour
    /// stream downstream should use; `std::nullopt` means "no replacement".
    virtual std::optional<RGTextureHandle> appendGraphPasses(ScreenSpaceEffectContext& ctx) = 0;
};

/// The pipeline's registry: the effects that run at the fixed points, in
/// registration order. It holds pointers the pipeline owns; it never owns them.
class YA_RENDER_3D_API ScreenSpaceEffectRegistry
{
  public:
    void add(IScreenSpaceEffect* effect);
    void clear();

    [[nodiscard]] bool empty() const { return _effects.empty(); }
    [[nodiscard]] std::size_t size() const { return _effects.size(); }

    /// Run the enabled effects registered at one point, in registration order;
    /// each may replace the colour stream for the next one and for everything
    /// after. A point nobody registered at is a no-op that hands the stream
    /// back unchanged.
    [[nodiscard]] RGTextureHandle applyAfterLighting(ScreenSpaceEffectContext& ctx,
                                                     RGTextureHandle           colorStream);
    /// The finished 3D image, still linear HDR: see `EScreenSpacePoint::BeforeBloom`.
    [[nodiscard]] RGTextureHandle applyBeforeBloom(ScreenSpaceEffectContext& ctx,
                                                   RGTextureHandle           colorStream);

  private:
    [[nodiscard]] RGTextureHandle apply(EScreenSpacePoint         point,
                                        ScreenSpaceEffectContext& ctx,
                                        RGTextureHandle           colorStream);

    std::vector<IScreenSpaceEffect*> _effects;
};

} // namespace ya
