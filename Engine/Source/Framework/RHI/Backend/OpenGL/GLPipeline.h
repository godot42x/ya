#pragma once

#include "GLShaderDialect.h"

#include "RHI/Core/Pipeline.h"

#include "glad/glad.h"

#include <memory>
#include <string>
#include <string_view>

namespace ya
{

struct GLRender;

namespace gl
{

/// Why \p source cannot be compiled by a context that compiles \p dialect at
/// \p glslVersion -- or an empty string when it can.
///
/// A core-profile context has no default language version to fall back on, so the
/// `#version` line is the only statement of what a source needs. Comparing it with
/// the device's own answer is what turns "GL said syntax error at line 1" into
/// "needs GLSL 460, this context accepts GLSL 410". A source with no `#version` is
/// refused for the same reason: GL would compile it as GLSL 110, which cannot
/// declare the layout qualifiers a program of this backend uses.
[[nodiscard]] YA_RHI_BACKEND_API std::string glslSourceRefusal(const char* source, std::string_view label, EGlslDialect dialect,
                                            uint32_t glslVersion);

} // namespace gl

/// The GLSL a program is built from: the ONE seam where program source enters this
/// backend.
///
/// GL compiles text, so a pipeline needs exactly two strings and nothing else. Two
/// producers fill this struct:
///   - today: the caller, through createFromSource (the device smoke test, and any
///     code that already has GLSL);
///   - the compatible-pipeline bake (P4): a ShaderDesc plus its permutation key is
///     looked up in the baked registry and turned into the same two strings.
/// Nothing below this struct knows which producer it was, which is what keeps P4 a
/// change of producer rather than a second pipeline implementation.
struct GLProgramSource
{
    std::string label;
    std::string vertexGLSL;
    std::string fragmentGLSL;
};

/// One uniform block the linked program uses, and the descriptor-set member it comes
/// from. The point is assigned here, by rank over every buffer binding in (set, binding)
/// order: GL has no block-binding qualifier below 4.2, so the backend states the point
/// and the shader must not.
struct GLBufferBinding
{
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
    uint32_t    point   = 0;
    std::string name;
};

/// One sampled image the linked program uses, and the texture unit it was assigned.
struct GLTextureBinding
{
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
    uint32_t    unit    = 0;
    std::string name;
};

/// A GL program plus the fixed-function state its descriptor asks for.
///
/// Bind takes the RHI's CommandBufferHandle and ignores it: GL applies pipeline
/// state immediately, at bind time, so there is nothing to record. The state is
/// applied here rather than in the command sink because it is a property of THIS
/// pipeline -- the sink only knows which pipeline is current.
struct YA_RHI_BACKEND_API GLGraphicsPipeline final : public IGraphicsPipeline
{
  public:
    static std::shared_ptr<GLGraphicsPipeline> create(IRender* render);

    /// The producer available today: GLSL the caller already holds.
    static std::shared_ptr<GLGraphicsPipeline> createFromSource(IRender* render, const GLProgramSource& source,
                                                                const GraphicsPipelineCreateInfo& ci);

    ~GLGraphicsPipeline() override;

    GLGraphicsPipeline(const GLGraphicsPipeline&)            = delete;
    GLGraphicsPipeline& operator=(const GLGraphicsPipeline&) = delete;

    // IGraphicsPipeline
    bool                              recreate(const GraphicsPipelineCreateInfo& ci) override;
    void                              beginFrame() override;
    void                              bind(CommandBufferHandle commandBuffer) override;
    void*                             getHandle() const override;
    const std::string&                getName() const override { return _label; }
    const GraphicsPipelineCreateInfo& getDesc() const override { return _ci; }
    void                              updateDesc(GraphicsPipelineCreateInfo ci) override;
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

    /// The descriptor-set members this program addresses, with the GL point/unit each one
    /// was assigned. The sink's descriptor helper binds through these, so the assignment
    /// exists once and both sides read it from here.
    [[nodiscard]] const std::vector<GLBufferBinding>&  bufferBindings() const { return _bufferBindings; }
    [[nodiscard]] const std::vector<GLTextureBinding>& textureBindings() const { return _textureBindings; }

  private:
    explicit GLGraphicsPipeline(IRender* render);

    /// Compiles and links \p source into this program: the only place GLSL text
    /// becomes a program.
    bool build(const GLProgramSource& source);
    /// Fills \p source from a shader description -- the producer the bake (P4)
    /// implements. Until it exists this reports, by name, that a ShaderDesc cannot
    /// become GLSL here.
    bool sourceFromDesc(const ShaderDesc& desc, GLProgramSource& source) const;
    /// Turns the pipeline layout's descriptor declarations into the tables above: one
    /// entry per uniform block and sampled image, addressed by (set, binding). A binding
    /// GL cannot express is refused here, by name, rather than at the first draw.
    bool declareBindings();
    /// Points the linked program's blocks and samplers at the assignments declareBindings
    /// made. This is the step that replaces a `layout(binding=)` the GLSL cannot state.
    bool linkBindings();
    void releaseProgram();
    void cleanup();

    std::vector<GLBufferBinding>  _bufferBindings;
    std::vector<GLTextureBinding> _textureBindings;
    GLRender*                  _render = nullptr;
    std::string                _label;
    GraphicsPipelineCreateInfo _ci{};
    ESampleCount::T            _sampleCount = ESampleCount::Sample_1;
    GLuint                     _program     = 0;
    GLuint                     _vao         = 0;
};

/// GL has no pipeline-layout object, so this one keeps the two things a program needs
/// from it: its name, and what each descriptor set declares. It holds no binding points
/// or texture units of its own -- those belong to a linked program, because they depend
/// on which blocks and samplers that program actually has. Push constants are the RHI's
/// portable budget rather than a GL stage, and the compatible-pipeline bake is what
/// decides whether they become an SSBO or a uniform (P4/P5).
struct YA_RHI_BACKEND_API GLPipelineLayout final : public IPipelineLayout
{
  public:
    GLPipelineLayout(std::string label, std::vector<DescriptorSetLayoutDesc> descriptorSetLayouts)
        : _label(std::move(label))
        , _descriptorSetLayouts(std::move(descriptorSetLayouts))
    {
    }

    void*              getHandle() const override { return nullptr; }
    const std::string& getLabel() const override { return _label; }

    /// What each set declares. A pipeline reads this to assign binding points; the names
    /// in it are the join to the GLSL symbols (see DescriptorSetLayoutBinding::name).
    [[nodiscard]] const std::vector<DescriptorSetLayoutDesc>& descriptorSetLayouts() const
    {
        return _descriptorSetLayouts;
    }

  private:
    std::string                          _label;
    std::vector<DescriptorSetLayoutDesc> _descriptorSetLayouts;
};

} // namespace ya
