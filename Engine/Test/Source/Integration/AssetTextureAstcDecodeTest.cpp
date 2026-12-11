// A device without ASTC must get the real texels, not a placeholder: libktx decodes the blocks on
// the CPU and the payload uploads as RGBA8. These cases pin the decision, the decode, the colour
// space the decode follows, and the parity switch that makes every backend decode.

#include "Resource/AssetManager.h"
#include "Resource/Texture/AssetTextureInternal.h"
#include "RHI/Render.h"
#include "TestSource.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <string>

namespace ya
{
namespace
{

// Bonza's textures ship as KTX2 ASTC: the concrete floor is 5x5 SRGB, the normal map 5x5 UNORM.
constexpr const char* kAstcSrgbPath =
    "Engine/ThirdParty/Vulkan-Samples-Assets/scenes/bonza/T_ConcreteFloor_D.ktx";
constexpr const char* kAstcUnormPath =
    "Engine/ThirdParty/Vulkan-Samples-Assets/scenes/bonza/T_Normal.ktx";

/// Answers format support from one switch: an ASTC-capable device or one that only takes RGBA8.
class FormatProbeRender final : public IRender
{
  public:
    bool astcSupported = false;

    [[nodiscard]] bool isTextureFormatSupported(EFormat::T format, EImageUsage::T usage) const override
    {
        (void)usage;
        if (format >= EFormat::ASTC_4x4_UNORM_BLOCK && format <= EFormat::ASTC_10x10_SRGB_BLOCK) {
            return astcSupported;
        }
        return format == EFormat::R8G8B8A8_UNORM || format == EFormat::R8G8B8A8_SRGB;
    }

    void destroy() override {}
    void setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    [[nodiscard]] std::shared_ptr<ShaderStorage> getShaderStorage() override { return nullptr; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>&) override {}
    void waitIdle() override {}
    CommandBuffer* beginIsolateCommands(const std::string&) override { return nullptr; }
    void endIsolateCommands(CommandBuffer*) override {}
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    void submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&,
                       void* = nullptr) override
    {
    }
    void* createSemaphore(const char* = nullptr) override { return nullptr; }
    void destroySemaphore(void*) override {}
};

class AssetTextureAstcDecodeTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        _manager           = AssetManager::get();
        _previousRender    = _manager->getRender();
        _manager->setRender(&_render);
    }

    void TearDown() override
    {
        _manager->setRender(_previousRender);
        unsetCpuDecode();
    }

    static void setCpuDecode(const char* value)
    {
#ifdef _WIN32
        _putenv_s("YA_TEXTURE_CPU_DECODE", value);
#else
        setenv("YA_TEXTURE_CPU_DECODE", value, 1);
#endif
    }

    static void unsetCpuDecode()
    {
#ifdef _WIN32
        _putenv_s("YA_TEXTURE_CPU_DECODE", "");
#else
        unsetenv("YA_TEXTURE_CPU_DECODE");
#endif
    }

    static AssetManager::ResolvedTextureImportSettings resolve(const char* relativePath)
    {
        const std::string absolute = (ya::test::repoRoot() / relativePath).string();
        return AssetManager::get()->resolveTextureImportSettings(
            absolute, AssetManager::ETextureColorSpace::SRGB);
    }

    FormatProbeRender _render;
    AssetManager*     _manager        = nullptr;
    IRender*          _previousRender = nullptr;
};

size_t rgbaChainBytes(uint32_t width, uint32_t height, uint32_t mipLevels)
{
    size_t total = 0;
    for (uint32_t level = 0; level < mipLevels; ++level) {
        total += static_cast<size_t>(std::max(1u, width >> level)) *
                 std::max(1u, height >> level) * 4;
    }
    return total;
}

} // namespace

TEST_F(AssetTextureAstcDecodeTest, DeviceWithoutAstcDecodesInsteadOfSubstitutingAPlaceholder)
{
    _render.astcSupported = false;

    const auto settings = resolve(kAstcSrgbPath);
    ASSERT_EQ(settings.uploadStrategy, AssetManager::ETextureUploadStrategy::DecodeAstc)
        << settings.diagnostic;
    EXPECT_EQ(settings.resolvedFormat, EFormat::R8G8B8A8_SRGB);
    EXPECT_EQ(settings.resolvedChannels, 4u);
    EXPECT_EQ(settings.payloadType, AssetManager::ETexturePayloadType::U8);

    const auto block = asset_manager_texture_detail::decodeTextureToMemory(settings);
    EXPECT_TRUE(block.error.empty()) << block.error;
    EXPECT_EQ(block.format, EFormat::R8G8B8A8_SRGB);
    EXPECT_EQ(block.channels, 4u);
    EXPECT_EQ(block.payloadType, AssetManager::ETexturePayloadType::U8);
    ASSERT_GT(block.mipLevels, 1u) << "the container carries a mip chain; the decode must keep it";
    EXPECT_EQ(block.bytes.size(), rgbaChainBytes(block.width, block.height, block.mipLevels))
        << "a decoded payload is one RGBA8 texel per pixel on every level, not ASTC blocks";
}

TEST_F(AssetTextureAstcDecodeTest, DeviceWithAstcStillUploadsTheCompressedPayload)
{
    _render.astcSupported = true;

    const auto settings = resolve(kAstcSrgbPath);
    ASSERT_EQ(settings.uploadStrategy, AssetManager::ETextureUploadStrategy::Direct)
        << settings.diagnostic;
    EXPECT_EQ(settings.resolvedFormat, EFormat::ASTC_5x5_SRGB_BLOCK);
    EXPECT_EQ(settings.payloadType, AssetManager::ETexturePayloadType::CompressedBytes);

    const auto block = asset_manager_texture_detail::decodeTextureToMemory(settings);
    EXPECT_TRUE(block.error.empty()) << block.error;
    EXPECT_EQ(block.format, EFormat::ASTC_5x5_SRGB_BLOCK);
    EXPECT_EQ(block.payloadType, AssetManager::ETexturePayloadType::CompressedBytes);
    EXPECT_LT(block.bytes.size(), static_cast<size_t>(block.width) * block.height * 4)
        << "the compressed payload stays compressed when the device can sample it";
}

TEST_F(AssetTextureAstcDecodeTest, DecodeKeepsTheImporterColourSpaceNotTheContainerLabel)
{
    _render.astcSupported = false;

    // The container is ASTC 5x5 UNORM. The decode follows the resolved import colour space, so an
    // import that says sRGB must produce an sRGB RGBA8 payload, and one that says linear a UNORM one.
    auto settings = resolve(kAstcUnormPath);
    ASSERT_EQ(settings.uploadStrategy, AssetManager::ETextureUploadStrategy::DecodeAstc)
        << settings.diagnostic;

    settings.colorSpace = AssetManager::ETextureColorSpace::SRGB;
    const auto srgb = asset_manager_texture_detail::decodeTextureToMemory(settings);
    EXPECT_TRUE(srgb.error.empty()) << srgb.error;
    EXPECT_EQ(srgb.format, EFormat::R8G8B8A8_SRGB);

    settings.colorSpace = AssetManager::ETextureColorSpace::Linear;
    const auto linear = asset_manager_texture_detail::decodeTextureToMemory(settings);
    EXPECT_TRUE(linear.error.empty()) << linear.error;
    EXPECT_EQ(linear.format, EFormat::R8G8B8A8_UNORM);
}

TEST_F(AssetTextureAstcDecodeTest, CpuDecodeSwitchForcesTheSamePayloadOnAnAstcDevice)
{
    _render.astcSupported = true;
    setCpuDecode("1");

    const auto settings = resolve(kAstcSrgbPath);
    ASSERT_EQ(settings.uploadStrategy, AssetManager::ETextureUploadStrategy::DecodeAstc)
        << settings.diagnostic;
    EXPECT_EQ(settings.resolvedFormat, EFormat::R8G8B8A8_SRGB);

    const auto block = asset_manager_texture_detail::decodeTextureToMemory(settings);
    EXPECT_TRUE(block.error.empty()) << block.error;
    EXPECT_EQ(block.format, EFormat::R8G8B8A8_SRGB);
}

} // namespace ya
