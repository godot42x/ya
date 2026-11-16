#pragma once

#include "Core/Base.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/TextureSlot.h"
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "ECS/Component/Material/MaterialComponentBase.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Mesh/MeshAssetRef.h"

#include <memory>
#include <vector>

namespace ya
{

struct Material;

/// Authoring reference for one rendered mesh. Primitive index i pairs with
/// materials[i]; a single-primitive mesh uses materials[0]. An empty material
/// list is allowed and keeps the existing fallback draw path (used by the
/// PerfLab mesh stress scenes).
struct YA_RENDER_3D_API MeshRendererComponent : public IComponent
{
    YA_REFLECT_BEGIN(MeshRendererComponent)
    YA_REFLECT_FIELD(mesh)
    YA_REFLECT_FIELD(materials)
    YA_REFLECT_END()

    MeshAssetRef                  mesh;
    std::vector<FMaterialSlot>    materials;

    // Runtime state owned by the material runtime pump, never serialized.
    std::vector<std::shared_ptr<MaterialComponentBase>> _runtimeMaterialComponents;
    std::vector<std::string>                            _runtimeMaterialFamilies;
    std::vector<std::string>                            _runtimeMaterialKeys;
    std::vector<Material*>                              _runtimeMaterials;
    std::vector<bool>                                   _runtimeMaterialShared;
    std::vector<TextureSlot*>                           _runtimeTextureSlots;

    MeshRendererComponent() = default;
    MeshRendererComponent(const MeshRendererComponent& other);
    MeshRendererComponent& operator=(const MeshRendererComponent& other);
    MeshRendererComponent(MeshRendererComponent&&) noexcept = default;
    MeshRendererComponent& operator=(MeshRendererComponent&&) noexcept = default;
    ~MeshRendererComponent() override;

    bool resolveMesh() { return mesh.get() != nullptr; }
    bool isMeshResolved() const { return mesh.isLoaded(); }
    [[nodiscard]] Mesh* getMesh() const { return mesh.get(); }

    void clearRuntimeMaterials()
    {
        _runtimeMaterialComponents.clear();
        _runtimeMaterialFamilies.clear();
        _runtimeMaterialKeys.clear();
        _runtimeMaterials.clear();
        _runtimeMaterialShared.clear();
        _runtimeTextureSlots.clear();
    }

    [[nodiscard]] const std::vector<TextureSlot*>& runtimeTextureSlots() const { return _runtimeTextureSlots; }

    [[nodiscard]] Material* getMaterial(std::size_t index = 0) const
    {
        return index < _runtimeMaterials.size() ? _runtimeMaterials[index] : nullptr;
    }

    [[nodiscard]] bool hasMaterials() const { return !materials.empty(); }
};

} // namespace ya
