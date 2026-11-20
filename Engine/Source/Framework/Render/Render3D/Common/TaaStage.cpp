#include "Render3D/Common/TaaStage.h"

#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Log.h"
#include "Graph/RenderGraphImportUtils.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/RenderTexture.h"
#include "RHI/Render.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/ViewGraphName.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace ya
{

namespace
{

/// Two history images per View, an inspector-only debug pair, and the frame UBO.
constexpr uint32_t kHistoryImageCount = 2;
/// A View that stops being declared keeps its history for this many
/// submissions and is then dropped. Long enough to survive a panel being
/// collapsed for a moment, short enough that closing views does not accumulate
/// images.
constexpr uint64_t kHistoryIdleFrames = 120;
constexpr EFormat::T kDebugFormat = EFormat::R16G16B16A16_SFLOAT;

/// Halton radical inverse. The sequence is what makes the jitter's error
/// spectrum a low-frequency one instead of the single fixed offset a naive
/// "always shift half a pixel" produces.
float halton(uint32_t index, uint32_t base)
{
    float result = 0.0f;
    float fraction = 1.0f;
    while (index > 0)
    {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

} // namespace

TaaJitter makeTaaJitter(uint64_t frameIndex, Extent2D extent)
{
    TaaJitter jitter{};
    if (extent.width == 0 || extent.height == 0)
    {
        return jitter;
    }
    // Halton starts at index 1: index 0 is the origin and would be a frame that
    // samples exactly the unjittered grid, wasting one step of the sequence.
    const uint32_t sequenceIndex = static_cast<uint32_t>(frameIndex % 1024u) + 1u;
    const float    x             = halton(sequenceIndex, 2u);
    const float    y             = halton(sequenceIndex, 3u);
    // +-0.5 pixel, the interval that covers the pixel's own footprint when the
    // resolve averages several frames.
    jitter.pixels = glm::vec2(x - 0.5f, y - 0.5f);
    jitter.ndc    = glm::vec2(jitter.pixels.x * 2.0f / static_cast<float>(extent.width),
                              jitter.pixels.y * 2.0f / static_cast<float>(extent.height));
    return jitter;
}

glm::mat4 applyTaaJitter(const glm::mat4& projection, glm::vec2 ndcOffset)
{
    glm::mat4 jittered = projection;
    // clip.x/y gain ndc * clip.w, so the perspective divide yields exactly the
    // requested NDC offset. clip.w is column 2 (perspective) and/or column 3
    // (orthographic), so both are extended.
    jittered[2][0] += ndcOffset.x * projection[2][3];
    jittered[3][0] += ndcOffset.x * projection[3][3];
    jittered[2][1] += ndcOffset.y * projection[2][3];
    jittered[3][1] += ndcOffset.y * projection[3][3];
    return jittered;
}

const char* toString(ETaaInvalidation reason)
{
    switch (reason)
    {
    case ETaaInvalidation::None: return "none";
    case ETaaInvalidation::FirstUse: return "first use";
    case ETaaInvalidation::Resized: return "resized";
    case ETaaInvalidation::FormatChanged: return "format changed";
    case ETaaInvalidation::ViewTargetsRecreated: return "view targets recreated";
    case ETaaInvalidation::SceneChanged: return "scene changed";
    case ETaaInvalidation::CameraJump: return "camera jump";
    }
    return "unknown";
}

TaaViewDecision decideTaaHistory(const TaaViewHistory& history,
                                 uint64_t              generation,
                                 const Scene*          scene,
                                 Extent2D              extent,
                                 EFormat::T            format,
                                 glm::vec3             cameraPos,
                                 float                 maxCameraJump)
{
    TaaViewDecision decision{};
    decision.bValid = true;

    if (history.resolvedFrames == 0)
    {
        decision.reason = ETaaInvalidation::FirstUse;
    }
    else if (history.extent.width != extent.width || history.extent.height != extent.height)
    {
        decision.reason = ETaaInvalidation::Resized;
    }
    else if (history.format != format)
    {
        decision.reason = ETaaInvalidation::FormatChanged;
    }
    else if (history.generation != generation)
    {
        decision.reason = ETaaInvalidation::ViewTargetsRecreated;
    }
    else if (history.scene != scene)
    {
        decision.reason = ETaaInvalidation::SceneChanged;
    }
    else if (maxCameraJump > 0.0f &&
             glm::distance(history.previousCameraPos, cameraPos) > maxCameraJump)
    {
        decision.reason = ETaaInvalidation::CameraJump;
    }

    decision.bValid = decision.reason == ETaaInvalidation::None;
    // A dropped history restarts the ping-pong at slot 0 instead of inheriting
    // whichever slot the broken state happened to name: the pattern after a cut
    // is then the same as the pattern after startup.
    decision.writeIndex = decision.bValid ? history.writeIndex : 0u;
    decision.readIndex  = decision.writeIndex ^ 1u;
    return decision;
}

void TaaStage::init(IRender* render)
{
    _render = render;
    resetHistories();
    _stats = {};

    _frameDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "TAA_Frame_DSL",
            .set      = 0,
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment}},
        });
    YA_CORE_ASSERT(_frameDSL != nullptr, "TaaStage requires a frame descriptor layout");

    _inputDSL = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "TAA_Input_DSL",
            .set      = 1,
            .bindings = {
                {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _pipelineLayout = IPipelineLayout::create(_render, "TAA_PPL", {}, {_frameDSL, _inputDSL});

    const auto makePipeline = [this](std::string_view label, std::vector<EFormat::T> formats) {
        auto pipeline = IGraphicsPipeline::create(_render);
        std::vector<ColorBlendAttachmentState> blends;
        blends.reserve(formats.size());
        for (uint32_t index = 0; index < formats.size(); ++index)
        {
            blends.push_back(ColorBlendAttachmentState{
                .index         = static_cast<int>(index),
                .bBlendEnable  = false,
                .colorWriteMask = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A});
        }
        const bool bCreated = pipeline && pipeline->recreate(GraphicsPipelineCreateInfo{
            .pipelineRenderingInfo = {
                .label                  = std::string(label),
                .colorAttachmentFormats = std::move(formats),
                .depthAttachmentFormat  = EFormat::Undefined,
            },
            .pipelineLayout = _pipelineLayout.get(),
            .shaderDesc     = ShaderDesc{.shaderName = "ScreenSpace/TAA.slang"},
            .dynamicFeatures = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
            .primitiveType   = EPrimitiveType::TriangleList,
            .rasterizationState = {.cullMode = ECullMode::None, .frontFace = EFrontFaceType::CounterClockWise},
            .depthStencilState  = {.bDepthTestEnable = false, .bDepthWriteEnable = false},
            .colorBlendState    = {.attachments = std::move(blends)},
            .viewportState      = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}},
        });
        YA_CORE_ASSERT(bCreated, "Failed to create TAA pipeline");
        return pipeline;
    };

    _pipeline      = makePipeline("TAA Resolve", {_colorFormat});
    _debugPipeline = makePipeline("TAA Resolve Debug", {_colorFormat, kDebugFormat, kDebugFormat});
}

void TaaStage::destroy()
{
    resetHistories();
    _debugPipeline.reset();
    _pipeline.reset();
    _inputDSL.reset();
    _frameDSL.reset();
    _pipelineLayout.reset();
    _render = nullptr;
}

void TaaStage::execute(const RenderStageContext& ctx)
{
    (void)ctx;
    // Recorded by the pipeline's graph build through appendGraphPass; there is
    // no separate execute phase.
}

void TaaStage::beginFrame()
{
    _appendedPassCount = 0;
    if (_pipeline)
    {
        _pipeline->beginFrame();
    }
    if (_debugPipeline)
    {
        _debugPipeline->beginFrame();
    }

    // Drop the history of Views that stopped being declared. Their images are
    // retired, not destroyed: a frame still in flight may be reading them.
    for (auto it = _histories.begin(); it != _histories.end();)
    {
        if (_frameCounter > it->second.lastSeenFrame + kHistoryIdleFrames)
        {
            auto images = _images.find(it->first);
            if (images != _images.end())
            {
                retireImages(images->second);
                _images.erase(images);
            }
            it = _histories.erase(it);
        }
        else
        {
            ++it;
        }
    }
    ++_frameCounter;
}

void TaaStage::refreshPipelineFormat(EFormat::T colorFormat)
{
    if (!_pipeline || !_debugPipeline || colorFormat == EFormat::Undefined)
    {
        return;
    }
    _colorFormat = colorFormat;

    auto color = _pipeline->getDesc();
    color.pipelineRenderingInfo.colorAttachmentFormats = {colorFormat};
    color.pipelineRenderingInfo.depthAttachmentFormat  = EFormat::Undefined;
    _pipeline->updateDesc(std::move(color));

    auto debug = _debugPipeline->getDesc();
    debug.pipelineRenderingInfo.colorAttachmentFormats = {colorFormat, kDebugFormat, kDebugFormat};
    debug.pipelineRenderingInfo.depthAttachmentFormat  = EFormat::Undefined;
    _debugPipeline->updateDesc(std::move(debug));
}

const TaaViewHistory* TaaStage::findHistory(uint64_t viewId) const
{
    const auto it = _histories.find(viewId);
    return it != _histories.end() ? &it->second : nullptr;
}

std::shared_ptr<RenderTexture> TaaStage::getHistoryImage(uint64_t viewId, uint32_t index) const
{
    const auto it = _images.find(viewId);
    if (it == _images.end() || index >= kHistoryImageCount)
    {
        return nullptr;
    }
    return it->second.images[index];
}

void TaaStage::resetHistories()
{
    for (auto& [viewId, images] : _images)
    {
        (void)viewId;
        retireImages(images);
    }
    _images.clear();
    _histories.clear();
}

void TaaStage::retireImages(ViewImages& images)
{
    for (auto& image : images.images)
    {
        DeferredDeletionQueue::get().retire(std::move(image));
    }
    images.extent = {};
    images.format = EFormat::Undefined;
}

TaaStage::ViewImages* TaaStage::ensureImages(uint64_t viewId, Extent2D extent, EFormat::T format)
{
    ViewImages& images = _images[viewId];
    if (images.images[0] && images.extent.width == extent.width &&
        images.extent.height == extent.height && images.format == format)
    {
        return &images;
    }

    // A new size or encoding means a new pair. The old one is retired through
    // the deferred queue rather than destroyed here: the frame that last used it
    // may still be executing.
    retireImages(images);

    IRenderResourceFactory* factory = _render ? _render->getResourceFactory() : nullptr;
    if (!factory)
    {
        YA_CORE_ERROR("[TAA] no resource factory; cannot create the history images");
        return nullptr;
    }

    for (uint32_t index = 0; index < kHistoryImageCount; ++index)
    {
        images.images[index] = RenderTexture::create(*factory, RenderTextureCreateInfo{
            .label  = std::format("TAA.History{}.View{}", index, viewId),
            .width  = extent.width,
            .height = extent.height,
            .format = format,
            .usage  = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        });
        if (!images.images[index])
        {
            YA_CORE_ERROR("[TAA] failed to create history image {} for view {}", index, viewId);
            retireImages(images);
            return nullptr;
        }
    }
    images.extent = extent;
    images.format = format;
    return &images;
}

TaaStage::FrameData TaaStage::buildFrameData(const TaaViewDecision&    decision,
                                             const TaaViewHistory&     history,
                                             const RenderStageContext& ctx,
                                             bool                      bColorStreamVerticallyFlipped) const
{
    FrameData data{};
    data.screenResolution = glm::ivec2(static_cast<int32_t>(ctx.viewExtent.width),
                                       static_cast<int32_t>(ctx.viewExtent.height));
    data.historyBlend       = _historyBlend;
    data.varianceClipGamma  = _varianceClipGamma;
    data.historyValid       = decision.bValid ? 1u : 0u;
    // The pipeline's rasterization fact, not an effect setting: a deferred
    // colour stream was written through the engine's flipped viewport, so a pass
    // converting between clip space and storage has to flip with it.
    data.reverseY           = bColorStreamVerticallyFlipped ? 1u : 0u;
    data.frameIndex         = static_cast<uint32_t>(ctx.hostTick);
    data.velocityDebugScale = kVelocityDebugScale;
    data.cameraPosition     = glm::vec4(ctx.camera.cameraPos, 1.0f);
    // The *jittered* matrix: the pixel this frame rasterized is half a pixel
    // away from the pixel centre, and the world position has to be reconstructed
    // through the projection that produced it.
    data.currentInvViewProjection = glm::inverse(ctx.camera.viewProjection);
    data.previousViewProjection   = decision.bValid ? history.previousViewProjection
                                                    : ctx.camera.viewProjection;
    return data;
}

void TaaStage::writeInputDescriptors(DescriptorSetHandle                          inputDS,
                                     const RGRenderContext::RGPassBindingContext& binding,
                                     RGTextureHandle                              sceneColor,
                                     RGTextureHandle                              depth,
                                     RGTextureHandle                              history) const
{
    if (!_render || !inputDS)
    {
        return;
    }
    auto       sampler     = TextureLibrary::get().getDefaultSampler();
    const auto colorInfo   = binding.resolveTextureDescriptor(sceneColor, sampler.get());
    const auto depthInfo   = binding.resolveTextureDescriptor(depth, sampler.get());
    const auto historyInfo = binding.resolveTextureDescriptor(history, sampler.get());
    if (!colorInfo || !depthInfo || !historyInfo)
    {
        YA_CORE_ERROR("[TAA] cannot resolve input textures (color={} depth={} history={})",
                      colorInfo.has_value(),
                      depthInfo.has_value(),
                      historyInfo.has_value());
        return;
    }
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genImageWrite(inputDS, 0, 0, EPipelineDescriptorType::CombinedImageSampler, {*colorInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 1, 0, EPipelineDescriptorType::CombinedImageSampler, {*depthInfo}),
        IDescriptorSetHelper::genImageWrite(inputDS, 2, 0, EPipelineDescriptorType::CombinedImageSampler, {*historyInfo}),
    });
}

bool TaaStage::appendGraphPass(TaaPassContext& ctx, RGTextureHandle& outColor)
{
    if (!_render || !_pipeline || !_debugPipeline || !_bEnabled)
    {
        return false;
    }
    if (ctx.submission == nullptr || !ctx.submission->isRecording())
    {
        return false;
    }
    if (ctx.viewExtent.width == 0 || ctx.viewExtent.height == 0 ||
        !ctx.color.isValid() || !ctx.depth.isValid())
    {
        return false;
    }

    const Extent2D extent = ctx.viewExtent;
    ViewImages*    images = ensureImages(ctx.viewId, extent, _colorFormat);
    if (images == nullptr)
    {
        return false;
    }

    TaaViewHistory& history = _histories[ctx.viewId];
    history.lastSeenFrame  = _frameCounter;
    TaaViewDecision decision = decideTaaHistory(history,
                                                ctx.targetGeneration,
                                                ctx.scene,
                                                extent,
                                                _colorFormat,
                                                ctx.stageCtx.camera.cameraPos,
                                                _maxCameraJump);
    if (decision.reason != ETaaInvalidation::None)
    {
        ++_stats.invalidations[static_cast<size_t>(decision.reason)];
        // One line per event, not per frame: an invalidation is rare and is the
        // answer to "why did the image change". INFO rather than TRACE because a
        // capture log is read at info, and an unreported invalidation is exactly
        // the silent fallback this effect must not have.
        YA_CORE_INFO("[TAA] view {} history dropped: {}", ctx.viewId, toString(decision.reason));
    }

    const FrameData frameData = buildFrameData(decision, history, ctx.stageCtx, ctx.bColorStreamVerticallyFlipped);
    auto frameSlice = ctx.submission->allocateUpload(sizeof(FrameData), alignof(FrameData));
    if (!frameSlice.has_value() || !frameSlice->write(&frameData, sizeof(FrameData)))
    {
        return false;
    }
    const RGTextureHandle colour = ctx.color;

    const auto frameBuffer = ctx.graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameSlice->buffer,
        "TAA.FrameUBO",
        EBufferUsage::UniformBuffer,
        frameSlice->offset,
        frameSlice->size));
    const auto frameSet = ctx.submission->allocateDescriptorSet(_frameDSL, 1, EPipelineDescriptorType::UniformBuffer);
    if (!frameSet)
    {
        return false;
    }
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::genBufferWrite(frameSet, 0, 0, EPipelineDescriptorType::UniformBuffer, {frameSlice->descriptor()}),
    });
    const auto inputSet = ctx.submission->allocateDescriptorSet(_inputDSL, 3, EPipelineDescriptorType::CombinedImageSampler);
    if (!inputSet)
    {
        return false;
    }

    // The history image is imported for sampling only when it still describes
    // this frame; otherwise the colour stand-in keeps the binding valid and
    // FrameData tells the shader not to read it.
    const RGTextureHandle historyRead = decision.bValid
        ? ctx.graph.importTexture(makeImportedTextureDesc(*images->images[decision.readIndex],
                                                          "TAA.History",
                                                          EImageLayout::ShaderReadOnlyOptimal,
                                                          EImageUsage::Sampled))
        : colour;
    const RGTextureHandle resolved = ctx.graph.importTexture(makeImportedTextureDesc(
        *images->images[decision.writeIndex],
        "TAA.Resolved",
        EImageLayout::ShaderReadOnlyOptimal,
        static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled)));

    const bool bDebug = ctx.bExportDebugTargets;
    RGTextureHandle debugWeight{};
    RGTextureHandle debugVelocity{};
    if (bDebug)
    {
        const RGTextureDesc debugDesc{
            .format = kDebugFormat,
            .extent = Extent3D{extent.width, extent.height, 1},
            .usage  = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        };
        debugWeight   = ctx.graph.createTexture(RGTextureDesc{.label = "TAA.HistoryWeight", .format = debugDesc.format, .extent = debugDesc.extent, .usage = debugDesc.usage});
        debugVelocity = ctx.graph.createTexture(RGTextureDesc{.label = "TAA.Velocity", .format = debugDesc.format, .extent = debugDesc.extent, .usage = debugDesc.usage});
    }

    (void)ctx.graph.addPass(
        makeViewGraphName("TAA Resolve", ctx.viewId),
        [frameBuffer, frameSlice, colour, depth = ctx.depth, historyRead, resolved, debugWeight, debugVelocity, extent](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(frameBuffer, RGBufferRange{.offset = frameSlice->offset, .size = frameSlice->size});
            passBuilder.read(colour);
            passBuilder.read(depth);
            if (historyRead != colour)
            {
                passBuilder.read(historyRead);
            }
            std::vector<RGColorAttachmentDesc> colours;
            colours.push_back(RGColorAttachmentDesc{
                .color       = resolved,
                .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                .loadOp      = EAttachmentLoadOp::Clear,
                .storeOp     = EAttachmentStoreOp::Store,
                .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
            });
            if (debugWeight.isValid())
            {
                colours.push_back(RGColorAttachmentDesc{
                    .color       = debugWeight,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                });
                colours.push_back(RGColorAttachmentDesc{
                    .color       = debugVelocity,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                });
            }
            passBuilder.declareRaster({
                .renderArea = Rect2D{.pos = {0.0f, 0.0f}, .extent = glm::vec2(extent.width, extent.height)},
                .layerCount = 1,
                .colors     = std::move(colours),
            });
        },
        [this, frameSet, inputSet, colour, depth = ctx.depth, historyRead, bDebug](RGRenderContext& rgCtx) {
            writeInputDescriptors(inputSet, rgCtx.getBindingContext(), colour, depth, historyRead);

            const auto renderExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            const auto viewWidth    = renderExtent.width;
            const auto viewHeight   = renderExtent.height;
            rgCtx.beginDeclaredRasterRendering();
            rgCtx.getCommandBuffer().bindPipeline(bDebug ? _debugPipeline.get() : _pipeline.get());
            rgCtx.getCommandBuffer().setViewport(0.0f, 0.0f, static_cast<float>(viewWidth), static_cast<float>(viewHeight));
            rgCtx.getCommandBuffer().setScissor(0, 0, viewWidth, viewHeight);
            rgCtx.getCommandBuffer().bindDescriptorSets(_pipelineLayout.get(), 0, {frameSet, inputSet});
            rgCtx.getCommandBuffer().draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    // The pass wrote this frame's answer into the slot the *next* frame reads, so
    // the state advances with it rather than in a separate bookkeeping step.
    history.writeIndex      = decision.writeIndex ^ 1u;
    history.generation      = ctx.targetGeneration;
    history.scene           = ctx.scene;
    history.extent          = extent;
    history.format          = _colorFormat;
    history.previousViewProjection = ctx.stageCtx.camera.viewProjection;
    history.previousCameraPos      = ctx.stageCtx.camera.cameraPos;
    ++history.resolvedFrames;
    history.lastSeenFrame   = _frameCounter;

    ++_stats.resolvedFrames;
    _stats.lastExtentWidth  = extent.width;
    _stats.lastExtentHeight = extent.height;
    ++_appendedPassCount;

    // debug export chain absent
    (void)debugVelocity;

    outColor = resolved;
    return true;
}

} // namespace ya
