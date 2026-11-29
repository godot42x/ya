#include "Script/Lua/LuaModulePaths.h"

#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"

#include <string>
#include <string_view>

namespace ya
{
namespace
{

void appendEntry(std::string& path, const std::string& entry)
{
    if (entry.empty()) {
        return;
    }
    if (!path.empty() && path.back() != ';') {
        path.push_back(';');
    }
    path.append(entry);
}

} // namespace

YA_SCRIPT_LUA_API void appendDefaultModuleSearchPaths(sol::state& lua, VirtualFileSystem* vfs)
{
    if (vfs == nullptr) {
        return;
    }

    lua_State* L = lua.lua_state();
    lua_getglobal(L, "package");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    lua_getfield(L, -1, "path");
    std::string path = lua_isstring(L, -1) != 0 ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);

    const auto appendRoot = [&](const FPath& root) {
        const std::filesystem::path host = vfs->translatePath(root);
        if (host.empty()) {
            return;
        }
        const std::string base = host.generic_string();
        appendEntry(path, base + "/?.lua");
        appendEntry(path, base + "/?/init.lua");
    };

    appendRoot(FPaths::EngineContentDir().child("Lua"));
    appendRoot(FPaths::ProjectContentDir().child("Scripts"));

    lua_pushlstring(L, path.data(), path.size());
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);
}

} // namespace ya
