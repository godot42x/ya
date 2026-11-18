#pragma once

#include "Core/Common/AssetRef.h"
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Mesh/MeshAssetRef.h"
#include "Resource/Core/SkeletonAssetRef.h"
#include "Resource/Core/Skeleton.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"

#include <vector>

namespace ya
{

/// Mesh with a skin and material slots. Primitive i pairs with materials[i].
struct YA_RENDER_3D_API SkinnedMeshRendererComponent : public IComponent, public FMaterialSlotRuntimeState
{
    YA_REFLECT_BEGIN(SkinnedMeshRendererComponent)
    YA_REFLECT_FIELD(mesh)
    YA_REFLECT_FIELD(skin)
    YA_REFLECT_FIELD(materials)
    YA_REFLECT_END()

    SkinnedMeshRendererComponent() = default;
    SkinnedMeshRendererComponent(const SkinnedMeshRendererComponent& other);
    SkinnedMeshRendererComponent& operator=(const SkinnedMeshRendererComponent& other);
    SkinnedMeshRendererComponent(SkinnedMeshRendererComponent&&) noexcept = default;
    SkinnedMeshRendererComponent& operator=(SkinnedMeshRendererComponent&&) noexcept = default;
    ~SkinnedMeshRendererComponent() override;

    MeshAssetRef               mesh;
    SkinAssetRef               skin;
    std::vector<FMaterialSlot> materials;

    [[nodiscard]] Material* getMaterial(std::size_t index = 0) const
    {
        return index < _runtimeMaterials.size() ? _runtimeMaterials[index] : nullptr;
    }

    bool resolveMesh() { return mesh.get() != nullptr; }
    [[nodiscard]] Mesh* getMesh() const { return mesh.get(); }
};

} // namespace ya
