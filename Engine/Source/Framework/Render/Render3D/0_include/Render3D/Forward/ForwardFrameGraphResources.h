#pragma once

#include "Graph/RenderGraph.h"
#include "RHI/RenderDefines.h"

namespace ya
{

namespace forward_graph
{

/// Where the opaque pass writes its world normal -- the second color target the
/// forward strategy has instead of a G-buffer. The same format deferred uses for
/// GBuffer1, so a screen-space effect reading normals does not care which
/// strategy produced them.
inline constexpr EFormat::T viewNormalFormat = EFormat::R16G16B16A16_SFLOAT;

} // namespace forward_graph

namespace forward_graph_exports
{

inline constexpr std::string_view viewColor   = "ForwardView.Color";
inline constexpr std::string_view viewDepth   = "ForwardView.Depth";
inline constexpr std::string_view viewResolve = "ForwardView.Resolve";
inline constexpr std::string_view entityId        = "ForwardView.EntityId";

} // namespace forward_graph_exports

} // namespace ya
