#include "GameRuntime/Lifecycle/AppAutomation.h"

#include "App/Control/AutomationRun.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Terrain/TerrainProcessor.h"
#include "GameRuntime/App.h"
#include "GameRuntime/AppRenderServices.h"
#include "Render3D/Shadow/Common/ShadowSettingsConfig.h"
#include "Render3D/WorldProbe/WorldProbeRecorder.h"
#include "GameRuntime/Automation/AppScreenshotCapture.h"
#include "GameRuntime/Sequence/Sequence.h"
#include "GameRuntime/Render/SceneCameraQuery.h"
#include "ECS/Systems/AnimationSystem.h"
#include "ECS/Systems/Components/CameraComponent.h"

#include "Core/Config/ConfigManager.h"
#include "Core/Reflection/PropertyAccessor.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Graph/RenderGraphResourceRegistry.h"
#include "Render3D/Common/AppAutomation.h"
#include "Render3D/Common/RenderPipelineSettings.h"
#include "Render3D/Common/ShadowSettings.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "RHI/Render.h"
#include "Core/Profiling/Profiling.h"

#include "ECS/Component/3D/EnvironmentLightingComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "Scene3D/TransformComponent.h"

#include "Scene/Core/Scene.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <array>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{
namespace
{
constexpr uint64_t kChromeWaitCeilingTicks = 600;

struct AppAutomationRuntimeState
{
    AppScreenshotCaptureState screenshot;
    AppScreenshotCaptureState recordCapture;
    uint64_t                  recordWritten    = 0;
    bool                      bRecordRequested = false;
    uint64_t                  presentedUiFrames   = 0;
    uint64_t                  lastPresentedUiTick = 0;
    bool                      bReportedWaitingForUi = false;
    uint64_t                  uiWaitTicks         = 0;
    bool                      bCaptureFailed      = false;
    std::string               captureFailureDetail;
    bool                      bHadPresentationImage = false;
    bool                      bHadViewportImage     = false;
    FSequence                 sequence;
    bool                      bSequenceLoaded = false;
    /// Camera state of the frame being captured. Written when the capture is
    /// requested (the pose is that frame's), consumed when it lands: a matrix
    /// read after the fact belongs to a later pose and would make every
    /// reprojection comparison wrong.
    glm::vec3                 pendingCameraPosition{0.0f};
    glm::vec3                 pendingCameraRotation{0.0f};
    float                     pendingCameraFov = 0.0f;
    float                     pendingCameraNear = 0.0f;
    float                     pendingCameraFar = 0.0f;
    uint64_t                  pendingFrameIndex = 0;
    /// The frames.jsonl text so far. saveToFile writes whole files, so the sidecar
    /// is rebuilt from this buffer instead of being appended to.
    std::string               recordSidecarText;
    bool                      bPendingFrameValid = false;
    const Scene*              stableScene          = nullptr;
    uint64_t                  warmupTicks         = 0;
    uint64_t                  stableTicks         = 0;
    /// Tick at which the scene first became settled; a pinned frame counts from here. 0 = not yet.
    uint64_t                  settledTick         = 0;
    bool                      bScreenshotRequested = false;
    bool                      bQuitDeferred        = false;
    bool                      bRenderResolutionApplied = false;
    bool                      bPipelineSwitchApplied = false;
};

constexpr const char* AUTOMATION_CONFIG_DOC_NAME = "automation";
constexpr const char* AUTOMATION_CONFIG_PATH     = "Engine/Saved/Config/Automation.json";

AppAutomationRuntimeState& getAutomationRuntimeState()
{
    static AppAutomationRuntimeState state;
    return state;
}

/// Arm the world-space voxel probe for the frame that is about to be rendered.
///
/// The probe measures recorded frames, and the recorded frame index is the only
/// stable name for "the frame the image belongs to" (the pose is keyed on the
/// same number). Arming happens before the frame is recorded, because the probe
/// is a dispatch inside that frame's graph. Nothing is armed -- and no device
/// memory is ever allocated -- when the config keeps the probe off.
void armWorldProbeFrame(App& app)
{
    const AppAutomationOptions& automation = app.getDesc().automation;
    if (!automation.recordDirectory.has_value() || automation.recordFrameCount == 0) {
        return;
    }

    auto& probe = WorldProbeRecorder::get();
    if (!probe.isRecording()) {
        if (!probe.beginRecording(*automation.recordDirectory, automation.recordFrameCount)) {
            return;
        }
    }
    probe.requestFrame(static_cast<uint32_t>(getAutomationRuntimeState().recordWritten));
}

std::string toLowerCopy(std::string_view text)
{
    std::string normalized(text);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return normalized;
}

bool tryParseScreenshotTargetValue(std::string_view text, EAutomationScreenshotTarget& outTarget)
{
    const std::string normalized = toLowerCopy(text);
    if (normalized == "viewport") {
        outTarget = EAutomationScreenshotTarget::Viewport;
        return true;
    }
    if (normalized == "presentation") {
        outTarget = EAutomationScreenshotTarget::Presentation;
        return true;
    }
    return false;
}

// The automation document, described by reflected fields instead of a parallel
// key table: a key exists because a field exists, and a key the reader does not
// know is reported by the serializer as an unknown property.
struct FAutomationConfigSmokeLog
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigSmokeLog, "AutomationConfigSmokeLog")
    YA_REFLECT_FIELD(level)
    YA_REFLECT_FIELD(detailLevel)
    YA_REFLECT_END()

    std::optional<std::string> level;
    std::optional<std::string> detailLevel;
};

struct FAutomationConfigRenderResolution
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigRenderResolution, "AutomationConfigRenderResolution")
    YA_REFLECT_FIELD(width)
    YA_REFLECT_FIELD(height)
    YA_REFLECT_FIELD(frame)
    YA_REFLECT_END()

    std::optional<uint32_t> width;
    std::optional<uint32_t> height;
    std::optional<uint32_t> frame;
};

struct FAutomationConfigRenderPipeline
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigRenderPipeline, "AutomationConfigRenderPipeline")
    YA_REFLECT_FIELD(target)
    YA_REFLECT_FIELD(frame)
    YA_REFLECT_END()

    std::optional<std::string> target;
    std::optional<uint32_t>    frame;
};

struct FAutomationConfigSsao
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigSsao, "AutomationConfigSsao")
    YA_REFLECT_FIELD(enabled)
    YA_REFLECT_END()

    std::optional<bool> enabled;
};

struct FAutomationConfigDeferred
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigDeferred, "AutomationConfigDeferred")
    YA_REFLECT_FIELD(ssao)
    YA_REFLECT_END()

    std::optional<FAutomationConfigSsao> ssao;
};

struct FAutomationConfigBloom
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigBloom, "AutomationConfigBloom")
    YA_REFLECT_FIELD(enabled)
    YA_REFLECT_END()

    std::optional<bool> enabled;
};

struct FAutomationConfigToneMapping
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigToneMapping, "AutomationConfigToneMapping")
    YA_REFLECT_FIELD(enabled)
    YA_REFLECT_FIELD(curve)
    YA_REFLECT_END()

    std::optional<bool>        enabled;
    std::optional<std::string> curve;
};

struct FAutomationConfigPostProcess
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigPostProcess, "AutomationConfigPostProcess")
    YA_REFLECT_FIELD(enabled)
    YA_REFLECT_FIELD(bloom)
    YA_REFLECT_FIELD(toneMapping)
    YA_REFLECT_END()

    std::optional<bool>                          enabled;
    std::optional<FAutomationConfigBloom>        bloom;
    std::optional<FAutomationConfigToneMapping>  toneMapping;
};

struct FAutomationConfigSmoke
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigSmoke, "AutomationConfigSmoke")
    YA_REFLECT_FIELD(log)
    YA_REFLECT_FIELD(renderResolution)
    YA_REFLECT_FIELD(renderPipeline)
    YA_REFLECT_FIELD(deferred)
    YA_REFLECT_FIELD(antialiasing)
    YA_REFLECT_FIELD(postprocess)
    YA_REFLECT_END()

    std::optional<FAutomationConfigSmokeLog>              log;
    std::optional<FAutomationConfigRenderResolution>     renderResolution;
    std::optional<FAutomationConfigRenderPipeline>       renderPipeline;
    std::optional<FAutomationConfigDeferred>             deferred;
    std::optional<EAntiAliasing>                          antialiasing;
    std::optional<FAutomationConfigPostProcess>          postprocess;
};

struct FAutomationConfigScreenshot
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigScreenshot, "AutomationConfigScreenshot")
    YA_REFLECT_FIELD(target)
    YA_REFLECT_FIELD(frame)
    YA_REFLECT_END()

    std::optional<std::string> target;
    std::optional<uint32_t>    frame;
};

struct FAutomationConfigGpuProfile
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigGpuProfile, "AutomationConfigGpuProfile")
    YA_REFLECT_FIELD(renderdoc)
    YA_REFLECT_FIELD(outputDir)
    YA_REFLECT_END()

    std::optional<bool>        renderdoc;
    std::optional<std::string> outputDir;
};

struct FAutomationConfigCpuProfile
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigCpuProfile, "AutomationConfigCpuProfile")
    YA_REFLECT_FIELD(enabled)
    YA_REFLECT_FIELD(output)
    YA_REFLECT_END()

    std::optional<bool>        enabled;
    std::optional<std::string> output;
};

struct FAutomationConfigProfile
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigProfile, "AutomationConfigProfile")
    YA_REFLECT_FIELD(gpu)
    YA_REFLECT_FIELD(cpu)
    YA_REFLECT_FIELD(sessionName)
    YA_REFLECT_END()

    std::optional<FAutomationConfigGpuProfile> gpu;
    std::optional<FAutomationConfigCpuProfile> cpu;
    std::optional<std::string>                 sessionName;
};

struct FAutomationConfigDocument
{
    YA_REFLECT_BEGIN_NAMED(FAutomationConfigDocument, "AutomationConfigDocument")
    YA_REFLECT_FIELD(smoke)
    YA_REFLECT_FIELD(screenshot)
    YA_REFLECT_FIELD(profile)
    YA_REFLECT_FIELD(shadow)
    YA_REFLECT_END()

    std::optional<FAutomationConfigSmoke>          smoke;
    std::optional<FAutomationConfigScreenshot>     screenshot;
    std::optional<FAutomationConfigProfile>        profile;
    std::optional<AppAutomationShadowOverrides>    shadow;
};

void applySmokeLogOverrides(AppDesc& appDesc, const FAutomationConfigSmokeLog& log)
{
    if (!appDesc.automation.logLevel.has_value() && log.level && !log.level->empty()) {
        logcc::LogLevel::T parsedLogLevel = logcc::LogLevel::Info;
        if (tryParseLogLevel(*log.level, parsedLogLevel)) {
            appDesc.automation.logLevel = parsedLogLevel;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation smoke log level override: {}", *log.level);
        }
    }

    if (!appDesc.automation.logDetailLevel.has_value() && log.detailLevel && !log.detailLevel->empty()) {
        logcc::LogLevel::T parsedLogDetailLevel = logcc::LogLevel::Warn;
        if (tryParseLogLevel(*log.detailLevel, parsedLogDetailLevel)) {
            appDesc.automation.logDetailLevel = parsedLogDetailLevel;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation smoke log detail level override: {}", *log.detailLevel);
        }
    }
}

void applyRenderResolutionOverrides(AppDesc& appDesc, const FAutomationConfigRenderResolution& resolution)
{
    if (!resolution.width && !resolution.height) {
        return;
    }

    const uint32_t width  = resolution.width.value_or(0);
    const uint32_t height = resolution.height.value_or(0);
    if (width == 0 || height == 0) {
        YA_CORE_WARN("Ignoring invalid automation render resolution override: {}x{}", width, height);
        return;
    }

    appDesc.automation.renderResolution = AppAutomationRenderResolution{
        .width    = width,
        .height   = height,
        .hostTick = resolution.frame.value_or(1u),
    };
}

void applyPipelineSwitchOverrides(AppDesc& appDesc, const FAutomationConfigRenderPipeline& pipeline)
{
    if (!pipeline.target || pipeline.target->empty()) {
        return;
    }

    EAutomationRenderPipeline target = EAutomationRenderPipeline::Deferred;
    if (!tryParseAutomationRenderPipeline(*pipeline.target, target)) {
        YA_CORE_WARN("Ignoring invalid automation render pipeline override: {}", *pipeline.target);
        return;
    }

    appDesc.automation.pipelineSwitch = AppAutomationPipelineSwitch{
        .target   = target,
        .hostTick = pipeline.frame.value_or(1u),
    };
}

void applySmokeOverrides(AppDesc& appDesc, const FAutomationConfigSmoke& smoke)
{
    if (smoke.log) {
        applySmokeLogOverrides(appDesc, *smoke.log);
    }
    if (smoke.renderResolution) {
        applyRenderResolutionOverrides(appDesc, *smoke.renderResolution);
    }
    if (smoke.renderPipeline) {
        applyPipelineSwitchOverrides(appDesc, *smoke.renderPipeline);
    }
    if (smoke.deferred && smoke.deferred->ssao && smoke.deferred->ssao->enabled) {
        appDesc.automation.deferred.ssaoEnabled = *smoke.deferred->ssao->enabled;
    }

    // The field is typed as the enum, so the document deserializer fills it from the
    // registered name (case-insensitive) - no per-field parsing here. One mode, named
    // once, and no second switch that can disagree with it.
    if (smoke.antialiasing) {
        appDesc.automation.deferred.antiAliasing = *smoke.antialiasing;
    }

    if (!smoke.postprocess) {
        return;
    }

    const FAutomationConfigPostProcess& postprocess = *smoke.postprocess;
    if (postprocess.enabled) {
        appDesc.automation.postprocess.enabled = *postprocess.enabled;
    }
    if (postprocess.bloom && postprocess.bloom->enabled) {
        appDesc.automation.postprocess.bloomEnabled = *postprocess.bloom->enabled;
    }
    if (postprocess.toneMapping) {
        if (postprocess.toneMapping->enabled) {
            appDesc.automation.postprocess.toneMappingEnabled = *postprocess.toneMapping->enabled;
        }
        if (postprocess.toneMapping->curve && !postprocess.toneMapping->curve->empty()) {
            PostProcessingState::EToneMappingCurve curve = PostProcessingState::EToneMappingCurve::ACES;
            if (tryParseAutomationToneMappingCurve(*postprocess.toneMapping->curve, curve)) {
                appDesc.automation.postprocess.toneMappingCurve = curve;
            }
            else {
                YA_CORE_WARN("Ignoring invalid automation tone mapping curve override: {}", *postprocess.toneMapping->curve);
            }
        }
    }
}

void applyScreenshotOverrides(AppDesc& appDesc, const FAutomationConfigScreenshot& screenshot)
{
    if (appDesc.automation.bScreenshotTargetOverridden) {
        return;
    }

    if (screenshot.target) {
        EAutomationScreenshotTarget target = EAutomationScreenshotTarget::Viewport;
        if (tryParseScreenshotTargetValue(*screenshot.target, target)) {
            appDesc.automation.screenshotTarget = target;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation screenshot target override: {}", *screenshot.target);
        }
    }
    if (screenshot.frame) {
        appDesc.automation.screenshotTick = *screenshot.frame;
    }
}

void applyProfileOverrides(AppDesc& appDesc, const FAutomationConfigProfile& profile)
{
    if (profile.sessionName && !profile.sessionName->empty() && !appDesc.profiling.bProfileSessionNameOverridden) {
        appDesc.profiling.profileSessionName = *profile.sessionName;
    }

    if (profile.cpu) {
        if (profile.cpu->enabled && !appDesc.profiling.bCpuProfileOverridden) {
            appDesc.profiling.bCpuProfileEnabled    = *profile.cpu->enabled;
            appDesc.profiling.bCpuProfileOverridden = true;
        }
        if (profile.cpu->output && !appDesc.profiling.bCpuProfileOutputOverridden) {
            appDesc.profiling.cpuProfileOutputPath = *profile.cpu->output;
        }
    }

    if (profile.gpu) {
        if (profile.gpu->renderdoc && !appDesc.automation.bRenderDocCaptureOverridden) {
            appDesc.automation.renderDocCapture = *profile.gpu->renderdoc;
        }
        if (profile.gpu->outputDir && !profile.gpu->outputDir->empty() && !appDesc.bRenderDocOutputOverridden) {
            appDesc.renderDocCaptureOutputDir = *profile.gpu->outputDir;
        }
    }
}

/// Ranges the document may not spell out; an out-of-range preset is dropped so
/// the loader never hands the shadow system a value it cannot use.
void sanitizeShadowOverrides(AppAutomationShadowOverrides& overrides)
{
    if (overrides.quality && *overrides.quality > EShadowQuality::Ultra) {
        YA_CORE_WARN("Ignoring invalid automation shadow quality override value: {}",
                     static_cast<uint32_t>(*overrides.quality));
        overrides.quality.reset();
    }
    if (overrides.resolution) {
        overrides.resolution = std::clamp(*overrides.resolution, 128u, 8192u);
    }
    if (overrides.maxPointLightShadows) {
        overrides.maxPointLightShadows = std::min(*overrides.maxPointLightShadows, static_cast<uint32_t>(MAX_POINT_LIGHTS));
    }
    if (overrides.filter && *overrides.filter > EShadowFilter::PCF_High) {
        YA_CORE_WARN("Ignoring invalid automation shadow filter override value: {}",
                     static_cast<uint32_t>(*overrides.filter));
        overrides.filter.reset();
    }
    if (overrides.directionalCascades) {
        overrides.directionalCascades = std::clamp(*overrides.directionalCascades, 1u, static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));
    }
}


bool hasScreenshotAutomation(const AppAutomationOptions& automation)
{
    return automation.screenshotPath && !automation.screenshotPath->empty();
}

bool hasRenderDocAutomation(const AppAutomationOptions& automation)
{
    return automation.renderDocCapture;
}

bool isScreenshotTerminal(const AppAutomationRuntimeState& runtimeState)
{
    return runtimeState.screenshot.bCompleted || runtimeState.screenshot.bFailed || runtimeState.bCaptureFailed;
}

bool shouldRequestQuitAfterTick(const App& app)
{
    const AppAutomationOptions& automation = app.getDesc().automation;
    return evaluateAutomationExitReason(app.getHostTick(), automation) == EAppAutomationExitReason::ExitAfterTick;
}

void resetAutomationStability(AppAutomationRuntimeState& runtimeState, const Scene* activeScene)
{
    runtimeState.stableScene  = activeScene;
    runtimeState.warmupTicks = 0;
    runtimeState.stableTicks = 0;
}

bool hasLoadingSkybox(const Scene& scene)
{
    auto* envProcessor = App::get() ? App::get()->getEnvironmentLightingProcessor() : nullptr;
    if (!envProcessor) return false;
    for (const auto& [entity, skybox] : scene.getRegistry().view<SkyboxComponent>().each()) {
        (void)skybox;
        if (envProcessor->isSkyboxLoading(scene, entity)) {
            return true;
        }
    }
    return false;
}

bool hasLoadingEnvironmentLighting(const Scene& scene)
{
    auto* envProcessor = App::get() ? App::get()->getEnvironmentLightingProcessor() : nullptr;
    if (!envProcessor) return false;
    for (const auto& [entity, elc] : scene.getRegistry().view<EnvironmentLightingComponent>().each()) {
        (void)elc;
        if (envProcessor->isEnvironmentLightingLoading(scene, entity)) {
            return true;
        }
    }
    return false;
}

bool hasPendingMeshResolve(const Scene& scene)
{
    // A mesh slot resolves asynchronously through the asset slot; automation
    // must not judge a frame stable while a renderer still has geometry in
    // flight, or screenshots capture half-built models.
    for (const auto& [entity, renderer] : scene.getRegistry().view<MeshRendererComponent>().each()) {
        (void)entity;
        if (renderer.mesh.isLoading()) {
            return true;
        }
    }
    for (const auto& [entity, renderer] : scene.getRegistry().view<SkinnedMeshRendererComponent>().each()) {
        (void)entity;
        if (renderer.mesh.isLoading()) {
            return true;
        }
    }
    return false;
}

bool hasPendingTerrainResolve(const Scene& scene)
{
    auto* envProcessor = App::get() ? App::get()->getEnvironmentLightingProcessor() : nullptr;
    if (!envProcessor) return false;

    for (const auto& [entity, terrain] : scene.getRegistry().view<TerrainComponent>().each()) {
        if (!terrain.hasHeightMap()) {
            continue;
        }

        auto* terrainProcessor = App::get() ? App::get()->getTerrainProcessor() : nullptr;
        const auto* state = terrainProcessor ? terrainProcessor->findTerrainState(scene, entity) : nullptr;
        if (!state) {
            return true;
        }

        switch (state->state) {
        case TerrainRuntimeState::EResolveState::Empty:
        case TerrainRuntimeState::EResolveState::Dirty:
        case TerrainRuntimeState::EResolveState::LoadingHeightMap:
            return true;
        case TerrainRuntimeState::EResolveState::Ready:
        case TerrainRuntimeState::EResolveState::Failed:
        default:
            break;
        }
    }

    return false;
}

bool hasPendingTextureResolve()
{
    // The decode worker is the last thing a scene waits on that no component reports: a model
    // resolves before its material's textures do, so between the two the mesh is drawn with
    // whatever the material held at that moment. A capture in that window records a scene state
    // that never comes back.
    const AssetManager* assets = AssetManager::get();
    return assets != nullptr && assets->pendingTextureLoadCount() > 0;
}

bool isSceneStableForAutomation(const Scene& scene)
{
    return !hasLoadingSkybox(scene) &&
           !hasLoadingEnvironmentLighting(scene) &&
           !hasPendingMeshResolve(scene) &&
           !hasPendingTerrainResolve(scene) &&
           !hasPendingTextureResolve();
}

bool isAutomationStableTickReady(App& app)
{
    auto& runtimeState = getAutomationRuntimeState();

    Scene* activeScene = app.getSceneServices().getActiveScene();
    if (runtimeState.stableScene != activeScene) {
        resetAutomationStability(runtimeState, activeScene);
    }

    if (!activeScene || !activeScene->isValid()) {
        return false;
    }

    const AppAutomationOptions& automation = app.getDesc().automation;
    if (!automation.bScreenshotStrictTick && automation.screenshotTick > 0 &&
        app.getHostTick() < automation.screenshotTick) {
        runtimeState.stableTicks = 0;
        return false;
    }

    if (automation.screenshotTick == 0) {
        ++runtimeState.warmupTicks;
        if (runtimeState.warmupTicks <= automation.screenshotWarmupTicks) {
            return false;
        }
    }

    // A pinned frame counts from the tick the scene became settled, not from process start:
    // loading decides when the scene is ready, and that must not decide what the frame shows.
    // The animation clock is held until then, so the pose is the frame's, not the load's.
    if (automation.bScreenshotStrictTick) {
        if (runtimeState.settledTick == 0) {
            if (!isSceneStableForAutomation(*activeScene)) {
                runtimeState.stableTicks = 0;
                return false;
            }

            ++runtimeState.stableTicks;
            const uint64_t settleTicks =
                automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
            if (runtimeState.stableTicks < settleTicks) {
                return false;
            }

            runtimeState.settledTick = app.getHostTick();
            // Replace "zero the clock and let tick count * delta decide the pose"
            // with a playback pin: every animator holds the timeline moment
            // `--screenshot-frame` names, so the captured pose is that moment and
            // nothing else -- independent of how many ticks pass or the tick delta.
            // The pinned moment is the one the fixed-delta clock would have reached:
            // frame * dt. Without --fixed-dt the run has no pinned timeline, so the
            // same 1/60 the shot recipe uses stands in.
            constexpr float kDefaultTickSeconds = 1.0f / 60.0f;
            const double    tickSeconds = static_cast<double>(
                automation.fixedDeltaSeconds > 0.0f ? automation.fixedDeltaSeconds : kDefaultTickSeconds);
            SkeletonAnimationSystem::pinFixedFrame(
                *activeScene, static_cast<double>(automation.screenshotTick) * tickSeconds);
            SkeletonAnimationSystem::holdAdvance(false);
            YA_CORE_INFO("Automation: scene settled at tick {}, pinned animation to {}s",
                         runtimeState.settledTick,
                         static_cast<double>(automation.screenshotTick) * tickSeconds);
            return false;
        }
        // The pose is pinned, so do not wait `screenshotTick` host ticks (that
        // number is the animation moment now, not a delay). Wait only the couple
        // of ticks the pinned pose needs to be sampled and reach the framebuffer.
        if (app.getHostTick() < runtimeState.settledTick + 2) {
            return false;
        }
    }
    else {
        if (!isSceneStableForAutomation(*activeScene)) {
            runtimeState.stableTicks = 0;
            return false;
        }

        ++runtimeState.stableTicks;
        const uint64_t settleTicks =
            automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
        if (runtimeState.stableTicks < settleTicks) {
            return false;
        }
    }

    if (app.getDesc().bEditor && runtimeState.presentedUiFrames == 0) {
        ++runtimeState.uiWaitTicks;
        if (hasScreenshotAutomation(automation) && runtimeState.uiWaitTicks >= kChromeWaitCeilingTicks) {
            runtimeState.bCaptureFailed = true;
            runtimeState.captureFailureDetail = std::format(
                "editor chrome never presented (waited {} ticks, hostTick={}, path={})",
                runtimeState.uiWaitTicks,
                app.getHostTick(),
                automation.screenshotPath.value_or(""));
            YA_CORE_ERROR("Screenshot was requested but never taken: {}", runtimeState.captureFailureDetail);
            return false;
        }
        if (!runtimeState.bReportedWaitingForUi) {
            runtimeState.bReportedWaitingForUi = true;
            YA_CORE_INFO("Automation is waiting for the editor to present its chrome before capturing");
        }
        return false;
    }
    runtimeState.uiWaitTicks = 0;
    runtimeState.bReportedWaitingForUi = false;
    return true;
}

const char* shadowFilterName(EShadowFilter::T filter)
{
    switch (filter) {
    case EShadowFilter::Hard:
        return "hard";
    case EShadowFilter::PCF_Low:
        return "pcf_low";
    case EShadowFilter::PCF_High:
        return "pcf_high";
    }
    return "unknown";
}

/// Snapshot the values the renderer actually consumed, not a re-parse of
/// Runtime.json. A recording that later claims 4 cascades while the pipeline
/// ran 2 is how a green report becomes worthless.
void writeConsumedRenderSidecar(App& app, const std::filesystem::path& directory)
{
    nlohmann::json root;
    root["schema"] = "ya.record.render.v1";

    AppRenderServices& renderServices = app.getRenderServices();
    if (renderServices.hasRenderRuntime()) {
        const RenderPipelineSettings settings = renderServices.getRenderPipelineSettings();
        const ShadowSettings&        shadow   = settings.shadow;
        nlohmann::json splits = nlohmann::json::array();
        const uint32_t cascadeCount = std::max(1u, shadow.directionalCascades);
        const uint32_t splitCount   = cascadeCount > 1 ? cascadeCount - 1 : 0;
        for (uint32_t i = 0; i < splitCount && i < shadow.directionalCascadeSplitRatios.size(); ++i) {
            splits.push_back(shadow.directionalCascadeSplitRatios[i]);
        }
        root["pipeline"] = toString(settings.kind);
        root["cascades"] = shadow.directionalCascades;
        root["resolution"] = shadow.resolution;
        root["splits"] = std::move(splits);
        root["biasTexels"] = shadow.directionalBiasTexels;
        root["filter"] = shadowFilterName(shadow.filter);
        root["directionalEnabled"] = shadow.directionalEnabled;
        root["directionalDistance"] = shadow.directionalDistance;
        root["quality"] = static_cast<int>(shadow.quality);
    }
    else {
        root["pipeline"] = nullptr;
        root["cascades"] = nullptr;
    }

    IRender* render = renderServices.getRender();
    root["framesInFlight"] = render != nullptr ? render->framesInFlight() : 0;
    // WorldProbePass::collectCompletedCapture waitIdle()s the device on every
    // captured frame. Offline recordings with the probe armed therefore have
    // no in-flight overlap; a later realtime-cadence mode must flip this.
    root["waitGpuPerFrame"] = WorldProbeRecorder::get().isRecording();

    const std::string path = (directory / "render.json").generic_string();
    if (VirtualFileSystem* vfs = VirtualFileSystem::get(); vfs != nullptr) {
        vfs->saveToFile(path, root.dump(1));
    }
}

/// Frame recorder and camera velocity. Everything here is keyed on the host
/// tick, never on wall-clock time: the camera advances by one fixed step per
/// tick and frame N is written to a fixed path, so the same build replays the
/// same sequence. Without this a moving-camera defect can only be sampled
/// through control round trips, which never see consecutive frames.
bool handleRecordAutomation(App& app, const AppAutomationTickContext& tickContext)
{
    const AppAutomationOptions& automation = app.getDesc().automation;

    if (!automation.recordDirectory.has_value() || automation.recordFrameCount == 0) {
        return false;
    }

    auto&          runtimeState = getAutomationRuntimeState();
    const uint64_t tick         = tickContext.hostTick;

    if (runtimeState.bRecordRequested) {
        AppScreenshotCapture::tryFinalize(tick, tickContext.render, runtimeState.recordCapture);
        if (runtimeState.recordCapture.bCompleted) {
            // The sidecar is what makes a recording reproducible off-line: it
            // pins the camera each image was rendered from, so a later analysis
            // can reproject instead of guessing a translation.
            if (runtimeState.bPendingFrameValid) {
                // Through the VirtualFileSystem: the record directory may be a mount
                // spelling or a packaged path, and a raw stream would ignore both.
                // saveToFile replaces rather than appends, so the whole sidecar is
                // rebuilt from the accumulated text on every frame.
                const std::filesystem::path directory(*automation.recordDirectory);
                const std::string           sidecarPath =
                    (directory / "frames.jsonl").generic_string();
                std::string& sidecarText = runtimeState.recordSidecarText;
                {
                    nlohmann::json entry;
                    entry["frame"]    = runtimeState.pendingFrameIndex;
                    entry["file"]     = std::format("frame_{:05d}.png", runtimeState.pendingFrameIndex); // asset-type-waiver: 写进 frames.jsonl 的帧文件名，不是类型判定
                    entry["position"] = {runtimeState.pendingCameraPosition.x,
                                          runtimeState.pendingCameraPosition.y,
                                          runtimeState.pendingCameraPosition.z};
                    entry["rotation"] = {runtimeState.pendingCameraRotation.x,
                                          runtimeState.pendingCameraRotation.y,
                                          runtimeState.pendingCameraRotation.z};
                    entry["fov"]      = runtimeState.pendingCameraFov;
                    entry["nearClip"] = runtimeState.pendingCameraNear;
                    entry["farClip"]  = runtimeState.pendingCameraFar;
                    sidecarText += entry.dump();
                    sidecarText += '\n';
                    if (VirtualFileSystem* vfs = VirtualFileSystem::get(); vfs != nullptr) {
                        vfs->saveToFile(sidecarPath, sidecarText);
                    }
                }
                runtimeState.bPendingFrameValid = false;
            }
            writeConsumedRenderSidecar(app, std::filesystem::path(*automation.recordDirectory));
            runtimeState.bRecordRequested = false;
            AppScreenshotCapture::reset(runtimeState.recordCapture);
        }
        else if (runtimeState.recordCapture.bFailed) {
            YA_CORE_ERROR("Automation frame recording failed at frame {}", tick);
            runtimeState.bRecordRequested = false;
            runtimeState.recordWritten    = automation.recordFrameCount;
            return false;
        }
        else {
            return true;
        }
    }

    if (runtimeState.recordWritten >= automation.recordFrameCount) {
        // The recording is finished. The probe's last captured frame is drained
        // here (it needs one frame of latency to be safe to read) and the voxel
        // document is written next to the frames it describes.
        WorldProbeRecorder::get().finishRecording();
        return false;
    }
    if (tick < automation.recordStartTick) {
        return true;
    }
    const uint64_t stride = automation.recordEveryTicks > 0 ? automation.recordEveryTicks : 1;
    if (tick - automation.recordStartTick < runtimeState.recordWritten * stride) {
        return true;
    }
    if (!tickContext.render) {
        return true;
    }

    // Snapshot the camera of THIS frame before the capture is requested: the
    // image belongs to this pose, and a sidecar written later would describe a
    // different one.
    {
        Scene* scene = app.getSceneServices().getActiveScene();
        if (scene != nullptr && scene->isValid()) {
            if (Entity* camera = findPrimaryCamera(*scene); camera != nullptr && camera->isValid()) {
                if (const auto* transform = camera->getComponent<TransformComponent>();
                    transform != nullptr && camera->hasComponent<CameraComponent>()) {
                    const auto* cameraComponent = camera->getComponent<CameraComponent>();
                    runtimeState.pendingCameraPosition = transform->getPosition();
                    runtimeState.pendingCameraRotation = transform->getRotation();
                    runtimeState.pendingCameraFov      = cameraComponent->_fov;
                    runtimeState.pendingCameraNear     = cameraComponent->_nearClip;
                    runtimeState.pendingCameraFar      = cameraComponent->_farClip;
                    runtimeState.pendingFrameIndex     = runtimeState.recordWritten;
                    runtimeState.bPendingFrameValid    = true;
                }
            }
        }
    }

    const std::filesystem::path directory(*automation.recordDirectory);
    // asset-type-waiver: 截图落盘的帧文件名（frames.jsonl 的 file 字段同名），不是类型判定
    const std::filesystem::path path = directory / std::format("frame_{:05d}.png", runtimeState.recordWritten);
    const bool                  requested =
        AppScreenshotCapture::request(tickContext.render,
                                      AppAutomation::buildOffscreenJobQueueService(app),
                                      tickContext.postprocessImage,
                                      tickContext.viewportImage,
                                      tickContext.presentationImage,
                                      runtimeState.recordCapture,
                                      path.generic_string(),
                                      EAutomationScreenshotTarget::Viewport);
    if (requested) {
        ++runtimeState.recordWritten;
        runtimeState.bRecordRequested = true;
        if (runtimeState.recordWritten == 1) {
            YA_CORE_INFO("Automation recording {} frames into {}",
                         automation.recordFrameCount,
                         directory.generic_string());
        }
    }
    return true;
}
bool handleScreenshotAutomation(App& app, const AppAutomationTickContext& tickContext, bool bStableTickReady)
{
    auto& runtimeState = getAutomationRuntimeState();

    const AppAutomationOptions& automation = app.getDesc().automation;
    if (!hasScreenshotAutomation(automation)) {
        return false;
    }

    runtimeState.bHadPresentationImage = tickContext.presentationImage != nullptr;
    runtimeState.bHadViewportImage     = tickContext.viewportImage != nullptr;

    AppScreenshotCapture::tryFinalize(tickContext.hostTick, tickContext.render, runtimeState.screenshot);
    if (runtimeState.bScreenshotRequested || isScreenshotTerminal(runtimeState)) {
        return !isScreenshotTerminal(runtimeState);
    }
    if (runtimeState.bCaptureFailed) {
        return false;
    }

    if (!bStableTickReady) {
        return true;
    }

    if (!tickContext.render) {
        return false;
    }

    std::string reason;
    runtimeState.bScreenshotRequested = AppScreenshotCapture::request(tickContext.render,
                                                                      AppAutomation::buildOffscreenJobQueueService(app),
                                                                      tickContext.postprocessImage,
                                                                      tickContext.viewportImage,
                                                                      tickContext.presentationImage,
                                                                      runtimeState.screenshot,
                                                                      *automation.screenshotPath,
                                                                      automation.screenshotTarget,
                                                                      &reason);
    if (runtimeState.bScreenshotRequested) {
        const uint64_t settleTicks = automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
        YA_CORE_INFO("Automation requested screenshot at frame {} after {} warmup frames and {} stable frames: {}",
                     tickContext.hostTick,
                     automation.screenshotWarmupTicks,
                     settleTicks,
                     *automation.screenshotPath);
    }
    else if (runtimeState.screenshot.bFailed && !reason.empty()) {
        YA_CORE_ERROR("Automation screenshot request refused: {}", reason);
    }

    return !isScreenshotTerminal(runtimeState);
}

bool handleRenderDocAutomation(const AppAutomationOptions& automation,
                               const AppAutomationTickContext& tickContext,
                               bool bStableTickReady)
{
    if (!tickContext.isRenderDocCapturePending ||
        !tickContext.isRenderDocCaptureTerminal ||
        !tickContext.requestRenderDocCapture) {
        return false;
    }

    if (!hasRenderDocAutomation(automation)) {
        return false;
    }

    if (tickContext.isRenderDocCapturePending()) {
        return true;
    }

    if (tickContext.isRenderDocCaptureTerminal()) {
        return false;
    }

    if (!bStableTickReady) {
        return true;
    }

    const bool bRequested = tickContext.requestRenderDocCapture();
    if (bRequested) {
        const uint64_t settleTicks = automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
        YA_CORE_INFO("Automation requested a single RenderDoc capture after {} warmup frames and {} stable frames",
                     automation.screenshotWarmupTicks,
                     settleTicks);
    }

    return tickContext.isRenderDocCapturePending();
}

bool hasPendingAutomationWork(const App& app, const AppAutomationTickContext* tickContext = nullptr)
{
    auto&                       runtimeState = getAutomationRuntimeState();
    const AppAutomationOptions& automation   = app.getDesc().automation;

    const bool bScreenshotPending = hasScreenshotAutomation(automation) && !isScreenshotTerminal(runtimeState);

    bool bRenderDocPending = false;
    if (hasRenderDocAutomation(automation)) {
        if (tickContext && tickContext->isRenderDocCaptureTerminal) {
            bRenderDocPending = !tickContext->isRenderDocCaptureTerminal();
        }
        else {
            bRenderDocPending = !app.getRenderServices().isRenderDocCaptureTerminal();
        }
    }

    return bScreenshotPending || bRenderDocPending;
}

bool hasTickAutomationConfig(const AppAutomationOptions& automation)
{
    return automation.exitAfterTick > 0 ||
           automation.renderResolution.has_value() ||
           automation.pipelineSwitch.has_value() ||
           hasScreenshotAutomation(automation) ||
           hasRenderDocAutomation(automation);
}

/// Apply this run's post-process overrides through the renderer's own seams.
///
/// The look is a settings value and the grading switch is the strategy's, so an
/// override is "read the settings, change the fields this run names, request
/// them back" plus one typed switch -- never a poke into the active pipeline's
/// post-process stage. The two questions stay apart: what the look is
/// (settings) and whether it applies (the switch).
void applyPostprocessAutomationOverrides(AppRenderServices& renderServices,
                                         const AppAutomationPostProcessOverrides& overrides)
{
    if (overrides.enabled.has_value()) {
        renderServices.setGradingEnabled(*overrides.enabled);
    }
    if (!overrides.bloomEnabled.has_value() && !overrides.toneMappingEnabled.has_value() &&
        !overrides.toneMappingCurve.has_value()) {
        return;
    }

    RenderPipelineSettings settings = renderServices.getRenderPipelineSettings();
    if (overrides.bloomEnabled.has_value()) {
        settings.postProcessing.bEnableBloom = *overrides.bloomEnabled;
    }
    if (overrides.toneMappingEnabled.has_value()) {
        settings.postProcessing.bEnableToneMapping = *overrides.toneMappingEnabled;
    }
    if (overrides.toneMappingCurve.has_value()) {
        settings.postProcessing.toneMappingCurve = *overrides.toneMappingCurve;
    }
    renderServices.setRenderPipelineSettings(settings);
}

ERenderPipelineKind toRuntimeRenderPipeline(EAutomationRenderPipeline pipeline)
{
    switch (pipeline) {
    case EAutomationRenderPipeline::Forward:
        return ERenderPipelineKind::Forward;
    case EAutomationRenderPipeline::Deferred:
        return ERenderPipelineKind::Deferred;
    }
    return ERenderPipelineKind::Deferred;
}

void applyScheduledSmokeActions(App& app, uint64_t hostTick)
{
    auto&                       runtimeState = getAutomationRuntimeState();
    const AppAutomationOptions& automation   = app.getDesc().automation;
    AppRenderServices&          renderServices = app.getRenderServices();
    if (!renderServices.hasRenderRuntime()) {
        return;
    }

    if (automation.pipelineSwitch &&
        !runtimeState.bPipelineSwitchApplied &&
        hostTick >= automation.pipelineSwitch->hostTick) {
        renderServices.setPendingRenderPipelineKind(
            toRuntimeRenderPipeline(automation.pipelineSwitch->target));
        runtimeState.bPipelineSwitchApplied = true;
        YA_CORE_INFO("Automation queued render pipeline switch to {} at frame {}",
                     automation.pipelineSwitch->target == EAutomationRenderPipeline::Forward ? "Forward" : "Deferred",
                     hostTick);
    }

    if (automation.renderResolution &&
        !runtimeState.bRenderResolutionApplied &&
        hostTick >= automation.renderResolution->hostTick) {
        // Opts into ExplicitStretch: the window keeps its size and the
        // presentation pass stretches the new resolution onto it. Hits are
        // mapped back in App::dispatchUIInputEvent.
        // The View that fills the host viewport declares this resolution and the
        // device extent follows that declaration, so nothing is pushed at the
        // device from here; an editor's authoring viewport is sized by its panel.
        renderServices.setRenderResolution(Extent2D{
            .width  = automation.renderResolution->width,
            .height = automation.renderResolution->height,
        });

        runtimeState.bRenderResolutionApplied = true;
        YA_CORE_INFO("Automation queued render resolution change to {}x{} at frame {}",
                     automation.renderResolution->width,
                     automation.renderResolution->height,
                     hostTick);
    }
}
} // namespace

bool AppAutomation::isTickAutomationEnabled(const App& app)
{
    return hasTickAutomationConfig(app.getDesc().automation);
}

void AppAutomation::notePresentedUiFrame(App& app)
{
    auto& runtimeState = getAutomationRuntimeState();
    ++runtimeState.presentedUiFrames;
    runtimeState.lastPresentedUiTick = app.getHostTick();
}

bool AppAutomation::reportCaptureOutcome(App& app)
{
    auto&                       runtimeState = getAutomationRuntimeState();
    const AppAutomationOptions& automation   = app.getDesc().automation;

    const char* targetName = automation.screenshotTarget == EAutomationScreenshotTarget::Viewport
                                 ? "viewport"
                                 : "presentation";

    if (runtimeState.bCaptureFailed) {
        YA_CORE_ERROR("Screenshot was requested but never taken: {}", runtimeState.captureFailureDetail);
        return false;
    }

    if (!hasScreenshotAutomation(automation)) {
        return true;
    }

    if (!isScreenshotTerminal(runtimeState) || !runtimeState.screenshot.bCompleted) {
        YA_CORE_ERROR("Screenshot was requested but never taken: target={} requestedFrame={} "
                      "warmupFrames={} settleFrames={} hostTick={} completed={} failed={} "
                      "chromeFrames={} lastChromeTick={} presentationImageLastSeen={} "
                      "viewportImageLastSeen={} focusable={} path={}",
                      targetName,
                      automation.screenshotTick,
                      automation.screenshotWarmupTicks,
                      automation.screenshotSettleTicks,
                      app.getHostTick(),
                      runtimeState.screenshot.bCompleted,
                      runtimeState.screenshot.bFailed,
                      runtimeState.presentedUiFrames,
                      runtimeState.lastPresentedUiTick,
                      runtimeState.bHadPresentationImage,
                      runtimeState.bHadViewportImage,
                      !automation.bNoFocus,
                      automation.screenshotPath.value_or(""));
        return false;
    }
    return true;
}

bool AppAutomation::shouldDeferQuit(const App& app)
{
    auto& runtimeState = getAutomationRuntimeState();
    if (!hasPendingAutomationWork(app)) {
        return false;
    }

    if (!runtimeState.bQuitDeferred) {
        YA_CORE_INFO("Deferring quit until automation work finishes");
        runtimeState.bQuitDeferred = true;
    }
    return true;
}


namespace
{
std::string joinAutomationKeys(const std::vector<std::string>& keys)
{
    std::string text;
    for (const std::string& key : keys) {
        if (!text.empty()) {
            text += ", ";
        }
        text += key;
    }
    return text;
}

/// Walks the reflected document and names every engaged field, so the report
/// cannot drift from the schema the reader consumes.
void collectEngagedKeys(const Class* cls, const void* obj, const std::string& prefix, std::vector<std::string>& keys)
{
    if (cls == nullptr || obj == nullptr) {
        return;
    }

    cls->visitOwnProperties([&](const std::string& name, const Property& prop) {
        auto* optionalAccessor = reflection::PropertyAccessor::optionalOf(prop);
        if (optionalAccessor == nullptr) {
            return;
        }

        const void* fieldPtr = prop.getAddress(obj);
        if (fieldPtr == nullptr || !optionalAccessor->hasValue(fieldPtr)) {
            return;
        }

        const std::string key      = prefix + name;
        const void*       innerPtr = optionalAccessor->valuePtr(fieldPtr);
        if (const Class* nested = ClassRegistry::instance().getClass(optionalAccessor->valueTypeIndex())) {
            collectEngagedKeys(nested, innerPtr, key + ".", keys);
            return;
        }
        keys.push_back(key);
    });
}

/// A document whose keys do not match the reader looks exactly like an override
/// that had no visible effect. Say what was taken and stay quiet when no config
/// was passed, so a normal run keeps its silence.
void reportAutomationOverrides(const FAutomationConfigDocument& document, bool bExplicitConfig)
{
    std::vector<std::string> taken;
    collectEngagedKeys(ClassRegistry::instance().getClass(ya::type_index_v<FAutomationConfigDocument>), &document, {}, taken);
    if (!taken.empty()) {
        YA_CORE_INFO("automation overrides taken: {}", joinAutomationKeys(taken));
        return;
    }
    if (bExplicitConfig) {
        YA_CORE_INFO("automation overrides: none taken (document loaded, no recognised key)");
        return;
    }
    YA_CORE_DEBUG("automation overrides: none taken");
}

void applyAutomationConfigDocument(AppDesc& appDesc, bool bExplicitConfig)
{
    auto&                          configManager  = ConfigManager::get();
    const ConfigManager::Document* configDocument = configManager.findDocument(AUTOMATION_CONFIG_DOC_NAME);
    if (configDocument == nullptr) {
        if (bExplicitConfig) {
            YA_CORE_INFO("automation overrides: none taken (no automation document loaded)");
        }
        return;
    }
    if (!configDocument->root.is_object()) {
        return;
    }
    if (configDocument->root.contains("automation")) {
        YA_CORE_WARN("automation config: an 'automation' object sits at the root, but the document is already "
                     "named automation -- override keys belong at the top level");
    }

    FAutomationConfigDocument document;
    ReflectionSerializer::deserializeByRuntimeReflection(document, configDocument->root, "AutomationConfigDocument");

    if (document.profile) {
        applyProfileOverrides(appDesc, *document.profile);
    }
    if (document.screenshot) {
        applyScreenshotOverrides(appDesc, *document.screenshot);
    }
    if (document.smoke) {
        applySmokeOverrides(appDesc, *document.smoke);
    }
    if (document.shadow) {
        appDesc.automation.shadow = *document.shadow;
        sanitizeShadowOverrides(appDesc.automation.shadow);
    }

    reportAutomationOverrides(document, bExplicitConfig);
}
} // namespace

void AppAutomation::loadConfig(AppDesc& appDesc)
{
    const std::string automationConfigPath = appDesc.automation.configPath && !appDesc.automation.configPath->empty()
                                               ? *appDesc.automation.configPath
                                               : AUTOMATION_CONFIG_PATH;

    auto& configManager = ConfigManager::get();
    configManager.openDocument(
        AUTOMATION_CONFIG_DOC_NAME,
        automationConfigPath,
        Config::OpenDocumentOptions{
            .bPersistIfMissing = true,
            .bReadOnly         = false,
        });
}

void AppAutomation::applyStartupOverrides(AppDesc& appDesc)
{
    getAutomationRuntimeState() = {};
    applyAutomationConfigDocument(appDesc,
                                  appDesc.automation.configPath.has_value() && !appDesc.automation.configPath->empty());
    if (appDesc.automation.renderDocCapture) {
        appDesc.bEnableRenderDoc = true;
    }
}


void AppAutomation::applyLogOverrides(const AppDesc& appDesc)
{
    const auto& automation = appDesc.automation;
    if (automation.logLevel) {
        Logger::core().config.setLogLevel(*automation.logLevel);
        Logger::app().config.setLogLevel(*automation.logLevel);
    }
    if (automation.logDetailLevel) {
        Logger::core().config.setLogDetailLevel(*automation.logDetailLevel);
        Logger::app().config.setLogDetailLevel(*automation.logDetailLevel);
    }

    if (automation.logLevel || automation.logDetailLevel) {
        const auto effectiveLogLevel = automation.logLevel.value_or(Logger::core().config.logLevel);
        const auto effectiveLogDetailLevel = automation.logDetailLevel.value_or(Logger::core().config.logDetailLevel);
        YA_CORE_INFO("Automation log overrides applied: level={}, detailLevel={}",
                     logcc::LogLevel::toString(effectiveLogLevel),
                     logcc::LogLevel::toString(effectiveLogDetailLevel));
    }

    render_graph_trace::setEnabled(automation.bRenderGraphTrace);
    if (automation.bRenderGraphTrace) {
        YA_CORE_INFO("Render graph trace enabled: registry sync events and graph dumps are logged with [RGTrace]");
    }
}

void AppAutomation::applyRuntimeOverrides(App& app)
{
    AppRenderServices& renderServices = app.getRenderServices();
    const auto&        automation     = app.getDesc().automation;
    shadow_settings::applyAutomationOverrides(automation.shadow, renderServices.getShadowSettings());

    if (!renderServices.hasRenderRuntime()) {
        return;
    }

    // One typed seam for the whole override: the settings value carries the
    // look and the strategy switches carry the rest. Which strategy is active is
    // the strategy's own answer (kind), so this no longer asks the coordinator
    // for a concrete pipeline object and pokes its members.
    if (automation.deferred.ssaoEnabled.has_value() || automation.deferred.antiAliasing.has_value() ||
        automation.postprocess.enabled.has_value() ||
        automation.postprocess.bloomEnabled.has_value() || automation.postprocess.toneMappingEnabled.has_value() ||
        automation.postprocess.toneMappingCurve.has_value()) {
        if (automation.deferred.ssaoEnabled.has_value() || automation.deferred.antiAliasing.has_value()) {
            RenderPipelineSettings settings = renderServices.getRenderPipelineSettings();
            if (automation.deferred.ssaoEnabled.has_value()) {
                settings.bSSAOEnabled = *automation.deferred.ssaoEnabled;
            }
            if (automation.deferred.antiAliasing.has_value()) {
                settings.antiAliasing = *automation.deferred.antiAliasing;
            }
            renderServices.setRenderPipelineSettings(settings);
        }
        applyPostprocessAutomationOverrides(renderServices, automation.postprocess);
    }
}

bool AppAutomation::appendPresentationCapture(uint64_t hostTick,
                                              RenderGraph&    graph,
                                              RGTextureHandle presentationOutput,
                                              Extent2D        presentationExtent,
                                              uint32_t        presentationImageIndex)
{
    auto& runtimeState = getAutomationRuntimeState();
    if (AppScreenshotCapture::appendPresentationCapture(
            hostTick, runtimeState.screenshot, graph, presentationOutput, presentationExtent, presentationImageIndex)) {
        return true;
    }
    if (!runtimeState.bRecordRequested) {
        return false;
    }
    return AppScreenshotCapture::appendPresentationCapture(
        hostTick, runtimeState.recordCapture, graph, presentationOutput, presentationExtent, presentationImageIndex);
}

OffscreenJobQueueService AppAutomation::buildOffscreenJobQueueService(App& app)
{
    OffscreenJobQueueService queueService{};
    queueService.enqueue = [&app](const std::shared_ptr<OffscreenJobState>& job, std::function<void(CommandBuffer*)> task)
    {
        app.getTaskManager().enqueueOffscreenTask(job, std::move(task));
    };
    return queueService;
}

/// Applies the recorded-frame camera pose BEFORE the frame is rendered.
///
/// The automation tick report runs after render, so a pose written there is a
/// frame late and, worse, the capture pacing decides which pose an image gets.
/// Keying the pose on the RECORDED frame index here makes frame N mean one
/// pose, whatever the pacing was.
void AppAutomation::applyCameraPose(App& app)
{
    // Before the frame is recorded, not after: the probe is a dispatch inside
    // this frame's render graph, so its arming has to exist by the time the
    // graph is built. This runs whether or not the run has a sequence.
    armWorldProbeFrame(app);

    const AppAutomationOptions& automation = app.getDesc().automation;
    if (!automation.sequencePath.has_value()) {
        return;
    }

    auto& state = getAutomationRuntimeState();
    if (!state.bSequenceLoaded) {
        std::string error;
        if (!loadSequence(*automation.sequencePath, state.sequence, error)) {
            YA_CORE_ERROR("automation sequence: {}", error);
            state.bSequenceLoaded = true;
            return;
        }
        state.bSequenceLoaded = true;
        YA_CORE_INFO("automation sequence: {} tracks, duration {}, loop {}",
                     state.sequence.tracks.size(),
                     state.sequence.duration,
                     state.sequence.bLoop);
    }

    Scene* scene = app.getSceneServices().getActiveScene();
    if (!scene || !scene->isValid()) {
        return;
    }

    // The recorded frame index is the sequence time: frame 0 of a recording is
    // frame 0 of the sequence, whatever the tick pacing turned out to be.
    applySequence(*scene, state.sequence, state.recordWritten);
}
void AppAutomation::onTickCompleted(App& app, const AppAutomationTickContext& tickContext)
{
    YA_PROFILE_FUNCTION()

    {
        YA_PROFILE_SCOPE("Automation/SmokeActions");
        applyScheduledSmokeActions(app, tickContext.hostTick);
    }

    auto&      runtimeState       = getAutomationRuntimeState();
    bool       bStableTickReady   = false;
    bool       bScreenshotPending = false;
    bool       bRenderDocPending  = false;
    bool       bRecordPending     = false;

    {
        YA_PROFILE_SCOPE("Automation/Stability");
        bStableTickReady = isAutomationStableTickReady(app);
    }
    {
        YA_PROFILE_SCOPE("Automation/Screenshot");
        bScreenshotPending = handleScreenshotAutomation(app, tickContext, bStableTickReady);
    }
    {
        YA_PROFILE_SCOPE("Automation/RenderDoc");
        bRenderDocPending = handleRenderDocAutomation(app.getDesc().automation, tickContext, bStableTickReady);
    }
    {
        YA_PROFILE_SCOPE("Automation/Record");
        bRecordPending = handleRecordAutomation(app, tickContext);
    }
    const bool bAutomationPending = bScreenshotPending || bRenderDocPending || bRecordPending;

    if (runtimeState.bQuitDeferred && !bAutomationPending) {
        runtimeState.bQuitDeferred = false;
        YA_CORE_INFO("Continuing deferred shutdown after automation work finished");
        app.requestQuit();
        return;
    }

    if (bAutomationPending || !shouldRequestQuitAfterTick(app)) {
        return;
    }

    YA_CORE_INFO("Automation requested graceful shutdown after frame {}", app.getDesc().automation.exitAfterTick);
    app.requestQuit();
}

} // namespace ya
