#pragma once

#include "RHI/Core/Sampler.h"

#include "glad/glad.h"

#include <string>

namespace ya
{

/// A GL sampler object.
///
/// In GL the filter/wrap/compare state does not live on the texture: it belongs
/// to a sampler object that is bound to a texture unit together with the
/// texture. The RHI's descriptor contract already names a sampled image as a
/// (texture, sampler) pair, so this type is exactly the second half of that
/// pair and carries no per-image state of its own.
struct OpenGLSampler final : public Sampler
{
  public:
    explicit OpenGLSampler(const SamplerDesc& desc);
    ~OpenGLSampler() override;

    OpenGLSampler(const OpenGLSampler&)            = delete;
    OpenGLSampler& operator=(const OpenGLSampler&) = delete;

    [[nodiscard]] SamplerHandle getHandle() const override;
    [[nodiscard]] GLuint        glHandle() const { return _handle; }
    [[nodiscard]] bool          isValid() const { return _handle != 0; }
    [[nodiscard]] const std::string& label() const { return _label; }

  private:
    GLuint      _handle = 0;
    std::string _label;
};

} // namespace ya
