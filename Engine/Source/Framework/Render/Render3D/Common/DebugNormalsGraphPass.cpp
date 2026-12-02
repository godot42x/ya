#include "Render3D/Common/DebugNormalsGraphPass.h"

#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/ViewRenderData.h"

namespace ya
{

void appendDebugNormalsGraphPass(RenderGraph&                     graph,
                                 const DebugNormalsGraphPassDesc& desc,
                                 const DebugNormalSettings&       settings)
{
    if (desc.pass == nullptr || !settings.bEnabled || !desc.color.isValid()) {
        return;
    }

    (void)graph.addPass(
        makeViewGraphName(desc.label, desc.viewId),
        [desc](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = desc.renderArea,
                .layerCount = desc.layerCount,
                .colors = {{
                    .color       = desc.color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = desc.colorFinalLayout,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = desc.depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = desc.depthFinalLayout,
                },
            });
        },
        [desc, settings](RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            if (desc.outViewExtent != nullptr) {
                *desc.outViewExtent = viewExtent;
            }
            if (desc.frameData != nullptr) {
                desc.pass->execute(&rgCtx.getCommandBuffer(),
                                   viewExtent.width,
                                   viewExtent.height,
                                   desc.frameData->viewProjection,
                                   *desc.frameData,
                                   desc.skinningDescriptorSet,
                                   desc.bindings,
                                   settings);
            }
            rgCtx.endRendering();
        });
}

} // namespace ya
