#pragma once

#include <sol/sol.hpp>

namespace ya
{

/// Pre-AssetRef call sites: Lua asks for a content-relative asset without
/// knowing a mount spelling. The returned string is a spelling for the current
/// loaders; P1.7 replaces callers with AssetRef.
void registerLuaAssetPathBindings(sol::state& lua);

} // namespace ya
