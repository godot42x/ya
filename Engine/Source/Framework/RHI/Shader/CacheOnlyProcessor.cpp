#include "RHI/Shader.h"

#include "RHI/Shader/ShaderInternal.h"

#include <charconv>
#include <cstdlib>
#include <string_view>

namespace ya
{

CacheOnlyProcessor::CacheOnlyProcessor(std::filesystem::path cacheRoot)
{
    if (!cacheRoot.empty()) {
        intermediateStoragePath = std::move(cacheRoot);
    }
}

bool CacheOnlyProcessor::loadManifest(std::string_view manifestText)
{
    _sourceHashes.clear();
    size_t lineStart = 0;
    while (lineStart < manifestText.size()) {
        size_t lineEnd = manifestText.find('\n', lineStart);
        if (lineEnd == std::string_view::npos) {
            lineEnd = manifestText.size();
        }
        std::string_view line = manifestText.substr(lineStart, lineEnd - lineStart);
        lineStart             = lineEnd + 1;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const size_t tab = line.find('\t');
        if (tab == std::string_view::npos || tab + 1 >= line.size()) {
            continue;
        }
        const std::string_view key  = line.substr(0, tab);
        const std::string_view hash = line.substr(tab + 1);
        uint64_t               parsed = 0;
        const auto [ptr, ec] = std::from_chars(hash.data(), hash.data() + hash.size(), parsed, 16);
        if (ec != std::errc{} || ptr != hash.data() + hash.size()) {
            continue;
        }
        _sourceHashes.emplace(std::string(key), parsed);
    }
    return !_sourceHashes.empty();
}

std::optional<CacheOnlyProcessor::stage2spirv_t> CacheOnlyProcessor::process(const ShaderDesc& ci,
                                                                               EShaderProcessMode mode)
{
    const auto cacheKey = ci.cacheKey();
    YA_CORE_ASSERT(!cacheKey.empty(), "ShaderDesc cache key cannot be empty");

    if (mode == EShaderProcessMode::ForceRecompile) {
        YA_CORE_ERROR("[ShaderCache] a cache-only processor cannot recompile {}", cacheKey);
        return std::nullopt;
    }

    const auto it = _sourceHashes.find(cacheKey);
    if (it == _sourceHashes.end()) {
        YA_CORE_ERROR("[ShaderCache] no manifest entry for {}; the shipped cache is incomplete", cacheKey);
        return std::nullopt;
    }

    stage2spirv_t ret;
    const auto    cachePath = shader_internal::resolveShaderCachePath(intermediateStoragePath, cacheKey);
    if (!shader_internal::loadShaderDiskCache(cachePath, it->second, ret)) {
        YA_CORE_ERROR("[ShaderCache] {} is missing from the cache or does not match its manifest hash",
                      cacheKey);
        return std::nullopt;
    }
    return ret;
}

ShaderReflection::ShaderResources CacheOnlyProcessor::reflect(EShaderStage::T              stage,
                                                              const std::vector<ir_t>& spirvData)
{
    return ShaderReflection::reflectSpirvCross(stage, spirvData);
}

} // namespace ya
