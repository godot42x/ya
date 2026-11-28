#include "GUI/Compose/GUISnapshotRecord.h"

#include "GUI/Compose/GUIRenderSurface.h"

#include "GUI/Widgets/UIFrameSnapshot.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Render.h"
#include "Render/Resources/FontManager.h"
#include "Render2D/ScreenDraw.h"

namespace ya
{

namespace
{
/// The clear the compose pass starts from when the caller does not care. Same
/// values the host used before this moved out of it.
constexpr glm::vec4 kDefaultClear{0.05f, 0.06f, 0.07f, 1.0f};
} // namespace

CommandBuffer* recordGuiSnapshotToSurface(IRender&                render,
                                           GUIRenderSurface&       surface,
                                           CommandBuffer&         cmdBuf,
                                          const UIFrameSnapshot&  snapshot,
                                          Extent2D                logicalExtent,
                                          ScreenDrawRecorder&     recorder,
                                          const glm::vec4&        clearColor,
                                          const std::function<void(ScreenDrawList&)>& composeExtra,
                                          const std::function<void()>&                preSubmit,
                                          bool                    bWriteFrameGpuTiming)
{
    const auto& renderImage = surface.getRenderImage();
    if (!renderImage) {
        return nullptr;
    }
    const Extent2D presentExtent = renderImage->getExtent();
    surface.prepare(recorder);

    FontManager::get()->flushPendingGlyphs(render);
    (void)FontManager::get()->consumeNewGlyphCapture();

    cmdBuf.reset();
    cmdBuf.begin();
    if (bWriteFrameGpuTiming) {
        render.beginFrameGpuTiming(&cmdBuf);
    }
    cmdBuf.retireResource(renderImage->getImageShared());
    cmdBuf.retireResource(renderImage->getImageViewShared());
    // The surface remembers where the previous frame left this image; the clear
    // below declares the layout it needs, so put the image there first.
    cmdBuf.transitionImageLayoutAuto(renderImage->getImage(), EImageLayout::ColorAttachmentOptimal);
    // The clear IS the declaration: beginRendering derives "replaces the whole
    // subresource" from the attachment's view range, load op and render area.
    const Rect2D clearArea{
        .pos    = {0.0f, 0.0f},
        .extent = {static_cast<float>(presentExtent.width), static_cast<float>(presentExtent.height)},
    };
    cmdBuf.beginRendering(RenderingInfo{
        .label                         = "GUI_Clear",
        .bExternalTransitionManagement = true,
        .attachments                   = RenderAttachmentSet{
            .renderArea = clearArea,
            .layerCount = 1,
            .colors     = {
                RenderAttachment{
                    .image         = renderImage->getImage(),
                    .imageView     = renderImage->getImageView(),
                    .loadOp        = EAttachmentLoadOp::Clear,
                    .storeOp       = EAttachmentStoreOp::Store,
                    .clearValue    = ClearValue(clearColor.r, clearColor.g, clearColor.b, clearColor.a),
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ColorAttachmentOptimal,
                },
            },
            .depth = std::nullopt,
        },
    });
    cmdBuf.endRendering();

    surface.record(&cmdBuf,
                   &snapshot,
                   FRender2DComposePassDesc{
                       .kind          = ERender2DComposePassKind::RuntimeUIComposite,
                       .logicalExtent = logicalExtent,
                   },
                   recorder,
                   composeExtra);
    if (preSubmit) {
        preSubmit();
    }
    if (bWriteFrameGpuTiming) {
        // Same boundary as the 3D frame: the timestamp goes straight into the native buffer.
        cmdBuf.executeAll();
        render.endFrameGpuTiming(&cmdBuf);
    }
    cmdBuf.end();
    return &cmdBuf;
}

} // namespace ya
