#pragma once

#include "Core/Api.h"

#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace ya
{

struct Scene;

/**
 * @brief ScriptApiRegistry - the authoring / automation command registry.
 *
 * Every authoring operation exposed to agents and editor tooling is a named
 * callable with a JSON argument contract and a doc string. JS bindings, the
 * automation RPC (`invoke` / `list_commands`) and the agent-facing schema all
 * consume this one registry, so a command is registered once and appears
 * everywhere. Gameplay calls on live objects (entity references, vectors,
 * every frame) are not commands: they go through the typed script export in
 * `Core/Scripting/ScriptBindings.h`.
 *
 * Component / entity access is intentionally NOT hardcoded here: the core
 * registrations in ScriptApiCore.cpp build on the existing ECSRegistry
 * (name -> component ops) and ReflectionSerializer (component <-> JSON).
 */
struct YA_CORE_API ScriptApiRegistry
{
    using Json     = nlohmann::json;
    using Callable = std::function<Json(const Json& args)>;

    using ActiveSceneProvider = std::function<Scene*()>;
    using SaveSceneFn         = std::function<bool(const std::string& path, Scene& scene)>;
    using LoadSceneFn         = std::function<bool(const std::string& path)>;

    /// A scene an owner lets commands address, and what it is to that owner
    /// ("authoring", "play", a preview panel's name).
    struct ExposedScene
    {
        Scene*      scene = nullptr;
        std::string role;
    };
    using SceneSource = std::function<std::vector<ExposedScene>()>;

    struct FunctionInfo
    {
        std::string name;
        std::string doc;
        Json        argSchema = Json::object();
        Callable    callable;
    };

    /// Thrown by registered callables; the registry turns it into an error string.
    ///
    /// Registered callables live in other images (the script core is in the game
    /// runtime, the registry in Core), so the type_info has to be one. The
    /// out-of-line destructor -- the key function, defined in
    /// ScriptApiRegistry.cpp -- is what makes it so; without one, `invoke`'s
    /// `catch (const Error&)` falls through to `std::exception` in a release
    /// build and the message comes back prefixed instead of as written.
    struct YA_CORE_API Error : std::runtime_error
    {
        explicit Error(const std::string& message) : std::runtime_error(message) {}
        ~Error() override;
    };

    void setActiveSceneProvider(ActiveSceneProvider provider) { _activeSceneProvider = std::move(provider); }
    void setSceneSource(const std::string& owner, SceneSource source) { _sceneSources[owner] = std::move(source); }
    void removeSceneSource(const std::string& owner) { _sceneSources.erase(owner); }
    void setSaveSceneFn(SaveSceneFn fn) { _saveSceneFn = std::move(fn); }
    void setLoadSceneFn(LoadSceneFn fn) { _loadSceneFn = std::move(fn); }

    void registerFunction(std::string name, std::string doc, Json argSchema, Callable callable);

    /// Removes a registration; returns false when the name was never registered.
    /// Owner-scoped domains use this on teardown so a closed editor answers
    /// "unknown script api" instead of a stale callable.
    bool unregisterFunction(const std::string& name) { return _functions.erase(name) > 0; }

    /// Returns false and fills outError on unknown name or callable failure.
    bool invoke(const std::string& name, const Json& args, Json& outResult, std::string& outError) const;

    /// JSON array of {name, doc, args} for capability discovery.
    [[nodiscard]] Json buildCommandList() const;

    [[nodiscard]] const std::unordered_map<std::string, FunctionInfo>& functions() const { return _functions; }

    [[nodiscard]] Scene* getActiveScene() const { return _activeSceneProvider ? _activeSceneProvider() : nullptr; }
    [[nodiscard]] const std::map<std::string, SceneSource>& sceneSources() const { return _sceneSources; }

    [[nodiscard]] bool   saveScene(const std::string& path, Scene& scene) const
    {
        return _saveSceneFn && _saveSceneFn(path, scene);
    }
    [[nodiscard]] bool loadScene(const std::string& path) const { return _loadSceneFn && _loadSceneFn(path); }

    static ScriptApiRegistry& get();

  private:
    std::unordered_map<std::string, FunctionInfo> _functions;
    ActiveSceneProvider                           _activeSceneProvider;
    std::map<std::string, SceneSource>            _sceneSources;
    SaveSceneFn                                   _saveSceneFn;
    LoadSceneFn                                   _loadSceneFn;
};

/// Idempotent registration of the core authoring API (scene / entity / component).
YA_CORE_API void registerCoreScriptApis(ScriptApiRegistry& registry);

} // namespace ya
