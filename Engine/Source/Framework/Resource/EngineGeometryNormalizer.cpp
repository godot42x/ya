#include "Resource/EngineGeometryNormalizer.h"

#include "Resource/Mesh.h"
#include "Resource/Core/Model/ImportedMeshData.h"

#include "Core/Log.h"

#include <algorithm>

namespace ya
{
namespace
{
const char* coordSystemToString(CoordinateSystem coordSystem)
{
    switch (coordSystem) {
    case CoordinateSystem::LeftHanded:
        return "LeftHanded";
    case CoordinateSystem::RightHanded:
        return "RightHanded";
    default:
        return "Unknown";
    }
}

bool needsCoordSystemNormalization(CoordinateSystem sourceCoordSystem)
{
    return sourceCoordSystem != ENGINE_COORDINATE_SYSTEM;
}

glm::vec3 flipHandedness(const glm::vec3& value)
{
    return {value.x, value.y, -value.z};
}

glm::vec3 normalizeDirectionIfNeeded(const glm::vec3& value)
{
    if (glm::dot(value, value) <= 0.0f) {
        return value;
    }
    return glm::normalize(value);
}

std::vector<ya::Vertex> buildEngineVertices(const ImportedMeshData& meshData, bool needNormalizeCoordSystem)
{
    std::vector<ya::Vertex> engineVertices;
    engineVertices.reserve(meshData.vertices.size());

    for (const ImportedModelVertex& v : meshData.vertices) {
        ya::Vertex vertex;
        vertex.position  = needNormalizeCoordSystem ? flipHandedness(v.position) : v.position;
        vertex.normal    = needNormalizeCoordSystem ? normalizeDirectionIfNeeded(flipHandedness(v.normal)) : v.normal;
        vertex.texCoord0 = v.texCoord;
        vertex.tangent   = needNormalizeCoordSystem ? normalizeDirectionIfNeeded(flipHandedness(v.tangent)) : v.tangent;
        engineVertices.push_back(std::move(vertex));
    }

    return engineVertices;
}

std::vector<uint32_t> buildEngineIndices(const std::vector<uint32_t>& indices, bool normalizeCoordSystem)
{
    std::vector<uint32_t> engineIndices = indices;
    if (!normalizeCoordSystem) {
        return engineIndices;
    }

    YA_CORE_ASSERT(engineIndices.size() % 3 == 0,
                   "Triangle mesh indices must be divisible by 3, got {}",
                   engineIndices.size());

    for (size_t index = 0; index + 2 < engineIndices.size(); index += 3) {
        std::swap(engineIndices[index], engineIndices[index + 2]);
    }

    return engineIndices;
}


} // namespace

EngineMeshData buildEngineMeshData(std::string                         name,
                                   std::vector<ya::Vertex>             vertices,
                                   std::vector<uint32_t>               indices,
                                   std::vector<ya::SkeletonMeshVertex> skeletonVertices)
{
    return EngineMeshData{
        .name             = std::move(name),
        .vertices         = std::move(vertices),
        .skeletonVertices = std::move(skeletonVertices),
        .indices          = std::move(indices),
    };
}

} // namespace ya
