#include "Render3D/Forward/ForwardViewAuxPasses.h"

#include "Core/Math/Math.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "Render3D/Common/RenderViewportUtils.h"
#include "Resource/Mesh/PrimitiveMeshCache.h"
#include "Scene/Core/Scene.h"
#include "Render3D/Stage/IRenderStage.h"

#include "glm/gtc/type_ptr.hpp"
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace ya
{

namespace
{

static const std::vector<VertexAttribute> kAuxVertexAttributes3 = {
    {.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, position)},
    {.bufferSlot = 0, .location = 1, .format = EVertexAttributeFormat::Float2, .offset = offsetof(ya::Vertex, texCoord0)},
    {.bufferSlot = 0, .location = 2, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, normal)},
};

static const VertexBufferDescription kAuxVBDesc{.slot = 0, .pitch = sizeof(ya::Vertex)};

} // namespace

void ForwardViewAuxPasses::init(const InitDesc& desc)
{
    _render          = desc.render;
    _skyboxFrameDSL  = desc.skyboxFrameDSL;
    initSimple(desc);
    initSkybox(desc);
    initDebug(desc);
}

void ForwardViewAuxPasses::destroy()
{
    _simplePipeline.reset();
    _simplePPL.reset();

    _skyboxPipeline.reset();
    _skyboxPPL.reset();
    _skyboxFrameDSL.reset();
    _skyboxResourceDSL.reset();

    _debugPipeline.reset();
    _debugPPL.reset();
    _debugDSL.reset();

    _render = nullptr;
}

void ForwardViewAuxPasses::beginFrame()
{
    if (_simplePipeline) {
        _simplePipeline->beginFrame();
    }
    if (_skyboxPipeline) {
        _skyboxPipeline->beginFrame();
    }
    if (_debugPipeline) {
        _debugPipeline->beginFrame();
    }
}

void ForwardViewAuxPasses::setDebugMode(EDebugMode mode)
{
    if (mode == _debugMode) {
        return;
    }

    if (_debugPipeline) {
        if (mode == DebugNormalDir) {
            _debugPipelineCI.shaderDesc.defines = {"DEBUG_NORMAL_DIR"};
            _debugPipeline->updateDesc(_debugPipelineCI);
        }
        else if (_debugMode == DebugNormalDir) {
            _debugPipelineCI.shaderDesc.defines = {};
            _debugPipeline->updateDesc(_debugPipelineCI);
        }
    }

    _debugMode     = mode;
    _debugUBO.mode = static_cast<int>(_debugMode);
}

void ForwardViewAuxPasses::refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat)
{
    if (!formats.hasColor()) {
        return;
    }

    // Simple and Debug draw inside the opaque pass, which declares two color
    // targets; Skybox draws in its own pass after the AfterLighting seam and
    // keeps the single colour target.
    if (_simplePipeline) {
        auto ci                                         = _simplePipeline->getDesc();
        ci.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front(), normalFormat};
        ci.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _simplePipeline->updateDesc(std::move(ci));
    }

    if (_skyboxPipeline) {
        auto ci                                         = _skyboxPipeline->getDesc();
        ci.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front()};
        ci.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _skyboxPipeline->updateDesc(std::move(ci));
    }

    if (_debugPipeline) {
        _debugPipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front(), normalFormat};
        _debugPipelineCI.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _debugPipeline->updateDesc(_debugPipelineCI);
    }
}

void ForwardViewAuxPasses::prepare(const RenderStageContext& ctx,
                                       SkyboxFrameUBO& outFrame)
{
    if (ctx.camera.viewExtent.width == 0) {
        return;
    }

    outFrame = SkyboxFrameUBO{
        .proj        = ctx.camera.projection,
        .view        = FMath::dropTranslation(ctx.camera.view),
        .tanHalfFovY = std::tan(ctx.camera.fovYRadians * 0.5f),
        .bOrthographic = ctx.camera.bOrthographic,
    };
}

void ForwardViewAuxPasses::initSimple(const InitDesc& desc)
{
    _simplePPL = IPipelineLayout::create(
        _render, "FwdSimple_PPL", {PushConstantRange{.offset = 0, .size = sizeof(SimplePC), .stageFlags = EShaderStage::Vertex}}, {});

    GraphicsPipelineCreateInfo ci{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _simplePPL.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "SimpleMaterial.slang",
            .vertexBufferDescs = {kAuxVBDesc},
            .vertexAttributes  = kAuxVertexAttributes3,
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
                                   .colorWriteMask      = static_cast<EColorComponent::T>(EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A),
                               }}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _simplePipeline = IGraphicsPipeline::create(_render);
    _simplePipeline->recreate(ci);
}

void ForwardViewAuxPasses::initSkybox(const InitDesc& desc)
{
    auto dsls = IDescriptorSetLayout::create(_render, std::vector<DescriptorSetLayoutDesc>{
        DescriptorSetLayoutDesc{
            .label    = "FwdSkybox_Resource_DSL",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        },
    });
    _skyboxResourceDSL = dsls[0];

    auto pipelineDsls = dsls;
    pipelineDsls.insert(pipelineDsls.begin(), _skyboxFrameDSL);
    _skyboxPPL = IPipelineLayout::create(_render, "FwdSkybox_PPL", {}, pipelineDsls);

    GraphicsPipelineCreateInfo ci{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _skyboxPPL.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "Skybox.slang",
            .vertexBufferDescs = {kAuxVBDesc},
            .vertexAttributes  = kAuxVertexAttributes3,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::Front, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = false, .depthCompareOp = ECompareOp::LessOrEqual},
        .colorBlendState    = {.attachments = {{.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _skyboxPipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_skyboxPipeline && _skyboxPipeline->recreate(ci), "Failed to create Forward Skybox pipeline");

}

void ForwardViewAuxPasses::initDebug(const InitDesc& desc)
{
    if (!_render->supportsGeometryShader()) {
        _debugMode = DebugNone;
        return;
    }

    _debugDSL = IDescriptorSetLayout::create(_render,
                                             DescriptorSetLayoutDesc{
                                                 .label    = "FwdDebug_DSL",
                                                 .bindings = {
                                                     // The DEBUG_NORMAL_DIR variant of DebugRender.slang reads this UBO
                                                     // from geomMain to project the gizmo, so Geometry has to be visible to it.
                                                     {.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment | EShaderStage::Geometry},
                                                 },
                                             });

    _debugPPL = IPipelineLayout::create(
        _render, "FwdDebug_PPL", {PushConstantRange{.offset = 0, .size = sizeof(DebugModelPC), .stageFlags = EShaderStage::Vertex}}, {_debugDSL});

    _debugPipelineCI = GraphicsPipelineCreateInfo{
        .renderPass            = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .pipelineLayout        = _debugPPL.get(),
        .shaderDesc            = ShaderDesc{
            .shaderName        = "DebugRender.slang",
            .vertexBufferDescs = {kAuxVBDesc},
            .vertexAttributes  = kAuxVertexAttributes3,
        },
        .dynamicFeatures    = {EPipelineDynamicFeature::Scissor, EPipelineDynamicFeature::Viewport},
        .primitiveType      = EPrimitiveType::TriangleList,
        .rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = true, .bDepthWriteEnable = true, .depthCompareOp = ECompareOp::LessOrEqual},
        .colorBlendState    = {.attachments = {{
                                   .index               = 0,
                                   .bBlendEnable        = false,
                                   .srcColorBlendFactor = EBlendFactor::One,
                                   .dstColorBlendFactor = EBlendFactor::Zero,
                                   .colorBlendOp        = EBlendOp::Add,
                                   .srcAlphaBlendFactor = EBlendFactor::One,
                                   .dstAlphaBlendFactor = EBlendFactor::Zero,
                                   .alphaBlendOp        = EBlendOp::Add,
                                   .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
                               }}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    };
    _debugPipeline = IGraphicsPipeline::create(_render);
    _debugPipeline->recreate(_debugPipelineCI);
}

void ForwardViewAuxPasses::drawSkybox(const DrawContext& drawCtx)
{
    const auto& ctx = drawCtx.stageCtx;
    auto* cmdBuf = ctx.cmdBuf;
    auto  vpW    = ctx.viewExtent.width;
    auto  vpH    = ctx.viewExtent.height;
    if (vpW == 0 || vpH == 0 || !drawCtx.skybox.bAvailable) return;

    cmdBuf->debugBeginLabel("ForwardSkybox");
    cmdBuf->bindPipeline(_skyboxPipeline.get());
    setSceneViewport(*cmdBuf, vpW, vpH);
    cmdBuf->bindDescriptorSets(_skyboxPPL.get(), 0, {drawCtx.skyboxFrameDescriptorSet, drawCtx.skybox.descriptorSet});
    drawCtx.skybox.mesh->draw(cmdBuf);
    cmdBuf->debugEndLabel();
}

void ForwardViewAuxPasses::drawSimple(const DrawContext& drawCtx)
{
    const auto& ctx          = drawCtx.stageCtx;
    const auto& fd           = *ctx.frameData;
    const auto& staticItems  = fd.drawBuckets.staticMeshes.simpleDrawItems;
    const auto& skinnedItems = fd.drawBuckets.skinnedMeshes.simpleDrawItems;
    auto*       cmdBuf       = ctx.cmdBuf;

    if (staticItems.empty() && skinnedItems.empty()) return;

    cmdBuf->debugBeginLabel("ForwardSimple");
    cmdBuf->bindPipeline(_simplePipeline.get());
    setSceneViewport(*cmdBuf, ctx.viewExtent.width, ctx.viewExtent.height);

    SimplePC pc{};
    const glm::mat4 simpleViewProj = fd.projection * fd.view;

    auto drawBucket = [&](DrawCandidateView items, bool bSkinned)
    {
        for (const auto& item : items) {
            if (!item.mesh || !item.material) continue;
            auto* mat    = static_cast<SimpleMaterial*>(item.material);
            pc.mvp       = simpleViewProj * item.worldMatrix;
            pc.colorType = mat->colorType;
            cmdBuf->pushConstants(_simplePPL.get(), EShaderStage::Vertex, 0, sizeof(SimplePC), &pc);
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

void ForwardViewAuxPasses::drawDirectionOverlay(const DrawContext& drawCtx)
{
    if (drawCtx.directionGizmos.empty()) return;

    const auto& ctx = drawCtx.stageCtx;
    auto* cmdBuf = ctx.cmdBuf;
    cmdBuf->debugBeginLabel("ForwardDirectionOverlay");
    cmdBuf->bindPipeline(_simplePipeline.get());
    setSceneViewport(*cmdBuf, ctx.viewExtent.width, ctx.viewExtent.height);

    SimplePC pc{};
    const glm::mat4 simpleViewProj = ctx.frameData->projection * ctx.frameData->view;

    auto* cone     = PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Cone);
    auto* cylinder = PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Cylinder);

    pc.colorType = _simpleDefaultColorType;
    for (const auto& gizmo : drawCtx.directionGizmos) {
        pc.mvp = simpleViewProj * gizmo.coneModel;
        cmdBuf->pushConstants(_simplePPL.get(), EShaderStage::Vertex, 0, sizeof(SimplePC), &pc);
        cone->draw(cmdBuf);

        pc.mvp = simpleViewProj * gizmo.cylinderModel;
        cmdBuf->pushConstants(_simplePPL.get(), EShaderStage::Vertex, 0, sizeof(SimplePC), &pc);
        cylinder->draw(cmdBuf);
    }

    cmdBuf->debugEndLabel();
}

void ForwardViewAuxPasses::drawDebug(const DrawContext& drawCtx)
{
    if (_debugMode == DebugNone || !_debugPipeline || !drawCtx.debug.ubo.set || !drawCtx.debugDraw.bHasDraws) return;

    const auto& ctx = drawCtx.stageCtx;
    auto*       cmdBuf = ctx.cmdBuf;
    auto vpW = ctx.viewExtent.width;
    auto vpH = ctx.viewExtent.height;
    if (vpW == 0 || vpH == 0) return;

    cmdBuf->debugBeginLabel("ForwardDebug");
    cmdBuf->bindPipeline(_debugPipeline.get());
    setSceneViewport(*cmdBuf, vpW, vpH);

    auto drawItems = [&](DrawCandidateView items, bool bSkinned)
    {
        for (const auto& item : items) {
            if (!item.mesh) continue;
            DebugModelPC pc{.modelMat = item.worldMatrix};
            cmdBuf->bindDescriptorSets(_debugPPL.get(), 0, {drawCtx.debug.ubo.set});
            cmdBuf->pushConstants(_debugPPL.get(), EShaderStage::Vertex, 0, sizeof(DebugModelPC), &pc);
            if (bSkinned) {
                item.mesh->drawSkinned(cmdBuf);
            }
            else {
                item.mesh->drawStatic(cmdBuf);
            }
        }
    };
    for (uint32_t bucketIndex = 0; bucketIndex < drawCtx.debugDraw.count; ++bucketIndex) {
        const auto& bucket = drawCtx.debugDraw.buckets[bucketIndex];
        if (bucket.items.empty()) {
            continue;
        }
        drawItems(bucket.items, bucket.bSkinned);
    }

    cmdBuf->debugEndLabel();
}

} // namespace ya
