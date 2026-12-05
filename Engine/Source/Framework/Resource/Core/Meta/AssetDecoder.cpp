#include "Resource/Core/Meta/AssetDecoder.h"

#include "Core/Common/Sha256.h"
#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Meta/AssetImporter.h"

#include <algorithm>

namespace ya
{
namespace
{

const AssetDecoder* findDecoder(const std::vector<AssetDecoderEntry>& decoders, std::string_view key)
{
    for (const auto& [existing, decoder] : decoders) {
        if (existing == key && decoder) {
            return &decoder;
        }
    }
    return nullptr;
}

} // namespace

AssetDecoderRegistry& AssetDecoderRegistry::get()
{
    static AssetDecoderRegistry registry;
    return registry;
}

void AssetDecoderRegistry::registerFormatDecoder(std::string format, AssetDecoder decoder)
{
    if (format.empty() || !decoder) return;
    std::lock_guard lock(_mutex);
    for (auto& [existing, existingDecoder] : _formatDecoders) {
        if (existing == format) {
            existingDecoder = std::move(decoder);
            return;
        }
    }
    _formatDecoders.push_back({std::move(format), std::move(decoder)});
}

void AssetDecoderRegistry::registerTypeDecoder(std::string typeName, AssetDecoder decoder)
{
    if (typeName.empty() || !decoder) return;
    std::lock_guard lock(_mutex);
    for (auto& [existing, existingDecoder] : _typeDecoders) {
        if (existing == typeName) {
            existingDecoder = std::move(decoder);
            return;
        }
    }
    _typeDecoders.push_back({std::move(typeName), std::move(decoder)});
}

AssetSlotHandle AssetDecoderRegistry::decode(const AssetRecord& record, std::string_view sourcePath,
                                             bool bPackaged, std::string& error) const
{
    error.clear();
    // Keep the loaded manifest alive across decoder(request): request.product
    // points directly into manifest.products.
    FDerivedCurrent     current;
    FDerivedManifest    manifest;
    FAssetDecodeRequest request;
    request.record                = &record;
    request.effectiveSettingsHash = std::to_string(record.meta.settingsHash());
    request.payloadPath           = std::filesystem::path(sourcePath);
    request.sourcePath            = std::string(sourcePath);

    const bool bHasImporter = AssetImporterRegistry::get().find(record.type) != nullptr;
    std::string format      = bPackaged ? record.packagedFormat : std::string{};
    // Engine builtins exist in both development and packaged catalogs and have
    // no source file or Derived generation. Their fixed format decodes in both.
    if (record.packagedFormat == "builtin") {
        format = record.packagedFormat;
    }
    if (bPackaged && format.empty()) {
        error = "packaged asset '" + record.uuid.toString() + "' has no product format";
        return {};
    }

    if (!bPackaged) {
        DerivedCache cache;
        const AssetId cacheOwner = record.ownerUuid.isNil() ? record.uuid : record.ownerUuid;
        bool loaded = false;
        {
            YA_PROFILE_SCOPE("AssetDecoder::loadManifest");
            loaded = cache.loadManifest(cacheOwner, current, manifest, error);
        }
        if (!loaded) {
            // Only a source type with no producer may fall through to its
            // transitional type decoder (Model before P7). A type with an
            // importer must have a current Derived generation.
            if (bHasImporter) {
                if (error.empty()) {
                    error = "no Derived generation for '" + record.uuid.toString() + "'";
                }
                error += "; run ./ya asset import --all";
                return {};
            }
            error.clear();
        }
        else {
            const auto product = manifest.products.find(record.uuid.toString());
            if (product == manifest.products.end()) {
                if (bHasImporter) {
                    error = "Derived manifest for '" + record.uuid.toString() +
                            "' has no product; run ./ya asset import --all";
                    return {};
                }

            }
            else {
                request.product = &product->second;
                format          = product->second.format;
                std::filesystem::path productFile;
                if (!cache.productPath(cacheOwner, current, product->second, productFile,
                                       request.bSource, error)) {
                    return {};
                }
                request.payloadPath = request.bSource ? request.payloadPath : productFile;
                if (request.bSource) {
                    std::string digestError;
                    std::filesystem::path hashPath(sourcePath);
                    if (std::string(sourcePath).find("://") != std::string::npos) {
                        // translatePath returns a filesystem path; MSVC rejects the implicit
                        // path->string conversion that other standard libraries accepted.
                        const std::string translated =
                            VirtualFileSystem::get()->translatePath(std::string(sourcePath)).string();
                        if (!translated.empty()) {
                            hashPath = translated;
                        }
                    }
                    const std::string actual =
                        sha256::prefixed(sha256::digestFile(hashPath, digestError));
                    const bool matched = std::any_of(manifest.inputs.begin(), manifest.inputs.end(),
                                                     [&actual](const FDerivedInput& input)
                                                     { return input.sha256 == actual; });
                    if (!matched) {
                        error = "stale Derived generation: source '" + std::string(sourcePath) +
                                "' changed; run ./ya asset import --all";
                        return {};
                    }
                }
            }
        }
    }

    // Decoders can decode nested documents (a material references textures,
    // which reference their own products), so the registry lock only guards the
    // lookup and must never be held while a decoder runs.
    AssetDecoder decoder;
    {
        std::lock_guard lock(_mutex);
        const AssetDecoder* found = nullptr;
        if (!format.empty()) {
            found = findDecoder(_formatDecoders, format);
            if (found == nullptr) {
                error = "no decoder registered for format '" + format + "'";
                return {};
            }
        }
        else if (!bHasImporter) {
            found = findDecoder(_typeDecoders, record.type);
            if (found == nullptr) {
                // Reaching here means the record produced no Derived generation or product and no
                // importer claimed its type. Naming the decoder registry for that sent today's
                // search to the loader while the missing step was the import.
                error = "asset '" + record.uuid.toString() + "' (type '" + record.type +
                        "') has no Derived product and no type decoder; run ./ya asset import --all";
                return {};
            }
        }
        else {
            error = "asset type '" + record.type + "' has no Derived product format";
            return {};
        }
        decoder = *found;
    }
    const std::string decodeScope = "AssetDecoder::Run/" + (format.empty() ? record.type : format);
    YA_PROFILE_SCOPE(decodeScope.c_str());
    return decoder(request);
}

} // namespace ya
