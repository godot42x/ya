#pragma once

#include "Render3D/Common/ViewPassResources.h"
#include "Render3D/Stage/IRenderStage.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/IndexedTextureSampling.h"
#include "RHI/IndexedTextureSampling.h"

#include "Sprite2DWorld.slang.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace ya
{

class FrameRecording;
struct Mesh;

/// Scene sprite stage: draws the View's authored sprites (`Sprite2DComponent`
/// candidates) as world-space quads, inside the scene graph's own color and
/// depth attachments.
///
/// A sprite is transform-oriented: its quad lies on the entity's local XY
/// plane, so rotating the entity turns the quad. A camera-facing quad is a
/// billboard and stays in ViewOverlayStage.
///
/// One pipeline for every sprite: alpha blend, depth test `LessOrEqual`,
/// depth writes off. 3D opaque geometry can cover a sprite; sprites cover
/// each other only by the painter order already on the candidate list.
/// `a < 0.01` is discarded in the shader as an early-out, not a second
/// policy. Running inside the scene graph (after opaque geometry, before
/// bloom) is what shares the scene's color and depth -- it is not an overlay
/// on the finished image.
///
/// The stage holds no per-View state: candidates arrive through
/// `RenderStageContext::frameData`, and the View's bindings are allocated by the
/// pipeline recording it.
struct YA_RENDER_3D_API Sprite2DStage : public IRenderStage
{
    using FrameData = slang_types::Sprite2DWorld::FrameData;
    using Instance  = slang_types::Sprite2DWorld::SpriteInstance;

    /// The table's capacity and encoding, chosen once at init from the device's
    /// indexed-texture budget. The descriptor set, the generated shader capacity
    /// and the batch planner all read this one layout.
    [[nodiscard]] uint32_t textureTableSize() const { return _tableLayout.capacity; }

    Sprite2DStage() : IRenderStage("SceneSprites") {}

    void init(IRender* render) override;
    void destroy() override;
    /// IRenderStage conformance; graph passes must use executeSprites.
    void execute(const RenderStageContext& ctx) override;

    /// Record this View's sprites. They come from the View's bucket on
    /// `ctx.frameData`, so recording never walks the Scene's ECS.
    void executeSprites(const RenderStageContext& ctx, const Sprite2DPassBindings& bindings);

    /// Plan this View's batches, upload the instance buffer, and write one
    /// texture table per batch. Called while the View's resources are allocated
    /// -- before the graph is built, because a descriptor set must not be
    /// written while recording. The instance buffer and the descriptor-set
    /// pool grow here, outside that recording.
    void updateTextures(FrameRecording& submission, const ViewRenderData& frameData, Sprite2DPassBindings& bindings);

    /// Rebuild the sprite pipelines against the View's attachment formats.
    void refreshPipelineFormats(EFormat::T colorFormat, EFormat::T depthFormat);

    /// Same convention as the scene's other viewport passes (GBuffer, skybox):
    /// sprites must land in the orientation the depth buffer was rendered in.

    [[nodiscard]] static FrameData buildFrameData(const RenderStageContext& ctx);
    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameDSL() const { return _frameDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getTextureDSL() const { return _textureDSL; }

  private:
    struct TextureSetFlight
    {
        std::vector<DescriptorSetHandle> sets;
        uint32_t                         cursor     = 0;
        uint64_t                         frameToken = 0;
        bool                             bHasToken  = false;
    };

    [[nodiscard]] GraphicsPipelineCreateInfo makePipelineCreateInfo() const;
    [[nodiscard]] DescriptorSetHandle acquireTextureSet(FrameRecording& submission);
    void drawSprites(const RenderStageContext& ctx, const Sprite2DPassBindings& bindings);

    IRender* _render = nullptr;

    indexed_texture::TableLayout _tableLayout;
    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _textureDSL;
    stdptr<IPipelineLayout>      _pipelineLayout;
    stdptr<IGraphicsPipeline>    _pipeline;
    std::unique_ptr<FrameUploadArena> _instanceUploads;
    std::vector<TextureSetFlight>     _textureSetFlights;
    Mesh* _quadMesh            = nullptr;
};

} // namespace ya
