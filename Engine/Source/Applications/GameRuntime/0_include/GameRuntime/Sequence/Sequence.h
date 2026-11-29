#pragma once

#include "Core/Api.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ya
{
struct Scene;

/// One keyframed value. 1 to 4 numbers, so a float and a vector are the same
/// kind of track and the applier decides which the property wants.
struct FSequenceValue
{
    std::vector<float> channels;
};

struct FSequenceKey
{
    uint64_t       frame = 0;
    FSequenceValue value;
};

/// One animated property of one component of one entity, keyed in frames.
///
/// A track names its target the way a person reads the scene: entity, component,
/// property. The path is data, so a new experiment is a new document rather than
/// another command-line switch.
struct FSequenceTrack
{
    /// Stable target identity: the scene document's "id", which is the entity's
    /// IDComponent uuid. Documents written before ids were recorded leave this
    /// empty and fall back to \c entity. When both are present \c entityId wins
    /// and \c entity is only the human-readable label.
    std::optional<uint64_t>  entityId;
    std::string              entity;
    std::string              component;
    std::string              property;
    std::vector<FSequenceKey> keys;
};

struct FSequence
{
    uint64_t                duration = 0;
    bool                    bLoop    = false;
    /// Frames per second the document's frame numbers are played at. Optional
    /// in the document; 30 is the historical fallback, so an old recording
    /// without the field still means what it meant.
    float                   frameRate = 30.0f;
    /// Optional authoring scene this recording was captured against.
    /// Binding compares it with the scene being driven and refuses a mismatch:
    /// ids are only unique within a scene, so a same-id entity in another scene
    /// would otherwise be driven silently. Cross-scene retargeting is a future
    /// capability and is rejected today. An empty value (old documents) is
    /// allowed and recorded as unverifiable.
    std::string             scene;
    std::vector<FSequenceTrack> tracks;
};

/// Strict: a malformed sequence is an error, never a silently different path.
[[nodiscard]] YA_GAME_RUNTIME_API bool loadSequence(const std::string& path, FSequence& out, std::string& error);

/// Value of one track at `frame`; nullopt when the track has no keys.
[[nodiscard]] std::optional<FSequenceValue> sampleSequenceTrack(const FSequenceTrack& track, uint64_t frame);

/// Legacy entry point: sample `sequence` at `frame` and write every track.
///
/// Kept so existing callers (the automation recording path) compile unchanged.
/// It binds the document once per (document, scene) and then applies the
/// compiled result, so it is not the silent per-frame name match the sequencer
/// used to do: a target that cannot be bound is logged with the track, entity,
/// component and field, and nothing is written. New code should call
/// compileSequence once and applyCompiledSequence per frame.
///
/// `sceneIdentity` is the current scene's document path when the caller knows
/// it; empty falls back to the scene's own name. A caller that knows the path
/// should pass it, so a scene whose name was never recorded is still checked
/// against the document's authoring scene instead of skipping the check.
YA_GAME_RUNTIME_API uint32_t applySequence(Scene&             scene,
                       const FSequence&   sequence,
                       uint64_t           frame,
                       const std::string& sceneIdentity = {});

} // namespace ya