#include "GameRuntime/Lifecycle/AppAutomation.h"

#include "App/Control/AutomationRun.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Terrain/TerrainProcessor.h"
#include "GameRuntime/App.h"
#include "GameRuntime/AppRenderServices.h"
#include "Render3D/Shadow/Common/ShadowSettingsConfig.h"
#include "GameRuntime/Automation/AppScreenshotCapture.h"

#include "Core/Config/ConfigManager.h"
#include "Graph/RenderGraphResourceRegistry.h"
#include "Render3D/Common/ShadowSettings.h"

#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"

#include "ECS/Component/3D/EnvironmentLightingComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Component/Mesh/SkinnedMeshRendererComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"

#include "Scene/Core/Scene.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace ya
{
namespace
{
struct AppAutomationRuntimeState
{
    AppScreenshotCaptureState screenshot;
    const Scene*              stableScene          = nullptr;
    uint64_t                  warmupTicks         = 0;
    uint64_t                  stableTicks         = 0;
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

void loadSmokeLogAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME)) {
        return;
    }

    if (!appDesc.automation.logLevel.has_value()) {
        if (std::string logLevelText;
            configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "smoke.log.level", logLevelText) && !logLevelText.empty()) {
            logcc::LogLevel::T parsedLogLevel = logcc::LogLevel::Info;
            if (tryParseLogLevel(logLevelText, parsedLogLevel)) {
                appDesc.automation.logLevel = parsedLogLevel;
            }
            else {
                YA_CORE_WARN("Ignoring invalid automation smoke log level override: {}", logLevelText);
            }
        }
    }

    if (!appDesc.automation.logDetailLevel.has_value()) {
        if (std::string logDetailLevelText;
            configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "smoke.log.detailLevel", logDetailLevelText) && !logDetailLevelText.empty()) {
            logcc::LogLevel::T parsedLogDetailLevel = logcc::LogLevel::Warn;
            if (tryParseLogLevel(logDetailLevelText, parsedLogDetailLevel)) {
                appDesc.automation.logDetailLevel = parsedLogDetailLevel;
            }
            else {
                YA_CORE_WARN("Ignoring invalid automation smoke log detail level override: {}", logDetailLevelText);
            }
        }
    }
}

void loadScreenshotAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME) || appDesc.automation.bScreenshotTargetOverridden) {
        return;
    }

    if (std::string screenshotTargetText;
        configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "screenshot.target", screenshotTargetText)) {
        EAutomationScreenshotTarget screenshotTarget = EAutomationScreenshotTarget::Viewport;
        if (tryParseScreenshotTargetValue(screenshotTargetText, screenshotTarget)) {
            appDesc.automation.screenshotTarget = screenshotTarget;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation screenshot target override: {}", screenshotTargetText);
        }
    }

    configManager.tryGet<uint64_t>(AUTOMATION_CONFIG_DOC_NAME, "screenshot.frame", appDesc.automation.screenshotTick);
}

void loadRenderDocAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME)) {
        return;
    }

    if (!appDesc.automation.bRenderDocCaptureOverridden) {
        if (bool bRenderDocCapture = false;
            configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "profile.gpu.renderdoc", bRenderDocCapture)) {
            appDesc.automation.renderDocCapture = bRenderDocCapture;
        }
    }

    if (!appDesc.bRenderDocOutputOverridden) {
        if (std::string renderDocOutputPath;
            configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "profile.gpu.outputDir", renderDocOutputPath) && !renderDocOutputPath.empty()) {
            appDesc.renderDocCaptureOutputDir = std::move(renderDocOutputPath);
        }
    }
}

void loadRenderResolutionAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME)) {
        return;
    }

    uint32_t width  = 0;
    uint32_t height = 0;
    const bool bHasWidth  = configManager.tryGet<uint32_t>(AUTOMATION_CONFIG_DOC_NAME, "smoke.renderResolution.width", width);
    const bool bHasHeight = configManager.tryGet<uint32_t>(AUTOMATION_CONFIG_DOC_NAME, "smoke.renderResolution.height", height);
    if (!bHasWidth && !bHasHeight) {
        return;
    }

    if (width == 0 || height == 0) {
        YA_CORE_WARN("Ignoring invalid automation render resolution override: {}x{}", width, height);
        return;
    }

    AppAutomationRenderResolution resolution{
        .width  = width,
        .height = height,
    };
    configManager.tryGet<uint64_t>(AUTOMATION_CONFIG_DOC_NAME, "smoke.renderResolution.frame", resolution.hostTick);
    appDesc.automation.renderResolution = resolution;
}

void loadPipelineSwitchAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME)) {
        return;
    }

    std::string pipelineText;
    if (!configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "smoke.renderPipeline.target", pipelineText) ||
        pipelineText.empty()) {
        return;
    }

    EAutomationRenderPipeline target = EAutomationRenderPipeline::Deferred;
    if (!tryParseAutomationRenderPipeline(pipelineText, target)) {
        YA_CORE_WARN("Ignoring invalid automation render pipeline override: {}", pipelineText);
        return;
    }

    AppAutomationPipelineSwitch pipelineSwitch{
        .target = target,
    };
    configManager.tryGet<uint64_t>(AUTOMATION_CONFIG_DOC_NAME, "smoke.renderPipeline.frame", pipelineSwitch.hostTick);
    appDesc.automation.pipelineSwitch = pipelineSwitch;
}

void loadPostprocessAutomationOverrides(AppDesc& appDesc)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument(AUTOMATION_CONFIG_DOC_NAME)) {
        return;
    }

    if (bool ssaoEnabled = false;
        configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "smoke.deferred.ssao.enabled", ssaoEnabled)) {
        appDesc.automation.deferred.ssaoEnabled = ssaoEnabled;
    }
    // One mode, named once. The bool it replaced is still accepted so an older
    // capture script keeps producing the frame it asked for; the mode wins when
    // both are present.
    std::string antiAliasingName;
    if (configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "smoke.antialiasing", antiAliasingName))
    {
        EAntiAliasing mode = EAntiAliasing::Off;
        if (tryParseAntiAliasing(antiAliasingName, mode))
        {
            appDesc.automation.deferred.antiAliasing = mode;
        }
        else
        {
            YA_CORE_ERROR("[AA] unknown smoke.antialiasing value '{}'; the capture runs Off", antiAliasingName);
            appDesc.automation.deferred.antiAliasing = EAntiAliasing::Off;
        }
    }
    else if (bool taaEnabled = false;
             configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "smoke.deferred.taa.enabled", taaEnabled))
    {
        appDesc.automation.deferred.antiAliasing = taaEnabled ? EAntiAliasing::TAA : EAntiAliasing::Off;
    }
    if (bool postprocessEnabled = false;
        configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "smoke.postprocess.enabled", postprocessEnabled)) {
        appDesc.automation.postprocess.enabled = postprocessEnabled;
    }
    if (bool bloomEnabled = false;
        configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "smoke.postprocess.bloom.enabled", bloomEnabled)) {
        appDesc.automation.postprocess.bloomEnabled = bloomEnabled;
    }
    if (bool toneMappingEnabled = false;
        configManager.tryGet<bool>(AUTOMATION_CONFIG_DOC_NAME, "smoke.postprocess.toneMapping.enabled", toneMappingEnabled)) {
        appDesc.automation.postprocess.toneMappingEnabled = toneMappingEnabled;
    }

    if (std::string curveText;
        configManager.tryGet<std::string>(AUTOMATION_CONFIG_DOC_NAME, "smoke.postprocess.toneMapping.curve", curveText) && !curveText.empty()) {
        PostProcessingState::EToneMappingCurve curve = PostProcessingState::EToneMappingCurve::ACES;
        if (tryParseAutomationToneMappingCurve(curveText, curve)) {
            appDesc.automation.postprocess.toneMappingCurve = curve;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation tone mapping curve override: {}", curveText);
        }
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
    return runtimeState.screenshot.bCompleted || runtimeState.screenshot.bFailed;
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

bool isSceneStableForAutomation(const Scene& scene)
{
    return !hasLoadingSkybox(scene) &&
           !hasLoadingEnvironmentLighting(scene) &&
           !hasPendingMeshResolve(scene) &&
           !hasPendingTerrainResolve(scene);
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
    if (automation.screenshotTick > 0 && app.getHostTick() < automation.screenshotTick) {
        runtimeState.stableTicks = 0;
        return false;
    }

    if (automation.screenshotTick == 0) {
        ++runtimeState.warmupTicks;
        if (runtimeState.warmupTicks <= automation.screenshotWarmupTicks) {
            return false;
        }
    }

    if (!isSceneStableForAutomation(*activeScene)) {
        runtimeState.stableTicks = 0;
        return false;
    }

    ++runtimeState.stableTicks;
    const uint64_t settleTicks = automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
    return runtimeState.stableTicks >= settleTicks;
}

bool handleScreenshotAutomation(App& app, const AppAutomationTickContext& tickContext, bool bStableTickReady)
{
    auto& runtimeState = getAutomationRuntimeState();

    const AppAutomationOptions& automation = app.getDesc().automation;
    if (!hasScreenshotAutomation(automation)) {
        return false;
    }

    AppScreenshotCapture::tryFinalize(tickContext.hostTick, runtimeState.screenshot);
    if (runtimeState.bScreenshotRequested || isScreenshotTerminal(runtimeState)) {
        return !isScreenshotTerminal(runtimeState);
    }

    if (!bStableTickReady) {
        return true;
    }

    if (!tickContext.render) {
        return false;
    }

    runtimeState.bScreenshotRequested = AppScreenshotCapture::request(tickContext.render,
                                                                      AppAutomation::buildOffscreenJobQueueService(app),
                                                                      tickContext.postprocessImage,
                                                                      tickContext.viewportImage,
                                                                      tickContext.presentationImage,
                                                                      runtimeState.screenshot,
                                                                      *automation.screenshotPath,
                                                                      automation.screenshotTarget);
    if (runtimeState.bScreenshotRequested) {
        const uint64_t settleTicks = automation.screenshotSettleTicks > 0 ? automation.screenshotSettleTicks : 1;
        YA_CORE_INFO("Automation requested screenshot at frame {} after {} warmup frames and {} stable frames: {}",
                     tickContext.hostTick,
                     automation.screenshotWarmupTicks,
                     settleTicks,
                     *automation.screenshotPath);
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
    auto*                       device = app.getRenderServices().getRenderRuntime();
    if (!device) {
        return;
    }

    if (automation.pipelineSwitch &&
        !runtimeState.bPipelineSwitchApplied &&
        hostTick >= automation.pipelineSwitch->hostTick) {
        device->setPendingRenderPipeline(toRuntimeRenderPipeline(automation.pipelineSwitch->target));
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
        app.getRenderServices().setRenderResolution(Extent2D{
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


/// Every shadow key the loader below understands, so a typo can be named instead
/// of silently doing nothing.
constexpr std::array<const char*, 14> kKnownShadowKeys = {
    "shadow.quality",
    "shadow.resolution",
    "shadow.directionalEnabled",
    "shadow.pointLightEnabled",
    "shadow.pointLightUseIndirect",
    "shadow.pointLightIndirectCullEnabled",
    "shadow.maxPointLightShadows",
    "shadow.filter",
    "shadow.bias",
    "shadow.normalBias",
    "shadow.directionalDistance",
    "shadow.directionalCascades",
    "shadow.directionalCascadeSplitRatios",
    "shadow.directionalDepthRangeMultiplier",
};

std::string describeShadowOverrides(const AppAutomationShadowOverrides& overrides)
{
    std::string text;
    const auto  add = [&text](std::string_view name, std::string value) {
        if (!text.empty()) {
            text += ", ";
        }
        text += name;
        text += '=';
        text += std::move(value);
    };
    const auto addBool = [&add](std::string_view name, const std::optional<bool>& value) {
        if (value) {
            add(name, *value ? "true" : "false");
        }
    };
    const auto addNumber = [&add](std::string_view name, const auto& value) {
        if (value) {
            add(name, std::to_string(*value));
        }
    };

    addNumber("quality", overrides.quality);
    addNumber("resolution", overrides.resolution);
    addBool("directionalEnabled", overrides.directionalEnabled);
    addBool("pointLightEnabled", overrides.pointLightEnabled);
    addBool("pointLightUseIndirect", overrides.pointLightUseIndirect);
    addBool("pointLightIndirectCullEnabled", overrides.pointLightIndirectCullEnabled);
    addNumber("maxPointLightShadows", overrides.maxPointLightShadows);
    addNumber("filter", overrides.filter);
    addNumber("bias", overrides.bias);
    addNumber("normalBias", overrides.normalBias);
    addNumber("directionalDistance", overrides.directionalDistance);
    addNumber("directionalCascades", overrides.directionalCascades);
    addNumber("directionalDepthRangeMultiplier", overrides.directionalDepthRangeMultiplier);
    if (overrides.directionalCascadeSplitRatios) {
        add("directionalCascadeSplitRatios", std::to_string(overrides.directionalCascadeSplitRatios->size()) + " values");
    }
    return text;
}

/// Host-side loader: reads the automation config document's shadow overrides
/// (ConfigManager is a Host-owned store; Render3D consumes only the resulting
/// AppAutomationShadowOverrides through its injected host services).
void loadAutomationShadowOverridesFromConfig(AppAutomationShadowOverrides& overrides, bool bExplicitConfig)
{
    auto& configManager = ConfigManager::get();
    if (!configManager.hasDocument("automation")) {
        return;
    }

    if (std::string qualityText; configManager.tryGet<std::string>("automation", "shadow.quality", qualityText)) {
        EShadowQuality::T quality = EShadowQuality::Medium;
        if (shadow_parse::tryParseShadowQualityValue(qualityText, quality)) {
            overrides.quality = quality;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation shadow quality override: {}", qualityText);
        }
    }
    else if (uint32_t qualityValue = 0; configManager.tryGet<uint32_t>("automation", "shadow.quality", qualityValue)) {
        if (qualityValue <= static_cast<uint32_t>(EShadowQuality::Ultra)) {
            overrides.quality = static_cast<EShadowQuality::T>(qualityValue);
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation shadow quality override value: {}", qualityValue);
        }
    }

    if (bool directionalEnabled = false; configManager.tryGet<bool>("automation", "shadow.directionalEnabled", directionalEnabled)) {
        overrides.directionalEnabled = directionalEnabled;
    }
    if (uint32_t resolution = 0; configManager.tryGet<uint32_t>("automation", "shadow.resolution", resolution)) {
        overrides.resolution = std::clamp(resolution, 128u, 8192u);
    }
    if (bool pointLightEnabled = false; configManager.tryGet<bool>("automation", "shadow.pointLightEnabled", pointLightEnabled)) {
        overrides.pointLightEnabled = pointLightEnabled;
    }
    if (bool pointLightUseIndirect = false; configManager.tryGet<bool>("automation", "shadow.pointLightUseIndirect", pointLightUseIndirect)) {
        overrides.pointLightUseIndirect = pointLightUseIndirect;
    }
    if (bool pointLightIndirectCullEnabled = false; configManager.tryGet<bool>("automation", "shadow.pointLightIndirectCullEnabled", pointLightIndirectCullEnabled)) {
        overrides.pointLightIndirectCullEnabled = pointLightIndirectCullEnabled;
    }
    if (uint32_t maxPointLightShadows = 0; configManager.tryGet<uint32_t>("automation", "shadow.maxPointLightShadows", maxPointLightShadows)) {
        overrides.maxPointLightShadows = std::min(maxPointLightShadows, static_cast<uint32_t>(MAX_POINT_LIGHTS));
    }

    if (std::string filterText; configManager.tryGet<std::string>("automation", "shadow.filter", filterText)) {
        EShadowFilter::T filter = EShadowFilter::Hard;
        if (shadow_parse::tryParseShadowFilterValue(filterText, filter)) {
            overrides.filter = filter;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation shadow filter override: {}", filterText);
        }
    }
    else if (uint32_t filterValue = 0; configManager.tryGet<uint32_t>("automation", "shadow.filter", filterValue)) {
        if (filterValue <= static_cast<uint32_t>(EShadowFilter::PCF_High)) {
            overrides.filter = static_cast<EShadowFilter::T>(filterValue);
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation shadow filter override value: {}", filterValue);
        }
    }

    if (float bias = 0.0f; configManager.tryGet<float>("automation", "shadow.bias", bias)) {
        overrides.bias = bias;
    }
    if (float normalBias = 0.0f; configManager.tryGet<float>("automation", "shadow.normalBias", normalBias)) {
        overrides.normalBias = normalBias;
    }
    if (float directionalDistance = 0.0f; configManager.tryGet<float>("automation", "shadow.directionalDistance", directionalDistance)) {
        overrides.directionalDistance = directionalDistance;
    }
    if (uint32_t directionalCascades = 0; configManager.tryGet<uint32_t>("automation", "shadow.directionalCascades", directionalCascades)) {
        overrides.directionalCascades = std::clamp(directionalCascades, 1u, static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));
    }
    if (std::array<float, MAX_DIRECTIONAL_CASCADES - 1> splitRatios{};
        configManager.tryGet("automation", "shadow.directionalCascadeSplitRatios", splitRatios)) {
        overrides.directionalCascadeSplitRatios = splitRatios;
    }
    if (float depthRangeMultiplier = 0.0f; configManager.tryGet<float>("automation", "shadow.directionalDepthRangeMultiplier", depthRangeMultiplier)) {
        overrides.directionalDepthRangeMultiplier = std::max(depthRangeMultiplier, 1.0f);
    }

    // A document whose keys do not match looks exactly like an override that
    // had no visible effect: say what was taken, and name what was not. Nothing
    // is said when no config was passed, so a normal run keeps its silence.
    const std::string applied = describeShadowOverrides(overrides);
    if (!applied.empty()) {
        YA_CORE_INFO("automation shadow overrides: {}", applied);
        return;
    }
    if (!bExplicitConfig) {
        YA_CORE_DEBUG("automation shadow overrides: none taken");
        return;
    }
    const ConfigManager::Document* document = configManager.findDocument("automation");
    if (document == nullptr || !document->root.is_object()) {
        YA_CORE_INFO("automation shadow overrides: none taken (no automation document loaded)");
        return;
    }
    if (document->root.contains("automation")) {
        YA_CORE_WARN("automation config: an 'automation' object sits at the root, but the document is already "
                     "named automation -- shadow keys belong at the top level");
    }
    if (const auto shadowIt = document->root.find("shadow");
        shadowIt != document->root.end() && shadowIt->is_object()) {
        for (const auto& entry : shadowIt->items()) {
            const std::string key = "shadow." + entry.key();
            if (std::find(kKnownShadowKeys.begin(), kKnownShadowKeys.end(), key) == kKnownShadowKeys.end()) {
                YA_CORE_WARN("automation shadow override '{}' is not a known key; it is ignored", key);
            }
        }
    }
    YA_CORE_INFO("automation shadow overrides: none taken (document loaded, no recognised shadow key)");
}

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
    loadScreenshotAutomationOverrides(appDesc);
    loadRenderDocAutomationOverrides(appDesc);
    loadSmokeLogAutomationOverrides(appDesc);
    loadRenderResolutionAutomationOverrides(appDesc);
    loadPipelineSwitchAutomationOverrides(appDesc);
    loadPostprocessAutomationOverrides(appDesc);
    loadAutomationShadowOverridesFromConfig(appDesc.automation.shadow,
                                           appDesc.automation.configPath.has_value()
                                               && !appDesc.automation.configPath->empty());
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
                                              Extent2D        presentationExtent)
{
    auto& runtimeState = getAutomationRuntimeState();
    return AppScreenshotCapture::appendPresentationCapture(
        hostTick,
        runtimeState.screenshot,
        graph,
        presentationOutput,
        presentationExtent);
}

OffscreenJobQueueService AppAutomation::buildOffscreenJobQueueService(App& app)
{
    OffscreenJobQueueService queueService{};
    queueService.enqueue = [&app](const std::shared_ptr<OffscreenJobState>& job, std::function<void(ICommandBuffer*)> task)
    {
        app.getTaskManager().enqueueOffscreenTask(job, std::move(task));
    };
    return queueService;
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
    const bool bAutomationPending = bScreenshotPending || bRenderDocPending;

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
