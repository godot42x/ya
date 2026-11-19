#include "Render3D/Pipelines/FxaaPostprocessing.h"

#include "Render3D/Common/ViewGraphName.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Sampler.h"
#include "RHI/Render.h"

#include <algorithm>

namespace ya
{

namespace
{

PipelineLayoutDesc makeFxaaPipelineLayoutDesc()
{
    return PipelineLayoutDesc{
        .label         = "FXAA_PipelineLayout",
        .pushConstants = {
            PushConstantRange{
                .offset     = 0,
                .size       = sizeof(FxaaPostprocessing::PushConstants),
                .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment,
            },
        },
        .descriptorSetLayouts = {
            DescriptorSetLayoutDesc{
                .label    = "FXAA_DSL",
                .set      = 0,
                .bindings = {
                    DescriptorSetLayoutBinding{
                        .binding         = 0,
                        .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
                        .descriptorCount = 1,
                        .stageFlags      = EShaderStage::Fragment,
                    },
                },
            },
        },
    };
}

GraphicsPipelineCreateInfo makeFxaaPipelineDesc(const FxaaPostprocessing::InitDesc& initDesc, IPipelineLayout* pipelineLayout)
{
    return GraphicsPipelineCreateInfo{
        .renderPass            = nullptr,
        .pipelineRenderingInfo = initDesc.pipelineRenderingInfo,
        .pipelineLayout        = pipelineLayout,
        .shaderDesc            = ShaderDesc{.shaderName = "Misc/Fxaa.slang"},
        .dynamicFeatures       = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor},
        .primitiveType         = EPrimitiveType::TriangleList,
        .rasterizationState    = RasterizationState{
            .polygonMode = EPolygonMode::Fill,
            .cullMode    = ECullMode::None,
            .frontFace   = EFrontFaceType::CounterClockWise,
        },
        .depthStencilState = DepthStencilState{
            .bDepthTestEnable       = false,
            .bDepthWriteEnable      = false,
            .depthCompareOp         = ECompareOp::Always,
            .bDepthBoundsTestEnable = false,
            .bStencilTestEnable     = false,
        },
        .colorBlendState = ColorBlendState{
            .attachments = {
                ColorBlendAttachmentState{
                    .index        = 0,
                    .bBlendEnable = false,
                },
            },
        },
        .viewportState = ViewportState{
            .viewports = {Viewport::defaults()},
            .scissors  = {Scissor::defaults()},
        },
    };
}

} // namespace

void FxaaPostprocessing::init(const InitDesc& initDesc)
{
    _render   = initDesc.render;
    _initDesc = initDesc;

    const auto layoutDesc = makeFxaaPipelineLayoutDesc();
    auto       dsls       = IDescriptorSetLayout::create(_render, layoutDesc.descriptorSetLayouts);
    _inputDSL             = dsls[0];
    _inputPPL             = IPipelineLayout::create(_render, layoutDesc.label, layoutDesc.pushConstants, dsls);
    _pipeline             = IGraphicsPipeline::create(_render);
    YA_CORE_ASSERT(_pipeline->recreate(makeFxaaPipelineDesc(_initDesc, _inputPPL.get())), "Failed to create FXAA pipeline");

    _inputSets.init(_render,
                    "FXAA.Input",
                    /*descriptorsPerSet=*/1,
                    ViewDescriptorSetAllocator::kDefaultChunk,
                    EPipelineDescriptorType::CombinedImageSampler);
}

void FxaaPostprocessing::shutdown()
{
    _inputSets.destroy();
    _viewBindings.clear();
    _pipeline.reset();
    _inputPPL.reset();
    _inputDSL.reset();
    _render = nullptr;
}

void FxaaPostprocessing::beginFrame()
{
    if (_pipeline) {
        _pipeline->beginFrame();
    }
}

DescriptorSetHandle FxaaPostprocessing::acquireInputSet()
{
    if (!_render || !_inputDSL) {
        return {};
    }

    const uint64_t frameIndex = _render->recordedFrameIndex();
    const uint32_t flights    = std::max(1u, _render->framesInFlight());
    const uint32_t flight     = static_cast<uint32_t>(frameIndex % flights);

    if (!_viewBindings.beginSubmission(flight, frameIndex)) {
        return {};
    }
    ViewBinding* slot = _viewBindings.mutableNextView(flight);
    if (!slot) {
        return {};
    }
    if (!slot->inputSet) {
        slot->inputSet = _inputSets.allocate(_inputDSL);
    }
    const DescriptorSetHandle set = slot->inputSet;
    if (!set || !_viewBindings.commitNextView(flight)) {
        return {};
    }
    return set;
}

void FxaaPostprocessing::writeInput(DescriptorSetHandle set, IImageView* inputImageView)
{
    if (!_render || !set || !inputImageView) {
        return;
    }
    static auto sampler = TextureLibrary::get().getClampLinearSampler();
    DescriptorImageInfo imageInfo(
        inputImageView->getHandle(),
        sampler->getHandle(),
        EImageLayout::ShaderReadOnlyOptimal);
    _render->getDescriptorHelper()->updateDescriptorSets(
        {
            IDescriptorSetHelper::genImageWrite(
                set,
                0,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {imageInfo}),
        },
        {});
}

RGTextureHandle FxaaPostprocessing::appendGraphPasses(RenderGraph& graph, const RenderDesc& desc)
{
    if (!_pipeline || !desc.input.isValid() || !desc.state) {
        return {};
    }
    if (desc.renderExtent.width == 0 || desc.renderExtent.height == 0) {
        return {};
    }

    const auto output = desc.output.isValid()
        ? desc.output
        : graph.createTexture(RGTextureDesc{
              .label  = "FXAA.Output",
              .format = _initDesc.pipelineRenderingInfo.colorAttachmentFormats.empty()
                  ? EFormat::R8G8B8A8_UNORM
                  : _initDesc.pipelineRenderingInfo.colorAttachmentFormats[0],
              .extent = Extent3D{desc.renderExtent.width, desc.renderExtent.height, 1},
              .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc,
          });

    const DescriptorSetHandle inputSet = acquireInputSet();
    if (!inputSet) {
        YA_CORE_ERROR("FXAA pass has no input descriptor set for view {}", desc.viewId);
        return {};
    }

    PushConstants pushConstants{};
    pushConstants.texelSize = glm::vec2(1.0f / static_cast<float>(desc.renderExtent.width),
                                        1.0f / static_cast<float>(desc.renderExtent.height));
    pushConstants.subpixelQuality = std::clamp(desc.state->fxaaSubpixelQuality, 0.0f, 1.0f);
    pushConstants.edgeThreshold   = std::clamp(desc.state->fxaaEdgeThreshold, 0.0f, 1.0f);

    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("FXAA", desc.viewId),
        [input = desc.input, output, renderExtent = desc.renderExtent](RGPassBuilder& pass) {
            pass.read(input);
            pass.declareRaster({
                .renderArea  = Rect2D{.pos = {0.0f, 0.0f}, .extent = renderExtent.toVec2()},
                .layerCount  = 1,
                .colors = {{
                    .color       = output,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [this, input = desc.input, inputSet, pushConstants](RGRenderContext& rgCtx) {
            const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            const auto renderExtent = rasterParams.getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();

            const auto* inputImage = rgCtx.resolveTexture(input);
            YA_CORE_ASSERT(inputImage != nullptr && inputImage->getImageView() != nullptr,
                           "FXAA pass failed to resolve input texture {}", input.index);
            writeInput(inputSet, inputImage->getImageView());

            auto& cmdBuf = rgCtx.getCommandBuffer();
            cmdBuf.bindPipeline(_pipeline.get());
            cmdBuf.setViewport(0.0f, 0.0f, static_cast<float>(renderExtent.width), static_cast<float>(renderExtent.height));
            cmdBuf.setScissor(0, 0, renderExtent.width, renderExtent.height);
            cmdBuf.bindDescriptorSets(_inputPPL.get(), 0, {inputSet}, {});
            cmdBuf.pushConstants(
                _inputPPL.get(),
                EShaderStage::Vertex | EShaderStage::Fragment,
                0,
                sizeof(pushConstants),
                &pushConstants);
            cmdBuf.draw(3, 1, 0, 0);
            rgCtx.endRendering();
        });

    return output;
}

} // namespace ya
