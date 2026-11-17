#include "AssimpImportInternal.h"

#include <assimp/scene.h>

#include <vector>

namespace ya::assimp_import
{
namespace
{

void addAnimationChannel(AssimpImportState& state, tinygltf::Animation& animation, int nodeIndex, const char* path,
                         const std::vector<float>& times, const std::vector<float>& values, int components)
{
    if (times.empty() || values.empty()) {
        return;
    }
    tinygltf::AnimationSampler sampler;
    sampler.input  = addFloatAccessor(state.model, times, 1, 0);
    sampler.output = addFloatAccessor(state.model, values, components, 0);
    animation.samplers.push_back(sampler);
    tinygltf::AnimationChannel outChannel;
    outChannel.sampler     = static_cast<int>(animation.samplers.size()) - 1;
    outChannel.target_node = nodeIndex;
    outChannel.target_path = path;
    animation.channels.push_back(outChannel);
}

void writeTranslationKeys(AssimpImportState& state, tinygltf::Animation& animation, const aiNodeAnim* channel,
                          int nodeIndex, double ticksPerSec)
{
    if (channel->mNumPositionKeys == 0) {
        return;
    }
    std::vector<float> times;
    std::vector<float> values;
    for (uint32_t k = 0; k < channel->mNumPositionKeys; ++k) {
        times.push_back(static_cast<float>(channel->mPositionKeys[k].mTime / ticksPerSec));
        glm::vec3 value(channel->mPositionKeys[k].mValue.x, channel->mPositionKeys[k].mValue.y, channel->mPositionKeys[k].mValue.z);
        if (state.bFlip) {
            value = flipHandedness(value);
        }
        values.push_back(value.x);
        values.push_back(value.y);
        values.push_back(value.z);
    }
    addAnimationChannel(state, animation, nodeIndex, "translation", times, values, 3);
}

void writeRotationKeys(AssimpImportState& state, tinygltf::Animation& animation, const aiNodeAnim* channel,
                       int nodeIndex, double ticksPerSec)
{
    if (channel->mNumRotationKeys == 0) {
        return;
    }
    std::vector<float> times;
    std::vector<float> values;
    for (uint32_t k = 0; k < channel->mNumRotationKeys; ++k) {
        times.push_back(static_cast<float>(channel->mRotationKeys[k].mTime / ticksPerSec));
        const aiQuaternion& rawQuat = channel->mRotationKeys[k].mValue;
        glm::quat           q       = state.bFlip ? flipHandedness(glm::quat(rawQuat.w, rawQuat.x, rawQuat.y, rawQuat.z))
                                                  : glm::quat(rawQuat.w, rawQuat.x, rawQuat.y, rawQuat.z);
        values.push_back(q.x);
        values.push_back(q.y);
        values.push_back(q.z);
        values.push_back(q.w);
    }
    addAnimationChannel(state, animation, nodeIndex, "rotation", times, values, 4);
}

void writeScaleKeys(AssimpImportState& state, tinygltf::Animation& animation, const aiNodeAnim* channel,
                    int nodeIndex, double ticksPerSec)
{
    if (channel->mNumScalingKeys == 0) {
        return;
    }
    std::vector<float> times;
    std::vector<float> values;
    for (uint32_t k = 0; k < channel->mNumScalingKeys; ++k) {
        times.push_back(static_cast<float>(channel->mScalingKeys[k].mTime / ticksPerSec));
        const aiVector3D& value = channel->mScalingKeys[k].mValue;
        values.push_back(value.x);
        values.push_back(value.y);
        values.push_back(value.z);
    }
    addAnimationChannel(state, animation, nodeIndex, "scale", times, values, 3);
}

} // namespace

bool writeAnimations(AssimpImportState& state, std::string& error)
{
    (void)error;
    const aiScene& scene = state.scene;
    for (uint32_t animIndex = 0; animIndex < scene.mNumAnimations; ++animIndex) {
        const aiAnimation* raw = scene.mAnimations[animIndex];
        if (raw == nullptr) {
            continue;
        }
        tinygltf::Animation animation;
        animation.name           = raw->mName.C_Str();
        const double ticksPerSec = raw->mTicksPerSecond > 0.0 ? raw->mTicksPerSecond : 1.0;
        for (uint32_t channelIndex = 0; channelIndex < raw->mNumChannels; ++channelIndex) {
            const aiNodeAnim* channel = raw->mChannels[channelIndex];
            if (channel == nullptr) {
                continue;
            }
            const auto node = state.nodeIndexByName.find(channel->mNodeName.C_Str());
            if (node == state.nodeIndexByName.end()) {
                continue;
            }
            writeTranslationKeys(state, animation, channel, node->second, ticksPerSec);
            writeRotationKeys(state, animation, channel, node->second, ticksPerSec);
            writeScaleKeys(state, animation, channel, node->second, ticksPerSec);
        }
        if (animation.channels.empty()) {
            continue;
        }
        state.animationLabels.push_back(
            state.labels.make("Animation", raw->mName.C_Str(), static_cast<int>(animIndex)));
        state.animationIds.push_back(state.context.claimSubasset(state.animationLabels.back()));
        state.model.animations.push_back(std::move(animation));
    }
    return true;
}

} // namespace ya::assimp_import
