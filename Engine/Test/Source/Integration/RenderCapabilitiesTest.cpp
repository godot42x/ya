#include "RHI/Render.h"

#include <gtest/gtest.h>

namespace ya
{

// The capability table is the one place a renderer above the RHI asks what the
// device can do, so the answers must never come from a default.
//
// baseVertexDraw is the case with a real consumer: the 2D batcher packs several
// batches into one vertex buffer, so its indexed draws would carry a non-zero
// base vertex. A backend that ignores the offset draws another batch's
// vertices rather than failing, which is why the batcher reads this fact once
// and either names the base at the draw or folds it into the indices it writes.
TEST(RenderCapabilitiesTest, DefaultsClaimNoDeviceFacts)
{
    const RenderCapabilities caps{};
    EXPECT_FALSE(caps.baseVertexDraw);
    EXPECT_FALSE(caps.drawIndirect);
    EXPECT_FALSE(caps.dynamicCullMode);
}

} // namespace ya
