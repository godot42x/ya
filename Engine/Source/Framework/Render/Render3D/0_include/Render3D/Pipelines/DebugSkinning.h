#pragma once

#include "Core/Math/Geometry.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderAttachmentFormats.h"
#include "RHI/Core/Pipeline.h"
#include "Resource/Mesh.h"

#include <glm/glm.hpp>

#include "Misc.DebugSkinning.slang.h"

namespace ya
{

struct DebugSkinning
{
    using PushConstant = slang_types::Misc::DebugSkinning::PushConstants;

    static constexpr EFormat::T LINEAR_FORMAT = EFormat::R16G16B16A16_SFLOAT;
    static constexpr EFormat::T DEPTH_FORMAT  = EFormat::D32_SFLOAT;
    static constexpr int32_t    BONE_COUNT    = 64;

    IRender*                  _render = nullptr;
    stdptr<IGraphicsPipeline> _pipeline;
    stdptr<IPipelineLayout>   _pipelineLayout;
    bool                      bEnabled          = false;
    bool                      bReverseViewportY = true;
    int32_t                   pickingBone       = 0;

    void init(IRender* render)
    {
        _render         = render;
        _pipelineLayout = IPipelineLayout::create(
            _render,
            "DebugSkinning_PPL",
            {PushConstantRange{.offset = 0, .size = sizeof(PushConstant), .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
            {});

        GraphicsPipelineCreateInfo ci{};
        ci.renderPass = nullptr;
        ci.shaderDesc = {
            .shaderName        = "Misc/DebugSkinning.slang",
            .vertexBufferDescs = {
                VertexBufferDescription{.slot = 0, .pitch = sizeof(ya::Vertex)},
                VertexBufferDescription{.slot = 1, .pitch = sizeof(ya::SkeletonMeshVertex)},
            },
            .vertexAttributes = {
                {
                    {.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float3, .offset = offsetof(ya::Vertex, position)},
                    {.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)},
                    {.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)},
                },
            },
        };
        ci.pipelineRenderingInfo = {
            .label                  = "DebugSkinningPipeline",
            .colorAttachmentFormats = {LINEAR_FORMAT},
            .depthAttachmentFormat  = DEPTH_FORMAT,
        };
        ci.pipelineLayout                      = _pipelineLayout.get();
        ci.dynamicFeatures                     = {EPipelineDynamicFeature::Viewport, EPipelineDynamicFeature::Scissor};
        ci.primitiveType                       = EPrimitiveType::TriangleList;
        ci.rasterizationState                  = RasterizationState::defaultCullBackWithFrontCCW();
        ci.depthStencilState                   = DepthStencilState::defaultDrawing();
        ci.depthStencilState.bDepthWriteEnable = false;
        ci.depthStencilState.depthCompareOp    = ECompareOp::LessOrEqual;
        ci.colorBlendState                     = {
            .attachments = {
                {
                    .index               = 0,
                    .bBlendEnable        = true,
                    .srcColorBlendFactor = EBlendFactor::SrcAlpha,
                    .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                    .colorBlendOp        = EBlendOp::Add,
                    .srcAlphaBlendFactor = EBlendFactor::SrcAlpha,
                    .dstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha,
                    .alphaBlendOp        = EBlendOp::Add,
                    .colorWriteMask      = EColorComponent::R | EColorComponent::G | EColorComponent::B | EColorComponent::A,
                },
            },
        };
        ci.viewportState = {.viewports = {Viewport::defaults()}, .scissors = {Scissor::defaults()}};

        _pipeline = IGraphicsPipeline::create(render);
        _pipeline->recreate(ci);
    }

    void destroy()
    {
        _pipeline.reset();
        _pipelineLayout.reset();
        _render = nullptr;
    }

    void beginFrame()
    {
        if (_pipeline) {
            _pipeline->beginFrame();
        }
    }

    void refreshPipelineFormats(const RenderAttachmentFormats& formats)
    {
        if (!_pipeline || !formats.hasColor()) {
            return;
        }

        auto ci                                         = _pipeline->getDesc();
        ci.pipelineRenderingInfo.colorAttachmentFormats = {formats.colorFormats.front()};
        ci.pipelineRenderingInfo.depthAttachmentFormat  = formats.depthFormat.value_or(EFormat::Undefined);
        _pipeline->updateDesc(std::move(ci));
    }

    void draw(ICommandBuffer*  cmdBuf,
              Mesh*            mesh,
              uint32_t         viewWidth,
              uint32_t         viewHeight,
              const glm::mat4& projection,
              const glm::mat4& view,
              const glm::mat4& model) const
    {
        if (!bEnabled || !_pipeline || !_pipelineLayout || !cmdBuf || !mesh || viewWidth == 0 || viewHeight == 0) {
            return;
        }

        cmdBuf->bindPipeline(_pipeline.get());

        float viewportY            = 0.0f;
        float viewHeightSigned = static_cast<float>(viewHeight);
        if (bReverseViewportY) {
            viewportY            = static_cast<float>(viewHeight);
            viewHeightSigned = -viewHeightSigned;
        }
        cmdBuf->setViewport(0.0f, viewportY, static_cast<float>(viewWidth), viewHeightSigned, 0.0f, 1.0f);
        cmdBuf->setScissor(0, 0, viewWidth, viewHeight);

        // One matrix: three matrices and the bone index are 208 bytes, over the 128-byte range every device
        // guarantees.
        PushConstant pc{
            .mvp         = projection * view * model,
            .pickingBone = pickingBone,
        };
        static_assert(sizeof(PushConstant) <= kPushConstantCapacity, "debug skinning push exceeds the portable budget");
        cmdBuf->pushConstants(_pipelineLayout.get(), EShaderStage::Vertex | EShaderStage::Fragment, 0, sizeof(PushConstant), &pc);
        mesh->draw(cmdBuf);
    }

    [[nodiscard]] IGraphicsPipeline* getPipeline() const { return _pipeline.get(); }

};

} // namespace ya
