#pragma once

#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/RenderAttachmentFormats.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/Material/MaterialDescPool.h"
#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Common/ForwardFrameLayouts.h"
#include "Render3D/Common/ForwardFramePayloads.h"
#include "Render3D/Common/ForwardShadingVariant.h"
#include "Render3D/Shadow/Common/ShadowRuntimeState.h"

#include "PBRForward.slang.h"
#include "PhongLit.slang.h"

#include <array>
#include <glm/glm.hpp>

namespace ya
{

struct RenderStageContext;
struct ViewRenderData;
struct IRenderPass;
struct IBuffer;
struct IDescriptorSetLayout;
struct IDescriptorPool;
struct IRender;

class ForwardLitPasses
{
  public:
    using PBRPushConstant = slang_types::PBRForward::PushConstants;
    using PBRFrameUBO     = slang_types::PBRForward::FrameData;
    using PBRLightUBO     = slang_types::PBRForward::LightData;

    using PhongFrameUBO   = slang_types::PhongLit::FrameData;
    using PhongLightUBO   = slang_types::PhongLit::LightData;
    using PhongDebugUBO   = slang_types::PhongLit::DebugData;

    struct PhongModelPC
    {
        glm::mat4 modelMat;
        int32_t   skinningPaletteIndex = -1;
    };

    struct InitDesc
    {
        IRender*                   render = nullptr;
        IRenderPass*               renderPass = nullptr;
        PipelineRenderingInfo      pipelineRenderingInfo = {};
        ShadowRuntimeState         shadowState = {};
        stdptr<IDescriptorSetLayout> skinningDSL;
        stdptr<IDescriptorSetLayout> shadowDSL;
    };

    struct DrawContext
    {
        const RenderStageContext& stageCtx;
        DescriptorSetHandle       environmentLightingDescriptorSet = nullptr;
        DescriptorSetHandle       skyboxDescriptorSet = nullptr;
        DescriptorSetHandle       depthBufferShadowDS = nullptr;
        DescriptorSetHandle       skinningDS = nullptr;
        DescriptorSetHandle       pbrFrameDescriptorSet = nullptr;
        DescriptorSetHandle       phongFrameDescriptorSet = nullptr;
    };

    void init(const InitDesc& desc);
    void destroy();
    void beginFrame();
    /// Build the current frame's PBR/Phong CPU payloads; the pipeline uploads
    /// them through its own frame resource set (FG-701).
    void prepare(const RenderStageContext& ctx, ForwardFramePayloads& outPayloads);
    void refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat);
    /// A transparent pass has one colour target and no depth writes; rebuild the
    /// transparent twins so a pipeline that draws into a different target than
    /// the opaque scene is not left with the opaque formats. No-op before init.
    void refreshTransparentFormats(EFormat::T colorFormat, EFormat::T depthFormat);
    void applyShadowState(const ShadowRuntimeState& shadowState);

    /// The set-0 layout each shading model declares; the frame resource set
    /// allocates its per-view descriptor sets from these (the unlit slot stays
    /// empty here and comes from ForwardUnlitPass).
    [[nodiscard]] ForwardFrameLayouts getFrameLayouts() const
    {
        return ForwardFrameLayouts{.pbrFrame = _pbrFrameDSL, .phongFrame = _phongFrameDSL};
    }

    void drawPBR(const DrawContext& ctx);
    void drawPhong(const DrawContext& ctx);

    /// Blend surfaces: depth test on, depth write off, same shaders.
    void drawTransparentPBR(const DrawContext& ctx);
    void drawTransparentPhong(const DrawContext& ctx);

    [[nodiscard]] PhongDebugUBO& phongDebug() { return _phongDebug; }
    [[nodiscard]] const PhongDebugUBO& phongDebug() const { return _phongDebug; }
    [[nodiscard]] const ShadingPipelineVariant& getPhongStaticVariant() const { return _phongStatic; }
    [[nodiscard]] const ShadingPipelineVariant& getPhongSkinnedVariant() const { return _phongSkinned; }
    [[nodiscard]] const ShadingPipelineVariant& getPBRStaticVariant() const { return _pbrStatic; }
    [[nodiscard]] const ShadingPipelineVariant& getPBRSkinnedVariant() const { return _pbrSkinned; }

  private:
    bool                                         _bTransparentFormatsSet = false;
    EFormat::T                                   _transparentColorFormat = EFormat::Undefined;
    EFormat::T                                   _transparentDepthFormat = EFormat::Undefined;
    void initPBR(const InitDesc& desc);
    void initPhong(const InitDesc& desc);
    void drawPBRImpl(const DrawContext& ctx, bool bTransparent);
    void drawPhongImpl(const DrawContext& ctx, bool bTransparent);
    stdptr<IGraphicsPipeline> createTransparentVariant(const ShadingPipelineVariant& base,
                                                     bool                         bDoubleSided,
                                                     const char*                  label);
    void preparePBR(const RenderStageContext& ctx, PBRFrameUBO& outFrame, PBRLightUBO& outLight);
    void preparePhong(const RenderStageContext& ctx, PhongFrameUBO& outFrame, PhongLightUBO& outLight, PhongDebugUBO& outDebug);
    void preparePBRMaterials(const ViewRenderData& fd);
    void preparePhongMaterials(const ViewRenderData& fd);
    void fillPBRLightFromFrameData(const ViewRenderData& fd, PBRLightUBO& outLight);
    void fillPhongLightFromFrameData(const ViewRenderData& fd, PhongLightUBO& outLight);

    [[nodiscard]] DescriptorImageInfo getDescriptorImageInfo(const TextureBinding& tb) const;

    /// Build the cull-less twin of a lit pipeline from its stored create-info.
    stdptr<IGraphicsPipeline> createDoubleSidedVariant(const ShadingPipelineVariant& base);

    IRender* _render = nullptr;

    stdptr<IDescriptorSetLayout> _pbrFrameDSL;
    stdptr<IDescriptorSetLayout> _pbrResourceDSL;
    stdptr<IDescriptorSetLayout> _pbrParamDSL;
    ShadingPipelineVariant       _pbrStatic;
    ShadingPipelineVariant       _pbrSkinned;
    MaterialDescPool<PBRMaterial, PBRMaterial::ParamUBO> _pbrMatPool;
    bool                                                   _pbrPoolRecreated = false;
    /// Set in prepare when the pool refused its material set; execute must not bind it.
    bool                                                   _pbrPoolRefused   = false;
    bool                                                   _bEnablePBRDiffuseIBL = true;
    bool                                                   _bEnablePBRSpecularIBL = true;

    stdptr<IDescriptorSetLayout> _phongFrameDSL;
    stdptr<IDescriptorSetLayout> _phongResourceDSL;
    stdptr<IDescriptorSetLayout> _phongParamDSL;
    ShadingPipelineVariant       _phongStatic;
    ShadingPipelineVariant       _phongSkinned;

    // Cull state depends on the material, not the shading model; these variants
    // reuse the same layouts as the opaque pipelines.
    stdptr<IGraphicsPipeline> _pbrStaticDoubleSided;
    stdptr<IGraphicsPipeline> _pbrSkinnedDoubleSided;
    stdptr<IGraphicsPipeline> _phongStaticDoubleSided;
    stdptr<IGraphicsPipeline> _phongSkinnedDoubleSided;

    // Transparent twins: identical shader and layout, depth writes disabled.
    stdptr<IGraphicsPipeline> _pbrStaticTransparent;
    stdptr<IGraphicsPipeline> _pbrSkinnedTransparent;
    stdptr<IGraphicsPipeline> _pbrStaticTransparentDoubleSided;
    stdptr<IGraphicsPipeline> _pbrSkinnedTransparentDoubleSided;
    stdptr<IGraphicsPipeline> _phongStaticTransparent;
    stdptr<IGraphicsPipeline> _phongSkinnedTransparent;
    stdptr<IGraphicsPipeline> _phongStaticTransparentDoubleSided;
    stdptr<IGraphicsPipeline> _phongSkinnedTransparentDoubleSided;
    MaterialDescPool<PhongMaterial, PhongMaterial::ParamUBO> _phongMatPool;
    bool                                                     _phongPoolRecreated = false;
    bool                                                     _phongPoolRefused   = false;
    PhongDebugUBO                                            _phongDebug{};

    ShadowRuntimeState      _shadowState{};
    stdptr<IDescriptorSetLayout> _skinningDSL;
};

} // namespace ya
