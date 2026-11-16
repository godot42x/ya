#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"

#include "Render3D/Services/MaterialRuntimeCache.h"

namespace ya
{

SkinnedMeshRendererComponent::SkinnedMeshRendererComponent(const SkinnedMeshRendererComponent& other)
    : IComponent(other)
    , mesh(other.mesh)
    , skin(other.skin)
    , materials(other.materials)
{
}

SkinnedMeshRendererComponent&
SkinnedMeshRendererComponent::operator=(const SkinnedMeshRendererComponent& other)
{
    if (this == &other) {
        return *this;
    }
    IComponent::operator=(other);
    mesh      = other.mesh;
    skin      = other.skin;
    materials = other.materials;
    clearRuntimeMaterials();
    return *this;
}

SkinnedMeshRendererComponent::~SkinnedMeshRendererComponent()
{
    clearRuntimeMaterials();
}

} // namespace ya
