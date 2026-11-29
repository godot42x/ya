#pragma once

#include <sol/sol.hpp>

struct VirtualFileSystem;

namespace ya
{

/// Append the host's Lua search roots to package.path without replacing any
/// entry already there. Paths come from FPaths, so a project with contentDir
/// "Assets" needs no literal here.
YA_SCRIPT_LUA_API void appendDefaultModuleSearchPaths(sol::state& lua, VirtualFileSystem* vfs);

} // namespace ya
