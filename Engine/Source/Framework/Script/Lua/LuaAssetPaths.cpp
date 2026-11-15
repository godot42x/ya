#include "Script/Lua/LuaAssetPaths.h"

#include "Core/System/Path.h"

namespace ya
{

void registerLuaAssetPathBindings(sol::state& lua)
{
    sol::table table = lua.create_table();
    table["Project"] = [](const std::string& relative) { return projectContentSpelling(relative); };
    table["Engine"]  = [](const std::string& relative) { return engineContentSpelling(relative); };
    lua["AssetPath"] = table;
}

} // namespace ya
