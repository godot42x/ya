#include "RHI/ShaderSlang/Precompile.h"

#include <cstdio>
#include <string>

// ShaderCompiler <manifest.jsonl> [shaderSourceDir] [intermediateDir]
//
// Compiles every shader listed in the manifest into the SPIR-V disk cache. The manifest is
// written by the engine under YA_SHADER_MANIFEST during a real run, so the list is recorded
// from what the product loads instead of being maintained by hand. No device, no window.
int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <manifest.jsonl> [shaderDir] [intermediateDir]\n", argv[0]);
        return 2;
    }
    const std::string manifest  = argv[1];
    const std::string shaderDir = argc > 2 ? argv[2] : "Engine/Shader/Slang";
    const std::string cacheDir  = argc > 3 ? argv[3] : "Engine/Intermediate/Shader/Slang";

    const auto failed = ya::shader_slang::precompileShadersFromManifest(manifest, shaderDir, cacheDir);
    for (const std::string& key : failed) {
        std::fprintf(stderr, "FAILED: %s\n", key.c_str());
    }
    return failed.empty() ? 0 : 1;
}
