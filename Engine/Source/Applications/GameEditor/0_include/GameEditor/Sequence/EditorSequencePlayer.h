#pragma once

#include "Core/Api.h"
#include "GameRuntime/Sequence/Sequence.h"
#include "GameRuntime/Sequence/SequenceBinding.h"

#include <cstdint>
#include <functional>
#include <string>

namespace ya
{

struct Scene;
struct Entity;

/// Plays one loaded sequence document on the scene the editor is currently
/// looking at. Time lives here as a frame number plus the fraction of a frame
/// carried between ticks, so playback advances at the document's frameRate
/// whether the editor ticks at 30 or 144 Hz.
///
/// Sampling is not reimplemented: every applied frame goes through
/// applySequence, the same sampler the runtime recording path uses. A caller
/// decides which scene that is by supplying the resolver, and "no scene" (a
/// null resolver result) is a valid state, which is how a tab keeps playback
/// from writing into the authoring scene by accident.
class YA_GAME_EDITOR_API EditorSequencePlayer
{
  public:
    /// Where "the scene to apply to" comes from. Evaluated at apply time, not
    /// at load time, so a play session's cloned scene is picked up without
    /// reloading the document.
    using SceneResolver = std::function<Scene*()>;

    explicit EditorSequencePlayer(SceneResolver resolver = {});

    void setSceneResolver(SceneResolver resolver);

    /// Replace the document. On failure the previous document stays loaded and
    /// error() says why. A successful load rewinds to frame 0 and pauses; it
    /// does not write to any scene.
    ///
    /// When `bindingScene` is non-null the document is also bound against it,
    /// so an unknown entity/component/field is a load error with a readable
    /// message rather than a warning during the first played frame. A null
    /// scene defers binding to the first apply, where a resolver result is
    /// available.
    /// `sceneIdentity` names the scene being edited (its document path or name)
    /// so the binding can tell "same scene" from "another scene with the same
    /// ids". A mismatch is a load error; there is no retarget path yet.
    [[nodiscard]] bool load(const std::string& path,
                            Scene*             bindingScene = nullptr,
                            std::string        sceneIdentity = {});
    [[nodiscard]] bool isLoaded() const { return _bLoaded; }
    /// True once every track has been bound against a scene.
    [[nodiscard]] bool isBound() const { return _bCompiled; }
    [[nodiscard]] const std::string& path() const { return _path; }
    [[nodiscard]] const std::string& error() const { return _error; }
    [[nodiscard]] const FSequence& sequence() const { return _sequence; }
    [[nodiscard]] const FCompiledSequence& compiled() const { return _compiled; }

    /// Start ticking from the current frame, applying it immediately so the
    /// first pose is on screen before the first whole frame has elapsed.
    void play();
    void pause();
    /// Rewind and pause, applying frame 0 so the scene leaves playback at the
    /// document's first pose rather than wherever the last tick landed.
    uint32_t stop();
    /// Move to `frame` (clamped to [0, frameCount()]) and apply it. Scrubbing
    /// clears the carried fraction so the next tick starts on a frame edge.
    uint32_t setFrame(uint64_t frame);
    /// Advance by wall time. Returns the number of tracks applied (0 when
    /// paused, empty, or when the resolver hands back no scene).
    uint32_t advance(double deltaSeconds);

    /// Overrides the document's own loop flag for this playback. The flag is
    /// the single truth applySequence already reads, so wrapping decides itself
    /// in one place instead of two that can disagree.
    void setLoop(bool bLoop);
    [[nodiscard]] bool isLoopEnabled() const { return _sequence.bLoop; }
    [[nodiscard]] bool isPlaying() const { return _bPlaying; }
    [[nodiscard]] uint64_t currentFrame() const { return _frame; }
    /// Document length in frames. `frameCount()` is the document's last authored
    /// instant: looping wraps to 0 there, one-shot playback stops on it.
    [[nodiscard]] uint64_t frameCount() const { return _sequence.duration; }
    [[nodiscard]] float frameRate() const { return _sequence.frameRate; }
    /// Current frame as seconds of document time; 0 when no document.
    [[nodiscard]] double timeSeconds() const;

    /// "Viewport follows sequence camera" switch. On by default. When off the
    /// viewport keeps the editor's FreeCamera even while the document plays.
    void setFollowViewport(bool bFollow) { _bFollowViewport = bFollow; }
    [[nodiscard]] bool isFollowingViewport() const { return _bFollowViewport; }

    /// The entity the viewport should view from right now, or null to keep the
    /// FreeCamera. Non-null only while this player owns a pose in the scene
    /// (playing or paused after a frame was applied, including a Preview scrub),
    /// with the follow switch on, and when this document's tracks resolve to
    /// exactly one entity carrying a CameraComponent. Two qualifying entities
    /// mean an ambiguous document, which is reported by returning null rather
    /// than picking one silently.
    ///
    /// A query, not a stored selection: the editor viewport asks every frame,
    /// so stopping playback, unloading, or turning the switch off answers null
    /// on the next read with nothing to restore.
    [[nodiscard]] Entity* boundCameraEntity(Scene& scene);

  private:
    uint32_t applyCurrentFrame();
    /// Bind the loaded document against `scene`. On failure the error is set,
    /// playback stops, and no scene is written.
    [[nodiscard]] bool compileAgainst(Scene& scene);

    FSequence      _sequence;
    FCompiledSequence _compiled;
    bool           _bCompiled     = false;
    std::string    _path;
    std::string    _error;
    SceneResolver  _sceneResolver;
    uint64_t       _frame          = 0;
    /// Fraction of a frame carried to the next tick, in [0, 1).
    double         _frameRemainder = 0.0;
    bool           _bLoaded        = false;
    bool           _bPlaying       = false;
    bool           _bFollowViewport = true;
    /// True once a frame has actually been written to a scene and not stopped
    /// since. Pausing keeps it (a paused pose is still the picture the user
    /// sees); Stop and a new load clear it.
    bool           _bPosed         = false;
    /// Scene identity captured at load, reused when a deferred binding runs on
    /// the first apply.
    std::string    _bindingSceneIdentity;
};

} // namespace ya
