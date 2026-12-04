#include "OpenGLBuffer.h"

#include "GLErrorCheckpoint.h"
#include "GLMemoryLedger.h"

#include "Core/Log.h"

#include <cstring>

namespace ya
{

namespace
{

GLenum glTargetOf(EBufferUsage usage)
{
    if (static_cast<uint32_t>(usage & EBufferUsage::IndexBuffer)) {
        return GL_ELEMENT_ARRAY_BUFFER;
    }
    if (static_cast<uint32_t>(usage & EBufferUsage::UniformBuffer)) {
        return GL_UNIFORM_BUFFER;
    }
    if (static_cast<uint32_t>(usage & EBufferUsage::StorageBuffer)) {
        return GL_SHADER_STORAGE_BUFFER;
    }
    if (static_cast<uint32_t>(usage & EBufferUsage::IndirectBuffer)) {
        return GL_DRAW_INDIRECT_BUFFER;
    }
    return GL_ARRAY_BUFFER;
}

GLenum glUsageOf(EMemoryUsage memoryUsage)
{
    switch (memoryUsage) {
    case EMemoryUsage::GpuOnly:
        return GL_STATIC_DRAW;
    case EMemoryUsage::CpuToGpu:
        return GL_DYNAMIC_DRAW;
    case EMemoryUsage::GpuToCpu:
        return GL_STREAM_READ;
    case EMemoryUsage::Auto:
        break;
    }
    return GL_STATIC_DRAW;
}

} // namespace

OpenGLBuffer::OpenGLBuffer(const BufferCreateInfo& ci)
    : _target(glTargetOf(ci.usage))
    , _size(ci.size)
    , _usage(ci.usage)
    , _memory(ci.memoryUsage)
    , _hostVisible(ci.memoryUsage == EMemoryUsage::CpuToGpu || ci.memoryUsage == EMemoryUsage::GpuToCpu)
    , _name(ci.label)
{
    // Reported before the drain below, not swallowed by it: a buffer that starts by
    // clearing the queue is exactly where a pending error goes to lose its origin.
    YA_GL_PROBE("OpenGLBuffer.pending");
    while (glGetError() != GL_NO_ERROR) {
    }

    glGenBuffers(1, &_handle);
    if (_handle == 0) {
        YA_CORE_ERROR("OpenGLBuffer: glGenBuffers failed for '{}'", _name);
        return;
    }

    glBindBuffer(_target, _handle);
    glBufferData(_target, static_cast<GLsizeiptr>(_size), ci.data.has_value() ? ci.data.value() : nullptr,
                 glUsageOf(ci.memoryUsage));
    glBindBuffer(_target, 0);

    if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
        YA_CORE_ERROR("OpenGLBuffer: '{}' ({} bytes) failed with GL error 0x{:x}", _name, _size, error);
        glDeleteBuffers(1, &_handle);
        _handle = 0;
        return;
    }

    if (_hostVisible) {
        _mirror.resize(_size);
        if (ci.data.has_value() && _size != 0) {
            std::memcpy(_mirror.data(), ci.data.value(), _size);
        }
    }

    _memoryClass = ci.memoryClass;
    gl::GLMemoryLedger::get().addBuffer(_memoryClass, ci.memoryUsage, _size);
    _bTracked = true;

    YA_GL_PROBE("OpenGLBuffer.create");

    YA_CORE_TRACE("OpenGLBuffer: '{}' {} bytes target=0x{:x} hostVisible={}", _name, _size, _target,
                  _hostVisible);
}

OpenGLBuffer::~OpenGLBuffer()
{
    if (_bTracked) {
        gl::GLMemoryLedger::get().releaseBuffer(_memoryClass, _memory, _size);
        _bTracked = false;
    }
    if (_handle != 0) {
        glDeleteBuffers(1, &_handle);
    }
    _handle = 0;
}

bool OpenGLBuffer::writeData(const void* data, uint32_t size, uint32_t offset)
{
    if (data == nullptr) {
        YA_CORE_ERROR("OpenGLBuffer::writeData('{}'): data is null", _name);
        return false;
    }
    if (!_hostVisible) {
        YA_CORE_ERROR("OpenGLBuffer::writeData('{}'): buffer is not host visible", _name);
        return false;
    }
    if (size == 0 && offset != 0) {
        YA_CORE_ERROR("OpenGLBuffer::writeData('{}'): size==0 requires offset==0", _name);
        return false;
    }
    const uint32_t writeSize = size == 0 ? _size : size;
    if (static_cast<uint64_t>(offset) + writeSize > _size) {
        YA_CORE_ERROR("OpenGLBuffer::writeData('{}'): range [{}, {}) exceeds size {}", _name, offset,
                      static_cast<uint64_t>(offset) + writeSize, _size);
        return false;
    }

    if (writeSize != 0) {
        std::memcpy(_mirror.data() + offset, data, writeSize);
        upload(data, writeSize, offset);
    }
    return true;
}

bool OpenGLBuffer::flush(uint32_t size, uint32_t offset)
{
    if (!_hostVisible) {
        YA_CORE_ERROR("OpenGLBuffer::flush('{}'): buffer is not host visible", _name);
        return false;
    }
    // Coherent memory: the upload already happened. Say "nothing to flush"
    // rather than launching a second transfer with Vulkan's non-coherent
    // meaning.
    if (size == 0 && offset != 0) {
        YA_CORE_ERROR("OpenGLBuffer::flush('{}'): size==0 requires offset==0", _name);
        return false;
    }
    if (static_cast<uint64_t>(offset) + (size == 0 ? _size : size) > _size) {
        YA_CORE_ERROR("OpenGLBuffer::flush('{}'): range exceeds size {}", _name, _size);
        return false;
    }
    // GL's map() is the CPU mirror, not a persistent device mapping: callers
    // that write between map() and flush() have changed the mirror only. A
    // coherent-memory no-op here would leave those writes off the device --
    // exactly what the per-frame screen/world draw rings do.
    if (_mapped && _memory != EMemoryUsage::GpuToCpu && !_mirror.empty()) {
        const uint32_t flushSize = size == 0 ? _size : size;
        if (flushSize != 0) {
            upload(_mirror.data() + offset, flushSize, offset);
        }
    }
    return true;
}

void OpenGLBuffer::mapInternal(void** ptr)
{
    if (!_hostVisible) {
        YA_CORE_ERROR("OpenGLBuffer::map('{}'): buffer is not host visible", _name);
        *ptr = nullptr;
        return;
    }
    if (_mapped) {
        YA_CORE_ERROR("OpenGLBuffer::map('{}'): buffer is already mapped", _name);
        *ptr = nullptr;
        return;
    }

    if (_memory == EMemoryUsage::GpuToCpu) {
        // Readback: the GPU's writes are what the caller wants to see.
        download();
    }
    _mapped = true;
    *ptr    = _mirror.empty() ? nullptr : _mirror.data();
}

void OpenGLBuffer::unmap()
{
    if (!_mapped) {
        return;
    }
    if (_memory != EMemoryUsage::GpuToCpu && !_mirror.empty()) {
        // The RHI's map carries no range, so the whole buffer is the unit of
        // transfer. Stated here because it is the difference between a
        // 2.7 MB streamed vertex buffer and a 40-byte uniform.
        upload(_mirror.data(), static_cast<uint32_t>(_mirror.size()), 0);
    }
    _mapped = false;
}

void OpenGLBuffer::commitCpuCopy()
{
    if (_mapped || _mirror.empty()) {
        return;
    }
    upload(_mirror.data(), static_cast<uint32_t>(_mirror.size()), 0);
}

BufferHandle OpenGLBuffer::getHandle() const
{
    return BufferHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(_handle)));
}

void OpenGLBuffer::upload(const void* data, uint32_t size, uint32_t offset)
{
    glBindBuffer(_target, _handle);
    glBufferSubData(_target, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), data);
    glBindBuffer(_target, 0);
}

void OpenGLBuffer::download()
{
    if (_size == 0) {
        return;
    }
    glBindBuffer(_target, _handle);
    glGetBufferSubData(_target, 0, static_cast<GLsizeiptr>(_size), _mirror.data());
    glBindBuffer(_target, 0);
}

} // namespace ya
