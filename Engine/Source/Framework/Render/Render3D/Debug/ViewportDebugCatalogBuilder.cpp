#include "Render3D/Debug/ViewportDebugCatalogBuilder.h"

#include "ECS/Component/3D/EnvironmentLightingComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"
#include "Scene/Core/Scene.h"

#include <bit>
#include <format>

namespace ya
{

namespace
{

constexpr uint32_t CATEGORY_SHADOW      = 0;
constexpr uint32_t CATEGORY_SKYBOX      = 1;
constexpr uint32_t CATEGORY_ENVIRONMENT = 2;
constexpr uint32_t CATEGORY_GBUFFER     = 3;
constexpr uint32_t CATEGORY_VIEWPORT    = 4;
constexpr uint32_t CATEGORY_SHARED      = 5;
constexpr uint32_t CATEGORY_POSTPROCESS = 6;

void hashCombine(size_t& seed, size_t value)
{
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
}

template <typename TValue>
void hashCombineValue(size_t& seed, const TValue& value)
{
    hashCombine(seed, std::hash<TValue>{}(value));
}

struct ViewportDebugBuilder
{
    RenderViewportDebugCatalog*                catalog = nullptr;
    std::vector<RenderViewportDebugImageSlot>& images;

    [[nodiscard]] uint32_t slotCount() const { return static_cast<uint32_t>(images.size()); }

    void addSlot(const RenderViewportDebugCatalog::Slot& meta, RenderViewportDebugImageSlot image)
    {
        if (catalog) {
            catalog->slots.push_back(meta);
        }
        images.push_back(std::move(image));
    }

    void addGroup(RenderViewportDebugCatalog::Group group)
    {
        if (catalog) {
            catalog->groups.push_back(std::move(group));
        }
    }
};

void appendShadowDebugSlots(ViewportDebugBuilder&     builder,
                            const ShadowMapResources* shadowMaps,
                            uint32_t                  categoryIndex)
{
    if (!shadowMaps || !shadowMaps->isValid()) {
        return;
    }

    builder.addSlot({
                        .label         = "ShadowDirectionalDepth",
                        .categoryIndex = categoryIndex,
                        .aspectFlags   = EImageAspect::Depth,
                    },
                    {
                        .defaultView = shadowMaps->directionalResource->getImageView(),
                        .ownedView   = nullptr,
                        .image       = shadowMaps->directionalResource->getImageShared(),
                    });

    // One slot per cascade rather than a group: the panel should answer how the
    // cascades differ, and separate tiles let them be compared side by side.
    for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
        const auto& cascadeView = shadowMaps->directionalCascadeIVs[cascadeIndex];
        if (!cascadeView) {
            continue;
        }
        builder.addSlot({
                            .label         = std::format("Shadow Cascade {}", cascadeIndex),
                            .categoryIndex = categoryIndex,
                            .aspectFlags   = EImageAspect::Depth,
                            .layerIndex    = cascadeIndex,
                        },
                        {
                            .defaultView = cascadeView.get(),
                            .ownedView   = nullptr,
                            .image       = shadowMaps->directionalResource->getImageShared(),
                        });
    }

    RenderViewportDebugCatalog::Group pointShadowGroup{
        .label         = "Point Shadow Cubemap",
        .type          = RenderViewportDebugCatalog::EGroupType::CubeMapFaces,
        .categoryIndex = categoryIndex,
        .beginIndex    = builder.slotCount(),
        .groupSize     = 6,
        .itemLabels    = {},
    };

    for (uint32_t pointLightIndex = 0; pointLightIndex < MAX_POINT_LIGHTS; ++pointLightIndex) {
        for (uint32_t faceIndex = 0; faceIndex < 6; ++faceIndex) {
            const auto& faceView = shadowMaps->pointFaceIVs[pointLightIndex][faceIndex];
            if (faceView) {
                builder.addSlot({
                                    .label         = std::format("ShadowPoint{}_Face{}", pointLightIndex, faceIndex),
                                    .categoryIndex = categoryIndex,
                                    .aspectFlags   = EImageAspect::Depth,
                                    .layerIndex    = getPointShadowFaceLayer(pointLightIndex, faceIndex),
                                },
                                {
                                    .defaultView = faceView.get(),
                                    .ownedView   = nullptr,
                                    .image       = shadowMaps->pointResource->getImageShared(),
                                });
            }
        }
    }

    pointShadowGroup.slotCount = builder.slotCount() - pointShadowGroup.beginIndex;
    if (pointShadowGroup.slotCount >= pointShadowGroup.groupSize) {
        builder.addGroup(std::move(pointShadowGroup));
    }
}

void appendSkyboxDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder)
{
    Scene* scene = input.inspectScene;
    auto*  envProcessor = input.environmentLighting;
    if (!scene || !envProcessor) {
        return;
    }

    for (auto&& [entity, sc] : scene->getRegistry().view<SkyboxComponent>().each()) {
        auto preview = envProcessor->getSkyboxPreview(entity);
        if (!preview.bHasRenderableCubemap || !preview.cubemapImage) {
            continue;
        }

        RenderViewportDebugCatalog::Group skyboxGroup{
            .label         = "Skybox Cubemap",
            .type          = RenderViewportDebugCatalog::EGroupType::CubeMapFaces,
            .categoryIndex = CATEGORY_SKYBOX,
            .beginIndex    = builder.slotCount(),
            .groupSize     = CubeFace_Count,
            .itemLabels    = {},
        };

        for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
            auto* faceView = preview.cubemapFaceViews[faceIndex];
            if (!faceView) {
                continue;
            }

            builder.addSlot({
                                .label         = std::format("SkyboxFace{}", faceIndex),
                                .categoryIndex = CATEGORY_SKYBOX,
                            },
                            {
                                .defaultView = faceView,
                                .ownedView   = nullptr,
                                .image       = preview.cubemapImage,
                            });
        }

        skyboxGroup.slotCount = builder.slotCount() - skyboxGroup.beginIndex;
        if (skyboxGroup.slotCount >= skyboxGroup.groupSize) {
            builder.addGroup(std::move(skyboxGroup));
        }
        break;
    }
}

void appendForwardDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder)
{
    if (!input.bForwardPipeline) {
        return;
    }

    if (input.debugOutputs.bShadowMappingEnabled) {
        appendShadowDebugSlots(builder, input.debugOutputs.shadowMaps, CATEGORY_SHADOW);
    }

    appendSkyboxDebugSlots(input, builder);

    if (auto viewDepth = input.debugOutputs.viewDepthImageOwner;
        viewDepth && viewDepth->getImageView()) {
        builder.addSlot({
                            .label         = "ViewportDepth",
                            .categoryIndex = CATEGORY_VIEWPORT,
                            .aspectFlags   = EImageAspect::Depth,
                        },
                        {
                            .defaultView = viewDepth->getImageView(),
                            .ownedView   = nullptr,
                            .image       = viewDepth->getImageShared(),
                        });
    }

    // A forward View's normals live in a per-frame transient, not in a GBuffer,
    // so this slot exists only on the frames an inspector asked for the target.
    if (auto normals = input.debugOutputs.viewNormalsOwner; normals && normals->getImageView()) {
        builder.addSlot({
                            .label         = "ViewportNormals",
                            .categoryIndex = CATEGORY_VIEWPORT,
                        },
                        {
                            .defaultView = normals->getImageView(),
                            .ownedView   = nullptr,
                            .image       = normals->getImageShared(),
                        });
    }
}

void appendDeferredDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder)
{
    if (!input.bDeferredPipeline) {
        return;
    }

    const auto& debugOutputs       = input.debugOutputs;
    auto* positionTexture          = debugOutputs.gBufferColorOwners[0].get();
    auto* normalTexture            = debugOutputs.gBufferColorOwners[1].get();
    auto* albedoSpecTexture        = debugOutputs.gBufferColorOwners[2].get();
    auto* shadingModelTexture      = debugOutputs.gBufferColorOwners[3].get();
    auto* gbufferDepthTexture      = debugOutputs.viewDepthImageOwner.get();
    auto* viewColorTexture         = debugOutputs.viewOutputImageOwner.get();
    auto* viewDepthTexture         = debugOutputs.viewDepthImageOwner.get();
    if (!positionTexture || !normalTexture || !albedoSpecTexture || !shadingModelTexture || !gbufferDepthTexture ||
        !viewColorTexture || !viewDepthTexture) {
        return;
    }

    builder.addSlot({
                        .label         = "Position",
                        .categoryIndex = CATEGORY_GBUFFER,
                    },
                    {
                        .defaultView = positionTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = positionTexture->getImageShared(),
                    });
    builder.addSlot({
                        .label         = "Normal",
                        .categoryIndex = CATEGORY_GBUFFER,
                    },
                    {
                        .defaultView = normalTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = normalTexture->getImageShared(),
                    });
    builder.addSlot({
                        .label         = "AlbedoSpec",
                        .categoryIndex = CATEGORY_GBUFFER,
                    },
                    {
                        .defaultView = albedoSpecTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = albedoSpecTexture->getImageShared(),
                    });
    builder.addSlot({
                        .label         = "ShadingModel",
                        .categoryIndex = CATEGORY_GBUFFER,
                    },
                    {
                        .defaultView = shadingModelTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = shadingModelTexture->getImageShared(),
                    });
    builder.addSlot({
                        .label         = "Depth",
                        .categoryIndex = CATEGORY_GBUFFER,
                        .aspectFlags   = EImageAspect::Depth,
                        .tint          = {1, 0, 0, 1},
                    },
                    {
                        .defaultView = gbufferDepthTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = gbufferDepthTexture->getImageShared(),
                    });

    if (auto ssaoTexture = debugOutputs.ssaoOwner; ssaoTexture && ssaoTexture->getImageView()) {
        builder.addSlot({
                            .label         = "SSAO",
                            .categoryIndex = CATEGORY_GBUFFER,
                        },
                        {
                            .defaultView = ssaoTexture->getImageView(),
                            .ownedView   = ssaoTexture->getImageViewShared(),
                            .image       = ssaoTexture->getImageShared(),
                        });
    }

    // The reflection a screen-space effect produced: it sits beside SSAO because
    // it is the same kind of thing -- a per-View screen-space intermediate that
    // only exists on the frames somebody asked to look at it.
    if (auto ssrTexture = debugOutputs.ssrReflectionOwner; ssrTexture && ssrTexture->getImageView()) {
        builder.addSlot({
                            .label         = "SSR",
                            .categoryIndex = CATEGORY_GBUFFER,
                        },
                        {
                            .defaultView = ssrTexture->getImageView(),
                            .ownedView   = ssrTexture->getImageViewShared(),
                            .image       = ssrTexture->getImageShared(),
                        });
    }

    builder.addSlot({
                        .label         = "ViewPortColor0",
                        .categoryIndex = CATEGORY_VIEWPORT,
                    },
                    {
                        .defaultView = viewColorTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = viewColorTexture->getImageShared(),
                    });
    builder.addSlot({
                        .label         = "ViewportDepth",
                        .categoryIndex = CATEGORY_VIEWPORT,
                        .aspectFlags   = EImageAspect::Depth,
                        .tint          = {1, 0, 0, 1},
                    },
                    {
                        .defaultView = viewDepthTexture->getImageView(),
                        .ownedView   = nullptr,
                        .image       = viewDepthTexture->getImageShared(),
                    });

    // TAA's two inspector views. The weight says how much of each pixel came from
    // the history (white = the effect is not contributing there: a dropped
    // history or a disocclusion), the velocity says how far the reprojection
    // moved it, in 1/16 pixel units per frame.
    if (auto taaWeight = debugOutputs.taaHistoryWeightOwner; taaWeight && taaWeight->getImageView()) {
        builder.addSlot({
                            .label         = "TAAHistoryWeight",
                            .categoryIndex = CATEGORY_VIEWPORT,
                        },
                        {
                            .defaultView = taaWeight->getImageView(),
                            .ownedView   = nullptr,
                            .image       = taaWeight->getImageShared(),
                        });
    }
    if (auto taaVelocity = debugOutputs.taaVelocityOwner; taaVelocity && taaVelocity->getImageView()) {
        builder.addSlot({
                            .label         = "TAAVelocity",
                            .categoryIndex = CATEGORY_VIEWPORT,
                        },
                        {
                            .defaultView = taaVelocity->getImageView(),
                            .ownedView   = nullptr,
                            .image       = taaVelocity->getImageShared(),
                        });
    }

    if (auto bloomExtract = debugOutputs.bloomExtractOwner; bloomExtract && bloomExtract->getImageView()) {
        builder.addSlot({
                            .label         = "BloomExtract",
                            .categoryIndex = CATEGORY_POSTPROCESS,
                        },
                        {
                            .defaultView = bloomExtract->getImageView(),
                            .ownedView   = nullptr,
                            .image       = bloomExtract->getImageShared(),
                        });
    }

    if (auto bloomBlur = debugOutputs.bloomBlurOwner; bloomBlur && bloomBlur->getImageView()) {
        builder.addSlot({
                            .label         = "BloomBlur",
                            .categoryIndex = CATEGORY_POSTPROCESS,
                        },
                        {
                            .defaultView = bloomBlur->getImageView(),
                            .ownedView   = nullptr,
                            .image       = bloomBlur->getImageShared(),
                        });
    }

    if (auto bloomComposite = debugOutputs.bloomCompositeOwner; bloomComposite && bloomComposite->getImageView()) {
        builder.addSlot({
                            .label         = "BloomComposite",
                            .categoryIndex = CATEGORY_POSTPROCESS,
                        },
                        {
                            .defaultView = bloomComposite->getImageView(),
                            .ownedView   = nullptr,
                            .image       = bloomComposite->getImageShared(),
                        });
    }

    if (auto postprocessOutput = debugOutputs.postprocessOutputImageOwner; postprocessOutput && postprocessOutput->getImageView()) {
        builder.addSlot({
                            .label         = "PostprocessOutput",
                            .categoryIndex = CATEGORY_POSTPROCESS,
                        },
                        {
                            .defaultView = postprocessOutput->getImageView(),
                            .ownedView   = nullptr,
                            .image       = postprocessOutput->getImageShared(),
                        });
    }

    if (debugOutputs.shadowMaps) {
        appendShadowDebugSlots(builder, debugOutputs.shadowMaps, CATEGORY_SHADOW);
    }
}

void appendEnvironmentDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder)
{
    Scene* scene        = input.inspectScene;
    auto*  envProcessor = input.environmentLighting;
    if (!scene || !envProcessor) {
        return;
    }

    {
        for (auto&& [entity, elc] : scene->getRegistry().view<EnvironmentLightingComponent>().each()) {
            (void)elc;
            auto preview = envProcessor->getEnvironmentLightingPreview(entity);

            if (preview.bHasRenderableCubemap && preview.cubemapImage) {
                RenderViewportDebugCatalog::Group cubemapGroup{
                    .label         = "Environment Cubemap",
                    .type          = RenderViewportDebugCatalog::EGroupType::CubeMapFaces,
                    .categoryIndex = CATEGORY_ENVIRONMENT,
                    .beginIndex    = builder.slotCount(),
                    .groupSize     = CubeFace_Count,
                    .itemLabels    = {},
                };

                for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                    auto* faceView = preview.cubemapFaceViews[faceIndex];
                    if (!faceView) {
                        continue;
                    }

                    builder.addSlot({
                                        .label         = std::format("EnvironmentFace{}", faceIndex),
                                        .categoryIndex = CATEGORY_ENVIRONMENT,
                                    },
                                    {
                                        .defaultView = faceView,
                                        .ownedView   = nullptr,
                                        .image       = preview.cubemapImage,
                                    });
                }

                cubemapGroup.slotCount = builder.slotCount() - cubemapGroup.beginIndex;
                if (cubemapGroup.slotCount >= cubemapGroup.groupSize) {
                    builder.addGroup(std::move(cubemapGroup));
                }
            }

            if (preview.bHasIrradianceMap && preview.irradianceImage) {
                RenderViewportDebugCatalog::Group irradianceGroup{
                    .label         = "Environment Irradiance Cubemap",
                    .type          = RenderViewportDebugCatalog::EGroupType::CubeMapFaces,
                    .categoryIndex = CATEGORY_ENVIRONMENT,
                    .beginIndex    = builder.slotCount(),
                    .groupSize     = CubeFace_Count,
                    .itemLabels    = {},
                };

                for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                    auto* faceView = preview.irradianceFaceViews[faceIndex];
                    if (!faceView) {
                        continue;
                    }

                    builder.addSlot({
                                        .label         = std::format("IrradianceFace{}", faceIndex),
                                        .categoryIndex = CATEGORY_ENVIRONMENT,
                                    },
                                    {
                                        .defaultView = faceView,
                                        .ownedView   = nullptr,
                                        .image       = preview.irradianceImage,
                                    });
                }

                irradianceGroup.slotCount = builder.slotCount() - irradianceGroup.beginIndex;
                if (irradianceGroup.slotCount >= irradianceGroup.groupSize) {
                    builder.addGroup(std::move(irradianceGroup));
                }
            }

            if (preview.bHasPrefilterMap && preview.prefilterImage && preview.prefilterMipCount > 0) {
                const uint32_t                    mipLevels = preview.prefilterMipCount;
                RenderViewportDebugCatalog::Group prefilterGroup{
                    .label         = "Environment Prefilter Cubemap",
                    .type          = RenderViewportDebugCatalog::EGroupType::CubeMapMipFaces,
                    .categoryIndex = CATEGORY_ENVIRONMENT,
                    .beginIndex    = builder.slotCount(),
                    .groupSize     = CubeFace_Count,
                    .itemLabels    = {},
                };
                prefilterGroup.itemLabels.reserve(mipLevels);

                for (uint32_t mipIndex = 0; mipIndex < mipLevels; ++mipIndex) {
                    const float roughness = mipLevels <= 1 ? 0.0f : static_cast<float>(mipIndex) / static_cast<float>(mipLevels - 1);
                    prefilterGroup.itemLabels.push_back(std::format("Mip {} (Roughness {:.2f})", mipIndex, roughness));

                    for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                        auto* faceView = preview.prefilterMipFaceViews[mipIndex][faceIndex];
                        if (!faceView) {
                            continue;
                        }

                        builder.addSlot({
                                            .label         = std::format("Prefilter_Mip{}_Face{}", mipIndex, faceIndex),
                                            .categoryIndex = CATEGORY_ENVIRONMENT,
                                        },
                                        {
                                            .defaultView = faceView,
                                            .ownedView   = nullptr,
                                            .image       = preview.prefilterImage,
                                        });
                    }
                }

                prefilterGroup.slotCount = builder.slotCount() - prefilterGroup.beginIndex;
                if (prefilterGroup.slotCount >= prefilterGroup.groupSize) {
                    builder.addGroup(std::move(prefilterGroup));
                }
            }

            break;
        }
    }
}

} // namespace

size_t viewportDebugCatalogSignature(const ViewportDebugCatalogInput& input)
{
    size_t seed = 0;
    hashCombineValue(seed, input.bForwardPipeline);
    hashCombineValue(seed, input.bDeferredPipeline);

    const auto& debugOutputs = input.debugOutputs;

    hashCombineValue(seed, debugOutputs.bShadowMappingEnabled);

    const ShadowMapResources* shadowMaps = debugOutputs.shadowMaps;

    // The digest is what the cached entry hangs on, so it names the handles
    // themselves: a rebuilt image keeps the shape and swaps the images, and
    // hashing only the shape would leave the panel showing the old ones.
    // Addresses cost nothing to hash and are the thing that changes on rebuild.
    const auto hashHandle = [&seed](const auto* pointer) {
        hashCombineValue(seed, reinterpret_cast<uintptr_t>(pointer));
    };

    hashHandle(shadowMaps && shadowMaps->directionalResource ? shadowMaps->directionalResource->getImage() : nullptr);
    hashHandle(shadowMaps && shadowMaps->pointResource ? shadowMaps->pointResource->getImage() : nullptr);
    hashHandle(shadowMaps && shadowMaps->directionalResource ? shadowMaps->directionalResource->getImageView() : nullptr);
    for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
        hashHandle(shadowMaps ? shadowMaps->directionalCascadeIVs[cascadeIndex].get() : nullptr);
    }
    hashHandle(debugOutputs.viewOutputImageOwner.get());
    hashHandle(debugOutputs.viewDepthImageOwner.get());
    hashHandle(debugOutputs.bloomExtractOwner.get());
    hashHandle(debugOutputs.bloomBlurOwner.get());
    hashHandle(debugOutputs.bloomCompositeOwner.get());
    hashHandle(debugOutputs.ssaoOwner.get());
    hashHandle(debugOutputs.ssrReflectionOwner.get());
    hashHandle(debugOutputs.viewNormalsOwner.get());
    hashHandle(debugOutputs.taaHistoryWeightOwner.get());
    hashHandle(debugOutputs.taaVelocityOwner.get());
    hashHandle(debugOutputs.postprocessOutputImageOwner.get());
    for (const auto& gBufferColor : debugOutputs.gBufferColorOwners) {
        hashHandle(gBufferColor.get());
    }
    hashHandle(input.brdfLut.get());

    // Which shadow views exist decides the slot list; which view objects they
    // are decides the images, so both are hashed.
    if (shadowMaps) {
        uint64_t pointShadowFaceMask = 0;
        for (uint32_t pointLightIndex = 0; pointLightIndex < MAX_POINT_LIGHTS; ++pointLightIndex) {
            for (uint32_t faceIndex = 0; faceIndex < 6; ++faceIndex) {
                const uint32_t bitIndex = pointLightIndex * 6 + faceIndex;
                if (bitIndex < 64 && shadowMaps->pointFaceIVs[pointLightIndex][faceIndex]) {
                    pointShadowFaceMask |= (uint64_t{1} << bitIndex);
                }
                hashHandle(shadowMaps->pointFaceIVs[pointLightIndex][faceIndex].get());
            }
        }
        hashCombineValue(seed, pointShadowFaceMask);
    }

    if (input.inspectScene) {
        if (auto* scene = input.inspectScene) {
            auto* envProcessor = input.environmentLighting;
            if (envProcessor) {
                bool     bHasSkybox     = false;
                uint32_t skyboxFaceMask = 0;
                for (auto&& [entity, sc] : scene->getRegistry().view<SkyboxComponent>().each()) {
                    auto preview = envProcessor->getSkyboxPreview(entity);
                    if (preview.bHasRenderableCubemap && preview.cubemapImage) {
                        bHasSkybox = true;
                        // The cached entry carries the images, so the handles are
                        // hashed: a re-resolved preview of the same shape must
                        // invalidate, or the panel keeps the old cubemap.
                        hashHandle(preview.cubemapImage.get());
                        for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                            hashHandle(preview.cubemapFaceViews[faceIndex]);
                            if (preview.cubemapFaceViews[faceIndex]) {
                                skyboxFaceMask |= (1u << faceIndex);
                            }
                        }
                    }
                }
                hashCombineValue(seed, bHasSkybox);
                hashCombineValue(seed, skyboxFaceMask);

                bool     bHasEnvironmentCubemap    = false;
                uint32_t environmentFaceMask       = 0;
                bool     bHasEnvironmentIrradiance = false;
                uint32_t irradianceFaceMask        = 0;
                uint32_t prefilterMipCount         = 0;
                for (auto&& [entity, elc] : scene->getRegistry().view<EnvironmentLightingComponent>().each()) {
                    (void)elc;
                    auto preview              = envProcessor->getEnvironmentLightingPreview(entity);
                    bHasEnvironmentCubemap    = preview.bHasRenderableCubemap && preview.cubemapImage;
                    bHasEnvironmentIrradiance = preview.bHasIrradianceMap && preview.irradianceImage;
                    if (bHasEnvironmentCubemap) {
                        hashHandle(preview.cubemapImage.get());
                        for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                            hashHandle(preview.cubemapFaceViews[faceIndex]);
                            if (preview.cubemapFaceViews[faceIndex]) {
                                environmentFaceMask |= (1u << faceIndex);
                            }
                        }
                    }
                    if (bHasEnvironmentIrradiance) {
                        hashHandle(preview.irradianceImage.get());
                        for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                            hashHandle(preview.irradianceFaceViews[faceIndex]);
                            if (preview.irradianceFaceViews[faceIndex]) {
                                irradianceFaceMask |= (1u << faceIndex);
                            }
                        }
                    }
                    if (preview.bHasPrefilterMap && preview.prefilterImage) {
                        hashHandle(preview.prefilterImage.get());
                        prefilterMipCount = preview.prefilterMipCount;
                        for (uint32_t mipIndex = 0; mipIndex < prefilterMipCount; ++mipIndex) {
                            for (uint32_t faceIndex = 0; faceIndex < CubeFace_Count; ++faceIndex) {
                                hashHandle(preview.prefilterMipFaceViews[mipIndex][faceIndex]);
                            }
                        }
                    }
                }

                hashCombineValue(seed, bHasEnvironmentCubemap);
                hashCombineValue(seed, environmentFaceMask);
                hashCombineValue(seed, bHasEnvironmentIrradiance);
                hashCombineValue(seed, irradianceFaceMask);
                hashCombineValue(seed, prefilterMipCount);
            }
        }
    }

    return seed;
}

namespace
{
/// Defined below, next to the dispatch it belongs to.
void appendDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder);

/// The category list is the panel's fixed vocabulary; a catalog without slots
/// still carries it, because "which categories exist" is not frame data.
RenderViewportDebugCatalog makeEmptyCatalog()
{
    RenderViewportDebugCatalog catalog;
    catalog.categories = {
        {.id = "shadow", .label = "Shadow"},
        {.id = "skybox", .label = "Skybox"},
        {.id = "environment", .label = "Environment"},
        {.id = "gbuffer", .label = "GBuffer"},
        {.id = "viewport", .label = "Viewport"},
        {.id = "shared", .label = "Shared"},
        {.id = "postprocess", .label = "PostFX"},
    };
    return catalog;
}
} // namespace

RenderViewportDebugCatalog buildViewportDebugCatalog(const ViewportDebugCatalogInput& input)
{
    RenderViewportDebugCatalog                catalog = makeEmptyCatalog();
    std::vector<RenderViewportDebugImageSlot> scratchImages;
    ViewportDebugBuilder                      builder{.catalog = &catalog, .images = scratchImages};
    appendDebugSlots(input, builder);
    return catalog;
}

namespace
{

/// The one pass that turns resolved handles into slots. The catalog and the
/// image list are the same walk, so a caller that wants both (the cache) does it
/// once instead of describing every slot twice.
void appendDebugSlots(const ViewportDebugCatalogInput& input, ViewportDebugBuilder& builder)
{
    RenderViewportDebugCatalog* catalog = builder.catalog;

    if (input.bForwardPipeline) {
        appendForwardDebugSlots(input, builder);
    }
    else {
        appendDeferredDebugSlots(input, builder);
    }

    if (auto pbrLut = input.brdfLut; pbrLut && pbrLut->getImageView()) {
        builder.addSlot(RenderViewportDebugCatalog::Slot{
                            .label         = "PBR_BRDF_LUT",
                            .categoryIndex = CATEGORY_SHARED,
                        },
                        {
                            .defaultView = pbrLut->getImageView(),
                            .ownedView   = nullptr,
                            .image       = pbrLut->getImageShared(),
                        });
    }

    appendEnvironmentDebugSlots(input, builder);
}

} // namespace

const ViewportDebugCatalogCache::Entry& ViewportDebugCatalogCache::get(
    const ViewportDebugCatalogInput& input)
{
    const size_t signature = viewportDebugCatalogSignature(input);
    // The digest covers the handles, not just "is there a handle": a rebuilt
    // shadow map has the same shape and different images, and handing the panel
    // the old ones would show a target from an older frame.
    if (_bBuilt && _signature == signature) {
        return _entry;
    }

    // One walk fills both: the labels the panel shows and the images it uploads.
    // Doing this per frame is what made an open panel re-describe its whole slot
    // list, format strings included, although nothing had changed.
    RenderViewportDebugCatalog catalog = makeEmptyCatalog();
    _entry.images.clear();
    ViewportDebugBuilder builder{.catalog = &catalog, .images = _entry.images};
    appendDebugSlots(input, builder);
    _entry.catalog = std::make_shared<const RenderViewportDebugCatalog>(std::move(catalog));

    _signature = signature;
    _bBuilt    = true;
    return _entry;
}

} // namespace ya
