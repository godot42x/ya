#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Resource/Core/Meta/AssetMeta.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct FDerivedInput
{
    std::string path;
    std::string sha256;
};

struct FDerivedProduct
{
    std::string label;
    std::string kind;
    std::string format;
    std::string file;
    int         entry = 0;
};

struct FDerivedCurrent
{
    std::string buildKey;
    std::string generation;
};

struct FDerivedManifest
{
    std::string                            asset;
    std::string                            buildKey;
    std::vector<FDerivedInput>             inputs;
    std::map<std::string, FDerivedProduct> products;
};

class YA_RESOURCE_CORE_API DerivedCache
{
  public:
    explicit DerivedCache(std::filesystem::path root = {});

    [[nodiscard]] const std::filesystem::path& root() const { return _root; }

    [[nodiscard]] static std::filesystem::path defaultRoot();

    [[nodiscard]] static std::string generationFor(const std::string& buildKey);

    [[nodiscard]] static std::string computeBuildKey(std::string_view          importerType,
                                                     uint32_t                   importerVersion,
                                                     const AssetMeta&           meta,
                                                     std::vector<FDerivedInput> inputs,
                                                     const nlohmann::json&      externalUris);

    [[nodiscard]] bool loadCurrent(const AssetId& asset, FDerivedCurrent& out, std::string& error) const;
    [[nodiscard]] bool loadManifest(const AssetId& asset, FDerivedCurrent& current, FDerivedManifest& out,
                                    std::string& error) const;
    [[nodiscard]] bool productPath(const AssetId& asset, const FDerivedCurrent& current,
                                   const FDerivedProduct& product, std::filesystem::path& path,
                                   bool& bSource, std::string& error) const;
    [[nodiscard]] bool publish(const AssetId& asset, const std::string& buildKey,
                               const std::vector<FDerivedInput>& inputs,
                               const std::map<std::string, FDerivedProduct>& products,
                               const std::filesystem::path& stagingDir, std::string& error) const;
    [[nodiscard]] std::filesystem::path createStaging(const AssetId& asset, std::string& error) const;

  private:
    std::filesystem::path _root;
};

} // namespace ya
