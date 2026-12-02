#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vulkan/vulkan.h>

#include "Core/Base.h"
#include "Core/FName.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Render.h"
#include "RHI/RenderDefines.h"
#include "RHI/Shader.h"



// Texture management (shared across all pipelines)


namespace ya
{
class CommandBuffer;
struct VulkanRender;
struct VulkanRenderPass;

struct YA_RHI_BACKEND_API VulkanPipelineLayout : public IPipelineLayout
{
    std::string        _label;
    VulkanRender*      _render         = nullptr;
    ::VkPipelineLayout _pipelineLayout = VK_NULL_HANDLE;
    // std::vector<::VkDescriptorSetLayout> _descriptorSetLayouts = {};

    // ya::PipelineDesc _ci;

    VulkanPipelineLayout(VulkanRender* render, std::string label = std::string("None"))
        : _label(std::move(label)), _render(render) {}

    ~VulkanPipelineLayout() override { cleanup(); }

    VulkanPipelineLayout(const VulkanPipelineLayout&)            = delete;
    VulkanPipelineLayout& operator=(const VulkanPipelineLayout&) = delete;
    VulkanPipelineLayout(VulkanPipelineLayout&&)                 = default;
    VulkanPipelineLayout& operator=(VulkanPipelineLayout&&)      = default;

    void create(const std::vector<PushConstantRange>             pushConstants,
                const std::vector<stdptr<IDescriptorSetLayout>>& layouts);

    // IPipelineLayout interface
    void*              getHandle() const override { return (void*)(uintptr_t)_pipelineLayout; }
    const std::string& getLabel() const override { return _label; }

    ::VkPipelineLayout getVkHandle() const { return _pipelineLayout; }

    void cleanup();

    // ya::PipelineDesc getCI() const { return _ci; }
};



struct YA_RHI_BACKEND_API VulkanPipeline : public ya::IGraphicsPipeline
{
  public:
    FName _name;

    VkPipeline       _pipeline       = VK_NULL_HANDLE;
    VkDescriptorPool _descriptorPool = VK_NULL_HANDLE;

  private:
    ya::GraphicsPipelineCreateInfo _ci;
    bool                           _forceShaderReload = false;
    std::string                    _guiNodeLabel;

    VulkanRender*         _render         = nullptr;
    VulkanPipelineLayout* _pipelineLayout = nullptr;

    // Shader-derived resources (auto-created when ShaderDesc::reflection enables them)
    std::shared_ptr<IPipelineLayout>                   _derivedPipelineLayout;
    std::vector<std::shared_ptr<IDescriptorSetLayout>> _derivedDSLs;

  public:
    VulkanPipeline(VulkanRender* render)
    {
        _render = render;
        queryPhysicalDeviceLimits(); // maxTextureSlots
    }

    ~VulkanPipeline() override { cleanup(); }

    VulkanPipeline(const VulkanPipeline&)            = delete;
    VulkanPipeline& operator=(const VulkanPipeline&) = delete;
    VulkanPipeline(VulkanPipeline&&)                 = default;
    VulkanPipeline& operator=(VulkanPipeline&&)      = default;

    void cleanup();

    // IGraphicsPipeline interface
    bool recreate(const GraphicsPipelineCreateInfo& ci) override;
    void bind(CommandBufferHandle commandBuffer) override
    {
        YA_CORE_ASSERT(commandBuffer, "Invalid command buffer handle");
        vkCmdBindPipeline(commandBuffer.as<VkCommandBuffer>(),
                          VK_PIPELINE_BIND_POINT_GRAPHICS,
                          _pipeline);
    }
    void*              getHandle() const override { return (void*)(uintptr_t)_pipeline; }
    const std::string& getName() const override
    {
        // YA_PER_IMAGE_STATIC: a per-image name cache; sharing it would need a lock
        static std::string name_cache;
      name_cache = _name.toString();
        return name_cache;
    }
    const GraphicsPipelineCreateInfo& getDesc() const override { return _ci; }

    // Vulkan-specific methods
    void bindVk(VkCommandBuffer commandBuffer)
    {
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, _pipeline);
    }
    void bindVk(VkCommandBuffer commandBuffer, VkPipelineBindPoint bindPoint)
    {
        vkCmdBindPipeline(commandBuffer, bindPoint, _pipeline);
    }

    // 修改描述后仅标记 dirty，下一帧 beginFrame 重建 pipeline
    void updateDesc(GraphicsPipelineCreateInfo ci) override;
    void beginFrame() override;
    void            setSampleCount(ESampleCount::T sampleCount) override;
    ESampleCount::T getSampleCount() const override { return _ci.multisampleState.sampleCount; }
    void            setCullMode(ECullMode::T cullMode) override;
    ECullMode::T    getCullMode() const override { return _ci.rasterizationState.cullMode; }
    void            setPolygonMode(EPolygonMode::T polygonMode) override;
    EPolygonMode::T getPolygonMode() const override { return _ci.rasterizationState.polygonMode; }

    void          setDepthBiasEnable(bool enable) override;
    void          setDepthBias(float constantFactor, float clamp, float slopeFactor) override;
    void          setDepthCompareOp(ECompareOp::T op) override;
    ECompareOp::T getDepthCompareOp() const override { return _ci.depthStencilState.depthCompareOp; }



    VkPipeline getVkHandle() const { return _pipeline; }

    /// Get the auto-derived pipeline layout (valid when ShaderDesc::reflection enables layout reflection)
    const std::shared_ptr<IPipelineLayout>& getDerivedPipelineLayout() const { return _derivedPipelineLayout; }

    /// Get the auto-derived descriptor set layouts (valid when ShaderDesc::reflection enables layout reflection)
    const std::vector<std::shared_ptr<IDescriptorSetLayout>>& getDerivedDSLs() const { return _derivedDSLs; }

  private:
    // Pipeline creation helpers
    bool createPipelineInternal();
    [[nodiscard]] std::string buildGuiNodeLabel() const;

    void queryPhysicalDeviceLimits();

  public:
    static VkShaderModule createShaderModule(VkDevice device, const std::vector<uint32_t>& spv_binary);
};

struct YA_RHI_BACKEND_API VulkanMeshPipeline : public ya::IMeshPipeline
{
    VkPipeline    _pipeline = VK_NULL_HANDLE;
    VulkanRender* _render   = nullptr;
    std::string   _name;

    explicit VulkanMeshPipeline(VulkanRender* render)
        : _render(render) {}

    ~VulkanMeshPipeline() override { cleanup(); }

    VulkanMeshPipeline(const VulkanMeshPipeline&)            = delete;
    VulkanMeshPipeline& operator=(const VulkanMeshPipeline&) = delete;
    VulkanMeshPipeline(VulkanMeshPipeline&&)                 = default;
    VulkanMeshPipeline& operator=(VulkanMeshPipeline&&)      = default;

    bool recreate(const MeshPipelineCreateInfo& ci) override;
    void* getHandle() const override { return (void*)(uintptr_t)_pipeline; }
    const std::string& getName() const override { return _name; }
    VkPipeline getVkHandle() const { return _pipeline; }

  private:
    MeshPipelineCreateInfo _ci;
    void cleanup();
};

struct YA_RHI_BACKEND_API VulkanComputePipeline : public ya::IComputePipeline
{
    VkPipeline            _pipeline       = VK_NULL_HANDLE;
    VulkanRender*         _render         = nullptr;
    VulkanPipelineLayout* _pipelineLayout = nullptr;

    // Shader-derived resources (auto-created when ShaderDesc::reflection enables them)
    std::shared_ptr<IPipelineLayout>                   _derivedPipelineLayout;
    std::vector<std::shared_ptr<IDescriptorSetLayout>> _derivedDSLs;

    std::string _name;

  public:
    VulkanComputePipeline(VulkanRender* render)
        : _render(render) {}

    ~VulkanComputePipeline() override { cleanup(); }

    VulkanComputePipeline(const VulkanComputePipeline&)            = delete;
    VulkanComputePipeline& operator=(const VulkanComputePipeline&) = delete;
    VulkanComputePipeline(VulkanComputePipeline&&)                 = default;
    VulkanComputePipeline& operator=(VulkanComputePipeline&&)      = default;

    void cleanup();

    // IComputePipeline interface
    bool               recreate(const ComputePipelineCreateInfo& ci) override;
    void*              getHandle() const override { return (void*)(uintptr_t)_pipeline; }
    const std::string& getName() const override { return _name; }

    VkPipeline getVkHandle() const { return _pipeline; }

    const std::shared_ptr<IPipelineLayout>&                   getDerivedPipelineLayout() const { return _derivedPipelineLayout; }
    const std::vector<std::shared_ptr<IDescriptorSetLayout>>& getDerivedDSLs() const { return _derivedDSLs; }

  private:
    ComputePipelineCreateInfo _ci;
    bool                      createPipelineInternal();
};

} // namespace ya
