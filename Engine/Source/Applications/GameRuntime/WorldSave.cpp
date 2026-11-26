#include "GameRuntime/WorldSave.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"

#include <nlohmann/json.hpp>

namespace ya
{
namespace
{

constexpr int kWorldSaveVersion = 1;

} // namespace

FWorldSave captureWorldSave(std::string scenePath, std::string persistJson)
{
    FWorldSave save;
    save.version = kWorldSaveVersion;
    save.scene   = std::move(scenePath);
    save.persist = persistJson.empty() ? "{}" : std::move(persistJson);
    return save;
}

bool writeWorldSave(const std::string& path, const FWorldSave& save)
{
    nlohmann::json persist = nlohmann::json::object();
    try {
        persist = nlohmann::json::parse(save.persist.empty() ? "{}" : save.persist);
    }
    catch (const nlohmann::json::exception& error) {
        YA_CORE_WARN("world.save: Persist is not JSON ({}); writing an empty object", error.what());
    }
    const nlohmann::json document = {
        {"version", save.version},
        {"scene", save.scene},
        {"persist", persist},
    };

    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr) {
        YA_CORE_WARN("world.save: no VirtualFileSystem, cannot write '{}'", path);
        return false;
    }
    vfs->saveToFile(path, document.dump(2));
    if (!vfs->isFileExists(path)) {
        YA_CORE_WARN("world.save: cannot write '{}'", path);
        return false;
    }
    return true;
}

std::optional<FWorldSave> readWorldSave(const std::string& path)
{
    std::string text;
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr || !vfs->readFileToString(path, text)) {
        YA_CORE_WARN("world.load: cannot read '{}'", path);
        return std::nullopt;
    }
    nlohmann::json document;
    try {
        document = nlohmann::json::parse(text);
    }
    catch (const nlohmann::json::exception& error) {
        YA_CORE_WARN("world.load: '{}' is not JSON ({})", path, error.what());
        return std::nullopt;
    }
    if (!document.is_object() || !document.contains("version") || !document["version"].is_number_integer()) {
        YA_CORE_WARN("world.load: '{}' has no integer version", path);
        return std::nullopt;
    }
    if (document["version"].get<int>() != kWorldSaveVersion) {
        YA_CORE_WARN("world.load: '{}' version {} is not {}", path, document["version"].get<int>(), kWorldSaveVersion);
        return std::nullopt;
    }
    if (!document.contains("scene") || !document["scene"].is_string() || document["scene"].get<std::string>().empty()) {
        YA_CORE_WARN("world.load: '{}' has no scene path", path);
        return std::nullopt;
    }

    FWorldSave save;
    save.version = kWorldSaveVersion;
    save.scene   = document["scene"].get<std::string>();
    if (document.contains("persist")) {
        save.persist = document["persist"].dump();
    }
    return save;
}

} // namespace ya
