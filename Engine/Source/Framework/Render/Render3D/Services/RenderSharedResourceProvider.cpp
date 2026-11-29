#include "Render3D/Services/RenderSharedResourceProvider.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"

#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "RHI/Core/Sampler.h"

namespace ya
{

namespace
{

IImageView* getTextureImageView(const Texture* texture)
{
    return texture ? texture->getImageView() : nullptr;
}

ImageViewHandle getTextureImageViewHandle(const Texture* texture)
{
    return texture && texture->getImageView() ? texture->getImageView()->getHandle() : ImageViewHandle{};
}

const char* getTextureLabel(const Texture* texture)
{
    return texture ? texture->getLabel().c_str() : "<null>";
}

const char* getImageResourceLabel(const ImageResource* image)
{
    return image ? image->getLabel().c_str() : "<null>";
}

/// 1x1 opaque cube of one colour: the placeholder bound until a real skybox or
/// environment map resolves.
std::shared_ptr<Texture> createSolidCubeMapTexture(IRender& render, const ColorU8_t& color, const std::string& label)
{
    std::array<ColorU8_t, CubeFace_Count> facePixels{};
    facePixels.fill(color);

    CubeMapMemoryView memory;
    memory.label = label;
    for (size_t i = 0; i < CubeFace_Count; ++i) {
        memory.faces[i] = TextureMemoryView{
            .width    = 1,
            .height   = 1,
            .channels = 4,
            .format   = EFormat::R8G8B8A8_UNORM,
            .data     = &facePixels[i],
            .dataSize = sizeof(ColorU8_t),
        };
    }

    return Texture::from(createUploadedImageResource(render, memory), label);
}

IImageView* resolveDescriptorImageView(const stdptr<Texture>& texture, const stdptr<ImageResource>& renderImage)
{
    if (renderImage && renderImage->getImageView()) {
        return renderImage->getImageView();
    }
    return getTextureImageView(texture.get());
}

} // namespace

void RenderSharedResourceProvider::updateSkyboxDescriptorSet(DescriptorSetHandle ds, IImageView* imageView)
{
    if (!ds || !imageView || !_cubemapSampler) {
        return;
    }

    _render->getDescriptorHelper()->updateDescriptorSets(
        {
            IDescriptorSetHelper::genImageWrite(
                ds,
                0,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {
                    DescriptorImageInfo(
                        imageView->getHandle(),
                        _cubemapSampler->getHandle(),
                        EImageLayout::ShaderReadOnlyOptimal),
                }),
        },
        {});
}

void RenderSharedResourceProvider::updateEnvironmentLightingDescriptorSet(DescriptorSetHandle ds,
                                                                          IImageView*         cubemapImageView,
                                                                          IImageView*         irradianceImageView,
                                                                          IImageView*         prefilterImageView,
                                                                          IImageView*         brdfLutImageView)
{
    if (!ds || !cubemapImageView || !irradianceImageView || !prefilterImageView || !brdfLutImageView || !_cubemapSampler) {
        return;
    }

    _render->getDescriptorHelper()->updateDescriptorSets(
        {
            IDescriptorSetHelper::genImageWrite(
                ds,
                0,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {
                    DescriptorImageInfo(
                        cubemapImageView->getHandle(),
                        _cubemapSampler->getHandle(),
                        EImageLayout::ShaderReadOnlyOptimal),
                }),
            IDescriptorSetHelper::genImageWrite(
                ds,
                1,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {
                    DescriptorImageInfo(
                        irradianceImageView->getHandle(),
                        _cubemapSampler->getHandle(),
                        EImageLayout::ShaderReadOnlyOptimal),
                }),
            IDescriptorSetHelper::genImageWrite(
                ds,
                2,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {
                    DescriptorImageInfo(
                        prefilterImageView->getHandle(),
                        _cubemapSampler->getHandle(),
                        EImageLayout::ShaderReadOnlyOptimal),
                }),
            IDescriptorSetHelper::genImageWrite(
                ds,
                3,
                0,
                EPipelineDescriptorType::CombinedImageSampler,
                {
                    DescriptorImageInfo(
                        brdfLutImageView->getHandle(),
                        _cubemapSampler->getHandle(),
                        EImageLayout::ShaderReadOnlyOptimal),
                }),
        },
        {});
}

DescriptorSetHandle RenderSharedResourceProvider::getSceneSkyboxDescriptorSet(Scene* scene)
{
    if (!_skybox.sceneDS) {
        return _skybox.fallbackDS;
    }

    if (!scene) {
        return _skybox.fallbackDS;
    }

    auto skyboxResource = _environmentLightingProvider.resolveSceneSkyboxResource
                              ? _environmentLightingProvider.resolveSceneSkyboxResource(scene)
                              : nullptr;
    auto* descriptorImageView = skyboxResource ? skyboxResource->getImageView() : nullptr;
    if (!descriptorImageView) {
        _skybox.boundSceneImageView = nullptr;
        return _skybox.fallbackDS;
    }

    const auto imageViewHandle = descriptorImageView->getHandle();
    if (imageViewHandle != _skybox.boundSceneImageView) {
        updateSkyboxDescriptorSet(_skybox.sceneDS, descriptorImageView);
        _skybox.boundSceneImageView = imageViewHandle;
    }

    return _skybox.sceneDS;
}

DescriptorSetHandle RenderSharedResourceProvider::getSceneEnvironmentLightingDescriptorSet(Scene* scene)
{
    // Get current flight slot
    const uint32_t flightSlot = static_cast<uint32_t>(_render->recordedFrameIndex() % MAX_FLIGHTS_IN_FLIGHT);
    
    if (!_environmentLighting.sceneDS[flightSlot]) {
        return _environmentLighting.fallbackDS;
    }

    auto resources = resolveSceneEnvironmentLightingResources(scene);
    if (!resources.isComplete()) {
        YA_CORE_WARN("Environment lighting DS fallback: incomplete resources cubemapImage='{}' irradianceImage='{}' prefilterImage='{}' brdf='{}'",
                     getImageResourceLabel(resources.cubemap.get()),
                     getImageResourceLabel(resources.irradiance.get()),
                     getImageResourceLabel(resources.prefilter.get()),
                     getImageResourceLabel(resources.brdfLut.get()));
        return _environmentLighting.fallbackDS;
    }

    auto* cubemapImageView = resources.cubemap ? resources.cubemap->getImageView() : nullptr;
    auto* irradianceImageView = resources.irradiance ? resources.irradiance->getImageView() : nullptr;
    auto* prefilterImageView = resources.prefilter ? resources.prefilter->getImageView() : nullptr;
    const auto& brdfLutTexture = resources.brdfLut;
    auto*       brdfLutImageView = brdfLutTexture ? brdfLutTexture->getImageView() : nullptr;
    if (!cubemapImageView || !irradianceImageView || !prefilterImageView || !brdfLutImageView) {
        YA_CORE_WARN("Environment lighting DS fallback after compat resolve: cubemap='{}' irradiance='{}' prefilter='{}' brdf='{}'",
                     getImageResourceLabel(resources.cubemap.get()),
                     getImageResourceLabel(resources.irradiance.get()),
                     getImageResourceLabel(resources.prefilter.get()),
                     getImageResourceLabel(brdfLutTexture.get()));
        return _environmentLighting.fallbackDS;
    }

    const auto cubemapImageViewHandle    = cubemapImageView->getHandle();
    const auto irradianceImageViewHandle = irradianceImageView->getHandle();
    const auto prefilterImageViewHandle  = prefilterImageView->getHandle();
    const auto brdfLutImageViewHandle    = brdfLutImageView->getHandle();

    // Check if this flight's descriptor set needs update
    if (cubemapImageViewHandle != _environmentLighting.boundCubemapImageView[flightSlot] ||
        irradianceImageViewHandle != _environmentLighting.boundIrradianceImageView[flightSlot] ||
        prefilterImageViewHandle != _environmentLighting.boundPrefilterImageView[flightSlot] ||
        brdfLutImageViewHandle != _environmentLighting.boundBrdfLutImageView[flightSlot]) {
        updateEnvironmentLightingDescriptorSet(_environmentLighting.sceneDS[flightSlot],
                                               cubemapImageView,
                                               irradianceImageView,
                                               prefilterImageView,
                                               brdfLutImageView);
        _environmentLighting.boundCubemapImageView[flightSlot]  = cubemapImageViewHandle;
        _environmentLighting.boundIrradianceImageView[flightSlot] = irradianceImageViewHandle;
        _environmentLighting.boundPrefilterImageView[flightSlot]  = prefilterImageViewHandle;
        _environmentLighting.boundBrdfLutImageView[flightSlot]    = brdfLutImageViewHandle;
        YA_CORE_INFO("Environment lighting DS update (flight {}): cubemap='{}' irradiance='{}' prefilter='{}' brdf='{}'",
                     flightSlot,
                     getImageResourceLabel(resources.cubemap.get()),
                     getImageResourceLabel(resources.irradiance.get()),
                     getImageResourceLabel(resources.prefilter.get()),
                     getImageResourceLabel(brdfLutTexture.get()));
    }

    return _environmentLighting.sceneDS[flightSlot];
}

EnvironmentLightingSceneResources RenderSharedResourceProvider::resolveSceneEnvironmentLightingResources(Scene* scene) const
{
    EnvironmentLightingSceneResources resources{};

    if (_environmentLightingProvider.resolveSceneEnvironmentLightingResources) {
        resources = _environmentLightingProvider.resolveSceneEnvironmentLightingResources(scene);
    }
    resources.brdfLut = _sharedResources.pbrLUT;
    if (!resources.cubemap || !resources.cubemap->isValid()) {
        resources.cubemap = _skybox.fallbackTexture ? _skybox.fallbackTexture->getResourceShared() : nullptr;
    }
    if (!resources.irradiance || !resources.irradiance->isValid()) {
        resources.irradiance = _environmentLighting.fallbackIrradianceTexture ? _environmentLighting.fallbackIrradianceTexture->getResourceShared() : nullptr;
    }
    if (!resources.prefilter || !resources.prefilter->isValid()) {
        resources.prefilter = _environmentLighting.fallbackPrefilterTexture ? _environmentLighting.fallbackPrefilterTexture->getResourceShared() : nullptr;
    }

    return resources;
}

void RenderSharedResourceProvider::init(IRender* render,
                                        EnvironmentLightingResultProvider environmentLightingProvider)
{
    _render = render;
    _environmentLightingProvider = std::move(environmentLightingProvider);

    initSharedPipelineResources();
    initSkyboxResources();
    initEnvironmentLightingResources();
}

void RenderSharedResourceProvider::shutdown()
{
    releaseRenderOwnedResources();
    _render = nullptr;
}

void RenderSharedResourceProvider::initSharedPipelineResources()
{
    _cubemapSampler = _render->getResourceFactory()->createSampler(SamplerDesc{
        .label        = "App_SkyboxSampler",
        .addressModeU = ESamplerAddressMode::Repeat,
        .addressModeV = ESamplerAddressMode::Repeat,
        .addressModeW = ESamplerAddressMode::Repeat,
    });

    _pbrGenerateBrdfLUT.init(_render);
    _sharedResources.pbrLUT = createImageResource(
        *_render->getResourceFactory(),
        ImageResourceCreateInfo{
            .label      = "App_PBR_BRDF_LUT",
            .width      = 512,
            .height     = 512,
            .format     = EFormat::R16G16B16A16_SFLOAT,
            .usage      = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .samples    = ESampleCount::Sample_1,
            .isDepth    = false,
            .layerCount = 1,
            .mipLevels  = 1,
        });
    YA_CORE_ASSERT(_sharedResources.pbrLUT && _sharedResources.pbrLUT->getImageView(),
                   "Failed to create PBR BRDF LUT render texture");
    if (_sharedResources.pbrLUT) {
        auto*      cmdBuf = _render->beginIsolateCommands("App_PBR_BRDF_LUT");
        const auto result = _pbrGenerateBrdfLUT.execute({
            .cmdBuf = cmdBuf,
            .output = _sharedResources.pbrLUT.get(),
        });
        _render->endIsolateCommands(cmdBuf);
        YA_CORE_ASSERT(result.bSuccess, "Failed to generate PBR BRDF LUT");
    }
}

void RenderSharedResourceProvider::initSkyboxResources()
{
    _skybox.dsl = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "App_Skybox_CubeMap_DSL",
            .bindings = {
                DescriptorSetLayoutBinding{
                    .binding         = 0,
                    .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
                    .descriptorCount = 1,
                    .stageFlags      = EShaderStage::Fragment,
                },
            },
        });

    _skybox.dsp = IDescriptorPool::create(
        _render,
        DescriptorPoolCreateInfo{
            .label     = "App_Skybox_DSP",
            .maxSets   = 4,
            .poolSizes = {
                DescriptorPoolSize{
                    .type            = EPipelineDescriptorType::CombinedImageSampler,
                    .descriptorCount = 4,
                },
            },
        });

    _skybox.fallbackTexture = createSolidCubeMapTexture(*_render, ColorU8_t{0, 0, 0, 255}, "App_FallbackSkybox");
    YA_CORE_ASSERT(_skybox.fallbackTexture && _skybox.fallbackTexture->getImageView(),
                   "Failed to create fallback skybox cubemap");

    _skybox.fallbackDS = _skybox.dsp->allocateDescriptorSets(_skybox.dsl);
    _skybox.sceneDS    = _skybox.dsp->allocateDescriptorSets(_skybox.dsl);
    updateSkyboxDescriptorSet(_skybox.fallbackDS, _skybox.fallbackTexture->getImageView());
    updateSkyboxDescriptorSet(_skybox.sceneDS, _skybox.fallbackTexture->getImageView());
}

void RenderSharedResourceProvider::initEnvironmentLightingResources()
{
    _environmentLighting.dsl = IDescriptorSetLayout::create(
        _render,
        DescriptorSetLayoutDesc{
            .label    = "App_EnvironmentLighting_DSL",
            .bindings = {
                DescriptorSetLayoutBinding{.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                DescriptorSetLayoutBinding{.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                DescriptorSetLayoutBinding{.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                DescriptorSetLayoutBinding{.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
            },
        });

    _environmentLighting.dsp = IDescriptorPool::create(
        _render,
        DescriptorPoolCreateInfo{
            .label     = "App_EnvironmentLighting_DSP",
            .maxSets   = 1 + MAX_FLIGHTS_IN_FLIGHT,  // fallback + per-flight scene DS
            .poolSizes = {
                DescriptorPoolSize{
                    .type            = EPipelineDescriptorType::CombinedImageSampler,
                    .descriptorCount = 4 * (1 + MAX_FLIGHTS_IN_FLIGHT),  // 4 bindings per set
                },
            },
        });

    _environmentLighting.fallbackIrradianceTexture = createSolidCubeMapTexture(*_render, ColorU8_t{0, 0, 0, 255}, "App_FallbackIrradiance");
    YA_CORE_ASSERT(_environmentLighting.fallbackIrradianceTexture && _environmentLighting.fallbackIrradianceTexture->getImageView(),
                   "Failed to create fallback irradiance cubemap");
    _environmentLighting.fallbackPrefilterTexture = createSolidCubeMapTexture(*_render, ColorU8_t{0, 0, 0, 255}, "App_FallbackPrefilter");
    YA_CORE_ASSERT(_environmentLighting.fallbackPrefilterTexture && _environmentLighting.fallbackPrefilterTexture->getImageView(),
                   "Failed to create fallback prefilter cubemap");

    _environmentLighting.fallbackDS = _environmentLighting.dsp->allocateDescriptorSets(_environmentLighting.dsl);
    
    // Allocate and initialize per-flight scene descriptor sets
    for (uint32_t flight = 0; flight < MAX_FLIGHTS_IN_FLIGHT; ++flight) {
        _environmentLighting.sceneDS[flight] = _environmentLighting.dsp->allocateDescriptorSets(_environmentLighting.dsl);
        updateEnvironmentLightingDescriptorSet(_environmentLighting.sceneDS[flight],
                                               _skybox.fallbackTexture->getImageView(),
                                               _environmentLighting.fallbackIrradianceTexture->getImageView(),
                                               _environmentLighting.fallbackPrefilterTexture->getImageView(),
                                               _sharedResources.pbrLUT->getImageView());
    }
    
    updateEnvironmentLightingDescriptorSet(_environmentLighting.fallbackDS,
                                           _skybox.fallbackTexture->getImageView(),
                                           _environmentLighting.fallbackIrradianceTexture->getImageView(),
                                           _environmentLighting.fallbackPrefilterTexture->getImageView(),
                                           _sharedResources.pbrLUT->getImageView());
}

void RenderSharedResourceProvider::releaseRenderOwnedResources()
{
    _skybox.fallbackTexture.reset();
    _skybox.boundSceneImageView = nullptr;
    _skybox.sceneDS           = nullptr;
    _skybox.fallbackDS        = nullptr;
    _skybox.dsp.reset();
    _skybox.dsl.reset();

    _environmentLighting.fallbackIrradianceTexture.reset();
    _environmentLighting.fallbackPrefilterTexture.reset();
    for (uint32_t flight = 0; flight < MAX_FLIGHTS_IN_FLIGHT; ++flight) {
        _environmentLighting.boundCubemapImageView[flight]    = nullptr;
        _environmentLighting.boundIrradianceImageView[flight] = nullptr;
        _environmentLighting.boundPrefilterImageView[flight]  = nullptr;
        _environmentLighting.boundBrdfLutImageView[flight]    = nullptr;
        _environmentLighting.sceneDS[flight]                  = nullptr;
    }
    _environmentLighting.fallbackDS             = nullptr;
    _environmentLighting.dsp.reset();
    _environmentLighting.dsl.reset();
    _sharedResources.pbrLUT.reset();
    _pbrGenerateBrdfLUT.shutdown();

    _cubemapSampler.reset();
}

void RenderSharedResourceProvider::resetSkyboxPool()
{
    if (!_skybox.dsp || !_skybox.dsl) {
        return;
    }

    _skybox.dsp->resetPool();
    _skybox.sceneDS           = nullptr;
    _skybox.fallbackDS        = nullptr;
    _skybox.boundSceneImageView = nullptr;

    _skybox.fallbackDS = _skybox.dsp->allocateDescriptorSets(_skybox.dsl);
    _skybox.sceneDS    = _skybox.dsp->allocateDescriptorSets(_skybox.dsl);
    YA_CORE_ASSERT(_skybox.fallbackDS, "Failed to re-allocate fallback skybox descriptor set");
    YA_CORE_ASSERT(_skybox.sceneDS, "Failed to re-allocate scene skybox descriptor set");

    if (_skybox.fallbackTexture && _skybox.fallbackTexture->getImageView()) {
        updateSkyboxDescriptorSet(_skybox.fallbackDS, _skybox.fallbackTexture->getImageView());
        updateSkyboxDescriptorSet(_skybox.sceneDS, _skybox.fallbackTexture->getImageView());
    }
}

void RenderSharedResourceProvider::resetEnvironmentLightingPool()
{
    if (!_environmentLighting.dsp || !_environmentLighting.dsl) {
        return;
    }

    _environmentLighting.dsp->resetPool();
    for (uint32_t flight = 0; flight < MAX_FLIGHTS_IN_FLIGHT; ++flight) {
        _environmentLighting.sceneDS[flight]                  = nullptr;
        _environmentLighting.boundCubemapImageView[flight]    = nullptr;
        _environmentLighting.boundIrradianceImageView[flight] = nullptr;
        _environmentLighting.boundPrefilterImageView[flight]  = nullptr;
        _environmentLighting.boundBrdfLutImageView[flight]    = nullptr;
    }
    _environmentLighting.fallbackDS = nullptr;

    _environmentLighting.fallbackDS = _environmentLighting.dsp->allocateDescriptorSets(_environmentLighting.dsl);
    YA_CORE_ASSERT(_environmentLighting.fallbackDS, "Failed to re-allocate fallback environment lighting descriptor set");
    
    for (uint32_t flight = 0; flight < MAX_FLIGHTS_IN_FLIGHT; ++flight) {
        _environmentLighting.sceneDS[flight] = _environmentLighting.dsp->allocateDescriptorSets(_environmentLighting.dsl);
        YA_CORE_ASSERT(_environmentLighting.sceneDS[flight], "Failed to re-allocate scene environment lighting descriptor set for flight {}", flight);
    }

    if (_skybox.fallbackTexture && _skybox.fallbackTexture->getImageView() &&
        _environmentLighting.fallbackIrradianceTexture && _environmentLighting.fallbackIrradianceTexture->getImageView() &&
        _environmentLighting.fallbackPrefilterTexture && _environmentLighting.fallbackPrefilterTexture->getImageView() &&
        _sharedResources.pbrLUT && _sharedResources.pbrLUT->getImageView()) {
        updateEnvironmentLightingDescriptorSet(_environmentLighting.fallbackDS,
                                               _skybox.fallbackTexture->getImageView(),
                                               _environmentLighting.fallbackIrradianceTexture->getImageView(),
                                               _environmentLighting.fallbackPrefilterTexture->getImageView(),
                                               _sharedResources.pbrLUT->getImageView());
        for (uint32_t flight = 0; flight < MAX_FLIGHTS_IN_FLIGHT; ++flight) {
            updateEnvironmentLightingDescriptorSet(_environmentLighting.sceneDS[flight],
                                                   _skybox.fallbackTexture->getImageView(),
                                                   _environmentLighting.fallbackIrradianceTexture->getImageView(),
                                                   _environmentLighting.fallbackPrefilterTexture->getImageView(),
                                                   _sharedResources.pbrLUT->getImageView());
        }
    }
}

} // namespace ya
