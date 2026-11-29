#pragma once

#include "Core/Base.h"
#include "Core/Delegate.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/RenderDefines.h"
#include "RHI/Core/Sampler.h"

#include <array>
#include <span>
#include <vector>

namespace ya
{

struct IRender;
struct IRenderResourceFactory;

// Forward declaration
template <typename ComponentType>
struct ColorRGBA
{
    using ty = ComponentType;
    ty r;
    ty g;
    ty b;
    ty a;
};

struct ITexture
{
};

using ColorU8_t = ColorRGBA<uint8_t>;

/// Declares the default sampler a texture wants to be sampled with, set once
/// at creation (NOT inferred per-frame from the label string — see
/// QuadRender::resolveSamplerForTexture). This keeps glyph atlas sampling
/// decisions off the hot draw path.
enum class ESamplerCategory : uint8_t
{
    Default      = 0, // linear + repeat (general color textures)
    ClampLinear,      // SDF glyph atlas: lerp distance field, clamp to edge
    ClampNearest,     // bitmap/coverage glyph atlas: snap texels, clamp to edge
};

/// Sampling view over an ImageResource (RENDER-AUTH-02): it owns no storage,
/// so extent and format are the resource's, never a second copy. Storage is
/// created by createImageResource() and filled by the upload/write verbs in
/// RHI/Core/ImageResource.h.
struct YA_RHI_API Texture
{
    std::string _label;
    ESamplerCategory _samplerCategory = ESamplerCategory::Default;

    std::shared_ptr<ImageResource> resource;
    std::vector<RetainedResource>  retainedResources;

    Texture() = default;
    virtual ~Texture() = default;

    // Disable copy, allow move
    Texture(const Texture&)            = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&&)                 = default;
    Texture& operator=(Texture&&)      = default;

    /// Binds a sampling view to an existing resource. Returns nullptr when the
    /// resource is null (there is nothing to view).
    [[nodiscard]] static std::shared_ptr<Texture> from(std::shared_ptr<ImageResource> resource,
                                                       const std::string& label = {},
                                                       ESamplerCategory samplerCategory = ESamplerCategory::Default);

    // Platform-independent accessors
    [[nodiscard]] std::shared_ptr<ImageResource> getResourceShared() const { return resource; }
    [[nodiscard]] IImage*                 getImage() const { return resource ? resource->getImage() : nullptr; }
    [[nodiscard]] std::shared_ptr<IImage> getImageShared() const { return resource ? resource->getImageShared() : nullptr; }
    [[nodiscard]] IImageView*             getImageView() const { return resource ? resource->getImageView() : nullptr; }
    [[nodiscard]] std::shared_ptr<IImageView> getImageViewShared() const { return resource ? resource->getImageViewShared() : nullptr; }
    const std::vector<RetainedResource>& getRetainedResources() const { return retainedResources; }

    uint32_t   getWidth() const { return resource ? resource->getWidth() : 0; }
    uint32_t   getHeight() const { return resource ? resource->getHeight() : 0; }
    EFormat::T getFormat() const { return resource ? resource->getFormat() : EFormat::Undefined; }
    Extent2D   getExtent() const { return resource ? resource->getExtent() : Extent2D{}; }

    void               setLabel(const std::string& label);
    const std::string& getLabel() const { return _label; }

    /// Sampler category declared at creation (see ESamplerCategory). Drives
    /// QuadRender::resolveSamplerForTexture without per-frame label matching.
    void             setSamplerCategory(ESamplerCategory cat) { _samplerCategory = cat; }
    [[nodiscard]] ESamplerCategory getSamplerCategory() const { return _samplerCategory; }

    bool isValid() const { return resource && resource->isValid(); }
};

/**
 * @brief Lightweight runtime texture binding - replaces TextureView
 *
 * Holds only the resolved resource pointers (Texture + Sampler).
 * Does NOT store bEnable (that belongs in the param UBO).
 * Provides convenience accessors that return GPU Handles with fallback.
 */
struct YA_RHI_API TextureBinding
{
    ya::Ptr<Texture> texture = nullptr;
    ya::Ptr<Sampler> sampler = nullptr;

    [[nodiscard]] bool isValid() const { return texture && sampler; }

    /**
     * @brief Get the GPU image-view handle, falling back to white texture if unset.
     */
    [[nodiscard]] ImageViewHandle getImageViewHandle() const;

    /**
     * @brief Get the GPU sampler handle, falling back to default sampler if unset.
     */
    [[nodiscard]] SamplerHandle getSamplerHandle() const;

    // Convenience accessors
    Texture* getTexture() const { return texture.get(); }
    Sampler* getSampler() const { return sampler.get(); }

    void setTexture(ya::Ptr<Texture> tex) { texture = std::move(tex); }
    void setSampler(ya::Ptr<Sampler> smp) { sampler = std::move(smp); }

    void clear()
    {
        texture = nullptr;
        sampler = nullptr;
    }
};
} // namespace ya
