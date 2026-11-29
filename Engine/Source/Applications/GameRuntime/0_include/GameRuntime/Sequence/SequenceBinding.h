#pragma once

#include "Core/Api.h"
#include "Core/TypeIndex.h"
#include "GameRuntime/Sequence/Sequence.h"

#include <entt/entt.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct Property;

namespace ya
{
struct Scene;
struct Entity;

/// One track's target, resolved once against a scene.
///
/// Everything the per-frame applier needs was decided at bind time: which
/// entity, which component type, which reflected field, and how many numbers
/// the field holds. The fields below are the compiled form of the document's
/// strings, so the applier never matches component or property names again.
struct FSequenceBinding
{
    /// 0-based document track index, so an error names the same track the
    /// author sees in the JSON.
    std::size_t      trackIndex = 0;
    /// True when the document carried an entityId and this binding used it.
    bool             bById      = false;
    /// Entity document id (IDComponent uuid). Meaningful only when bById.
    uint64_t         entityId   = 0;
    /// The document's readable label; also the lookup key when !bById.
    std::string      entityName;
    /// The entity's name at bind time, kept for diagnostics only.
    std::string      targetName;
    std::string      componentName;
    /// Reflected field name actually written (the legacy "position" spelling
    /// is canonicalised to "_position" here).
    std::string      propertyName;
    type_index_t     componentType = 0;
    const ::Property* property     = nullptr;
    /// Numbers the field holds: 1 for float, 2/3/4 for vec2/vec3/vec4.
    std::size_t      channelCount  = 0;
    /// True when the document had no entityId and the entity was found by name.
    /// The compile notes (and the log) say so, because a rename will break it.
    bool             bNameFallback = false;

    /// Last scene the entity was resolved in, and the handle there. Re-resolving
    /// per scene keeps a play clone (same uuids, different handles) working
    /// without trusting a handle from another registry.
    entt::entity     cachedHandle        = entt::null;
    uint64_t         cachedSceneInstance = 0;
};

/// A document plus its per-track bindings, usable as-is every frame.
struct FCompiledSequence
{
    FSequence                    sequence;
    std::vector<FSequenceBinding> bindings; ///< parallel to sequence.tracks
    /// Non-fatal remarks from binding (a name fallback, an id/name mismatch).
    std::vector<std::string>     notes;

    /// A document always has at least one track (loadSequence refuses an empty
    /// list), so "no tracks" means "not compiled yet" rather than "vacuously
    /// complete".
    [[nodiscard]] bool isCompiled() const
    {
        return !sequence.tracks.empty() && bindings.size() == sequence.tracks.size();
    }
};

/// Resolve every track of `sequence` against `scene`.
///
/// Fails on the first track that cannot be bound, leaving `out` untouched and
/// filling `error` with the track index, entity, component, field and reason.
/// A track with a target that does not exist is an authoring error the caller
/// must see at load; there is no "skip it and keep going" path any more.
///
/// `sceneIdentity` is what the caller knows the current scene by (preferably
/// its document path; empty falls back to `scene.getName()`). When the document
/// names an authoring scene and that identity disagrees, binding fails: ids are
/// only unique per scene, so binding by id across scenes would drive a same-id
/// entity of another scene silently. Retargeting is a future capability; for
/// now a mismatch is always refused. An empty document scene is allowed but
/// recorded as unverifiable.
[[nodiscard]] YA_GAME_RUNTIME_API bool compileSequence(const FSequence&   sequence,
                                   Scene&             scene,
                                   FCompiledSequence& out,
                                   std::string&       error,
                                   const std::string& sceneIdentity = {});

/// Parse `path` and bind it against `scene` in one step.
[[nodiscard]] bool loadCompiledSequence(const std::string& path,
                                        Scene&             scene,
                                        FCompiledSequence& out,
                                        std::string&       error,
                                        const std::string& sceneIdentity = {});

struct FSequenceApplyResult
{
    uint32_t    applied = 0;
    /// Empty on success. On failure it names the track and the reason, so a
    /// binding that stopped matching the scene is never silent.
    std::string error;
};

/// Write every bound track's sampled value into `scene` for `frame`.
///
/// Values go through PropertyAccessor (a typed, range-checked reflection
/// write); every write is followed by Scene::notifyComponentEdited, which is
/// what keeps caches and listeners in step with reflected writes.
/// Non-const because the per-track scene handle cache is refreshed here; the
/// document and bindings themselves are never edited.
[[nodiscard]] YA_GAME_RUNTIME_API FSequenceApplyResult applyCompiledSequence(Scene& scene, FCompiledSequence& compiled, uint64_t frame);

/// The entity a binding points at in `scene`, resolving (and re-caching) the
/// handle when the scene is not the one the binding was last used in. Null
/// when the entity cannot be found; `reason` then says why.
[[nodiscard]] YA_GAME_RUNTIME_API Entity* resolveSequenceBindingTarget(Scene& scene, FSequenceBinding& binding, std::string& reason);

} // namespace ya
