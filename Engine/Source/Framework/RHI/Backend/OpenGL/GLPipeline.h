#pragma once

#include "RHI/Core/Pipeline.h"

#include "glad/glad.h"

#include <memory>
#include <string>

namespace ya
{

struct IRender;

/// A GL program.
///
/// On GL the shader bytes are GLSL TEXT, not SPIR-V: the engine's Slang path
/// emits SPIR-V, which GL 3.3/4.1 cannot consume, so a program can only come
/// from the compatible-pipeline bake (or, during this device step, from source a
/// caller hands in). \c recreate() therefore refuses a ShaderDesc instead of
/// compiling something else, and \c createFromSource() is the seam the device
/// smoke test uses: it verifies the device and the sink, not a renderer.
struct YA_RHI_BACKEND_API GLGraphicsPipeline final : public IGraphicsPipeline
{
  public:
    static std::shared_ptr<GLGraphicsPipeline> create(IRender* render);
    static std::shared_ptr<GLGraphicsPipeline> createFromSource(const std::string&                label,
                                                                const char*                       vertexGLSL,
                                                                const char*                       fragmentGLSL,
                                                                const GraphicsPipelineCreateInfo& ci);

    ~GLGraphicsPipeline() override;

    GLGraphicsPipeline(const GLGraphicsPipeline&)            = delete;
    GLGraphicsPipeline& operator=(const GLGraphicsPipeline&) = delete;

    // IGraphicsPipeline
    bool                              recreate(const GraphicsPipelineCreateInfo& ci) override;
    void                              beginFrame() override {}
    void                              bind(CommandBufferHandle commandBuffer) override;
    void*                             getHandle() const override;
    const std::string&                getName() const override { return _label; }
    const GraphicsPipelineCreateInfo& getDesc() const override { return _ci; }
    void                              updateDesc(GraphicsPipelineCreateInfo ci) override { _ci = std::move(ci); }
    void                              setSampleCount(ESampleCount::T sampleCount) override { _sampleCount = sampleCount; }
    ESampleCount::T                   getSampleCount() const override { return _sampleCount; }
    void                              setCullMode(ECullMode::T cullMode) override { _ci.rasterizationState.cullMode = cullMode; }
    ECullMode::T                      getCullMode() const override { return _ci.rasterizationState.cullMode; }
    void                              setPolygonMode(EPolygonMode::T polygonMode) override
    {
        _ci.rasterizationState.polygonMode = polygonMode;
    }
    EPolygonMode::T getPolygonMode() const override { return _ci.rasterizationState.polygonMode; }
    void            setDepthBiasEnable(bool enable) override { _ci.rasterizationState.bDepthBiasEnable = enable; }
    void            setDepthBias(float constantFactor, float clamp, float slopeFactor) override
    {
        _ci.rasterizationState.depthBiasConstantFactor = constantFactor;
        _ci.rasterizationState.depthBiasClamp          = clamp;
        _ci.rasterizationState.depthBiasSlopeFactor    = slopeFactor;
    }
    void          setDepthCompareOp(ECompareOp::T op) override { _ci.depthStencilState.depthCompareOp = op; }
    ECompareOp::T getDepthCompareOp() const override { return _ci.depthStencilState.depthCompareOp; }

    [[nodiscard]] GLuint program() const { return _program; }
    [[nodiscard]] GLuint vertexArray() const { return _vao; }

  private:
    explicit GLGraphicsPipeline(IRender* render);

    bool build(const char* vertexGLSL, const char* fragmentGLSL);
    void cleanup();

    IRender*                   _render = nullptr;
    std::string                _label;
    GraphicsPipelineCreateInfo _ci{};
    ESampleCount::T            _sampleCount = ESampleCount::Sample_1;
    GLuint                     _program     = 0;
    GLuint                     _vao         = 0;
};

/// GL has no pipeline-layout object: uniforms live in the program. The range
/// list is kept for callers that ask, but the sink reports push constants as
/// unsupported -- GL 3.3/4.1 has no push-constant stage, and emulating them is
/// the compatible-pipeline bake's decision, not this object's.
struct YA_RHI_BACKEND_API GLPipelineLayout final : public IPipelineLayout
{
  public:
    explicit GLPipelineLayout(std::string label) : _label(std::move(label)) {}

    void*              getHandle() const override { return nullptr; }
    const std::string& getLabel() const override { return _label; }

  private:
    std::string _label;
};

} // namespace ya
