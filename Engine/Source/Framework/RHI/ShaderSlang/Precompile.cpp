#include "RHI/ShaderSlang/Precompile.h"

#include "RHI/ShaderSlang/Processor.h"

#include <format>
#include <fstream>
#include <unordered_set>

#include <nlohmann/json.hpp>

namespace ya::shader_slang
{

std::vector<std::string> precompileShadersFromManifest(const std::string& manifestPath,
                                                       const std::string& shaderStoragePath,
                                                       const std::string& intermediatePath)
{
    std::vector<std::string> failed;
    // vfs-exempt: the manifest is the tool's argv -- a host packaging file, not an engine asset.
    std::ifstream input(manifestPath);  // ya-lint: allow-vfs offline packaging manifest path
    if (!input.is_open()) {
        failed.push_back("<manifest not found: " + manifestPath + ">");
        return failed;
    }

    auto processor = makeProcessor();
    processor->setStoragePaths(shaderStoragePath, intermediatePath);

    std::unordered_set<std::string> seen;
    std::string                     line;
    std::size_t                     lineNumber = 0;
    std::size_t                     compiled   = 0;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (line.empty() || line.front() == '#') {
            continue;
        }

        nlohmann::json entry;
        try {
            entry = nlohmann::json::parse(line);
        } catch (const std::exception&) {
            failed.push_back(std::format("<line {}: not a JSON object>", lineNumber));
            continue;
        }
        const std::string key = entry.value("cacheKey", std::string());
        if (key.empty()) {
            failed.push_back(std::format("<line {}: missing cacheKey>", lineNumber));
            continue;
        }
        if (!seen.insert(key).second) {
            continue;
        }

        ShaderDesc desc;
        desc.defines = entry.value("defines", std::vector<std::string>{});
        if (entry.value("stageMode", std::string()) == "stageFiles" && entry.contains("stages")) {
            desc.sourceMode = ShaderDesc::ESourceMode::StageFiles;
            for (const auto& stage : entry["stages"]) {
                desc.stageFiles.push_back(ShaderDesc::StageFile{
                    .stage     = static_cast<EShaderStage::T>(stage.value("stage", 0)),
                    .file      = stage.value("file", std::string()),
                    .entryName = stage.value("entry", std::string()),
                });
            }
        }
        else {
            desc.shaderName = entry.value("shader", std::string());
        }

        if (desc.cacheKey() != key) {
            failed.push_back(std::format("{} (manifest key does not match its contents: {})", key, desc.cacheKey()));
            continue;
        }

        if (processor->process(desc, EShaderProcessMode::ForceRecompile).has_value()) {
            ++compiled;
        }
        else {
            failed.push_back(key);
        }
    }

    YA_CORE_INFO("[Slang] precompiled {} shaders into {} ({} failed)", compiled, intermediatePath, failed.size());
    return failed;
}

} // namespace ya::shader_slang
