#pragma once

#include "Core/Base.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/TextureSlot.h"
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Mesh/MeshAssetRef.h"

#include <vector>

namespace ya
{

struct Material;

/// Authoring reference for one rendered mesh. Primitive index i pairs with
/// materials[i]; a single-primitive mesh uses materials[0]. An empty material
/// list is allowed and keeps the existing fallback draw path (used by the
/// PerfLab mesh stress scenes).
/// Runtime-only material state shared by mesh renderer components. The
/// serialized slots stay on each component; this part is owned by the
/// MaterialRuntimeCache pump and is deliberately absent from reflection.
struct YA_RENDER_3D_API FMaterialSlotRuntimeState
{
    std::vector<std::string> _runtimeMaterialFamilies;
    std::vector<std::string> _runtimeSourceKeys;
    std::vector<uint64_t>    _runtimeParamsTypes;
    std::vector<std::vector<uint8_t>> _runtimeParamsBytes;
    std::vector<Material*>   _runtimeMaterials;
    std::vector<bool>        _runtimeMaterialShared;

    void clearRuntimeMaterials();
};

struct YA_RENDER_3D_API MeshRendererComponent : public IComponent, public FMaterialSlotRuntimeState
{
    YA_REFLECT_BEGIN(MeshRendererComponent)
    YA_REFLECT_FIELD(mesh)
    YA_REFLECT_FIELD(materials)
    YA_REFLECT_END()

    MeshAssetRef                  mesh;
    std::vector<FMaterialSlot>    materials;

    MeshRendererComponent() = default;
    MeshRendererComponent(const MeshRendererComponent& other);
    MeshRendererComponent& operator=(const MeshRendererComponent& other);
    MeshRendererComponent(MeshRendererComponent&&) noexcept = default;
    MeshRendererComponent& operator=(MeshRendererComponent&&) noexcept = default;
    ~MeshRendererComponent() override;

    bool resolveMesh() { return mesh.get() != nullptr; }
    bool isMeshResolved() const { return mesh.get() != nullptr; }
    [[nodiscard]] Mesh* getMesh() const { return mesh.get(); }

    [[nodiscard]] Material* getMaterial(std::size_t index = 0) const
    {
        return index < _runtimeMaterials.size() ? _runtimeMaterials[index] : nullptr;
    }

    [[nodiscard]] bool hasMaterials() const { return !materials.empty(); }
};

} // namespace ya
