#pragma once

#include "Audio/AudioSystem.h"
#include "Core/Common/AssetRef.h"

namespace ya
{

/// Asset type of a sound the audio backend can decode. The extension list is the
/// decoder's own -- stb_vorbis decodes ogg -- so this row is the one place that says
/// which files are audio, and the editor/picker read it instead of restating the set.
struct YA_AUDIO_API AudioAssetRef : public AssetRef<AudioClip>
{
    YA_REFLECT_BEGIN(AudioAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    AudioAssetRef() = default;
    explicit AudioAssetRef(const std::string& path) : AssetRef<AudioClip>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "Audio",
            .displayName  = "Select Audio",
            .extensions   = {".ogg"},
            .refType      = type_index_v<AudioAssetRef>,
            .resourceType = type_index_v<AudioClip>,
        };
    }
};

} // namespace ya
