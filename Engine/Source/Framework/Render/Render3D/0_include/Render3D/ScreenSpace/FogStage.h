#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"
#include "Render3D/Stage/IRenderStage.h"
#include "Render3D/Common/FogSettings.h"

#include "ScreenSpace.Fog.slang.h"

namespace ya
{

struct IRender;

/// Distance fog, at `EScreenSpacePoint::BeforeBloom`.
///
/// It runs on the finished 3D image: opaque and transparent already composited,
/// linear HDR, nothing bloomed or tone-mapped. That position is the effect: fog
/// has to be part of what bloom integrates (otherwise distant bright surfaces
/// keep their glow through the fog) and has to be in the values tonemapping
/// compresses (otherwise the fog is applied to an already-compressed image).
/// The UI overlay is composited after this stream exists, in Render2D, so it
/// cannot be touched from here.
///
/// Two approximations, both deliberate:
///
///  1. **Transparent surfaces are fogged by their background.** Transparent
///     geometry normally does not write depth, so the depth buffer holds the
///     opaque surface behind it and the fog distance is that one. A pane of
///     glass therefore takes the air between the camera and the wall behind it.
///     Fixing that needs per-fragment depth from the transparent pass, which is
///     a different change; v1 accepts the approximation.
///  2. **The sky is not fogged, on purpose, and it depends on the skybox not
///     writing depth.** Pixels with no geometry carry the cleared depth value
///     (0.999999+ under this projection) and are skipped, so distant geometry
///     fades toward the fog colour while the sky itself stays. A skybox that
///     starts writing depth would be fogged like any other surface, and this
///     skip condition would silently stop matching what it means.
///
/// Disabled it appends no pass and allocates nothing: the pipeline keeps its
/// colour stream and the graph never sees this stage.
struct YA_RENDER_3D_API FogStage : public IRenderStage, public IScreenSpaceEffect
{
    using FrameData = slang_types::ScreenSpace::Fog::FrameData;

    IRender*                  _render = nullptr;
    stdptr<IGraphicsPipeline> _pipeline;
    stdptr<IPipelineLayout>   _pipelineLayout;
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _inputDSL;

    FogSettings _settings{};
    /// The colour format this stage was last compiled for; the View colour
    /// format is per-View, so the PSO follows it.
    EFormat::T _outputFormat = EFormat::R16G16B16A16_SFLOAT;
    /// Passes appended for the View being built. A disabled stage appends zero,
    /// which is what "structurally absent" means as a number (and what the
    /// test asserts, because an image that happens to match proves less).
    uint32_t _appendedPassCount = 0;

    FogStage() : IRenderStage("Fog") {}

    void init(IRender* render) override;
    void destroy() override;
    void beginFrame();
    void execute(const RenderStageContext& ctx) override;

    /// Refresh the PSO for a View colour format (per-View, like SSR).
    void refreshPipelineFormat(EFormat::T colorFormat);

    /// Single source of truth: the settings struct, mirrored into the stage.
    void setSettings(const FogSettings& settings) { _settings = settings; }
    [[nodiscard]] const FogSettings& getSettings() const { return _settings; }
    [[nodiscard]] uint32_t getAppendedPassCount() const { return _appendedPassCount; }

    /// Explicit values in, generated struct out -- the same seam SSR uses, so no
    /// caller has to guess which fields the shader reads.
    [[nodiscard]] FrameData buildFrameData(const RenderStageContext& ctx, bool bVerticallyFlipped) const;

    bool appendGraphPass(ScreenSpaceEffectContext& ctx, RGTextureHandle& outColor);

    // ── IScreenSpaceEffect ────────────────────────────────────────────
    [[nodiscard]] EScreenSpacePoint point() const override { return EScreenSpacePoint::BeforeBloom; }
    [[nodiscard]] bool isEnabled() const override { return _settings.isActive(); }
    std::optional<RGTextureHandle> appendGraphPasses(ScreenSpaceEffectContext& ctx) override;
};

} // namespace ya