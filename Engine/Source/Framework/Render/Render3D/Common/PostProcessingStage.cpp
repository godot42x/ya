#include "Render3D/Common/PostProcessingStage.h"

#include "Render3D/Common/ViewGraphName.h"
#include "RHI/Core/Swapchain.h"

#include <algorithm>
#include <string>

namespace ya
{

void PostProcessingStage::init(const InitDesc& desc)
{
    _render      = desc.render;
    _colorFormat = desc.colorFormat;

    _bloomProcessor = ya::makeShared<BloomPostprocessing>();
    _bloomProcessor->init(BloomPostprocessing::InitDesc{
        .render = _render,
        .pipelineRenderingInfo = PipelineRenderingInfo{
            .label = "BloomPostprocessing",
            .viewMask = 0,
            .colorAttachmentFormats = {BloomPostprocessing::BLOOM_FORMAT},
            .depthAttachmentFormat = EFormat::Undefined,
            .stencilAttachmentFormat = EFormat::Undefined,
        },
    });

    _postProcessor = ya::makeShared<BasicPostprocessing>();
    _postProcessor->init(BasicPostprocessing::InitDesc{
        .render                = _render,
        .renderPass            = nullptr,
        .pipelineRenderingInfo = PipelineRenderingInfo{
            .label                   = "BasicPostprocessing",
            .viewMask                = 0,
            .colorAttachmentFormats  = {desc.colorFormat},
            .depthAttachmentFormat   = EFormat::Undefined,
            .stencilAttachmentFormat = EFormat::Undefined,
        },
    });

    _fxaaProcessor = ya::makeShared<FxaaPostprocessing>();
    _fxaaProcessor->init(FxaaPostprocessing::InitDesc{
        .render                = _render,
        .pipelineRenderingInfo = PipelineRenderingInfo{
            .label                   = "FxaaPostprocessing",
            .viewMask                = 0,
            .colorAttachmentFormats  = {desc.colorFormat},
            .depthAttachmentFormat   = EFormat::Undefined,
            .stencilAttachmentFormat = EFormat::Undefined,
        },
    });
}

void PostProcessingStage::shutdown()
{
    if (_bloomProcessor) {
        _bloomProcessor->shutdown();
        _bloomProcessor.reset();
    }
    if (_postProcessor) {
        _postProcessor->shutdown();
        _postProcessor.reset();
    }
    if (_fxaaProcessor) {
        _fxaaProcessor->shutdown();
        _fxaaProcessor.reset();
    }

    _render = nullptr;
}

void PostProcessingStage::beginFrame()
{
    if (_bloomProcessor) {
        _bloomProcessor->beginFrame();
    }
    if (_postProcessor) {
        _postProcessor->beginFrame();
    }
    if (_fxaaProcessor) {
        _fxaaProcessor->beginFrame();
    }
}

RGTextureHandle PostProcessingStage::appendBloomGraphPasses(RenderGraph&   graph,
                                                            RGTextureHandle input,
                                                            Extent2D        inputExtent,
                                                            FrameContext*   ctx,
                                                            uint64_t        viewId,
                                                            const BloomPassBindings& bloom,
                                                            RGTextureHandle bloomExtract,
                                                            RGTextureHandle bloomBlur,
                                                            RGTextureHandle bloomComposite,
                                                            bool            bExportDebugTargets)
{
    (void)ctx;
    if (!input.isValid() || inputExtent.width == 0 || inputExtent.height == 0) {
        return {};
    }

    // Bloom is grading, and it is the only stage here that is allowed to be
    // skipped: with grading off there is no bloom, so the input passes through
    // as itself rather than as an invalid handle.
    if (bGradingEnabled && _state.bEnableBloom && _bloomProcessor) {
        return _bloomProcessor->appendGraphPasses(graph, BloomPostprocessing::RenderDesc{
            .sceneHandle  = input,
            .renderExtent = inputExtent,
            .state        = &_state,
            .viewId       = viewId,
            .bloom        = bloom,
            .extractHandle       = bloomExtract,
            .blurHandle          = bloomBlur,
            .compositeHandle     = bloomComposite,
            .bExportDebugTargets = bExportDebugTargets,
        });
    }

    return input;
}

RGTextureHandle PostProcessingStage::appendFinalizeGraphPasses(RenderGraph& graph, const FinalizePassParams& params)
{
    if (!_postProcessor || !params.input.isValid() || params.inputExtent.width == 0 || params.inputExtent.height == 0) {
        return {};
    }

    // The state the finalize pass runs with: the configured grading when it is
    // on, and "no look changes, keep the display encoding" when it is off.
    const PostProcessingState grading = bGradingEnabled ? _state : _state.withoutGrading();

    // AA is not grading: it reads the finished display image, so it is keyed off
    // the pipeline's mode rather than the graded copy. A processor that never
    // initialized keeps this false, and the one-pass path below stays intact.
    const bool bFxaa = isFxaaEnabled() && _fxaaProcessor && _fxaaProcessor->isReady();

    const auto output = params.output.isValid()
        ? params.output
        : graph.createTexture(RGTextureDesc{
              .label  = std::string(kOutputExportName),
              .format = _colorFormat,
              .extent = Extent3D{params.inputExtent.width, params.inputExtent.height, 1},
              .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc,
          });

    // With AA on, finalize's result is the AA pass's input rather than the
    // answer: it stays a graph transient and the caller's target receives the
    // antialiased image, keeping the same format and final layout as before.
    const auto finalizeTarget = bFxaa
        ? graph.createTexture(RGTextureDesc{
              .label  = "Postprocessing.Finalize",
              .format = _colorFormat,
              .extent = Extent3D{params.inputExtent.width, params.inputExtent.height, 1},
              .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
          })
        : output;

    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("Postprocessing", params.viewId),
        [input = params.input, finalizeTarget, inputExtent = params.inputExtent](RGPassBuilder& pass) {
            pass.read(input);
            pass.declareRaster({
                .renderArea  = Rect2D{.pos = {0.0f, 0.0f}, .extent = inputExtent.toVec2()},
                .layerCount  = 1,
                .colors = {{
                    .color       = finalizeTarget,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, input = params.input, inputExtent = params.inputExtent, bOutputIsSRGB = params.bOutputIsSRGB, grading, postContext = params.postContext, viewId = params.viewId, toneMap = params.toneMap](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            rgCtx.beginDeclaredRasterRendering();

            const auto* compositeInputImage = rgCtx.resolveTexture(input);
            YA_CORE_ASSERT(compositeInputImage != nullptr && compositeInputImage->getImageView() != nullptr,
                           "Postprocessing failed to resolve input texture {}", input.index);
            _postProcessor->render(BasicPostprocessing::RenderDesc{
                .cmdBuf         = &rgCtx.getCommandBuffer(),
                .ctx            = postContext,
                .inputImageView = compositeInputImage->getImageView(),
                .renderExtent   = inputExtent,
                .bOutputIsSRGB  = bOutputIsSRGB,
                .state          = &grading,
                .viewId         = viewId,
                .toneMap        = toneMap,
            });

            rgCtx.endRendering();
        });

    if (bFxaa) {
        // One pass, in the display-encoded space finalize just produced. It is
        // appended here rather than by the pipelines because the AA decision is
        // this stage's; the processor owns its input sets for the same reason.
        [[maybe_unused]] const auto aaOutput = _fxaaProcessor->appendGraphPasses(
            graph,
            FxaaPostprocessing::RenderDesc{
                .input        = finalizeTarget,
                .output       = output,
                .renderExtent = params.inputExtent,
                .state        = &_state,
                .viewId       = params.viewId,
            });
    }

    graph.exportTexture(output, makeViewGraphName(kOutputExportName, params.viewId));
    return output;
}

} // namespace ya