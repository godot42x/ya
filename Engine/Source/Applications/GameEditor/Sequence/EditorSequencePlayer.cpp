#include "GameEditor/Sequence/EditorSequencePlayer.h"

#include "ECS/Entity.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Scene/Core/Scene.h"

#include <algorithm>
#include <utility>

namespace ya
{

EditorSequencePlayer::EditorSequencePlayer(SceneResolver resolver)
    : _sceneResolver(std::move(resolver))
{
}

void EditorSequencePlayer::setSceneResolver(SceneResolver resolver)
{
    _sceneResolver = std::move(resolver);
}

bool EditorSequencePlayer::load(const std::string& path, Scene* bindingScene, std::string sceneIdentity)
{
    FSequence loaded;
    std::string error;
    if (!loadSequence(path, loaded, error)) {
        _error = std::move(error);
        return false;
    }

    // Bind before committing: a document whose targets do not exist must fail
    // here, while the previous document can still be kept intact.
    FCompiledSequence compiled;
    bool bound = false;
    if (bindingScene != nullptr) {
        if (!compileSequence(loaded, *bindingScene, compiled, error, sceneIdentity)) {
            _error = std::move(error);
            return false;
        }
        bound = true;
    }

    _sequence             = std::move(loaded);
    _compiled             = std::move(compiled);
    _bCompiled            = bound;
    _bindingSceneIdentity = std::move(sceneIdentity);
    _path                 = path;
    _error.clear();
    _frame          = 0;
    _frameRemainder = 0.0;
    _bLoaded        = true;
    _bPlaying       = false;
    _bPosed         = false;
    return true;
}

void EditorSequencePlayer::play()
{
    if (!_bLoaded) {
        return;
    }
    _bPlaying = true;
    (void)applyCurrentFrame();
}

void EditorSequencePlayer::pause()
{
    _bPlaying = false;
}

uint32_t EditorSequencePlayer::stop()
{
    _bPlaying       = false;
    _frame          = 0;
    _frameRemainder = 0.0;
    const uint32_t applied = applyCurrentFrame();
    // Stop is the end of this player owning the view: the scene keeps the
    // frame-0 pose it was just left at, the viewport goes back to the editor
    // camera on the very next frame.
    _bPosed = false;
    return applied;
}

uint32_t EditorSequencePlayer::setFrame(uint64_t frame)
{
    if (!_bLoaded) {
        return 0;
    }
    _frame          = std::min(frame, _sequence.duration);
    _frameRemainder = 0.0;
    return applyCurrentFrame();
}

uint32_t EditorSequencePlayer::advance(double deltaSeconds)
{
    if (!_bLoaded || !_bPlaying || _sequence.duration == 0 || !(deltaSeconds > 0.0)) {
        return 0;
    }

    const double frames = deltaSeconds * static_cast<double>(_sequence.frameRate) + _frameRemainder;
    // The epsilon absorbs the representation error of e.g. 0.1 * 30 landing a
    // hair under 3, which would otherwise drop a whole frame every so often.
    const uint64_t whole = static_cast<uint64_t>(frames + 1e-9);
    _frameRemainder      = frames - static_cast<double>(whole);
    if (whole == 0) {
        return 0;
    }

    const uint64_t duration = _sequence.duration;
    uint64_t next = 0;
    if (_sequence.bLoop) {
        // Reduce before adding: a long stall must not overflow the frame count.
        next = (_frame + (whole % duration)) % duration;
    }
    else if (whole >= duration || _frame >= duration - whole) {
        next            = duration;
        _bPlaying       = false;
        _frameRemainder = 0.0;
    }
    else {
        next = _frame + whole;
    }

    _frame = next;
    return applyCurrentFrame();
}

void EditorSequencePlayer::setLoop(bool bLoop)
{
    _sequence.bLoop = bLoop;
    // The compiled copy carries the loop flag apply reads, so it has to move
    // with the document rather than go stale until the next compile.
    _compiled.sequence.bLoop = bLoop;
}

double EditorSequencePlayer::timeSeconds() const
{
    if (!_bLoaded || !(_sequence.frameRate > 0.0f)) {
        return 0.0;
    }
    return static_cast<double>(_frame) / static_cast<double>(_sequence.frameRate);
}

uint32_t EditorSequencePlayer::applyCurrentFrame()
{
    if (!_bLoaded) {
        return 0;
    }
    Scene* scene = _sceneResolver ? _sceneResolver() : nullptr;
    if (!scene) {
        return 0;
    }
    if (!_bCompiled && !compileAgainst(*scene)) {
        return 0;
    }
    const FSequenceApplyResult applied = applyCompiledSequence(*scene, _compiled, _frame);
    if (!applied.error.empty()) {
        // A target that bound at load and then disappeared is still loud: stop
        // rather than leave the scene half-posed from an earlier frame.
        _error   = applied.error;
        _bPlaying = false;
        return 0;
    }
    _error.clear();
    if (applied.applied > 0) {
        _bPosed = true;
    }
    return applied.applied;
}

bool EditorSequencePlayer::compileAgainst(Scene& scene)
{
    FCompiledSequence compiled;
    std::string       error;
    if (!compileSequence(_sequence, scene, compiled, error, _bindingSceneIdentity)) {
        _error    = std::move(error);
        _bPlaying = false;
        return false;
    }
    _compiled  = std::move(compiled);
    _bCompiled = true;
    _error.clear();
    return true;
}

Entity* EditorSequencePlayer::boundCameraEntity(Scene& scene)
{
    if (!_bCompiled || !_bPosed || !_bFollowViewport) {
        return nullptr;
    }
    Entity* camera = nullptr;
    for (FSequenceBinding& binding : _compiled.bindings) {
        std::string reason;
        Entity*     target = resolveSequenceBindingTarget(scene, binding, reason);
        if (target == nullptr || !target->hasComponent<CameraComponent>()) {
            continue;
        }
        if (camera != nullptr && camera != target) {
            // Two different camera entities: do not guess which one the author
            // meant, keep the FreeCamera and let the panel show the document.
            return nullptr;
        }
        camera = target;
    }
    return camera;
}

} // namespace ya
