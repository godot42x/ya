#include "Script/Lua/LuaModuleSearcher.h"

#include "Core/Common/AssetRef.h"
#include "Core/Log.h"
#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"

#include <cctype>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace ya
{
namespace
{

constexpr std::string_view kModuleDirective     = "@module";
constexpr std::string_view kMetaDirective       = "@meta";
constexpr std::size_t      kMaxModuleName       = 128;
constexpr std::size_t      kKnownListLimit      = 64;
constexpr const char*      kSearcherRegistryKey = "ya.script_module_searcher";

bool isNameStart(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool isNameChar(char c)
{
    return isNameStart(c) || (c >= '0' && c <= '9');
}

bool isSpace(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool hasDirective(std::string_view line, std::string_view directive)
{
    std::size_t pos = line.find(directive);
    while (pos != std::string_view::npos) {
        const std::size_t after = pos + directive.size();
        if (after == line.size() || !isNameChar(line[after])) {
            return true;
        }
        pos = line.find(directive, pos + 1);
    }
    return false;
}

std::string moduleDirectiveValue(std::string_view line)
{
    std::size_t pos = line.find(kModuleDirective);
    while (pos != std::string_view::npos) {
        const std::size_t after = pos + kModuleDirective.size();
        if (after < line.size() && isSpace(line[after])) {
            std::size_t start = after;
            while (start < line.size() && isSpace(line[start])) {
                ++start;
            }
            std::size_t end = start;
            while (end < line.size() && !isSpace(line[end])) {
                ++end;
            }
            return std::string(line.substr(start, end - start));
        }
        pos = line.find(kModuleDirective, pos + 1);
    }
    return {};
}

struct FHeader
{
    bool        isMeta      = false;
    std::size_t moduleCount = 0;
    std::string name;
};

FHeader parseHeader(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    FHeader     header;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::string_view trimmed = trim(line);
        if (trimmed.empty()) {
            pos = end + 1;
            continue;
        }
        if (!trimmed.starts_with("--")) {
            break;
        }
        if (hasDirective(trimmed, kMetaDirective)) {
            header.isMeta = true;
        }
        std::string value = moduleDirectiveValue(trimmed);
        if (!value.empty()) {
            ++header.moduleCount;
            if (header.name.empty()) {
                header.name = std::move(value);
            }
        }
        pos = end + 1;
    }
    return header;
}

bool isValidModuleName(std::string_view name)
{
    if (name.empty() || name.size() > kMaxModuleName) {
        return false;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t      dot     = name.find('.', start);
        const std::string_view segment = name.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
        if (segment.empty() || !isNameStart(segment.front())) {
            return false;
        }
        for (const char c : segment.substr(1)) {
            if (!isNameChar(c)) {
                return false;
            }
        }
        if (dot == std::string_view::npos) {
            return true;
        }
        start = dot + 1;
    }
}

bool isEngineNamespace(std::string_view name)
{
    return name == "engine" || name.starts_with("engine.");
}

struct FScanState
{
    LuaModuleIndex                  index;
    std::unordered_set<std::string> ambiguous;
};

void addProblem(FScanState& scan, ELuaModuleProblem kind, std::string path, std::string message)
{
    scan.index.problems.push_back(LuaModuleProblem{.kind = kind, .path = std::move(path), .message = std::move(message)});
}

void scanFile(VirtualFileSystem& vfs, const FPath& path, bool engineContent, FScanState& scan)
{
    std::string text;
    if (!vfs.readFileToString(path, text)) {
        addProblem(scan, ELuaModuleProblem::Unreadable, path.toString(), "cannot read Lua file");
        return;
    }

    FHeader header = parseHeader(text);
    if (header.isMeta) {
        return;
    }
    if (header.moduleCount == 0) {
        addProblem(scan, ELuaModuleProblem::MissingDeclaration, path.toString(), "missing '--- @module <name>' in the file header");
        return;
    }
    if (header.moduleCount > 1) {
        addProblem(scan, ELuaModuleProblem::MalformedDeclaration, path.toString(), "the header declares more than one module");
        return;
    }
    if (!isValidModuleName(header.name)) {
        addProblem(scan, ELuaModuleProblem::InvalidName, path.toString(), "module name must be dot-separated Lua identifiers: '" + header.name + "'");
        return;
    }
    if (engineContent && !header.name.starts_with("engine.")) {
        addProblem(scan, ELuaModuleProblem::WrongNamespace, path.toString(), "engine content declares engine.* modules: '" + header.name + "'");
        return;
    }
    if (!engineContent && isEngineNamespace(header.name)) {
        addProblem(scan, ELuaModuleProblem::WrongNamespace, path.toString(), "project content cannot declare the engine namespace: '" + header.name + "'");
        return;
    }

    LuaModuleEntry entry{.name = header.name, .path = path.toString()};
    if (const IAssetRefResolver* resolver = getAssetRefResolver()) {
        if (const std::optional<AssetId> id = resolver->uuidForPath(entry.path)) {
            entry.assetId = *id;
        }
    }

    const auto [it, inserted] = scan.index.modules.emplace(entry.name, std::move(entry));
    if (!inserted) {
        scan.ambiguous.insert(it->first);
        addProblem(scan, ELuaModuleProblem::DuplicateName, path.toString(), "module '" + it->first + "' is already declared by " + it->second.path);
    }
}

void scanDirectory(VirtualFileSystem& vfs, const FPath& root, bool engineContent, FScanState& scan)
{
    for (const VirtualFileSystem::FDirectoryEntry& entry : vfs.listDirectory(root.toString())) {
        FPath child;
        try {
            child = root.child(entry.name);
        }
        catch (const std::invalid_argument&) {
            addProblem(scan, ELuaModuleProblem::Unreadable, root.toString(), "cannot address entry '" + entry.name + "'");
            continue;
        }
        if (entry.isDirectory) {
            scanDirectory(vfs, child, engineContent, scan);
        }
        else if (entry.name.ends_with(".lua")) {
            scanFile(vfs, child, engineContent, scan);
        }
    }
}

std::string knownModulesText(const LuaModuleIndex& index)
{
    if (index.modules.empty()) {
        return {};
    }
    if (index.modules.size() > kKnownListLimit) {
        return " (" + std::to_string(index.modules.size()) + " script modules declared)";
    }
    std::string text  = " (known: ";
    bool        first = true;
    for (const auto& [name, entry] : index.modules) {
        (void)entry;
        if (!first) {
            text += ", ";
        }
        text += name;
        first = false;
    }
    text += ")";
    return text;
}

int scriptModuleSearcher(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);

    lua_pushvalue(L, lua_upvalueindex(2));
    lua_getfield(L, -1, name);
    if (!lua_isstring(L, -1)) {
        lua_pop(L, 2);
        lua_pushvalue(L, lua_upvalueindex(3));
        const char* known = lua_tostring(L, -1);
        lua_pushfstring(L, "\n\tno script module '%s'%s", name, known == nullptr ? "" : known);
        lua_remove(L, -2);
        return 1;
    }

    std::size_t pathSize = 0;
    const char* path     = lua_tolstring(L, -1, &pathSize);
    std::string pathCopy(path, pathSize);
    lua_pop(L, 2);

    auto* vfs = static_cast<VirtualFileSystem*>(lua_touserdata(L, lua_upvalueindex(1)));

    int loadStatus = LUA_OK;
    {
        std::string source;
        if (vfs == nullptr || !vfs->readFileToString(pathCopy, source)) {
            lua_pushfstring(L, "\n\tscript module '%s' at %s cannot be read", name, pathCopy.c_str());
            return 1;
        }
        const std::string chunkName = "@" + pathCopy;
        loadStatus                  = luaL_loadbuffer(L, source.data(), source.size(), chunkName.c_str());
    }
    if (loadStatus != LUA_OK) {
        return lua_error(L);
    }
    return 1;
}

} // namespace

LuaModuleIndex buildLuaModuleIndex(VirtualFileSystem& vfs)
{
    FScanState scan;
    scanDirectory(vfs, FPaths::EngineContentDir().child("Lua"), true, scan);
    scanDirectory(vfs, FPaths::ProjectContentDir(), false, scan);

    for (const std::string& name : scan.ambiguous) {
        scan.index.modules.erase(name);
    }
    return scan.index;
}

void installLuaModuleSearcher(sol::state& lua, VirtualFileSystem* vfs, const LuaModuleIndex& index)
{
    for (const LuaModuleProblem& problem : index.problems) {
        YA_CORE_ERROR("Lua module {}: {}", problem.path, problem.message);
    }
    if (vfs == nullptr) {
        return;
    }

    lua_State* L = lua.lua_state();
    lua_getglobal(L, "package");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    const int packageIndex = lua_gettop(L);

    lua_getfield(L, packageIndex, "searchers");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_pop(L, 1);
        return;
    }
    const int searchersIndex = lua_gettop(L);

    lua_newtable(L);
    const int modulesIndex = lua_gettop(L);
    for (const auto& [name, entry] : index.modules) {
        lua_pushlstring(L, entry.path.data(), entry.path.size());
        lua_setfield(L, modulesIndex, name.c_str());
    }

    lua_pushlightuserdata(L, vfs);
    lua_pushvalue(L, modulesIndex);
    const std::string known = knownModulesText(index);
    lua_pushlstring(L, known.data(), known.size());
    lua_pushcclosure(L, &scriptModuleSearcher, 3);
    const int closureIndex = lua_gettop(L);

    lua_getfield(L, LUA_REGISTRYINDEX, kSearcherRegistryKey);
    const bool installed = lua_isfunction(L, -1);
    lua_pop(L, 1);

    if (installed) {
        lua_pushvalue(L, closureIndex);
        lua_seti(L, searchersIndex, 2);
    }
    else {
        const lua_Integer count = luaL_len(L, searchersIndex);
        for (lua_Integer i = count + 1; i > 2; --i) {
            lua_geti(L, searchersIndex, i - 1);
            lua_seti(L, searchersIndex, i);
        }
        lua_pushvalue(L, closureIndex);
        lua_seti(L, searchersIndex, 2);
    }

    lua_pushvalue(L, closureIndex);
    lua_setfield(L, LUA_REGISTRYINDEX, kSearcherRegistryKey);

    lua_pop(L, 4);
}

void installLuaModuleSearcher(sol::state& lua, VirtualFileSystem* vfs)
{
    if (vfs == nullptr) {
        return;
    }
    installLuaModuleSearcher(lua, vfs, buildLuaModuleIndex(*vfs));
}

} // namespace ya
