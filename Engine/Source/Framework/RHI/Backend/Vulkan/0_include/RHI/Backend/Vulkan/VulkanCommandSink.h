#pragma once
#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ResourceStateTracker.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"

#include <vulkan/vulkan.h>

namespace ya
{

struct VulkanRender;
struct VulkanQueue;

/**
 * @brief Vulkan's command sink: replays a recorded CommandStream into a native command buffer.
 *
 * This is the whole backend command surface. The apply* methods are what replayCommands calls, in
 * record order, once per flush; the execute* methods below them are the native bodies the old
 * virtual command buffer called directly. Nothing here is reachable per command from outside -- the
 * facade owns the recording and the sink only sees a completed stream.
 */
class YA_RHI_BACKEND_API VulkanCommandSink final : public ICommandSink
{
  public:
    VulkanCommandSink(VulkanRender* render, VkCommandBuffer commandBuffer)
        : _render(render), _commandBuffer(commandBuffer)
    {
    }
    ~VulkanCommandSink() override = default;

    VulkanCommandSink(const VulkanCommandSink&)            = delete;
    VulkanCommandSink& operator=(const VulkanCommandSink&) = delete;
    VulkanCommandSink(VulkanCommandSink&&)                 = delete;
    VulkanCommandSink& operator=(VulkanCommandSink&&)      = delete;

    // --- ICommandSink -------------------------------------------------------------------
    void                execute(const CommandStream& stream) override;
    void                flush() override {}
    CommandBufferHandle getHandle() const override { return CommandBufferHandle(_commandBuffer); }
    bool                begin(bool oneTimeSubmit) override;
    bool                end() override;
    void                reset() override;
    bool                generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout,
                                       EImageLayout::T finalLayout, EMipGenerationMode mode) override;

    VkCommandBuffer getVkHandle() const { return _commandBuffer; }

    // --- replay targets (called by replayCommands, in record order) ---------------------
    void applyBindPipeline(IGraphicsPipeline* pipeline);
    void applyBindComputePipeline(IComputePipeline* pipeline);
    void applyBindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset);
    void applyBindIndexBuffer(IBuffer* buffer, uint64_t offset, bool use16BitIndices);
    void applyDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
    void applyDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                          uint32_t firstInstance);
    void applyDrawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void applyDrawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void applyDrawIndexedIndirectCount(const CommandIndirectCount& info);
    void applySetViewport(float x, float y, float width, float height, float minDepth, float maxDepth);
    void applySetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
    void applySetCullMode(ECullMode::T cullMode);
    void applySetPolygonMode(EPolygonMode::T polygonMode);
    void applySetDepthBias(float constantFactor, float clamp, float slopeFactor);
    void applyPushConstants(IPipelineLayout* pipelineLayout, EShaderStage::T stages, uint32_t offset, uint32_t size,
                            const void* data);
    void applyDebugBeginLabel(const char* labelName, const float* colorRGBA);
    void applyDebugEndLabel();
    void applyBeginRendering(const RenderingInfo& info);
    void applyEndRendering(const RenderingInfo& info);
    void applyBeginGpuPass(const char* passName);
    void applyEndGpuPass();
    void applyBindDescriptorSets(const CommandDescriptorBinding& binding);
    void applyDispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);
    void applyDispatchIndirect(IBuffer* buffer, uint64_t offset);
    void applyCopyBuffer(const CommandBufferCopy& info);
    void applyCopyImage(const CommandImageCopy& info);
    void applyCopyBufferToImage(const CommandBufferImageCopy& info);
    void applyCopyImageToBuffer(const CommandImageBufferCopy& info);
    void applyTransitionImageLayout(const CommandImageTransition& info);
    void applyFillBuffer(const CommandFillBuffer& info);
    void applyBufferMemoryBarrier(const CommandBufferBarrier& info);
    void applyUnsupported(const Command& command);

  private:
    void executeBindPipeline(IGraphicsPipeline* pipeline);
    void executeBindComputePipeline(IComputePipeline* pipeline);
    void executeBindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset);
    void executeBindIndexBuffer(IBuffer* buffer, uint64_t offset, bool use16BitIndices);
    void executeDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
    void executeDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                            uint32_t firstInstance);
    void executeDrawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void executeDrawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void executeDrawIndexedIndirectCount(IBuffer* drawBuffer, uint64_t drawOffset, IBuffer* countBuffer,
                                         uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride);
    void executeFillBuffer(IBuffer* buffer, uint64_t offset, uint64_t size, uint32_t value);
    void executeDispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);
    void executeDispatchIndirect(IBuffer* buffer, uint64_t offset);
    void executeBufferMemoryBarrier(IBuffer* buffer, EPipelineStage::T srcStage, EPipelineStage::T dstStage,
                                    EResourceAccess::T srcAccess, EResourceAccess::T dstAccess, uint64_t offset,
                                    uint64_t size);
    void executeSetViewport(float x, float y, float width, float height, float minDepth, float maxDepth);
    void executeSetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
    void executeSetCullMode(ECullMode::T cullMode);
    void executeSetPolygonMode(EPolygonMode::T polygonMode);
    void executeSetDepthBias(float constantFactor, float clamp, float slopeFactor);

    // === Rendering helpers ===
    void beginDynamicRenderingFromManualImages(const RenderingInfo& info);

    VkRenderingAttachmentInfo* buildDepthAttachmentInfo(const RenderAttachment*    attachment,
                                                        VkRenderingAttachmentInfo& outDepthAttach);

    void executeDynamicRendering(std::vector<VkRenderingAttachmentInfo>& colorAttachments,
                                 VkRenderingAttachmentInfo* pDepthAttach, VkRenderingAttachmentInfo* pStencilAttach,
                                 const VkRect2D& renderArea, uint32_t layerCount = 1);

    void executeEndRendering(const RenderingInfo& info);

    void executeBindDescriptorSets(IPipelineLayout* pipelineLayout, uint32_t firstSet,
                                   const std::vector<DescriptorSetHandle>& descriptorSets,
                                   const std::vector<uint32_t>&            dynamicOffsets,
                                   VkPipelineBindPoint                     bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS);
    void executePushConstants(IPipelineLayout* pipelineLayout, EShaderStage::T stages, uint32_t offset, uint32_t size,
                              const void* data);
    void executeCopyBuffer(IBuffer* src, IBuffer* dst, uint64_t size, uint64_t srcOffset, uint64_t dstOffset);
    void executeCopyBufferToImage(IBuffer* srcBuffer, IImage* dstImage, EImageLayout::T dstImageLayout,
                                  const std::vector<BufferImageCopy>& regions);
    void executeCopyImageToBuffer(IImage* srcImage, EImageLayout::T srcImageLayout, IBuffer* dstBuffer,
                                  const std::vector<BufferImageCopy>& regions);
    void executeCopyImage(IImage* srcImage, EImageLayout::T srcImageLayout, IImage* dstImage,
                          EImageLayout::T dstImageLayout, const std::vector<ImageCopy>& regions);
    void executeTransitionImageLayout(IImage* image, EImageLayout::T oldLayout, EImageLayout::T newLayout,
                                      const ImageSubresourceRange* subresourceRange);
    void validateTrackedOldLayout(IImage* image, EImageLayout::T oldLayout,
                                  const ImageSubresourceRange* subresourceRange);
    void executeTrackedTransition(IImage* image, EImageLayout::T newLayout,
                                  const ImageSubresourceRange* subresourceRange = nullptr);
    /// The immediate form: emits the transition and records the resulting layout in the tracker. Used
    /// by replay (explicit and auto), and by generateMipmaps, which reads a base level an earlier
    /// upload left behind and therefore must not go back through the recorder.
    void issueTransitionImageLayout(IImage* image, EImageLayout::T oldLayout, EImageLayout::T newLayout,
                                    const ImageSubresourceRange* subresourceRange);

    VulkanRender*        _render            = nullptr;
    VkCommandBuffer      _commandBuffer     = VK_NULL_HANDLE;
    uint32_t             _debugLabelDepth   = 0;
    ResourceStateTracker _resourceStateTracker;
    /// Query-pair base of the currently open pass-timing bracket, or VulkanRender::kInvalidPassQueryIndex.
    uint32_t          _openPassQueryBase    = ~0u;
    ERenderingMode::T _currentRenderingMode = ERenderingMode::None;

    static PFN_vkCmdBeginRenderingKHR       s_vkCmdBeginRenderingKHR;
    static PFN_vkCmdEndRenderingKHR         s_vkCmdEndRenderingKHR;
    static PFN_vkCmdSetPolygonModeEXT       s_vkCmdSetPolygonModeEXT;
    static PFN_vkCmdBeginDebugUtilsLabelEXT s_vkCmdBeginDebugUtilsLabelEXT;
    static PFN_vkCmdEndDebugUtilsLabelEXT   s_vkCmdEndDebugUtilsLabelEXT;

    friend struct VulkanRender;
};

struct YA_RHI_BACKEND_API VulkanCommandPool : disable_copy
{
    VkCommandPool _handle = VK_NULL_HANDLE;

    VulkanRender* _render = nullptr;
    VulkanQueue*  _queue  = nullptr;

    VulkanCommandPool(VulkanRender* render, VulkanQueue* queue, VkCommandPoolCreateFlags flags = 0);

    bool allocateCommandBuffer(VkCommandBufferLevel level, VkCommandBuffer& outCommandBuffer);

    void cleanup();

    static void begin(VkCommandBuffer commandBuffer, VkCommandBufferUsageFlags flags = 0)
    {
        VkCommandBufferBeginInfo beginInfo{
            .sType            = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .pNext            = nullptr,
            .flags            = flags,
            .pInheritanceInfo = nullptr,
        };
        VK_CALL(vkBeginCommandBuffer(commandBuffer, &beginInfo));
    }

    static void end(VkCommandBuffer commandBuffer)
    {
        VK_CALL(vkEndCommandBuffer(commandBuffer));
    }
};

} // namespace ya
