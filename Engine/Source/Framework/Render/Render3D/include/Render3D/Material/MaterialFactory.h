#pragma once
#include "Core/FName.h"
#include "Core/TypeIndex.h"
#include "Render3D/Material/Material.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>


namespace ya
{


// MARK: Factory
namespace detail
{

template <template <typename> typename HashFunctor>
struct MaterialFactoryInternal;

/// Constructs one concrete material of a registered family. The factory is
/// passed in so a creator never reaches for the process singleton.
using FnMaterialFamilyCreate =
    std::function<Material *(MaterialFactoryInternal<TypeIndex> &factory, const std::string &label)>;

/// Family name → concrete material constructor. Process lifetime, because a
/// creator describes a type rather than an instance and must survive a
/// factory re-init the same way the Resource/Core family tables do.
YA_RENDER_3D_API std::unordered_map<std::string, FnMaterialFamilyCreate> &materialFamilyCreators();

/// Registers one family constructor. Free of the factory instance so the
/// builtin families can register before any factory exists.
YA_RENDER_3D_API void registerMaterialFamilyCreator(std::string family, FnMaterialFamilyCreate create);

template <template <typename> typename HashFunctor>
struct MaterialFactoryInternal
{
    // NOTE: the static data member is deliberately NOT declared dllexport here.
    // Data symbols cannot be "exported from elsewhere": with the module export
    // macro propagated into consuming DLLs, MSVC would require _instance to be
    // defined inside every consumer and linking fails (LNK2001). It is exported
    // from its single definition site in MaterialFactory.cpp instead.
    static MaterialFactoryInternal *_instance;

    std::unordered_map<uint32_t, std::vector<std::shared_ptr<Material>>> _materials;

    uint32_t _materialCount = 0;

  public:
    static void                     init();
    /// Defined in MaterialFactory.cpp: returns the module-local singleton.
    /// Routed through a function (not an inline read of _instance) so the
    /// static data member never crosses the DLL boundary (a dllexport data
    /// symbol cannot be imported from another DLL while the module export macro
    /// propagates into consumers).
    static MaterialFactoryInternal *get();

    void destroy();


    template <typename T>
        requires std::is_base_of_v<Material, T>
    [[nodiscard]] std::size_t getMaterialSize() const
    {
        uint32_t typeID = getTypeID<T>();

        auto it = _materials.find(typeID);
        if (it != _materials.end())
        {
            return it->second.size();
        }
        return 0;
    }



    template <typename T>
        requires std::is_base_of<Material, T>::value
    T *createMaterial(std::string label)
    {
        auto *mat = createMaterialImpl<T>();
        static_cast<Material *>(mat)->setLabel(label);
        return mat;
    }

    /// Creates a material of a registered family, or null when it is unknown.
    /// This is the only family-keyed table on the render side: creation belongs
    /// to the factory, parameter transfer belongs to the material itself.
    Material *createFamilyMaterial(std::string_view family, const std::string &label)
    {
        const auto &creators = materialFamilyCreators();
        const auto  it       = creators.find(std::string(family));
        if (it == creators.end() || !it->second) {
            return nullptr;
        }
        return it->second(*this, label);
    }

    template <typename T>
        requires std::is_base_of_v<Material, T>
    [[nodiscard]] const std::vector<std::shared_ptr<Material>> &getMaterials() const
    {
        if (auto it = _materials.find(getTypeID<T>()); it != _materials.end()) {
            return it->second;
        }
        static const std::vector<std::shared_ptr<Material>> empty;
        return empty;
    }

    auto getAllMaterials() const { return _materials; }



    template <typename T>
    [[nodiscard]] static constexpr uint32_t getTypeID()
    {
        return static_cast<uint32_t>(HashFunctor<T>::value());
    }

    void destroyMaterial(Material *material) { destroyMaterialImpl(material); }
    void removeMaterial(Material *material) { destroyMaterialImpl(material); }

    uint32_t getMaterialCount() const { return _materialCount; }


  private:
    MaterialFactoryInternal() = default;


    template <typename T>
        requires std::is_base_of<Material, T>::value
    T *createMaterialImpl()
    {
        uint32_t typeID = getTypeID<T>();
        auto     mat    = makeShared<T>();
        int32_t  index  = -1;

        auto it = _materials.find(typeID);
        if (it == _materials.end())
        {
            _materials.insert({typeID, {mat}});
            index = 0;
        }
        else
        {
            auto &matVec = it->second;
            // Scan for a null (freed) slot to reuse — keeps index stable
            for (size_t i = 0; i < matVec.size(); ++i)
            {
                if (!matVec[i])
                {
                    matVec[i] = mat;
                    index = static_cast<int32_t>(i);
                    break;
                }
            }
            if (index < 0)
            {
                index = static_cast<int32_t>(matVec.size());
                matVec.push_back(mat);
            }
        }
        _materialCount += 1;
        auto typeRef = static_cast<Material *>(mat.get());
        typeRef->setIndex(index);
        typeRef->setTypeID(typeID);
        return mat.get();
    }
    // Slot-based destroy: null the slot, never erase, never renumber.
    void destroyMaterialImpl(Material *material)
    {
        uint32_t typeID = material->getTypeID();
        int32_t  index  = material->getIndex();

        auto it = _materials.find(typeID);
        if (it != _materials.end())
        {
            auto &matVec = it->second;
            if (index >= 0 && static_cast<size_t>(index) < matVec.size())
            {
                matVec[index] = nullptr;  // mark slot as free
                _materialCount -= 1;
            }
        }
    }
};
} // namespace detail



using MaterialFactory = detail::MaterialFactoryInternal<ya::TypeIndex>;


} // namespace ya
