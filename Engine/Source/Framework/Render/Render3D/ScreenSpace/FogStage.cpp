#include "Render3D/ScreenSpace/FogStage.h"

#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Graph/RenderGraphImportUtils.h"
#include "Core/Profiling/Instrumentor.h"

#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Render.h"
#include "RHI/Backend/TextureLibrary.h"

#include <glm/gtc/matrix_inverse.hpp>

namespace ya
{

void FogStage::init(IRender* render)
{
    _render = render;

    _frameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "ScreenSpace_Fog_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        });
    YA_CORE_ASSERT(_frameDSL != nullptr, "FogStage requires a frame descriptor layout");

    _inputDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "ScreenSpace_Fog_Input_DSL",
            .set      = 1,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });
    YA_CORE_ASSERT(_inputDSL != nullptr, "FogStage requires an input descriptor layout");

    _pipelineLayout = IPipelineLayout::create(
        _render,
        "ScreenSpace_Fog_PPL",
        {},
        {_frameDSL, _inputDSL});

    _pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pipeline != nullptr, "FogStage could not create its pipeline");
    refreshPipelineFormat(_outputFormat);
}

void FogStage::destroy()
{
    _pipeline.reset();
    _pipelineLayout.reset();
    _frameDSL.reset();
    _inputDSL.reset();
    _render = nullptr;
}

void FogStage::refreshPipelineFormat(EFormat::T colorFormat)
{
    if (!_pipeline || _render == nullptr) {
        return;
    }
    _outputFormat = colorFormat;
    const bool bCreated = _pipeline->recreate(GraphicsPipelineCreateInfo{
        .pipelineRenderingInfo = {
            .label                  = "ScreenSpace Fog Pass",
            .colorAttachmentFormats = {colorFormat},
            .depthAttachmentFormat  = EFormat::Undefined,
        },
        .pipelineLayout = _pipelineLayout.get(),
        .shaderDesc     = ShaderDesc{.shaderName = "ScreenSpace/Fog.slang"},
        .dynamicFeatures = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType   = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = false, .bDepthWriteEnable = false},
        .colorBlendState    = {.attachments = {ColorBlendAttachmentState{.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    });
    YA_CORE_ASSERT(bCreated, "Failed to create the fog pipeline");
}

void FogStage::beginFrame()
{
    YA_PROFILE_FUNCTION();
    _appendedPassCount = 0;
    if (_pipeline) {
        _pipeline->beginFrame();
    }
}

void FogStage::execute(const RenderStageContext& ctx)
{
    (void)ctx;
    // Recorded through appendGraphPasses at BeforeBloom; there is no separate
    // execute phase.
}

FogStage::FrameData FogStage::buildFrameData(const RenderStageContext& ctx, bool bVerticallyFlipped) const
{
    FrameData data{};
    data.screenResolution = {static_cast<int32_t>(ctx.viewExtent.width), static_cast<int32_t>(ctx.viewExtent.height)};
    data.density          = _settings.density;
    data.startDistance    = _settings.startDistance;
    data.fogColor         = {_settings.color.r, _settings.color.g, _settings.color.b};
    data.reverseY         = bVerticallyFlipped ? 1u : 0u;
    data.heightFalloff    = _settings.heightFalloff;
    data.baseHeight       = _settings.baseHeight;
    data.invProjectMat    = glm::inverse(ctx.camera.projection);
    data.invViewMat       = glm::inverse(ctx.camera.view);
    return data;
}

std::optional<RGTextureHandle> FogStage::appendGraphPasses(ScreenSpaceEffectContext& ctx)
{
    RGTextureHandle color = ctx.color;
    if (!appendGraphPass(ctx, color)) {
        return std::nullopt;
    }
    return color;
}

bool FogStage::appendGraphPass(ScreenSpaceEffectContext& ctx, RGTextureHandle& outColor)
{
    // Disabled: no pass, no transient, no descriptor allocation. This is the
    // "structurally absent" case, not "a pass that writes the colour back".
    if (!_render || !_pipeline || !_settings.isActive()) {
        return false;
    }
    if (ctx.viewExtent.width == 0 || ctx.viewExtent.height == 0) {
        return false;
    }
    if (!ctx.color.isValid() || !ctx.depth.isValid() || ctx.submission == nullptr) {
        return false;
    }

    const FrameData frameData = buildFrameData(ctx.stageCtx, ctx.bColorStreamVerticallyFlipped);
    auto            frameSlice = ctx.submission->allocateUpload(sizeof(FrameData), alignof(FrameData));
    if (!frameSlice.has_value() || !frameSlice->write(&frameData, sizeof(FrameData))) {
        return false;
    }
    const auto frameBuffer = ctx.graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameSlice->buffer, "Fog.FrameUBO", EBufferUsage::UniformBuffer, frameSlice->offset, frameSlice->size));
    const auto frameSet = ctx.submission->allocateDescriptorSet(_frameDSL, 1, EPipelineDescriptorType::UniformBuffer);
    if (!frameSet) {
        return false;
    }
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(frameSet, 0, 0, EPipelineDescriptorType::UniformBuffer, {frameSlice->descriptor()}),
    });
    const auto inputSet = ctx.submission->allocateDescriptorSet(_inputDSL, 2, EPipelineDescriptorType::CombinedImageSampler);
    if (!inputSet) {
        return false;
    }

    const RGTextureHandle sceneColor = ctx.color;
    const RGTextureHandle depth      = ctx.depth;
    const Extent2D        viewExtent = ctx.viewExtent;

    // The fog reads the colour and writes a new image, exactly like SSR: reading
    // the attachment the pass renders to has no legal single-pass layout, and
    // the pipeline takes the returned handle as the new stream.
    const RGTextureHandle fogged = ctx.graph.createTexture(RGTextureDesc{
        .label  = "Fog.Result",
        .format = _outputFormat,
        .extent = Extent3D{viewExtent.width, viewExtent.height, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const auto pass = ctx.graph.addPass(
        makeViewGraphName("Fog Pass", ctx.viewId),
        [frameBuffer, frameSlice, sceneColor, depth, fogged, viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(frameBuffer, RGBufferRange{.offset = frameSlice->offset, .size = frameSlice->size});
            passBuilder.read(sceneColor);
            passBuilder.read(depth);
            passBuilder.declareRaster({
                .renderArea = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(viewExtent.width, viewExtent.height)},
                .layerCount = 1,
                .colors = {{
                    .color       = fogged,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, frameSet, inputSet, sceneColor, depth](RGRenderContext& rgCtx) {
            auto sampler = TextureLibrary::get().getDefaultSampler();
            const auto colorInfo = rgCtx.getBindingContext().resolveTextureDescriptor(sceneColor, sampler.get());
            const auto depthInfo = rgCtx.getBindingContext().resolveTextureDescriptor(depth, sampler.get());
            if (!colorInfo || !depthInfo) {
                YA_CORE_ERROR("[Fog] cannot resolve the colour/depth inputs (colour={} depth={}); skipping the pass",
                              colorInfo.has_value(), depthInfo.has_value());
                return;
            }
            _render->getDescriptorHelper()->updateDescriptorSets({
                IDescriptorSetHelper::genImageWrite(inputSet, 0, 0, EPipelineDescriptorType::CombinedImageSampler, {*colorInfo}),
                IDescriptorSetHelper::genImageWrite(inputSet, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {*depthInfo}),
            });

            const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            const auto renderExtent = rasterParams.getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            rgCtx.getCommandBuffer().bindPipeline(_pipeline.get());
            // Unflipped viewport against flipped inputs, the same pairing SSR
            // documents: uv.y = 0 lands on the first row on both sides.
            rgCtx.getCommandBuffer().setViewport(0.0f, 0.0f, static_cast<float>(renderExtent.width), static_cast<float>(renderExtent.height));
            rgCtx.getCommandBuffer().setScissor(0, 0, renderExtent.width, renderExtent.height);
            rgCtx.getCommandBuffer().bindDescriptorSets(_pipelineLayout.get(), 0, {frameSet, inputSet});
            rgCtx.getCommandBuffer().draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    (void)pass;
    ++_appendedPassCount;
    outColor = fogged;
    return true;
}

} // namespace ya