#pragma once

#include "Core/Base.h"

#include <nlohmann/json_fwd.hpp>

#include <string>
#include <vector>

namespace ya
{

struct Scene;

struct CommandSceneEntry
{
    Scene*                   scene = nullptr;
    std::vector<std::string> roles;
    bool                     bActive = false;
};

/// Every scene a command may address: the active scene plus each scene an owner
/// exposed through ScriptApiRegistry::setSceneSource, one row per scene.
YA_GAME_RUNTIME_API std::vector<CommandSceneEntry> listCommandScenes();

/// `args.scene` (an id from scene.list) when present, else the active scene --
/// the one the main viewport shows. Throws ScriptApiRegistry::Error naming the
/// addressable ids otherwise.
YA_GAME_RUNTIME_API Scene& resolveCommandScene(const nlohmann::json& args);

YA_GAME_RUNTIME_API nlohmann::json describeCommandScene(const CommandSceneEntry& entry);

} // namespace ya
