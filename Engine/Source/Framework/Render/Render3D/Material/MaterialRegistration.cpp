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

    detail::registerMaterialFamilyCreator(
        "pbr", [](MaterialFactory& factory, const std::string& label) -> Material*
        { return factory.createMaterial<PBRMaterial>(label); });
    detail::registerMaterialFamilyCreator(
        "phong", [](MaterialFactory& factory, const std::string& label) -> Material*
        { return factory.createMaterial<PhongMaterial>(label); });
    detail::registerMaterialFamilyCreator(
        "unlit", [](MaterialFactory& factory, const std::string& label) -> Material*
        { return factory.createMaterial<UnlitMaterial>(label); });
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
