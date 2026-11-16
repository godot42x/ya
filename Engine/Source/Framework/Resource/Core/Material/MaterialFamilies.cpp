#include "Resource/Core/Material/MaterialFamilies.h"

#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/Reflection.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <string>

namespace ya
{

void registerBuiltinMaterialFamilies()
{
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;

    auto& families = FMaterialFamilyRegistry::instance();
    std::string error;
    (void)families.registerFamily<FPBRFamilyParams>("pbr", error);
    (void)families.registerFamily<FPhongFamilyParams>("phong", error);
    (void)families.registerFamily<FUnlitFamilyParams>("unlit", error);
}

namespace
{

struct BuiltinMaterialFamilyRegistration
{
    BuiltinMaterialFamilyRegistration()
    {
        reflection::deferStaticInit([] { registerBuiltinMaterialFamilies(); });
    }
};

const BuiltinMaterialFamilyRegistration g_builtinMaterialFamilyRegistration;

} // namespace

} // namespace ya
