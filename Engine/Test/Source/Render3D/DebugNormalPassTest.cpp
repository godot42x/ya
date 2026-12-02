#include "Render3D/Common/DebugNormalPass.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

/// Every binding of the debug-normal pipelines must fetch per instance. The
/// vertex shader expands one instance into the two ends of a line, so a single
/// Vertex-rate attribute would make it read vertices 0/1 instead of vertex i:
/// the lines would still be drawn, just in the wrong place, which is the kind
/// of bug a screenshot would not explain.
TEST(DebugNormalPassTest, EmptyBindingTableIsRejected)
{
    const std::vector<VertexBufferDescription> descriptions;
    EXPECT_FALSE(areAllInstanceRate(descriptions));
}

TEST(DebugNormalPassTest, SingleInstanceRateBindingIsAccepted)
{
    const std::vector<VertexBufferDescription> descriptions = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(Vertex), .inputRate = EVertexInputRate::Instance},
    };
    EXPECT_TRUE(areAllInstanceRate(descriptions));
}

TEST(DebugNormalPassTest, SingleVertexRateBindingIsRejected)
{
    const std::vector<VertexBufferDescription> descriptions = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(Vertex), .inputRate = EVertexInputRate::Vertex},
    };
    EXPECT_FALSE(areAllInstanceRate(descriptions));
}

TEST(DebugNormalPassTest, MixedBindingTableIsRejected)
{
    const std::vector<VertexBufferDescription> descriptions = {
        VertexBufferDescription{.slot = 0, .pitch = sizeof(Vertex), .inputRate = EVertexInputRate::Instance},
        VertexBufferDescription{.slot = 1, .pitch = sizeof(SkeletonMeshVertex), .inputRate = EVertexInputRate::Vertex},
    };
    EXPECT_FALSE(areAllInstanceRate(descriptions));
}

} // namespace
} // namespace ya
