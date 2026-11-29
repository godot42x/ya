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

/// Why a shader description could not become a GL program. Named because the alternative --
/// a pipeline that exists and draws nothing -- is invisible in a frame and indistinguishable
/// from a pass that legitimately drew nothing.
enum class EProgramFailure
{
    None,
    MissingEntry,      ///< the loaded module has no stage the pipeline needs
    MissingDialect,    ///< the device cannot state which GLSL dialect and version to target
    VersionTooLow,     ///< the device's GLSL is below the translator's floor
    CompileError,      ///< the module could not be produced, or GL rejected the emitted text
    RefusedCapability, ///< the module asks for what the compatible-pipeline target rules out
};

[[nodiscard]] YA_RHI_BACKEND_API const char* programFailureName(EProgramFailure failure);

/// One failed translation, in the shape both the log line and the tests read.
struct FProgramFailure
{
    EProgramFailure code = EProgramFailure::None;
    /// The shader description's cache key: the program's identity in every message.
    std::string label;
    /// What concretely went wrong, for a reader who already has the label.
    std::string detail;
};

} // namespace gl

/// The GLSL a program is built from: the ONE seam where program source enters this
/// backend.
///
/// GL compiles text, so a pipeline needs exactly two strings and nothing else. Two
/// producers fill this struct:
///   - the caller, through createFromSource (the device smoke test, and any code that
///     already holds GLSL);
///   - a ShaderDesc, through createFromDesc: the module is loaded from the shader
///     service, translated to this device's GLSL by the generator at run time, and
///     handed here. The packaging bake (P4) produces the same strings ahead of time for
///     a shipped build, so it replaces the translator's output rather than the seam.
/// Nothing below this struct knows which producer it was, which is what keeps that
/// replacement a change of producer rather than a second pipeline implementation.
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

    /// The producer a ShaderDesc deserves: its module is translated to this device's GLSL and
    /// linked in one step. Returns null -- filling \p failure and logging the same text -- when
    /// that cannot produce a program, because a pipeline that exists without one draws nothing
    /// for reasons the frame cannot show.
    static std::shared_ptr<GLGraphicsPipeline> createFromDesc(IRender* render, const GraphicsPipelineCreateInfo& ci,
                                                              gl::FProgramFailure* failure = nullptr);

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

    /// The identity a program cache keys on: the description's key, the module it materialised,
    /// this device's GLSL dialect and version, and the translator's version.
    [[nodiscard]] const std::string& programKey() const { return _programKey; }
    /// Why the last build attempt failed (None when it succeeded).
    [[nodiscard]] const gl::FProgramFailure& lastFailure() const { return _lastFailure; }

  private:
    explicit GLGraphicsPipeline(IRender* render);

    /// What a description became: the two stage sources, the identity of the program they will
    /// join, and the storage generation the module was read under. All three are published to this
    /// pipeline only once the program exists, together, because they describe one program.
    struct FTranslated
    {
        GLProgramSource source;
        std::string     programKey;
        uint64_t        moduleGeneration = 0;
    };

    /// Compiles and links \p source into this program: the only place GLSL text
    /// becomes a program.
    bool build(const GLProgramSource& source);
    /// Translates the description's module into this device's GLSL: the one place a
    /// ShaderDesc stops being SPIR-V.
    bool sourceFromDesc(const ShaderDesc& desc, FTranslated& translated, gl::FProgramFailure* failure) const;
    /// Whether the module this program was built from is no longer the one the description loads
    /// to. Costs one atomic read while nothing changes, which is every frame but the one after an
    /// edit.
    bool moduleChanged();
    /// Makes \p failure this pipeline's last one and logs it as a single line naming the
    /// program, the code and the reason.
    bool reportFailure(const gl::FProgramFailure& failure) const;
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
    GLRender*                     _render = nullptr;
    std::string                   _label;
    GraphicsPipelineCreateInfo    _ci{};
    ESampleCount::T               _sampleCount = ESampleCount::Sample_1;
    GLuint                        _program     = 0;
    GLuint                        _vao         = 0;
    std::string                   _programKey;
    // The storage generation the current program's module was read under. A program built from a
    // caller-supplied source has none, and is never rebuilt for a shader edit.
    uint64_t _moduleGeneration = 0;
    // Filled by sourceFromDesc, which is const: it describes the attempt, not the program.
    mutable gl::FProgramFailure _lastFailure{};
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
        : _label(std::move(label)), _descriptorSetLayouts(std::move(descriptorSetLayouts))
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
