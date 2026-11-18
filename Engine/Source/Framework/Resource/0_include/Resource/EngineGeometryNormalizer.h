#pragma once

#include "Resource/Core/EngineMeshData.h"

#include <cstddef>
#include <string>
#include <vector>

namespace ya
{

EngineMeshData buildEngineMeshData(std::string                         name,
                                   std::vector<ya::Vertex>             vertices,
                                   std::vector<uint32_t>               indices,
                                   std::vector<ya::SkeletonMeshVertex> skeletonVertices = {});

} // namespace ya
