#pragma once

#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "Render3D/Stage/IRenderStage.h"
#include "Render3D/Shadow/Common/ShadowRuntimeState.h"
#include "Render3D/Common/ForwardFrameLayouts.h"
#include "Render3D/Common/ForwardFramePayloads.h"
#include "Render3D/Common/PerFlightFrameResourceSetBase.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/RenderViewBindingTable.h"
#include "Render3D/Common/ViewPassResources.h"

#include "DeferredRender.GBufferPass_PBR.slang.h"
#include "DeferredRender.LightPass.slang.h"
#include "DeferredRender.SSAO.slang.h"
#include "Skybox.slang.h"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace ya
{

struct IRender;
class FrameRecording;

/**
 * Owns Deferred's persistent layouts and skinning storage.
 *
 * Layouts are device-lifetime. Frame/light/SSAO/skybox descriptor sets and
 * upload slices are allocated from `FrameRecording` so a second View cannot
 * overwrite the first. Skinning palettes belong to the Scene family on
 * `FrameRecording`.
 */
class YA_RENDER_3D_API DeferredFrameResourceSet : public PerFlightFrameResourceSetBase
{
  public:
    using FrameData = slang_types::DeferredRender::GBufferPass_PBR::FrameData;
    using DirectionalLightState = slang_types::DeferredRender::LightPass::DirectionalLightState;
    using SSAOFrameData = slang_types::DeferredRender::SSAO::FrameData;
    using SkyboxFrameData = slang_types::Skybox::FrameUBO;

    /// The deferred shader's light-instance storage buffer element (see
    /// LightPass.slang's uLightInstances): layout owned by the generated
    /// header.
    using LightInstanceGpu = slang_types::DeferredRender::LightPass::LightInstance;

    struct ViewPayloads
    {
        FrameData            frame{};
        DirectionalLightState light{};
        /// The frame's point lights as the shader sees them, uploaded as one
        /// count-sized storage buffer slice. Built by
        /// `buildLightInstanceBuffer`, owned here through the upload.
        std::vector<LightInstanceGpu> lightInstances;
        const SSAOFrameData* ssao   = nullptr;
        const SkyboxFrameData* skybox = nullptr;
        /// Lit payloads for the deferred transparent segment; null when the pass
        /// has not been prepared for this View.
        const ForwardFramePayloads* lit = nullptr;
    };

    struct Binding
    {
        DescriptorSetHandle             frameAndLightDescriptorSet{};
        DescriptorSetHandle             skinningDescriptorSet{};
        DescriptorSetHandle             ssaoFrameDescriptorSet{};
        DescriptorSetHandle             skyboxFrameDescriptorSet{};
        DescriptorSetHandle             pbrFrameDescriptorSet{};
        DescriptorSetHandle             phongFrameDescriptorSet{};
        DescriptorSetHandle             unlitFrameDescriptorSet{};
        FrameUploadArena::Allocation    pbrFrame;
        FrameUploadArena::Allocation    pbrLight;
        FrameUploadArena::Allocation    phongFrame;
        FrameUploadArena::Allocation    phongLight;
        FrameUploadArena::Allocation    phongDebug;
        FrameUploadArena::Allocation    unlitFrame;
        FrameUploadArena::Allocation    frame;
        FrameUploadArena::Allocation    light;
        FrameUploadArena::Allocation    lightInstances;
        FrameUploadArena::Allocation    ssaoFrame;
        FrameUploadArena::Allocation    skyboxFrame;
        stdptr<IBuffer>                  skinningBuffer;

        [[nodiscard]] bool isValid() const
        {
            return frameAndLightDescriptorSet && skinningDescriptorSet &&
                   frame.valid() && light.valid() && skinningBuffer;
        }
    };

    /// Typed View owner: frame UBO Binding plus per-pass DS/UBO. Do not fold
    /// SSAO/Light/EntityId/overlay/sprite/post CIS into Binding.
    struct ViewResources
    {
        Binding                     frame{};
        SSAOPassBindings            ssao{};
        DeferredLightingPassBindings lighting{};
        EntityIdPassBindings        entityId{};
        DebugNormalPassBindings     debugNormals{};
        OverlayPassBindings         overlay{};
        Sprite2DPassBindings        sprite{};
        PostprocessPassBindings     post{};
    };

    void init(IRender* render);
    void destroy();

    void applyShadowState(const ShadowRuntimeState& shadowState)
    {
        _shadowState = shadowState;
    }

    /// Upload this View's frame/light (and optional SSAO/skybox) slices into a
    /// new Binding slot. On success, `view.viewSlot` is the live index and the
    /// returned Binding stays stable for the rest of the submission.
    ///
    /// `camera` is the camera this frame's passes will project with, which is not
    /// always the View's declared one: TAA shifts the projection half a pixel, and
    /// every shader that reconstructs a position from depth has to use the matrix
    /// the depth was rasterized with. The View itself still carries the
    /// unjittered camera for the passes that must not move.
    const Binding* beginView(FrameRecording&             submission,
                             RenderViewRecordingContext& view,
                             const SSAOFrameData*        ssao   = nullptr,
                             const SkyboxFrameData*      skybox = nullptr,
                             const ViewCameraData&       camera = ViewCameraData{},
                             const ForwardFramePayloads* lit    = nullptr);

    bool prepareSkinning(FrameRecording& submission, const RenderViewRecordingContext& view);

    /// Write View UBO slices into `binding` without touching descriptor sets.
    static bool writeViewPayloads(FrameUploadArena&   arena,
                                  uint32_t            flightSlot,
                                  uint32_t            alignment,
                                  const ViewPayloads& payloads,
                                  Binding&            binding);
    static bool writeViewPayloads(FrameRecording&   submission,
                                  uint32_t            alignment,
                                  const ViewPayloads& payloads,
                                  Binding&            binding);

    /// The lit set-0 layouts belong to the shading passes; the deferred
    /// transparent segment allocates its per-View sets from them.
    void setLitFrameLayouts(const ForwardFrameLayouts& layouts) { _litFrameLayouts = layouts; }

    [[nodiscard]] stdptr<IDescriptorSetLayout> getFrameAndLightDSL() const { return _frameAndLightDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getSSAOFrameDSL() const { return _ssaoFrameDSL; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getSkyboxFrameDSL() const { return _skyboxFrameDSL; }
    [[nodiscard]] const Binding*               getViewBinding(uint32_t flightSlot, uint32_t viewSlot) const;
    [[nodiscard]] const ViewResources*         getViewResources(uint32_t flightSlot, uint32_t viewSlot) const;
    [[nodiscard]] ViewResources*               mutableViewResources(uint32_t flightSlot, uint32_t viewSlot);
    [[nodiscard]] uint32_t                     liveViewCount(uint32_t flightSlot) const;
    [[nodiscard]] uint32_t getMaxShadowedPointLights() const { return _shadowState.maxShadowedPointLights; }
    [[nodiscard]] uint32_t getLastShadowedPointLights() const { return _lastShadowedPointLights; }

    [[nodiscard]] DirectionalLightState buildDirectionalLightState(const ViewRenderData& frameData) const;
    /// The storage-buffer image of the frame's local lights: field-mapped
    /// (never reinterpreted -- the staging struct carries shadow matrices the
    /// GPU element does not), omni-only shadow budget. `shadowSlotsUsed`
    /// reports how many budget slots the list consumed (spots skip).
    [[nodiscard]] static std::vector<LightInstanceGpu>
    buildLightInstanceBuffer(const ViewRenderData& frameData, const PointShadowSelection& shadowSelection,
                             const ShadowRuntimeState& shadow, uint32_t* shadowSlotsUsed = nullptr);

  private:
    stdptr<IDescriptorSetLayout> _frameAndLightDSL;
    stdptr<IDescriptorSetLayout> _ssaoFrameDSL;
    stdptr<IDescriptorSetLayout> _skyboxFrameDSL;
    ForwardFrameLayouts         _litFrameLayouts{};
    RenderViewBindingTable<ViewResources> _viewBindings;
    ShadowRuntimeState _shadowState{};
    uint32_t _lastShadowedPointLights = 0;


    /// The storage-buffer image of the frame's point lights: field-mapped
    /// (never reinterpreted -- the staging struct carries shadow matrices the
    /// GPU element does not), omni-only shadow budget. `shadowSlotsUsed`
    /// reports how many budget slots the list consumed (spots skip).

    bool ensureViewDescriptors(FrameRecording& submission, Binding& binding);
    bool writeLitPayloads(FrameRecording& submission, uint32_t alignment, const ForwardFramePayloads& payloads, Binding& binding);
    void updateLitPBRDescriptorSet(const Binding& binding);
    void updateLitPhongDescriptorSet(const Binding& binding);
    void updateLitUnlitDescriptorSet(const Binding& binding);
    void updateFrameAndLightDescriptorSet(const Binding& binding);
    void updateSSAODescriptorSet(const Binding& binding);
    void updateSkyboxDescriptorSet(const Binding& binding);
};

} // namespace ya
