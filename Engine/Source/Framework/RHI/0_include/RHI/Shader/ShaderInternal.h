#pragma once

#include "RHI/Shader.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ya::shader_internal
{

using ShaderStageSpirvMap = IShaderProcessor::stage2spirv_t;
using ShaderStageIr       = IShaderProcessor::ir_t;

struct ShaderStageSource
{
    EShaderStage::T stage = EShaderStage::Vertex;
    std::string     path;
    std::string     source;
};

/// Identity of the materialised module: the defines, every stage's source, and the compiler that
/// materialised it. Exported because a program cache above the RHI keys on it as well, and a second
/// hash there would be a second truth.
///
/// The compiler tag is not decoration: a Slang upgrade emits different SPIR-V for byte-identical
/// sources, and a payload cached before it is a module the current compiler never saw. Without the
/// tag the only way to invalidate that generation is to edit a define by hand (which is what
/// `YA_GL 2` has been), and forgetting to bump it silently serves the old shader.
YA_RHI_API uint64_t buildShaderSourceHash(const std::vector<ShaderStageSource>& stageSources,
                                          const std::vector<std::string>&       defines,
                                          std::string_view                      compilerTag);
// Exported with the rest of the cache format: the cache-only processor and the tests that
// verify the shipped cache read and write the same files, so hiding these would force a second
// copy of the format.
YA_RHI_API std::string makeCacheFileName(std::string_view cacheKey);
/// One cache target for every processor: the compiler writes it and the cache-only reader
/// reads it, so the directory rule lives here instead of in each of them.
YA_RHI_API std::filesystem::path resolveShaderCachePath(const std::filesystem::path& intermediateRoot,
                                                       std::string_view             cacheKey);
YA_RHI_API bool        isValidSpirvModule(const std::vector<ShaderStageIr>& spirv);
YA_RHI_API bool        loadShaderDiskCache(const std::filesystem::path& cachePath, uint64_t expectedHash, ShaderStageSpirvMap& outSpvMap);
YA_RHI_API bool        saveShaderDiskCache(const std::filesystem::path& cachePath, uint64_t sourceHash, const ShaderStageSpirvMap& spvMap);
/// The manifest a cache-only reader needs: `cacheKey<TAB>sourceHash` per line, one per module.
/// The compiler appends to it as it writes modules, so a packaged run reads the list the writer
/// produced instead of a hand-maintained one that drifts.
inline constexpr std::string_view kShaderCacheManifestName = "manifest.tsv";
YA_RHI_API std::filesystem::path shaderCacheManifestPath(const std::filesystem::path& intermediateRoot);
/// Upsert one entry, rewriting the file atomically. False when the file cannot be written; the
/// compile itself has still succeeded, so a caller reports it and carries on.
YA_RHI_API bool recordShaderCacheEntry(const std::filesystem::path& intermediateRoot,
                                       std::string_view             cacheKey,
                                       uint64_t                     sourceHash);
YA_RHI_API bool        shaderPathExists(std::string_view path);
YA_RHI_API bool        readShaderTextFile(std::string_view path, std::string& output);

} // namespace ya::shader_internal
