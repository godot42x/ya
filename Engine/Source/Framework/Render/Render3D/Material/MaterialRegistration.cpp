#include "Render3D/Material/MaterialRegistration.h"

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"
#include "Resource/Core/Material/MaterialFamilies.h"

namespace ya
{

void registerBuiltinMaterials()
{
    static bool bRegistered = false;
    if (bRegistered) {
        return;
    }
    bRegistered = true;

    registerBuiltinMaterialFamilies();

#define YA_REGISTER_MATERIAL_CREATOR(params_type, material_stem)                  detail::registerMaterialFamilyCreator(                                            params_type::familyName,                                                      [](MaterialFactory& factory, const std::string& label) -> Material* {             return factory.createMaterial<material_stem##Material>(label);           })
    YA_BUILTIN_MATERIAL_FAMILIES(YA_REGISTER_MATERIAL_CREATOR);
#undef YA_REGISTER_MATERIAL_CREATOR
}

namespace
{

struct BuiltinMaterialRegistration
{
    BuiltinMaterialRegistration()
    {
        reflection::deferStaticInit([] { registerBuiltinMaterials(); });
    }
};

const BuiltinMaterialRegistration g_builtinMaterialRegistration;

} // namespace

} // namespace ya
