#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetImporter.h"

#include "Core/Log.h"
#include "Core/Os/File.h"

#include "stb/stb_image.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <string>

namespace ya
{
namespace
{
constexpr uint32_t kTextureImporterVersion = 1;

std::string lowerExtension(const std::string& path)
{
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string extension = path.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return extension;
}

bool hasCompressedHeader(const std::filesystem::path& path, const std::string& extension, std::string& error)
{
    std::string bytes;
    std::string readError;
    if (Os::readFile(path, bytes, readError) != Os::EFileReadResult::Read) {
        error = "cannot read texture '" + path.string() + "': " + readError;
        return false;
    }
    if (extension == ".dds") {
        if (bytes.size() >= 4 && bytes.compare(0, 4, "DDS ") == 0) return true;
    } else if (extension == ".ktx") {
        static constexpr unsigned char kKtx1[] = {0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
        if (bytes.size() >= sizeof(kKtx1) && std::equal(kKtx1, kKtx1 + sizeof(kKtx1), bytes.begin())) return true;
    } else if (extension == ".ktx2") {
        static constexpr unsigned char kKtx2[] = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n'};
        if (bytes.size() >= sizeof(kKtx2) && std::equal(kKtx2, kKtx2 + sizeof(kKtx2), bytes.begin())) return true;
    }
    error = "compressed texture header is invalid for '" + path.string() + "'";
    return false;
}

class TextureAssetImporter final : public IAssetImporter
{
  public:
    [[nodiscard]] std::string_view typeName() const override { return "Texture"; }
    [[nodiscard]] uint32_t         version() const override { return kTextureImporterVersion; }

    bool import(FAssetImportContext& context, std::string& error) const override
    {
        const std::filesystem::path source = context.asset.sourcePath;
        const std::string extension = lowerExtension(source.string());
        if (extension == ".dds" || extension == ".ktx" || extension == ".ktx2") {
            if (!hasCompressedHeader(source, extension, error)) return false;
        } else {
            int width = 0;
            int height = 0;
            int channels = 0;
            if (!stbi_info(source.string().c_str(), &width, &height, &channels) || width <= 0 || height <= 0) {
                error = "texture header is not readable: " + source.string();
                return false;
            }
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

struct ImageDecoderRegistrar
{
    ImageDecoderRegistrar()
    {
        AssetDecoderRegistry::get().registerDecoder(
            "image-v1", [](const FDerivedProduct&, const std::filesystem::path& input,
                           std::filesystem::path& output, std::string& error) {
                if (input.empty() || !std::filesystem::is_regular_file(input)) {
                    error = "image-v1 input is missing: " + input.string();
                    return false;
                }
                output = input;
                return true;
            });
    }
};

ImageDecoderRegistrar g_imageDecoderRegistrar;
} // namespace
} // namespace ya
