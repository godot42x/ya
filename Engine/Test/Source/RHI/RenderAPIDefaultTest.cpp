#include "RHI/Render.h"

#include <gtest/gtest.h>

namespace ya
{

// A caller that asks for nothing in particular must get a backend the build can actually start.
// The default used to be Vulkan by name, which is not a default but a request: a compatible build
// then refused to start, and every caller had to learn to pass a flag that meant "whatever you do
// have".
TEST(RenderAPIDefaultTest, IsABackendThisBuildCarries)
{
    const ERenderAPI::T api = IRender::defaultRenderAPI();
    ASSERT_NE(api, ERenderAPI::None) << "no backend is compiled in, so there is no default to hand out";
    EXPECT_TRUE(IRender::isRenderAPICompiledIn(api)) << ERenderAPI::getName(api) << " is not in this build";
    EXPECT_TRUE(IRender::isRenderAPIAvailable(api)) << ERenderAPI::getName(api) << " cannot be constructed";
}

// The two questions must agree, or a caller can be told a backend is available and then get nullptr
// from create(): availability is defined as "create() can build it".
TEST(RenderAPIDefaultTest, AvailabilityMatchesCompilationForTheDefault)
{
    const ERenderAPI::T api = IRender::defaultRenderAPI();
    if (api == ERenderAPI::None) {
        GTEST_SKIP() << "no backend compiled in";
    }
    EXPECT_EQ(IRender::isRenderAPIAvailable(api), IRender::isRenderAPICompiledIn(api));
}

} // namespace ya
