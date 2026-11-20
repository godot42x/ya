#pragma once

#include "Graph/RenderGraph.h"
#include "Render3D/Common/ViewGraphName.h"

#include <cstdint>
#include <string_view>

namespace ya
{

/// Hand one target to a reader that lives outside this frame's graph, or leave
/// it inside.
///
/// This is the whole of the "debug export" decision: a graph transient is only
/// kept past the graph because somebody asked to see it, so an unrequested
/// export is memory the graph could have reused. Keeping the decision in one
/// place is what lets every module state it the same way -- and it is a pure
/// graph operation, so it can be asserted without a device.
///
/// Returns whether the export was requested; an invalid handle exports nothing
/// either way, because a target the frame never made has no name to publish.
[[nodiscard]] inline bool appendDebugExport(RenderGraph&     graph,
                                            bool             bRequested,
                                            RGTextureHandle  target,
                                            std::string_view name,
                                            uint64_t         viewId)
{
    if (!bRequested || !target.isValid()) {
        return false;
    }

    graph.exportTexture(target, makeViewGraphName(name, viewId));
    return true;
}

} // namespace ya
