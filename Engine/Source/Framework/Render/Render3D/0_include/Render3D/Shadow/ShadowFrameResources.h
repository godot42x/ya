#pragma once

#include "Render3D/Shadow/BasicShadowMap/BasicShadowPayload.h"
#include "Render3D/Shadow/BasicShadowMap/PointShadowIndirectResources.h"

#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "Render3D/Common/PerFlightFrameResourceSetBase.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/RenderViewBindingTable.h"
#include "Render3D/Shadow/ShadowTypes.h"

#include "CombineShadowMappingGenerate.slang.h"
#include "Shadow.PointShadowIndirect.slang.h"

#include <array>
#include <cstdint>

namespace ya
{

struct IRender;
class FrameRecording;

/**
 * Owns Shadow's persistent layouts and skinning storage.
 *
 * Layouts are device-lifetime. Cascade/face descriptor sets and upload slices
 * are allocated from `FrameRecording` so a second View cannot overwrite the
 * first. Skinning palettes belong to the Scene family on `FrameRecording`.
 */
class YA_RENDER_3D_API ShadowFrameResources : public PerFlightFrameResourceSetBase
{
  public:
    using DirectionalFrameData = slang_types::CombineShadowMappingGenerate::FrameData;
    using PointFaceData        = slang_types::Shadow::PointShadowIndirect::PointShadowFaceData;

    struct ViewPayloads
    {
        uint32_t directionalCount = 0;
        std::array<DirectionalFrameData, MAX_DIRECTIONAL_CASCADES> directional{};
        uint32_t spotCount = 0;
        std::array<DirectionalFrameData, MAX_SPOT_LIGHT_SHADOWS> spot{};
        uint32_t pointFaceCount = 0;
        std::array<PointFaceData, ShadowConstants::POINT_SHADOW_FACE_COUNT> pointFaces{};
    };

    struct Binding
    {
        std::array<FrameUploadArena::Allocation, MAX_DIRECTIONAL_CASCADES> directionalFrames{};
        std::array<DescriptorSetHandle, MAX_DIRECTIONAL_CASCADES>           directionalFrameDS{};
        std::array<FrameUploadArena::Allocation, MAX_SPOT_LIGHT_SHADOWS>    spotFrames{};
        std::array<DescriptorSetHandle, MAX_SPOT_LIGHT_SHADOWS>              spotFrameDS{};
        std::array<FrameUploadArena::Allocation, ShadowConstants::POINT_SHADOW_FACE_COUNT> pointFaces{};
        std::array<DescriptorSetHandle, ShadowConstants::POINT_SHADOW_FACE_COUNT>           pointFaceDS{};
        stdptr<IBuffer>        skinningBuffer;
        DescriptorSetHandle    skinningDS{};
        PointShadowIndirectResources pointShadow{};

        /// The set is what a draw binds. The buffer is only the graph's sync source, and a device
        /// without storage buffers has none to import -- the palettes reach the draw as a texture.
        [[nodiscard]] bool isValid() const
        {
            return skinningDS != nullptr;
        }
    };

    void init(IRender* render);
    void destroy();

    const Binding* beginView(FrameRecording&              submission,
                             RenderViewRecordingContext&    view,
                             const BasicShadowFramePayload& payload);

    bool prepareSkinning(FrameRecording& submission, const RenderViewRecordingContext& view);

    static bool writeViewPayloads(FrameUploadArena&   arena,
                                  uint32_t            flightSlot,
                                  uint32_t            alignment,
                                  const ViewPayloads& payloads,
                                  Binding&            binding);
    static bool writeViewPayloads(FrameRecording&   submission,
                                  uint32_t            alignment,
                                  const ViewPayloads& payloads,
                                  Binding&            binding);

    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameDSL() const { return _frameDSL; }
    [[nodiscard]] const Binding*               getViewBinding(uint32_t flightSlot, uint32_t viewSlot) const;
    [[nodiscard]] Binding*                     mutableViewBinding(uint32_t flightSlot, uint32_t viewSlot);
    [[nodiscard]] uint32_t                     liveViewCount(uint32_t flightSlot) const;

  private:
    stdptr<IDescriptorSetLayout> _frameDSL;
    RenderViewBindingTable<Binding> _viewBindings;

    bool ensureViewDescriptors(FrameRecording& submission, Binding& binding, uint32_t directionalCount, uint32_t spotCount, uint32_t pointFaceCount);
    void updateViewDescriptors(const Binding& binding, uint32_t directionalCount, uint32_t spotCount, uint32_t pointFaceCount);
    static ViewPayloads buildViewPayloads(const BasicShadowFramePayload& payload);
};

} // namespace ya
