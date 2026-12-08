#pragma once

#include "GLShaderDialect.h"

#include "RHI/Core/Pipeline.h"
#include "RHI/ShaderGLSL/Generator.h"

#include "GLProc.h"

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
[[nodiscard]] YA_RHI_GL_API std::string glslSourceRefusal(const char* source, std::string_view label, EGlslDialect dialect,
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

[[nodiscard]] YA_RHI_GL_API const char* programFailureName(EProgramFailure failure);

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
    /// First element of this binding in the set's flat descriptor array, baked at build time
    /// (see glFlatBindingBase): a draw indexes the array with it instead of searching.
    uint32_t    flatBase = 0;
    std::string name;
};

/// One push-constant member of the linked program: the translator's description of it (where the
/// recorder's bytes place it, and what GL call writes it) plus the uniform location pc.<name> as
/// this program linked. The location is the join to the emitted GLSL; the offset is the join to
/// the recorder's bytes, and the two layouts have nothing to do with each other.
struct GLPushMember
{
    gl::glslgen::PushUniform member;
    GLint                     location  = -1;
    uint8_t                   stageMask = 0; ///< EShaderStage::T bits of every stage that declares it
};

/// One sampled image the linked program uses, and the texture unit it was assigned.
struct GLTextureBinding
{
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
    uint32_t    unit    = 0;
    uint32_t    flatBase = 0; ///< as GLBufferBinding::flatBase, for the sampled-image arrays
    std::string name;
};

/// One block or sampler a program has to point at, with the key a draw resolves it by. The set is
/// the position in the pipeline layout: the layout carries no set number of its own, so this is the
/// one place a position becomes a key.
struct GLLinkBinding
{
    uint32_t    set     = 0;
    uint32_t    binding = 0;
    uint32_t    count   = 1;
    std::string name;
};

/// What a layout and a module's reflection resolve to before any GL program object exists: the
/// blocks and samplers it must point at, or the one refusal that stops it being built. The plan is
/// pure data, which is what lets a test check the keys without a device.
struct GLLinkPlan
{
    std::vector<GLLinkBinding> buffers;
    std::vector<GLLinkBinding> textures;
    std::string                refusal;
};

/// Resolve \p sets -- read in pipeline-layout order, so a set's index is its position -- against the
/// module's reflected names. A binding whose name neither states nor reflects is skipped: a layout is
/// a superset of what one program reads. A descriptor type this backend cannot map is refused by name.
struct GLViewportRect
{
    float x      = 0.0f;
    float y      = 0.0f;
    float width  = 1.0f;
    float height = 1.0f;
    float ySign  = 1.0f;
};

/// The GL rectangle for an RHI viewport, or nothing with the reason when GL has no legal rectangle
/// for it (zero or negative width, zero height). The caller refuses by name rather than clamping.
[[nodiscard]] YA_RHI_GL_API std::optional<GLViewportRect> glViewportForGL(float x,
                                                                              float y,
                                                                              float width,
                                                                              float height,
                                                                              std::string* refusal);

[[nodiscard]] YA_RHI_GL_API GLLinkPlan glPlanBindings(
    const std::vector<DescriptorSetLayoutDesc>&                  sets,
    const std::map<std::pair<uint32_t, uint32_t>, std::string>& reflectedNames);

/// A GL program plus the fixed-function state its descriptor asks for.
///
/// Bind takes the RHI's CommandBufferHandle and ignores it: GL applies pipeline
/// state immediately, at bind time, so there is nothing to record. The state is
/// applied here rather than in the command sink because it is a property of THIS
/// pipeline -- the sink only knows which pipeline is current.
struct YA_RHI_GL_API GLGraphicsPipeline final : public IGraphicsPipeline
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
    /// The push-constant members this program resolved, with their uniform locations. The sink
    /// writes their values; a member the linked program does not expose is refused at link, so an
    /// empty table means the shader declared none (or the layout refused it).
    [[nodiscard]] const std::vector<GLPushMember>& pushMembers() const { return _pushMembers; }

    /// Writes the recorder's push-constant bytes in [offset, offset + size) into this program's
    /// uniforms. Only the members the recorder's call targets -- stage in \p stages, and fully
    /// inside that window -- are written; every other member keeps the value it had. False when a
    /// range splits a member or names a member the layout never declared, because no uniform setter
    /// writes half a value and guessing the other half would be a silent substitution.
    bool applyPushConstants(EShaderStage::T stages, uint32_t offset, uint32_t size, const void* data);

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
    /// ShaderDesc stops being SPIR-V. Also takes the translator's push-constant reflection into
    /// \c _pushMembers, because that is what names the uniforms the sink has to write.
    bool sourceFromDesc(const ShaderDesc& desc, FTranslated& translated, gl::FProgramFailure* failure);
    /// The description this context builds: the caller's, plus whatever the device's capabilities add
    /// to every module. All of this pipeline's keys come from it, so a lookup and a store agree.
    [[nodiscard]] ShaderDesc effectiveShaderDesc() const;

    /// Points every push-constant member at its uniform location in the linked program. Runs with
    /// linkBindings: the location exists only after the program links.
    bool resolvePushMembers();

    /// Records why this build attempt cannot be a program. The code is the site's own verdict -- a
    /// compile the driver rejected is not the same fact as a binding this target has no mapping for
    /// -- and the detail names what a reader would otherwise have to grep the log for. A reason a
    /// deeper site already recorded is kept: the site knows the member, the caller only the pass.
    bool failBuild(gl::EProgramFailure code, std::string detail);

    /// Logs a refusal and keeps the same words as this build's reason, so `lastFailure()` and the
    /// log cannot disagree about what was refused.
    bool refuseBuild(std::string reason);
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
    std::vector<GLPushMember>     _pushMembers;
    /// The symbol each (set, binding) addresses, as the module's own reflection reports it. A layout
    /// may say it too, but the shader cannot disagree with itself: this is the name GL points the
    /// block or sampler at when the declaration leaves it empty.
    std::map<std::pair<uint32_t, uint32_t>, std::string> _reflectedNames;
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
    /// GLES has no glPolygonMode. Report the first non-fill request once instead of silently
    /// drawing filled triangles every frame.
    bool                        _warnedPolygonMode = false;
};

/// GL has no pipeline-layout object, so this one keeps the three things a program needs
/// from it: its name, what each descriptor set declares, and the push-constant ranges the
/// recorder fills. It holds no binding points or texture units of its own -- those belong to
/// a linked program, because they depend on which blocks and samplers that program actually
/// has. The ranges are kept because the emulation is per member: a program resolves each one's
/// uniform location, and the ranges are what says which of them a recorder call may write.
struct YA_RHI_GL_API GLPipelineLayout final : public IPipelineLayout
{
  public:
    GLPipelineLayout(std::string label, std::vector<DescriptorSetLayoutDesc> descriptorSetLayouts,
                     std::vector<PushConstantRange> pushConstants)
        : _label(std::move(label))
        , _descriptorSetLayouts(std::move(descriptorSetLayouts))
        , _pushConstants(std::move(pushConstants))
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

    /// The ranges the recorder fills, for the program to resolve its members against.
    [[nodiscard]] const std::vector<PushConstantRange>& pushConstants() const { return _pushConstants; }

  private:
    std::string                          _label;
    std::vector<DescriptorSetLayoutDesc> _descriptorSetLayouts;
    std::vector<PushConstantRange>       _pushConstants;
};

} // namespace ya
