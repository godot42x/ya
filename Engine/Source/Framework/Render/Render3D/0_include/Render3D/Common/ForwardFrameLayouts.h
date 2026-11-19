#pragma once

#include "RHI/Core/DescriptorSet.h"

namespace ya
{

/// The set-0 layouts the forward shading shaders declare, one per shading model.
/// The passes own them; a pipeline's frame resource set only allocates descriptor
/// sets from them, so Forward and Deferred cannot drift into two layout truths.
struct ForwardFrameLayouts
{
    stdptr<IDescriptorSetLayout> pbrFrame{};
    stdptr<IDescriptorSetLayout> phongFrame{};
    stdptr<IDescriptorSetLayout> unlitFrame{};
};

} // namespace ya
