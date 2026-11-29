#pragma once

#include "RHI/Core/Image.h"

#include <memory>
#include <string>
#include <vector>

namespace ya
{

struct ImageResource;

struct RenderViewportDebugCatalog
{
    struct Slot
    {
        std::string             label;
        uint32_t                categoryIndex = 0;
        EImageAspect::T         aspectFlags   = EImageAspect::Color;
        // Array layer this slot's view resolves to (one shadow cascade, one cube
        // face). A reader that copies the image without it reads layer 0 for
        // every slot, which makes distinct targets look identical.
        uint32_t                layerIndex    = 0;
        glm::vec4               tint          = glm::vec4(1.0f);
    };

    struct Category
    {
        std::string id;
        std::string label;
    };

    enum class EGroupType
    {
        Generic,
        CubeMapFaces,
        CubeMapMipFaces,
    };

    struct Group
    {
        std::string              label;
        EGroupType               type = EGroupType::Generic;
        uint32_t                 categoryIndex = 0;
        uint32_t                 beginIndex = 0;
        uint32_t                 slotCount = 0;
        uint32_t                 groupSize = 1;
        std::vector<std::string> itemLabels;
    };

    std::vector<Category> categories;
    std::vector<Slot>     slots;
    std::vector<Group>    groups;
};

struct RenderViewportDebugImageSlot
{
    IImageView*                 defaultView = nullptr;
    std::shared_ptr<IImageView> ownedView;
    std::shared_ptr<IImage>     image;
};

struct RenderViewportSnapshot
{
    bool bForwardPipeline = false;

    std::shared_ptr<ImageResource>            viewportImageOwner = nullptr;
    IImageView*                               viewportImageView  = nullptr;
    // Scene depth of the same viewport render, exposed so editor overlays
    // (e.g. collision debug wireframes) can depth-test against the world.
    std::shared_ptr<ImageResource>            viewDepthOwner = nullptr;
    // R32 viewport target holding per-pixel entity ids (editor picking).
    std::shared_ptr<ImageResource>            entityIdImageOwner = nullptr;
    std::shared_ptr<const RenderViewportDebugCatalog> debugCatalog = nullptr;
    std::vector<RenderViewportDebugImageSlot>         debugImages;
};

} // namespace ya
