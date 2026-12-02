#pragma once

#include "Core/Common/Types.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/FrameUploadArena.h"
#include "Render3D/Common/ForwardFrameLayouts.h"
#include "Render3D/Common/ForwardFramePayloads.h"
#include "Render3D/Common/PerFlightFrameResourceSetBase.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/RenderViewBindingTable.h"
#include "Render3D/Common/ViewPassResources.h"

#include "Skybox.slang.h"

#include <array>

namespace ya
{

struct IBuffer;
struct IRender;
class FrameRecording;

/**
 * Owns Forward's persistent layouts and skinning storage.
 *
 * Layouts are device-lifetime. Upload slices and frame/light/skybox
 * descriptor sets are allocated from `FrameRecording` so a second View
 * cannot overwrite the first. Skinning palettes belong to the Scene family
 * on `FrameRecording`, shared by Views of the same Scene.
 */
class YA_RENDER_3D_API ForwardFrameResourceSet : public PerFlightFrameResourceSetBase
{
  public:
    using SkyboxFrameUBO = slang_types::Skybox::FrameUBO;

    /// CPU payloads for the current View: the lit part is the shading passes'
    /// contract, the skybox part is Forward's own view-frame data.
    struct FramePayloads
    {
        ForwardFramePayloads lit{};
        SkyboxFrameUBO       skyboxFrame{};
    };

    struct Binding
    {
        DescriptorSetHandle skinningDescriptorSet{};
        DescriptorSetHandle pbrFrameDescriptorSet{};
        DescriptorSetHandle phongFrameDescriptorSet{};
        DescriptorSetHandle unlitFrameDescriptorSet{};
        DescriptorSetHandle skyboxFrameDescriptorSet{};
        stdptr<IBuffer>     skinningBuffer;

        FrameUploadArena::Allocation pbrFrame{};
        FrameUploadArena::Allocation pbrLight{};
        FrameUploadArena::Allocation phongFrame{};
        FrameUploadArena::Allocation phongLight{};
        FrameUploadArena::Allocation phongDebug{};
        FrameUploadArena::Allocation unlitFrame{};
        FrameUploadArena::Allocation skyboxFrame{};

        [[nodiscard]] bool isValid() const
        {
            return skinningDescriptorSet && skinningBuffer &&
                   pbrFrameDescriptorSet && phongFrameDescriptorSet &&
                   unlitFrameDescriptorSet && skyboxFrameDescriptorSet &&
                   pbrFrame.valid() && pbrLight.valid();
        }
    };

    struct ViewResources
    {
        Binding                  frame{};
        EntityIdPassBindings     entityId{};
        DebugNormalPassBindings  debugNormals{};
        Sprite2DPassBindings     sprite{};
        ForwardDebugPassBindings debug{};
        PostprocessPassBindings  post{};
    };

    void init(IRender* render);
    void destroy();

    /// Upload this View's frame/light/skybox slices into a new Binding slot.
    /// On success, `view.viewSlot` is the live index and the returned Binding
    /// stays stable for the rest of the submission.
    const Binding* beginView(FrameRecording&           submission,
                             RenderViewRecordingContext& view,
                             const FramePayloads&        payloads);

    bool prepareSkinning(FrameRecording& submission, const RenderViewRecordingContext& view);

    /// Write View UBO slices into `binding` without touching descriptor sets.
    static bool writeViewPayloads(FrameUploadArena&    arena,
                                  uint32_t             flightSlot,
                                  uint32_t             alignment,
                                  const FramePayloads& payloads,
                                  Binding&             binding);
    static bool writeViewPayloads(FrameRecording&    submission,
                                  uint32_t             alignment,
                                  const FramePayloads& payloads,
                                  Binding&             binding);

    /// The lit set-0 layouts are owned by the shading passes; the pipeline hands
    /// them in once the passes exist (the passes take this set's skinning layout at
    /// init, so the two are wired in that order).
    void setFrameLayouts(const ForwardFrameLayouts& layouts) { _litFrameLayouts = layouts; }

    [[nodiscard]] stdptr<IDescriptorSetLayout> getPBRFrameDSL() const { return _litFrameLayouts.pbrFrame; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getPhongFrameDSL() const { return _litFrameLayouts.phongFrame; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getUnlitFrameDSL() const { return _litFrameLayouts.unlitFrame; }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getSkyboxFrameDSL() const { return _skyboxFrameDSL; }
    [[nodiscard]] const Binding*               getViewBinding(uint32_t flightSlot, uint32_t viewSlot) const;
    [[nodiscard]] const ViewResources*         getViewResources(uint32_t flightSlot, uint32_t viewSlot) const;
    [[nodiscard]] ViewResources*               mutableViewResources(uint32_t flightSlot, uint32_t viewSlot);
    [[nodiscard]] uint32_t                     liveViewCount(uint32_t flightSlot) const;

  private:
    ForwardFrameLayouts         _litFrameLayouts{};
    stdptr<IDescriptorSetLayout> _skyboxFrameDSL;
    RenderViewBindingTable<ViewResources> _viewBindings;

    bool ensureViewDescriptors(FrameRecording& submission, Binding& binding);
    void                    updatePBRFrameDescriptorSet(const Binding& binding);
    void                    updatePhongFrameDescriptorSet(const Binding& binding);
    void                    updateUnlitFrameDescriptorSet(const Binding& binding);
    void                    updateSkyboxFrameDescriptorSet(const Binding& binding);
};

} // namespace ya
