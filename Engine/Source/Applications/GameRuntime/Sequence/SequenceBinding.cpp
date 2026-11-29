#include "GameRuntime/Sequence/SequenceBinding.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Log.h"
#include "Core/Reflection/PropertyAccessor.h"
#include "ECS/Component.h"
#include "ECS/ECSRegistry.h"
#include "ECS/Entity.h"
#include "Scene/Core/Scene.h"

#include <reflects-core/lib.h>

#include <format>
#include <optional>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace ya
{
namespace
{
/// A track's human-readable identity for messages: the label plus the id when
/// the document has one, so "which Camera" is never in doubt.
std::string trackLabel(const FSequenceTrack& track)
{
    if (track.entity.empty()) {
        return track.entityId.has_value() ? std::format("(unnamed, id {})", *track.entityId)
                                          : std::string("(unnamed)");
    }
    return track.entityId.has_value() ? std::format("'{}' (id {})", track.entity, *track.entityId)
                                      : std::format("'{}'", track.entity);
}

std::string trackError(std::size_t index,
                       const FSequenceTrack& track,
                       const std::string&    reason)
{
    return std::format("track {} {}: {}.{}: {}",
                       index,
                       trackLabel(track),
                       track.component,
                       track.property,
                       reason);
}

/// The number of numbers a reflected leaf field holds. This is a property of
/// the C++ type, not of any component: teaching the sequencer a new numeric
/// field needs no new entry here.
bool channelCountForType(type_index_t type, std::size_t& channels)
{
    if (type == type_index_v<float>) {
        channels = 1;
        return true;
    }
    if (type == type_index_v<glm::vec2>) {
        channels = 2;
        return true;
    }
    if (type == type_index_v<glm::vec3>) {
        channels = 3;
        return true;
    }
    if (type == type_index_v<glm::vec4>) {
        channels = 4;
        return true;
    }
    return false;
}

/// Last path component, so a document path and a bare name compare fairly.
std::string baseName(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

/// "Content/Scenes/ShadowCascadeFarther.scene.json" and "ShadowCascadeFarther"
/// both reduce to "ShadowCascadeFarther", so a scene known by path can still be
/// compared with a scene known only by name. The suffix stripped is the one the
/// registry declares for the path's type, so this helper holds no spelling of its own.
std::string sceneStem(const std::string& path)
{
    std::string stem = baseName(path);
    const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(stem);
    if (!type) {
        return stem;
    }
    for (const std::string& extension : type->extensions) {
        if (stem.size() > extension.size() && assetPathHasExtension(stem, extension)) {
            stem.resize(stem.size() - extension.size());
            break;
        }
    }
    return stem;
}

/// A scene that never told us who it is cannot refute a document's claim, so
/// the check reports "unverifiable" instead of inventing a mismatch.
bool hasSceneIdentity(const std::string& identity)
{
    return !identity.empty() && identity != "Untitled Scene";
}

bool sameSceneIdentity(const std::string& documented, const std::string& actual)
{
    return documented == actual || sceneStem(documented) == sceneStem(actual);
}

const char* mutationStatusName(reflection::EPropertyMutationStatus status)
{
    using reflection::EPropertyMutationStatus;
    switch (status) {
    case EPropertyMutationStatus::Invalid: return "invalid property";
    case EPropertyMutationStatus::ReadOnly: return "read-only";
    case EPropertyMutationStatus::TypeMismatch: return "type mismatch";
    case EPropertyMutationStatus::Unsupported: return "unsupported";
    case EPropertyMutationStatus::Unavailable: return "unavailable";
    case EPropertyMutationStatus::Unchanged: return "unchanged";
    case EPropertyMutationStatus::Changed: return "changed";
    }
    return "unknown";
}
} // namespace

YA_GAME_RUNTIME_API Entity* resolveSequenceBindingTarget(Scene& scene, FSequenceBinding& binding, std::string& reason)
{
    // Same scene as last time: the cached handle is both faster and a check
    // that the entity still exists there. A different scene (a play clone with
    // the same uuids but different handles) falls through and is re-resolved.
    if (binding.cachedHandle != entt::null && binding.cachedSceneInstance == scene.getInstanceId()) {
        if (Entity* cached = scene.getEntityByEnttID(binding.cachedHandle)) {
            return cached;
        }
    }

    Entity* entity = nullptr;
    if (binding.bById) {
        entity = scene.getEntityByUUID(binding.entityId);
        if (!entity) {
            reason = std::format("no entity with id {} in scene '{}'", binding.entityId, scene.getName());
            return nullptr;
        }
    }
    else {
        entity = scene.getEntityByName(binding.entityName);
        if (!entity) {
            reason = std::format("no entity named '{}' in scene '{}'", binding.entityName, scene.getName());
            return nullptr;
        }
    }

    binding.cachedHandle        = entity->getHandle();
    binding.cachedSceneInstance = scene.getInstanceId();
    return entity;
}

YA_GAME_RUNTIME_API bool compileSequence(const FSequence&   sequence,
                     Scene&             scene,
                     FCompiledSequence& out,
                     std::string&       error,
                     const std::string& sceneIdentity)
{
    FCompiledSequence compiled;
    compiled.sequence = sequence;
    compiled.bindings.reserve(sequence.tracks.size());

    // The document's authoring scene is a promise about which entities its ids
    // mean. Ids are only unique inside one scene, so a mismatch has to stop
    // binding: the same id in another scene would be driven silently.
    if (sequence.scene.empty()) {
        // An old document that never recorded its authoring scene cannot be
        // checked; binding proceeds but the gap is recorded.
        compiled.notes.push_back("文档未声明作者场景，无法校验");
    }
    else {
        const std::string actualIdentity = sceneIdentity.empty() ? scene.getName() : sceneIdentity;
        if (!hasSceneIdentity(actualIdentity)) {
            compiled.notes.push_back(std::format(
                "文档未声明可校验的场景身份（当前场景无名称），跳过校验；文档 scene='{}'", sequence.scene));
        }
        else if (!sameSceneIdentity(sequence.scene, actualIdentity)) {
            error = std::format("序列属于 {}，当前场景 {}，拒绝加载（重定向暂不支持）", sequence.scene,
                                actualIdentity);
            return false;
        }
    }

    for (std::size_t index = 0; index < sequence.tracks.size(); ++index) {
        const FSequenceTrack& track = sequence.tracks[index];
        const std::string     label = trackLabel(track);

        FSequenceBinding binding;
        binding.trackIndex    = index;
        binding.bById         = track.entityId.has_value();
        binding.entityId      = track.entityId.value_or(0);
        binding.entityName    = track.entity;
        binding.componentName = track.component;
        binding.propertyName  = track.property;

        // 1. The entity: id first, name as the documented fallback.
        Entity*     entity = nullptr;
        std::string entityReason;
        if (binding.bById) {
            entity = scene.getEntityByUUID(binding.entityId);
            if (!entity) {
                error = trackError(index, track,
                                   std::format("no entity with id {} in scene '{}'", binding.entityId,
                                               scene.getName()));
                return false;
            }
            if (!track.entity.empty() && entity->getName() != track.entity) {
                compiled.notes.push_back(
                    std::format("track {}: entity id {} is named '{}' but the document labels it '{}' "
                                "(the id wins, so the rename is safe)",
                                index, binding.entityId, entity->getName(), track.entity));
            }
        }
        else {
            entity = scene.getEntityByName(track.entity);
            if (!entity) {
                error = trackError(index, track,
                                   std::format("no entity named '{}' in scene '{}'", track.entity,
                                               scene.getName()));
                return false;
            }
            binding.bNameFallback = true;
            uint64_t existingId = 0;
            if (const auto* id = entity->tryGetComponent<IDComponent>()) {
                existingId = id->_id.value;
            }
            const std::string note =
                std::format("track {}: bound by name '{}' because the document has no entityId; "
                            "add \"entityId\": {} so a rename does not break it",
                            index, track.entity, existingId);
            compiled.notes.push_back(note);
            YA_CORE_WARN("sequence: {}", note);
        }
        binding.targetName          = entity->getName();
        binding.cachedHandle        = entity->getHandle();
        binding.cachedSceneInstance = scene.getInstanceId();

        // 2. The component: a type registered with the ECS, present on the entity.
        const std::optional<type_index_t> componentType =
            ECSRegistry::get().getTypeIndex(FName(track.component));
        if (!componentType.has_value()) {
            error = trackError(index, track,
                               std::format("component '{}' is not registered in this build", track.component));
            return false;
        }
        binding.componentType = *componentType;
        if (!ECSRegistry::get().hasComponent(*componentType, scene.getRegistry(), entity->getHandle())) {
            error = trackError(index, track,
                               std::format("entity '{}' has no {} component", entity->getName(), track.component));
            return false;
        }

        // 3. The reflected field.
        const Class* reflectedClass = ClassRegistry::instance().getClass(*componentType);
        if (reflectedClass == nullptr) {
            error = trackError(index, track,
                               std::format("component '{}' has no reflection registered", track.component));
            return false;
        }
        const ::Property* property = reflectedClass->findPropertyRecursive(track.property);
        if (property == nullptr && !track.property.starts_with('_')) {
            // Legacy documents spell the transform fields "position"/"rotation";
            // the reflected name is "_position". Alias it once, at bind time.
            property = reflectedClass->findPropertyRecursive("_" + track.property);
        }
        if (property == nullptr) {
            error = trackError(index, track,
                               std::format("component '{}' has no reflected field '{}'", track.component,
                                           track.property));
            return false;
        }
        binding.property     = property;
        binding.propertyName = property->name;
        if (!reflection::PropertyAccessor::isEditable(*property)) {
            error = trackError(index, track, std::format("field '{}' is not editable", property->name));
            return false;
        }

        // 4. The value width must match the field it is written to.
        std::size_t expectedChannels = 0;
        if (!channelCountForType(property->typeIndex, expectedChannels)) {
            error = trackError(index, track,
                               std::format("field '{}' has type '{}', which the sequencer cannot write "
                                           "(float, vec2, vec3 and vec4 only)",
                                           property->name, property->getTypeName()));
            return false;
        }
        binding.channelCount        = expectedChannels;
        const std::size_t authored = track.keys.empty() ? 0 : track.keys.front().value.channels.size();
        if (authored != expectedChannels) {
            error = trackError(index, track,
                               std::format("field '{}' expects {} channel(s), the document has {}", property->name,
                                           expectedChannels, authored));
            return false;
        }

        compiled.bindings.push_back(std::move(binding));
    }

    for (const std::string& note : compiled.notes) {
        YA_CORE_INFO("sequence binding: {}", note);
    }

    out = std::move(compiled);
    return true;
}

namespace
{
/// Exact structural comparison, used only to invalidate the legacy entry
/// point's one-entry cache if a caller mutates a document in place. Cheap
/// relative to binding (it walks the keys it already owns).
bool sameDocument(const FSequence& a, const FSequence& b)
{
    if (a.duration != b.duration || a.bLoop != b.bLoop || a.frameRate != b.frameRate ||
        a.scene != b.scene || a.tracks.size() != b.tracks.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.tracks.size(); ++i) {
        const FSequenceTrack& x = a.tracks[i];
        const FSequenceTrack& y = b.tracks[i];
        if (x.entityId != y.entityId || x.entity != y.entity || x.component != y.component ||
            x.property != y.property || x.keys.size() != y.keys.size()) {
            return false;
        }
        for (std::size_t k = 0; k < x.keys.size(); ++k) {
            if (x.keys[k].frame != y.keys[k].frame || x.keys[k].value.channels != y.keys[k].value.channels) {
                return false;
            }
        }
    }
    return true;
}
} // namespace

YA_GAME_RUNTIME_API uint32_t applySequence(Scene& scene, const FSequence& sequence, uint64_t frame,
                       const std::string& sceneIdentity)
{
    static thread_local const FSequence* cachedDocument = nullptr;
    static thread_local FSequence         cachedContent;
    static thread_local uint64_t          cachedScene  = 0;
    static thread_local std::string       cachedIdentity;
    static thread_local bool              cachedFailed = false;
    static thread_local FCompiledSequence cached;

    // The cache key includes the identity binding actually compares against, so
    // a scene that is renamed (or a caller that starts passing the document
    // path) re-binds instead of replaying an earlier verdict.
    const std::string effectiveIdentity = sceneIdentity.empty() ? scene.getName() : sceneIdentity;
    if (cachedDocument != &sequence || cachedScene != scene.getInstanceId() ||
        cachedIdentity != effectiveIdentity || !sameDocument(cachedContent, sequence)) {
        cachedDocument = &sequence;
        cachedContent  = sequence;
        cachedScene    = scene.getInstanceId();
        cachedIdentity = effectiveIdentity;
        cachedFailed   = false;
        FCompiledSequence compiled;
        std::string       error;
        if (compileSequence(sequence, scene, compiled, error, sceneIdentity) && compiled.isCompiled()) {
            cached = std::move(compiled);
        }
        else {
            // One report per (document, scene), not one per frame: a broken
            // document is news the first time and noise afterwards.
            YA_CORE_WARN("sequence: {}", error.empty() ? "sequence has no tracks to bind" : error);
            cachedFailed = true;
            cached       = FCompiledSequence{};
        }
    }
    if (cachedFailed) {
        return 0;
    }
    const FSequenceApplyResult result = applyCompiledSequence(scene, cached, frame);
    if (!result.error.empty()) {
        YA_CORE_WARN("sequence: {}", result.error);
        return 0;
    }
    return result.applied;
}

bool loadCompiledSequence(const std::string& path,
                          Scene&             scene,
                          FCompiledSequence& out,
                          std::string&       error,
                          const std::string& sceneIdentity)
{
    FSequence sequence;
    if (!loadSequence(path, sequence, error)) {
        return false;
    }
    return compileSequence(sequence, scene, out, error, sceneIdentity);
}

YA_GAME_RUNTIME_API FSequenceApplyResult applyCompiledSequence(Scene& scene, FCompiledSequence& compiled, uint64_t frame)
{
    FSequenceApplyResult result;
    if (!compiled.isCompiled()) {
        result.error = "sequence is not compiled";
        return result;
    }

    const FSequence& sequence = compiled.sequence;
    uint64_t         time     = frame;
    if (sequence.bLoop && sequence.duration > 0) {
        time %= sequence.duration;
    }

    for (std::size_t index = 0; index < compiled.bindings.size(); ++index) {
        FSequenceBinding&     binding = compiled.bindings[index];
        const FSequenceTrack& track   = sequence.tracks[index];
        const std::string       label   = trackLabel(track);

        const std::optional<FSequenceValue> value = sampleSequenceTrack(track, time);
        if (!value.has_value()) {
            result.error = trackError(index, track, "the track has no keys");
            return result;
        }

        std::string reason;
        Entity*     entity = resolveSequenceBindingTarget(scene, binding, reason);
        if (entity == nullptr) {
            result.error = trackError(index, track, reason);
            return result;
        }

        void* instance = ECSRegistry::get().getComponent(binding.componentType, scene.getRegistry(),
                                                         entity->getHandle());
        if (instance == nullptr) {
            result.error = trackError(index, track,
                                      std::format("entity '{}' no longer has {}",
                                                  entity->getName(), binding.componentName));
            return result;
        }

        const reflection::FPropertySlot slot = reflection::FPropertySlot::field(*binding.property);
        reflection::FPropertyMutationResult written;
        const std::vector<float>& channels = value->channels;
        switch (binding.channelCount) {
        case 1:
            written = reflection::PropertyAccessor::setResult(slot, instance, channels[0]);
            break;
        case 2:
            written = reflection::PropertyAccessor::setResult(slot, instance, glm::vec2(channels[0], channels[1]));
            break;
        case 3:
            written = reflection::PropertyAccessor::setResult(
                slot, instance, glm::vec3(channels[0], channels[1], channels[2]));
            break;
        case 4:
            written = reflection::PropertyAccessor::setResult(
                slot, instance, glm::vec4(channels[0], channels[1], channels[2], channels[3]));
            break;
        default:
            result.error = trackError(index, track, "internal: unbound channel count");
            return result;
        }
        if (!written.accepted()) {
            result.error = trackError(index, track,
                                      std::format("reflection write failed: {}", mutationStatusName(written.status)));
            return result;
        }

        // A reflected write bypasses the component's typed setters, so the
        // component's own reaction has to run explicitly -- TransformComponent
        // marks itself dirty there, and without it the matrices (and therefore
        // the picture) never follow the values. This is the same pair the
        // inspector performs for every reflected edit: onEdit, then the scene
        // funnel so derived-work processors hear about it once.
        if (auto* component = static_cast<IComponent*>(instance)) {
            component->onEdit();
        }
        scene.notifyComponentEdited(entity->getHandle(), binding.componentType);
        ++result.applied;
    }
    return result;
}

} // namespace ya
