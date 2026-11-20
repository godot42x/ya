#pragma once

// ── The shadow permutation macros every lit shader is compiled with ──────────
//
// The macros are always emitted *with an explicit value*. Omitting one is not
// "off": PBRForward/LightPass default them to 0 while PhongLit used to compile
// with no default at all, so an omitted define silently became a different
// permutation per shader -- and a shader that samples a shadow map the host
// never rendered.
//
// One helper per macro so the forward lit passes and the deferred light pass
// cannot disagree about spelling or value.

#include <string>
#include <vector>

namespace ya::shadow_defines
{

inline void appendShadowMappingMacro(std::vector<std::string>& defines, bool bEnableShadowMapping)
{
    defines.push_back(std::string("YA_DEFERRED_ENABLE_SHADOW_MAPPING=") + (bEnableShadowMapping ? "1" : "0"));
}

inline void appendPointLightShadowMacro(std::vector<std::string>& defines, bool bEnablePointLightShadow)
{
    defines.push_back(std::string("YA_DEFERRED_ENABLE_POINT_LIGHT_SHADOW=") + (bEnablePointLightShadow ? "1" : "0"));
}

} // namespace ya::shadow_defines
