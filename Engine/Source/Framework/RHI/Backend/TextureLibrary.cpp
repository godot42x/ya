#include "RHI/Backend/TextureLibrary.h"
#include "Core/Log.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"

namespace ya
{

namespace
{
/// One 8-bit RGBA upload: create the image resource, fill it, view it.
std::shared_ptr<Texture> createRgba8Texture(IRender&                               render,
                                            uint32_t                               width,
                                            uint32_t                               height,
                                            const std::vector<ColorRGBA<uint8_t>>& pixels,
                                            const std::string&                     label)
{
    const TextureMemoryView memory{
        .width    = width,
        .height   = height,
        .channels = 4,
        .format   = EFormat::R8G8B8A8_UNORM,
        .data     = pixels.data(),
        .dataSize = pixels.size() * sizeof(ColorRGBA<uint8_t>),
    };
    return Texture::from(createUploadedImageResource(render, memory, label), label);
}
} // namespace

TextureLibrary &TextureLibrary::get()
{
    static TextureLibrary instance;
    return instance;
}

void TextureLibrary::init(IRender* render)
{
    if (_initialized) {
        YA_CORE_WARN("TextureLibrary already initialized");
        return;
    }

    YA_CORE_ASSERT(render && render->getResourceFactory(), "TextureLibrary requires a resource factory");
    setBuiltinTextureSource(this);
    createSamplers(render);
    createTextures(render);

    _initialized = true;
    YA_CORE_INFO("TextureLibrary initialized");
}

void TextureLibrary::clearCache()
{
    if (!_initialized) {
        return;
    }

    // Cleanup textures
    _whiteTexture.reset();
    _blackTexture.reset();
    _multiPixelTexture.reset();
    _checkerboardTexture.reset();
    _flatNormalTexture.reset();

    // Cleanup samplers
    _defaultSampler.reset();
    _linearSampler.reset();
    _clampLinearSampler.reset();
    _nearestSampler.reset();
    _clampNearestSampler.reset();
    for (auto& byAddress : _slotSamplers) {
        byAddress.fill(nullptr);
    }

    _initialized = false;
    YA_CORE_INFO("TextureLibrary cleared");
}

void TextureLibrary::shutdown()
{
    clearCache();
}

void TextureLibrary::createSamplers(IRender* render)
{
    auto* resourceFactory = render->getResourceFactory();

    constexpr const char* kAddressNames[] = {"repeat", "mirrored_repeat", "clamp", "clamp_border"};
    for (const EFilter::T filter : {EFilter::Nearest, EFilter::Linear}) {
        const bool bLinear = filter == EFilter::Linear;
        for (int address = 0; address < 4; ++address) {
            const auto mode                = static_cast<ESamplerAddressMode::T>(address);
            _slotSamplers[filter][address] = resourceFactory->createSampler(
                SamplerDesc{
                    .label            = std::string(bLinear ? "slot_linear_" : "slot_nearest_") + kAddressNames[address],
                    .minFilter        = filter,
                    .magFilter        = filter,
                    .mipmapMode       = bLinear ? ESamplerMipmapMode::Linear : ESamplerMipmapMode::Nearest,
                    .addressModeU     = mode,
                    .addressModeV     = mode,
                    .addressModeW     = mode,
                    .mipLodBias       = 0.0f,
                    .anisotropyEnable = bLinear,
                    .maxAnisotropy    = bLinear ? 8.0f : 1.0f,
                    .maxLod           = 1000.0f,
                });
        }
    }
    _linearSampler = _slotSamplers[EFilter::Linear][ESamplerAddressMode::Repeat];

    _clampLinearSampler = resourceFactory->createSampler(
        SamplerDesc{
            .label            = "linear_clamp",
            .minFilter        = EFilter::Linear,
            .magFilter        = EFilter::Linear,
            .mipmapMode       = ESamplerMipmapMode::Linear,
            .addressModeU     = ESamplerAddressMode::ClampToEdge,
            .addressModeV     = ESamplerAddressMode::ClampToEdge,
            .addressModeW     = ESamplerAddressMode::ClampToEdge,
            .mipLodBias       = 0.0f,
            .anisotropyEnable = false,
            .maxAnisotropy    = 1.0f,
            .maxLod           = 1000.0f,
        });

    _nearestSampler = resourceFactory->createSampler(
        SamplerDesc{
            .label         = "nearest",
            .minFilter     = EFilter::Nearest,
            .magFilter     = EFilter::Nearest,
            .mipmapMode    = ESamplerMipmapMode::Nearest,
            .addressModeU  = ESamplerAddressMode::Repeat,
            .addressModeV  = ESamplerAddressMode::Repeat,
            .addressModeW  = ESamplerAddressMode::Repeat,
            .mipLodBias    = 0.0f,
            .maxAnisotropy = 1.0f,
        });

    _clampNearestSampler = resourceFactory->createSampler(
        SamplerDesc{
            .label            = "nearest_clamp",
            .minFilter        = EFilter::Nearest,
            .magFilter        = EFilter::Nearest,
            .mipmapMode       = ESamplerMipmapMode::Nearest,
            .addressModeU     = ESamplerAddressMode::ClampToEdge,
            .addressModeV     = ESamplerAddressMode::ClampToEdge,
            .addressModeW     = ESamplerAddressMode::ClampToEdge,
            .mipLodBias       = 0.0f,
            .anisotropyEnable = false,
            .maxAnisotropy    = 1.0f,
            .maxLod           = 1000.0f,
        });

    _defaultSampler = _linearSampler;
}

void TextureLibrary::createTextures(IRender* render)
{
    using color_t = ColorRGBA<uint8_t>;

    color_t white{.r = 255, .g = 255, .b = 255, .a = 255};
    color_t black{.r = 0, .g = 0, .b = 0, .a = 255};
    color_t blue{.r = 0, .g = 0, .b = 255, .a = 255};

    // Create 1x1 white texture
    _whiteTexture = createRgba8Texture(*render, 1, 1, std::vector<color_t>{white}, "white");

    // Create 1x1 black texture
    _blackTexture = createRgba8Texture(*render, 1, 1, std::vector<color_t>{black}, "black");

    // Create 2x2 multi-pixel texture with pattern: white, blue, blue, white
    _multiPixelTexture = createRgba8Texture(*render, 2, 2, std::vector<color_t>{
                                                       white,
                                                       blue,
                                                       blue,
                                                       white,
                                                   }, "multi-pixel");

    // Create 8x8 checkerboard texture (purple/black alternating)
    {
        constexpr uint32_t size = 8;
        color_t purple{.r = 255, .g = 0, .b = 255, .a = 255};
        std::vector<color_t> pixels(size * size);
        for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
                pixels[y * size + x] = ((x + y) % 2 == 0) ? purple : black;
            }
        }
        _checkerboardTexture = createRgba8Texture(*render, size, size, pixels, "checkerboard");
    }

    // Create 1x1 flat normal (0.5, 0.5, 1): the semantic default a normal-map
    // slot binds while its texture loads, so a half-loaded material shades
    // instead of sampling garbage.
    color_t flatNormal{.r = 128, .g = 128, .b = 255, .a = 255};
    _flatNormalTexture = createRgba8Texture(*render, 1, 1, std::vector<color_t>{flatNormal}, "flat-normal");
}

std::shared_ptr<Texture> TextureLibrary::getWhiteTexture()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return _whiteTexture;
}

ya::Ptr<Texture> TextureLibrary::getBlackTexture()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Texture>(_blackTexture);
}

ya::Ptr<Texture> TextureLibrary::getMultiPixelTexture()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Texture>(_multiPixelTexture);
}

std::shared_ptr<Texture> TextureLibrary::getCheckerboardTexture()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return _checkerboardTexture;
}

ya::Ptr<Texture> TextureLibrary::getFlatNormalTexture()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Texture>(_flatNormalTexture);
}

std::shared_ptr<Sampler> TextureLibrary::getDefaultSampler()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return _defaultSampler;
}

ya::Ptr<Sampler> TextureLibrary::getLinearSampler()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Sampler>(_linearSampler);
}

ya::Ptr<Sampler> TextureLibrary::getClampLinearSampler()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Sampler>(_clampLinearSampler);
}

ya::Ptr<Sampler> TextureLibrary::getNearestSampler()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Sampler>(_nearestSampler);
}

ya::Ptr<Sampler> TextureLibrary::getClampNearestSampler()
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    return ya::Ptr<Sampler>(_clampNearestSampler);
}

ya::Ptr<Sampler> TextureLibrary::getSampler(EFilter::T filter, ESamplerAddressMode::T addressMode)
{
    YA_CORE_ASSERT(_initialized, "TextureLibrary not initialized");
    const size_t filterIndex  = filter == EFilter::Nearest ? EFilter::Nearest : EFilter::Linear;
    const size_t addressIndex = static_cast<size_t>(addressMode) < 4 ? static_cast<size_t>(addressMode) : ESamplerAddressMode::Repeat;
    return ya::Ptr<Sampler>(_slotSamplers[filterIndex][addressIndex]);
}

} // namespace ya
