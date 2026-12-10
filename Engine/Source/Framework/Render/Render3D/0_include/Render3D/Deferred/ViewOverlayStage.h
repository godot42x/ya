#pragma once

#include "Render3D/Deferred/DeferredAttachmentFormats.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/IndexedTextureSampling.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/Material/UnlitMaterial.h"
#include "Render3D/Pipelines/DebugSkinning.h"
#include "Render3D/Stage/IRenderStage.h"
#include "Render3D/Services/DebugRenderSystem.h"
#include "Render3D/Common/RenderOverlay.h"
#include "Render3D/Common/ViewPassResources.h"

#include "Skybox.slang.h"

#include <functional>
#include <glm/glm.hpp>

namespace ya
{

struct Mesh;
struct BillboardComponent;

/// Deferred viewport overlay stage — Skybox background + SimpleMaterial debug overlay.
///
/// Skybox: View-owned frame UBO (view/proj without translation) + cubemap DS from RenderRuntime.
/// Overlay: push constant only (view/proj/model/colorType), no UBO/DS.
struct YA_RENDER_3D_API ViewOverlayStage : public IRenderStage
{
    struct FrameInputs
    {
        struct BillboardInput
        {
            glm::vec3      worldCenter    = glm::vec3(0.0f);
            glm::vec3      worldDirection = glm::vec3(0.0f, 0.0f, -1.0f);
            glm::vec2      worldSize      = glm::vec2(1.0f);
            glm::vec4      tint           = glm::vec4(1.0f);
            TextureBinding textureBinding{};
            uint32_t       entityId       = 0;
            uint32_t       textureIndex   = 0;
        };

        struct DirectionGizmoInput
        {
            glm::mat4 coneModel     = glm::mat4(1.0f);
            glm::mat4 cylinderModel = glm::mat4(1.0f);
            glm::vec3 lineStart     = glm::vec3(0.0f);
            glm::vec3 lineEnd       = glm::vec3(0.0f);
        };

        struct SkyboxInput
        {
            bool                bAvailable         = false;
            DescriptorSetHandle descriptorSet      = nullptr;
            DescriptorSetHandle frameDescriptorSet = nullptr;
            Mesh*               mesh               = nullptr;
        };

        std::vector<BillboardInput>      billboards{};
        std::vector<DirectionGizmoInput> directionGizmos{};
        SkyboxInput            skybox{};
    };

    using SkyboxFrameUBO = slang_types::Skybox::FrameUBO;

    /// Matches SimpleMaterial.slang: projection*view*model is folded on the CPU, because the three matrices plus
    /// a colour type are 196 bytes and the push-constant budget is a 128-byte range.
    struct OverlayPushConstant
    {
        glm::mat4 mvp       = glm::mat4(1.0f);
        int       colorType = 0;
    };
    static_assert(sizeof(OverlayPushConstant) <= kPushConstantCapacity, "overlay push exceeds the portable budget");

    struct BillboardFrameUBO
    {
        glm::mat4 viewProjection = glm::mat4(1.0f);
        glm::mat4 view           = glm::mat4(1.0f);
    };

    struct BillboardPushConstant
    {
        glm::vec3 worldCenter    = glm::vec3(0.0f);
        uint32_t  textureIndex   = 0;
        glm::vec3 worldDirection = glm::vec3(0.0f, 0.0f, -1.0f);
        uint32_t  _pad0          = 0;
        glm::vec2 worldSize      = glm::vec2(1.0f);
        glm::vec2 _pad1          = glm::vec2(0.0f);
        glm::vec4 tint           = glm::vec4(1.0f);
    };

    /// Matches Misc/EditorWorldGrid.slang. Two rows of viewProjection stand in
    /// for the full matrix so the block stays inside the 128-byte push limit.
    struct WorldGridPushConstant
    {
        glm::mat4 invViewProjection = glm::mat4(1.0f);
        glm::vec4 clipZRow          = glm::vec4(0.0f);
        glm::vec4 clipWRow          = glm::vec4(0.0f);
        glm::vec4 cameraPos         = glm::vec4(0.0f);
    };
    static_assert(sizeof(WorldGridPushConstant) <= kPushConstantCapacity);

    static constexpr EFormat::T LINEAR_FORMAT = EFormat::R16G16B16A16_SFLOAT;
    static constexpr EFormat::T DEPTH_FORMAT  = EFormat::D32_SFLOAT;

    IRender* _render = nullptr;

    // ── Skybox pipeline ──────────────────────────────────────────
    stdptr<IGraphicsPipeline>    _skyboxPipeline;
    stdptr<IPipelineLayout>      _skyboxPPL;
    stdptr<IDescriptorSetLayout> _skyboxFrameDSL;
    stdptr<IDescriptorSetLayout> _skyboxResourceDSL;

    stdptr<IGraphicsPipeline>    _billboardPipeline;
    stdptr<IPipelineLayout>      _billboardPPL;
    indexed_texture::TableLayout _billboardTable;
    stdptr<IDescriptorSetLayout> _billboardFrameDSL;
    stdptr<IDescriptorSetLayout> _billboardTextureDSL;
    Mesh* _billboardMesh = nullptr;

    stdptr<IGraphicsPipeline> _worldGridPipeline;
    stdptr<IPipelineLayout>   _worldGridPPL;
    /// RenderPipelineSettings::bShowWorldGrid, pushed by the pipeline on change.
    bool                      _bShowWorldGrid = true;


    // ── Overlay pipeline (push constant only) ────────────────────
    stdptr<IGraphicsPipeline> _overlayPipeline;
    stdptr<IPipelineLayout>   _overlayPPL;
    int                       _defaultColorType = 0;
    OverlayPushConstant       _overlayPC{};
    Mesh*                     _directionCone = nullptr;
    Mesh*                     _directionCylinder = nullptr;

    DebugRenderSystem*                     _debugRenderSystem = nullptr;
    DebugSkinning                          _debugSkinning;

    // ── IRenderStage ─────────────────────────────────────────────
    ViewOverlayStage() : IRenderStage("ViewportOverlay") {}

    void init(IRender* render, stdptr<IDescriptorSetLayout> skyboxFrameDSL);
    void init(IRender* render) override { init(render, nullptr); }
    void destroy() override;
    /// Submission-scoped PSO / debug-system warmup; the stage holds no
    /// per-View state.
    void beginFrame();
    /// IRenderStage conformance; graph passes must use the parameterized
    /// executeSkybox/executeOverlay overloads.
    void execute(const RenderStageContext& ctx) override;
    void executeSkybox(const RenderStageContext& ctx, const FrameInputs::SkyboxInput& skyboxInput);
    void executeOverlay(const RenderStageContext& ctx, const FrameInputs& frameInputs, const OverlayPassBindings& overlay);
    void updateBillboardTextures(FrameInputs& frameInputs, OverlayPassBindings& overlay);
    void refreshPipelineFormats(const DeferredAttachmentFormats& formats);
    void setDebugRenderSystem(DebugRenderSystem* debugRenderSystem);

    /// The editor world grid: a debug overlay drawn over the colour stream.
    void setShowWorldGrid(bool bShow) { _bShowWorldGrid = bShow; }
    [[nodiscard]] SkyboxFrameUBO buildSkyboxFrameData(const RenderStageContext& ctx) const;
    [[nodiscard]] IGraphicsPipeline* getSkyboxPipeline() const { return _skyboxPipeline.get(); }
    [[nodiscard]] IGraphicsPipeline* getOverlayPipeline() const { return _overlayPipeline.get(); }
    [[nodiscard]] DebugRenderSystem* getDebugRenderSystem() const { return _debugRenderSystem; }
    [[nodiscard]] DebugSkinning&       getDebugSkinning() { return _debugSkinning; }
    [[nodiscard]] const DebugSkinning& getDebugSkinning() const { return _debugSkinning; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBillboardFrameDSL() const { return _billboardFrameDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getBillboardTextureDSL() const { return _billboardTextureDSL; }
    /// The billboard texture table's capacity and encoding, chosen once at init.
    [[nodiscard]] uint32_t billboardTextureCount() const { return _billboardTable.capacity; }

  private:
    void initSkybox(stdptr<IDescriptorSetLayout> skyboxFrameDSL);
    void initOverlay();
    void initBillboards();
    void initWorldGrid();
    uint32_t resolveBillboardTextureIndex(std::vector<TextureBinding>& bindings, const TextureBinding& binding);
    void drawWorldGrid(const RenderStageContext& ctx);
    void drawBillboards(const RenderStageContext& ctx, const FrameInputs& frameInputs, const OverlayPassBindings& overlay);
    void drawSkybox(const RenderStageContext& ctx, const FrameInputs::SkyboxInput& skyboxInput);
    void drawOverlay(const RenderStageContext& ctx, const FrameInputs& frameInputs);
};

} // namespace ya
