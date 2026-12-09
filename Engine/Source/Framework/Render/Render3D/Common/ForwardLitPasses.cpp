#include "Render3D/Common/ForwardLitPasses.h"

#include "Core/Config/ConfigManager.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "Render3D/Common/ShadowShaderDefines.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"
#include "Render3D/Material/MaterialFactory.h"
#include "RHI/Render.h"
#include "Render3D/Common/RenderViewportUtils.h"
// Reads RenderStageContext members; its own header only forward-declares it.
#include "Render3D/Stage/IRenderStage.h"

namespace ya
{

namespace
{

static const std::vector<VertexAttribute> kLitVertexAttributes4 = {
    {.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, position)},
    {.bufferSlot = 0, .location = 1, .format = EVertexAttributeFormat::Float2, .offset = offsetof(ya::Vertex, texCoord0)},
    {.bufferSlot = 0, .location = 2, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, normal)},
    {.bufferSlot = 0, .location = 3, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, tangent)},
};

static const std::vector<VertexAttribute> kLitSkinningVertexAttributes = {
    {.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)},
    {.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)},
};

static const VertexBufferDescription kLitVBDesc{.slot = 0, .pitch = sizeof(ya::Vertex)};

constexpr const char* FORWARD_PBR_CONFIG_DOC_NAME         = "runtime";
constexpr const char* FORWARD_PBR_CONFIG_KEY_IBL_DIFFUSE  = "render.deferred.light.enablePBRDiffuseIBL";
constexpr const char* FORWARD_PBR_CONFIG_KEY_IBL_SPECULAR = "render.deferred.light.enablePBRSpecularIBL";

std::vector<std::string> buildPhongShaderDefines(bool bEnableShadowMapping, bool bEnablePointLightShadow)
{
    std::vector<std::string> defines;
    shadow_defines::appendShadowMappingMacro(defines, bEnableShadowMapping);
    shadow_defines::appendPointLightShadowMacro(defines, bEnablePointLightShadow);
    return defines;
}

std::vector<std::string> buildPBRShaderDefines(bool bEnablePBRDiffuseIBL,
                                               bool bEnablePBRSpecularIBL,
                                               bool bEnableShadowMapping,
                                               bool bEnablePointLightShadow)
{
    std::vector<std::string> defines = {
        std::string("YA_DEFERRED_PBR_ENABLE_IBL_DIFFUSE=") + (bEnablePBRDiffuseIBL ? "1" : "0"),
        std::string("YA_DEFERRED_PBR_ENABLE_IBL_SPECULAR=") + (bEnablePBRSpecularIBL ? "1" : "0"),
    };

    shadow_defines::appendShadowMappingMacro(defines, bEnableShadowMapping);
    shadow_defines::appendPointLightShadowMacro(defines, bEnablePointLightShadow);

    return defines;
}

} // namespace

stdptr<IGraphicsPipeline> ForwardLitPasses::createDoubleSidedVariant(const ShadingPipelineVariant& base)
{
    auto ci = base.pipelineCI;
    ci.rasterizationState.cullMode = ECullMode::None;
    auto pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(pipeline && pipeline->recreate(ci), "Failed to create double-sided forward pipeline");
    return pipeline;
}

stdptr<IGraphicsPipeline> ForwardLitPasses::createTransparentVariant(const ShadingPipelineVariant& base,
                                                                         bool                         bDoubleSided,
                                                                         const char*                  label)
{
    auto ci = base.pipelineCI;
    ci.pipelineRenderingInfo.label         = label;
    ci.depthStencilState.bDepthWriteEnable = false;
    if (bDoubleSided) {
        ci.rasterizationState.cullMode = ECullMode::None;
    }
    auto pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(pipeline && pipeline->recreate(ci), "Failed to create transparent forward pipeline");
    return pipeline;
}

void ForwardLitPasses::init(const InitDesc& desc)
{
    _render                = desc.render;
    _shadowState           = desc.shadowState;
    _skinningDSL           = desc.skinningDSL;

    _pbrFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdPBR_Frame_DSL",
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _phongFrameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "FwdPhong_Frame_DSL",
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
            },
        });

    initPBR(desc);
    initPhong(desc);
}

void ForwardLitPasses::destroy()
{
    _pbrMatPool = {};
    _pbrStatic = {};
    _pbrSkinned = {};
    _pbrFrameDSL.reset();
    _pbrResourceDSL.reset();
    _pbrParamDSL.reset();

    _phongMatPool = {};
    _phongStatic = {};
    _phongSkinned = {};
    _phongFrameDSL.reset();
    _phongResourceDSL.reset();
    _phongParamDSL.reset();

    _skinningDSL.reset();
    _render = nullptr;
}

void ForwardLitPasses::beginFrame()
{
    if (_pbrStatic.pipeline) {
        _pbrStatic.pipeline->beginFrame();
    }
    if (_pbrSkinned.pipeline) {
        _pbrSkinned.pipeline->beginFrame();
    }
    if (_phongStatic.pipeline) {
        _phongStatic.pipeline->beginFrame();
    }
    if (_phongSkinned.pipeline) {
        _phongSkinned.pipeline->beginFrame();
    }
}

void ForwardLitPasses::refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat)
{
    if (!formats.hasColor()) {
        return;
    }

    auto refreshVariant = [&](ShadingPipelineVariant& variant)
    {
        if (!variant.pipeline) {
            return;
        }
        // Second target: world normal, so the AfterLighting seam reads a real
        // normal instead of reconstructing one from the depth gradient.
        variant.pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front(), normalFormat};
        variant.pipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        variant.pipeline->updateDesc(variant.pipelineCI);
    };

    refreshVariant(_pbrStatic);
    refreshVariant(_pbrSkinned);
    refreshVariant(_phongStatic);
    refreshVariant(_phongSkinned);
}

void ForwardLitPasses::refreshTransparentFormats(EFormat::T colorFormat, EFormat::T depthFormat)
{
    if (_bTransparentFormatsSet && _transparentColorFormat == colorFormat && _transparentDepthFormat == depthFormat) {
        return;
    }
    _bTransparentFormatsSet = true;
    _transparentColorFormat = colorFormat;
    _transparentDepthFormat = depthFormat;

    for (ShadingPipelineVariant* variant : {&_pbrStatic, &_pbrSkinned, &_phongStatic, &_phongSkinned}) {
        if (!variant->pipeline) {
            continue;
        }
        variant->pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {colorFormat};
        variant->pipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = depthFormat;
    }

    if (_pbrStatic.pipeline) {
        _pbrStaticTransparent        = createTransparentVariant(_pbrStatic, false, "Fwd PBR Static Transparent");
        _pbrStaticTransparentDoubleSided = createTransparentVariant(_pbrStatic, true, "Fwd PBR Static Transparent Double-Sided");
    }
    if (_pbrSkinned.pipeline) {
        _pbrSkinnedTransparent        = createTransparentVariant(_pbrSkinned, false, "Fwd PBR Skinned Transparent");
        _pbrSkinnedTransparentDoubleSided = createTransparentVariant(_pbrSkinned, true, "Fwd PBR Skinned Transparent Double-Sided");
    }
    if (_phongStatic.pipeline) {
        _phongStaticTransparent        = createTransparentVariant(_phongStatic, false, "Fwd Phong Static Transparent");
        _phongStaticTransparentDoubleSided = createTransparentVariant(_phongStatic, true, "Fwd Phong Static Transparent Double-Sided");
    }
    if (_phongSkinned.pipeline) {
        _phongSkinnedTransparent        = createTransparentVariant(_phongSkinned, false, "Fwd Phong Skinned Transparent");
        _phongSkinnedTransparentDoubleSided = createTransparentVariant(_phongSkinned, true, "Fwd Phong Skinned Transparent Double-Sided");
    }
}

void ForwardLitPasses::prepare(const RenderStageContext& ctx, ForwardFramePayloads& outPayloads)
{
    if (!ctx.frameData) {
        return;
    }

    preparePBR(ctx, outPayloads.pbrFrame, outPayloads.pbrLight);
    preparePhong(ctx, outPayloads.phongFrame, outPayloads.phongLight, outPayloads.phongDebug);
}

void ForwardLitPasses::initPBR(const InitDesc& desc)
{
    auto& configManager    = ConfigManager::get();
    _bEnablePBRDiffuseIBL  = configManager.getOr<bool>(FORWARD_PBR_CONFIG_DOC_NAME, FORWARD_PBR_CONFIG_KEY_IBL_DIFFUSE, _bEnablePBRDiffuseIBL);
    _bEnablePBRSpecularIBL = configManager.getOr<bool>(FORWARD_PBR_CONFIG_DOC_NAME, FORWARD_PBR_CONFIG_KEY_IBL_SPECULAR, _bEnablePBRSpecularIBL);

    auto dsls = IDescriptorSetLayout::create(
        _render,
        {
            DescriptorSetLayoutDesc{
                .label    = "FwdPBR_Resource_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 4, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 5, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 6, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "FwdPBR_Param_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "FwdPBR_Environment_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                },
            },
        });
    // The shadow set layout is the pipeline's own: one layout, one place that
    // decides its bindings. A copy here silently drifts (a new binding then
    // exists in the shader but not in the pipeline the draw binds).
    dsls.push_back(desc.shadowDSL);

    _pbrResourceDSL = dsls[0];
    _pbrParamDSL    = dsls[1];

    auto pipelineDsls = dsls;
    pipelineDsls.insert(pipelineDsls.begin(), _pbrFrameDSL);

    _pbrStatic.pipelineLayout = IPipelineLayout::create(
        _render,
        "FwdPBR_Static_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(PBRPushConstant), .stageFlags = EShaderStage::Vertex}},
        pipelineDsls);

    _pbrStatic.pipelineCI = GraphicsPipelineCreateInfo{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _pbrStatic.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "PBRForward.slang",
            .vertexBufferDescs = {kLitVBDesc},
            .vertexAttributes  = kLitVertexAttributes4,
            .defines           = buildPBRShaderDefines(_bEnablePBRDiffuseIBL, _bEnablePBRSpecularIBL, _shadowState.bEnableShadowMapping, _shadowState.bEnablePointLightShadow),
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Scissor, EPipelineDynamicFeature::Viewport},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .multisampleState   = {.sampleCount = ESampleCount::Sample_1},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = {.attachments = {{
                                   .index               = 0,
                                   .bBlendEnable        = true,
                                   .srcColorBlendFactor = EBlendFactor::SrcAlpha,
                                   .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                                   .colorBlendOp        = EBlendOp::Add,
                                   .srcAlphaBlendFactor = EBlendFactor::SrcAlpha,
                                   .dstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                                   .alphaBlendOp        = EBlendOp::Add,
                                   .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
                               }}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _pbrStatic.pipeline = IGraphicsPipeline::create(_render);
    _pbrStatic.pipeline->recreate(_pbrStatic.pipelineCI);
    _pbrStaticDoubleSided = createDoubleSidedVariant(_pbrStatic);
    _pbrStaticTransparent = createTransparentVariant(_pbrStatic, false, "Fwd PBR Static Transparent");
    _pbrStaticTransparentDoubleSided = createTransparentVariant(_pbrStatic, true, "Fwd PBR Static Transparent Double-Sided");

    auto skinnedDsls = pipelineDsls;
    skinnedDsls.push_back(_skinningDSL);
    _pbrSkinned.pipelineLayout = IPipelineLayout::create(
        _render,
        "FwdPBR_Skinned_PPL",
        {PushConstantRange{.offset = 0, .size = sizeof(PBRPushConstant), .stageFlags = EShaderStage::Vertex}},
        skinnedDsls);

    _pbrSkinned.pipelineCI                         = _pbrStatic.pipelineCI;
    _pbrSkinned.pipelineCI.pipelineLayout          = _pbrSkinned.pipelineLayout.get();
    _pbrSkinned.pipelineCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    _pbrSkinned.pipelineCI.shaderDesc.vertexAttributes = kLitVertexAttributes4;
    _pbrSkinned.pipelineCI.shaderDesc.vertexAttributes.insert(_pbrSkinned.pipelineCI.shaderDesc.vertexAttributes.end(), kLitSkinningVertexAttributes.begin(), kLitSkinningVertexAttributes.end());
    _pbrSkinned.pipelineCI.shaderDesc.defines.push_back("ENABLE_SKINNING 1");
    _pbrSkinned.pipelineCI.shaderDesc.defines.push_back(std::format("SKINNING_SET_INDEX {}", skinnedDsls.size() - 1));
    _pbrSkinned.pipeline = IGraphicsPipeline::create(_render);
    _pbrSkinned.pipeline->recreate(_pbrSkinned.pipelineCI);
    _pbrSkinnedDoubleSided = createDoubleSidedVariant(_pbrSkinned);
    _pbrSkinnedTransparent = createTransparentVariant(_pbrSkinned, false, "Fwd PBR Skinned Transparent");
    _pbrSkinnedTransparentDoubleSided = createTransparentVariant(_pbrSkinned, true, "Fwd PBR Skinned Transparent Double-Sided");

    constexpr uint32_t pbrTextureCount = PBRMaterial::EResource::Count;
    _pbrMatPool.init(
        _render, _pbrParamDSL, _pbrResourceDSL, [pbrTextureCount](uint32_t n) -> std::vector<DescriptorPoolSize>
        { return {
              {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
              {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * pbrTextureCount},
          }; },
        16);
    _pbrPoolRecreated = true;
}

void ForwardLitPasses::initPhong(const InitDesc& desc)
{
    auto dsls = IDescriptorSetLayout::create(
        _render,
        {
            DescriptorSetLayoutDesc{
                .label    = "FwdPhong_Resource_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                    {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "FwdPhong_Param_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment},
                },
            },
            DescriptorSetLayoutDesc{
                .label    = "FwdPhong_Skybox_DSL",
                .bindings = {
                    {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                },
            },
        });
    dsls.push_back(desc.shadowDSL);

    _phongResourceDSL = dsls[0];
    _phongParamDSL    = dsls[1];

    auto pipelineDsls = dsls;
    pipelineDsls.insert(pipelineDsls.begin(), _phongFrameDSL);

    _phongStatic.pipelineLayout = IPipelineLayout::create(
        _render, "FwdPhong_Static_PPL", {PushConstantRange{.offset = 0, .size = sizeof(PhongModelPC), .stageFlags = EShaderStage::Vertex}}, pipelineDsls);

    _phongStatic.pipelineCI = GraphicsPipelineCreateInfo{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _phongStatic.pipelineLayout.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "PhongLit.slang",
            .vertexBufferDescs = {kLitVBDesc},
            .vertexAttributes  = kLitVertexAttributes4,
            .defines           = buildPhongShaderDefines(_shadowState.bEnableShadowMapping, _shadowState.bEnablePointLightShadow),
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Scissor, EPipelineDynamicFeature::Viewport},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .multisampleState   = {.sampleCount = ESampleCount::Sample_1},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::Less},
        .colorBlendState    = {.attachments = {{
                                   .index               = 0,
                                   .bBlendEnable        = true,
                                   .srcColorBlendFactor = EBlendFactor::SrcAlpha,
                                   .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                                   .colorBlendOp        = EBlendOp::Add,
                                   .srcAlphaBlendFactor = EBlendFactor::SrcAlpha,
                                   .dstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                                   .alphaBlendOp        = EBlendOp::Add,
                                   .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
                               }}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _phongStatic.pipeline = IGraphicsPipeline::create(_render);
    _phongStatic.pipeline->recreate(_phongStatic.pipelineCI);
    _phongStaticDoubleSided = createDoubleSidedVariant(_phongStatic);
    _phongStaticTransparent = createTransparentVariant(_phongStatic, false, "Fwd Phong Static Transparent");
    _phongStaticTransparentDoubleSided = createTransparentVariant(_phongStatic, true, "Fwd Phong Static Transparent Double-Sided");

    auto skinnedDsls = pipelineDsls;
    skinnedDsls.push_back(_skinningDSL);
    _phongSkinned.pipelineLayout = IPipelineLayout::create(
        _render, "FwdPhong_Skinned_PPL", {PushConstantRange{.offset = 0, .size = sizeof(PhongModelPC), .stageFlags = EShaderStage::Vertex}}, skinnedDsls);

    _phongSkinned.pipelineCI                         = _phongStatic.pipelineCI;
    _phongSkinned.pipelineCI.pipelineLayout          = _phongSkinned.pipelineLayout.get();
    _phongSkinned.pipelineCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
    };
    _phongSkinned.pipelineCI.shaderDesc.vertexAttributes = kLitVertexAttributes4;
    _phongSkinned.pipelineCI.shaderDesc.vertexAttributes.insert(_phongSkinned.pipelineCI.shaderDesc.vertexAttributes.end(), kLitSkinningVertexAttributes.begin(), kLitSkinningVertexAttributes.end());
    _phongSkinned.pipelineCI.shaderDesc.defines.push_back("ENABLE_SKINNING 1");
    _phongSkinned.pipelineCI.shaderDesc.defines.push_back(std::format("SKINNING_SET_INDEX {}", skinnedDsls.size() - 1));
    _phongSkinned.pipeline = IGraphicsPipeline::create(_render);
    _phongSkinned.pipeline->recreate(_phongSkinned.pipelineCI);
    _phongSkinnedDoubleSided = createDoubleSidedVariant(_phongSkinned);
    _phongSkinnedTransparent = createTransparentVariant(_phongSkinned, false, "Fwd Phong Skinned Transparent");
    _phongSkinnedTransparentDoubleSided = createTransparentVariant(_phongSkinned, true, "Fwd Phong Skinned Transparent Double-Sided");

    constexpr uint32_t phongTextureCount = 4;
    _phongMatPool.init(
        _render, _phongParamDSL, _phongResourceDSL, [phongTextureCount](uint32_t n) -> std::vector<DescriptorPoolSize>
        { return {
              {.type = EPipelineDescriptorType::UniformBufferDynamic, .descriptorCount = 1},
              {.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = n * phongTextureCount},
          }; },
        16);
    _phongPoolRecreated = true;
    _phongDebug = {};
}

void ForwardLitPasses::preparePBR(const RenderStageContext& ctx,
                                          PBRFrameUBO& outFrame,
                                          PBRLightUBO& outLight)
{
    const auto& fd = *ctx.frameData;

    uint32_t materialCount = MaterialFactory::get()->getMaterialSize<PBRMaterial>();
    const FPoolCapacityDecision pbrPool = _pbrMatPool.ensureCapacity(materialCount);
    _pbrPoolRefused           = pbrPool.bRefused;
    _pbrPoolRecreated         = pbrPool.bGrow;

    outFrame.projMat   = fd.projection;
    outFrame.viewMat   = fd.view;
    outFrame.cameraPos = fd.cameraPos;

    fillPBRLightFromFrameData(fd, outLight);

    preparePBRMaterials(fd);
    _pbrPoolRecreated = false;
}

void ForwardLitPasses::preparePhong(const RenderStageContext& ctx,
                                            PhongFrameUBO& outFrame,
                                            PhongLightUBO& outLight,
                                            PhongDebugUBO& outDebug)
{
    const auto& fd = *ctx.frameData;

    uint32_t materialCount = MaterialFactory::get()->getMaterialSize<PhongMaterial>();
    const FPoolCapacityDecision phongPool = _phongMatPool.ensureCapacity(materialCount);
    _phongPoolRefused           = phongPool.bRefused;
    _phongPoolRecreated         = phongPool.bGrow;

    outFrame.projMat    = fd.projection;
    outFrame.viewMat    = fd.view;
    outFrame.resolution = glm::ivec2(ctx.viewExtent.width, ctx.viewExtent.height);
    // Frame constants are stage-context facts, filled from the frame packet in
    // one place -- not a per-view copy the View's prepared data would carry.
    outFrame.frameIdx   = static_cast<int32_t>(ctx.hostTick);
    outFrame.time       = ctx.timeSeconds;
    outFrame.cameraPos  = fd.cameraPos;

    fillPhongLightFromFrameData(fd, outLight);
    outDebug = _phongDebug;

    preparePhongMaterials(fd);
    _phongPoolRecreated = false;
}

void ForwardLitPasses::preparePBRMaterials(const ViewRenderData& fd)
{
    uint32_t         materialCount   = MaterialFactory::get()->getMaterialSize<PBRMaterial>();
    std::vector<int> preparedMaterial(materialCount, 0);

    auto prepareBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            if (!item.material) continue;
            auto* material = static_cast<PBRMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t matIdx = material->getIndex();
            if (preparedMaterial[matIdx]) continue;

            _pbrMatPool.flushDirty(
                material, _pbrPoolRecreated, [](IBuffer* arena, uint32_t offset, PBRMaterial* mat)
                {
                    const auto& src = mat->getParams();
                    arena->writeData(&src, sizeof(PBRMaterial::ParamUBO), offset);
                },
                [&](DescriptorSetHandle ds, PBRMaterial* mat)
                {
                    _render->getDescriptorHelper()->updateDescriptorSets(
                        {
                            IDescriptorSetHelper::writeOneImage(ds, 0, mat->getTextureBinding(PBRMaterial::EResource::AlbedoTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 1, mat->getTextureBinding(PBRMaterial::EResource::NormalTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 2, mat->getTextureBinding(PBRMaterial::EResource::MetallicTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 3, mat->getTextureBinding(PBRMaterial::EResource::RoughnessTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 4, mat->getTextureBinding(PBRMaterial::EResource::AOTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 5, mat->getTextureBinding(PBRMaterial::EResource::MetallicRoughnessTexture)),
                            IDescriptorSetHelper::writeOneImage(ds, 6, mat->getTextureBinding(PBRMaterial::EResource::EmissiveTexture)),
                        },
                        {});
                });
            preparedMaterial[matIdx] = 1;
        }
    };

    prepareBucket(fd.drawBuckets.staticMeshes.pbrDrawItems);
    prepareBucket(fd.drawBuckets.skinnedMeshes.pbrDrawItems);
}

void ForwardLitPasses::preparePhongMaterials(const ViewRenderData& fd)
{
    uint32_t         materialCount   = MaterialFactory::get()->getMaterialSize<PhongMaterial>();
    std::vector<int> preparedMaterial(materialCount, 0);

    auto prepareBucket = [&](DrawCandidateView items)
    {
        for (const auto& item : items) {
            if (!item.material) continue;
            auto* material = static_cast<PhongMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t matIdx = material->getIndex();
            if (preparedMaterial[matIdx]) continue;

            _phongMatPool.flushDirty(
                material, _phongPoolRecreated, [&](IBuffer* arena, uint32_t offset, PhongMaterial* mat)
                {
                    const auto& params = mat->getParams();
                    arena->writeData(&params, sizeof(PhongMaterial::ParamUBO), offset);
                },
                [&](DescriptorSetHandle ds, PhongMaterial* mat)
                {
                    auto diffuse    = getDescriptorImageInfo(mat->getTextureBinding(PhongMaterial::EResource::DiffuseTexture));
                    auto specular   = getDescriptorImageInfo(mat->getTextureBinding(PhongMaterial::EResource::SpecularTexture));
                    auto reflection = getDescriptorImageInfo(mat->getTextureBinding(PhongMaterial::EResource::ReflectionTexture));
                    auto normal     = getDescriptorImageInfo(mat->getTextureBinding(PhongMaterial::EResource::NormalTexture));

                    _render->getDescriptorHelper()->updateDescriptorSets(
                        {
                            IDescriptorSetHelper::genImageWrite(ds, 0, 0, EPipelineDescriptorType::CombinedImageSampler, {diffuse}),
                            IDescriptorSetHelper::genImageWrite(ds, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {specular}),
                            IDescriptorSetHelper::genImageWrite(ds, 2, 0, EPipelineDescriptorType::CombinedImageSampler, {reflection}),
                            IDescriptorSetHelper::genImageWrite(ds, 3, 0, EPipelineDescriptorType::CombinedImageSampler, {normal}),
                        },
                        {});
                });
            preparedMaterial[matIdx] = 1;
        }
    };

    prepareBucket(fd.drawBuckets.staticMeshes.phongDrawItems);
    prepareBucket(fd.drawBuckets.skinnedMeshes.phongDrawItems);
}

void ForwardLitPasses::drawPBR(const DrawContext& drawCtx)
{
    drawPBRImpl(drawCtx, false);
}

void ForwardLitPasses::drawTransparentPBR(const DrawContext& drawCtx)
{
    drawPBRImpl(drawCtx, true);
}

void ForwardLitPasses::drawPBRImpl(const DrawContext& drawCtx, bool bTransparent)
{
    if (_pbrPoolRefused) {
        // prepare refused the PBR pool this frame; binding it would read past its end.
        return;
    }
    const auto& ctx           = drawCtx.stageCtx;
    const auto& fd            = *ctx.frameData;
    const auto& staticBucket  = fd.drawBuckets.staticMeshes.pbrDrawItems;
    const auto& skinnedBucket = fd.drawBuckets.skinnedMeshes.pbrDrawItems;
    const auto  staticItems   = bTransparent ? staticBucket.transparentView() : staticBucket.opaqueView();
    const auto  skinnedItems  = bTransparent ? skinnedBucket.transparentView() : skinnedBucket.opaqueView();
    auto*       cmdBuf        = ctx.cmdBuf;

    if (staticItems.empty() && skinnedItems.empty()) {
        return;
    }

    cmdBuf->debugBeginLabel(bTransparent ? "ForwardPBRTransparent" : "ForwardPBR");
    setSceneViewport(*cmdBuf, ctx.viewExtent.width, ctx.viewExtent.height);

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            auto* material = static_cast<PBRMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t            matIdx     = material->getIndex();
            DescriptorSetHandle resourceDS = _pbrMatPool.resourceDS(matIdx);
            DescriptorSetHandle paramDS    = _pbrMatPool.paramDS();
            const uint32_t      paramOff   = _pbrMatPool.paramOffset(matIdx);

            auto& pipelineVariant = bSkinned ? _pbrSkinned : _pbrStatic;
            auto* layout = pipelineVariant.pipelineLayout.get();
            IGraphicsPipeline* pipeline = nullptr;
            if (bTransparent) {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _pbrSkinnedTransparentDoubleSided.get() : _pbrStaticTransparentDoubleSided.get())
                    : (bSkinned ? _pbrSkinnedTransparent.get() : _pbrStaticTransparent.get());
            }
            else {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _pbrSkinnedDoubleSided.get() : _pbrStaticDoubleSided.get())
                    : pipelineVariant.pipeline.get();
            }
            cmdBuf->bindPipeline(pipeline);
            if (bSkinned) {
                cmdBuf->bindDescriptorSets(layout, 0, {
                    drawCtx.pbrFrameDescriptorSet,
                    resourceDS,
                    paramDS,
                    drawCtx.environmentLightingDescriptorSet,
                    drawCtx.depthBufferShadowDS,
                    drawCtx.skinningDS,
                }, {paramOff});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {
                    drawCtx.pbrFrameDescriptorSet,
                    resourceDS,
                    paramDS,
                    drawCtx.environmentLightingDescriptorSet,
                    drawCtx.depthBufferShadowDS,
                }, {paramOff});
            }

            PBRPushConstant pc{.modelMat = item.worldMatrix, .skinningPaletteIndex = item.skinningPaletteIndex};
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(PBRPushConstant), &pc);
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

void ForwardLitPasses::drawPhong(const DrawContext& drawCtx)
{
    drawPhongImpl(drawCtx, false);
}

void ForwardLitPasses::drawTransparentPhong(const DrawContext& drawCtx)
{
    drawPhongImpl(drawCtx, true);
}

void ForwardLitPasses::drawPhongImpl(const DrawContext& drawCtx, bool bTransparent)
{
    if (_phongPoolRefused) {
        // prepare refused the Phong pool this frame; binding it would read past its end.
        return;
    }
    const auto& ctx           = drawCtx.stageCtx;
    const auto& fd            = *ctx.frameData;
    const auto& staticBucket  = fd.drawBuckets.staticMeshes.phongDrawItems;
    const auto& skinnedBucket = fd.drawBuckets.skinnedMeshes.phongDrawItems;
    const auto  staticItems   = bTransparent ? staticBucket.transparentView() : staticBucket.opaqueView();
    const auto  skinnedItems  = bTransparent ? skinnedBucket.transparentView() : skinnedBucket.opaqueView();
    auto*       cmdBuf        = ctx.cmdBuf;

    if (staticItems.empty() && skinnedItems.empty()) {
        return;
    }

    cmdBuf->debugBeginLabel(bTransparent ? "ForwardPhongTransparent" : "ForwardPhong");
    setSceneViewport(*cmdBuf, ctx.viewExtent.width, ctx.viewExtent.height);

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            auto* material = static_cast<PhongMaterial*>(item.material);
            if (material->getIndex() < 0) continue;

            uint32_t            matIdx     = material->getIndex();
            DescriptorSetHandle resourceDS = _phongMatPool.resourceDS(matIdx);
            DescriptorSetHandle paramDS    = _phongMatPool.paramDS();
            const uint32_t      paramOff   = _phongMatPool.paramOffset(matIdx);

            auto& pipelineVariant = bSkinned ? _phongSkinned : _phongStatic;
            auto* layout = pipelineVariant.pipelineLayout.get();
            IGraphicsPipeline* pipeline = nullptr;
            if (bTransparent) {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _phongSkinnedTransparentDoubleSided.get() : _phongStaticTransparentDoubleSided.get())
                    : (bSkinned ? _phongSkinnedTransparent.get() : _phongStaticTransparent.get());
            }
            else {
                pipeline = material->isDoubleSided()
                    ? (bSkinned ? _phongSkinnedDoubleSided.get() : _phongStaticDoubleSided.get())
                    : pipelineVariant.pipeline.get();
            }
            cmdBuf->bindPipeline(pipeline);
            if (bSkinned) {
                cmdBuf->bindDescriptorSets(layout, 0, {
                    drawCtx.phongFrameDescriptorSet,
                    resourceDS,
                    paramDS,
                    drawCtx.skyboxDescriptorSet,
                    drawCtx.depthBufferShadowDS,
                    drawCtx.skinningDS,
                }, {paramOff});
            }
            else {
                cmdBuf->bindDescriptorSets(layout, 0, {
                    drawCtx.phongFrameDescriptorSet,
                    resourceDS,
                    paramDS,
                    drawCtx.skyboxDescriptorSet,
                    drawCtx.depthBufferShadowDS,
                }, {paramOff});
            }

            PhongModelPC pc{.modelMat = item.worldMatrix, .skinningPaletteIndex = item.skinningPaletteIndex};
            cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(PhongModelPC), &pc);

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

void ForwardLitPasses::applyShadowState(const ShadowRuntimeState& shadowState)
{
    // Phong now carries both macros, so a point-light switch rebuilds it as well.
    const bool bShadowDefinesChanged = _shadowState.bEnableShadowMapping != shadowState.bEnableShadowMapping ||
                                       _shadowState.bEnablePointLightShadow != shadowState.bEnablePointLightShadow;

    _shadowState = shadowState;

    if (bShadowDefinesChanged) {
        _phongStatic.pipelineCI.shaderDesc.defines = buildPhongShaderDefines(_shadowState.bEnableShadowMapping, _shadowState.bEnablePointLightShadow);
        _phongStatic.pipeline->updateDesc(_phongStatic.pipelineCI);

        _phongSkinned.pipelineCI.shaderDesc.defines = buildPhongShaderDefines(_shadowState.bEnableShadowMapping, _shadowState.bEnablePointLightShadow);
        _phongSkinned.pipelineCI.shaderDesc.defines.push_back("ENABLE_SKINNING 1");
        _phongSkinned.pipeline->updateDesc(_phongSkinned.pipelineCI);
    }

    if (bShadowDefinesChanged) {
        _pbrStatic.pipelineCI.shaderDesc.defines = buildPBRShaderDefines(
            _bEnablePBRDiffuseIBL,
            _bEnablePBRSpecularIBL,
            _shadowState.bEnableShadowMapping,
            _shadowState.bEnablePointLightShadow);
        _pbrStatic.pipeline->updateDesc(_pbrStatic.pipelineCI);

        _pbrSkinned.pipelineCI.shaderDesc.defines = buildPBRShaderDefines(
            _bEnablePBRDiffuseIBL,
            _bEnablePBRSpecularIBL,
            _shadowState.bEnableShadowMapping,
            _shadowState.bEnablePointLightShadow);
        _pbrSkinned.pipelineCI.shaderDesc.defines.push_back("ENABLE_SKINNING 1");
        _pbrSkinned.pipeline->updateDesc(_pbrSkinned.pipelineCI);
    }
}

void ForwardLitPasses::fillPBRLightFromFrameData(const ViewRenderData& fd,
                                                         PBRLightUBO& outLight)
{
    outLight              = {};
    outLight.hasDirLight  = false;
    if (fd.sceneSnapshot && fd.sceneSnapshot->bHasDirectionalLight) {
        const SceneDirectionalLightData& source = fd.sceneSnapshot->directionalLightSource;
        outLight.dirLight.dir          = source.direction;
        outLight.dirLight.color        = source.color;
        outLight.dirLight.intensity    = source.intensity;
        outLight.dirLight.cascadeCount = fd.directionalCascades.count;
        outLight.dirLight.shadowFilter = static_cast<uint32_t>(_shadowState.filter);
        outLight.dirLight.shadowTexelSize = _shadowState.shadowMapResolution > 0
                                                ? 1.0f / static_cast<float>(_shadowState.shadowMapResolution)
                                                : 0.0f;
        outLight.dirLight.biasTexels = _shadowState.directionalBiasTexels;
        outLight.dirLight.normalBiasTexels = _shadowState.normalBiasTexels;
        for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
            outLight.dirLight.shadowMatrices[cascadeIndex] = fd.directionalCascades.viewProjections[cascadeIndex];
            outLight.dirLight.cascadeSplits[cascadeIndex]  = fd.directionalCascades.splits[cascadeIndex];
            // One texel of this cascade in world units: the bias law multiplies the
            // texel-count settings by it, so the offset keeps the same relative size
            // at every cascade.
            outLight.dirLight.cascadeTexelWorld[cascadeIndex] =
                _shadowState.shadowMapResolution > 0
                    ? (2.0f * fd.directionalCascades.radii[cascadeIndex]) /
                          static_cast<float>(_shadowState.shadowMapResolution)
                    : 0.0f;
            outLight.dirLight.cascadeDepthRange[cascadeIndex] =
                fd.directionalCascades.depthRanges[cascadeIndex];
        }
        outLight.hasDirLight            = true;
    }


    // The forward shader's ring stays at MAX_POINT_LIGHTS: the deferred path
    // owns the unbounded storage buffer, and frameData now carries as many
    // lights as the scene has.
    outLight.numLightInstances = std::min<uint32_t>(fd.numLightInstances, MAX_POINT_LIGHTS);
    for (uint32_t i = 0; i < outLight.numLightInstances; ++i) {
        const auto& src = fd.lightInstances[i];
        auto&       dst = outLight.lightInstances[i];
        dst             = {};
        dst.position    = src.position;
        dst.color       = src.color;
        dst.intensity   = src.intensity;
        dst.range       = src.range;
        dst.spotDir     = src.spotDir;
        dst.innerCos    = src.innerCos;
        dst.outerCos    = src.outerCos;
        dst.kind        = src.kind;
        // The View's selection already decided which map this light reads; the
        // map's texel size and depth slack are pipeline state, filled here once.
        const bool bSpot          = src.kind == kSpotLightKind;
        dst.shadow.mapIndex       = src.shadow.mapIndex;
        dst.shadow.viewProjection = src.shadow.viewProjection;
        dst.shadow.texelSize      = bSpot ? _shadowState.spotShadowTexelSize
                                          : 1.0f / static_cast<float>(SHADOW_POINT_RESOLUTION);
        dst.shadow.bias           = bSpot ? _shadowState.bias : 0.0f;
    }
}

void ForwardLitPasses::fillPhongLightFromFrameData(const ViewRenderData& fd,
                                                           PhongLightUBO& outLight)
{
    outLight.hasDirectionalLight = fd.sceneSnapshot && fd.sceneSnapshot->bHasDirectionalLight;
    if (fd.sceneSnapshot && fd.sceneSnapshot->bHasDirectionalLight) {
        const SceneDirectionalLightData& source = fd.sceneSnapshot->directionalLightSource;
        outLight.dirLight.direction    = source.direction;
        outLight.dirLight.color        = source.color;
        outLight.dirLight.intensity    = source.intensity;
        outLight.dirLight.cascadeCount = fd.directionalCascades.count;
        outLight.dirLight.shadowFilter = static_cast<uint32_t>(_shadowState.filter);
        outLight.dirLight.shadowTexelSize = _shadowState.shadowMapResolution > 0
                                                ? 1.0f / static_cast<float>(_shadowState.shadowMapResolution)
                                                : 0.0f;
        outLight.dirLight.biasTexels = _shadowState.directionalBiasTexels
                                           ? _shadowState.directionalBiasTexels
                                           : 0.0f;
        outLight.dirLight.normalBiasTexels = _shadowState.normalBiasTexels;
        for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
            outLight.dirLight.shadowMatrices[cascadeIndex] = fd.directionalCascades.viewProjections[cascadeIndex];
            outLight.dirLight.cascadeSplits[cascadeIndex]  = fd.directionalCascades.splits[cascadeIndex];
            // One texel of this cascade in world units: the bias law multiplies the
            // texel-count settings by it, so the offset keeps the same relative size
            // at every cascade.
            outLight.dirLight.cascadeTexelWorld[cascadeIndex] =
                _shadowState.shadowMapResolution > 0
                    ? (2.0f * fd.directionalCascades.radii[cascadeIndex]) /
                          static_cast<float>(_shadowState.shadowMapResolution)
                    : 0.0f;
            outLight.dirLight.cascadeDepthRange[cascadeIndex] =
                fd.directionalCascades.depthRanges[cascadeIndex];
        }
    }


    outLight.numLightInstances = std::min<uint32_t>(fd.numLightInstances, MAX_POINT_LIGHTS);
    for (uint32_t i = 0; i < outLight.numLightInstances; ++i) {
        const auto& src = fd.lightInstances[i];
        auto&       dst = outLight.lightInstances[i];
        dst           = {};
        dst.kind      = src.kind;
        dst.position  = src.position;
        dst.color     = src.color;
        dst.intensity = src.intensity;
        dst.range     = src.range;
        dst.spotDir   = src.spotDir;
        dst.innerCos  = src.innerCos;
        dst.outerCos  = src.outerCos;
        const bool bSpot          = src.kind == kSpotLightKind;
        dst.shadow.mapIndex       = src.shadow.mapIndex;
        dst.shadow.viewProjection = src.shadow.viewProjection;
        dst.shadow.texelSize      = bSpot ? _shadowState.spotShadowTexelSize
                                          : 1.0f / static_cast<float>(SHADOW_POINT_RESOLUTION);
        dst.shadow.bias           = bSpot ? _shadowState.bias : 0.0f;
    }
}

DescriptorImageInfo ForwardLitPasses::getDescriptorImageInfo(const TextureBinding& tb) const
{
    return DescriptorImageInfo(tb.getImageViewHandle(), tb.getSamplerHandle(), EImageLayout::ShaderReadOnlyOptimal);
}

} // namespace ya
