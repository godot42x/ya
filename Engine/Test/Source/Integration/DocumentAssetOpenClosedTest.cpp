// A document asset that the engine has never heard of. Registration is the
// only hook: no AssetManager method, no resolver virtual, no editor enum.

#include "Core/Common/AssetDocumentManager.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/AssetRefTemplate.h"
#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "GameEditor/UI/Dialogs/EditorFilePicker.h"
#include "Resource/AssetManager.h"
#include "AssetRefTestResolver.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace ya
{
namespace
{

struct ToyDocument
{
    int32_t value = 0;
};

struct ToyDocumentRef : AssetRef<ToyDocument>
{
    YA_REFLECT_BEGIN(ToyDocumentRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    ToyDocumentRef() = default;
    explicit ToyDocumentRef(const std::string& path) : AssetRef<ToyDocument>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "ToyDocument",
            .displayName  = "Select Toy",
            .extensions   = {".toy.json"},
            .refType      = type_index_v<ToyDocumentRef>,
            .resourceType = type_index_v<ToyDocument>,
        };
    }
};

struct ToyDocumentTraits
{
    static std::shared_ptr<ToyDocument> parse(const std::string& text, std::string& error)
    {
        if (text != "ok") {
            error = "bad toy";
            return nullptr;
        }
        auto document   = std::make_shared<ToyDocument>();
        document->value = 1;
        return document;
    }

    static void logCannotRead(const std::string& path)
    {
        YA_CORE_ERROR("ToyDocument: cannot read '{}'", path);
    }

    static void logInvalid(const std::string& path, const std::string& error)
    {
        YA_CORE_ERROR("ToyDocument: '{}' is not valid: {}", path, error);
    }
};

struct ToyDocumentRegistration
{
    ToyDocumentRegistration()
    {
        AssetTypeRegistry::registerDocument<ToyDocument, ToyDocumentTraits, ToyDocumentRef>();
    }
};

const ToyDocumentRegistration g_toyDocumentRegistration;

// Path<->id resolver for Core-only tests: document stores are path keyed, so a
// ref built from a path resolves through this instead of the content scanner.
struct FPathAssetRefResolver final : IAssetRefResolver
{
    mutable std::map<std::string, AssetId> pathToId;
    mutable std::map<AssetId, std::string> idToPath;

    AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
    {
        const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
        if (!desc || desc->store == nullptr) {
            return {};
        }
        const std::optional<std::string> path = pathForUuid(id);
        return path ? desc->store->acquireErased(*path) : AssetSlotHandle{};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        const auto it = idToPath.find(id);
        if (it == idToPath.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        const auto it = pathToId.find(path);
        if (it != pathToId.end()) {
            return it->second;
        }
        const AssetId id = AssetId::generate();
        pathToId[path] = id;
        idToPath[id]   = path;
        return id;
    }
};

class DocumentAssetOpenClosedTest : public ::testing::Test
{
  protected:
    FPathAssetRefResolver      pathResolver;
    const IAssetRefResolver*   previousResolver = nullptr;

    void SetUp() override
    {
        if (!VirtualFileSystem::get()) {
            VirtualFileSystem::init();
        }
        previousResolver = getAssetRefResolver();
        setAssetRefResolver(&pathResolver);
        AssetManager::get()->clearCache();
    }

    void TearDown() override
    {
        if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
            vfs->unmount("YaToyTest");
        }
        AssetManager::get()->clearCache();
        setAssetRefResolver(previousResolver);
    }
};

TEST_F(DocumentAssetOpenClosedTest, RegisteredRefSharesASlotAndRejectsABadDocument)
{
    auto* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    const auto dir = std::filesystem::temp_directory_path() / "ya-toy-document-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    vfs->unmount("YaToyTest");
    vfs->mount("YaToyTest", dir);
    vfs->saveToFile("YaToyTest://bad.toy.json", "nope");

    ToyDocumentRef first("YaToyTest://bad.toy.json");
    EXPECT_TRUE(test::writesIdentity(first));
    ToyDocumentRef second("YaToyTest://bad.toy.json");
    ASSERT_NE(first._handle, nullptr);
    EXPECT_EQ(first._handle, second._handle);
    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Failed);
    EXPECT_FALSE(first.isLoaded());

    auto        document = std::make_shared<ToyDocument>();
    document->value      = 7;
    auto* store          = AssetTypeRegistry::get().store<ToyDocument>();
    ASSERT_NE(store, nullptr);
    store->registerAsset("toy-shared", document);
    ToyDocumentRef ready("toy-shared");
    EXPECT_TRUE(test::writesIdentity(ready));
    ToyDocumentRef readyCopy("toy-shared");
    EXPECT_EQ(ready._handle, readyCopy._handle);
    EXPECT_EQ(ready.getResolveState(), EAssetResolveState::Ready);
    ASSERT_NE(ready.get(), nullptr);
    EXPECT_EQ(ready.get()->value, 7);

    std::filesystem::remove_all(dir);
}

TEST_F(DocumentAssetOpenClosedTest, AggregatesCoverTheRegisteredStore)
{
    auto* store = AssetTypeRegistry::get().store<ToyDocument>();
    ASSERT_NE(store, nullptr);

    auto document   = std::make_shared<ToyDocument>();
    document->value = 3;
    store->registerAsset("ProjectContent://Toys/held.toy.json", document);
    ToyDocumentRef held("ProjectContent://Toys/held.toy.json");
    EXPECT_TRUE(test::writesIdentity(held));
    ASSERT_EQ(held.getResolveState(), EAssetResolveState::Ready);

    AssetManager::get()->unload("ProjectContent://Toys/held.toy.json");
    EXPECT_EQ(held.getResolveState(), EAssetResolveState::Failed);
    EXPECT_FALSE(store->isLoaded("ProjectContent://Toys/held.toy.json"));

    store->registerAsset("ProjectContent://Toys/stale.toy.json", document);
    ToyDocumentRef stale("ProjectContent://Toys/stale.toy.json");
    const auto     staleSlot = stale._handle;
    AssetManager::get()->invalidate("ProjectContent://Toys/stale.toy.json");
    EXPECT_EQ(stale._handle, staleSlot);
    EXPECT_EQ(stale.getResolveState(), EAssetResolveState::Ready);
    ToyDocumentRef fresh("ProjectContent://Toys/stale.toy.json");
    EXPECT_NE(fresh._handle, staleSlot);
    EXPECT_EQ(fresh.getResolveState(), EAssetResolveState::Failed);

    {
        auto unused   = std::make_shared<ToyDocument>();
        unused->value = 1;
        store->registerAsset("toy-unused", unused);
    }
    EXPECT_TRUE(store->isLoaded("toy-unused"));
    AssetManager::get()->collectUnused();
    EXPECT_FALSE(store->isLoaded("toy-unused"));

    store->registerAsset("toy-cleared", document);
    ToyDocumentRef cleared("toy-cleared");
    const auto     clearedSlot = cleared._handle;
    AssetManager::get()->clearCache();
    EXPECT_EQ(cleared.getResolveState(), EAssetResolveState::Failed);
    EXPECT_FALSE(store->isLoaded("toy-cleared"));
    ToyDocumentRef afterClear("toy-cleared");
    EXPECT_NE(afterClear._handle, clearedSlot);
}

TEST_F(DocumentAssetOpenClosedTest, RegistryKnowsTheRefAndBuildsAPickerRequest)
{
    EXPECT_TRUE(isAssetRefType(ya::type_index_v<ToyDocumentRef>));
    const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByPath("ProjectContent://Toys/hero.toy.json");
    ASSERT_TRUE(desc.has_value());
    EXPECT_EQ(desc->name, "ToyDocument");
    EXPECT_EQ(desc->displayName, "Select Toy");
    ASSERT_EQ(desc->extensions.size(), 1u);
    EXPECT_EQ(desc->extensions[0], ".toy.json");
    EXPECT_EQ(desc->refType, ya::type_index_v<ToyDocumentRef>);

    const FEditorFilePickerRequest request = makeAssetPickerRequest(*desc, "Content/Toys", {});
    EXPECT_EQ(request.title, "Select Toy");
    ASSERT_EQ(request.extensions.size(), 1u);
    EXPECT_EQ(request.extensions[0], ".toy.json");
    EXPECT_EQ(request.currentPath, "Content/Toys");
}

} // namespace
} // namespace ya
