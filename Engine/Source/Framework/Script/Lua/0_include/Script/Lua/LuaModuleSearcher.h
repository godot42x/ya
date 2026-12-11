#pragma once

#include "Core/Common/AssetId.h"

#include <sol/sol.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct VirtualFileSystem;

namespace ya
{

/// One `--- @module` declaration and the file that owns it.
struct LuaModuleEntry
{
    std::string name;
    /// VFS spelling, e.g. `ProjectContent://Scripts/Quests.lua`.
    std::string path;
    /// Sidecar identity when the script has one; nil for a plain source file.
    AssetId assetId;
};

enum class ELuaModuleProblem : uint8_t
{
    MissingDeclaration,
    MalformedDeclaration,
    InvalidName,
    DuplicateName,
    WrongNamespace,
    Unreadable,
};

struct LuaModuleProblem
{
    ELuaModuleProblem kind = ELuaModuleProblem::MissingDeclaration;
    std::string       path;
    std::string       message;
};

struct LuaModuleIndex
{
    std::map<std::string, LuaModuleEntry> modules;
    std::vector<LuaModuleProblem>         problems;

    [[nodiscard]] bool ok() const { return problems.empty(); }
};

/// Scan `Engine://Content/Lua` and the whole project content tree for `.lua`
/// files and read their leading `--- @module <name>` declaration. `---@meta`
/// files are LuaLS stubs, not runtime modules, and are skipped. Engine content
/// may declare only `engine.*`; project content may not declare that namespace.
///
/// The result is a snapshot derived from the VFS: it is rebuilt whenever a
/// searcher is installed for a Lua state and then held by that state. A module
/// added or renamed after installation is not visible to `require` until a new
/// state is built (the editor creates one per session).
[[nodiscard]] YA_SCRIPT_LUA_API LuaModuleIndex buildLuaModuleIndex(VirtualFileSystem& vfs);

/// Insert a searcher after `package.preload` and before the path searcher. A
/// declared name resolves through `index` and is read through `vfs`; anonymous
/// files never resolve. Problems are logged, but valid modules stay loadable.
/// `vfs` must outlive `lua`.
YA_SCRIPT_LUA_API void installLuaModuleSearcher(sol::state& lua, VirtualFileSystem* vfs,
                                                const LuaModuleIndex& index);

/// Build the index and install the searcher. No-op when `vfs` is null.
YA_SCRIPT_LUA_API void installLuaModuleSearcher(sol::state& lua, VirtualFileSystem* vfs);

} // namespace ya
