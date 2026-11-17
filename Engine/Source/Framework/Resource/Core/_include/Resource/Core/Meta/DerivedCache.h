#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Core/Reflection/Reflection.h"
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
    YA_REFLECT_BEGIN(FDerivedInput)
    YA_REFLECT_FIELD(path)
    YA_REFLECT_FIELD(sha256)
    YA_REFLECT_END()

    std::string path;
    std::string sha256;
};

struct FDerivedProduct
{
    YA_REFLECT_BEGIN(FDerivedProduct)
    YA_REFLECT_FIELD(label)
    YA_REFLECT_FIELD(kind)
    YA_REFLECT_FIELD(format)
    YA_REFLECT_FIELD(file)
    YA_REFLECT_FIELD(entry)
    YA_REFLECT_END()

    std::string label;
    std::string kind;
    std::string format;
    std::string file;
    int         entry = 0;
};

struct FDerivedCurrent
{
    YA_REFLECT_BEGIN(FDerivedCurrent)
    YA_REFLECT_FIELD(buildKey)
    YA_REFLECT_FIELD(generation)
    YA_REFLECT_END()

    std::string buildKey;
    std::string generation;
};

struct FDerivedManifest
{
    YA_REFLECT_BEGIN(FDerivedManifest)
    YA_REFLECT_FIELD(asset)
    YA_REFLECT_FIELD(buildKey)
    YA_REFLECT_FIELD(inputs)
    YA_REFLECT_FIELD(products)
    YA_REFLECT_END()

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
