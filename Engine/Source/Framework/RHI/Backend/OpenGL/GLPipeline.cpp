#include "GLPipeline.h"

#include "RHI/Render.h"

#include <Core/Log.h>

namespace ya
{

namespace
{

GLuint compileStage(GLenum stage, const char* source, const char* label)
{
    const GLuint shader = glCreateShader(stage);
    if (shader == 0) {
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
        YA_CORE_ERROR("GL pipeline '{}' failed to compile stage 0x{:x}: {}", label, stage, log.c_str());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

GLGraphicsPipeline::GLGraphicsPipeline(IRender* render) : _render(render) {}

GLGraphicsPipeline::~GLGraphicsPipeline()
{
    cleanup();
}

void GLGraphicsPipeline::cleanup()
{
    if (_vao != 0) {
        glDeleteVertexArrays(1, &_vao);
        _vao = 0;
    }
    if (_program != 0) {
        glDeleteProgram(_program);
        _program = 0;
    }
}

std::shared_ptr<GLGraphicsPipeline> GLGraphicsPipeline::create(IRender* render)
{
    return std::shared_ptr<GLGraphicsPipeline>(new GLGraphicsPipeline(render));
}

std::shared_ptr<GLGraphicsPipeline> GLGraphicsPipeline::createFromSource(const std::string&                label,
                                                                         const char*                       vertexGLSL,
                                                                         const char*                       fragmentGLSL,
                                                                         const GraphicsPipelineCreateInfo& ci)
{
    auto pipeline    = std::shared_ptr<GLGraphicsPipeline>(new GLGraphicsPipeline(nullptr));
    pipeline->_label = label;
    pipeline->_ci    = ci;
    if (!pipeline->build(vertexGLSL, fragmentGLSL)) {
        return nullptr;
    }
    return pipeline;
}

bool GLGraphicsPipeline::build(const char* vertexGLSL, const char* fragmentGLSL)
{
    cleanup();

    const GLuint vertexShader = compileStage(GL_VERTEX_SHADER, vertexGLSL, _label.c_str());
    if (vertexShader == 0) {
        return false;
    }
    const GLuint fragmentShader = compileStage(GL_FRAGMENT_SHADER, fragmentGLSL, _label.c_str());
    if (fragmentShader == 0) {
        glDeleteShader(vertexShader);
        return false;
    }

    _program = glCreateProgram();
    glAttachShader(_program, vertexShader);
    glAttachShader(_program, fragmentShader);
    glLinkProgram(_program);
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    GLint ok = GL_FALSE;
    glGetProgramiv(_program, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint length = 0;
        glGetProgramiv(_program, GL_INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        glGetProgramInfoLog(_program, static_cast<GLsizei>(log.size()), nullptr, log.data());
        YA_CORE_ERROR("GL pipeline '{}' failed to link: {}", _label, log.c_str());
        cleanup();
        return false;
    }

    glGenVertexArrays(1, &_vao); // GL 4.1 floor: glCreateVertexArrays is 4.5
    YA_CORE_TRACE("GL pipeline '{}' built: program={} vao={}", _label, _program, _vao);
    return true;
}

bool GLGraphicsPipeline::recreate(const GraphicsPipelineCreateInfo& ci)
{
    _ci = ci;
    // ShaderDesc is a Slang source description; GL cannot compile Slang, and the
    // GLSL it needs comes from the compatible-pipeline bake. Refusing is the
    // honest answer -- compiling the SPIR-V path into a GL program is impossible.
    YA_CORE_ERROR("GL pipeline '{}' cannot be built from ShaderDesc: GL consumes GLSL from the "
                  "compatible-pipeline bake, and that bake does not exist yet",
                  _label);
    return false;
}

void GLGraphicsPipeline::bind(CommandBufferHandle commandBuffer)
{
    (void)commandBuffer;
}

void* GLGraphicsPipeline::getHandle() const
{
    return reinterpret_cast<void*>(static_cast<uintptr_t>(_program));
}

} // namespace ya
