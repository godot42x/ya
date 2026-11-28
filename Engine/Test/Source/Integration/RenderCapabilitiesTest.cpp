#include "RHI/Render.h"

#include <gtest/gtest.h>

namespace ya
{

// The capability table is the one place a renderer above the RHI asks what the
// device can do, so "asked for something the backend cannot do" must be
// answerable without a device and must never be answered by a default.
//
// baseVertexDraw is the case with a real consumer: the 2D batcher rebases each
// flush into a shared vertex buffer, so its indexed draws carry a non-zero base
// vertex. A backend that ignores the offset draws another batch's vertices
// rather than failing, which is why the gate refuses instead of submitting.
TEST(RenderCapabilitiesTest, DefaultsClaimNoDeviceFacts)
{
    const RenderCapabilities caps{};
    EXPECT_FALSE(caps.baseVertexDraw);
    EXPECT_FALSE(caps.drawIndirect);
    EXPECT_FALSE(caps.dynamicCullMode);
}

TEST(RenderCapabilitiesTest, ZeroBaseVertexIsDrawableWithoutTheCapability)
{
    const RenderCapabilities caps{};
    EXPECT_TRUE(requireBaseVertexDraw(caps, 0));
}

TEST(RenderCapabilitiesTest, NonZeroBaseVertexIsRefusedWhenNotAdvertised)
{
    const RenderCapabilities caps{};
    EXPECT_FALSE(requireBaseVertexDraw(caps, 1));
    EXPECT_FALSE(requireBaseVertexDraw(caps, -7));
}

TEST(RenderCapabilitiesTest, NonZeroBaseVertexIsAllowedWhenAdvertised)
{
    RenderCapabilities caps{};
    caps.baseVertexDraw = true;
    EXPECT_TRUE(requireBaseVertexDraw(caps, 1));
    EXPECT_TRUE(requireBaseVertexDraw(caps, -7));
}

} // namespace ya
