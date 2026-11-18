#include "Resource/Core/Meta/AssetImport.h"
#include "Resource/Core/Meta/AssetImportSettings.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/Sha256.h"
#include "Core/Log.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/Os/File.h"
#include "Core/Os/OsProcessLock.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <string_view>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <thread>

namespace ya
{
namespace fs = std::filesystem;
namespace
{

bool validateTextureSettings(const nlohmann::json& settings, std::string& error)
{
    const auto validateEnum = [&](const char* field, std::initializer_list<std::string_view> allowed) {
        const auto it = settings.find(field);
        if (it == settings.end() || it->is_null()) {
            return true;
        }
        if (!it->is_string()) {
            error = std::string("texture setting '") + field + "' must be a string";
            return false;
        }
        const std::string value = it->get<std::string>();
        if (value.empty()) {
            return true;
        }
        for (std::string_view candidate : allowed) {
            if (value == candidate) {
                return true;
            }
        }
        error = std::string("unknown texture setting '") + field + "' value '" + value + "'";
        return false;
    };

    if (!validateEnum("colorSpace", {"srgb", "linear", "auto"}) ||
        !validateEnum("sourceKind", {"auto", "ldr", "hdr", "data", "compressed"}) ||
        !validateEnum("decodePrecision", {"auto", "u8", "f16", "f32"}) ||
        !validateEnum("channelPolicy", {"force_rgba", "preserve"}) ||
        !validateEnum("preferredFormat", {"auto", "r8_unorm", "r8g8_unorm", "r8g8b8a8_unorm",
                                           "r8g8b8a8_srgb", "r32_sfloat", "r16g16b16a16_sfloat"})) {
        return false;
    }
    return true;
}

bool normalizeImporterSettings(type_index_t type, nlohmann::json& settings, std::string& error)
{
    if (type == 0) {
        return true;
    }
    if (!settings.is_object()) {
        error = "importer settings must be a JSON object";
        return false;
    }
    Class* cls = ClassRegistry::instance().getClass(type);
    if (cls == nullptr) {
        error = "importer settings class is not registered";
        return false;
    }
    const ResolvedMembers members = cls->resolveMembers();
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        if (it.key() == "__base__") {
            continue;
        }
        if (members.properties.find(it.key()) == members.properties.end()) {
            error = "unknown importer setting '" + it.key() + "'";
            return false;
        }
    }
    if (!cls->canCreateInstance()) {
        error = "importer settings class has no default constructor";
        return false;
    }
    void* instance = cls->createInstance();
    if (instance == nullptr) {
        error = "cannot create importer settings instance";
        return false;
    }
    ReflectionSerializer::deserializeByRuntimeReflection(instance, type, settings, cls->name);
    settings = ReflectionSerializer::serializeByRuntimeReflection(instance, type);
    cls->destroyInstance(instance);
    return validateTextureSettings(settings, error);
}

} // namespace

bool normalizeImportSettings(type_index_t type, nlohmann::json& settings, std::string& error)
{
    return normalizeImporterSettings(type, settings, error);
}

AssetId FAssetImportContext::claimSubasset(const std::string& label)
{
    claimedLabels.insert(label);
    if (const auto existing = subassets.find(label); existing != subassets.end()) {
        return existing->second;
    }
    AssetId uuid = AssetId::generate();
    subassets.emplace(label, uuid);
    return uuid;
}

AssetId FAssetImportContext::effectiveMaterialUuid(const std::string& materialLabel)
{
    const AssetId imported = claimSubasset(materialLabel);
    if (const auto remapped = remap.find(materialLabel); remapped != remap.end()) {
        return remapped->second.uuid;
    }
    return imported;
}

bool FAssetImportContext::addInput(const fs::path& file, std::string spelling, std::string& error)
{
    error.clear();
    if (spelling.empty()) {
        spelling = file.generic_string();
    }
    const std::string digest = sha256::digestFile(file, error);
    if (digest.empty()) {
        error = "cannot hash input '" + file.string() + "': " + error;
        return false;
    }
    inputs.push_back({std::move(spelling), sha256::prefixed(digest)});
    return true;
}

bool FAssetImportContext::addProduct(const AssetId& productUuid, FDerivedProduct product, std::string& error)
{
    if (product.file != "@source") {
        const fs::path file(product.file);
        if (file.is_absolute() || file.generic_string() != file.lexically_normal().generic_string() ||
            product.file.find("..") != std::string::npos) {
            error = "product file escapes the generation: " + product.file;
            return false;
        }
    }
    products[productUuid.toString()] = std::move(product);
    return true;
}

fs::path FAssetImportContext::productPath(std::string_view relative) const
{
    return (stagingDir / fs::path(relative)).lexically_normal();
}

bool FAssetImportContext::writeProduct(std::string_view relative, std::string_view bytes, std::string& error) const
{
    error.clear();
    const fs::path path = productPath(relative);
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "cannot create product directory: " + ec.message();
        return false;
    }
    if (Os::writeFileAtomically(path, bytes, error) != Os::EFileWriteResult::Written) {
        if (error.empty()) error = "cannot write product '" + path.string() + "'";
        return false;
    }
    return true;
}

AssetImporterRegistry& AssetImporterRegistry::get()
{
    static AssetImporterRegistry registry;
    return registry;
}

void AssetImporterRegistry::registerImporter(std::unique_ptr<IAssetImporter> importer)
{
    if (!importer) return;
    std::lock_guard lock(_mutex);
    for (const std::unique_ptr<IAssetImporter>& existing : _importers) {
        if (existing->typeName() == importer->typeName()) {
            YA_CORE_WARN("AssetImporterRegistry: replacing importer for type '{}'",
                         std::string(importer->typeName()));
        }
    }
    for (std::unique_ptr<IAssetImporter>& existing : _importers) {
        if (existing->typeName() == importer->typeName()) {
            existing = std::move(importer);
            return;
        }
    }
    _importers.push_back(std::move(importer));
}

const IAssetImporter* AssetImporterRegistry::find(std::string_view type) const
{
    auto lower = [](std::string_view value) {
        std::string result(value);
        std::transform(result.begin(), result.end(), result.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return result;
    };
    const std::string wanted = lower(type);
    std::lock_guard lock(_mutex);
    for (const std::unique_ptr<IAssetImporter>& importer : _importers) {
        if (lower(importer->typeName()) == wanted) return importer.get();
    }
    return nullptr;
}

FAssetImportResult AssetImportService::importAsset(const AssetRecord& record, std::string sourceSpelling,
                                                   const DerivedCache& cache, bool force,
                                                   const AssetRegistry* registry)
{
    FAssetImportResult result;
    static std::mutex  processMutex;
    std::lock_guard<std::mutex> processLock(processMutex);

    const IAssetImporter* importer = AssetImporterRegistry::get().find(record.type);
    // Native documents keep their source file as the product; they never run
    // through an importer or write a meaningless Derived generation.
    if (importer == nullptr) {
        result.bSkipped = true;
        return result;
    }
    if (!record.hasSource || record.sourcePath.empty()) {
        result.error = "asset has no source file";
        return result;
    }

    Os::ProcessLock lock;
    uint32_t ownerPid = 0;
    bool acquired = false;
    for (int attempt = 0; attempt < 600; ++attempt) {
        if (lock.tryAcquire("asset-import:" + record.uuid.toString(), ownerPid)) {
            acquired = true;
            break;
        }
        if (attempt == 0) {
            YA_CORE_INFO("AssetImport: waiting for another process importing {}", record.uuid.toString());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!acquired) {
        result.error = "timed out waiting for asset-import:" + record.uuid.toString() +
                       (ownerPid != 0 ? " (pid=" + std::to_string(ownerPid) + ")" : "");
        return result;
    }

    std::string error;
    const fs::path staging = cache.createStaging(record.uuid, error);
    if (staging.empty()) {
        result.error = error;
        return result;
    }

    bool keepStaging = false;
    do {
        FAssetImportContext context(record, staging, sourceSpelling, registry);
        if (!normalizeImportSettings(importer->settingsType(), context.settings, error)) {
            result.error = error;
            break;
        }
        if (!importer->import(context, error)) {
            result.error = error.empty() ? "importer failed" : error;
            break;
        }
        if (context.products.empty()) {
            result.error = "importer produced no products";
            break;
        }

        AssetMeta updatedMeta = record.meta;
        for (const auto& [label, uuid] : record.meta.subassets) {
            if (!context.claimedLabels.contains(label)) {
                context.retired.emplace(label, uuid);
                context.subassets.erase(label);
            }
        }
        updatedMeta.subassets = context.subassets;
        updatedMeta.retired   = context.retired;
        if (!record.bExternalMeta && !record.meta.bOverride && record.hasSidecar &&
            updatedMeta != record.meta) {
            if (record.sidecarPath.empty()) {
                result.error = "asset has no sidecar path to write";
                break;
            }
            updatedMeta.saveToFile(record.sidecarPath);
        }

        const std::string importerType = std::string(importer->typeName());
        const uint32_t importerVersion = importer->version();
        const std::string buildKey = DerivedCache::computeBuildKey(importerType, importerVersion,
                                                                   updatedMeta, context.inputs,
                                                                   context.externalUris);
        result.buildKey   = buildKey;
        result.generation = DerivedCache::generationFor(buildKey);

        FDerivedCurrent current;
        FDerivedManifest manifest;
        if (!force && cache.loadCurrent(record.uuid, current, error) && current.buildKey == buildKey &&
            cache.loadManifest(record.uuid, current, manifest, error)) {
            result.bUpToDate = true;
            break;
        }

        if (!cache.publish(record.uuid, buildKey, context.inputs, context.products, staging, error)) {
            result.error = error;
            break;
        }
        result.bImported = true;
        keepStaging = true;
    } while (false);

    if (!keepStaging) {
        std::error_code ec;
        fs::remove_all(staging, ec);
    }
    if (!result.bImported && !result.bUpToDate && result.error.empty()) {
        result.error = "import failed";
    }
    return result;
}

} // namespace ya
