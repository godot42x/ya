
#pragma once

#include "Core/Base.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Geometry.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "Resource/Core/EngineMeshData.h"

namespace ya
{

// Forward declaration
enum class CoordinateSystem;
struct IRender;

struct YA_RESOURCE_API Mesh
{

    std::string _name;

    std::shared_ptr<IBuffer> _vertexBuffer;
    uint32_t                 _vertexBufferOffset = 0; // leave for feature sub-mesh

    std::shared_ptr<IBuffer> _indexBuffer;
    uint32_t                 _indexBufferOffset = 0;

    std::vector<stdptr<IBuffer>> _optVertexBuffers;
    std::vector<uint32_t>        _optVertexBufferOffsets;

    uint32_t _indexCount  = 0;
    uint32_t _vertexCount = 0;

    AABB boundingBox;

  public:
    static stdptr<Mesh> create(IRender& render, const EngineMeshData& meshData);

    ~Mesh() = default;

    [[nodiscard]] uint32_t getIndexCount() const { return _indexCount; }
    [[nodiscard]] uint32_t getVertexCount() const { return _vertexCount; }
    [[nodiscard]] bool     hasSkinningVertexBuffer() const { return !_optVertexBuffers.empty(); }


    [[nodiscard]] const IBuffer* getVertexBuffer() const { return _vertexBuffer.get(); }
    [[nodiscard]] IBuffer*       getVertexBufferMut() const { return _vertexBuffer.get(); }
    [[nodiscard]] uint32_t       getVertexBufferOffset() const { return _vertexBufferOffset; }
    [[nodiscard]] const IBuffer* getIndexBuffer() const { return _indexBuffer.get(); }
    [[nodiscard]] IBuffer*       getIndexBufferMut() const { return _indexBuffer.get(); }
    [[nodiscard]] uint32_t       getIndexBufferOffset() const { return _indexBufferOffset; }

    void drawStatic(CommandBuffer* cmdBuf) const
    {
        cmdBuf->bindVertexBuffer(0, _vertexBuffer.get(), _vertexBufferOffset);
        cmdBuf->bindIndexBuffer(_indexBuffer.get(), _indexBufferOffset, false); // false = use 32-bit indices
        cmdBuf->drawIndexed(_indexCount, 1, 0, 0, 0);
    }

    void drawSkinned(CommandBuffer* cmdBuf) const
    {
        YA_CORE_ASSERT(!_optVertexBuffers.empty(), "drawSkinned requires a skinning vertex buffer");
        cmdBuf->bindVertexBuffer(0, _vertexBuffer.get(), _vertexBufferOffset);
        cmdBuf->bindVertexBuffer(1, _optVertexBuffers[0].get(), _optVertexBufferOffsets[0]);
        cmdBuf->bindIndexBuffer(_indexBuffer.get(), _indexBufferOffset, false); // false = use 32-bit indices
        cmdBuf->drawIndexed(_indexCount, 1, 0, 0, 0);
    }

    /// Bind the vertex streams only: no index buffer, no draw. A pass that expands one
    /// instance per vertex issues its own vertex count and must not bind an index buffer.
    void bindVertexStreams(CommandBuffer* cmdBuf) const
    {
        cmdBuf->bindVertexBuffer(0, _vertexBuffer.get(), _vertexBufferOffset);
        if (!_optVertexBuffers.empty()) {
            cmdBuf->bindVertexBuffer(1, _optVertexBuffers[0].get(), _optVertexBufferOffsets[0]);
        }
    }

    void draw(CommandBuffer* cmdBuf) const
    {
        if (hasSkinningVertexBuffer()) {
            drawSkinned(cmdBuf);
            return;
        }
        drawStatic(cmdBuf);
    }

    const std::string& getName() const { return _name; }

  private:
    Mesh(IRender& render, const EngineMeshData& meshData);
};

} // namespace ya
