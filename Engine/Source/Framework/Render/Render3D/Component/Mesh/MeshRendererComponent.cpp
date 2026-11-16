#include "ECS/Component/Mesh/MeshRendererComponent.h"

#include "Render3D/Services/MaterialRuntimeCache.h"

namespace ya
{

MeshRendererComponent::MeshRendererComponent(const MeshRendererComponent& other)
    : IComponent(other)
    , mesh(other.mesh)
    , materials(other.materials)
{
}

MeshRendererComponent& MeshRendererComponent::operator=(const MeshRendererComponent& other)
{
    if (this == &other) {
        return *this;
    }
    IComponent::operator=(other);
    mesh      = other.mesh;
    materials = other.materials;
    clearRuntimeMaterials();
    return *this;
}

MeshRendererComponent::~MeshRendererComponent()
{
    for (std::size_t index = 0; index < _runtimeMaterials.size(); ++index) {
        if (index < _runtimeMaterialShared.size() && _runtimeMaterialShared[index]) {
            continue;
        }
        MaterialRuntimeCache::retirePrivate(_runtimeMaterials[index]);
    }
}

} // namespace ya
