#include "Render3D/Deferred/GBufferStage.h"

#include "Core/Profiling/Instrumentor.h"

#include "RHI/Core/RenderResourceFactory.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Render3D/ViewRenderData.h"
#include "RHI/Backend/TextureLibrary.h"

#include "Core/Math/Geometry.h"


#include <algorithm>
#include <vector>

namespace ya
{

namespace
{

void refreshShadingPipelineFormats(IGraphicsPipeline* pipeline, const DeferredAttachmentFormats& formats)
{
    if (!pipeline || !formats.hasColor() || !formats.depthFormat.has_value()) {
        return;
    }

    auto ci                                         = pipeline->getDesc();
    ci.pipelineRenderingInfo.colorAttachmentFormats = formats.colorFormats;
    ci.pipelineRenderingInfo.depthAttachmentFormat  = *formats.depthFormat;
    pipeline->updateDesc(std::move(ci));
}

} // namespace

// ═══════════════════════════════════════════════════════════════════════
// Init
// ═══════════════════════════════════════════════════════════════════════

void GBufferStage::init(IRender* render,
                        stdptr<IDescriptorSetLayout> frameAndLightDSL,
                        stdptr<IDescriptorSetLayout> skinningDSL)
{
    _render = render;
    initSharedResources(std::move(frameAndLightDSL), std::move(skinningDSL));
    initPBR();
    initPhong();
    initUnlit();
    initFallbackMaterial();
}

void GBufferStage::refreshPipelineFormats(const DeferredAttachmentFormats& formats)
{
    refreshShadingPipelineFormats(_pbr.pipeline.get(), formats);
    refreshShadingPipelineFormats(_pbrSkinned.pipeline.get(), formats);
    refreshShadingPipelineFormats(_phong.pipeline.get(), formats);
    refreshShadingPipelineFormats(_phongSkinned.pipeline.get(), formats);
    refreshShadingPipelineFormats(_unlit.pipeline.get(), formats);
    refreshShadingPipelineFormats(_unlitSkinned.pipeline.get(), formats);
}

void GBufferStage::initSharedResources(stdptr<IDescriptorSetLayout> frameAndLightDSL,
                                       stdptr<IDescriptorSetLayout> skinningDSL)
{
    _frameAndLightDSL = std::move(frameAndLightDSL);
    YA_CORE_ASSERT(_frameAndLightDSL != nullptr, "GBufferStage requires frame/light DSL");
    _skinningDSL = std::move(skinningDSL);
    YA_CORE_ASSERT(_skinningDSL != nullptr, "GBufferStage requires skinning DSL");
}

void GBufferStage::initPBR()
{
    auto dsls = IDescriptorSetLayout::create(
        _render,
        {
            DescriptorSetLayoutDesc{
                .label    = "Deferred_PBR_MatRes_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 4, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 5, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 6, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "Deferred_PBR_Params_DSL",
                .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
            },
        });
    _pbr.materialResourceDSL = dsls[0];
    _pbr.materialParamsDSL   = dsls[1];

    _pbr.pipelineLayout = IPipelineLayout::create(
        _render, "Deferred_PBR_GBuffer_PPL", {PushConstantRange{.offset = 0, .size = sizeof(PBRPushConstant), .stageFlags = EShaderStage::Vertex}}, {_frameAndLightDSL, _pbr.materialResourceDSL, _pbr.materialParamsDSL});

    std::vector<EFormat::T> gBufferFormats = {SIGNED_LINEAR_FORMAT, SIGNED_LINEAR_FORMAT, LINEAR_FORMAT, SHADING_MODEL_FORMAT};

    GraphicsPipelineCreateInfo ci{
        .pipelineRenderingInfo = {.label = "PBR GBuffer Pass", .colorAttachmentFormats = gBufferFormats, .depthAttachmentFormat = DEPTH_FORMAT},
        .pipelineLayout        = _pbr.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "DeferredRender/GBufferPass_PBR.slang",
            .vertexBufferDescs = {VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)}},
            .vertexAttributes  = _commonVertexAttributes,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = ColorBlendState{
            .attachments = {
                {.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 1, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 2, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 3, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
            },
        },
        .viewportState = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _pbr.pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pbr.pipeline && _pbr.pipeline->recreate(ci), "Failed to create PBR GBuffer pipeline");

    auto skinnedCI                         = ci;
    skinnedCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    skinnedCI.shaderDesc.vertexAttributes = _commonVertexAttributes;
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)});
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)});
    skinnedCI.shaderDesc.defines = {"ENABLE_SKINNING 1"};

    _pbrSkinned.materialResourceDSL = _pbr.materialResourceDSL;
    _pbrSkinned.materialParamsDSL   = _pbr.materialParamsDSL;
    _pbrSkinned.pipelineLayout      = IPipelineLayout::create(
        _render,
        "Deferred_PBR_GBuffer_Skinned_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(PBRPushConstant), .stageFlags = EShaderStage::Vertex}},
        {_frameAndLightDSL, _pbr.materialResourceDSL, _pbr.materialParamsDSL, _skinningDSL});
    skinnedCI.pipelineLayout = _pbrSkinned.pipelineLayout.get();
    _pbrSkinned.pipeline     = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pbrSkinned.pipeline && _pbrSkinned.pipeline->recreate(skinnedCI), "Failed to create skinned PBR GBuffer pipeline");

    auto createDoubleSided = [&](stdptr<IGraphicsPipeline>& target, const GraphicsPipelineCreateInfo& baseCI, const char* label)
    {
        auto dsCI = baseCI;
        dsCI.pipelineRenderingInfo.label = label;
        dsCI.rasterizationState.cullMode = ECullMode::None;
        target = IGraphicsPipeline::create(_render);
        YA_CORE_ASSERT(target && target->recreate(dsCI), "Failed to create double-sided GBuffer pipeline");
    };

    createDoubleSided(_pbrDoubleSided, ci, "PBR GBuffer Pass (double-sided)");
    createDoubleSided(_pbrSkinnedDoubleSided, skinnedCI, "PBR GBuffer Skinned Pass (double-sided)");

    const uint32_t texCount = static_cast<uint32_t>(_pbr.materialResourceDSL->getLayoutInfo().bindings.size());
    _pbrMatPool.init(_render, _pbr.materialParamsDSL, _pbr.materialResourceDSL, [texCount](uint32_t n)
                     { return std::vector<DescriptorPoolSize>{
                           {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
                           {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * texCount},
                       }; },
                     16);
}

void GBufferStage::initPhong()
{
    auto dsls = IDescriptorSetLayout::create(
        _render,
        {
            DescriptorSetLayoutDesc{
                .label    = "Deferred_Phong_MatRes_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "Deferred_Phong_Params_DSL",
                .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
            },
        });
    _phong.materialResourceDSL = dsls[0];
    _phong.materialParamsDSL   = dsls[1];

    _phong.pipelineLayout = IPipelineLayout::create(
        _render, "Deferred_Phong_GBuffer_PPL", {PushConstantRange{.offset = 0, .size = sizeof(PhongPushConstant), .stageFlags = EShaderStage::Vertex}}, {_frameAndLightDSL, _phong.materialResourceDSL, _phong.materialParamsDSL});

    std::vector<EFormat::T>    gBufferFormats = {SIGNED_LINEAR_FORMAT, SIGNED_LINEAR_FORMAT, LINEAR_FORMAT, SHADING_MODEL_FORMAT};
    GraphicsPipelineCreateInfo ci{
        .pipelineRenderingInfo = {.label = "Phong GBuffer Pass", .colorAttachmentFormats = gBufferFormats, .depthAttachmentFormat = DEPTH_FORMAT},
        .pipelineLayout        = _phong.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "DeferredRender/GBufferPass_Phong.slang",
            .vertexBufferDescs = {VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)}},
            .vertexAttributes  = _commonVertexAttributes,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = ColorBlendState{
            .attachments = {
                {.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 1, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 2, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                {.index = 3, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
            },
        },
        .viewportState = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _phong.pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_phong.pipeline && _phong.pipeline->recreate(ci), "Failed to create Phong GBuffer pipeline");

    auto skinnedCI                         = ci;
    skinnedCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    skinnedCI.shaderDesc.vertexAttributes = _commonVertexAttributes;
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)});
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)});
    skinnedCI.shaderDesc.defines = {"ENABLE_SKINNING 1"};

    _phongSkinned.materialResourceDSL = _phong.materialResourceDSL;
    _phongSkinned.materialParamsDSL   = _phong.materialParamsDSL;
    _phongSkinned.pipelineLayout      = IPipelineLayout::create(
        _render,
        "Deferred_Phong_GBuffer_Skinned_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(PhongPushConstant), .stageFlags = EShaderStage::Vertex}},
        {_frameAndLightDSL, _phong.materialResourceDSL, _phong.materialParamsDSL, _skinningDSL});
    skinnedCI.pipelineLayout = _phongSkinned.pipelineLayout.get();
    _phongSkinned.pipeline   = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_phongSkinned.pipeline && _phongSkinned.pipeline->recreate(skinnedCI), "Failed to create skinned Phong GBuffer pipeline");

    auto createDoubleSided = [&](stdptr<IGraphicsPipeline>& target, const GraphicsPipelineCreateInfo& baseCI, const char* label)
    {
        auto dsCI = baseCI;
        dsCI.pipelineRenderingInfo.label = label;
        dsCI.rasterizationState.cullMode = ECullMode::None;
        target = IGraphicsPipeline::create(_render);
        YA_CORE_ASSERT(target && target->recreate(dsCI), "Failed to create double-sided GBuffer pipeline");
    };

    createDoubleSided(_phongDoubleSided, ci, "Phong GBuffer Pass (double-sided)");
    createDoubleSided(_phongSkinnedDoubleSided, skinnedCI, "Phong GBuffer Skinned Pass (double-sided)");

    const uint32_t texCount = static_cast<uint32_t>(_phong.materialResourceDSL->getLayoutInfo().bindings.size());
    _phongMatPool.init(_render, _phong.materialParamsDSL, _phong.materialResourceDSL, [texCount](uint32_t n)
                       { return std::vector<DescriptorPoolSize>{
                             {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
                             {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * texCount},
                         }; },
                       16);
}

void GBufferStage::initUnlit()
{
    auto dsls = IDescriptorSetLayout::create(
        _render,
        {
            DescriptorSetLayoutDesc{
                .label    = "Deferred_Unlit_MatRes_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::All},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "Deferred_Unlit_Params_DSL",
                .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
            },
        });
    _unlit.materialResourceDSL = dsls[0];
    _unlit.materialParamsDSL   = dsls[1];

    _unlit.pipelineLayout = IPipelineLayout::create(
        _render, "Deferred_Unlit_GBuffer_PPL", {PushConstantRange{.offset = 0, .size = sizeof(UnlitPushConstant), .stageFlags = EShaderStage::Vertex}}, {_frameAndLightDSL, _unlit.materialResourceDSL, _unlit.materialParamsDSL});

    std::vector<EFormat::T>    gBufferFormats = {SIGNED_LINEAR_FORMAT, SIGNED_LINEAR_FORMAT, LINEAR_FORMAT, SHADING_MODEL_FORMAT};
    GraphicsPipelineCreateInfo ci{
        .pipelineRenderingInfo = {.label = "Unlit GBuffer Pass", .colorAttachmentFormats = gBufferFormats, .depthAttachmentFormat = DEPTH_FORMAT},
        .pipelineLayout        = _unlit.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "DeferredRender/GBufferPass_Unlit.slang",
            .vertexBufferDescs = {VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)}},
            .vertexAttributes  = _commonVertexAttributes,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = ColorBlendState{.attachments = {
                                                  {.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                                                  {.index = 1, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                                                  {.index = 2, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                                                  {.index = 3, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A},
                                              }},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _unlit.pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_unlit.pipeline && _unlit.pipeline->recreate(ci), "Failed to create Unlit GBuffer pipeline");

    auto skinnedCI                         = ci;
    skinnedCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    skinnedCI.shaderDesc.vertexAttributes = _commonVertexAttributes;
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)});
    skinnedCI.shaderDesc.vertexAttributes.push_back({.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)});
    skinnedCI.shaderDesc.defines = {"ENABLE_SKINNING 1"};

    _unlitSkinned.materialResourceDSL = _unlit.materialResourceDSL;
    _unlitSkinned.materialParamsDSL   = _unlit.materialParamsDSL;
    _unlitSkinned.pipelineLayout      = IPipelineLayout::create(
        _render,
        "Deferred_Unlit_GBuffer_Skinned_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(UnlitPushConstant), .stageFlags = EShaderStage::Vertex}},
        {_frameAndLightDSL, _unlit.materialResourceDSL, _unlit.materialParamsDSL, _skinningDSL});
    skinnedCI.pipelineLayout = _unlitSkinned.pipelineLayout.get();
    _unlitSkinned.pipeline   = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_unlitSkinned.pipeline && _unlitSkinned.pipeline->recreate(skinnedCI), "Failed to create skinned Unlit GBuffer pipeline");

    auto createDoubleSided = [&](stdptr<IGraphicsPipeline>& target, const GraphicsPipelineCreateInfo& baseCI, const char* label)
    {
        auto dsCI = baseCI;
        dsCI.pipelineRenderingInfo.label = label;
        dsCI.rasterizationState.cullMode = ECullMode::None;
        target = IGraphicsPipeline::create(_render);
        YA_CORE_ASSERT(target && target->recreate(dsCI), "Failed to create double-sided GBuffer pipeline");
    };

    createDoubleSided(_unlitDoubleSided, ci, "Unlit GBuffer Pass (double-sided)");
    createDoubleSided(_unlitSkinnedDoubleSided, skinnedCI, "Unlit GBuffer Skinned Pass (double-sided)");

    const uint32_t texCount = static_cast<uint32_t>(_unlit.materialResourceDSL->getLayoutInfo().bindings.size());
    _unlitMatPool.init(_render, _unlit.materialParamsDSL, _unlit.materialResourceDSL, [texCount](uint32_t n)
                       { return std::vector<DescriptorPoolSize>{
                             {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
                             {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * texCount},
                         }; },
                       16);
}

void GBufferStage::initFallbackMaterial()
{
    _fallbackMaterial = MaterialFactory::get()->createMaterial<UnlitMaterial>("__fallback_checkerboard__");
    auto& params      = _fallbackMaterial->getParamsMut();
    params.baseColor0 = glm::vec3(1.0f, 0.0f, 1.0f);
    params.baseColor1 = glm::vec3(1.0f, 0.0f, 1.0f);
    params.mixValue   = 0.0f;

    auto checkerTex = TextureLibrary::get().getCheckerboardTexture();
    if (checkerTex) {
        TextureBinding tb;
        tb.texture = checkerTex.get();
        tb.sampler = TextureLibrary::get().getNearestSampler();
        _fallbackMaterial->setTextureBinding(UnlitMaterial::BaseColor0, tb);
        params.textures[0].bEnable = true;
    }
    _fallbackMaterial->setParamDirty();
    _fallbackMaterial->setResourceDirty();
}

void GBufferStage::destroy()
{
    _pbrMatPool   = {};
    _phongMatPool = {};
    _unlitMatPool = {};

    _pbr          = {};
    _pbrSkinned   = {};
    _phong        = {};
    _phongSkinned = {};
    _unlit        = {};
    _unlitSkinned = {};

    _skinningDSL.reset();
    _frameAndLightDSL.reset();
    _render = nullptr;
}

// ═══════════════════════════════════════════════════════════════════════
// Prepare (per-frame)
// ═══════════════════════════════════════════════════════════════════════

void GBufferStage::prepare(const RenderStageContext& ctx)
{
    YA_PROFILE_FUNCTION();
    if (!ctx.geometry.valid()) return;
    preparePBR(*ctx.geometry.drawBuckets);
    preparePhong(*ctx.geometry.drawBuckets);
    prepareUnlit(*ctx.geometry.drawBuckets);
}

void GBufferStage::beginFrame()
{
    YA_PROFILE_FUNCTION();
    if (_pbr.pipeline) {
        _pbr.pipeline->beginFrame();
    }
    if (_pbrSkinned.pipeline) {
        _pbrSkinned.pipeline->beginFrame();
    }
    if (_phong.pipeline) {
        _phong.pipeline->beginFrame();
    }
    if (_phongSkinned.pipeline) {
        _phongSkinned.pipeline->beginFrame();
    }
    if (_unlit.pipeline) {
        _unlit.pipeline->beginFrame();
    }
    if (_unlitSkinned.pipeline) {
        _unlitSkinned.pipeline->beginFrame();
    }
}

void GBufferStage::preparePBR(const ViewMeshClassDrawBuckets& buckets)
{
    YA_PROFILE_FUNCTION();
    uint32_t         matCount = static_cast<uint32_t>(MaterialFactory::get()->getMaterialSize<PBRMaterial>());
    const FPoolCapacityDecision pbrPool = _pbrMatPool.ensureCapacity(matCount);
    _pbrPoolRefused = pbrPool.bRefused;
    const bool       force    = pbrPool.bGrow;
    std::vector<int> prepared(matCount, 0);

    auto prepareBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            auto* mat = static_cast<PBRMaterial*>(item.material);
            if (!mat || mat->getIndex() < 0) continue;
            uint32_t idx = static_cast<uint32_t>(mat->getIndex());
            if (prepared[idx]) continue;

            _pbrMatPool.flushDirty(
                mat,
                force,
                [](IBuffer* arena, uint32_t offset, PBRMaterial* m)
                {
                    arena->writeData(&m->getParams(), sizeof(PBRMaterial::ParamUBO), offset);
                },
                [this](DescriptorSetHandle ds, PBRMaterial* m)
                {
                    _render->getDescriptorHelper()->updateDescriptorSets(
                        {
                            IDescriptorSetHelper::writeOneImage(ds, 0, m->getTextureBinding(PBRMaterial::EResource::AlbedoTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 1, m->getTextureBinding(PBRMaterial::EResource::NormalTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 2, m->getTextureBinding(PBRMaterial::EResource::MetallicTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 3, m->getTextureBinding(PBRMaterial::EResource::RoughnessTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 4, m->getTextureBinding(PBRMaterial::EResource::AOTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 5, m->getTextureBinding(PBRMaterial::EResource::MetallicRoughnessTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 6, m->getTextureBinding(PBRMaterial::EResource::EmissiveTexture)),
                        },
                        {});
                });
            prepared[idx] = 1;
        }
    };

    prepareBucket(buckets.staticMeshes.pbrDrawItems);
    prepareBucket(buckets.skinnedMeshes.pbrDrawItems);
}

void GBufferStage::preparePhong(const ViewMeshClassDrawBuckets& buckets)
{
    YA_PROFILE_FUNCTION();
    uint32_t         matCount = static_cast<uint32_t>(MaterialFactory::get()->getMaterialSize<PhongMaterial>());
    const FPoolCapacityDecision phongPool = _phongMatPool.ensureCapacity(matCount);
    _phongPoolRefused = phongPool.bRefused;
    const bool       force    = phongPool.bGrow;
    std::vector<int> prepared(matCount, 0);

    auto prepareBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            auto* mat = static_cast<PhongMaterial*>(item.material);
            if (!mat || mat->getIndex() < 0) continue;
            uint32_t idx = static_cast<uint32_t>(mat->getIndex());
            if (prepared[idx]) continue;

            _phongMatPool.flushDirty(mat, force, [](IBuffer* arena, uint32_t offset, PhongMaterial* m)
                                     {
                    PhongParamUBO params{};
                    const auto& srcParams = m->getParams();
                    params.ambient   = srcParams.ambient;
                    params.diffuse   = srcParams.diffuse;
                    params.specular  = srcParams.specular;
                    params.shininess = srcParams.shininess;
                    const auto& src  = m->getParams().textures;
                    for (int i = 0; i < PhongMaterial::EResource::Count; ++i) {
                        params.textures[i].bEnable     = src[i].bEnable;
                        params.textures[i].uvTransform = src[i].uvTransform;
                    }
                    arena->writeData(&params, sizeof(PhongParamUBO), offset); },
                                     [this](DescriptorSetHandle ds, PhongMaterial* m)
                                     { _render->getDescriptorHelper()->updateDescriptorSets({
                                                                                                IDescriptorSetHelper::writeOneImage(ds, 0, m->getTextureBinding(PhongMaterial::EResource::DiffuseTexture)),
                                                                                                IDescriptorSetHelper::writeOneImage(ds, 1, m->getTextureBinding(PhongMaterial::EResource::SpecularTexture)),
                                                                                                IDescriptorSetHelper::writeOneImage(ds, 2, m->getTextureBinding(PhongMaterial::EResource::ReflectionTexture)),
                                                                                                IDescriptorSetHelper::writeOneImage(ds, 3, m->getTextureBinding(PhongMaterial::EResource::NormalTexture)),
                                                                                            },
                                                                                            {}); });
            prepared[idx] = 1;
        }
    };

    prepareBucket(buckets.staticMeshes.phongDrawItems);
    prepareBucket(buckets.skinnedMeshes.phongDrawItems);
}

void GBufferStage::prepareUnlit(const ViewMeshClassDrawBuckets& buckets)
{
    YA_PROFILE_FUNCTION();
    uint32_t         matCount = static_cast<uint32_t>(MaterialFactory::get()->getMaterialSize<UnlitMaterial>());
    const FPoolCapacityDecision unlitPool = _unlitMatPool.ensureCapacity(matCount);
    _unlitPoolRefused = unlitPool.bRefused;
    const bool       force    = unlitPool.bGrow;
    std::vector<int> prepared(matCount, 0);

    auto flushOne = [&](UnlitMaterial* mat)
    {
        if (!mat || mat->getIndex() < 0) return;
        uint32_t idx = static_cast<uint32_t>(mat->getIndex());
        if (prepared[idx]) return;

        _unlitMatPool.flushDirty(
            mat,
            force,
            [](IBuffer* arena, uint32_t offset, UnlitMaterial* m)
            {
                arena->writeData(&m->getParams(), sizeof(UnlitParamUBO), offset);
            },
            [this](DescriptorSetHandle ds, UnlitMaterial* m)
            {
                _render
                    ->getDescriptorHelper()
                    ->updateDescriptorSets(
                        {
                            IDescriptorSetHelper::writeOneImage(ds, 0, m->getTextureBinding(UnlitMaterial::EResource::BaseColor0)),
                            IDescriptorSetHelper::writeOneImage(ds, 1, m->getTextureBinding(UnlitMaterial::EResource::BaseColor1)),
                        },
                        {});
            });
        prepared[idx] = 1;
    };

    auto flushBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            flushOne(static_cast<UnlitMaterial*>(item.material));
        }
    };

    flushBucket(buckets.staticMeshes.unlitDrawItems);
    flushBucket(buckets.skinnedMeshes.unlitDrawItems);
    flushOne(_fallbackMaterial);
}

// ═══════════════════════════════════════════════════════════════════════
// Execute (draw)
// ═══════════════════════════════════════════════════════════════════════

void GBufferStage::execute(const RenderStageContext& ctx, const FrameInputs& inputs)
{
    YA_PROFILE_FUNCTION();
    if (!ctx.geometry.valid() || !ctx.cmdBuf || !inputs.isValid()) return;

    ctx.cmdBuf->debugBeginLabel("GBufferStage");
    drawPBR(ctx, inputs);
    drawPhong(ctx, inputs);
    drawUnlit(ctx, inputs);
    drawFallback(ctx, inputs);
    ctx.cmdBuf->debugEndLabel();
}

void GBufferStage::execute(const RenderStageContext& ctx)
{
    // Graph passes must call the parameterized overload with an explicit
    // current-flight binding; a bare IRenderStage execute has no binding.
    execute(ctx, FrameInputs{});
}

void GBufferStage::drawPBR(const RenderStageContext& ctx, const FrameInputs& inputs)
{
    if (_pbrPoolRefused) {
        // prepare refused the PBR pool this frame; binding it would read past its end.
        return;
    }
    YA_PROFILE_FUNCTION();
    auto* cmdBuf = ctx.cmdBuf;
    auto  ds0    = inputs.frameAndLightDescriptorSet;

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        if (items.empty()) return;

        auto* layout = bSkinned ? _pbrSkinned.pipelineLayout.get() : _pbr.pipelineLayout.get();
        IGraphicsPipeline* boundPipeline = nullptr;
        for (const auto& packet : buildDrawPackets(items, bSkinned)) {
            if (!packet.isValid() || !packet.material) continue;
            // Blended surfaces belong to the transparent pass, not the GBuffer.
            if (packet.material->getSurfaceAlphaMode() == ESurfaceAlphaMode::Blend) continue;
            IGraphicsPipeline* pipeline = packet.material->isDoubleSided()
                ? (bSkinned ? _pbrSkinnedDoubleSided.get() : _pbrDoubleSided.get())
                : (bSkinned ? _pbrSkinned.pipeline.get() : _pbr.pipeline.get());
            if (pipeline != boundPipeline) { cmdBuf->bindPipeline(pipeline); boundPipeline = pipeline; }
            if (bSkinned) {
                YA_CORE_ASSERT(inputs.skinningDescriptorSet, "GBufferStage missing skinning descriptor set");
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _pbrMatPool.resourceDS(packet.materialIndex), _pbrMatPool.paramDS(), inputs.skinningDescriptorSet}, {_pbrMatPool.paramOffset(packet.materialIndex)});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _pbrMatPool.resourceDS(packet.materialIndex), _pbrMatPool.paramDS()}, {_pbrMatPool.paramOffset(packet.materialIndex)});
            }

            for (const auto& item : packet.candidates) {
                PBRPushConstant pc{.modelMat = item.worldMatrix, .skinningPaletteIndex = item.skinningPaletteIndex};
                cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(pc), &pc);
                if (bSkinned) {
                    item.mesh->drawSkinned(cmdBuf);
                }
                else {
                    item.mesh->drawStatic(cmdBuf);
                }
            }
        }
    };

    drawBucket(ctx.geometry.drawBuckets->staticMeshes.pbrDrawItems.view(), false);
    drawBucket(ctx.geometry.drawBuckets->skinnedMeshes.pbrDrawItems.view(), true);
}

void GBufferStage::drawPhong(const RenderStageContext& ctx, const FrameInputs& inputs)
{
    if (_phongPoolRefused) {
        // prepare refused the Phong pool this frame; binding it would read past its end.
        return;
    }
    YA_PROFILE_FUNCTION();
    auto* cmdBuf     = ctx.cmdBuf;
    auto  ds0        = inputs.frameAndLightDescriptorSet;
    auto  drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        if (items.empty()) return;

        auto* layout = bSkinned ? _phongSkinned.pipelineLayout.get() : _phong.pipelineLayout.get();
        IGraphicsPipeline* boundPipeline = nullptr;
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            if (item.material->getSurfaceAlphaMode() == ESurfaceAlphaMode::Blend) continue;
            IGraphicsPipeline* pipeline = item.material->isDoubleSided()
                ? (bSkinned ? _phongSkinnedDoubleSided.get() : _phongDoubleSided.get())
                : (bSkinned ? _phongSkinned.pipeline.get() : _phong.pipeline.get());
            if (pipeline != boundPipeline) { cmdBuf->bindPipeline(pipeline); boundPipeline = pipeline; }

            if (bSkinned) {
                YA_CORE_ASSERT(inputs.skinningDescriptorSet, "GBufferStage missing skinning descriptor set");
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _phongMatPool.resourceDS(item.materialIndex), _phongMatPool.paramDS(), inputs.skinningDescriptorSet}, {_phongMatPool.paramOffset(item.materialIndex)});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _phongMatPool.resourceDS(item.materialIndex), _phongMatPool.paramDS()}, {_phongMatPool.paramOffset(item.materialIndex)});
            }

            PhongPushConstant pc{.modelMat = item.worldMatrix, .skinningPaletteIndex = item.skinningPaletteIndex};
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(pc), &pc);
            if (bSkinned) {
                item.mesh->drawSkinned(cmdBuf);
            }
            else {
                item.mesh->drawStatic(cmdBuf);
            }
        }
    };

    drawBucket(ctx.geometry.drawBuckets->staticMeshes.phongDrawItems, false);
    drawBucket(ctx.geometry.drawBuckets->skinnedMeshes.phongDrawItems, true);
}

void GBufferStage::drawUnlit(const RenderStageContext& ctx, const FrameInputs& inputs)
{
    if (_unlitPoolRefused) {
        // prepare refused the Unlit pool this frame; binding it would read past its end.
        return;
    }
    YA_PROFILE_FUNCTION();
    auto* cmdBuf = ctx.cmdBuf;
    auto  ds0    = inputs.frameAndLightDescriptorSet;

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        if (items.empty()) return;

        auto* layout = bSkinned ? _unlitSkinned.pipelineLayout.get() : _unlit.pipelineLayout.get();
        IGraphicsPipeline* boundPipeline = nullptr;
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            if (item.material->getSurfaceAlphaMode() == ESurfaceAlphaMode::Blend) continue;
            IGraphicsPipeline* pipeline = item.material->isDoubleSided()
                ? (bSkinned ? _unlitSkinnedDoubleSided.get() : _unlitDoubleSided.get())
                : (bSkinned ? _unlitSkinned.pipeline.get() : _unlit.pipeline.get());
            if (pipeline != boundPipeline) { cmdBuf->bindPipeline(pipeline); boundPipeline = pipeline; }
            if (bSkinned) {
                YA_CORE_ASSERT(inputs.skinningDescriptorSet, "GBufferStage missing skinning descriptor set");
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _unlitMatPool.resourceDS(item.materialIndex), _unlitMatPool.paramDS(), inputs.skinningDescriptorSet}, {_unlitMatPool.paramOffset(item.materialIndex)});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {ds0, _unlitMatPool.resourceDS(item.materialIndex), _unlitMatPool.paramDS()}, {_unlitMatPool.paramOffset(item.materialIndex)});
            }

            UnlitPushConstant pc{
                .modelMat = item.worldMatrix,
                .skinningPaletteIndex = item.skinningPaletteIndex,
            };
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(pc), &pc);
            if (bSkinned) {
                item.mesh->drawSkinned(cmdBuf);
            }
            else {
                item.mesh->drawStatic(cmdBuf);
            }
        }
    };

    drawBucket(ctx.geometry.drawBuckets->staticMeshes.unlitDrawItems, false);
    drawBucket(ctx.geometry.drawBuckets->skinnedMeshes.unlitDrawItems, true);
}

void GBufferStage::drawFallback(const RenderStageContext& ctx, const FrameInputs& inputs)
{
    YA_PROFILE_FUNCTION();
    if (!_fallbackMaterial || _fallbackMaterial->getIndex() < 0) return;

    auto*    cmdBuf = ctx.cmdBuf;
    auto     ds0    = inputs.frameAndLightDescriptorSet;
    uint32_t fbIdx  = static_cast<uint32_t>(_fallbackMaterial->getIndex());

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        if (items.empty()) return;

        auto* pipeline = bSkinned ? _unlitSkinned.pipeline.get() : _unlit.pipeline.get();
        auto* layout   = bSkinned ? _unlitSkinned.pipelineLayout.get() : _unlit.pipelineLayout.get();
        cmdBuf->bindPipeline(pipeline);
        if (bSkinned) {
            YA_CORE_ASSERT(inputs.skinningDescriptorSet, "GBufferStage missing skinning descriptor set");
            cmdBuf->bindDescriptorSets(layout, 0, {ds0, _unlitMatPool.resourceDS(fbIdx), _unlitMatPool.paramDS(), inputs.skinningDescriptorSet}, {_unlitMatPool.paramOffset(fbIdx)});
        }
        else {
            cmdBuf->bindDescriptorSets(layout, 0, {ds0, _unlitMatPool.resourceDS(fbIdx), _unlitMatPool.paramDS()}, {_unlitMatPool.paramOffset(fbIdx)});
        }
        for (const auto& item : items) {
            if (!item.mesh) continue;
            UnlitPushConstant pc{
                .modelMat = item.worldMatrix,
                .skinningPaletteIndex = item.skinningPaletteIndex,
            };
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(pc), &pc);
            if (bSkinned) {
                item.mesh->drawSkinned(cmdBuf);
            }
            else {
                item.mesh->drawStatic(cmdBuf);
            }
        }
    };

    drawBucket(ctx.geometry.drawBuckets->staticMeshes.fallbackDrawItems, false);
    drawBucket(ctx.geometry.drawBuckets->skinnedMeshes.fallbackDrawItems, true);
}

// ═══════════════════════════════════════════════════════════════════════
// Debug GUI
// ═══════════════════════════════════════════════════════════════════════

} // namespace ya
