#pragma once

#include "Core/Base.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Pipelines/PBRGenerateBrdfLUT.h"
#include "Render3D/Services/EnvironmentLightingResultProvider.h"

namespace ya
{

struct Scene;
struct Texture;
struct RenderTexture;
struct Sampler;
struct IRender;
struct IImageView;

struct RenderSharedResourceProvider
{
    IRender* _render = nullptr;

    EnvironmentLightingResultProvider     _environmentLightingProvider;

    struct SkyboxResources
    {
        stdptr<IDescriptorPool>      dsp               = nullptr;
        stdptr<IDescriptorSetLayout> dsl               = nullptr;
        stdptr<Texture>              fallbackTexture   = nullptr;
        DescriptorSetHandle          fallbackDS        = nullptr;
        DescriptorSetHandle          sceneDS           = nullptr;
        ImageViewHandle              boundSceneImageView = nullptr;
    };

    struct EnvironmentLightingResources
    {
        stdptr<IDescriptorPool>                                 dsp                       = nullptr;
        stdptr<IDescriptorSetLayout>                            dsl                       = nullptr;
        DescriptorSetHandle                                     fallbackDS                = nullptr;
        std::array<DescriptorSetHandle, MAX_FLIGHTS_IN_FLIGHT>  sceneDS                   = {};
        stdptr<Texture>                                         fallbackIrradianceTexture = nullptr;
        stdptr<Texture>                                         fallbackPrefilterTexture  = nullptr;
        std::array<ImageViewHandle, MAX_FLIGHTS_IN_FLIGHT>      boundCubemapImageView     = {};
        std::array<ImageViewHandle, MAX_FLIGHTS_IN_FLIGHT>      boundIrradianceImageView  = {};
        std::array<ImageViewHandle, MAX_FLIGHTS_IN_FLIGHT>      boundPrefilterImageView   = {};
        std::array<ImageViewHandle, MAX_FLIGHTS_IN_FLIGHT>      boundBrdfLutImageView     = {};
    };

    struct SharedResources
    {
        stdptr<RenderTexture> pbrLUT = nullptr;
    };

    SkyboxResources              _skybox{};
    EnvironmentLightingResources _environmentLighting{};
    SharedResources              _sharedResources{};
    stdptr<Sampler>              _cubemapSampler = nullptr;
    PBRGenerateBrdfLUT           _pbrGenerateBrdfLUT{};

    void init(IRender* render,
              EnvironmentLightingResultProvider environmentLightingProvider = {});
    void shutdown();

    void setEnvironmentLightingProvider(EnvironmentLightingResultProvider provider) { _environmentLightingProvider = std::move(provider); }

    void resetSkyboxPool();
    void resetEnvironmentLightingPool();

    [[nodiscard]] stdptr<IDescriptorPool>      getSkyboxDescriptorPool() const { return _skybox.dsp; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getSkyboxDescriptorSetLayout() const { return _skybox.dsl; }
    [[nodiscard]] Sampler*                     getSkyboxSampler() const { return _cubemapSampler.get(); }
    [[nodiscard]] DescriptorSetHandle          getFallbackSkyboxDescriptorSet() const { return _skybox.fallbackDS; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getEnvironmentLightingDescriptorSetLayout() const { return _environmentLighting.dsl; }
    [[nodiscard]] stdptr<RenderTexture>        getBrdfLutTextureShared() const { return _sharedResources.pbrLUT; }
    [[nodiscard]] DescriptorSetHandle          getSceneSkyboxDescriptorSet(Scene* scene = nullptr);
    [[nodiscard]] DescriptorSetHandle          getSceneEnvironmentLightingDescriptorSet(Scene* scene = nullptr);
    [[nodiscard]] EnvironmentLightingSceneResources resolveSceneEnvironmentLightingResources(Scene* scene = nullptr) const;

  private:
    void                   initSharedPipelineResources();
    void                   initSkyboxResources();
    void                   initEnvironmentLightingResources();
    void                   releaseRenderOwnedResources();
    void                   updateSkyboxDescriptorSet(DescriptorSetHandle ds, IImageView* imageView);
    void                   updateEnvironmentLightingDescriptorSet(DescriptorSetHandle ds,
                                                                  IImageView*         cubemapImageView,
                                                                  IImageView*         irradianceImageView,
                                                                  IImageView*         prefilterImageView,
                                                                  IImageView*         brdfLutImageView);
};

} // namespace ya
