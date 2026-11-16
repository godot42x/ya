#include "Resource/Core/Meta/DerivedCache.h"

#include "Core/Common/JsonDocument.h"
#include "Core/Common/Sha256.h"
#include "Core/Log.h"
#include "Core/Os/File.h"
#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <set>
#include <system_error>

namespace ya
{
namespace
{
namespace fs = std::filesystem;

std::string readDerivedText(const fs::path& path, std::string& error)
{
    std::string text;
    error.clear();
    if (Os::readFile(path, text, error) != Os::EFileReadResult::Read) {
        if (error.empty()) error = "cannot read '" + path.string() + "'";
        return {};
    }
    return text;
}

bool writeDerivedText(const fs::path& path, const std::string& text, std::string& error)
{
    error.clear();
    if (Os::writeFileAtomically(path, text, error) != Os::EFileWriteResult::Written) {
        if (error.empty()) error = "cannot write '" + path.string() + "'";
        return false;
    }
    return true;
}

bool onlyDerivedFields(const nlohmann::json& object, std::initializer_list<std::string_view> allowed, std::string& error)
{
    if (!object.is_object()) {
        error = "expected a JSON object";
        return false;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (const std::string_view field : allowed) {
            if (it.key() == field) { known = true; break; }
        }
        if (!known) {
            error = "unknown field '" + it.key() + "'";
            return false;
        }
    }
    return true;
}

bool readDerivedString(const nlohmann::json& object, std::string_view field, std::string& out, std::string& error)
{
    const auto it = object.find(field);
    if (it == object.end() || !it->is_string()) {
        error = "field '" + std::string(field) + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}

bool validDerivedBuildKey(const std::string& key)
{
    return key.rfind("sha256:", 0) == 0 && sha256::isLowerHexDigest(std::string_view(key).substr(7));
}

} // namespace

DerivedCache::DerivedCache(fs::path root)
    : _root(root.empty() ? defaultRoot() : std::move(root))
{
}

fs::path DerivedCache::defaultRoot()
{
    if (const VirtualFileSystem* vfs = VirtualFileSystem::get(); vfs != nullptr) {
        if (const FMountPoint* engine = vfs->getMountPoint(kEngineMountName); engine != nullptr) {
            const fs::path workspace = engine->root.parent_path();
            if (!workspace.empty()) {
                return workspace / "Derived";
            }
        }
    }
    return fs::current_path() / "Derived";
}

std::string DerivedCache::generationFor(const std::string& buildKey)
{
    if (!validDerivedBuildKey(buildKey)) {
        return {};
    }
    return buildKey.substr(7, 16);
}

std::string DerivedCache::computeBuildKey(std::string_view importerType, uint32_t importerVersion,
                                          const AssetMeta& meta, std::vector<FDerivedInput> inputs,
                                          const nlohmann::json& externalUris)
{
    std::sort(inputs.begin(), inputs.end(),
              [](const FDerivedInput& left, const FDerivedInput& right) { return left.path < right.path; });

    nlohmann::json subassets = nlohmann::json::array();
    std::vector<AssetMeta::Subasset> sortedSubassets = meta.subassets;
    std::sort(sortedSubassets.begin(), sortedSubassets.end(),
              [](const AssetMeta::Subasset& left, const AssetMeta::Subasset& right) { return left.id < right.id; });
    for (const AssetMeta::Subasset& entry : sortedSubassets) {
        subassets.push_back({{"id", entry.id}, {"name", entry.name}, {"type", entry.type}, {"path", entry.path}});
    }

    nlohmann::json remap = nlohmann::json::array();
    std::vector<AssetMeta::Remap> sortedRemap = meta.remap;
    std::sort(sortedRemap.begin(), sortedRemap.end(),
              [](const AssetMeta::Remap& left, const AssetMeta::Remap& right) {
                  return left.from.toString() < right.from.toString();
              });
    for (const AssetMeta::Remap& entry : sortedRemap) {
        remap.push_back({{"from", entry.from.toString()}, {"to", entry.to.toString()}});
    }

    nlohmann::json inputJson = nlohmann::json::array();
    for (const FDerivedInput& input : inputs) {
        inputJson.push_back({{"path", input.path}, {"sha256", input.sha256}});
    }

    nlohmann::json document;
    document["importerType"]    = std::string(importerType);
    document["importerVersion"] = importerVersion;
    document["settings"]        = meta.settings;
    document["subassets"]       = std::move(subassets);
    document["remap"]           = std::move(remap);
    document["inputs"]          = std::move(inputJson);
    document["externalUris"]    = externalUris.is_object() ? externalUris : nlohmann::json::object();
    return sha256::prefixed(sha256::digest(document.dump()));
}

bool DerivedCache::loadCurrent(const AssetId& asset, FDerivedCurrent& out, std::string& error) const
{
    error.clear();
    const fs::path path = _root / asset.toString() / "current.json";
    const std::string text = readDerivedText(path, error);
    if (text.empty()) return false;
    nlohmann::json document;
    if (!parseJsonDocument(text, document, error)) return false;
    if (!onlyDerivedFields(document, {"buildKey", "generation"}, error)) return false;
    FDerivedCurrent current;
    if (!readDerivedString(document, "buildKey", current.buildKey, error)) return false;
    if (!readDerivedString(document, "generation", current.generation, error)) return false;
    if (!validDerivedBuildKey(current.buildKey)) {
        error = "current.json buildKey is not sha256:<64 lowercase hex>";
        return false;
    }
    if (current.generation != generationFor(current.buildKey)) {
        error = "current.json generation does not match buildKey";
        return false;
    }
    out = std::move(current);
    return true;
}

bool DerivedCache::loadManifest(const AssetId& asset, FDerivedCurrent& current, FDerivedManifest& out,
                                std::string& error) const
{
    if (!loadCurrent(asset, current, error)) return false;
    const fs::path path = _root / asset.toString() / current.generation / "manifest.json";
    const std::string text = readDerivedText(path, error);
    if (text.empty()) return false;
    nlohmann::json document;
    if (!parseJsonDocument(text, document, error)) return false;
    if (!onlyDerivedFields(document, {"type", "version", "asset", "buildKey", "inputs", "products"}, error)) return false;
    const auto typeIt = document.find("type");
    const auto versionIt = document.find("version");
    if (typeIt == document.end() || !typeIt->is_string() || typeIt->get<std::string>() != "import-products" ||
        versionIt == document.end() || !versionIt->is_number_integer() || versionIt->get<int>() != 1) {
        error = "manifest must be import-products version 1";
        return false;
    }
    FDerivedManifest manifest;
    if (!readDerivedString(document, "asset", manifest.asset, error)) return false;
    if (!readDerivedString(document, "buildKey", manifest.buildKey, error)) return false;
    if (manifest.asset != asset.toString()) {
        error = "manifest asset does not match its directory";
        return false;
    }
    if (manifest.buildKey != current.buildKey) {
        error = "manifest buildKey does not match current.json";
        return false;
    }
    const auto inputsIt = document.find("inputs");
    if (inputsIt == document.end() || !inputsIt->is_array()) {
        error = "manifest inputs must be an array";
        return false;
    }
    for (const auto& entry : *inputsIt) {
        if (!onlyDerivedFields(entry, {"path", "sha256"}, error)) return false;
        FDerivedInput input;
        if (!readDerivedString(entry, "path", input.path, error)) return false;
        if (!readDerivedString(entry, "sha256", input.sha256, error)) return false;
        if (input.path.empty() || input.sha256.rfind("sha256:", 0) != 0 ||
            !sha256::isLowerHexDigest(std::string_view(input.sha256).substr(7))) {
            error = "manifest input requires a path and sha256:<hex>";
            return false;
        }
        manifest.inputs.push_back(std::move(input));
    }
    const auto productsIt = document.find("products");
    if (productsIt == document.end() || !productsIt->is_object()) {
        error = "manifest products must be an object";
        return false;
    }
    for (auto it = productsIt->begin(); it != productsIt->end(); ++it) {
        if (!onlyDerivedFields(it.value(), {"label", "kind", "format", "file", "entry"}, error)) return false;
        FDerivedProduct product;
        if (!readDerivedString(it.value(), "label", product.label, error) ||
            !readDerivedString(it.value(), "kind", product.kind, error) ||
            !readDerivedString(it.value(), "format", product.format, error) ||
            !readDerivedString(it.value(), "file", product.file, error)) {
            return false;
        }
        const auto entryIt = it.value().find("entry");
        if (entryIt != it.value().end()) {
            if (!entryIt->is_number_integer()) {
                error = "manifest product entry must be an integer";
                return false;
            }
            product.entry = entryIt->get<int>();
        }
        if (product.file != "@source") {
            const fs::path file(product.file);
            if (file.is_absolute() || file.generic_string() != file.lexically_normal().generic_string() ||
                product.file.find("..") != std::string::npos) {
                error = "manifest product file escapes its generation";
                return false;
            }
        }
        manifest.products.emplace(it.key(), std::move(product));
    }
    out = std::move(manifest);
    return true;
}

bool DerivedCache::productPath(const AssetId& asset, const FDerivedCurrent& current, const FDerivedProduct& product,
                               fs::path& path, bool& bSource, std::string& error) const
{
    bSource = product.file == "@source";
    path.clear();
    if (bSource) return true;
    const fs::path generation = _root / asset.toString() / current.generation;
    const fs::path candidate = (generation / product.file).lexically_normal();
    const fs::path relative = candidate.lexically_relative(generation);
    if (relative.empty() || relative.generic_string().rfind("..", 0) == 0) {
        error = "product file escapes its generation";
        return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(candidate, ec) || ec) {
        error = "product file is missing: " + candidate.string();
        return false;
    }
    path = candidate;
    return true;
}

fs::path DerivedCache::createStaging(const AssetId& asset, std::string& error) const
{
    error.clear();
    const fs::path assetRoot = _root / asset.toString();
    std::error_code ec;
    fs::create_directories(assetRoot, ec);
    if (ec) {
        error = "cannot create Derived asset directory: " + ec.message();
        return {};
    }
    static std::atomic<uint64_t> counter{0};
    const std::string name = ".staging-" + std::to_string(counter.fetch_add(1)) + "-" +
                             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path staging = assetRoot / name;
    fs::create_directories(staging, ec);
    if (ec) {
        error = "cannot create Derived staging directory: " + ec.message();
        return {};
    }
    return staging;
}

bool DerivedCache::publish(const AssetId& asset, const std::string& buildKey,
                           const std::vector<FDerivedInput>& inputs,
                           const std::map<std::string, FDerivedProduct>& products,
                           const fs::path& stagingDir, std::string& error) const
{
    error.clear();
    const std::string generation = generationFor(buildKey);
    if (generation.empty()) {
        error = "invalid buildKey";
        return false;
    }

    nlohmann::json manifest;
    manifest["type"]    = "import-products";
    manifest["version"] = 1;
    manifest["asset"]   = asset.toString();
    manifest["buildKey"] = buildKey;
    manifest["inputs"]  = nlohmann::json::array();
    std::vector<FDerivedInput> sortedInputs = inputs;
    std::sort(sortedInputs.begin(), sortedInputs.end(),
              [](const FDerivedInput& left, const FDerivedInput& right) { return left.path < right.path; });
    for (const FDerivedInput& input : sortedInputs) {
        manifest["inputs"].push_back({{"path", input.path}, {"sha256", input.sha256}});
    }
    manifest["products"] = nlohmann::json::object();
    for (const auto& [uuid, product] : products) {
        manifest["products"][uuid] = {{"label", product.label}, {"kind", product.kind},
                                      {"format", product.format}, {"file", product.file},
                                      {"entry", product.entry}};
    }

    std::error_code ec;
    fs::create_directories(stagingDir, ec);
    if (ec) {
        error = "cannot create staging directory: " + ec.message();
        return false;
    }
    if (!writeDerivedText(stagingDir / "manifest.json", manifest.dump(2) + "\n", error)) return false;

    const fs::path assetRoot = _root / asset.toString();
    const fs::path generationDir = assetRoot / generation;
    fs::remove_all(generationDir, ec);
    ec.clear();
    fs::rename(stagingDir, generationDir, ec);
    if (ec) {
        error = "cannot publish Derived generation: " + ec.message();
        return false;
    }

    FDerivedCurrent previous;
    std::string ignored;
    const bool hadPrevious = loadCurrent(asset, previous, ignored);
    nlohmann::json current;
    current["buildKey"]   = buildKey;
    current["generation"] = generation;
    if (!writeDerivedText(assetRoot / "current.json", current.dump(2) + "\n", error)) {
        return false;
    }

    std::set<std::string> keep{generation};
    if (hadPrevious && previous.generation != generation) keep.insert(previous.generation);
    for (fs::directory_iterator it(assetRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_directory(entryEc) || entryEc) continue;
        const std::string name = it->path().filename().string();
        if (name.size() != 16) continue;
        if (keep.count(name) != 0) continue;
        std::error_code removeEc;
        fs::remove_all(it->path(), removeEc);
        if (removeEc) {
            YA_CORE_WARN("DerivedCache: cannot prune generation '{}': {}", it->path().string(), removeEc.message());
        }
    }
    return true;
}

} // namespace ya
