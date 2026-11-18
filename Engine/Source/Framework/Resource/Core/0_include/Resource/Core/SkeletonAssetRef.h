#pragma once

#include "Core/Common/AssetRef.h"
#include "Core/Reflection/Reflection.h"
#include "Resource/Core/Skeleton.h"

namespace ya
{

/// Bind a skeleton (skin) imported from glb-v1.
struct SkinAssetRef : public AssetRef<Skeleton>
{
    YA_REFLECT_BEGIN(SkinAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    SkinAssetRef() = default;
    explicit SkinAssetRef(const std::string& path) : AssetRef<Skeleton>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{.name = "Skin", .displayName = "Select Skin", .extensions = {},
                             .refType = type_index_v<SkinAssetRef>, .resourceType = type_index_v<Skeleton>};
    }
};

/// Bind one animation clip decoded from the same glb-v1 source.
struct AnimationAssetRef : public AssetRef<SkeletonAnimationClip>
{
    YA_REFLECT_BEGIN(AnimationAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    AnimationAssetRef() = default;
    explicit AnimationAssetRef(const std::string& path) : AssetRef<SkeletonAnimationClip>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{.name = "Animation", .displayName = "Select Animation", .extensions = {},
                             .refType = type_index_v<AnimationAssetRef>,
                             .resourceType = type_index_v<SkeletonAnimationClip>};
    }
};

} // namespace ya
