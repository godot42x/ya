#include "RHI/Core/DescriptorSet.h"
#include "RHI/Render.h"
#if YA_HAVE_VULKAN_BACKEND
#include "RHI/Backend/Vulkan/VulkanDescriptorSet.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#endif
#if YA_HAVE_GL_BACKEND
#include "OpenGL/GLDescriptorSet.h"
#include "OpenGL/GLRender.h"
#endif


namespace ya
{

// Factory method to create descriptor set layout based on render backend
std::shared_ptr<IDescriptorSetLayout> IDescriptorSetLayout::create(IRender* render, const DescriptorSetLayoutDesc& layout)
{
    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
        return makeShared<VulkanDescriptorSetLayout>(static_cast<VulkanRender*>(render), layout);
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
        // GL has no layout object: the declaration is the layout, and the pipeline turns
        // it into the binding points its linked program actually has.
        return makeShared<GLDescriptorSetLayout>(layout);
#endif
    case ERenderAPI::None:
    default:
        YA_CORE_ERROR("Unsupported render API for descriptor set layout creation");
        return nullptr;
    }
}

std::vector<stdptr<IDescriptorSetLayout>> IDescriptorSetLayout::create(IRender* render, std::vector<DescriptorSetLayoutDesc> descriptorSetLayouts)
{
    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
    {
        std::vector<stdptr<IDescriptorSetLayout>> vkLayouts;
        for (const auto& layout : descriptorSetLayouts) {
            vkLayouts.push_back(makeShared<VulkanDescriptorSetLayout>(render->as<VulkanRender>(), layout));
        }
        return vkLayouts;
    }
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
    {
        std::vector<stdptr<IDescriptorSetLayout>> glLayouts;
        glLayouts.reserve(descriptorSetLayouts.size());
        for (const auto& layout : descriptorSetLayouts) {
            glLayouts.push_back(makeShared<GLDescriptorSetLayout>(layout));
        }
        return glLayouts;
    }
#endif
    case ERenderAPI::None:
    default:
        YA_CORE_ERROR("Unsupported render API for descriptor set layout creation");
        UNREACHABLE();
        return {};
    }
}

// Factory method to create descriptor pool based on render backend
std::shared_ptr<IDescriptorPool> IDescriptorPool::create(IRender* render, const DescriptorPoolCreateInfo& ci)
{
    switch (render->getAPI()) {
#if YA_HAVE_VULKAN_BACKEND
    case ERenderAPI::Vulkan:
        return makeShared<VulkanDescriptorPool>(static_cast<VulkanRender*>(render), ci);
#endif
#if YA_HAVE_GL_BACKEND
    case ERenderAPI::OpenGL:
    {
        // A pool only hands out set identities here: the descriptors themselves live in
        // the device's helper, which is the one place that turns them into GL state. The
        // create info's pool sizes are Vulkan's allocation model and have no GL meaning,
        // so they are not consulted -- and not silently pretended to be.
        (void)ci;
        return makeShared<GLDescriptorPool>(*render->as<GLRender>());
    }
#endif
    case ERenderAPI::None:
    default:
        YA_CORE_ERROR("Unsupported render API for descriptor pool creation");
        return nullptr;
    }
}

} // namespace ya
