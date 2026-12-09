#include "GameRuntime/Settings/RenderBackendSetting.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"
#include "RHI/Render.h"

#include <string>

namespace ya::render_backend_setting
{

namespace
{

/// The stored spellings. They are the same two words `--render-api` accepts, because a value a
/// user reads in the config and a value they type on the command line naming different things is
/// how a settings file starts lying.
constexpr const char* kNameVulkan = "vulkan";
constexpr const char* kNameOpenGL = "opengl";

} // namespace

const char* storedName(ERenderAPI::T api)
{
    switch (api) {
    case ERenderAPI::Vulkan: return kNameVulkan;
    case ERenderAPI::OpenGL: return kNameOpenGL;
    default: return "";
    }
}

ERenderAPI::T stored()
{
    auto& config = ConfigManager::get();
    if (!config.hasDocument(kConfigDocument)) {
        return ERenderAPI::None;
    }

    std::string text;
    if (!config.tryGet<std::string>(kConfigDocument, kKeyRequested, text)) {
        return ERenderAPI::None;
    }
    if (text == kNameVulkan) {
        return ERenderAPI::Vulkan;
    }
    if (text == kNameOpenGL) {
        return ERenderAPI::OpenGL;
    }
    // A stored value that names no backend is not silently treated as the default: whoever wrote
    // it made a mistake, and saying so once is how that mistake gets fixed instead of inherited.
    YA_CORE_WARN("render_backend_setting: stored value '{}' names no backend; ignoring it", text);
    return ERenderAPI::None;
}

bool record(ERenderAPI::T api)
{
    const char* name = storedName(api);
    if (name[0] == '\0') {
        YA_CORE_WARN("render_backend_setting: {} has no stored spelling; not recorded",
                     ERenderAPI::getName(api));
        return false;
    }
    // A backend this build cannot create is refused at the moment it is chosen rather than at the
    // next start, where it would look like the setting silently did nothing.
    if (!IRender::isRenderAPIAvailable(api)) {
        YA_CORE_WARN("render_backend_setting: {} is not a backend this build compiles; not recorded",
                     ERenderAPI::getName(api));
        return false;
    }

    auto& config = ConfigManager::get();
    if (!config.hasDocument(kConfigDocument)) {
        YA_CORE_WARN("render_backend_setting: no '{}' document to record into", kConfigDocument);
        return false;
    }

    config.set(kConfigDocument, kKeyRequested, std::string(name));

    // `ConfigManager::set` returns nothing and marks the document dirty; the only two things that
    // can be checked are that the write reached the file and that it reads back. Both are checked,
    // in that order: a value that survived in memory but not on disk is what a restart loses.
    if (!config.flushDocument(kConfigDocument)) {
        YA_CORE_WARN("render_backend_setting: the '{}' document did not flush; not claiming a record",
                     kConfigDocument);
        return false;
    }

    std::string readBack;
    if (!config.tryGet<std::string>(kConfigDocument, kKeyRequested, readBack) || readBack != name) {
        YA_CORE_WARN("render_backend_setting: read-back disagreed (wanted '{}', got '{}')",
                     name, readBack);
        return false;
    }
    return true;
}

} // namespace ya::render_backend_setting
