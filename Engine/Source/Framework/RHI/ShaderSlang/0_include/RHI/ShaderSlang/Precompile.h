#pragma once

#include "RHI/Shader.h"

#include <string>
#include <vector>

namespace ya::shader_slang
{

/// Offline packaging step: compile every shader listed in a manifest into the on-disk cache.
///
/// The manifest is the file a run writes under `YA_SHADER_MANIFEST` -- one JSON object per
/// description load() saw. This driver rebuilds each description and runs it through the Slang
/// processor with ForceRecompile, which writes the cache and its `manifest.tsv` index; a packaged
/// run then reads them through CacheOnlyProcessor and never links or invokes a compiler.
///
/// Needs no device and no window. Returns the cacheKeys that failed; an unreadable manifest is
/// reported as a single `<manifest not found: ...>` entry.
YA_SHADER_SLANG_API std::vector<std::string> precompileShadersFromManifest(const std::string& manifestPath,
                                                                           const std::string& shaderStoragePath,
                                                                           const std::string& intermediatePath);

} // namespace ya::shader_slang
