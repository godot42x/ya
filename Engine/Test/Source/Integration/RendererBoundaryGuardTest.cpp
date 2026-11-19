#include "TestSource.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace ya
{
namespace
{

struct SourceFile
{
    std::string relative;
    std::string text;
};

/// Every .cpp/.h/.hpp under one engine directory, read as text.
///
/// The guards below assert on the *shape of the sources*, because what they
/// forbid compiles perfectly well: an application reaching into the renderer's
/// private layout is a design regression, not a build error, and no runtime
/// assertion can see it. Reading the text is the only honest check, so a failure
/// names the file and the token.
std::vector<SourceFile> readTree(const std::filesystem::path& engineRelative)
{
    std::vector<SourceFile> files;
    const std::filesystem::path root = test::repoRoot() / "Engine" / engineRelative;
    std::error_code             error;
    if (!std::filesystem::exists(root, error)) {
        return files;
    }

    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, error)) {
        if (error || !entry.is_regular_file(error)) {
            continue;
        }
        const std::filesystem::path& path = entry.path();
        const std::string            ext  = path.extension().string();
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp") {
            continue;
        }
        std::ifstream in(path);
        if (!in.good()) {
            continue;
        }
        files.push_back(SourceFile{
            .relative = std::filesystem::relative(path, test::repoRoot()).generic_string(),
            .text     = std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()),
        });
    }
    return files;
}

/// The file and line of the first occurrence, empty when the token is absent.
std::string findToken(const SourceFile& file, const std::string& token)
{
    const size_t offset = file.text.find(token);
    if (offset == std::string::npos) {
        return {};
    }
    const size_t line = 1 + static_cast<size_t>(std::count(file.text.begin(), file.text.begin() + static_cast<std::ptrdiff_t>(offset), '\n'));
    return file.relative + ":" + std::to_string(line);
}

std::string findTokenInTree(const std::vector<SourceFile>& files, const std::string& token)
{
    for (const SourceFile& file : files) {
        if (const std::string hit = findToken(file, token); !hit.empty()) {
            return hit;
        }
    }
    return {};
}

/// AB3's acceptance line: the editor reads the renderer through the application.
///
/// The token is the object's TYPE and the accessor that hands it out, not the
/// bare word `RenderRuntime`: the editor's facade legitimately names the renderer in
/// `AppRenderServices::hasRenderRuntime()` (a bool question), and several real types
/// end in `...RenderRuntime`. Guarding the word would fail on those and teach the
/// wrong lesson, so this asserts the two things that would actually be a
/// regression -- including the renderer's public header, and reaching for the
/// object itself through `getRenderRuntime()`.
TEST(RendererBoundaryGuardTest, TheEditorSourcesDoNotReachTheRendererObject)
{
    const std::vector<SourceFile> editorSources = readTree("Source/Applications/GameEditor");
    ASSERT_FALSE(editorSources.empty()) << "the editor source tree was not found";

    for (const char* token : {"Render3D/RenderRuntime.h", "getRenderRuntime"}) {
        EXPECT_EQ(findTokenInTree(editorSources, token), "")
            << "the editor asks the application for what it needs; reaching for the renderer object itself is "
               "the AB3 regression this guard exists for (see the render-application-boundary plan, section 7). "
               "Token: " << token;
    }
}

/// The automation overrides state what they want through the app's typed seams.
/// Reaching into the renderer's private pipeline coordinator -- or into a
/// concrete pipeline's post-process stage -- was the last place an application
/// depended on the renderer's internal layout.
TEST(RendererBoundaryGuardTest, AutomationOverridesDoNotReachIntoTheRenderersPrivateLayout)
{
    const SourceFile automation = [] {
        std::vector<SourceFile> files = readTree("Source/Applications/GameRuntime/Lifecycle");
        for (SourceFile& file : files) {
            if (file.relative.ends_with("AppAutomation.cpp")) {
                return file;
            }
        }
        return SourceFile{};
    }();
    ASSERT_FALSE(automation.text.empty()) << "AppAutomation.cpp was not found";

    for (const char* token : {"_pipelineCoordinator", "_postProcessStage", "getSelectedForwardPipeline(",
                              "getSelectedDeferredPipeline(", "Render3D/RenderRuntime.h",
                              "Render3D/Forward/ForwardRenderPipeline.h", "Render3D/Deferred/DeferredRenderPipeline.h"}) {
        EXPECT_EQ(findToken(automation, token), "") << "token: " << token;
    }
}

/// The private coordination the guard above forbids is still the renderer's own
/// business, so this pins the other half: the tokens exist where they belong.
/// Without it, deleting the coordinator entirely would also make the guard pass,
/// and the guard would stop meaning "apps keep out" and start meaning "nothing
/// is here".
TEST(RendererBoundaryGuardTest, TheRendererStillOwnsItsPipelineCoordination)
{
    const std::vector<SourceFile> renderSources = readTree("Source/Framework/Render/Render3D");
    ASSERT_FALSE(renderSources.empty()) << "the Render3D source tree was not found";

    EXPECT_FALSE(findTokenInTree(renderSources, "_pipelineCoordinator").empty())
        << "the coordinator moved or was renamed: update this guard so it keeps naming where apps may not reach";
}

} // namespace
} // namespace ya
