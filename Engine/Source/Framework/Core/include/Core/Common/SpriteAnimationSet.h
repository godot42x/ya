#pragma once

#include "Core/Common/AssetId.h"
#include "Core/Common/AssetRefTemplate.h"
#include "Core/Reflection/Reflection.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ya
{

// One named run of sheet frames. `frames` are sheet indices (row-major from
// the top-left of the image), so a walk cycle may revisit a frame: {0, 1, 2, 1}.
// Field names are the clip document: name, frames, fps, bLoop.
struct YA_CORE_API SpriteAnimationClip
{
    YA_REFLECT_BEGIN(SpriteAnimationClip)
    YA_REFLECT_FIELD(name)
    YA_REFLECT_FIELD(frames)
    YA_REFLECT_FIELD(fps)
    YA_REFLECT_FIELD(bLoop)
    YA_REFLECT_END()

    std::string          name;
    std::vector<int32_t> frames;
    float                fps   = 8.0f;
    bool                 bLoop = true;
};

// Shared sprite-sheet animation document (.yaanim.json). Several entities
// point at one file; the component only chooses which clip is playing.
//
// The image is cut into a uniform `columns` x `rows` grid. A frame index is
// `row * columns + column`, counted from the top-left (the image-space
// convention of `Sprite2DComponent::uvRect`). One frame's pixel size is the
// texture size divided by that grid; it is not stored.
//
// `atlas` is the sheet texture this set owns. While a frame is showing,
// `SpriteAnimationComponent` writes that path onto the sibling sprite
// (sampler settings stay on the sprite) and writes the frame's uv window.
// Empty is legal and omitted from the file: the sprite keeps its own
// texture, so several skins can share one sheet layout.
struct YA_CORE_API SpriteAnimationSet
{
    YA_REFLECT_BEGIN(SpriteAnimationSet)
    YA_REFLECT_FIELD(atlas)
    YA_REFLECT_FIELD(columns)
    YA_REFLECT_FIELD(rows)
    YA_REFLECT_FIELD(clips)
    YA_REFLECT_END()

    TextureRef                       atlas;
    int32_t                          columns = 1;
    int32_t                          rows    = 1;
    std::vector<SpriteAnimationClip> clips;
    // Identity from the document head; the file, not a sidecar, owns it.
    AssetId uuid = AssetId::generate();

    [[nodiscard]] bool isValid() const { return columns > 0 && rows > 0; }

    /// Image-space window of one sheet frame: (u0, v0, u1, v1). A frame
    /// outside the grid has no window (zero rect).
    [[nodiscard]] glm::vec4 frameRect(int32_t frame) const;

    /// Clip with this name, or nullptr. The pointer addresses `clips`.
    [[nodiscard]] const SpriteAnimationClip* findClip(const std::string& name) const;
};

// Path reference to a .yaanim.json file. Only the path is serialized; the
// document is parsed synchronously on first request and shared between refs
// naming the same file. A ref with a path but no parsed document failed to load.
struct YA_CORE_API SpriteAnimationSetRef : public AssetRef<SpriteAnimationSet>
{
    YA_REFLECT_BEGIN(SpriteAnimationSetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    SpriteAnimationSetRef() = default;
    explicit SpriteAnimationSetRef(const std::string& path) : AssetRef<SpriteAnimationSet>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "SpriteAnimationSet",
            .displayName  = "Select Sprite Animation Set",
            .extensions   = {".yaanim.json"},
            .refType      = type_index_v<SpriteAnimationSetRef>,
            .resourceType = type_index_v<SpriteAnimationSet>,
        };
    }
};

// Parses one .yaanim.json document through reflection, then checks the grid
// and every clip. Returns nullptr with outError set when the document is
// malformed or breaks those rules.
[[nodiscard]] YA_CORE_API std::shared_ptr<SpriteAnimationSet> parseSpriteAnimationSetJson(const std::string& text,
                                                                                         std::string&       outError);

// Reflection JSON of one document, for the editor save path.
[[nodiscard]] YA_CORE_API std::string serializeSpriteAnimationSetJson(const SpriteAnimationSet& set);

} // namespace ya
