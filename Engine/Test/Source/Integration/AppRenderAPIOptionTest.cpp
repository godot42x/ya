#include "GameRuntime/AppOptions.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

namespace ya
{

namespace
{

void initDesc(AppDesc& desc, std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (std::string& arg : args) {
        argv.push_back(arg.data());
    }
    desc.init(static_cast<int>(argv.size()), argv.data());
}

/// The backend is one host decision taken from the command line: a run that names nothing keeps the
/// backend it always had, and a run that names one gets exactly it.
TEST(AppRenderAPIOptionTest, VulkanIsTheDefault)
{
    AppDesc desc;
    EXPECT_EQ(desc.renderAPI, ERenderAPI::Vulkan);

    initDesc(desc, {"ya-runtime"});
    EXPECT_EQ(desc.renderAPI, ERenderAPI::Vulkan) << "an existing command line must not change backend";
}

TEST(AppRenderAPIOptionTest, NamesTheBackendItWasAsked)
{
    AppDesc desc;
    initDesc(desc, {"ya-runtime", "--render-api", "opengl"});
    EXPECT_EQ(desc.renderAPI, ERenderAPI::OpenGL);

    AppDesc upper;
    initDesc(upper, {"ya-runtime", "--render-api", "GL"});
    EXPECT_EQ(upper.renderAPI, ERenderAPI::OpenGL) << "the flag is a name, not a case-sensitive token";
}

/// An unknown backend is a command-line error, not a reason to render with another one: falling
/// back would answer a question nobody asked, and the report would say a backend that never ran.
TEST(AppRenderAPIOptionTest, RefusesAnUnknownBackendByName)
{
    AppDesc desc;
    try {
        initDesc(desc, {"ya-runtime", "--render-api", "metal"});
        FAIL() << "an unknown backend has to be refused";
    }
    catch (const std::runtime_error& error) {
        const std::string message = error.what();
        EXPECT_NE(message.find("metal"), std::string::npos) << message;
        EXPECT_NE(message.find("vulkan"), std::string::npos) << "the refusal names what is accepted: " << message;
        EXPECT_NE(message.find("opengl"), std::string::npos) << message;
    }
    EXPECT_EQ(desc.renderAPI, ERenderAPI::Vulkan) << "a refused name leaves the default alone";
}

} // namespace

} // namespace ya
