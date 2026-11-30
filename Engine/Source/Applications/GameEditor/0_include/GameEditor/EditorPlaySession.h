#pragma once

#include "Core/Api.h"
#include "Core/Common/Types.h"

namespace ya
{

struct App;
struct Scene;
enum class AppState;

class YA_GAME_EDITOR_API EditorPlaySession
{
    stdptr<Scene> _authoringScene;
    stdptr<Scene> _playScene;

  public:
    [[nodiscard]] bool begin(App& app, AppState nextState);
    void end(App& app);
    void shutdown(App& app);
    void onSceneActivated(App& app, Scene* scene);
    void onSceneDestroyed(Scene* scene);

    [[nodiscard]] Scene* getAuthoringScene() const { return _authoringScene.get(); }
    [[nodiscard]] Scene* getPlayScene() const { return _playScene.get(); }
};

} // namespace ya
