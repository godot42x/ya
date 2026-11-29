#pragma once

#include "RHI/RenderDefines.h"

#include <optional>
#include <string>
#include <vector>

namespace ya
{

struct IRenderPass;

/**
 * @brief Declaration of a render target: its attachments, extent and pass binding.
 *
 * A render target is a use of images, not a resource: this spec holds no handles and has no
 * lifetime of its own. The attachments are ImageResource identities; the backend framebuffer is
 * a cache keyed by them.
 */
struct RenderTargetSpec
{
    std::string       label                         = "RenderTarget";
    ERenderingMode::T renderingMode                 = ERenderingMode::DynamicRendering;
    bool              bSwapChainTarget              = false; // If true, use swapchain images instead of creating our own
    int32_t           swapChianColorAttachmentIndex = 0;

    Extent2D extent           = {.width = 800, .height = 600};
    uint32_t frameBufferCount = 1; // for custom render targets
    uint32_t layerCount       = 1; // for array textures or cubemaps

    struct AttachmentSpec
    {
        std::vector<AttachmentDescription>   colorAttach   = {}; // Support multiple color attachments
        std::optional<AttachmentDescription> depthAttach   = {}; // Undefined = no depth
        std::optional<AttachmentDescription> resolveAttach = {}; // Optional resolve attachment
    };

    struct RenderPassSpec
    {
        IRenderPass* renderPass = nullptr;
        uint32_t     index      = 0;
    };
    AttachmentSpec attachments = {};
    RenderPassSpec subpass     = {};
};

} // namespace ya
