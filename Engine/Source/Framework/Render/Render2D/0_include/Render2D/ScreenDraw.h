#pragma once

#include "Render2D/ScreenDrawList.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/Texture.h"
#include "RHI/IndexedTextureSampling.h"
#include "RHI/RenderDefines.h"

#include <array>
#include <memory>
#include <vector>

namespace ya
{

struct IRender;
class CommandBuffer;

/// Draw-time diagnostics. Set before recording; not part of a list.
struct ScreenDrawDiagnostics
{
    ECullMode::T screenCullMode       = ECullMode::None;
    bool         bLogSessionLifecycle = false;
    bool         bLogClipStack        = false;
    bool         bLogFlushBatches     = false;
    uint32_t     maxClipLogsPerFrame  = 16;
    uint32_t     maxFlushLogsPerFrame = 16;
    /// Run the no-base-vertex-draw index strategy on a device that has the
    /// capability, so the fallback is testable (and pixel-comparable) on the
    /// hardware we have. It changes how indices are written, not what the
    /// device is believed to support.
    bool         bForceIndexRebase    = false;
};

[[nodiscard]] YA_RENDER_2D_API ScreenDrawDiagnostics& screenDrawDiagnostics();

/// What one screen record draws into. The pipeline for `colorFormat` must
/// already have been prepared on the recorder. No camera: a screen list does
/// not have one.
struct ScreenDrawTarget
{
    CommandBuffer* cmd         = nullptr;
    uint32_t        width       = 0;
    uint32_t        height      = 0;
    EFormat::T      colorFormat = EFormat::Undefined;
};

/// Shader, layouts, static index buffer, and the PSO cache for one IRender.
/// Keyed by (color format, depth format). Owned by whoever creates the device:
/// `GUIAppHost` for a GUI app, `RenderRuntime` for `ya::App`.
struct YA_RENDER_2D_API ScreenDrawPipelines
{
    ScreenDrawPipelines() = default;
    ScreenDrawPipelines(const ScreenDrawPipelines&) = delete;
    ScreenDrawPipelines& operator=(const ScreenDrawPipelines&) = delete;
    ScreenDrawPipelines(ScreenDrawPipelines&&) = default;
    ScreenDrawPipelines& operator=(ScreenDrawPipelines&&) = default;

    static constexpr size_t   MaxVertexCount = 10000;
    /// A batch is a triangle list. Three indices per vertex covers a fan and
    /// a feathered stroke; quads use fewer.
    static constexpr size_t   MaxIndexCount  = MaxVertexCount * 3;
    static constexpr uint32_t kFrameFlushSlots = 4;

    void init(IRender* render, EScreenIndexStrategy strategy = EScreenIndexStrategy::DeviceDefault);
    void destroy();

    /// Lazily create the PSO for this attachment pair. Must not run while a
    /// command buffer is being recorded.
    [[nodiscard]] IGraphicsPipeline* prepare(EFormat::T colorFormat, EFormat::T depthFormat);

    [[nodiscard]] IRender* render() const { return _render; }
    /// The device fact every batch's index addressing depends on, read once at init. A recorder
    /// asks this instead of the capabilities every frame: the device cannot change under a live
    /// pipeline, and a per-record query is where a second opinion about it creeps in.
    [[nodiscard]] bool deviceBaseVertexDraw() const { return _bDeviceBaseVertexDraw; }
    [[nodiscard]] EScreenIndexStrategy indexStrategy() const { return _indexStrategy; }
    /// Whether a batch keeps batch-local indices: the caller's preference AND what the device can
    /// do. DeviceDefault on a device without base-vertex draws is not a refusal; it is the fold.
    [[nodiscard]] bool bBatchLocalIndices() const
    {
        return _indexStrategy == EScreenIndexStrategy::DeviceDefault && _bDeviceBaseVertexDraw;
    }
    [[nodiscard]] IPipelineLayout* layout() const { return _pipelineLayout.get(); }
    [[nodiscard]] IDescriptorSetLayout* frameLayout() const { return _frameUboDSL.get(); }
    [[nodiscard]] IDescriptorSetLayout* resourceLayout() const { return _resourceDSL.get(); }
    /// The texture table's capacity and encoding, chosen once at init from the
    /// device's indexed-texture budget. The descriptor set, the shader's
    /// generated capacity and every batch's slot plan read this one number.
    [[nodiscard]] uint32_t textureSetSize() const { return _tableLayout.capacity; }

    IRender*             _render = nullptr;
    bool                 _bDeviceBaseVertexDraw = false;
    EScreenIndexStrategy _indexStrategy = EScreenIndexStrategy::DeviceDefault;
    indexed_texture::TableLayout _tableLayout;

    std::shared_ptr<IDescriptorSetLayout> _frameUboDSL;
    std::shared_ptr<IDescriptorSetLayout> _resourceDSL;
    std::shared_ptr<IPipelineLayout>      _pipelineLayout;

    struct Variant
    {
        EFormat::T                         color = EFormat::Undefined;
        EFormat::T                         depth = EFormat::Undefined;
        std::shared_ptr<IGraphicsPipeline> pipeline;
    };
    std::vector<Variant> _variants;
};

/// Upload rings, frame UBO, and descriptor sets for one draw target. Replaces
/// a pass slot: two targets that record into the same command buffer each
/// hold a recorder.
struct YA_RENDER_2D_API ScreenDrawRecorder
{
    ScreenDrawRecorder() = default;
    ScreenDrawRecorder(const ScreenDrawRecorder&) = delete;
    ScreenDrawRecorder& operator=(const ScreenDrawRecorder&) = delete;
    ScreenDrawRecorder(ScreenDrawRecorder&&) = default;
    ScreenDrawRecorder& operator=(ScreenDrawRecorder&&) = default;

    static constexpr uint32_t kResourceDescriptorSets = 64;

    struct FrameUBO
    {
        glm::mat4 viewProj = glm::mat4(1.0f);
        glm::mat4 view     = glm::mat4(1.0f);
    };

    void init(ScreenDrawPipelines& pipelines);
    void destroy();

    /// Select the already-cached PSO for this target. Same rule as
    /// `ScreenDrawPipelines::prepare`: not during command recording.
    void prepare(EFormat::T colorFormat, EFormat::T depthFormat);

    [[nodiscard]] ScreenDrawFrameStats record(ScreenDrawList& list, const ScreenDrawTarget& target);

  private:
    struct Flight
    {
        DescriptorSetHandle              frameUboDS{};
        std::shared_ptr<IBuffer>         frameUBOBuffer{};
        std::vector<DescriptorSetHandle> resourceDSPool{};
        uint32_t                         nextResourceDS = 0;
        DescriptorSetHandle              activeResourceDS{};
        std::shared_ptr<IBuffer>         vertexBuffer{};
        ScreenVertex*                    vertexPtrHead = nullptr;
        std::shared_ptr<IBuffer>         indexBuffer{};
        uint32_t*                        indexPtrHead = nullptr;
    };

    void ensureResources();
    void begin(const Extent2D& extent, uint32_t flightSlot);
    void flush(CommandBuffer*  cmdBuf,
               uint32_t         width,
               uint32_t         height,
               bool             bClipped,
               const Rect2D&    clip,
               const ScreenBatchIndexBase& indexBase,
               ScreenDrawFrameStats*       stats);
    void updateResources(DescriptorSetHandle dsHandle);
    [[nodiscard]] DescriptorSetHandle acquireResourceDS(Flight& flight);
    [[nodiscard]] Flight& activeFlight() { return _flights[_activeFlightIndex]; }

    ScreenDrawPipelines* _pipelines = nullptr;
    IRender*             _render    = nullptr;
    IGraphicsPipeline*   _pipeline  = nullptr;
    EFormat::T           _colorFormat = EFormat::Undefined;
    EFormat::T           _depthFormat = EFormat::Undefined;

    std::shared_ptr<IDescriptorPool> _descriptorPool;
    std::array<Flight, MAX_FLIGHTS_IN_FLIGHT> _flights{};
    uint32_t _activeFlightIndex = 0;

    glm::mat4     _screenOrthoProj = glm::mat4(1.0f);
    ScreenVertex* _vertexPtr        = nullptr;
    ScreenVertex* _vertexPtrHead    = nullptr;
    uint32_t*     _indexPtr         = nullptr;
    uint32_t      _vertexCount      = 0;
    uint32_t      _indexCount       = 0;
    uint32_t      _batchStartVertex = 0;
    uint32_t      _batchStartIndex  = 0;
    uint64_t      _resourceVersion = 0;
    uint64_t      _uploadedResourceVersion = 0;
    bool          _frameUboUploaded = false;
    std::vector<TextureBinding> _textureBindings;
};

} // namespace ya
