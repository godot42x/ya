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
#define YA_REGISTER_MATERIAL_FAMILY(params_type, material_stem)     (void)families.registerFamily<params_type>(params_type::familyName, error)
    YA_BUILTIN_MATERIAL_FAMILIES(YA_REGISTER_MATERIAL_FAMILY);
#undef YA_REGISTER_MATERIAL_FAMILY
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
