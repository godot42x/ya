// editor.ui.find 的存在期与窗口树状态是 API 合同：编辑器关闭时命令不存在，
// 窗口存在但 chrome 未建好时是显式错误，而不是“没有匹配”。
#include "Core/Scripting/ScriptApiRegistry.h"
#include "GameEditor/UI/Shell/EditorUiFindApi.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/WidgetTree.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace ya
{
namespace
{

using Json = ScriptApiRegistry::Json;

class EditorUiFindApiTest : public ::testing::Test
{
  protected:
    ScriptApiRegistry& api() { return ScriptApiRegistry::get(); }

    void SetUp() override { unregisterEditorUiScriptApis(api()); }
    void TearDown() override { unregisterEditorUiScriptApis(api()); }

    bool invoke(const char* name, Json args, Json* out = nullptr, std::string* error = nullptr)
    {
        Json        result;
        std::string err;
        const bool  ok = api().invoke(name, std::move(args), result, err);
        if (out != nullptr) {
            *out = std::move(result);
        }
        if (error != nullptr) {
            *error = err;
        }
        return ok;
    }

    static FEditorWindowTreeProbe notOpenResolver(std::uint32_t)
    {
        return {.tree = nullptr, .state = EEditorWindowTreeState::NotOpen};
    }
    static FEditorWindowTreeProbe notReadyResolver(std::uint32_t)
    {
        return {.tree = nullptr, .state = EEditorWindowTreeState::NotReady};
    }
};

TEST_F(EditorUiFindApiTest, DomainExistsOnlyWhileRegistered)
{
    std::string error;
    EXPECT_FALSE(invoke("editor.ui.find", Json::object(), nullptr, &error));
    EXPECT_EQ(error, "unknown script api: editor.ui.find");

    registerEditorUiScriptApis(api(), &EditorUiFindApiTest::notOpenResolver);
    EXPECT_TRUE(api().functions().contains("editor.ui.find"));
    unregisterEditorUiScriptApis(api());
    EXPECT_FALSE(api().functions().contains("editor.ui.find"));
}

TEST_F(EditorUiFindApiTest, ReportsWindowThatIsNotOpen)
{
    registerEditorUiScriptApis(api(), &EditorUiFindApiTest::notOpenResolver);
    std::string error;
    EXPECT_FALSE(invoke("editor.ui.find", Json{{"window", 7}}, nullptr, &error));
    EXPECT_NE(error.find("editor window 7 is not open"), std::string::npos) << error;
}

TEST_F(EditorUiFindApiTest, ReportsUnbuiltTreeInsteadOfNoMatches)
{
    registerEditorUiScriptApis(api(), &EditorUiFindApiTest::notReadyResolver);
    std::string error;
    EXPECT_FALSE(invoke("editor.ui.find", Json{{"text", "Render"}}, nullptr, &error));
    EXPECT_NE(error.find("editor window tree is not ready"), std::string::npos) << error;
}

TEST_F(EditorUiFindApiTest, SearchesResolvedWindowTree)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       label = std::make_shared<UIText>("RenderTab");
    label->setText("Render");
    FCanvasSlotArgs slot;
    slot.offset    = {8.0f, 8.0f};
    slot.fixedSize = {120.0f, 24.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, label, slot);
    tree.layout();

    registerEditorUiScriptApis(api(), [&tree](std::uint32_t) -> FEditorWindowTreeProbe
                               { return {.tree = &tree, .state = EEditorWindowTreeState::Ready}; });

    Json result;
    ASSERT_TRUE(invoke("editor.ui.find", Json{{"text", "render"}}, &result));
    ASSERT_TRUE(result.contains("widgets"));
    const Json& widgets = result.at("widgets");
    ASSERT_EQ(widgets.size(), 1u) << widgets.dump();
    EXPECT_EQ(widgets.at(0).at("id").get<std::string>(), "RenderTab");
    EXPECT_EQ(widgets.at(0).at("type").get<std::string>(), "text");
    EXPECT_TRUE(widgets.at(0).at("visible").get<bool>());
}

TEST_F(EditorUiFindApiTest, ReRegisterReplacesResolver)
{
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    registerEditorUiScriptApis(api(), [&first](std::uint32_t w) -> FEditorWindowTreeProbe
                               { first = w; return {.tree = nullptr, .state = EEditorWindowTreeState::NotOpen}; });
    registerEditorUiScriptApis(api(), [&second](std::uint32_t w) -> FEditorWindowTreeProbe
                               { second = w; return {.tree = nullptr, .state = EEditorWindowTreeState::NotOpen}; });
    std::string error;
    (void)invoke("editor.ui.find", Json{{"window", 9}}, nullptr, &error);
    EXPECT_EQ(first, 0u) << "the replaced resolver must not be called";
    EXPECT_EQ(second, 9u);
}

TEST_F(EditorUiFindApiTest, ZeroWindowMeansDefaultWindow)
{
    std::uint32_t seen = 0;
    registerEditorUiScriptApis(api(), [&seen](std::uint32_t window) -> FEditorWindowTreeProbe
                               { seen = window; return {.tree = nullptr, .state = EEditorWindowTreeState::NotOpen}; });
    std::string error;
    EXPECT_FALSE(invoke("editor.ui.find", Json{{"window", 0}}, nullptr, &error));
    EXPECT_EQ(seen, 1u) << "window 0 in the call must resolve to the default editor window";
}

} // namespace
} // namespace ya
