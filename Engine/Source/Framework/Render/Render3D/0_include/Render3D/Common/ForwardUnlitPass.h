#pragma once

#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/RenderAttachmentFormats.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/Material/MaterialDescPool.h"
#include "Render3D/Common/ForwardShadingVariant.h"
#include "Render3D/Material/UnlitMaterial.h"

#include "Unlit.slang.h"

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

class ForwardUnlitPass
{
  public:
    using UnlitFrameUBO = slang_types::Unlit::FrameUBO;

    struct UnlitPC
    {
        alignas(16) glm::mat4 modelMatrix{1.0f};
        alignas(4) int32_t    skinningPaletteIndex = -1;
    };

    struct InitDesc
    {
        IRender*                     render = nullptr;
        IRenderPass*                 renderPass = nullptr;
        PipelineRenderingInfo        pipelineRenderingInfo = {};
        stdptr<IDescriptorSetLayout> skinningDSL;
    };

    struct DrawContext
    {
        const RenderStageContext& stageCtx;
        DescriptorSetHandle       skinningDS = nullptr;
        DescriptorSetHandle       unlitFrameDescriptorSet = nullptr;
    };

    void init(const InitDesc& desc);
    void destroy();
    void beginFrame();
    /// Build the current frame's Unlit CPU payload; the pipeline uploads it
    /// through its own frame resource set (FG-701).
    void prepare(const RenderStageContext& ctx, UnlitFrameUBO& outFrame);
    void refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat);
    /// Rebuild the transparent twins for a single-colour target; no-op before init.
    void refreshTransparentFormats(EFormat::T colorFormat, EFormat::T depthFormat);
    void draw(const DrawContext& ctx);
    /// Blend surfaces: depth test on, depth write off, same shader.
    void drawTransparent(const DrawContext& ctx);
    /// The set-0 layout the unlit shader declares; the pipeline's frame resource
    /// set allocates its per-view descriptor set from it.
    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameLayout() const { return _unlitFrameDSL; }
    [[nodiscard]] const ShadingPipelineVariant& getStaticVariant() const { return _unlitStatic; }
    [[nodiscard]] const ShadingPipelineVariant& getSkinnedVariant() const { return _unlitSkinned; }
  private:
    void initUnlit(const InitDesc& desc);
    void drawImpl(const DrawContext& ctx, bool bTransparent);
    void prepareUnlit(const RenderStageContext& ctx, UnlitFrameUBO& outFrame);
    void prepareUnlitMaterials(const ViewRenderData& fd);
    stdptr<IGraphicsPipeline> createDoubleSidedVariant(const ShadingPipelineVariant& base);
    stdptr<IGraphicsPipeline> createTransparentVariant(const ShadingPipelineVariant& base,
                                                      bool                         bDoubleSided,
                                                      const char*                  label);

    IRender* _render = nullptr;
    stdptr<IDescriptorSetLayout> _skinningDSL;

    stdptr<IDescriptorSetLayout> _unlitFrameDSL;
    stdptr<IDescriptorSetLayout> _unlitParamDSL;
    stdptr<IDescriptorSetLayout> _unlitResourceDSL;
    ShadingPipelineVariant       _unlitStatic;
    ShadingPipelineVariant       _unlitSkinned;
    stdptr<IGraphicsPipeline>    _unlitStaticDoubleSided;
    stdptr<IGraphicsPipeline>    _unlitSkinnedDoubleSided;
    stdptr<IGraphicsPipeline>    _unlitStaticTransparent;
    stdptr<IGraphicsPipeline>    _unlitSkinnedTransparent;
    stdptr<IGraphicsPipeline>    _unlitStaticTransparentDoubleSided;
    stdptr<IGraphicsPipeline>    _unlitSkinnedTransparentDoubleSided;

    MaterialDescPool<UnlitMaterial, UnlitMaterial::ParamUBO> _unlitMatPool;
    bool         _unlitPoolRecreated    = false;
    /// Set in prepare when the pool refused its material set; execute must not bind it.
    bool         _unlitPoolRefused      = false;
    bool         _bTransparentFormatsSet = false;
    EFormat::T   _transparentColorFormat = EFormat::Undefined;
    EFormat::T   _transparentDepthFormat = EFormat::Undefined;
};

} // namespace ya
