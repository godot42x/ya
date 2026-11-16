#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Core/Meta/AssetImportSettings.h"
#include "Resource/AssetManager.h"

#include "Core/Log.h"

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
    load.assetId               = request.record->uuid;
    load.effectiveSettingsHash = request.effectiveSettingsHash;
    return manager->loadTexture(load);
}

struct ImageDecoderRegistrar
{
    ImageDecoderRegistrar()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("image-v1", &decodeTexture);
        // Packaged assets resolve their payload directly from the package
        // source path; no Derived manifest exists to name a format.
        AssetDecoderRegistry::get().registerTypeDecoder("Texture", &decodeTexture);
    }
};

ImageDecoderRegistrar g_imageDecoderRegistrar;
} // namespace
} // namespace ya
