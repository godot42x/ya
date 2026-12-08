#include "Render3D/Common/DebugNormalPass.h"

#include "Core/Log.h"
#include "Core/Math/Geometry.h"
#include "RHI/Render.h"
#include "RHI/RenderDefines.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "Render3D/Common/RenderViewportUtils.h"
#include "Render3D/ViewRenderData.h"
#include "Resource/Mesh.h"

#include <algorithm>
#include <array>

namespace ya
{

namespace
{

constexpr std::array<VertexAttribute, 2> NORMAL_STATIC_ATTRIBUTES = {
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 0,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, position),
    },
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 2,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, normal),
    },
};

constexpr std::array<VertexAttribute, 4> NORMAL_SKINNED_ATTRIBUTES = {
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 0,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, position),
    },
    VertexAttribute{
        .bufferSlot = 0,
        .location   = 2,
        .format     = EVertexAttributeFormat::Float3,
        .offset     = offsetof(ya::Vertex, normal),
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

// Every attribute of this pass is fetched per instance: instance i is vertex i.
// See areAllInstanceRate.
constexpr std::array<VertexBufferDescription, 1> NORMAL_STATIC_BINDINGS = {
    VertexBufferDescription{
        .slot      = 0,
        .pitch     = sizeof(ya::Vertex),
        .inputRate = EVertexInputRate::Instance,
    },
};

constexpr std::array<VertexBufferDescription, 2> NORMAL_SKINNED_BINDINGS = {
    VertexBufferDescription{
        .slot      = 0,
        .pitch     = sizeof(ya::Vertex),
        .inputRate = EVertexInputRate::Instance,
    },
    VertexBufferDescription{
        .slot      = 1,
        .pitch     = sizeof(ya::SkeletonMeshVertex),
        .inputRate = EVertexInputRate::Instance,
    },
};

/// Monochrome line colour (the RGB mode encodes the direction instead). Cyan
/// reads against both dark geometry and the editor's warm selection accents.
constexpr glm::vec4 kMonochromeNormalColor{0.25f, 0.85f, 1.0f, 1.0f};

} // namespace

YA_RENDER_3D_API bool areAllInstanceRate(std::span<const VertexBufferDescription> descriptions)
{
    if (descriptions.empty()) {
        // A pass that fetches no vertex data cannot expand a vertex into a line.
        return false;
    }
    return std::all_of(descriptions.begin(), descriptions.end(), [](const VertexBufferDescription& description) {
        return description.inputRate == EVertexInputRate::Instance;
    });
}

void DebugNormalPass::init(IRender*    render,
                          EFormat::T  colorFormat,
                          EFormat::T  depthFormat,
                          stdptr<IDescriptorSetLayout> skinningDSL)
{
    YA_CORE_ASSERT(skinningDSL != nullptr, "DebugNormalPass needs the frame resources' skinning layout");
    _render      = render;
    _colorFormat = colorFormat;
    _depthFormat = depthFormat;

    _frameDSL = IDescriptorSetLayout::create(render, DescriptorSetLayoutDesc{
                                                        .label    = "DebugNormals_Frame_DSL",
                                                        .bindings = {{.binding         = 0,
                                                                      .descriptorType  = EPipelineDescriptorType::UniformBuffer,
                                                                      .descriptorCount = 1,
                                                                      .stageFlags      = EShaderStage::Vertex}},
                                                    });
    _skinningDSL = std::move(skinningDSL);

    const auto pushConstantRange = PushConstantRange{
        .offset     = 0,
        .size       = sizeof(PushConstants),
        .stageFlags = EShaderStage::Vertex,
    };

    _pipelineLayout        = IPipelineLayout::create(render, "DebugNormals_PipelineLayout", {pushConstantRange}, {_frameDSL});
    _skinnedPipelineLayout = IPipelineLayout::create(
        render, "DebugNormals_Skinned_PipelineLayout", {pushConstantRange}, {_frameDSL, _skinningDSL});

    _pipeline        = IGraphicsPipeline::create(render);
    _skinnedPipeline = IGraphicsPipeline::create(render);
    buildPipelines(_bPipelinesDepthTest);
}

void DebugNormalPass::destroy()
{
    _skinnedPipeline.reset();
    _skinnedPipelineLayout.reset();
    _pipeline.reset();
    _pipelineLayout.reset();
    _skinningDSL.reset();
    _frameDSL.reset();
    _render = nullptr;
}

void DebugNormalPass::buildPipelines(bool bDepthTest)
{
    if (!_render || !_pipeline || !_skinnedPipeline) {
        return;
    }

    _bPipelinesDepthTest = bDepthTest;

    const auto buildPipelineInfo = [this, bDepthTest](const std::string&                   label,
                                                      const std::vector<std::string>&      defines,
                                                      std::span<const VertexBufferDescription> vertexBufferDescs,
                                                      std::span<const VertexAttribute>     attributes,
                                                      IPipelineLayout*                     layout) {
        // The expansion depends on it: one Vertex-rate attribute would make the
        // shader read vertices 0/1 instead of vertex i.
        YA_CORE_ASSERT(areAllInstanceRate(vertexBufferDescs),
                       "DebugNormals pipeline '{}' requires an instance-rate vertex fetch on every binding",
                       label);

        GraphicsPipelineCreateInfo ci{};
        ci.renderPass = nullptr;
        ci.shaderDesc = {
            .sourceMode = ShaderDesc::ESourceMode::StageFiles,
            .stageFiles = {
                ShaderDesc::StageFile{.stage = EShaderStage::Vertex, .file = "DebugNormals.slang", .entryName = "vertMain"},
                ShaderDesc::StageFile{.stage = EShaderStage::Fragment, .file = "DebugNormals.slang", .entryName = "fragMain"},
            },
            .vertexBufferDescs = {vertexBufferDescs.begin(), vertexBufferDescs.end()},
            .vertexAttributes  = {attributes.begin(), attributes.end()},
            .defines           = defines,
        };
        ci.pipelineRenderingInfo = {
            .label                  = label,
            .viewMask               = 0,
            .colorAttachmentFormats = {_colorFormat},
            .depthAttachmentFormat  = _depthFormat,
        };
        ci.pipelineLayout     = layout;
        ci.dynamicFeatures    = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor};
        ci.primitiveType      = EPrimitiveType::Line;
        ci.rasterizationState = {.polygonMode = EPolygonMode::Fill, .cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise};
        ci.depthStencilState  = {
            .bDepthTestEnable  = bDepthTest,
            .bDepthWriteEnable = false,
            .depthCompareOp    = ECompareOp::LessOrEqual,
        };
        ci.colorBlendState = {
            .attachments = {{.index              = 0,
                             .bBlendEnable       = true,
                             .srcColorBlendFactor = EBlendFactor::SrcAlpha,
                             .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                             .colorBlendOp       = EBlendOp::Add,
                             .srcAlphaBlendFactor = EBlendFactor::SrcAlpha,
                             .dstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                             .alphaBlendOp       = EBlendOp::Add,
                             .colorWriteMask     = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}},
        };
        ci.viewportState = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}};
        return ci;
    };

    YA_CORE_ASSERT(_pipeline->recreate(buildPipelineInfo("DebugNormalsPipeline",
                                                         {},
                                                         NORMAL_STATIC_BINDINGS,
                                                         NORMAL_STATIC_ATTRIBUTES,
                                                         _pipelineLayout.get())),
                   "Failed to create debug-normal pipeline");
    YA_CORE_ASSERT(_skinnedPipeline->recreate(buildPipelineInfo(
                       "DebugNormalsSkinnedPipeline",
                       // Layout sets are {0,1}: frame UBO, then skinning palette storage.
                       {"ENABLE_SKINNING 1", "SKINNING_SET_INDEX 1"},
                       NORMAL_SKINNED_BINDINGS,
                       NORMAL_SKINNED_ATTRIBUTES,
                       _skinnedPipelineLayout.get())),
                   "Failed to create debug-normal skinned pipeline");
}

void DebugNormalPass::execute(CommandBuffer*                  cmdBuf,
                              uint32_t                        viewWidth,
                              uint32_t                        viewHeight,
                              const glm::mat4&                viewProj,
                              const ViewRenderData&           frameData,
                              DescriptorSetHandle             skinningDescriptorSet,
                              const DebugNormalPassBindings&  bindings,
                              const DebugNormalSettings&      settings)
{
    if (!_render || !cmdBuf || viewWidth == 0 || viewHeight == 0 || !bindings.frame.set) {
        return;
    }

    if (!settings.bEnabled) {
        return;
    }
    // The projection travels in the frame UBO; it is also read here for the depth the
    // normal lines scale by, so the line holds its size on screen at any zoom.

    // The depth state is baked into the pipeline; the switch is a debug toggle,
    // so the pair is rebuilt when it flips instead of keeping four pipelines.
    if (settings.bDepthTest != _bPipelinesDepthTest) {
        buildPipelines(settings.bDepthTest);
    }

    // The same viewport the scene geometry is drawn with: the lines land on the
    // surfaces, so they have to be projected exactly like the pass that wrote
    // those surfaces. A reverse-Y viewport here mirrors them vertically.
    const auto applyViewport = [&](IPipelineLayout* layout) {
        setSceneViewport(*cmdBuf, viewWidth, viewHeight);
        (void)layout;
    };


    uint32_t remainingMeshes = settings.maxMeshes;
    if (remainingMeshes == 0) {
        return;
    }

    const auto& buckets = frameData.drawBuckets;
    // The vertical term of the projection: with it the normal line is a fixed
    // fraction of the viewport height, in a perspective view and an orthographic
    // one alike (in the latter w carries no depth).
    const float projectionY = frameData.projection[1][1];
    /// The normal line is scaled by how big the mesh looks, not by how big it is:
    /// an absolute world length would make a terrain's normals cross the viewport.
    if (settings.bDrawStatic && remainingMeshes > 0) {
        cmdBuf->bindPipeline(_pipeline.get());
        applyViewport(_pipelineLayout.get());
        cmdBuf->bindDescriptorSets(_pipelineLayout.get(), 0, {bindings.frame.set});
        drawBucket(cmdBuf, buckets.staticMeshes.pbrDrawItems, false, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.staticMeshes.phongDrawItems, false, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.staticMeshes.unlitDrawItems, false, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.staticMeshes.simpleDrawItems, false, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.staticMeshes.fallbackDrawItems, false, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
    }

    if (settings.bDrawSkinned && remainingMeshes > 0 && skinningDescriptorSet) {
        cmdBuf->bindPipeline(_skinnedPipeline.get());
        applyViewport(_skinnedPipelineLayout.get());
        cmdBuf->bindDescriptorSets(_skinnedPipelineLayout.get(), 0, {bindings.frame.set, skinningDescriptorSet});
        drawBucket(cmdBuf, buckets.skinnedMeshes.pbrDrawItems, true, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.skinnedMeshes.phongDrawItems, true, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.skinnedMeshes.unlitDrawItems, true, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.skinnedMeshes.simpleDrawItems, true, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
        drawBucket(cmdBuf, buckets.skinnedMeshes.fallbackDrawItems, true, viewProj, projectionY, settings, kMonochromeNormalColor, remainingMeshes);
    }
}

void DebugNormalPass::drawBucket(CommandBuffer*             cmdBuf,
                                 const ViewDrawBucket&      items,
                                 bool                       bSkinned,
                                 const glm::mat4&           viewProj,
                                 float                      projectionY,
                                 const DebugNormalSettings& settings,
                                 const glm::vec4&           monoColor,
                                 uint32_t&                  remainingMeshes)
{
    IPipelineLayout* layout = bSkinned ? _skinnedPipelineLayout.get() : _pipelineLayout.get();

    for (const auto& item : items.view()) {
        if (remainingMeshes == 0) {
            return;
        }
        if (!item.mesh) {
            continue;
        }
        // The editor resolves a hierarchy selection to its mesh entities and
        // pushes that set; an empty selection means the view option has nothing
        // to show.
        if (settings.bOnlySelected && !settings.isSelected(item.entityId)) {
            continue;
        }
        const uint32_t vertexCount = item.mesh->getVertexCount();
        if (vertexCount == 0) {
            continue;
        }
        --remainingMeshes;


        // Line length from the view depth of the mesh, not from its own radius: a
        // terrain scaled by its world size draws lines clean across the viewport.
        // The depth keeps the line the same size on screen at any zoom.
        const glm::vec3 worldCenter = glm::vec3(item.worldMatrix * glm::vec4(item.mesh->boundingBox.getCenter(), 1.0f));
        const float     clipW       = (viewProj * glm::vec4(worldCenter, 1.0f)).w;
        const float     lineLength  = normalLineLength(clipW, projectionY, settings.lineLengthScale);

        PushConstants pc{};
        pc.modelMat             = item.worldMatrix;
        pc.skinningPaletteIndex = item.skinningPaletteIndex;
        pc.lineLength           = lineLength;
        pc.flags                = settings.bColorByNormal ? 1u : 0u;
        pc.monoColor            = monoColor;
        cmdBuf->pushConstants(layout, EShaderStage::Vertex, 0, sizeof(pc), &pc);

        // Two vertices per instance, one instance per mesh vertex.
        item.mesh->bindVertexStreams(cmdBuf);
        cmdBuf->draw(2, vertexCount);
    }
}

} // namespace ya
