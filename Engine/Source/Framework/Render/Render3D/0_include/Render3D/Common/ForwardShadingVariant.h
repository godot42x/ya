#pragma once

#include "Core/Common/Types.h"
#include "RHI/Core/Pipeline.h"

namespace ya
{

/// One shading model's pipeline layout plus the pipeline built from it, and the
/// create-info that produced it (the transparent/double-sided twins are rebuilt
/// from this same description so their state cannot drift from the opaque one).
struct ShadingPipelineVariant
{
    stdptr<IPipelineLayout>    pipelineLayout;
    stdptr<IGraphicsPipeline>  pipeline;
    GraphicsPipelineCreateInfo pipelineCI{};
};

} // namespace ya
