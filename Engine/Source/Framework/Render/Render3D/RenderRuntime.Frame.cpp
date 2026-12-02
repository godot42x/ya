#include "Render3D/RenderRuntime.h"
#include "Render3D/Services/DebugRenderSystem.h"

#include "Core/Log.h"
#include "Core/Profiling/PerfKeys.h"
#include "Core/Profiling/PerfState.h"
#include "Core/Profiling/Profiling.h"
#include "RHI/Core/CommandBuffer.h"
#include "Render3D/ViewRenderData.h"

#include <limits>
#include <unordered_map>
#include <vector>

namespace ya
{

bool RenderRuntime::beginFrameCommandBuffer(const RenderPlan& plan, std::shared_ptr<CommandBuffer>& cmdBuf)
{
    YA_PROFILE_SCOPE("RenderRuntime::beginFrameCommandBuffer");
    YA_PERF_SCOPE(perf::sample::renderPrepareFrame(), perf::metric::cpuTimeMs(), perf::domain::render());

    // Whether anything is recorded is the plan's answer (are there Views to
    // record), not the present target's: a frame whose surface is minimized or
    // whose acquire failed may still owe offscreen View work, and "skip
    // recording" is host policy -- the host expresses it by not recording, not
    // through a swapchain query inside the coordinator. The renderer never
    // refuses a frame for lacking a present target.
    const uint32_t flightSlot = plan.frame.flightSlot;
    if (flightSlot >= _commandBuffers.size() || !_commandBuffers[flightSlot]) {
        YA_CORE_ERROR("Recording flight {} has no command buffer", flightSlot);
        return false;
    }

    cmdBuf = _commandBuffers[flightSlot];
    cmdBuf->reset();
    cmdBuf->begin();
    if (YA_PERF_IS_ENABLED()) {
        _render->beginFrameGpuTiming(cmdBuf.get());
    }

    // The frame token is this recording's generation on the slot: the product
    // tick it belongs to. A new tick on the same flight drops the previous
    // keepalives; the same token is idempotent until finish().
    if (!_submissions.acquire(flightSlot, plan.frame.hostTick, cmdBuf.get())) {
        YA_CORE_ERROR("Recording flight {} failed to begin a live submission", flightSlot);
        return false;
    }
    if (!_viewTargets.beginPublication(flightSlot, plan.frame.hostTick)) {
        YA_CORE_ERROR("Recording flight {} failed to begin view publication", flightSlot);
        return false;
    }
    _frameGraphTopologies.clear();
    return true;
}

void RenderRuntime::recordViewFamilies(const RenderPlan& plan)
{
    YA_PROFILE_FUNCTION();

    ISceneViewFamilyRenderer* pipeline = getActivePipeline();
    YA_CORE_ASSERT(pipeline, "Active render pipeline is null while recording a view family");

    FrameRecording* live = _submissions.get(plan.frame.flightSlot);
    YA_CORE_ASSERT(live && live->isRecording(), "Family record requires a recording submission");

    // Submission-scoped warmup runs once here; stages must not repeat it per
    // View or per family.
    // The panel writes a settings snapshot; the renderer applies it once per frame. One call
    // site here means a pipeline cannot forget it, which is how the forward tier silently ran
    // on default debug settings.
    DebugRenderSystem::get().beginFrame();
    pipeline->beginSubmission();

    const auto recordOneFamily = [&](const SceneViewFamilyPlan* family, std::vector<PreparedView> views) {
        ViewFamilyRecordContext ctx{
            .cmdBuf     = live->commandBuffer(),
            .frame      = &plan.frame,
            .submission = live,
            .plan       = &plan.sceneRender.plan(),
            .family     = family,
            .targets    = &_viewTargets,
            .views      = std::move(views),
        };
        publishFamilyResult(plan.frame.flightSlot, pipeline->recordFamily(ctx));
    };

    // The plan arrives extracted, so its views hold one recording per view
    // task and the family indices always land inside them.
    const std::vector<PreparedView>& views = plan.sceneRender.views();
    // The frame's debug-export request names one View; it becomes that View's
    // recording input here, before any graph is built, and nowhere else. A
    // request that names a View this frame does not record is reported once
    // (not per tick -- the inspector repeats it every tick it stays open) and
    // nobody exports.
    bool bDebugExportRequestMatched = false;
    for (const SceneViewFamilyPlan& family : plan.sceneRender.plan().viewFamilies) {
        std::vector<PreparedView> familyViews;
        familyViews.reserve(family.viewTaskIndices.size());
        for (uint32_t index : family.viewTaskIndices) {
            familyViews.push_back(views[index]);
        }
        bDebugExportRequestMatched =
            applyDebugExportRequest(_debugExportView.value_or(0), familyViews) || bDebugExportRequestMatched;
        recordOneFamily(&family, std::move(familyViews));
    }

    if (_debugExportView.has_value() && !bDebugExportRequestMatched) {
        if (_reportedUnmatchedDebugExport != _debugExportView) {
            _reportedUnmatchedDebugExport = _debugExportView;
            YA_CORE_ERROR("Debug export requested for View {}, which this frame does not record; "
                          "no View exports this frame",
                          *_debugExportView);
        }
    }
    else {
        _reportedUnmatchedDebugExport.reset();
    }
}

void RenderRuntime::prepareFrameRecord(const RenderPlan& plan)
{
    // One frame of hot-reload work, at the frame's safe point and before a command is recorded: a
    // module edited on disk becomes a new program when its pipeline next runs beginFrame().
    if (_shaderHotReload != nullptr) {
        _shaderHotReload->poll();
    }
    const std::vector<Scene*> scenes = renderedScenes(plan.sceneRender.plan());
    prepareDerivedState(scenes, plan.frame.deltaTime);
    // Safe point, before any command is recorded: drop the present targets of
    // windows that no longer exist, so a surface that was closed last frame
    // cannot be answered for this one (see reconcileSurfacePresentations).
    reconcileSurfacePresentations();
    // One call for this frame's safe-point mutations: pending pipeline
    // switch/reload and the queued render-target format commands. A View's
    // geometry is not pushed here -- it is that View's own declaration and its
    // resources are keyed by it. See RenderPipelineController::applyPendingChanges.
    _pipelineCoordinator.applyPendingChanges();
    if (IRenderPipeline* pipeline = getActivePipeline()) {
        std::vector<ViewTargetRequest> requests;
        pipeline->appendTargetRequests(plan.sceneRender.plan(), requests);
        if (!_viewTargets.prepare(requests)) {
            YA_CORE_ERROR("Failed to prepare View targets before recording");
        }
    }
    // Pre-record preparation: resolve each View's Scene-keyed GPU bindings now,
    // while the View's own declaration still names its Scene, so recording never
    // has to ask which Scene is current. Skipping this would leave every pass
    // with empty IBL/skybox bindings rather than an obviously wrong one.
    for (const PreparedView& recording : plan.sceneRender.views()) {
        if (recording.frameData) {
            resolveViewSceneResources(recording.task,
                                      recording.frameData->sceneSnapshot,
                                      recording.frameData->sceneResources,
                                      plan.frame.flightSlot);
        }
    }
}

void RenderRuntime::resolveViewSceneResources(const SceneViewTask*                        task,
                                                  const std::shared_ptr<const SceneSnapshot>& snapshot,
                                                  RenderViewSceneResources&                   out,
                                                  uint32_t                                    flightSlot)
{
    // Same calls the passes used to make through the services interface, moved
    // to the point where the View's Scene is known and recording has not begun.
    // Nothing here reads "the current Scene": the caller names the Scene.
    out.clear();
    Scene* scene = task ? task->desc.scene : nullptr;
    out.environmentLighting            = _environmentLightingProcessor.get();
    out.environmentLightingResources   = _sharedResourceProvider.resolveSceneEnvironmentLightingResources(scene);
    out.skyboxDescriptorSet            = _sharedResourceProvider.getSceneSkyboxDescriptorSet(scene);
    out.environmentLightingDescriptorSet =
        _sharedResourceProvider.getSceneEnvironmentLightingDescriptorSet(scene);

    // Scene skinning palettes, shared by every pass of the View. Resolved here
    // (after the flight fence wait, before any command is recorded) so the
    // buffer pointer stays stable while the content is unchanged -- graph
    // imports of it then never churn through the DeferredDeletionQueue.
    IRenderResourceFactory* factory = _render ? _render->getResourceFactory() : nullptr;
    if (!factory) {
        YA_CORE_ERROR("RenderRuntime cannot resolve the skinning buffer without a resource factory");
        return;
    }
    const RenderSkinningPalette* palettes     = nullptr;
    uint32_t                     paletteCount = 0;
    if (snapshot && !snapshot->skinningPalettes.empty()) {
        if (snapshot->skinningPalettes.size() > std::numeric_limits<uint32_t>::max()) {
            YA_CORE_ERROR("RenderRuntime skinning palette count exceeds uint32 range");
            return;
        }
        palettes     = snapshot->skinningPalettes.data();
        paletteCount = static_cast<uint32_t>(snapshot->skinningPalettes.size());
    }
    // One source, chosen by the device: a compatible device (GL) has no storage-buffer target at
    // all, so the buffer is not a smaller version of the same thing -- creating it fails at
    // glBufferData and leaves the shadow graph holding a null buffer it then asserts on.
    if (_render->getCapabilities().storageBuffer) {
        out.skinningBuffer = _skinningCache.resolve(scene,
                                                    task ? task->desc.sceneRevision : 0,
                                                    palettes,
                                                    paletteCount,
                                                    flightSlot,
                                                    *factory,
                                                    "SceneSkinning");
    }
    else {
        out.skinningTexels = _skinningCache.resolveTexels(scene,
                                                          task ? task->desc.sceneRevision : 0,
                                                          palettes,
                                                          paletteCount,
                                                          flightSlot,
                                                          *factory,
                                                          *_render,
                                                          "SceneSkinning");
    }
}

FSurfaceImage RenderRuntime::surfaceImageFor(const RenderViewOutput* output) const
{
    if (!output) {
        return {};
    }
    auto image = output->displayImage();
    if (!image) {
        return {};
    }

    // `displayImage()` falls back to the raw colour attachment when the finalize
    // output is absent, and that image is the renderer's linear colour rather
    // than a display image. Naming it as linear is the difference between the
    // surface reporting the mismatch and the window quietly going dark.
    if (!output->display) {
        return FSurfaceImage{.image = std::move(image), .encoding = EImageEncoding::Linear};
    }

    EImageEncoding encoding = EImageEncoding::DisplayEncoded;
    if (auto* pipeline = _pipelineCoordinator.getActivePipeline()) {
        encoding = pipeline->getDisplayImageEncoding();
    }
    return FSurfaceImage{.image = std::move(image), .encoding = encoding};
}

const RenderViewOutput* RenderRuntime::getViewOutput(uint32_t flightSlot, SceneViewId viewId) const
{
    // The flight is the caller's answer, not this object's memory. Scanning
    // other flights would answer with a View from another frame that happens to
    // share an id -- which is exactly how a stale image gets shown as if it were
    // current.
    return _viewTargets.findPublication(flightSlot, viewId);
}

void RenderRuntime::registerSceneView(SceneViewKey key)
{
    _viewTargets.registerView(key);
}

void RenderRuntime::unregisterSceneView(SceneViewKey key)
{
    _viewTargets.unregisterView(key);
}

void RenderRuntime::publishFamilyResult(uint32_t flightSlot, ViewFamilyRenderResult familyResult)
{
    if (!familyResult.topology.passOrder.empty()) {
        _frameGraphTopologies.push_back(std::move(familyResult.topology));
    }
    for (RenderViewOutput& output : familyResult.views) {
        const uint64_t viewId = output.desc.viewId;
        if (viewId == 0) {
            continue;
        }
        if (!_viewTargets.publishView(flightSlot, std::move(output))) {
            YA_CORE_ERROR("Failed to publish view output for view {}", viewId);
        }
    }
}

void RenderRuntime::endFrameCommandBuffer(CommandBuffer* cmdBuf)
{
    YA_PROFILE_FUNCTION();

    if (YA_PERF_IS_ENABLED()) {
        YA_PROFILE_SCOPE("RenderRuntime::endGpuTiming");
        // The frame's end timestamp is written straight into the native command buffer, so the
        // recording must be injected first or the timestamp would precede the work it measures.
        cmdBuf->executeAll();
        _render->endFrameGpuTiming(cmdBuf);
    }

    {
        YA_PROFILE_SCOPE("RenderRuntime::endCommandBuffer");
        cmdBuf->end();
    }

    if (YA_PERF_IS_ENABLED()) {
        YA_PROFILE_SCOPE("RenderRuntime::publishGpuMetrics");
        PerfState::get().setValue(
            perf::sample::hostTick(),
            perf::metric::gpuTimeMs(),
            _render->getLastCompletedFrameGpuTimeMs(),
            perf::domain::gpu());
        publishPassGpuTimes();
    }
}

void RenderRuntime::publishPassGpuTimes()
{
    if (!_render || !profiling::isPassGpuTimingEnabled()) {
        return;
    }
    std::unordered_map<std::string, float> passTimesMs;
    _render->getCompletedPassGpuTimesMs(passTimesMs);
    PerfState& perf = PerfState::get();
    for (const auto& [passName, timeMs] : passTimesMs) {
        perf.setValue(FName(passName), perf::metric::gpuTimeMs(), timeMs, perf::domain::render());
    }
}

RecordedFrame RenderRuntime::sealFrame(uint32_t flightSlot, CommandBuffer* cmdBuf)
{
    FrameRecording* submission = _submissions.get(flightSlot);
    if (!submission || !submission->finish()) {
        // Sealing failed, so the command buffer must not be submitted: its
        // kept resources and finish state are what the fence slot expects, and
        // an empty present still legalizes the image the host acquired.
        YA_CORE_ERROR("Recording flight {} failed to seal its submission", flightSlot);
        return {};
    }

    return RecordedFrame{
        .commandBuffer = cmdBuf,
        .flightSlot    = submission->flightSlot(),
        .frameToken    = submission->frameToken(),
    };
}

} // namespace ya
