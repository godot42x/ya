#pragma once

#include "Core/Api.h"
#include "GUI/Widgets/CompoundWidget.h"
#include "GameEditor/Sequence/EditorSequencePlayer.h"

#include <cstdint>
#include <memory>
#include <string>

namespace ya
{

struct App;
struct EditorLayer;
struct UICheckBox;
struct UISlider;
struct UIText;
struct UIButton;

/// Dock tab that plays one `.sequence.json` on the scene the editor is showing.
/// All timing and sampling is EditorSequencePlayer's; this widget only presents
/// it and decides which scene that player may write to.
class YA_GAME_EDITOR_API EditorSequenceTab : public UICompoundWidget
{
  public:
    EditorSequenceTab(EditorLayer& layer, App* app = nullptr);
    ~EditorSequenceTab() override;

    void onAttached() override;
    void onDetached() override;
    void tick(float deltaSeconds) override;

  protected:
    void construct() override;

  private:
    EditorLayer* _layer = nullptr;
    App*         _app   = nullptr;

    EditorSequencePlayer _player;
    /// The path as the user opened it, which may be a VFS path while the player
    /// holds the filesystem path it read.
    std::string _displayPath;
    /// Scene writes while not in play/simulate mode are preview only: off by
    /// default, because a tab that silently rewrites the authoring scene is a
    /// different kind of feature from one that previews a document.
    bool _bPreview = false;
    /// Token this tab uses to register its viewport camera provider, so a
    /// closing tab cannot clear a newer one's registration.
    uint64_t _providerId = 0;

    std::shared_ptr<UIText>     _nameText;
    std::shared_ptr<UIText>     _pathText;
    std::shared_ptr<UIText>     _frameText;
    std::shared_ptr<UIText>     _timeText;
    std::shared_ptr<UIText>     _errorText;
    std::shared_ptr<UIButton>   _playButton;
    std::shared_ptr<UIButton>   _pauseButton;
    std::shared_ptr<UIButton>   _stopButton;
    std::shared_ptr<UICheckBox> _loopBox;
    std::shared_ptr<UICheckBox> _previewBox;
    std::shared_ptr<UICheckBox> _followViewportBox;
    std::shared_ptr<UISlider>   _frameSlider;
    /// True while refresh() writes the slider from the player: the slider's
    /// callback must not read that as a scrub and pause playback.
    bool _bSyncingSlider = false;

    [[nodiscard]] bool isPlayMode() const;
    /// The entity the viewport should view from, or null to keep the
    /// FreeCamera. Consulted every frame while this tab is attached.
    Entity*            viewportSequenceCamera(Scene& scene);
    void               applyPendingOpen();
    void               markPreviewWrite(uint32_t applied);
    void               refresh();
};

} // namespace ya
