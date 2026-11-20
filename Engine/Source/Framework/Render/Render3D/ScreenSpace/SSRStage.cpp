#include "Render3D/ScreenSpace/SSRStage.h"

#include "Render3D/Debug/DebugExport.h"

#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Graph/RenderGraphImportUtils.h"
#include "Core/Profiling/Instrumentor.h"

#include "Core/Config/ConfigManager.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Render.h"
#include "RHI/Backend/TextureLibrary.h"

namespace ya
{

namespace
{

constexpr const char* SSR_CONFIG_DOC_NAME           = "runtime";
constexpr const char* SSR_CONFIG_KEY_MAX_DISTANCE   = "render.deferred.ssr.maxDistance";
constexpr const char* SSR_CONFIG_KEY_THICKNESS      = "render.deferred.ssr.thickness";
constexpr const char* SSR_CONFIG_KEY_INTENSITY      = "render.deferred.ssr.intensity";
constexpr const char* SSR_CONFIG_KEY_FADE_EDGE      = "render.deferred.ssr.fadeEdge";
constexpr const char* SSR_CONFIG_KEY_STEP_COUNT     = "render.deferred.ssr.stepCount";

} // namespace

void SSRStage::init(IRender* render)
{
    _render = render;

    auto& config   = ConfigManager::get();
    _maxDistance   = config.getOr<float>(SSR_CONFIG_DOC_NAME, SSR_CONFIG_KEY_MAX_DISTANCE, _maxDistance);
    _thickness     = config.getOr<float>(SSR_CONFIG_DOC_NAME, SSR_CONFIG_KEY_THICKNESS, _thickness);
    _intensity     = config.getOr<float>(SSR_CONFIG_DOC_NAME, SSR_CONFIG_KEY_INTENSITY, _intensity);
    _fadeEdge      = config.getOr<float>(SSR_CONFIG_DOC_NAME, SSR_CONFIG_KEY_FADE_EDGE, _fadeEdge);
    _stepCount     = std::max(config.getOr<int>(SSR_CONFIG_DOC_NAME, SSR_CONFIG_KEY_STEP_COUNT, static_cast<int>(_stepCount)), 1);

    _frameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "ScreenSpace_SSR_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        });
    YA_CORE_ASSERT(_frameDSL != nullptr, "SSRStage requires a frame descriptor layout");

    _inputDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "ScreenSpace_SSR_Input_DSL",
            .set      = 1,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _pipelineLayout = IPipelineLayout::create(
        _render,
        "ScreenSpace_SSR_PPL",
        {},
        {_frameDSL, _inputDSL});

    _pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pipeline && _pipeline->recreate(GraphicsPipelineCreateInfo{
        .pipelineRenderingInfo = {
            .label                  = "ScreenSpace SSR Pass",
            .colorAttachmentFormats = {EFormat::R16G16B16A16_SFLOAT},
            .depthAttachmentFormat  = EFormat::Undefined,
        },
        .pipelineLayout = _pipelineLayout.get(),
        .shaderDesc     = ShaderDesc{.shaderName = "ScreenSpace/SSR.slang"},
        .dynamicFeatures = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType   = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = false, .bDepthWriteEnable = false},
        .colorBlendState    = {.attachments = {ColorBlendAttachmentState{.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    }), "Failed to create SSR pipeline");
}

void SSRStage::destroy()
{
    _inputDSL.reset();
    _frameDSL.reset();
    _pipeline.reset();
    _pipelineLayout.reset();

    _render = nullptr;
}

void SSRStage::refreshPipelineFormat(EFormat::T colorFormat)
{
    if (!_pipeline || colorFormat == EFormat::Undefined) {
        return;
    }

    _outputFormat                                   = colorFormat;
    auto ci                                         = _pipeline->getDesc();
    ci.pipelineRenderingInfo.colorAttachmentFormats = {colorFormat};
    ci.pipelineRenderingInfo.depthAttachmentFormat  = EFormat::Undefined;
    _pipeline->updateDesc(std::move(ci));
}

void SSRStage::setSettings(float maxDistance, float thickness, float intensity, float fadeEdge, uint32_t stepCount, float minStartOffset, bool bAllowOffscreenRays)
{
    _maxDistance          = maxDistance;
    _thickness            = thickness;
    _intensity            = intensity;
    _fadeEdge             = fadeEdge;
    _stepCount            = std::max(stepCount, 1u);
    _minStartOffset       = minStartOffset;
    _bAllowOffscreenRays  = bAllowOffscreenRays;
}

SSRStage::FrameData SSRStage::buildFrameData(const RenderStageContext& ctx) const
{
    FrameData data{};
    data.screenResolution   = {static_cast<int32_t>(ctx.viewExtent.width), static_cast<int32_t>(ctx.viewExtent.height)};
    data.maxDistance        = _maxDistance;
    data.thickness          = _thickness;
    data.intensity          = _intensity;
    data.stepCount          = _stepCount;
    // reverseY is filled by appendGraphPass from the pipeline's own rasterization
    // fact; there is no per-effect setting for it.
    data.fadeEdge           = _fadeEdge;
    data.minStartOffset     = _minStartOffset;
    data.allowOffscreenRays = _bAllowOffscreenRays ? 1u : 0u;
    // The camera packet, not the View: SSR needs the projection and the view
    // matrix and nothing else the View carries.
    data.projectMat    = ctx.camera.projection;
    data.invProjectMat = glm::inverse(ctx.camera.projection);
    data.viewMat       = ctx.camera.view;
    return data;
}

void SSRStage::beginFrame()
{
    YA_PROFILE_FUNCTION();
    _appendedPassCount = 0;
    if (_pipeline) {
        _pipeline->beginFrame();
    }
}

void SSRStage::execute(const RenderStageContext& ctx)
{
    (void)ctx;
    // The effect is recorded by the pipeline's AfterLighting walk, through
    // appendGraphPasses; there is no separate execute phase to record here.
}

void SSRStage::writeInputDescriptors(DescriptorSetHandle                          inputDS,
                                     const RGRenderContext::RGPassBindingContext& binding,
                                     RGTextureHandle                              sceneColor,
                                     RGTextureHandle                              normal,
                                     RGTextureHandle                              depth,
                                     RGTextureHandle                              surface) const
{
    if (!_render || !inputDS) {
        return;
    }
    auto sampler           = TextureLibrary::get().getDefaultSampler();
    const auto sceneInfo   = binding.resolveTextureDescriptor(sceneColor, sampler.get());
    const auto normalInfo  = binding.resolveTextureDescriptor(normal, sampler.get());
    const auto depthInfo   = binding.resolveTextureDescriptor(depth, sampler.get());
    const auto surfaceInfo = binding.resolveTextureDescriptor(surface, sampler.get());
    YA_CORE_ASSERT(sceneInfo && normalInfo && depthInfo && surfaceInfo,
                   "SSR pass failed to resolve input textures");
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genImageWrite(inputDS, 0, 0, EPipelineDescriptorType::CombinedImageSampler, {*sceneInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {*normalInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 2, 0, EPipelineDescriptorType::CombinedImageSampler, {*depthInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 3, 0, EPipelineDescriptorType::CombinedImageSampler, {*surfaceInfo}),
    });
}

bool SSRStage::appendGraphPass(ScreenSpaceEffectContext& ctx, RGTextureHandle& outColor)
{
    if (!_render || !_pipeline || !_bEnabled) {
        return false;
    }
    if (ctx.stageCtx.camera.viewExtent.width == 0 || ctx.viewExtent.width == 0 || ctx.viewExtent.height == 0) {
        return false;
    }
    if (!ctx.color.isValid() || !ctx.depth.isValid() || ctx.submission == nullptr) {
        return false;
    }

    FrameData frameData = buildFrameData(ctx.stageCtx);
    // Roughness rides the surface attachment's alpha. A pipeline without a
    // G-buffer (Forward) still runs the effect, with a neutral material.
    frameData.hasSurface = ctx.surface.isValid() ? 1u : 0u;
    // Same rule for the normal: with no normal attachment the shader rebuilds
    // the reflection axis from the depth buffer.
    frameData.hasNormal = ctx.normals.isValid() ? 1u : 0u;
    frameData.reverseY  = ctx.bColorStreamVerticallyFlipped ? 1u : 0u;
    auto frameSlice = ctx.submission->allocateUpload(sizeof(FrameData), alignof(FrameData));
    if (!frameSlice.has_value() || !frameSlice->write(&frameData, sizeof(FrameData))) {
        return false;
    }
    const auto frameBuffer = ctx.graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameSlice->buffer,
        "SSR.FrameUBO",
        EBufferUsage::UniformBuffer,
        frameSlice->offset,
        frameSlice->size));
    const auto frameSet = ctx.submission->allocateDescriptorSet(_frameDSL, 1, EPipelineDescriptorType::UniformBuffer);
    if (!frameSet) {
        return false;
    }
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(frameSet, 0, 0, EPipelineDescriptorType::UniformBuffer, {frameSlice->descriptor()}),
    });
    const auto inputSet = ctx.submission->allocateDescriptorSet(_inputDSL, 4, EPipelineDescriptorType::CombinedImageSampler);
    if (!inputSet) {
        return false;
    }

    const RGTextureHandle sceneColor = ctx.color;
    // A stand-in keeps the binding valid when there is no normal attachment;
    // FrameData tells the shader to rebuild the normal from depth instead.
    const RGTextureHandle normal     = ctx.normals.isValid() ? ctx.normals : ctx.color;
    const RGTextureHandle depth      = ctx.depth;
    // A stand-in keeps the binding valid when there is no surface attachment;
    // FrameData tells the shader not to read it for material response.
    const RGTextureHandle surface    = ctx.surface.isValid() ? ctx.surface : ctx.color;
    const auto            viewExtent = ctx.viewExtent;

    // The reflection result is this effect's own transient, not a View
    // attachment: the pass samples the lit colour and writes a *new* image, so
    // the graph tracks one version per side of the pass and inserts the barrier
    // between them. Sampling the very image the pass renders to has no legal
    // single-pass layout (read wants ShaderReadOnlyOptimal, the attachment wants
    // ColorAttachmentOptimal), which is what made the taps read undefined colour.
    const RGTextureHandle reflection = ctx.graph.createTexture(RGTextureDesc{
        .label  = "SSR.Reflection",
        .format = _outputFormat,
        .extent = Extent3D{viewExtent.width, viewExtent.height, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const auto pass = ctx.graph.addPass(
        makeViewGraphName("SSR Pass", ctx.viewId),
        [frameBuffer, frameSlice, sceneColor, normal, depth, surface, reflection, viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(frameBuffer, RGBufferRange{.offset = frameSlice->offset, .size = frameSlice->size});
            passBuilder.read(sceneColor);
            passBuilder.read(normal);
            passBuilder.read(depth);
            passBuilder.read(surface);
            passBuilder.declareRaster({
                .renderArea = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(viewExtent.width, viewExtent.height)},
                .layerCount = 1,
                .colors = {{
                    .color       = reflection,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, frameSet, inputSet, sceneColor, normal, depth, surface](RGRenderContext& rgCtx) {
            writeInputDescriptors(inputSet, rgCtx.getBindingContext(), sceneColor, normal, depth, surface);

            const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            const auto renderExtent = rasterParams.getRenderExtent();
            const auto viewWidth    = renderExtent.width;
            const auto viewHeight   = renderExtent.height;
            rgCtx.beginDeclaredRasterRendering();

            rgCtx.getCommandBuffer().bindPipeline(_pipeline.get());
            // Deliberately the *unflipped* viewport, while the attachments being
            // sampled came from a flipped one. That pairing is what puts uv.y = 0
            // on the first row of both sides; flipping this viewport as well would
            // mirror every reflection with no error anywhere. FrameData.reverseY
            // carries the input side of the same fact.
            rgCtx.getCommandBuffer().setViewport(0.0f, 0.0f, static_cast<float>(viewWidth), static_cast<float>(viewHeight));
            rgCtx.getCommandBuffer().setScissor(0, 0, viewWidth, viewHeight);
            rgCtx.getCommandBuffer().bindDescriptorSets(_pipelineLayout.get(), 0, {frameSet, inputSet});
            rgCtx.getCommandBuffer().draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    (void)pass;
    ++_appendedPassCount;
    // The reflection is this pass's own transient. It is worth looking at
    // exactly when somebody is looking; otherwise it dies with the graph.
    (void)appendDebugExport(ctx.graph, ctx.bExportDebugTargets, reflection, kReflectionExportName, ctx.viewId);
    outColor = reflection;
    return true;
}

std::optional<RGTextureHandle> SSRStage::appendGraphPasses(ScreenSpaceEffectContext& ctx)
{
    RGTextureHandle color = ctx.color;
    if (!appendGraphPass(ctx, color)) {
        return std::nullopt;
    }
    return color;
}

} // namespace ya
