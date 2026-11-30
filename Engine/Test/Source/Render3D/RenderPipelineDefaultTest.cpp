#include "Render3D/Common/RenderPipelineSettings.h"

#include <gtest/gtest.h>

namespace ya
{

/// The first build's pipeline is decided before anything is created, so the default has to be a
/// fact the runtime can state without a device: a compatible backend starts on forward, the others
/// on deferred. This is the rule `RenderRuntime` applies when the host names none.
TEST(RenderPipelineDefault, ACompatibleBackendStartsOnForward)
{
    EXPECT_EQ(defaultRenderPipelineFor(ERenderAPI::OpenGL), ERenderPipelineKind::Forward);
}

TEST(RenderPipelineDefault, EveryOtherBackendStartsOnDeferred)
{
    EXPECT_EQ(defaultRenderPipelineFor(ERenderAPI::Vulkan), ERenderPipelineKind::Deferred);
    EXPECT_EQ(defaultRenderPipelineFor(ERenderAPI::None), ERenderPipelineKind::Deferred);
}

} // namespace ya
