#include "Core/Os/InstanceRegistry.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace ya
{
namespace
{

TEST(InstanceRegistryTest, ClaimKeyIsProjectPipeMode)
{
    EXPECT_EQ(Os::instanceClaimKey("/tmp/Game.yaproject", "editor"), std::string("/tmp/Game.yaproject|editor"));
    EXPECT_EQ(Os::instanceClaimKey("", "game"), std::string("|game"));
}

TEST(InstanceRegistryTest, ListReturnsPublishedRecordsAndSkipsUnknownFiles)
{
    const std::string key = "InstanceRegistryTest.ListReturnsPublishedRecords";
    ASSERT_TRUE(Os::writeInstanceRecord(Os::FInstanceRecord{
        .key = key, .project = "/tmp/ListGame.yaproject", .mode = "game", .controlPort = 9012}));

    const auto records = Os::listInstanceRecords();
    const auto found   = std::find_if(records.begin(), records.end(), [&key](const Os::FInstanceRecord& record)
                                    { return record.key == key; });
    ASSERT_NE(found, records.end());
    EXPECT_EQ(found->project, std::string("/tmp/ListGame.yaproject"));
    EXPECT_EQ(found->mode, std::string("game"));
    EXPECT_EQ(found->controlPort, 9012u);
    EXPECT_GT(found->pid, 0u);

    EXPECT_TRUE(Os::removeInstanceRecord(key));
}

} // namespace
} // namespace ya
