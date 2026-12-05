#include "Core/System/VirtualFileSystem.h"
#include "Script/Lua/LuaModulePaths.h"

#include <gtest/gtest.h>
#include <sol/sol.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{

namespace fs = std::filesystem;

class LuaModulePathTest : public ::testing::Test
{
  protected:
    fs::path          _root;
    VirtualFileSystem _vfs;
    sol::state        _lua;

    void SetUp() override
    {
        _root = fs::temp_directory_path() /
                fs::path("ya-lua-path-" +
                         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                         std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));
        std::error_code ec;
        fs::remove_all(_root, ec);
        fs::create_directories(_root / "Content" / "Scripts" / "Deep", ec);
        fs::create_directories(_root / "Engine" / "Content" / "Lua", ec);

        _vfs.mount(kProjectMountName, _root, 1);
        _vfs.mount(kProjectContentMountName, _root / "Content", 0);
        _vfs.mount(kEngineMountName, _root / "Engine", 2, true);

        _lua.open_libraries(sol::lib::base, sol::lib::package, sol::lib::string, sol::lib::table);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(_root, ec);
    }

    void write(const fs::path& path, const std::string& text)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream file(path, std::ios::binary);
        file << text;
    }

    std::string packagePath()
    {
        lua_State* L = _lua.lua_state();
        lua_getglobal(L, "package");
        lua_getfield(L, -1, "path");
        std::string path = lua_isstring(L, -1) != 0 ? lua_tostring(L, -1) : "";
        lua_pop(L, 2);
        return path;
    }
};

TEST_F(LuaModulePathTest, AppendsHostRootsAndKeepsExistingEntries)
{
    write(_root / "Engine" / "Content" / "Lua" / "ScriptBase.lua", "return 'base'");
    write(_root / "Content" / "Scripts" / "Quests.lua", "return 'quests'");
    write(_root / "Content" / "Scripts" / "Deep" / "Mod.lua", "return 'mod'");

    _lua.script(R"(package.path = "custom/?.lua")");
    appendDefaultModuleSearchPaths(_lua, &_vfs);

    const std::string path = packagePath();
    EXPECT_NE(path.find("custom/?.lua"), std::string::npos) << path;
    EXPECT_NE(path.find((_root / "Engine" / "Content" / "Lua").generic_string() + "/?.lua"), std::string::npos) << path;
    EXPECT_NE(path.find((_root / "Content" / "Scripts").generic_string() + "/?/init.lua"), std::string::npos) << path;
    EXPECT_EQ(path.find("://"), std::string::npos) << path;

    const auto base = _lua.safe_script("return require('ScriptBase')", sol::script_pass_on_error);
    ASSERT_TRUE(base.valid()) << base.get<sol::error>().what();
    EXPECT_EQ(base.get<std::string>(), "base");

    const auto quests = _lua.safe_script("return require('Quests')", sol::script_pass_on_error);
    ASSERT_TRUE(quests.valid()) << quests.get<sol::error>().what();
    EXPECT_EQ(quests.get<std::string>(), "quests");

    const auto mod = _lua.safe_script("return require('Deep.Mod')", sol::script_pass_on_error);
    ASSERT_TRUE(mod.valid()) << mod.get<sol::error>().what();
    EXPECT_EQ(mod.get<std::string>(), "mod");
}

TEST_F(LuaModulePathTest, ProjectContentDirComesFromTheMountNotALiteral)
{
    write(_root / "Content" / "Scripts" / "Quests.lua", "return 7");
    appendDefaultModuleSearchPaths(_lua, &_vfs);
    const std::string path = packagePath();
    EXPECT_NE(path.find((_root / "Content" / "Scripts").generic_string()), std::string::npos) << path;

    const auto result = _lua.safe_script("return require('Quests')", sol::script_pass_on_error);
    ASSERT_TRUE(result.valid()) << result.get<sol::error>().what();
    EXPECT_EQ(result.get<int>(), 7);
}

} // namespace
} // namespace ya
