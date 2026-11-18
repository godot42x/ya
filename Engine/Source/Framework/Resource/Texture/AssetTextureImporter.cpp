#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Core/Meta/AssetImportSettings.h"
#include "Resource/Core/Meta/AssetSlotSource.h"
#include "Resource/AssetManager.h"
#include "Resource/Texture/AssetTextureInternal.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Log.h"
#include "Core/TypeIndex.h"

#include <filesystem>
#include <memory>
#include <string>

namespace ya
{
namespace
{
constexpr uint32_t kTextureImporterVersion = 1;

class TextureAssetImporter final : public IAssetImporter
{
  public:
    [[nodiscard]] std::string_view typeName() const override { return "Texture"; }
    [[nodiscard]] uint32_t         version() const override { return kTextureImporterVersion; }
    [[nodiscard]] type_index_t     settingsType() const override
    {
        return type_index_v<FTextureImportSettings>;
    }

    bool import(FAssetImportContext& context, std::string& error) const override
    {
        const std::filesystem::path source = context.asset.sourcePath;
        // One authority for source-header legality: the same probe the runtime
        // uses decides whether an importer may claim this texture. It already
        // covers libktx headers and stbi_info, including DDS/KTX magic.
        const AssetManager::TextureSourceInfo info =
            AssetManager::inspectTextureSource(source.string());
        if (!info.isValid()) {
            error = "texture header is not readable: " + source.string();
            return false;
        }
        if (!context.addInput(source, context.sourceSpelling, error)) return false;
        return context.addProduct(context.asset.uuid,
                                  FDerivedProduct{
                                      .label = "",
                                      .kind = "Texture",
                                      .format = "image-v1",
                                      .file = "@source",
                                      .entry = 0,
                                  },
                                  error);
    }
};

struct TextureImporterRegistrar
{
    TextureImporterRegistrar()
    {
        AssetImporterRegistry::get().registerImporter(std::make_unique<TextureAssetImporter>());
    }
};

TextureImporterRegistrar g_textureImporterRegistrar;

AssetSlotHandle decodeTexture(const FAssetDecodeRequest& request)
{
    if (request.record == nullptr) {
        return {};
    }
    AssetManager* manager = AssetManager::get();
    if (manager == nullptr) {
        YA_CORE_ERROR("AssetTextureDecoder: AssetManager is not running");
        return {};
    }
    AssetManager::TextureLoadRequest load;
    load.filepath              = request.payloadPath.string();
    load.sourcePath            = request.sourcePath;
    load.assetId               = request.record->uuid;
    load.effectiveSettingsHash = AssetManager::effectiveTextureSettingsHash(request.record->meta);
    load.colorSpace            = asset_manager_texture_detail::textureColorSpaceFromMeta(request.record->meta);
    return manager->loadTexture(load);
}

class TextureSlotSource final : public IAssetSlotSource
{
  public:
    AssetSlotHandle acquire(const AssetRecord& record, const std::string& sourcePath, bool bPackaged,
                            std::string& error) override
    {
        AssetManager* manager = AssetManager::get();
        if (manager == nullptr) {
            error = "AssetManager is not running";
            return {};
        }
        return manager->acquireTextureAsset(record, sourcePath, bPackaged, error);
    }
};

TextureSlotSource g_textureSlotSource;

struct TextureSlotSourceRegistrar
{
    TextureSlotSourceRegistrar()
    {
        AssetTypeRegistry::get().setRuntimeSource(type_index_v<Texture>, &g_textureSlotSource);
    }
};

TextureSlotSourceRegistrar g_textureSlotSourceRegistrar;

struct ImageDecoderRegistrar
{
    ImageDecoderRegistrar()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("image-v1", &decodeTexture);
    }
};

ImageDecoderRegistrar g_imageDecoderRegistrar;
} // namespace
} // namespace ya
