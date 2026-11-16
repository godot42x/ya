#include "Core/System/Path.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

TEST(PathTest, NamedRootsHaveEmptyRelativeAndRoundTrip)
{
    const FPath project = FPaths::ProjectDir();
    EXPECT_EQ(project.toString(), "Project://");
    EXPECT_TRUE(project.relative.empty());
    EXPECT_EQ(project.child("Scripts").toString(), "Project://Scripts");
    EXPECT_EQ(project.child("Scripts").parent().toString(), "Project://");
    EXPECT_EQ(project.child("Scripts/Quests.lua").filename(), "Quests.lua");
    EXPECT_EQ(project.child("Scripts/Quests.lua").extension(), ".lua");

    EXPECT_EQ(FPaths::EngineContentDir().child("Lua").toString(), "Engine://Content/Lua");
    EXPECT_EQ(FPaths::ProjectContentDir().toString(), "ProjectContent://");
}

TEST(PathTest, ParseRejectsUnreadableSegments)
{
    EXPECT_EQ(FPath::parse("Project:/Scripts").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project:/Scripts").corrected, "Project://Scripts");
    EXPECT_EQ(FPath::parse("Project:///Scripts").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://Scripts/../Secrets").issue, EPathIssue::OutsideMount);
    EXPECT_EQ(FPath::parse("C:/Work/x.png").issue, EPathIssue::MissingMount);
    EXPECT_EQ(FPath::parse("Scripts/Quests.lua").issue, EPathIssue::MissingMount);
}

TEST(PathTest, ChildRejectsEscapesAndEmptyChildIsIdentity)
{
    const FPath root = FPaths::ProjectDir();
    EXPECT_EQ(root.child("").toString(), root.toString());
    EXPECT_EQ(root.child("Scripts").child("Quests.lua").toString(), "Project://Scripts/Quests.lua");
    EXPECT_THROW(root.child(".."), std::invalid_argument);
    EXPECT_THROW(root.child("/Scripts"), std::invalid_argument);
}

TEST(PathTest, ParseAcceptsEmptyRootSpelling)
{
    const FPathParseResult parsed = FPath::parse("ProjectContent://");
    ASSERT_EQ(parsed.issue, EPathIssue::None);
    EXPECT_TRUE(parsed.path.relative.empty());
    EXPECT_EQ(parsed.path.toString(), "ProjectContent://");
}

TEST(PathTest, RejectsWindowsInvalidCharactersOnEveryPlatform)
{
    EXPECT_EQ(FPath::parse("Project://a:b.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://Engine://foo:bar.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://*?.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://\"name\".png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://<name>.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://name|.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://name. ").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://name\x01.png").issue, EPathIssue::Malformed);
    EXPECT_EQ(FPath::parse("Project://dir/name:tail.png").issue, EPathIssue::Malformed);

    EXPECT_THROW(FPath(FName("bad:name")), std::invalid_argument);
    EXPECT_THROW(FPath(FName("Project"), "a:b.png"), std::invalid_argument);
    EXPECT_THROW(FPath(FName("Project"), "dir/name. "), std::invalid_argument);
    EXPECT_THROW(FPath(FName("Project"), "dir/name\x01.png"), std::invalid_argument);
}

} // namespace
} // namespace ya
