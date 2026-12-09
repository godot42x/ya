#include "Render3D/Common/ForwardUnlitPass.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "Render3D/Material/MaterialFactory.h"
#include "RHI/Render.h"
#include "Render3D/Common/RenderViewportUtils.h"
// Reads RenderStageContext members; its own header only forward-declares it.
#include "Render3D/Stage/IRenderStage.h"

namespace ya
{

namespace
{

static const std::vector<VertexAttribute> kUnlitVertexAttributes3 = {
    {.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, position)},
    {.bufferSlot = 0, .location = 1, .format = EVertexAttributeFormat::Float2, .offset = offsetof(ya::Vertex, texCoord0)},
    {.bufferSlot = 0, .location = 2, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, normal)},
};

static const std::vector<VertexAttribute> kUnlitSkinningVertexAttributes = {
    {.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)},
    {.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)},
};

static const VertexBufferDescription kUnlitVBDesc{.slot = 0, .pitch = sizeof(ya::Vertex)};

} // namespace

stdptr<IGraphicsPipeline> ForwardUnlitPass::createDoubleSidedVariant(const ShadingPipelineVariant& base)
{
    auto ci = base.pipelineCI;
    ci.rasterizationState.cullMode = ECullMode::None;
    auto pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(pipeline && pipeline->recreate(ci), "Failed to create double-sided unlit pipeline");
    return pipeline;
}

stdptr<IGraphicsPipeline> ForwardUnlitPass::createTransparentVariant(const ShadingPipelineVariant& base,
                                                                        bool                         bDoubleSided,
                                                                        const char*                  label)
{
    auto ci = base.pipelineCI;
    ci.pipelineRenderingInfo.label         = label;
    ci.depthStencilState.bDepthWriteEnable = false;
    // The opaque unlit pipeline carries blending disabled; the transparent clone
    // must composite. Unlit.slang already writes alpha = opacity*texture for
    // BLEND surfaces, and the lit pipelines ship with this blend state enabled,
    // so the clone only needs the same source-alpha blend.
    for (auto& attachment : ci.colorBlendState.attachments) {
        attachment.bBlendEnable        = true;
        attachment.srcColorBlendFactor = EBlendFactor::SrcAlpha;
        attachment.dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha;
        attachment.colorBlendOp        = EBlendOp::Add;
        attachment.srcAlphaBlendFactor = EBlendFactor::One;
        attachment.dstAlphaBlendFactor = EBlendFactor::Zero;
        attachment.alphaBlendOp        = EBlendOp::Add;
    }
    if (bDoubleSided) {
        ci.rasterizationState.cullMode = ECullMode::None;
    }
    auto pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(pipeline && pipeline->recreate(ci), "Failed to create transparent unlit pipeline");
    return pipeline;
}

void ForwardUnlitPass::init(const InitDesc& desc)
{
    _render                = desc.render;
    _skinningDSL           = desc.skinningDSL;

    _unlitFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdUnlit_Frame_DSL",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
        });

    initUnlit(desc);
}

void ForwardUnlitPass::destroy()
{
    _unlitMatPool = {};
    _unlitStatic = {};
    _unlitSkinned = {};
    _unlitFrameDSL.reset();
    _unlitParamDSL.reset();
    _unlitResourceDSL.reset();

    _skinningDSL.reset();
    _render = nullptr;
}

void ForwardUnlitPass::beginFrame()
{
    if (_unlitStatic.pipeline) {
        _unlitStatic.pipeline->beginFrame();
    }
    if (_unlitSkinned.pipeline) {
        _unlitSkinned.pipeline->beginFrame();
    }
}

void ForwardUnlitPass::refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat)
{
    if (!formats.hasColor()) {
        return;
    }

    if (_unlitStatic.pipeline) {
        _unlitStatic.pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front(), normalFormat};
        _unlitStatic.pipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _unlitStatic.pipeline->updateDesc(_unlitStatic.pipelineCI);
    }

    if (_unlitSkinned.pipeline) {
        _unlitSkinned.pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front(), normalFormat};
        _unlitSkinned.pipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _unlitSkinned.pipeline->updateDesc(_unlitSkinned.pipelineCI);
    }
}

void ForwardUnlitPass::refreshTransparentFormats(EFormat::T colorFormat, EFormat::T depthFormat)
{
    if (_bTransparentFormatsSet && _transparentColorFormat == colorFormat && _transparentDepthFormat == depthFormat) {
        return;
    }
    if (!_unlitStatic.pipeline) {
        return;
    }
    _bTransparentFormatsSet = true;
    _transparentColorFormat = colorFormat;
    _transparentDepthFormat = depthFormat;

    for (ShadingPipelineVariant* variant : {&_unlitStatic, &_unlitSkinned}) {
        variant->pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {colorFormat};
        variant->pipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = depthFormat;
    }
    _unlitStaticTransparent              = createTransparentVariant(_unlitStatic, false, "Fwd Unlit Static Transparent");
    _unlitStaticTransparentDoubleSided   = createTransparentVariant(_unlitStatic, true, "Fwd Unlit Static Transparent Double-Sided");
    _unlitSkinnedTransparent             = createTransparentVariant(_unlitSkinned, false, "Fwd Unlit Skinned Transparent");
    _unlitSkinnedTransparentDoubleSided  = createTransparentVariant(_unlitSkinned, true, "Fwd Unlit Skinned Transparent Double-Sided");
}

void ForwardUnlitPass::prepare(const RenderStageContext& ctx,
                                       UnlitFrameUBO& outFrame)
{
    if (!ctx.frameData) {
        return;
    }
    prepareUnlit(ctx, outFrame);
}

void ForwardUnlitPass::initUnlit(const InitDesc& desc)
{
    auto dsls = IDescriptorSetLayout::create(_render, {
        DescriptorSetLayoutDesc{
            .label    = "FwdUnlit_Param_DSL",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        },
        DescriptorSetLayoutDesc{
            .label    = "FwdUnlit_Resource_DSL",
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        },
    });
    _unlitParamDSL    = dsls[0];
    _unlitResourceDSL = dsls[1];

    auto pipelineDsls = dsls;
    pipelineDsls.insert(pipelineDsls.begin(), _unlitFrameDSL);

    _unlitStatic.pipelineLayout = IPipelineLayout::create(
        _render, "FwdUnlit_Static_PPL", {PushConstantRange{.offset = 0, .size = sizeof(UnlitPC), .stageFlags = EShaderStage::Vertex}}, pipelineDsls);

    _unlitStatic.pipelineCI = GraphicsPipelineCreateInfo{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _unlitStatic.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "Unlit.slang",
            .vertexBufferDescs = {kUnlitVBDesc},
            .vertexAttributes  = kUnlitVertexAttributes3,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Scissor, EPipelineDynamicFeature::Viewport},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.polygonMode = EPolygonMode::Fill, .frontFace = EFrontFaceType::CounterClockWise},
        .multisampleState   = {.sampleCount = ESampleCount::Sample_1},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = {.attachments = {{
                                   .index               = 0,
                                   .bBlendEnable        = false,
                                   .srcColorBlendFactor = EBlendFactor::SrcAlpha,
                                   .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                                   .colorBlendOp        = EBlendOp::Add,
                                   .srcAlphaBlendFactor = EBlendFactor::One,
                                   .dstAlphaBlendFactor = EBlendFactor::Zero,
                                   .alphaBlendOp        = EBlendOp::Add,
                                   .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
                               }}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _unlitStatic.pipeline = IGraphicsPipeline::create(_render);
    _unlitStatic.pipeline->recreate(_unlitStatic.pipelineCI);
    _unlitStaticDoubleSided = createDoubleSidedVariant(_unlitStatic);
    _unlitStaticTransparent = createTransparentVariant(_unlitStatic, false, "Fwd Unlit Static Transparent");
    _unlitStaticTransparentDoubleSided = createTransparentVariant(_unlitStatic, true, "Fwd Unlit Static Transparent Double-Sided");

    auto skinnedDsls = pipelineDsls;
    skinnedDsls.push_back(_skinningDSL);
    _unlitSkinned.pipelineLayout = IPipelineLayout::create(
        _render, "FwdUnlit_Skinned_PPL", {PushConstantRange{.offset = 0, .size = sizeof(UnlitPC), .stageFlags = EShaderStage::Vertex}}, skinnedDsls);

    _unlitSkinned.pipelineCI                         = _unlitStatic.pipelineCI;
    _unlitSkinned.pipelineCI.pipelineLayout          = _unlitSkinned.pipelineLayout.get();
    _unlitSkinned.pipelineCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    _unlitSkinned.pipelineCI.shaderDesc.vertexAttributes = kUnlitVertexAttributes3;
    _unlitSkinned.pipelineCI.shaderDesc.vertexAttributes.insert(_unlitSkinned.pipelineCI.shaderDesc.vertexAttributes.end(), kUnlitSkinningVertexAttributes.begin(), kUnlitSkinningVertexAttributes.end());
    _unlitSkinned.pipelineCI.shaderDesc.defines = {
        "ENABLE_SKINNING 1", std::format("SKINNING_SET_INDEX {}", skinnedDsls.size() - 1)};
    _unlitSkinned.pipeline = IGraphicsPipeline::create(_render);
    _unlitSkinned.pipeline->recreate(_unlitSkinned.pipelineCI);
    _unlitSkinnedDoubleSided = createDoubleSidedVariant(_unlitSkinned);
    _unlitSkinnedTransparent = createTransparentVariant(_unlitSkinned, false, "Fwd Unlit Skinned Transparent");
    _unlitSkinnedTransparentDoubleSided = createTransparentVariant(_unlitSkinned, true, "Fwd Unlit Skinned Transparent Double-Sided");

    constexpr uint32_t unlitTextureCount = 2;
    _unlitMatPool.init(
        _render, _unlitParamDSL, _unlitResourceDSL, [](uint32_t n) -> std::vector<DescriptorPoolSize>
        { return {
              {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
              {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * unlitTextureCount},
          }; },
        16);
    _unlitPoolRecreated = true;
}

void ForwardUnlitPass::prepareUnlit(const RenderStageContext& ctx,
                                            UnlitFrameUBO& outFrame)
{
    const auto& fd = *ctx.frameData;
    uint32_t materialCount = MaterialFactory::get()->getMaterialSize<UnlitMaterial>();
    const FPoolCapacityDecision unlitPool = _unlitMatPool.ensureCapacity(materialCount);
    _unlitPoolRefused   = unlitPool.bRefused;
    _unlitPoolRecreated = unlitPool.bGrow;

    outFrame.projMat    = ctx.frameData->projection;
    outFrame.viewMat    = ctx.frameData->view;
    outFrame.resolution = glm::ivec2(ctx.viewExtent.width, ctx.viewExtent.height);
    // Frame constants are stage-context facts (see the lit pass).
    outFrame.frameIdx   = static_cast<int32_t>(ctx.hostTick);
    outFrame.time       = ctx.timeSeconds;

    prepareUnlitMaterials(fd);
    _unlitPoolRecreated = false;
}

void ForwardUnlitPass::prepareUnlitMaterials(const ViewRenderData& fd)
{
    uint32_t          materialCount   = MaterialFactory::get()->getMaterialSize<UnlitMaterial>();
    std::vector<bool> preparedMaterial(materialCount);

    auto prepareBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            if (!item.material) continue;
            auto* material = static_cast<UnlitMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t matIdx = material->getIndex();
            if (preparedMaterial[matIdx]) continue;

            _unlitMatPool.flushDirty(
                material, _unlitPoolRecreated, [&](IBuffer* arena, uint32_t offset, UnlitMaterial* mat)
                {
                    const auto& params = mat->getParams();
                    arena->writeData(&params, sizeof(UnlitMaterial::ParamUBO), offset);
                },
                [&](DescriptorSetHandle ds, UnlitMaterial* mat)
                {
                    DescriptorImageInfo img0(mat->getImageViewHandle(UnlitMaterial::BaseColor0),
                                             mat->getSamplerHandle(UnlitMaterial::BaseColor0),
                                             EImageLayout::ShaderReadOnlyOptimal);
                    DescriptorImageInfo img1(mat->getImageViewHandle(UnlitMaterial::BaseColor1),
                                             mat->getSamplerHandle(UnlitMaterial::BaseColor1),
                                             EImageLayout::ShaderReadOnlyOptimal);
                    _render->getDescriptorHelper()->updateDescriptorSets({
                        IDescriptorSetHelper::genImageWrite(ds, 0, 0, EPipelineDescriptorType::CombinedImageSampler, {img0}),
                        IDescriptorSetHelper::genImageWrite(ds, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {img1}),
                    }, {});
                });
            preparedMaterial[matIdx] = true;
        }
    };

    prepareBucket(fd.drawBuckets.staticMeshes.unlitDrawItems);
    prepareBucket(fd.drawBuckets.skinnedMeshes.unlitDrawItems);
}

void ForwardUnlitPass::draw(const DrawContext& drawCtx)
{
    drawImpl(drawCtx, false);
}

void ForwardUnlitPass::drawTransparent(const DrawContext& drawCtx)
{
    drawImpl(drawCtx, true);
}

void ForwardUnlitPass::drawImpl(const DrawContext& drawCtx, bool bTransparent)
{
    const auto& ctx           = drawCtx.stageCtx;
    const auto& fd            = *ctx.frameData;
    const auto& staticBucket  = fd.drawBuckets.staticMeshes.unlitDrawItems;
    const auto& skinnedBucket = fd.drawBuckets.skinnedMeshes.unlitDrawItems;
    const auto  staticItems   = bTransparent ? staticBucket.transparentView() : staticBucket.opaqueView();
    const auto  skinnedItems  = bTransparent ? skinnedBucket.transparentView() : skinnedBucket.opaqueView();
    auto*       cmdBuf        = ctx.cmdBuf;

    if (staticItems.empty() && skinnedItems.empty()) {
        return;
    }

    cmdBuf->debugBeginLabel(bTransparent ? "ForwardUnlitTransparent" : "ForwardUnlit");
    setSceneViewport(*cmdBuf, ctx.viewExtent.width, ctx.viewExtent.height);

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            auto* material = static_cast<UnlitMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t            matIdx     = material->getIndex();
            DescriptorSetHandle paramDS    = _unlitMatPool.paramDS();
            const uint32_t      paramOff   = _unlitMatPool.paramOffset(matIdx);
            DescriptorSetHandle resourceDS = _unlitMatPool.resourceDS(matIdx);

            auto& pipelineVariant = bSkinned ? _unlitSkinned : _unlitStatic;
            auto* layout = pipelineVariant.pipelineLayout.get();
            IGraphicsPipeline* pipeline = nullptr;
            if (bTransparent) {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _unlitSkinnedTransparentDoubleSided.get() : _unlitStaticTransparentDoubleSided.get())
                    : (bSkinned ? _unlitSkinnedTransparent.get() : _unlitStaticTransparent.get());
            }
            else {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _unlitSkinnedDoubleSided.get() : _unlitStaticDoubleSided.get())
                    : pipelineVariant.pipeline.get();
            }
            cmdBuf->bindPipeline(pipeline);
            if (bSkinned) {
                cmdBuf->bindDescriptorSets(layout, 0, {drawCtx.unlitFrameDescriptorSet, paramDS, resourceDS, drawCtx.skinningDS}, {paramOff});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {drawCtx.unlitFrameDescriptorSet, paramDS, resourceDS}, {paramOff});
            }

            UnlitPC pc{.modelMatrix = item.worldMatrix, .skinningPaletteIndex = item.skinningPaletteIndex};
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(UnlitPC), &pc);

            if (bSkinned) {
                item.mesh->drawSkinned(cmdBuf);
            }
            else {
                item.mesh->drawStatic(cmdBuf);
            }
        }
    };

    drawBucket(staticItems, false);
    drawBucket(skinnedItems, true);
    cmdBuf->debugEndLabel();
}

} // namespace ya
