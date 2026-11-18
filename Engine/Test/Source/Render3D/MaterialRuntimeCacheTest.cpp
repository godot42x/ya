#include "Render3D/Services/MaterialRuntimeCache.h"
#include "AssetRefTestResolver.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/DeferredDeletionQueue.h"
#include "Core/Reflection/Reflection.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "Render3D/Material/Material.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Render3D/Material/MaterialRegistration.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace ya
{
namespace
{

struct FTestFlatParams
{
    YA_REFLECT_BEGIN(FTestFlatParams)
    YA_REFLECT_FIELD(value)
    YA_REFLECT_END()

    float value = 0.0f;
};

struct TestFlatMaterial final : Material
{
    bool applyFamilyParams(const void* params, type_index_t paramsType) override
    {
        if (paramsType != type_index_v<FTestFlatParams>) {
            return false;
        }
        const auto& values = *static_cast<const FTestFlatParams*>(params);
        setLabel(std::to_string(values.value) + ":shared");
        setParamDirty();
        return true;
    }
};

class MaterialRuntimeCacheTest : public ::testing::Test
{
  protected:
    static void SetUpTestSuite()
    {
        reflection::ensureRegistryReady();
        MaterialFactory::init();
        DeferredDeletionQueue::get().init(2);
        registerBuiltinMaterialFamilies();
        std::string error;
        FMaterialFamilyRegistry::instance().registerFamily<FTestFlatParams>("test-flat", error);
        FMaterialFamilyRegistry::instance().registerFamily<FTestFlatParams>("test-other", error);
        const detail::FnMaterialFamilyCreate createTest = [](MaterialFactory& factory, const std::string& label) -> Material*
        { return factory.createMaterial<TestFlatMaterial>(label); };
        detail::registerMaterialFamilyCreator("test-flat", createTest);
        detail::registerMaterialFamilyCreator("test-other", createTest);
    }

    static void TearDownTestSuite()
    {
        MaterialRuntimeCache::clearShared();
        auto& queue = DeferredDeletionQueue::get();
        if (queue.pendingCount() != 0) {
            queue.flushAll();
        }
        if (auto* factory = MaterialFactory::get()) {
            factory->destroy();
        }
    }

    static bool bindFamily(MeshRendererComponent& renderer, std::string_view family)
    {
        FMaterialSlot slot;
        std::string   error;
        if (!slot.inPlace.setFamily(family, error)) {
            return false;
        }
        renderer.materials.push_back(std::move(slot));
        return MaterialRuntimeCache::bind(renderer);
    }
};

TEST_F(MaterialRuntimeCacheTest, BuiltinFamiliesCarryTheirBucket)
{
    auto& factory = *MaterialFactory::get();
    Material* pbr = factory.createFamilyMaterial("pbr", "bucket-pbr");
    Material* phong = factory.createFamilyMaterial("phong", "bucket-phong");
    Material* unlit = factory.createFamilyMaterial("unlit", "bucket-unlit");
    ASSERT_NE(pbr, nullptr);
    ASSERT_NE(phong, nullptr);
    ASSERT_NE(unlit, nullptr);
    EXPECT_EQ(pbr->getMaterialType().bucket, EMaterialBucket::PBR);
    EXPECT_EQ(phong->getMaterialType().bucket, EMaterialBucket::Phong);
    EXPECT_EQ(unlit->getMaterialType().bucket, EMaterialBucket::Unlit);

    // Keep the shared factory and deferred queue clean for the lifecycle test
    // that follows; destroyMaterial retires through the queue.
    factory.destroyMaterial(pbr);
    factory.destroyMaterial(phong);
    factory.destroyMaterial(unlit);
    DeferredDeletionQueue::get().flushAll();
    EXPECT_EQ(factory.getMaterialCount(), 0u);
}

TEST_F(MaterialRuntimeCacheTest, LifecycleRetiresThroughDeferredQueue)
{
    auto& factory = *MaterialFactory::get();
    auto& queue   = DeferredDeletionQueue::get();
    EXPECT_EQ(factory.getMaterialCount(), 0u);

    // 1. Family switch: the old private instance stays alive for the in-flight
    // frames, then falls exactly once.
    {
        MeshRendererComponent renderer;
        ASSERT_TRUE(bindFamily(renderer, "test-flat"));
        ASSERT_EQ(factory.getMaterialCount(), 1u);
        Material* first = renderer.getMaterial(0);
        ASSERT_NE(first, nullptr);

        std::string error;
        ASSERT_TRUE(renderer.materials[0].inPlace.setFamily("test-other", error)) << error;
        const uint64_t retiredAt = queue.currentFrame();
        ASSERT_TRUE(MaterialRuntimeCache::bind(renderer));
        EXPECT_NE(renderer.getMaterial(0), first);
        EXPECT_EQ(factory.getMaterialCount(), 2u);
        EXPECT_EQ(queue.flush(retiredAt + 2), 0u);
        EXPECT_EQ(factory.getMaterialCount(), 2u);
        EXPECT_EQ(queue.flush(retiredAt + 3), 1u);
        EXPECT_EQ(factory.getMaterialCount(), 1u);

        renderer.materials.clear();
        ASSERT_TRUE(MaterialRuntimeCache::bind(renderer));
        EXPECT_EQ(factory.getMaterialCount(), 1u);
        EXPECT_EQ(queue.flush(queue.currentFrame() + 3), 1u);
        EXPECT_EQ(factory.getMaterialCount(), 0u);
    }

    // 2. materials.clear() + bind: the bound private instance is retired.
    {
        MeshRendererComponent renderer;
        ASSERT_TRUE(bindFamily(renderer, "test-flat"));
        ASSERT_EQ(factory.getMaterialCount(), 1u);
        renderer.materials.clear();
        ASSERT_TRUE(MaterialRuntimeCache::bind(renderer));
        EXPECT_EQ(factory.getMaterialCount(), 1u);
        EXPECT_EQ(queue.flush(queue.currentFrame() + 3), 1u);
        EXPECT_EQ(factory.getMaterialCount(), 0u);
    }

    // 3. Copy assignment: the destination's old private instance is retired.
    {
        MeshRendererComponent source;
        MeshRendererComponent destination;
        ASSERT_TRUE(bindFamily(source, "test-flat"));
        ASSERT_TRUE(bindFamily(destination, "test-flat"));
        ASSERT_EQ(factory.getMaterialCount(), 2u);
        destination = source;
        EXPECT_EQ(factory.getMaterialCount(), 2u);
        EXPECT_EQ(queue.flush(queue.currentFrame() + 3), 1u);
        EXPECT_EQ(factory.getMaterialCount(), 1u);
        source.materials.clear();
        ASSERT_TRUE(MaterialRuntimeCache::bind(source));
        EXPECT_EQ(queue.flush(queue.currentFrame() + 3), 1u);
        EXPECT_EQ(factory.getMaterialCount(), 0u);
    }

    // 4. Destruction: the component destructor retires its private instance.
    {
        MeshRendererComponent renderer;
        ASSERT_TRUE(bindFamily(renderer, "test-flat"));
        ASSERT_EQ(factory.getMaterialCount(), 1u);
    }
    EXPECT_EQ(factory.getMaterialCount(), 1u);
    EXPECT_EQ(queue.flush(queue.currentFrame() + 3), 1u);
    EXPECT_EQ(factory.getMaterialCount(), 0u);
}

TEST_F(MaterialRuntimeCacheTest, SharedAssetUsesOneMaterialForBothRenderers)
{
    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    scope(&resolver);

    const std::string path     = "Mem://Shared.ya.material.json";
    const AssetId     id       = *resolver.uuidForPath(path);
    auto              document = std::make_shared<FMaterialDocument>();
    document->header           = {.type = "material", .version = 1, .uuid = id};
    std::string error;
    ASSERT_TRUE(document->material.setFamily("test-flat", error)) << error;
    ASSERT_NE(AssetTypeRegistry::get().store<FMaterialDocument>(), nullptr);
    AssetTypeRegistry::get().store<FMaterialDocument>()->registerAsset(path, document);

    MaterialAssetRef reference;
    reference.setPath(path);
    ASSERT_TRUE(reference.hasAsset());
    ASSERT_NE(reference.getShared(), nullptr);

    MeshRendererComponent first;
    MeshRendererComponent second;
    for (MeshRendererComponent* renderer : {&first, &second}) {
        FMaterialSlot slot;
        slot.asset = reference;
        renderer->materials.push_back(std::move(slot));
        ASSERT_TRUE(MaterialRuntimeCache::bind(*renderer));
        ASSERT_NE(renderer->getMaterial(0), nullptr);
    }
    EXPECT_EQ(first.getMaterial(0), second.getMaterial(0));
    Material* shared = first.getMaterial(0);
    ASSERT_NE(shared, nullptr);

    document->material.paramsAs<FTestFlatParams>()->value = 7.0f;
    AssetTypeRegistry::get().store<FMaterialDocument>()->registerAsset(path, document);
    ASSERT_TRUE(MaterialRuntimeCache::bind(first));
    EXPECT_EQ(first.getMaterial(0), shared);
    EXPECT_EQ(shared->getLabel(), "7.000000:shared");

    // A slot that carries both an asset and inline overrides is not a document
    // form, but in memory it composes as "asset base + inline overrides": the
    // inline value must win instead of being dropped by an asset-priority branch.
    {
        MeshRendererComponent overlay;
        FMaterialSlot         slot;
        slot.asset = reference;
        ASSERT_TRUE(slot.inPlace.setFamily("test-flat", error)) << error;
        slot.inPlace.paramsAs<FTestFlatParams>()->value = 3.0f;
        overlay.materials.push_back(std::move(slot));
        ASSERT_TRUE(MaterialRuntimeCache::bind(overlay));
        Material* material = overlay.getMaterial(0);
        ASSERT_NE(material, nullptr);
        EXPECT_NE(material, shared);
        EXPECT_EQ(material->getLabel(), "3.000000:shared");
    }

    AssetTypeRegistry::get().store<FMaterialDocument>()->unload(path);
}

TEST_F(MaterialRuntimeCacheTest, InPlaceParameterChangeReusesSameMaterial)
{
    MeshRendererComponent renderer;
    ASSERT_TRUE(bindFamily(renderer, "test-flat"));
    Material*        material = renderer.getMaterial(0);
    FTestFlatParams* params   = renderer.materials[0].inPlace.paramsAs<FTestFlatParams>();
    ASSERT_NE(material, nullptr);
    ASSERT_NE(params, nullptr);
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(material);

    params->value = 42.0f;
    ASSERT_TRUE(MaterialRuntimeCache::bind(renderer));

    EXPECT_EQ(renderer.getMaterial(0), material);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(renderer.getMaterial(0)), address);
    EXPECT_EQ(material->getLabel(), "42.000000:shared");
    ASSERT_EQ(renderer._runtimeParamsTypes.size(), 1u);
    ASSERT_EQ(renderer._runtimeParamsBytes.size(), 1u);
    EXPECT_EQ(renderer._runtimeParamsTypes[0], type_index_v<FTestFlatParams>);
    EXPECT_FALSE(renderer._runtimeParamsBytes[0].empty());
}

} // namespace
} // namespace ya
