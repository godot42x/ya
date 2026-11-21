#pragma once

#include "RHI/Core/DescriptorSet.h"
#include "Render3D/ViewRenderData.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Shadow/BasicShadowMap/PointShadowIndirectResources.h"

#include "CombineShadowMappingGenerate.slang.h"
#include "Shadow.PointShadowIndirect.slang.h"

#include <cstdint>

namespace ya
{

struct ViewRenderData;
struct IImage;
struct IImageView;
class FrameRecording;

struct BasicShadowFramePayload
{
    using FrameUBO     = slang_types::CombineShadowMappingGenerate::FrameData;
    using PointFaceUBO = slang_types::Shadow::PointShadowIndirect::PointShadowFaceData;

    uint32_t                      flightSlot = 0;
    uint32_t                      viewSlot    = RenderViewRecordingContext::kInvalidViewSlot;
    const ViewRenderData*        frameData   = nullptr;
    const ShadowSettings*         settings    = nullptr;
    FrameRecording*             submission  = nullptr;
    PointShadowIndirectResources* pointShadow = nullptr;

    FrameUBO frameUBO{};
    uint32_t lightInstanceCount = 0;
    /// Which lights the View chose to cast, indexed by shadow slot; the depth
    /// layer a slot writes is the selected light's own layer, so the lighting
    /// pass keeps sampling the cube of that light by its instance index.
    const PointShadowSelection* pointShadowSelection = nullptr;

    // ─── Derived flags (read-only; computed from settings + frame state) ─
    [[nodiscard]] bool directionalEnabled() const
    {
        return settings && settings->directionalEnabled
            && frameData && frameData->sceneSnapshot && frameData->sceneSnapshot->bHasDirectionalLight;
    }
    [[nodiscard]] uint32_t directionalCascadeCount() const
    {
        if (!directionalEnabled()) return 0;
        return std::clamp(frameData->directionalLight.cascadeCount,
                          1u,
                          static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));
    }
    [[nodiscard]] uint32_t spotCount() const
    {
        if (!settings || !frameData) return 0;
        return std::min<uint32_t>(frameData->shadowedSpots.count, MAX_SPOT_LIGHT_SHADOWS);
    }
    [[nodiscard]] bool spotEnabled() const { return spotCount() > 0; }
    [[nodiscard]] bool pointEnabled() const
    {
        return settings && settings->pointLightEnabled && lightInstanceCount > 0;
    }
    [[nodiscard]] bool pointIndirectRequested() const
    {
        return settings && settings->pointLightUseIndirect;
    }
    [[nodiscard]] bool pointIndirectCullEnabled() const
    {
        return settings && settings->pointLightIndirectCullEnabled;
    }
};

struct PointShadowFacePayload
{
    uint32_t lightIndex       = 0;
    uint32_t faceIndex        = 0;
    uint32_t faceGlobalIndex  = 0;
    uint32_t layerIndex       = 0;

    DescriptorSetHandle faceDS     = nullptr;
    IImage*             depthImage = nullptr;
    IImageView*         depthView  = nullptr;
};

} // namespace ya
