#pragma once

#include "RHI/Core/Buffer.h"
#include "RHI/Core/Handle.h"
#include "RHI/Core/Sampler.h"
#include "RHI/Core/Texture.h"
#include "RHI/RenderDefines.h"
#include <cstdint>
#include <memory>
#include <vector>



namespace ya
{

// Forward declarations
struct IRender;

// Tag types for different handle kinds
struct ImageViewHandleTag
{};
struct DescriptorSetHandleTag
{};

using ImageViewHandle     = Handle<ImageViewHandleTag>;
using DescriptorSetHandle = Handle<DescriptorSetHandleTag>;

// Buffer info for descriptor updates
struct DescriptorBufferInfo
{
    BufferHandle buffer; // Backend-specific buffer handle (VkBuffer, etc.)
    uint64_t     offset = 0;
    uint64_t     range  = 0;

    DescriptorBufferInfo() = default;
    DescriptorBufferInfo(BufferHandle buf, uint64_t off, uint64_t rng)
        : buffer(buf), offset(off), range(rng) {}
};

// Image info for descriptor updates
struct DescriptorImageInfo
{
    ImageViewHandle imageView; // Backend-specific image view handle
    SamplerHandle   sampler;   // Backend-specific sampler handle
    EImageLayout::T imageLayout = EImageLayout::Undefined;
};

// Descriptor write operation
struct WriteDescriptorSet
{
    DescriptorSetHandle        dstSet; // Backend-specific descriptor set handle
    uint32_t                   dstBinding      = 0;
    uint32_t                   dstArrayElement = 0;
    EPipelineDescriptorType::T descriptorType  = EPipelineDescriptorType::UniformBuffer;
    uint32_t                   descriptorCount = 0;
    // Only one of these should be non-null based on descriptorType
    std::vector<DescriptorBufferInfo> bufferInfos;
    std::vector<DescriptorImageInfo>  imageInfos;

    // For texel buffer views
    // 专门为纹理(texel)缓冲视图设计
    std::vector<void*> texelBufferViews;
};

// Descriptor copy operation (if needed in the future)
struct CopyDescriptorSet
{
    DescriptorSetHandle srcSet;
    uint32_t            srcBinding      = 0;
    uint32_t            srcArrayElement = 0;
    DescriptorSetHandle dstSet;
    uint32_t            dstBinding      = 0;
    uint32_t            dstArrayElement = 0;
    uint32_t            descriptorCount = 1;
};

/**
 * @brief Abstract interface for descriptor set layout
 * Describes the bindings in a descriptor set
 */
struct YA_RHI_API IDescriptorSetLayout
{
  public:
    virtual ~IDescriptorSetLayout() = default;

    IDescriptorSetLayout()                                       = default;
    IDescriptorSetLayout(const IDescriptorSetLayout&)            = delete;
    IDescriptorSetLayout& operator=(const IDescriptorSetLayout&) = delete;
    IDescriptorSetLayout(IDescriptorSetLayout&&)                 = default;
    IDescriptorSetLayout& operator=(IDescriptorSetLayout&&)      = default;

    /**
     * @brief Create a descriptor set layout
     * @param render The render backend
     * @param layout The descriptor set layout description
     * @return Shared pointer to the created descriptor set layout
     */
    static YA_RHI_BACKEND_API std::shared_ptr<IDescriptorSetLayout> create(IRender* render, const DescriptorSetLayoutDesc& layout);

    static YA_RHI_BACKEND_API std::vector<stdptr<IDescriptorSetLayout>> create(IRender* render, std::vector<DescriptorSetLayoutDesc> descriptorSetLayouts);

    /**
     * @brief Get the layout information
     */
    virtual const DescriptorSetLayoutDesc& getLayoutInfo() const = 0;

    /**
     * @brief Get backend-specific handle (implementation should cast to appropriate type)
     */
    virtual void* getHandle() const = 0;

    /**
     * @brief Get typed backend-specific handle
     */
    template <typename T>
    T getHandleAs() const
    {
        // Note: For getHandleAs, T is the handle type (like VkDescriptorSetLayout), not a class
        // So we don't use is_base_of check here
        return static_cast<T>(getHandle());
    }
};

// Forward declaration
struct IRender;

/**
 * @brief Abstract interface for descriptor pool
 * Manages allocation of descriptor sets
 */
struct YA_RHI_API IDescriptorPool
{
  public:
    virtual ~IDescriptorPool() = default;

    IDescriptorPool()                                  = default;
    IDescriptorPool(const IDescriptorPool&)            = delete;
    IDescriptorPool& operator=(const IDescriptorPool&) = delete;
    IDescriptorPool(IDescriptorPool&&)                 = default;
    IDescriptorPool& operator=(IDescriptorPool&&)      = default;

    /**
     * @brief Factory method to create descriptor pool for the current render backend
     * @param render The render interface
     * @param ci Pool creation info
     * @return Shared pointer to the created descriptor pool
     */
    static YA_RHI_BACKEND_API std::shared_ptr<IDescriptorPool> create(IRender* render, const DescriptorPoolCreateInfo& ci);

    /**
     * @brief Allocate N descriptor sets of the same layout
     * @param layout The descriptor set layout
     * @param count Number of sets to allocate
     * @param outSets Output vector of allocated descriptor set handles
     * @return true if allocation succeeded
     */
    virtual bool allocateDescriptorSets(const std::shared_ptr<IDescriptorSetLayout>& layout,
                                        uint32_t                                     count,
                                        std::vector<DescriptorSetHandle>&            outSets) = 0;

    virtual DescriptorSetHandle allocateDescriptorSets(const std::shared_ptr<ya::IDescriptorSetLayout>& layout) = 0;

    /**
     * @brief Reset the descriptor pool
     */
    virtual void resetPool() = 0;

    /**
     * @brief Set debug name for the pool
     */
    virtual void setDebugName(const char* name) = 0;

    /**
     * @brief Get backend-specific handle
     */
    virtual void* getHandle() const = 0;
};

/**
 * @brief Abstract interface for descriptor set operations
 * Provides utilities for updating descriptor sets
 */
struct IDescriptorSetHelper
{
  public:
    virtual ~IDescriptorSetHelper() = default;

    IDescriptorSetHelper()                                       = default;
    IDescriptorSetHelper(const IDescriptorSetHelper&)            = delete;
    IDescriptorSetHelper& operator=(const IDescriptorSetHelper&) = delete;
    IDescriptorSetHelper(IDescriptorSetHelper&&)                 = default;
    IDescriptorSetHelper& operator=(IDescriptorSetHelper&&)      = default;

    /**
     * @brief Update descriptor sets with writes and copies
     * @param writes Vector of write operations
     * @param copies Vector of copy operations
     */
    virtual void updateDescriptorSets(
        const std::vector<WriteDescriptorSet>& writes,
        const std::vector<CopyDescriptorSet>&  copies = {}) = 0;

    /**
     * @brief Helper to generate a buffer write descriptor
     */
    static WriteDescriptorSet genBufferWrite(
        DescriptorSetHandle               dstSet,
        uint32_t                          dstBinding,
        uint32_t                          dstArrayElement,
        EPipelineDescriptorType::T        descriptorType,
        std::vector<DescriptorBufferInfo> bufferInfos)
    {
        WriteDescriptorSet write{
            .dstSet           = dstSet,
            .dstBinding       = dstBinding,
            .dstArrayElement  = dstArrayElement,
            .descriptorType   = descriptorType,
            .descriptorCount  = static_cast<uint32_t>(bufferInfos.size()),
            .bufferInfos      = bufferInfos,
            .imageInfos       = {},
            .texelBufferViews = {},
        };
        return write;
    }

    // not array buffer descriptor write generate
    static WriteDescriptorSet genSingleBufferWrite(
        DescriptorSetHandle        dstSet,
        uint32_t                   dstBinding,
        EPipelineDescriptorType::T descriptorType,
        IBuffer*                   buf)
    {
        return genBufferWrite(dstSet,
                              dstBinding,
                              0,
                              descriptorType,
                              {DescriptorBufferInfo(buf->getHandle(), 0, buf->getSize())});
    }

    static WriteDescriptorSet writeOneUniformBuffer(
        DescriptorSetHandle dstSet,
        uint32_t            dstBinding,
        IBuffer*            buf)
    {
        return genSingleBufferWrite(dstSet, dstBinding, EPipelineDescriptorType::UniformBuffer, buf);
    }
    static WriteDescriptorSet writeOneStorageBuffer(
        DescriptorSetHandle dstSet,
        uint32_t            dstBinding,
        IBuffer*            buf)
    {
        return genSingleBufferWrite(dstSet, dstBinding, EPipelineDescriptorType::StorageBuffer, buf);
    }


    /**
     * @brief Generate a single texture binding descriptor write.
     * @deprecated Prefer constructing DescriptorImageInfo directly from TextureBinding handles.
     */
    static WriteDescriptorSet genSingleTextureBindingWrite(
        DescriptorSetHandle        dstSet,
        uint32_t                   dstBinding,
        EPipelineDescriptorType::T descriptorType,
        const TextureBinding&      tb)
    {
        return genImageWrite(dstSet,
                             dstBinding,
                             0,
                             descriptorType,
                             {DescriptorImageInfo(
                                 tb.getImageViewHandle(),
                                 tb.getSamplerHandle(),
                                 EImageLayout::ShaderReadOnlyOptimal)});
    }

    static WriteDescriptorSet writeOneImage(
        DescriptorSetHandle dstSet,
        uint32_t            dstBinding,
        IImageView*         iv,
        Sampler*            sampler)
    {
        return genImageWrite(dstSet,
                             dstBinding,
                             0,
                             EPipelineDescriptorType::CombinedImageSampler,
                             {DescriptorImageInfo(
                                 iv->getHandle(),
                                 sampler->getHandle(),
                                 EImageLayout::ShaderReadOnlyOptimal)});
    }

    static WriteDescriptorSet writeOneImage(
        DescriptorSetHandle dstSet,
        uint32_t            dstBinding,
        TextureBinding      binding)
    {
        return genImageWrite(dstSet,
                             dstBinding,
                             0,
                             EPipelineDescriptorType::CombinedImageSampler,
                             {DescriptorImageInfo(
                                 binding.getImageViewHandle(),
                                 binding.getSamplerHandle(),
                                 EImageLayout::ShaderReadOnlyOptimal)});
    }

    /**
     * @brief Helper to generate an image write descriptor
     */
    static WriteDescriptorSet genImageWrite(
        DescriptorSetHandle              dstSet,
        uint32_t                         dstBinding,
        uint32_t                         dstArrayElement,
        EPipelineDescriptorType::T       descriptorType,
        std::vector<DescriptorImageInfo> imageInfos)
    {
        WriteDescriptorSet write{
            .dstSet           = dstSet,
            .dstBinding       = dstBinding,
            .dstArrayElement  = dstArrayElement,
            .descriptorType   = descriptorType,
            .descriptorCount  = static_cast<uint32_t>(imageInfos.size()),
            .bufferInfos      = {},
            .imageInfos       = imageInfos,
            .texelBufferViews = {},
        };
        return write;
    }

    /**
     * @brief Helper to generate a texel buffer write descriptor
     */
    static WriteDescriptorSet genTexelBufferWrite(
        DescriptorSetHandle        dstSet,
        uint32_t                   dstBinding,
        uint32_t                   dstArrayElement,
        EPipelineDescriptorType::T descriptorType,
        std::vector<void*>         pTexelBufferView)

    {
        WriteDescriptorSet write{
            .dstSet           = dstSet,
            .dstBinding       = dstBinding,
            .dstArrayElement  = dstArrayElement,
            .descriptorType   = descriptorType,
            .descriptorCount  = static_cast<uint32_t>(pTexelBufferView.size()),
            .bufferInfos      = {},
            .imageInfos       = {},
            .texelBufferViews = pTexelBufferView,

        };
        return write;
    }
};

} // namespace ya
