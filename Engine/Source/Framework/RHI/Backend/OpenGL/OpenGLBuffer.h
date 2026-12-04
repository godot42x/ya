#pragma once

#include "RHI/Core/Buffer.h"

#include "GLProc.h"

#include <cstddef>
#include <string>
#include <vector>

namespace ya
{

/// A GL buffer object.
///
/// The RHI's data-access contract (FG-802) is written around a mapped range;
/// GL's map/unmap carries none. So a host-visible buffer keeps a CPU mirror
/// that map() hands out and unmap() uploads in one whole-buffer transfer, while
/// writeData() still uploads its range immediately -- the same visibility a
/// Vulkan write has once its memory is coherent. flush() has nothing to do on
/// coherent memory and says so instead of pretending to be a transfer.
struct OpenGLBuffer final : public IBuffer
{
  public:
    explicit OpenGLBuffer(const BufferCreateInfo& ci);
    ~OpenGLBuffer() override;

    OpenGLBuffer(const OpenGLBuffer&)            = delete;
    OpenGLBuffer& operator=(const OpenGLBuffer&) = delete;

    // IBuffer
    bool               writeData(const void* data, uint32_t size = 0, uint32_t offset = 0) override;
    bool               flush(uint32_t size = 0, uint32_t offset = 0) override;
    void               unmap() override;
    [[nodiscard]] BufferHandle      getHandle() const override;
    [[nodiscard]] uint32_t          getSize() const override { return _size; }
    [[nodiscard]] EBufferUsage      getUsage() const override { return _usage; }
    [[nodiscard]] bool              isHostVisible() const override { return _hostVisible; }
    [[nodiscard]] const std::string& getName() const override { return _name; }

    [[nodiscard]] GLuint glHandle() const { return _handle; }
    /// The target this buffer was created under. A GL buffer object is
    /// target-agnostic; the sink names the binding target for each use.
    [[nodiscard]] GLenum glTarget() const { return _target; }
    [[nodiscard]] bool   isValid() const { return _handle != 0; }

    /// Upload the CPU mirror after a readback wrote into it. A GpuToCpu unmap deliberately
    /// does not upload (the GPU's writes are authoritative), so a copy that produced pixels on
    /// the CPU side must say so explicitly or the next map() downloads the stale buffer back.
    void commitCpuCopy();

  protected:
    void mapInternal(void** ptr) override;

  private:
    void upload(const void* data, uint32_t size, uint32_t offset);
    void download();

    GLuint                _handle    = 0;
    GLenum                _target    = GL_ARRAY_BUFFER;
    uint32_t              _size      = 0;
    EBufferUsage          _usage     = EBufferUsage::None;
    EMemoryUsage          _memory    = EMemoryUsage::Auto;
    EGpuMemoryClass::T    _memoryClass = EGpuMemoryClass::Auto;
    /// True once the census was charged for this buffer; a failed create never charges it.
    bool                  _bTracked  = false;
    bool                  _hostVisible = false;    bool                  _mapped      = false;
    /// CPU side of a host-visible buffer. Sized at creation so map() can hand
    /// out a stable address without reallocating under the caller.
    std::vector<std::byte> _mirror;
    std::string            _name;
};

} // namespace ya
