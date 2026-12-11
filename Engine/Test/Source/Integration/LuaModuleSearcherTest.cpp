#include "TestSource.h"

#include "AssetRefTestResolver.h"
#include "Core/System/VirtualFileSystem.h"
#include "Script/Lua/LuaModuleSearcher.h"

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

class LuaModuleSearcherTest : public ::testing::Test
{
  protected:
    fs::path          _root;
    VirtualFileSystem _vfs;
    sol::state        _lua;

    void SetUp() override
    {
        _root = fs::temp_directory_path() /
                fs::path("ya-lua-modules-" +
                         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                         std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));
        std::error_code ec;
        fs::remove_all(_root, ec);
        fs::create_directories(_root / "Content", ec);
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

std::string describeProblems(const LuaModuleIndex& index)
{
    std::string text;
    for (const LuaModuleProblem& problem : index.problems) {
        text += problem.path + ": " + problem.message + "\n";
    }
    return text;
}

TEST_F(LuaModuleSearcherTest, LoadsDeclaredModulesByLogicalName)
{
    write(_root / "Engine" / "Content" / "Lua" / "Class.lua",
          "--- @module engine.class\nreturn { tag = 'class' }\n");
    write(_root / "Content" / "Scripts" / "Locale.lua",
          "--- @module game.locale\nreturn 'locale'\n");
    write(_root / "Content" / "UI" / "Settings.lua",
          "--- @module game.ui.settings\n"
          "local locale = require('game.locale')\n"
          "return 'settings+' .. locale\n");

    const LuaModuleIndex index = buildLuaModuleIndex(_vfs);
    ASSERT_TRUE(index.ok()) << describeProblems(index);
    ASSERT_EQ(index.modules.size(), 3u);
    EXPECT_EQ(index.modules.at("game.ui.settings").path, "ProjectContent://UI/Settings.lua");

    installLuaModuleSearcher(_lua, &_vfs, index);

    const auto settings = _lua.safe_script("return require('game.ui.settings')", sol::script_pass_on_error);
    ASSERT_TRUE(settings.valid()) << settings.get<sol::error>().what();
    EXPECT_EQ(settings.get<std::string>(), "settings+locale");

    const std::string path = packagePath();
    EXPECT_EQ(path.find((_root / "Engine" / "Content" / "Lua").generic_string()), std::string::npos) << path;
    EXPECT_EQ(path.find((_root / "Content" / "Scripts").generic_string()), std::string::npos) << path;
}

TEST_F(LuaModuleSearcherTest, IndexCarriesTheSidecarIdentityWhenOneIsKnown)
{
    write(_root / "Content" / "Scripts" / "Locale.lua",
          "--- @module game.locale\nreturn 'locale'\n");

    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    scope(&resolver);

    const LuaModuleIndex index = buildLuaModuleIndex(_vfs);
    ASSERT_TRUE(index.ok()) << describeProblems(index);
    EXPECT_FALSE(index.modules.at("game.locale").assetId.isNil());
}

TEST_F(LuaModuleSearcherTest, UnknownNamesListKnownModules)
{
    write(_root / "Content" / "Scripts" / "Locale.lua",
          "--- @module game.locale\nreturn 'locale'\n");
    installLuaModuleSearcher(_lua, &_vfs);

    const auto result = _lua.safe_script("return require('game.unknown')", sol::script_pass_on_error);
    ASSERT_FALSE(result.valid());
    const std::string error = result.get<sol::error>().what();
    EXPECT_NE(error.find("no script module 'game.unknown'"), std::string::npos) << error;
    EXPECT_NE(error.find("game.locale"), std::string::npos) << error;
}

TEST_F(LuaModuleSearcherTest, ReportsMissingDuplicateAndNamespaceProblems)
{
    write(_root / "Engine" / "Content" / "Lua" / "Misplaced.lua",
          "--- @module game.misplaced\nreturn 1\n");
    write(_root / "Content" / "Scripts" / "Raw.lua", "return 1\n");
    write(_root / "Content" / "Scripts" / "One.lua",
          "--- @module game.duplicate\nreturn 1\n");
    write(_root / "Content" / "UI" / "Two.lua",
          "--- @module game.duplicate\nreturn 2\n");
    write(_root / "Content" / "Scripts" / "Stolen.lua",
          "--- @module engine.stolen\nreturn 1\n");
    write(_root / "Content" / "Scripts" / "BadName.lua",
          "--- @module game..broken\nreturn 1\n");
    write(_root / "Content" / "Scripts" / "Stub.lua",
          "---@meta\n--- @module game.stub\nreturn {}\n");

    const LuaModuleIndex index = buildLuaModuleIndex(_vfs);
    EXPECT_EQ(index.problems.size(), 5u) << describeProblems(index);
    EXPECT_FALSE(index.modules.contains("game.duplicate"));
    EXPECT_FALSE(index.modules.contains("engine.stolen"));
    EXPECT_FALSE(index.modules.contains("game.misplaced"));
    EXPECT_FALSE(index.modules.contains("game.stub"));
    EXPECT_FALSE(index.modules.contains("game.broken"));

    bool sawMissing          = false;
    bool sawDuplicate        = false;
    bool sawEngineContent    = false;
    bool sawProjectNamespace = false;
    bool sawInvalidName      = false;
    for (const LuaModuleProblem& problem : index.problems) {
        switch (problem.kind) {
        case ELuaModuleProblem::MissingDeclaration: sawMissing = true; break;
        case ELuaModuleProblem::DuplicateName:      sawDuplicate = true; break;
        case ELuaModuleProblem::WrongNamespace:
            if (problem.path.find("Misplaced.lua") != std::string::npos) {
                sawEngineContent = true;
            }
            else if (problem.path.find("Stolen.lua") != std::string::npos) {
                sawProjectNamespace = true;
            }
            break;
        case ELuaModuleProblem::InvalidName: sawInvalidName = true; break;
        default:                             break;
        }
    }
    EXPECT_TRUE(sawMissing);
    EXPECT_TRUE(sawDuplicate);
    EXPECT_TRUE(sawEngineContent);
    EXPECT_TRUE(sawProjectNamespace);
    EXPECT_TRUE(sawInvalidName);

    installLuaModuleSearcher(_lua, &_vfs, index);
    const auto stolen = _lua.safe_script("return require('engine.stolen')", sol::script_pass_on_error);
    EXPECT_FALSE(stolen.valid());
}

TEST(LuaModuleContentTest, EveryExampleProjectDeclaresItsModules)
{
    const fs::path root = test::repoRoot();
    ASSERT_FALSE(root.empty()) << "repo root not found from " << __FILE__;

    {
        VirtualFileSystem vfs;
        vfs.mount(kEngineMountName, root / "Engine", 2, true);
        const LuaModuleIndex index = buildLuaModuleIndex(vfs);
        EXPECT_TRUE(index.ok()) << describeProblems(index);
        EXPECT_TRUE(index.modules.contains("engine.script_base"));
        EXPECT_TRUE(index.modules.contains("engine.grid_mover"));
    }

    std::size_t projects = 0;
    for (const fs::directory_entry& entry : fs::directory_iterator(root / "Example")) {
        if (!entry.is_directory()) {
            continue;
        }
        const fs::path content = entry.path() / "Content";
        if (!fs::is_directory(content)) {
            continue;
        }

        VirtualFileSystem vfs;
        vfs.mount(kProjectMountName, entry.path(), 1);
        vfs.mount(kProjectContentMountName, content, 0);
        vfs.mount(kEngineMountName, root / "Engine", 2, true);

        const LuaModuleIndex index = buildLuaModuleIndex(vfs);
        EXPECT_TRUE(index.ok()) << entry.path().filename() << "\n"
                                << describeProblems(index);
        EXPECT_FALSE(index.modules.empty()) << entry.path().filename();
        for (const auto& [name, module] : index.modules) {
            if (module.path.starts_with("ProjectContent://")) {
                EXPECT_TRUE(name.starts_with("game.")) << entry.path().filename() << ": " << name;
            }
        }
        ++projects;
    }
    EXPECT_GE(projects, 3u) << "expected the RPG, GreedySnake and HelloMaterial content trees";
}

} // namespace
} // namespace ya
