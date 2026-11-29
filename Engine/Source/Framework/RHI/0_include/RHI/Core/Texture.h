#pragma once

#include "Core/Base.h"
#include "Core/Delegate.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/RenderDefines.h"
#include "RHI/Core/Sampler.h"
#include "RHI/Core/TextureCreateInfo.h"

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

struct TextureMemoryCreateInfo
{
    std::string       filepath;
    std::string       label;
    TextureMemoryView memory;
};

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

/// Sampling view over an ImageResource (RENDER-AUTH-02); the storage itself is
/// created by createImageResource() and filled by the upload/write verbs in
/// RHI/Core/ImageResource.h.
struct YA_RHI_API Texture
{
    EFormat::T _format    = EFormat::R8G8B8A8_UNORM;
    uint32_t   _width     = 0;
    uint32_t   _height    = 0;
    uint32_t   _channels  = 4; // RGBA by default
    uint32_t   _mipLevels = 1; // Number of mip levels

    std::string _label;
    std::string _filepath;

    std::shared_ptr<ImageResource> resource;
    std::vector<RetainedResource>   retainedResources;

    ESamplerCategory _samplerCategory = ESamplerCategory::Default;

  public:

    /// Binds a sampling view to an existing resource. Returns nullptr when the
    /// resource is null (there is nothing to view).
    [[nodiscard]] static std::shared_ptr<Texture> from(std::shared_ptr<ImageResource> resource,
                                                       const std::string& label = {},
                                                       ESamplerCategory samplerCategory = ESamplerCategory::Default);

    static std::shared_ptr<Texture> fromMemory(IRender& render, const TextureMemoryCreateInfo& ci);

    static std::shared_ptr<Texture> fromData(IRender&                           render,
                                             uint32_t                           width,
                                             uint32_t                               height,
                                             const std::vector<ColorRGBA<uint8_t>>& data,
                                             const std::string&                     label = "");

    static std::shared_ptr<Texture> fromData(IRender&           render,
                                             uint32_t           width,
                                             uint32_t           height,
                                             const void*        data,
                                             size_t             dataSize,
                                             EFormat::T         format,
                                             const std::string& label = "");

    static std::shared_ptr<Texture> createCubeMap(IRender& render, const CubeMapCreateInfo& ci);
    static std::shared_ptr<Texture> createCubeMapFromMemory(IRender& render, const CubeMapMemoryView& ci);
    static std::shared_ptr<Texture> createSolidCubeMap(IRender& render, const ColorU8_t&   color,
                                                       const std::string& label = "");

    /**
     * @brief Wrap existing IImage/IImageView into a Texture
     */
    static std::shared_ptr<Texture> wrap(std::shared_ptr<IImage>     img,
                                         std::shared_ptr<IImageView> view,
                                         const std::string&          label = "");

    virtual ~Texture() = default;

    // Disable copy, allow move
    Texture(const Texture&)            = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&&)                 = default;
    Texture& operator=(Texture&&)      = default;

    // Platform-independent accessors
    [[nodiscard]] std::shared_ptr<ImageResource> getResourceShared() const { return resource; }
    [[nodiscard]] IImage*                 getImage() const { return resource ? resource->getImage() : nullptr; }
    [[nodiscard]] std::shared_ptr<IImage> getImageShared() const { return resource ? resource->getImageShared() : nullptr; }
    [[nodiscard]] IImageView*             getImageView() const { return resource ? resource->getImageView() : nullptr; }
    [[nodiscard]] std::shared_ptr<IImageView> getImageViewShared() const { return resource ? resource->getImageViewShared() : nullptr; }
    const std::vector<RetainedResource>& getRetainedResources() const { return retainedResources; }

    uint32_t   getWidth() const { return _width; }
    uint32_t   getHeight() const { return _height; }
    uint32_t   getChannels() const { return _channels; }
    EFormat::T getFormat() const { return _format; }

    void               setLabel(const std::string& label);
    const std::string& getLabel() const { return _label; }
    const std::string& getFilepath() const { return _filepath; }

    /// Sampler category declared at creation (see ESamplerCategory). Drives
    /// QuadRender::resolveSamplerForTexture without per-frame label matching.
    void             setSamplerCategory(ESamplerCategory cat) { _samplerCategory = cat; }
    [[nodiscard]] ESamplerCategory getSamplerCategory() const { return _samplerCategory; }
    Extent2D           getExtent() const { return Extent2D{.width = _width, .height = _height}; }

    bool isValid() const { return resource && resource->isValid() && _width > 0 && _height > 0; }

    bool updateRegion(IRender&             render,
                      uint32_t             x,
                      uint32_t             y,
                      uint32_t             w,
                      uint32_t             h,
                      const void*          pixels,
                      uint32_t             baseArrayLayer = 0,
                      uint32_t             layerCount     = 1);

    using RegionUpdate = ImageRegionWrite;

    bool updateRegions(IRender& render, const void* pixels, std::span<const RegionUpdate> regions);

  private:
    Texture() = default;

    // clang-format off
  private: struct dummy {};
  public: Texture(dummy d) {(void)d;}
    // clang-format on

  private:
    static std::shared_ptr<Texture> createShared() { return ya::make_shared<Texture>(dummy{}); }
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

    [[nodiscard]] ImageViewHandle getImageViewHandle() const;
    [[nodiscard]] SamplerHandle getSamplerHandle() const;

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
