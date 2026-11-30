#include "Render3D/Common/EntityIdPass.h"

#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "Render3D/ViewRenderData.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Common/RenderViewportUtils.h"

namespace ya
{

namespace
{

constexpr std::array<VertexAttribute, 1> ID_STATIC_ATTRIBUTES = {
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 0,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, position),
    },
};

constexpr std::array<VertexAttribute, 3> ID_SKINNED_ATTRIBUTES = {
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 0,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, position),
    },
    VertexAttribute{
        .bufferSlot = 1,
        .location   = 4,
        .format     = EVertexAttributeFormat::Int4,
        .offset     = offsetof(ya::SkeletonMeshVertex, boneIDs),
    },
    VertexAttribute{
        .bufferSlot = 1,
        .location   = 5,
        .format     = EVertexAttributeFormat::Float4,
        .offset     = offsetof(ya::SkeletonMeshVertex, weights),
    },
};

} // namespace

void EntityIdPass::init(IRender*    render,
                        EFormat::T  colorFormat,
                        EFormat::T  depthFormat,
                        stdptr<IDescriptorSetLayout> skinningDSL)
{
    _render = render;
    YA_CORE_ASSERT(skinningDSL != nullptr, "EntityIdPass needs the frame resources' skinning layout");

    _frameDSL = IDescriptorSetLayout::create(render, DescriptorSetLayoutDesc{
                                                         .label    = "EntityId_Frame_DSL",
                                                         .set      = 0,
                                                         .bindings = {{.binding         = 0,
                                                                       .descriptorType  = EPipelineDescriptorType::UniformBuffer,
                                                                       .descriptorCount = 1,
                                                                       .stageFlags      = EShaderStage::Vertex}},
                                                     });
    // Not this pass's to decide: the frame resources own the skinning layout, and whether its binding
    // is a storage buffer or a palette texture is the device's answer, given once. What is this
    // pass's own is where the set sits: a pipeline layout's sets are contiguous from zero, so the
    // pass places the owner's description at its own index instead of at the materials' (a Vulkan
    // pipeline cannot reference set 5 with only two layouts, and it says so as a creation failure).
    DescriptorSetLayoutDesc skinningDesc = skinningDSL->getLayoutInfo();
    skinningDesc.label                   = "EntityId_Skinning_DSL";
    skinningDesc.set                     = 1;
    _skinningDSL                         = IDescriptorSetLayout::create(render, skinningDesc);
    YA_CORE_ASSERT(_skinningDSL != nullptr, "EntityIdPass failed to place the skinning layout");
    const int32_t skinningSet = skinningDesc.set;

    const auto pushConstantRange = PushConstantRange{
        .offset     = 0,
        .size       = sizeof(PushConstants),
        .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment,
    };

    _pipelineLayout = IPipelineLayout::create(render, "EntityId_PipelineLayout", {pushConstantRange}, {_frameDSL});
    _skinnedPipelineLayout = IPipelineLayout::create(
        render,
        "EntityId_Skinned_PipelineLayout",
        {pushConstantRange},
        {_frameDSL, _skinningDSL});

    const auto buildPipelineCI = [&](const std::string& label,
                                     const std::vector<std::string>& defines,
                                     const std::vector<VertexBufferDescription>& vertexBufferDescs,
                                     const std::vector<VertexAttribute>& attributes,
                                     IPipelineLayout* layout)
    {
        GraphicsPipelineCreateInfo ci{};
        ci.renderPass = nullptr;
        ci.shaderDesc = {
            .sourceMode        = ShaderDesc::ESourceMode::StageFiles,
            .stageFiles        = {
                ShaderDesc::StageFile{.stage = EShaderStage::Vertex, .file = "EntityId.slang", .entryName = "vertMain"},
                ShaderDesc::StageFile{.stage = EShaderStage::Fragment, .file = "EntityId.slang", .entryName = "fragMain"},
            },
            .vertexBufferDescs = vertexBufferDescs,
            .vertexAttributes  = attributes,
            .defines           = defines,
        };
        ci.pipelineRenderingInfo = {
            .label                  = label,
            .viewMask               = 0,
            .colorAttachmentFormats = {colorFormat},
            .depthAttachmentFormat  = depthFormat,
        };
        ci.pipelineLayout     = layout;
        ci.dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor};
        ci.primitiveType      = EPrimitiveType::TriangleList;
        ci.rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::Back, .frontFace = EFrontFaceType::CounterClockWise};
        ci.depthStencilState  = {
            .bDepthTestEnable  = true,
            .bDepthWriteEnable = false,
            .depthCompareOp    = ECompareOp::LessOrEqual,
        };
        ci.colorBlendState = {.attachments = {{.index          = 0,
                                               .bBlendEnable   = false,
                                               .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}};
        ci.viewportState   = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}};
        return ci;
    };

    _pipeline = IGraphicsPipeline::create(render);
    YA_CORE_ASSERT(_pipeline->recreate(buildPipelineCI("EntityIdPipeline",
                                                        {},
                                                        {VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)}},
                                                        {ID_STATIC_ATTRIBUTES.begin(), ID_STATIC_ATTRIBUTES.end()},
                                                        _pipelineLayout.get())),
                   "Failed to create entity-id pipeline");

    // Billboard pipeline: no vertex buffer, the quad is generated from the
    // vertex id in shader space using the same camera-facing math as the
    // BillboardWorld overlay shader.
    _billboardPipelineLayout = IPipelineLayout::create(render, "EntityId_Billboard_PipelineLayout", {pushConstantRange}, {_frameDSL});
    GraphicsPipelineCreateInfo billboardCI{};
    billboardCI.pipelineRenderingInfo = {
        .label                  = "EntityIdBillboardPipeline",
        .viewMask               = 0,
        .colorAttachmentFormats = {colorFormat},
        .depthAttachmentFormat  = depthFormat,
    };
    billboardCI.pipelineLayout = _billboardPipelineLayout.get();
    billboardCI.shaderDesc = {
        .sourceMode = ShaderDesc::ESourceMode::StageFiles,
        .stageFiles = {
            ShaderDesc::StageFile{.stage = EShaderStage::Vertex, .file = "EntityId.slang", .entryName = "billboardVertMain"},
            ShaderDesc::StageFile{.stage = EShaderStage::Fragment, .file = "EntityId.slang", .entryName = "fragMain"},
        },
        .vertexBufferDescs = {},
        .vertexAttributes  = {},
    };
    billboardCI.dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor};
    billboardCI.primitiveType      = EPrimitiveType::TriangleList;
    billboardCI.rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise};
    billboardCI.depthStencilState  = {
        .bDepthTestEnable  = true,
        .bDepthWriteEnable = false,
        .depthCompareOp    = ECompareOp::LessOrEqual,
    };
    billboardCI.colorBlendState = {.attachments = {{.index          = 0,
                                                    .bBlendEnable   = false,
                                                    .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}};
    billboardCI.viewportState   = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}};
    _billboardPipeline = IGraphicsPipeline::create(render);
    YA_CORE_ASSERT(_billboardPipeline->recreate(billboardCI), "Failed to create entity-id billboard pipeline");

    _skinnedPipeline = IGraphicsPipeline::create(render);
    YA_CORE_ASSERT(_skinnedPipeline->recreate(buildPipelineCI(
                                                   "EntityIdSkinnedPipeline",
                                                   // The frame UBO is set 0 by this pass; the skinning set is wherever
                                                   // the frame resources put it, and the module is told that index.
                                                   {"ENABLE_SKINNING 1", std::format("SKINNING_SET_INDEX {}", skinningSet)},
                                                   {
                                                       VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
                                                       VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
                                                   },
                                                   {ID_SKINNED_ATTRIBUTES.begin(), ID_SKINNED_ATTRIBUTES.end()},
                                                   _skinnedPipelineLayout.get())),
                   "Failed to create entity-id skinned pipeline");
}

void EntityIdPass::destroy()
{
    _billboardPipeline.reset();
    _billboardPipelineLayout.reset();
    _skinnedPipeline.reset();
    _skinnedPipelineLayout.reset();
    _pipeline.reset();
    _pipelineLayout.reset();
    _skinningDSL.reset();
    _frameDSL.reset();
    _render = nullptr;
}

void EntityIdPass::execute(CommandBuffer*        cmdBuf,
                                   uint32_t               viewWidth,
                                   uint32_t               viewHeight,
                                   const glm::mat4&       viewProj,
                                   const glm::mat4&       view,
                                   const ViewRenderData& frameData,
                 DescriptorSetHandle    skinningDescriptorSet,
                 const EntityIdPassBindings& frameBindings,
                 const std::vector<EntityIdBillboard>& billboards)
{
    if (!_render || !cmdBuf || viewWidth == 0 || viewHeight == 0 || !frameBindings.frame.set) {
        return;
    }

    (void)viewProj;
    (void)view;

    // Match the viewport passes' reverse-Y convention.
    const auto applyViewport = [&](IPipelineLayout* layout)
    {
        setGeometryViewport(*cmdBuf, viewWidth, viewHeight);
        (void)layout;
    };

    const auto& buckets = frameData.drawBuckets;

    cmdBuf->bindPipeline(_pipeline.get());
    applyViewport(_pipelineLayout.get());
    cmdBuf->bindDescriptorSets(_pipelineLayout.get(), 0, {frameBindings.frame.set});
    drawStaticBucket(cmdBuf, buckets.staticMeshes.pbrDrawItems);
    drawStaticBucket(cmdBuf, buckets.staticMeshes.phongDrawItems);
    drawStaticBucket(cmdBuf, buckets.staticMeshes.unlitDrawItems);
    drawStaticBucket(cmdBuf, buckets.staticMeshes.simpleDrawItems);
    drawStaticBucket(cmdBuf, buckets.staticMeshes.fallbackDrawItems);

    if (skinningDescriptorSet) {
        cmdBuf->bindPipeline(_skinnedPipeline.get());
        applyViewport(_skinnedPipelineLayout.get());
        cmdBuf->bindDescriptorSets(_skinnedPipelineLayout.get(), 0, {frameBindings.frame.set, skinningDescriptorSet});
        drawSkinnedBucket(cmdBuf, buckets.skinnedMeshes.pbrDrawItems);
        drawSkinnedBucket(cmdBuf, buckets.skinnedMeshes.phongDrawItems);
        drawSkinnedBucket(cmdBuf, buckets.skinnedMeshes.unlitDrawItems);
        drawSkinnedBucket(cmdBuf, buckets.skinnedMeshes.simpleDrawItems);
        drawSkinnedBucket(cmdBuf, buckets.skinnedMeshes.fallbackDrawItems);
    }

    if (!billboards.empty()) {
        cmdBuf->bindPipeline(_billboardPipeline.get());
        applyViewport(_billboardPipelineLayout.get());
        cmdBuf->bindDescriptorSets(_billboardPipelineLayout.get(), 0, {frameBindings.frame.set});
        drawBillboards(cmdBuf, billboards);
    }
}

void EntityIdPass::drawStaticBucket(CommandBuffer* cmdBuf, DrawCandidateView items)
{
    for (const auto& item : items) {
        if (!item.mesh) {
            continue;
        }

        PushConstants pc{.modelMat = item.worldMatrix, .entityId = item.entityId, .skinningPaletteIndex = -1};
        cmdBuf->pushConstants(_pipelineLayout.get(), EShaderStage::Vertex | EShaderStage::Fragment, 0, sizeof(PushConstants), &pc);
        cmdBuf->bindVertexBuffer(0, item.mesh->getVertexBufferMut(), item.mesh->getVertexBufferOffset());
        cmdBuf->bindIndexBuffer(item.mesh->getIndexBufferMut(), item.mesh->getIndexBufferOffset(), false);
        cmdBuf->drawIndexed(item.mesh->getIndexCount(), 1, 0, 0, 0);
    }
}

void EntityIdPass::drawSkinnedBucket(CommandBuffer* cmdBuf, DrawCandidateView items)
{
    for (const auto& item : items) {
        if (!item.mesh) {
            continue;
        }

        PushConstants pc{.modelMat = item.worldMatrix, .entityId = item.entityId, .skinningPaletteIndex = item.skinningPaletteIndex};
        cmdBuf->pushConstants(_skinnedPipelineLayout.get(), EShaderStage::Vertex | EShaderStage::Fragment, 0, sizeof(PushConstants), &pc);
        item.mesh->drawSkinned(cmdBuf);
    }
}

void EntityIdPass::drawBillboards(CommandBuffer* cmdBuf, const std::vector<EntityIdBillboard>& billboards)
{
    for (const auto& billboard : billboards) {
        if (billboard.entityId == 0) {
            continue;
        }
        PushConstants pc{};
        pc.entityId    = billboard.entityId;
        pc.worldCenter = billboard.worldCenter;
        pc.worldSize   = billboard.worldSize;
        cmdBuf->pushConstants(_billboardPipelineLayout.get(), EShaderStage::Vertex | EShaderStage::Fragment, 0, sizeof(PushConstants), &pc);
        cmdBuf->draw(6, 1, 0, 0);
    }
}

} // namespace ya
