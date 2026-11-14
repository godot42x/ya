#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{

namespace fs = std::filesystem;

// A project tree on disk: the project root with its Content directory, and a separate
// engine tree. Everything under test is the VFS mount table and its spelling read; the
// fixture only builds paths.
class VirtualFileSystemMountsTest : public ::testing::Test
{
  protected:
    fs::path _root;
    fs::path _project;
    fs::path _engine;

    void SetUp() override
    {
        _root = fs::temp_directory_path() /
                fs::path("ya-vfs-mounts-test-" +
                         std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                         std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));
        std::error_code ec;
        fs::remove_all(_root, ec);
        _project = _root / "Example" / "PathGame";
        _engine  = _root / "Engine";
        fs::create_directories(_project / "Content" / "Textures", ec);
        fs::create_directories(_engine / "Content" / "Misc", ec);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(_root, ec);
    }

    static void writeFile(const fs::path& path, const char* contents)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream file(path, std::ios::binary);
        file << contents;
    }
};

TEST_F(VirtualFileSystemMountsTest, MountProjectRootsRegistersThreeMounts)
{
    VirtualFileSystem                    vfs;
    const std::vector<fs::path> roots = mountProjectMounts(vfs, _project, _project / "Content", _engine);

    ASSERT_EQ(roots.size(), 2u);
    EXPECT_EQ(roots.front(), fs::weakly_canonical(_project / "Content"));
    EXPECT_EQ(roots.back(), fs::weakly_canonical(_engine));

    const FMountPoint* content = vfs.getMountPoint(kProjectContentMountName);
    const FMountPoint* project = vfs.getMountPoint(kProjectMountName);
    const FMountPoint* engine  = vfs.getMountPoint(kEngineMountName);
    ASSERT_NE(content, nullptr);
    ASSERT_NE(project, nullptr);
    ASSERT_NE(engine, nullptr);

    // Order is how deep a mount sits, not how it nests: the content root answers
    // before the project root when both contain the file.
    EXPECT_LT(content->order, project->order);
    EXPECT_FALSE(content->readOnly);
    EXPECT_TRUE(engine->readOnly);

    // The ordered view is the same fact, not a second list.
    const auto ordered = vfs.mountsInOrder();
    ASSERT_EQ(ordered.size(), 3u);
    EXPECT_EQ(ordered.front().second->order, 0);
}

TEST_F(VirtualFileSystemMountsTest, DeepestMountIsTheCanonicalSpelling)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    // Both spellings name the same file; the index only ever stores the deepest one.
    const FSpellingResolution throughProject = vfs.resolveSpelling("Project://Content/Textures/a.png");
    const FSpellingResolution direct         = vfs.resolveSpelling("ProjectContent://Textures/a.png");
    ASSERT_EQ(throughProject.issue, ESpellingIssue::None);
    ASSERT_EQ(direct.issue, ESpellingIssue::None);
    EXPECT_EQ(throughProject.path.toString(), "ProjectContent://Textures/a.png");
    EXPECT_EQ(direct.path.toString(), throughProject.path.toString());
}

TEST_F(VirtualFileSystemMountsTest, EngineSpellingTranslatesToTheEngineFile)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    const FSpellingResolution resolved = vfs.resolveSpelling("Engine://Content/Misc/monkey.bin");
    ASSERT_EQ(resolved.issue, ESpellingIssue::None);
    EXPECT_EQ(resolved.path.toString(), "Engine://Content/Misc/monkey.bin");
    EXPECT_EQ(fs::weakly_canonical(vfs.translatePath(resolved.path)),
              fs::weakly_canonical(_engine / "Content" / "Misc" / "monkey.bin"));
}

TEST_F(VirtualFileSystemMountsTest, MalformedSpellingReportsTheReadableForm)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    // One spelling only: `Mount:/x` sends a reader to the filesystem root, and
    // `Mount:x` names a file called `Mount:x`. Both report the form that works.
    for (const std::string spelling : {"Engine:/Content/Misc/monkey.bin", "Engine:Content/Misc/monkey.bin"}) {
        const FSpellingResolution resolved = vfs.resolveSpelling(spelling);
        ASSERT_EQ(resolved.issue, ESpellingIssue::Malformed) << spelling;
        EXPECT_EQ(resolved.corrected, "Engine://Content/Misc/monkey.bin") << spelling;
        EXPECT_TRUE(resolved.path.toString().empty()) << spelling;
    }
}

TEST_F(VirtualFileSystemMountsTest, SpellingThatClimbsOutOfItsRootIsAnError)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    // Two levels up from the content root lands above the project: no mount contains it, so
    // the read fails instead of answering `None` with an empty mount.
    const FSpellingResolution resolved = vfs.resolveSpelling("ProjectContent://../..");
    EXPECT_EQ(resolved.issue, ESpellingIssue::OutsideMount);
    EXPECT_TRUE(resolved.path.toString().empty());
}

TEST_F(VirtualFileSystemMountsTest, DiskPathIsNotASpelling)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    // `C:/Work/x.png` is a path, so the answer is "no mount", not a suggestion to write
    // `C://Work/x.png`; disk paths belong to `toVfsPath`.
    const FSpellingResolution drive = vfs.resolveSpelling("C:/Work/x.png");
    EXPECT_EQ(drive.issue, ESpellingIssue::MissingMount);
    EXPECT_TRUE(drive.corrected.empty());
}

TEST_F(VirtualFileSystemMountsTest, SpellingWithoutAKnownMountHasNoDefault)
{
    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    for (const std::string spelling : {std::string("Content://Textures/a.png"), std::string("Textures/a.png")}) {
        const FSpellingResolution resolved = vfs.resolveSpelling(spelling);
        EXPECT_EQ(resolved.issue, ESpellingIssue::MissingMount) << spelling;
        EXPECT_TRUE(resolved.path.toString().empty()) << spelling;
    }

    VirtualFileSystem empty;
    EXPECT_EQ(empty.resolveSpelling("ProjectContent://Textures/a.png").issue, ESpellingIssue::MissingMount);
}

TEST_F(VirtualFileSystemMountsTest, ContentInsideTheEngineTreeRegistersOneMount)
{
    const fs::path engineProject = _engine / "Example" / "Inner";
    std::error_code ec;
    fs::create_directories(engineProject / "Content", ec);

    VirtualFileSystem           vfs;
    const std::vector<fs::path> roots = mountProjectMounts(vfs, engineProject, engineProject / "Content", _engine);

    // The file would otherwise have two mounts to be found through, so the engine
    // mount is the one that gives way.
    EXPECT_EQ(roots.size(), 1u);
    EXPECT_EQ(vfs.getMountPoint(kEngineMountName), nullptr);
    EXPECT_EQ(roots.front(), fs::weakly_canonical(engineProject / "Content"));
}

TEST_F(VirtualFileSystemMountsTest, TranslatePathRefusesToLeaveTheRoot)
{
    writeFile(_engine / "Content" / "Misc" / "monkey.bin", "monkey");

    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    // Every one of these climbs out of its mount root. A read must answer "no such file"
    // instead of handing back a path above the root — the escape matrix for the reader.
    for (const std::string escaping : {std::string("ProjectContent://../x"),
                                       std::string("ProjectContent://a/../../x"),
                                       std::string("Engine://Content/../../etc/passwd"),
                                       std::string("..\\..\\x")}) {
        EXPECT_TRUE(vfs.translatePath(escaping).empty()) << escaping;
    }

    // The same read inside the root still works, so the guard is not a blanket refusal.
    EXPECT_FALSE(vfs.translatePath("Engine://Content/Misc/monkey.bin").empty());
}

TEST_F(VirtualFileSystemMountsTest, PhysicalPathRoundTripsThroughTheMountSpelling)
{
    writeFile(_engine / "Content" / "Misc" / "monkey.bin", "monkey");

    VirtualFileSystem vfs;
    mountProjectMounts(vfs, _project, _project / "Content", _engine);

    const fs::path    file     = fs::weakly_canonical(_engine / "Content" / "Misc" / "monkey.bin");
    const std::string spelling = vfs.toVfsPath(file.generic_string());
    EXPECT_EQ(spelling, "Engine://Content/Misc/monkey.bin");
    EXPECT_EQ(fs::weakly_canonical(vfs.translatePath(spelling)), file);
}

} // namespace
} // namespace ya
