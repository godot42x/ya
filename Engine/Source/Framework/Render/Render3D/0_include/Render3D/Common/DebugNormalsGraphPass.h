#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/Core/RenderTargetSpec.h"
#include "Render3D/Common/DebugNormalPass.h"
#include "Render3D/Common/DebugNormalSettings.h"

#include <cstdint>
#include <string_view>

namespace ya
{

struct ViewRenderData;

/// Everything the normal-line pass needs from the frame graph. The two tiers differ only in which
/// textures they own and where the view extent is recorded, so they share this description instead
/// of each carrying its own copy of the pass.
struct DebugNormalsGraphPassDesc
{
    std::string_view        label{};
    uint64_t                viewId = 0;
    RGTextureHandle         color{};
    RGTextureHandle         depth{};
    Rect2D                  renderArea{};
    uint32_t                layerCount = 1;
    EImageLayout::T         colorFinalLayout = EImageLayout::ColorAttachmentOptimal;
    EImageLayout::T         depthFinalLayout = EImageLayout::DepthStencilAttachmentOptimal;
    DebugNormalPass*        pass = nullptr;
    const ViewRenderData*   frameData = nullptr;
    /// Set when the tier keeps the extent on the stage context for its later passes.
    Extent2D*               outViewExtent = nullptr;
    DescriptorSetHandle     skinningDescriptorSet{};
    DebugNormalPassBindings bindings{};
};

/// Appends the pass, or nothing at all when the view option is off: a disabled frame stays
/// identical to one recorded without this feature, which a pass that draws nothing would not.
void appendDebugNormalsGraphPass(RenderGraph&                     graph,
                                 const DebugNormalsGraphPassDesc& desc,
                                 const DebugNormalSettings&       settings);

} // namespace ya
