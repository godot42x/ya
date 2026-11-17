#include "Render3D/Material/MaterialFactory.h"

#include "Core/Base.h"

namespace ya
{

namespace detail
{


YA_RENDER_3D_API std::unordered_map<std::string, FnMaterialFamilyCreate> &materialFamilyCreators()
{
    static std::unordered_map<std::string, FnMaterialFamilyCreate> creators;
    return creators;
}

YA_RENDER_3D_API void registerMaterialFamilyCreator(std::string family, FnMaterialFamilyCreate create)
{
    if (family.empty() || !create) {
        return;
    }
    materialFamilyCreators()[std::move(family)] = std::move(create);
}

template <>
MaterialFactory *MaterialFactory::_instance = nullptr;
template <>
YA_RENDER_3D_API MaterialFactory *MaterialFactory::get()
{
    return _instance;
}
template <>
YA_RENDER_3D_API void MaterialFactory::init()
{
    YA_CORE_ASSERT(!_instance, "MaterialFactory already initialized!");
    _instance = new MaterialFactory();
    _instance->_materials.clear();
}

template <>
YA_RENDER_3D_API void MaterialFactory::destroy()
{
    _materials.clear();
    delete _instance;
    _instance = nullptr;
}

} // namespace detail

} // namespace ya
