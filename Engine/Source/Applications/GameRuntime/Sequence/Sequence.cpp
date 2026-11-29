#include "GameRuntime/Sequence/Sequence.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <unordered_set>

namespace ya
{
namespace
{
constexpr std::size_t kMaxChannels = 4;

bool readValue(const nlohmann::json& value, FSequenceValue& out, std::string& error)
{
    if (value.is_number()) {
        out.channels = {value.get<float>()};
        return true;
    }
    if (!value.is_array() || value.empty() || value.size() > kMaxChannels) {
        error = "value must be a number or an array of 1 to 4 numbers";
        return false;
    }
    out.channels.clear();
    for (const auto& channel : value) {
        if (!channel.is_number()) {
            error = "value array must contain only numbers";
            return false;
        }
        out.channels.push_back(channel.get<float>());
    }
    return true;
}

} // namespace

YA_GAME_RUNTIME_API bool loadSequence(const std::string& path, FSequence& out, std::string& error)
{
    std::string text;
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    if (vfs == nullptr || !vfs->readFileToString(path, text)) {
        error = std::format("cannot open sequence {}", path);
        return false;
    }

    nlohmann::json document;
    try {
        document = nlohmann::json::parse(text);
    }
    catch (const std::exception& exception) {
        error = std::format("sequence {} is not valid JSON: {}", path, exception.what());
        return false;
    }

    if (!document.is_object()) {
        error = "sequence must be an object";
        return false;
    }

    FSequence sequence;
    sequence.bLoop = document.value("loop", false);

    const auto frameRate = document.find("frameRate");
    if (frameRate != document.end()) {
        // A playback rate of zero is not "static": it would make the editor's
        // time->frame map divide by zero. Refuse it like any other malformed
        // sequence.
        if (!frameRate->is_number()) {
            error = "sequence.frameRate must be a number";
            return false;
        }
        const float rate = frameRate->get<float>();
        if (!(rate > 0.0f)) {
            error = std::format("sequence.frameRate must be positive, got {}", rate);
            return false;
        }
        sequence.frameRate = rate;
    }

    // Advisory: the scene this recording was authored in. A mismatch is worth
    // mentioning, never worth refusing, so it only becomes a log line.
    sequence.scene = document.value("scene", std::string{});
    if (!sequence.scene.empty()) {
        YA_CORE_INFO("sequence {} was authored against scene '{}'", path, sequence.scene);
    }

    const auto tracks = document.find("tracks");
    if (tracks == document.end() || !tracks->is_array() || tracks->empty()) {
        error = "sequence.tracks must be a non-empty array";
        return false;
    }

    std::unordered_set<std::string> seen;
    for (const auto& entry : *tracks) {
        FSequenceTrack track;
        const auto entityId = entry.find("entityId");
        if (entityId != entry.end()) {
            if (!entityId->is_number_integer()) {
                error = std::format("track {}: entityId must be an integer", sequence.tracks.size());
                return false;
            }
            track.entityId = entityId->get<uint64_t>();
        }
        track.entity    = entry.value("entity", std::string{});
        track.component = entry.value("component", std::string{});
        track.property  = entry.value("property", std::string{});
        if ((!track.entityId.has_value() && track.entity.empty()) || track.component.empty() ||
            track.property.empty()) {
            error = std::format("track {} needs entityId (or entity), component and property",
                                sequence.tracks.size());
            return false;
        }
        // Identity is the bound target, not the label: two tracks on the same
        // entity that disagree about its name are still the same target.
        const std::string identity =
            (track.entityId.has_value() ? std::format("id:{}", *track.entityId) : track.entity) + '/' +
            track.component + '/' + track.property;
        if (!seen.insert(identity).second) {
            error = std::format("track {} is declared twice", identity);
            return false;
        }

        const auto keys = entry.find("keys");
        if (keys == entry.end() || !keys->is_array() || keys->empty()) {
            error = std::format("track {} needs a non-empty keys array", identity);
            return false;
        }

        for (const auto& keyEntry : *keys) {
            FSequenceKey key;
            key.frame = keyEntry.value("frame", uint64_t{0});
            const auto value = keyEntry.find("value");
            if (value == keyEntry.end()) {
                error = std::format("track {} key at frame {} has no value", identity, key.frame);
                return false;
            }
            std::string valueError;
            if (!readValue(*value, key.value, valueError)) {
                error = std::format("track {} key at frame {}: {}", identity, key.frame, valueError);
                return false;
            }
            if (!track.keys.empty()) {
                if (key.frame <= track.keys.back().frame) {
                    error = std::format("track {} keys must strictly increase; frame {} repeats or goes back",
                                         identity, key.frame);
                    return false;
                }
                if (key.value.channels.size() != track.keys.back().value.channels.size()) {
                    error = std::format("track {} mixes value widths at frame {}", identity, key.frame);
                    return false;
                }
            }
            track.keys.push_back(key);
        }
        sequence.tracks.push_back(std::move(track));
    }

    sequence.duration = document.value("duration", uint64_t{0});
    if (sequence.duration == 0) {
        for (const auto& track : sequence.tracks) {
            sequence.duration = std::max(sequence.duration, track.keys.back().frame);
        }
    }
    if (sequence.bLoop && sequence.duration == 0) {
        error = "a looping sequence needs a positive duration";
        return false;
    }

    out = std::move(sequence);
    return true;
}

std::optional<FSequenceValue> sampleSequenceTrack(const FSequenceTrack& track, uint64_t frame)
{
    if (track.keys.empty()) {
        return std::nullopt;
    }
    if (frame <= track.keys.front().frame) {
        return track.keys.front().value;
    }
    if (frame >= track.keys.back().frame) {
        return track.keys.back().value;
    }

    for (std::size_t index = 1; index < track.keys.size(); ++index) {
        const FSequenceKey& next = track.keys[index];
        if (frame > next.frame) {
            continue;
        }
        const FSequenceKey& current = track.keys[index - 1];
        const float span = static_cast<float>(next.frame - current.frame);
        const float t    = span > 0.0f ? static_cast<float>(frame - current.frame) / span : 0.0f;

        FSequenceValue blended;
        blended.channels.resize(current.value.channels.size());
        for (std::size_t channel = 0; channel < blended.channels.size(); ++channel) {
            blended.channels[channel] =
                current.value.channels[channel] +
                (next.value.channels[channel] - current.value.channels[channel]) * t;
        }
        return blended;
    }
    return track.keys.back().value;
}

} // namespace ya