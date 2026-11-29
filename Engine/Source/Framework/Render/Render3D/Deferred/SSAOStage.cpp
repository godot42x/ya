#include "Render3D/Deferred/SSAOStage.h"

#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Deferred/DeferredFrameGraphPasses.h"
#include "Graph/RenderGraphImportUtils.h"
#include "Core/Profiling/Instrumentor.h"

#include "Core/Config/ConfigManager.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "RHI/Backend/TextureLibrary.h"

#include <array>
#include <vector>
#include "Render3D/Common/RenderViewportUtils.h"

namespace ya
{

namespace
{

constexpr const char* SSAO_CONFIG_DOC_NAME  = "runtime";
constexpr const char* SSAO_CONFIG_KEY_RADIUS = "render.deferred.ssao.radius";
constexpr const char* SSAO_CONFIG_KEY_BIAS   = "render.deferred.ssao.bias";
constexpr const char* SSAO_CONFIG_KEY_POWER  = "render.deferred.ssao.power";
constexpr const char* SSAO_CONFIG_KEY_INTENSITY = "render.deferred.ssao.intensity";

std::array<ColorRGBA<uint8_t>, 16> buildNoisePixels()
{
    return {
        ColorRGBA<uint8_t>{191, 115, 128, 255},
        ColorRGBA<uint8_t>{64, 191, 128, 255},
        ColorRGBA<uint8_t>{223, 159, 128, 255},
        ColorRGBA<uint8_t>{96,  32, 128, 255},
        ColorRGBA<uint8_t>{159, 223, 128, 255},
        ColorRGBA<uint8_t>{32,  96, 128, 255},
        ColorRGBA<uint8_t>{207, 64, 128, 255},
        ColorRGBA<uint8_t>{80,  175, 128, 255},
        ColorRGBA<uint8_t>{239, 128, 128, 255},
        ColorRGBA<uint8_t>{112, 207, 128, 255},
        ColorRGBA<uint8_t>{175, 48, 128, 255},
        ColorRGBA<uint8_t>{48,  143, 128, 255},
        ColorRGBA<uint8_t>{223, 96, 128, 255},
        ColorRGBA<uint8_t>{96,  223, 128, 255},
        ColorRGBA<uint8_t>{143, 80, 128, 255},
        ColorRGBA<uint8_t>{16,  159, 128, 255},
    };
}

} // namespace

void SSAOStage::refreshPipelineFormat()
{
    if (!_pipeline) {
        return;
    }

    auto ci                                         = _pipeline->getDesc();
    ci.pipelineRenderingInfo.colorAttachmentFormats = {AO_FORMAT};
    ci.pipelineRenderingInfo.depthAttachmentFormat  = EFormat::Undefined;
    _pipeline->updateDesc(std::move(ci));

    if (_blurPipeline) {
        auto blurCI                                         = _blurPipeline->getDesc();
        blurCI.pipelineRenderingInfo.colorAttachmentFormats = {AO_FORMAT};
        blurCI.pipelineRenderingInfo.depthAttachmentFormat  = EFormat::Undefined;
        _blurPipeline->updateDesc(std::move(blurCI));
    }
}

void SSAOStage::setSettings(float radius, float bias, float power, float intensity)
{
    _radius     = radius;
    _bias       = bias;
    _power      = power;
    _intensity  = intensity;
}

void SSAOStage::initNoiseTexture()
{
    const auto                            noisePixels = buildNoisePixels();
    const std::vector<ColorRGBA<uint8_t>> pixels(noisePixels.begin(), noisePixels.end());
    const TextureMemoryView               memory{
        .width    = 4,
        .height   = 4,
        .channels = 4,
        .format   = EFormat::R8G8B8A8_UNORM,
        .data     = pixels.data(),
        .dataSize = pixels.size() * sizeof(ColorRGBA<uint8_t>),
    };
    _noiseTexture = Texture::from(createUploadedImageResource(*_render, memory, "ssao-noise"), "ssao-noise");
}

void SSAOStage::initBlurPipeline()
{
    _blurPipelineLayout = IPipelineLayout::create(
        _render,
        "Deferred_SSAO_Blur_PPL",
        {PushConstantRange{
            .offset     = 0,
            .size       = sizeof(BlurPushConstants),
            .stageFlags = static_cast<EShaderStage::T>(EShaderStage::Vertex | EShaderStage::Fragment),
        }},
        {_frameDSL, _inputDSL});

    _blurPipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_blurPipeline && _blurPipeline->recreate(GraphicsPipelineCreateInfo{
        .pipelineRenderingInfo = {
            .label                  = "Deferred SSAO Blur Pass",
            .colorAttachmentFormats = {AO_FORMAT},
            .depthAttachmentFormat  = EFormat::Undefined,
        },
        .pipelineLayout = _blurPipelineLayout.get(),
        .shaderDesc     = ShaderDesc{.shaderName = "DeferredRender/SSAOBlur.slang"},
        .dynamicFeatures = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType   = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = false, .bDepthWriteEnable = false},
        .colorBlendState    = {.attachments = {ColorBlendAttachmentState{.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    }), "Failed to create SSAO blur pipeline");
}

void SSAOStage::init(IRender* render, stdptr<IDescriptorSetLayout> frameDSL)
{
    _render = render;

    auto& config = ConfigManager::get();
    _radius = config.getOr<float>(SSAO_CONFIG_DOC_NAME, SSAO_CONFIG_KEY_RADIUS, _radius);
    _bias   = config.getOr<float>(SSAO_CONFIG_DOC_NAME, SSAO_CONFIG_KEY_BIAS, _bias);
    _power  = config.getOr<float>(SSAO_CONFIG_DOC_NAME, SSAO_CONFIG_KEY_POWER, _power);
    _intensity = config.getOr<float>(SSAO_CONFIG_DOC_NAME, SSAO_CONFIG_KEY_INTENSITY, _intensity);
    // The blur switch is not this stage's setting: it belongs to
    // RenderPipelineSettings and the pipeline pushes it in (setBlurEnabled). A
    // stage built without a pipeline starts with the shipped default, off.

    _frameDSL = std::move(frameDSL);
    YA_CORE_ASSERT(_frameDSL != nullptr, "SSAOStage requires a frame descriptor layout");

    // Bindings 1..3 feed the sampling pass. Binding 0 carries the AO image that
    // pass produced, which is what the blur pass samples: both passes share one
    // per-View set because the stage has no frame recording to allocate another.
    _inputDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "Deferred_SSAO_Input_DSL",
            .set      = 1,
            .bindings = {
                {.binding = BLUR_INPUT_BINDING, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _pipelineLayout = IPipelineLayout::create(
        _render,
        "Deferred_SSAO_PPL",
        {},
        {_frameDSL, _inputDSL});

    _pipeline = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pipeline && _pipeline->recreate(GraphicsPipelineCreateInfo{
        .pipelineRenderingInfo = {
            .label                  = "Deferred SSAO Pass",
            .colorAttachmentFormats = {AO_FORMAT},
            .depthAttachmentFormat  = EFormat::Undefined,
        },
        .pipelineLayout = _pipelineLayout.get(),
        .shaderDesc     = ShaderDesc{.shaderName = "DeferredRender/SSAO.slang"},
        .dynamicFeatures = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType   = EPrimitiveType::TriangleList,
        .rasterizationState = {.cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise},
        .depthStencilState  = {.bDepthTestEnable = false, .bDepthWriteEnable = false},
        .colorBlendState    = {.attachments = {ColorBlendAttachmentState{.index = 0, .bBlendEnable = false, .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A}}},
        .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
    }), "Failed to create SSAO pipeline");

    initBlurPipeline();
    initNoiseTexture();
}

void SSAOStage::destroy()
{
    _noiseTexture.reset();
    _inputDSL.reset();
    _frameDSL.reset();
    _blurPipeline.reset();
    _blurPipelineLayout.reset();
    _pipeline.reset();
    _pipelineLayout.reset();

    _render           = nullptr;
}

SSAOStage::FrameData SSAOStage::buildFrameData(const RenderStageContext& ctx) const
{
    YA_CORE_ASSERT(ctx.camera.viewExtent.width != 0, "SSAOStage requires view camera data for frame parameters");

    FrameData frameData{};
    frameData.screenResolution = {static_cast<int32_t>(ctx.camera.viewExtent.width), static_cast<int32_t>(ctx.camera.viewExtent.height)};
    frameData.radius           = _radius;
    frameData.bias             = _bias;
    frameData.power            = _power;
    frameData.intensity        = _intensity;
    frameData.projectMat       = ctx.camera.projection;
    frameData.invProjectMat    = glm::inverse(ctx.camera.projection);
    frameData.viewMat          = ctx.camera.view;
    return frameData;
}

void SSAOStage::beginFrame()
{
    YA_PROFILE_FUNCTION();
    if (_pipeline) {
        _pipeline->beginFrame();
    }
    if (_blurPipeline) {
        _blurPipeline->beginFrame();
    }
}

void SSAOStage::execute(const RenderStageContext& ctx)
{
    (void)ctx;
    // SSAO is recorded exclusively by DeferredFrameGraphOrchestrator.
}

void SSAOStage::writeInputDescriptors(
    DescriptorSetHandle                          inputDS,
    const RGRenderContext::RGPassBindingContext& binding,
    RGTextureHandle                              normal,
    RGTextureHandle                              depth,
    RGTextureHandle                              noise) const
{
    if (!_render || !inputDS) {
        return;
    }
    auto sampler = TextureLibrary::get().getDefaultSampler();
    const auto normalInfo = binding.resolveTextureDescriptor(normal, sampler.get());
    const auto depthInfo  = binding.resolveTextureDescriptor(depth, sampler.get());
    const auto noiseInfo  = binding.resolveTextureDescriptor(noise, sampler.get());
    YA_CORE_ASSERT(normalInfo && depthInfo && noiseInfo,
                   "SSAO pass failed to resolve input textures");
    // Binding 0 carries the AO image this pass writes (the filter pass samples
    // it), so it is bound once while the graph is built, not here.
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genImageWrite(inputDS, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {*normalInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 2, 0, EPipelineDescriptorType::CombinedImageSampler, {*depthInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 3, 0, EPipelineDescriptorType::CombinedImageSampler, {*noiseInfo}),
    });
}

void SSAOStage::writeBlurInputDescriptor(DescriptorSetHandle inputDS, IImageView* aoView) const
{
    if (!_render || !inputDS || !aoView) {
        return;
    }
    auto sampler = TextureLibrary::get().getDefaultSampler();
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::writeOneImage(inputDS, BLUR_INPUT_BINDING, aoView, sampler.get()),
    });
}

RGTextureHandle SSAOStage::appendGraphPass(RenderGraph& graph,
                                           const RenderStageContext& ctx,
                                           const DeferredSSAOPassParams& params,
                                           RGTextureHandle output)
{
    const RGTextureHandle sampled = appendSamplingPass(graph, ctx, params, output);
    if (!_bBlurEnabled || !sampled.isValid()) {
        return sampled;
    }

    const RGTextureHandle blurred = appendBlurPass(graph, ctx, params, sampled);
    return blurred.isValid() ? blurred : sampled;
}

RGTextureHandle SSAOStage::appendSamplingPass(RenderGraph& graph,
                                              const RenderStageContext& ctx,
                                              const DeferredSSAOPassParams& params,
                                              RGTextureHandle output)
{
    YA_CORE_ASSERT(_noiseTexture != nullptr, "SSAOStage requires initialized noise texture before graph pass append");

    const auto  noise = graph.importTexture(makeImportedTextureDesc(_noiseTexture ? _noiseTexture->getResourceShared() : nullptr, "SSAO.Noise", EImageLayout::ShaderReadOnlyOptimal));
    YA_CORE_ASSERT(output.isValid(), "SSAOStage requires a prepared output target");

    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("SSAO Pass", params.viewId),
        [params, noise, output, viewExtent = ctx.viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(params.frame, params.frameRange);
            passBuilder.read(params.albedo);
            passBuilder.read(params.normal);
            passBuilder.read(params.depth);
            passBuilder.read(noise);
            passBuilder.declareRaster({
                .renderArea  = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(viewExtent.width, viewExtent.height)},
                .layerCount  = 1,
                .colors = {{
                    .color       = output,
                    .clearValue  = ClearValue(1.0f, 1.0f, 1.0f, 1.0f),
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, params, noise](RGRenderContext& rgCtx) {
            writeInputDescriptors(
                params.inputDescriptorSet,
                rgCtx.getBindingContext(),
                params.normal,
                params.depth,
                noise);

            const auto rasterParams   = rgCtx.getRasterPassExecutionParams();
            const auto renderExtent   = rasterParams.getRenderExtent();
            const auto viewWidth  = renderExtent.width;
            const auto viewHeight = renderExtent.height;
            rgCtx.beginDeclaredRasterRendering();

            // Same viewport orientation as the G-buffer this pass samples: a
            // reversed-Y target needs the negative-height viewport or the pass
            // writes into the unflipped half and leaves a seam.
            // Unflipped, like every other screen-space pass: a clip-derived uv
            // addresses the texel it covers only when the write is unflipped, and
            // the lighting pass reads this image back the same way.
            setFullscreenViewport(rgCtx.getCommandBuffer(), viewWidth, viewHeight);

            rgCtx.getCommandBuffer().bindPipeline(_pipeline.get());
            rgCtx.getCommandBuffer().bindDescriptorSets(
                _pipelineLayout.get(), 0, {params.frameDescriptorSet, params.inputDescriptorSet});
            rgCtx.getCommandBuffer().draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    return output;
}

RGTextureHandle SSAOStage::appendBlurPass(RenderGraph& graph,
                                          const RenderStageContext& ctx,
                                          const DeferredSSAOPassParams& params,
                                          RGTextureHandle aoInput)
{
    if (!_blurPipeline || !_blurPipelineLayout || !params.inputDescriptorSet) {
        return {};
    }
    if (ctx.viewExtent.width == 0 || ctx.viewExtent.height == 0) {
        return {};
    }

    // The blur samples a View target, so its owner-provided view is already known
    // while the graph is only being built. Writing the binding here (rather than
    // from the blur pass) keeps the set untouched once the sampling pass has
    // recorded it: updating a set a recording command buffer references is not
    // allowed, and both passes share this one per-View set.
    const auto* aoTexture = graph.getTexture(aoInput);
    YA_CORE_ASSERT(aoTexture != nullptr && aoTexture->imported.has_value() && aoTexture->imported->resource != nullptr,
                   "SSAO blur requires the AO target to be an imported View texture");
    if (!aoTexture || !aoTexture->imported || !aoTexture->imported->resource) {
        return {};
    }
    auto aoResource = aoTexture->imported->resource;
    writeBlurInputDescriptor(params.inputDescriptorSet, aoResource->getImageView());

    const RGTextureHandle blurred = graph.createTexture(RGTextureDesc{
        .label  = "Deferred.SSAO.Blurred",
        .format = AO_FORMAT,
        .extent = Extent3D{ctx.viewExtent.width, ctx.viewExtent.height, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const BlurPushConstants pushConstants{
        .texelSize = glm::vec2(1.0f / static_cast<float>(ctx.viewExtent.width),
                               1.0f / static_cast<float>(ctx.viewExtent.height)),
    };

    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("SSAO Blur Pass", params.viewId),
        [aoInput, blurred, viewExtent = ctx.viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.read(aoInput);
            passBuilder.declareRaster({
                .renderArea  = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(viewExtent.width, viewExtent.height)},
                .layerCount  = 1,
                .colors = {{
                    .color       = blurred,
                    .clearValue  = ClearValue(1.0f, 1.0f, 1.0f, 1.0f),
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, params, pushConstants, aoResource](RGRenderContext& rgCtx) {
            // The binding written in appendBlurPass names this image's view, so it
            // has to outlive the command buffer that samples it.
            rgCtx.getCommandBuffer().retireResource(aoResource->getImageShared());
            rgCtx.getCommandBuffer().retireResource(aoResource->getImageViewShared());

            const auto rasterParams   = rgCtx.getRasterPassExecutionParams();
            const auto renderExtent   = rasterParams.getRenderExtent();
            const auto viewWidth  = renderExtent.width;
            const auto viewHeight = renderExtent.height;
            rgCtx.beginDeclaredRasterRendering();

            // The blur reads the sampling pass's image and writes a fresh one, so
            // it has to use the same orientation as that image.
            // Unflipped, like every other screen-space pass: a clip-derived uv
            // addresses the texel it covers only when the write is unflipped, and
            // the lighting pass reads this image back the same way.
            setFullscreenViewport(rgCtx.getCommandBuffer(), viewWidth, viewHeight);

            rgCtx.getCommandBuffer().bindPipeline(_blurPipeline.get());
            rgCtx.getCommandBuffer().bindDescriptorSets(
                _blurPipelineLayout.get(), 0, {params.frameDescriptorSet, params.inputDescriptorSet});
            rgCtx.getCommandBuffer().pushConstants(
                _blurPipelineLayout.get(),
                EShaderStage::Vertex | EShaderStage::Fragment,
                0,
                sizeof(pushConstants),
                &pushConstants);
            rgCtx.getCommandBuffer().draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    return blurred;
}

} // namespace ya
