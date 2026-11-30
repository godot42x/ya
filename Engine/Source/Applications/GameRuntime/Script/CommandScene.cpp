#include "GameRuntime/Script/CommandScene.h"

#include "Core/Scripting/ScriptApiRegistry.h"
#include "Scene/Core/Scene.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>

namespace ya
{

std::vector<CommandSceneEntry> listCommandScenes()
{
    const auto&                    registry = ScriptApiRegistry::get();
    std::vector<CommandSceneEntry> entries;

    const auto entryFor = [&entries](Scene* scene) -> CommandSceneEntry& {
        const auto it = std::find_if(entries.begin(), entries.end(), [scene](const CommandSceneEntry& e) { return e.scene == scene; });
        if (it != entries.end()) {
            return *it;
        }
        return entries.emplace_back(CommandSceneEntry{.scene = scene});
    };

    if (Scene* active = registry.getActiveScene()) {
        entryFor(active).bActive = true;
    }
    for (const auto& [owner, source] : registry.sceneSources()) {
        (void)owner;
        for (const auto& exposed : source()) {
            if (exposed.scene == nullptr) {
                continue;
            }
            CommandSceneEntry& entry = entryFor(exposed.scene);
            if (std::find(entry.roles.begin(), entry.roles.end(), exposed.role) == entry.roles.end()) {
                entry.roles.push_back(exposed.role);
            }
        }
    }
    return entries;
}

Scene& resolveCommandScene(const nlohmann::json& args)
{
    const auto entries = listCommandScenes();
    if (args.is_object() && args.contains("scene") && !args["scene"].is_null()) {
        const auto& requested = args["scene"];
        // JSON from a socket reads 999 as a signed integer, so integer-ness is the check.
        if (!requested.is_number_integer() || requested.get<int64_t>() < 0) {
            throw ScriptApiRegistry::Error(std::format("scene must be a scene id from scene.list, got {}", requested.dump()));
        }
        const uint64_t id = requested.get<uint64_t>();
        for (const auto& entry : entries) {
            if (entry.scene->getInstanceId() == id) {
                return *entry.scene;
            }
        }
        std::string known;
        for (const auto& entry : entries) {
            known += (known.empty() ? "" : ", ") + std::to_string(entry.scene->getInstanceId());
        }
        throw ScriptApiRegistry::Error(std::format("scene {} is not addressable; scene.list has [{}]", id, known));
    }
    for (const auto& entry : entries) {
        if (entry.bActive) {
            return *entry.scene;
        }
    }
    throw ScriptApiRegistry::Error("no active scene");
}

nlohmann::json describeCommandScene(const CommandSceneEntry& entry)
{
    return nlohmann::json{
        {"scene", entry.scene->getInstanceId()},
        {"name", entry.scene->getName()},
        {"active", entry.bActive},
        {"roles", entry.roles},
        {"entityCount", entry.scene->_entityMap.size()},
    };
}

} // namespace ya
