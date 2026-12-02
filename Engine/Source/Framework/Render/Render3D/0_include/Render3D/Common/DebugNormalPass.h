#pragma once

#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "Render3D/Common/DebugNormalSettings.h"
#include "Render3D/Common/ViewPassResources.h"
#include "Render3D/ViewRenderData.h"
#include "DebugNormals.slang.h"

#include <cstdint>
#include <span>
#include <vector>

namespace ya
{

struct IRender;
struct ViewRenderData;

/// One line is two vertices of one instance, so every attribute must be read
/// per instance: with a single Vertex-rate attribute the shader would read
/// vertices 0/1 instead of vertex i and the lines would land in the wrong
/// place. Pipeline creation asserts this through the predicate below.
[[nodiscard]] YA_RENDER_3D_API bool areAllInstanceRate(std::span<const VertexBufferDescription> descriptions);

/// Draws one normal line per mesh vertex of the frame's draw buckets.
///
/// The mesh vertex buffer is bound with an instance input rate and the draw is
/// `draw(2, vertexCount)`: instance i is vertex i, SV_VertexID picks the base
/// or the tip. Static and skinned meshes get their own pipeline because their
/// vertex layouts differ; skinned meshes reuse the frame's skinning palette, so
/// the lines follow the current pose. Nothing is copied to the CPU and nothing
/// is uploaded per frame.
struct DebugNormalPass
{
    using FrameUBO      = slang_types::DebugNormals::FrameData;
    using PushConstants = slang_types::DebugNormals::PushConstants;

    /// param skinningDSL the frame resources' skinning layout: the pass binds what that set declares
    ///                    instead of declaring a second one, the same rule the entity-id pass follows.
    void init(IRender*    render,
              EFormat::T  colorFormat,
              EFormat::T  depthFormat,
              stdptr<IDescriptorSetLayout> skinningDSL);
    void destroy();

    void execute(CommandBuffer*         cmdBuf,
                 uint32_t              viewWidth,
                 uint32_t              viewHeight,
                 const glm::mat4&      viewProj,
                 const ViewRenderData& frameData,
                 DescriptorSetHandle   skinningDescriptorSet,
                 const DebugNormalPassBindings& bindings,
                 const DebugNormalSettings&     settings);

    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameDSL() const { return _frameDSL; }

  private:
    void buildPipelines(bool bDepthTest);
    void drawBucket(CommandBuffer*             cmdBuf,
                    const ViewDrawBucket&      items,
                    bool                       bSkinned,
                    const glm::mat4&           viewProj,
                    float                      projectionY,
                    const DebugNormalSettings& settings,
                    const glm::vec4&           monoColor,
                    uint32_t&                  remainingMeshes);

    IRender*   _render      = nullptr;
    EFormat::T _colorFormat = EFormat::R16G16B16A16_SFLOAT;
    EFormat::T _depthFormat = EFormat::D32_SFLOAT;
    bool       _bPipelinesDepthTest = true;

    stdptr<IDescriptorSetLayout> _frameDSL;
    stdptr<IDescriptorSetLayout> _skinningDSL;
    stdptr<IPipelineLayout>      _pipelineLayout;
    stdptr<IPipelineLayout>      _skinnedPipelineLayout;
    stdptr<IGraphicsPipeline>    _pipeline;
    stdptr<IGraphicsPipeline>    _skinnedPipeline;
};

} // namespace ya
