// Behaviour of the dock layout reader: the shipped document, this machine's
// arrangement, and which of the two a caller gets. The shipped files
// themselves are asserted to parse, because a broken one silently degrades
// every editor workspace to "no layout" -- which no other test would catch.

#include "GameEditor/UI/Dock/EditorLayoutLibrary.h"

#include "GameEditor/UI/Dock/EditorDockWorkspace.h"
#include "GameEditor/UI/Dock/EditorWindowLayout.h"
#include "GameEditor/UI/Shell/EditorTabSpawnerRegistry.h"
#include "GameEditor/UI/Shell/EditorWindowRegistry.h"

#include "GUI/Widgets/Controls/DockSpace/DockContext.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <string>
#include <unordered_set>
#include <vector>

namespace ya
{

namespace
{

/// A scratch workspace so the library's two roots resolve inside it. The roots
/// are ABSOLUTE on purpose: `translatePath` short-circuits an absolute path, so
/// this fixture never has to install a VFS root -- and so it cannot leak one
/// into the suites that run after it.
struct FTempLayoutRoot
{
    std::filesystem::path originalCwd = std::filesystem::current_path();
    std::filesystem::path root;

    explicit FTempLayoutRoot(std::string_view label)
    {
        root = originalCwd / std::filesystem::path("ya-editor-layout-test-" + std::string(label));
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
    }

    ~FTempLayoutRoot()
    {
        std::filesystem::remove_all(root);
    }

    [[nodiscard]] std::string defaultsRoot() const { return (root / "defaults").string(); }
    [[nodiscard]] std::string overridesRoot() const { return (root / "overrides").string(); }

    void write(std::string_view relative, const nlohmann::json& document) const
    {
        const std::filesystem::path path = root / std::filesystem::path(relative);
        std::filesystem::create_directories(path.parent_path());
        std::ofstream(path) << document.dump(2);
    }
};

/// The shipped documents as a clean checkout sees them: the configured defaults
/// root, and an overrides root that holds nothing. Going through the library
/// (rather than reading the file) is the point -- this asserts the document the
/// editor actually opens with, and the live process may well have an arrangement
/// of its own shadowing the shipped file on this machine.
struct FShippedLayouts
{
    FTempLayoutRoot emptyOverrides{"shipped-overrides"};
    EditorLayoutLibrary library;

    FShippedLayouts()
        : library(FEditorLayoutRoots{.defaults  = EditorLayoutLibrary::get().roots().defaults,
                                     .overrides = emptyOverrides.overridesRoot()})
    {
    }
};

} // namespace

TEST(EditorLayoutLibraryTest, LocalArrangementWinsOverTheShippedDocument)
{
    FTempLayoutRoot workspace("precedence");
    workspace.write("defaults/Level.json", nlohmann::json{{"shipped", true}});
    workspace.write("overrides/Level.json", nlohmann::json{{"arranged", true}});

    EditorLayoutLibrary library(FEditorLayoutRoots{.defaults  = workspace.defaultsRoot(),
                                                   .overrides = workspace.overridesRoot()});
    const nlohmann::json level = library.document("Level");
    ASSERT_TRUE(level.is_object());
    EXPECT_TRUE(level.value("arranged", false));
    EXPECT_FALSE(level.contains("shipped"));

    // No local arrangement yet: the shipped document is what a first run gets.
    const nlohmann::json windowRoot = library.document("WindowRoot");
    EXPECT_TRUE(windowRoot.empty());

    // Neither root has it: an empty document, never null. Callers ask it for
    // keys, and a null document throws there instead of falling back.
    EXPECT_TRUE(library.document("Missing").is_object());
    EXPECT_TRUE(library.document("Missing").empty());
}

TEST(EditorLayoutLibraryTest, SavedArrangementIsReadBackByTheNextInstance)
{
    FTempLayoutRoot workspace("roundtrip");
    EditorLayoutLibrary library(FEditorLayoutRoots{.defaults  = workspace.defaultsRoot(),
                                                   .overrides = workspace.overridesRoot()});

    const nlohmann::json arranged = {
        {"version", 2},
        {"tree", {{"kind", "leaf"}, {"id", "main"}}},
        {"dockSpace", {{"main", {{"panels", nlohmann::json::array({"viewport"})}}}}},
    };
    ASSERT_TRUE(library.saveOverride("UI", arranged));
    EXPECT_EQ(library.document("UI"), arranged);

    // The write lands under the overrides root, not the shipped one: a
    // developer's arrangement must not edit content under version control.
    EXPECT_TRUE(std::filesystem::exists(workspace.root / "overrides" / "UI.json"));
    EXPECT_FALSE(std::filesystem::exists(workspace.root / "defaults" / "UI.json"));

    // A malformed override is ignored rather than thrown: the page falls back
    // to the shipped document, which is what it does when the file is absent.
    // Written as text on purpose: it has to be malformed on disk, which is the
    // only way to exercise the parse guard.
    {
        std::ofstream(workspace.root / "overrides" / "UI.json") << "{ not json";
    }
    EXPECT_TRUE(library.document("UI").empty());
}

TEST(EditorLayoutLibraryTest, ShippedLayoutsParseAndNameThePanelsTheyPlace)
{
    // The shipped documents are content now, so nothing type-checks them. This
    // is the one gate that a renamed or malformed file cannot slip past: each
    // must be a valid dock document that places at least one panel.
    const nlohmann::json windowRoot = EditorDockWorkspace::factoryLayout();
    ASSERT_TRUE(windowRoot.is_object()) << "Engine/Config/Layout/Editor/WindowRoot.json";
    EXPECT_FALSE(FDockContext::collectLayoutPanelKeys(windowRoot).empty());

    const nlohmann::json level = EditorDockWorkspace::factoryOwnedNestedLayout();
    ASSERT_TRUE(level.is_object()) << "Engine/Config/Layout/Editor/Level.json";
    EXPECT_FALSE(FDockContext::collectLayoutPanelKeys(level).empty());

    for (const EditorRootId rootId : {kUIEditorRootId, kMaterialEditorRootId, kScriptEditorRootId}) {
        const nlohmann::json nested = EditorDockWorkspace::factoryOwnedNestedLayoutFor(rootId);
        ASSERT_TRUE(nested.is_object()) << EditorDockWorkspace::nestedLayoutDocumentName(rootId);
        EXPECT_FALSE(FDockContext::collectLayoutPanelKeys(nested).empty())
            << EditorDockWorkspace::nestedLayoutDocumentName(rootId);
    }
}

TEST(EditorLayoutLibraryTest, AnUnbuiltWindowWritesNoArrangement)
{
    FTempLayoutRoot workspace("unbuilt");

    // The persist entry point reads the process-wide binding, so this is the
    // one case that has to install its own roots. The previous pair is put back
    // before returning: a test that leaves the process pointed at a directory
    // it then deletes would break every suite that runs after it.
    const FEditorLayoutRoots previous = EditorLayoutLibrary::get().roots();
    EditorLayoutLibrary::get().bindRoots(FEditorLayoutRoots{.defaults  = workspace.defaultsRoot(),
                                                            .overrides = workspace.overridesRoot()});
    struct FRestoreRoots
    {
        FEditorLayoutRoots roots;
        ~FRestoreRoots() { EditorLayoutLibrary::get().bindRoots(roots); }
    } restore{previous};

    // A window whose chrome was never built exports a record with no dock
    // documents. Persisting that would replace a good arrangement with an empty
    // one -- and on a first run would freeze the shipped default before the
    // user arranged anything, so a later default improvement could never land.
    EditorWindowRegistry windows;
    persistEditorWindowLayout(windows, nullptr, nullptr);
    EXPECT_FALSE(std::filesystem::exists(workspace.root / "overrides" / "Workspace.json"));
    EXPECT_TRUE(EditorLayoutLibrary::get().document(kEditorLayoutWorkspace).empty());
}

TEST(EditorLayoutLibraryTest, ShippedWorkspaceIsAnEnvelopeOfPanelBearingDockDocuments)
{
    // The shipped arrangement is what a clean checkout reads before anything is
    // arranged, so it has to stand on its own: a v5 envelope whose main record
    // carries both dock documents, each placing at least one panel.
    const FShippedLayouts shipped;
    const nlohmann::json workspace = shipped.library.document(kEditorLayoutWorkspace);
    ASSERT_TRUE(workspace.is_object()) << "Engine/Config/Layout/Editor/Workspace.json";
    EXPECT_EQ(workspace.value("version", 0), kEditorWindowLayoutVersion);

    const nlohmann::json* main = findMainEditorWindowRecord(workspace);
    ASSERT_NE(main, nullptr) << "the shipped arrangement has no window record";
    EXPECT_EQ(main->value("role", ""), "main");

    for (const char* field : {"windowRoot", "ownedNested"}) {
        ASSERT_TRUE(main->contains(field) && (*main)[field].is_object()) << field;
        EXPECT_FALSE(FDockContext::collectLayoutPanelKeys((*main)[field]).empty()) << field;
    }

    // Machine state is not part of a shipped arrangement. The read side treats a
    // record without bounds as "keep the platform's placement", so a size or a
    // monitor written here would pin the first run of every other machine to this
    // one -- which is the whole point of shipping the file.
    for (const char* field : {"bounds", "hasOrigin", "monitor", "monitorName", "maximized", "documentKey"}) {
        EXPECT_FALSE(main->contains(field)) << "shipped arrangement carries machine state: " << field;
    }
}

TEST(EditorLayoutLibraryTest, ShippedWorkspaceNamesOnlyRegisteredPanels)
{
    // The spawner registry is the only authority for which tab ids exist. The
    // loader's sanitize step drops a panel nobody registered, so a typo here would
    // silently shrink the arrangement instead of failing.
    EditorTabSpawnerRegistry spawners;
    registerBuiltinEditorTabSpawners(spawners);

    const FShippedLayouts shipped;
    const nlohmann::json workspace = shipped.library.document(kEditorLayoutWorkspace);
    const nlohmann::json* main     = findMainEditorWindowRecord(workspace);
    ASSERT_NE(main, nullptr);

    size_t checked = 0;
    for (const char* field : {"windowRoot", "ownedNested"}) {
        if (!main->contains(field) || !(*main)[field].is_object()) {
            continue;
        }
        for (const std::string& key : FDockContext::collectLayoutPanelKeys((*main)[field])) {
            EXPECT_NE(spawners.find(key), nullptr) << field << " names unregistered tab " << key;
            ++checked;
        }
    }
    EXPECT_GT(checked, 0u);
}

TEST(EditorLayoutLibraryTest, ShippedWorkspaceDockSpaceAndTreeAgree)
{
    // The dock model imports a tree and then fills its leaves from dockSpace: a
    // leaf with no record is an empty dock, a record with no leaf is dropped, and
    // a panel in two places refuses the whole import. All three parse, so only a
    // consistency check catches them.
    const FShippedLayouts shipped;
    const nlohmann::json workspace = shipped.library.document(kEditorLayoutWorkspace);
    const nlohmann::json* main     = findMainEditorWindowRecord(workspace);
    ASSERT_NE(main, nullptr);

    for (const char* field : {"windowRoot", "ownedNested"}) {
        ASSERT_TRUE(main->contains(field) && (*main)[field].is_object()) << field;
        const nlohmann::json& dock = (*main)[field];
        ASSERT_TRUE(dock.contains("tree") && dock["tree"].is_object()) << field;
        ASSERT_TRUE(dock.contains("dockSpace") && dock["dockSpace"].is_object()) << field;

        std::vector<std::string> leaves;
        std::function<void(const nlohmann::json&)> walk = [&](const nlohmann::json& node) {
            const std::string kind = node.value("kind", "");
            if (kind == "leaf" || kind == "stack") {
                leaves.push_back(node.value("id", ""));
                return;
            }
            ASSERT_EQ(kind, "split") << field;
            ASSERT_TRUE(node.contains("children") && node["children"].is_array()) << field;
            for (const nlohmann::json& child : node["children"]) {
                walk(child);
            }
        };
        walk(dock["tree"]);
        ASSERT_FALSE(leaves.empty()) << field;

        const std::unordered_set<std::string> leafSet(leaves.begin(), leaves.end());
        EXPECT_EQ(leafSet.size(), leaves.size()) << field << " repeats a leaf id";
        for (const std::string& leaf : leaves) {
            EXPECT_TRUE(dock["dockSpace"].contains(leaf)) << field << " leaf " << leaf << " has no dockSpace record";
        }
        for (auto it = dock["dockSpace"].begin(); it != dock["dockSpace"].end(); ++it) {
            EXPECT_TRUE(leafSet.contains(it.key())) << field << " dockSpace " << it.key() << " has no tree leaf";
        }

        std::unordered_set<std::string> placed;
        for (const std::string& key : FDockContext::collectLayoutPanelKeys(dock)) {
            EXPECT_TRUE(placed.insert(key).second) << field << " places " << key << " twice";
        }
    }
}

} // namespace ya
