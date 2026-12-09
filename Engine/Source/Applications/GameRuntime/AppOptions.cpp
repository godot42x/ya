#include "GameRuntime/AppOptions.h"

#include "Core/Log.h"
#include "RHI/Render.h"
#include "Render3D/Profile/RenderProfile.h"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace ya
{

namespace
{

std::string lowerCopy(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return value;
}

/// The one place `--pipeline` names a pipeline. An unknown name is a command-line error for the same
/// reason `--render-api`'s is: a run that quietly ran a different pipeline would answer a question
/// nobody asked.
ERenderPipelineKind parseRenderPipeline(const std::string& text)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "deferred") {
        return ERenderPipelineKind::Deferred;
    }
    if (normalized == "forward") {
        return ERenderPipelineKind::Forward;
    }
    throw std::runtime_error("--pipeline: '" + text + "' is not a pipeline; expected deferred or forward");
}

/// The one place `--render-api` names a backend. An unknown name is a command-line error, so it
/// throws rather than leaving the default in place: a run that silently fell back to Vulkan would
/// answer a question nobody asked.
ERenderAPI::T parseRenderAPI(const std::string& text)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "vulkan") {
        return ERenderAPI::Vulkan;
    }
    if (normalized == "opengl" || normalized == "gl") {
        return ERenderAPI::OpenGL;
    }
    throw std::runtime_error("--render-api: '" + text + "' is not a backend; expected vulkan or opengl");
}

void applyBenchmarkConfig(AppDesc& desc, const std::string& configPath)
{
    BenchmarkConfig config;
    std::string     error;
    if (!loadBenchmarkConfig(configPath, config, error)) {
        YA_CORE_ERROR("Benchmark: {}", error);
        throw std::runtime_error("invalid --benchmark config: " + error);
    }
    if (std::string outputDir; desc.params.tryGet<std::string>("benchmark-output", outputDir) && !outputDir.empty()) {
        config.common.outputDir = std::move(outputDir);
    }

    // The config defines the run; only an explicit command-line scene or CPU
    // trace switch overrides it.
    desc.width  = static_cast<int>(config.common.width);
    desc.height = static_cast<int>(config.common.height);
    if (config.scene && !desc.params.hasExplicit("scene")) {
        desc.automation.scenePath = *config.scene;
    }
    if (!desc.params.hasExplicit("cpu-profile")) {
        desc.profiling.bCpuProfileEnabled    = config.bCpuTrace;
        desc.profiling.bCpuProfileOverridden = true;
    }
    desc.benchmark = std::move(config);
}

} // namespace

bool tryParseAutomationScreenshotTarget(const std::string& text, EAutomationScreenshotTarget& outValue)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "viewport") {
        outValue = EAutomationScreenshotTarget::Viewport;
        return true;
    }
    if (normalized == "presentation") {
        outValue = EAutomationScreenshotTarget::Presentation;
        return true;
    }
    return false;
}

bool tryParseAutomationVec3(const std::string& text, glm::vec3& outValue)
{
    std::string normalized = text;
    for (char& ch : normalized) {
        if (ch == ',' || ch == ';') {
            ch = ' ';
        }
    }

    std::stringstream stream(normalized);
    float             x = 0.0f;
    float             y = 0.0f;
    float             z = 0.0f;
    if (!(stream >> x >> y >> z)) {
        return false;
    }

    stream >> std::ws;
    if (!stream.eof()) {
        return false;
    }

    outValue = glm::vec3(x, y, z);
    return true;
}

bool tryParseAutomationRenderPipeline(const std::string& text, EAutomationRenderPipeline& outValue)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "forward") {
        outValue = EAutomationRenderPipeline::Forward;
        return true;
    }
    if (normalized == "deferred") {
        outValue = EAutomationRenderPipeline::Deferred;
        return true;
    }
    return false;
}

bool tryParseAutomationToneMappingCurve(const std::string& text,
                                        PostProcessingState::EToneMappingCurve& outValue)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "aces") {
        outValue = PostProcessingState::EToneMappingCurve::ACES;
        return true;
    }
    if (normalized == "uncharted2" || normalized == "uncharted") {
        outValue = PostProcessingState::EToneMappingCurve::Uncharted2;
        return true;
    }
    return false;
}

bool tryParseLogLevel(const std::string& text, logcc::LogLevel::T& outValue)
{
    const std::string normalized = lowerCopy(text);
    if (normalized == "debug" || normalized == "d") {
        outValue = logcc::LogLevel::Debug;
        return true;
    }
    if (normalized == "trace" || normalized == "t") {
        outValue = logcc::LogLevel::Trace;
        return true;
    }
    if (normalized == "info" || normalized == "i") {
        outValue = logcc::LogLevel::Info;
        return true;
    }
    if (normalized == "warn" || normalized == "warning" || normalized == "w") {
        outValue = logcc::LogLevel::Warn;
        return true;
    }
    if (normalized == "error" || normalized == "e") {
        outValue = logcc::LogLevel::Error;
        return true;
    }
    if (normalized == "fatal" || normalized == "f") {
        outValue = logcc::LogLevel::Fatal;
        return true;
    }
    return false;
}

void AppDesc::init(int argc, char** argv)
{
    if (argc > 0 && argv && argv[0]) {
        executablePath = std::string(argv[0]);
    }

    params
        .opt<int>("w", {"width"}, "Window width")
        .opt<int>("h", {"height"}, "Window height")
        .opt<bool>("f", {"fullscreen"}, "Fullscreen mode", "false")
        .opt<uint64_t>("", {"exit-after-frame"}, "Quit gracefully after rendering N frames", "0")
        .opt<std::string>("", {"automation-config"}, "Automation override settings file path")
        .opt<std::string>("", {"scene"}, "Startup scene path override")
        .opt<std::string>("", {"project"}, "Project descriptor path")
        .opt<std::string>("", {"ya-project"}, "Project descriptor path (XMake-safe alias)")
        .opt<bool>("", {"editor"}, "Enable the Editor module", "false")
        .opt<std::string>("", {"editor-chrome"}, "Editor chrome host: widgettree (default) or imgui")
        .opt<std::string>("", {"editor-tab"}, "Open and activate an editor tab by stable id after workspace restore")
        .opt<std::string>("", {"open-asset"}, "Open an asset through the content opener registry after workspace restore")
        .opt<std::string>("", {"layout-defaults"}, "Root of the shipped dock layout documents")
        .opt<std::string>("", {"layout-overrides"}, "Root of this machine's dock layout documents")
        .opt<std::string>("", {"screenshot"}, "Automation screenshot output PNG path")
        .opt<std::string>("", {"screenshot-target"}, "Automation screenshot target: viewport or presentation")
        .opt<bool>("", {"screenshot-hide-viewport-overlay"}, "Hide the editor viewport camera overlay in automation screenshots", "false")
        .opt<uint64_t>("", {"screenshot-frame"}, "Automation screenshot frame: counted from the settle point with --screenshot-strict-tick, otherwise a floor on the frame index", "0")
        .opt<std::string>("", {"record-dir"}, "Automation: write every recorded frame into this directory")
        .opt<uint64_t>("", {"record-start"}, "Automation: first frame index to record", "0")
        .opt<uint64_t>("", {"record-count"}, "Automation: how many frames to record", "0")
        .opt<uint64_t>("", {"record-every"}, "Automation: frame stride while recording", "1")
        .opt<std::string>("", {"sequence"}, "Automation: camera sequence document sampled while recording")
        .opt<bool>("", {"cpu-profile"}, "Enable runtime CPU trace profiling")
        .opt<std::string>("", {"cpu-profile-output"}, "Runtime CPU trace output path")
        .opt<std::string>("", {"profile-session"}, "Runtime profile session name")
        .opt<uint64_t>("", {"screenshot-warmup-frames"}, "Frames to wait before checking screenshot stability", "30")
        .opt<uint64_t>("", {"screenshot-settle-frames"}, "Consecutive stable frames required before screenshot", "5")
        .opt<double>("",
                     {"fixed-dt"},
                     "Fixed tick delta in seconds for deterministic captures; 0 keeps the wall clock",
                     "0")
        .opt<bool>("", {"renderdoc-capture"}, "Automation trigger one RenderDoc frame capture after warmup and settle", "false")
        .opt<std::string>("", {"editor-camera-pos"}, "Editor camera position override as x,y,z")
        .opt<std::string>("", {"editor-camera-rot"}, "Editor camera rotation override as pitch,yaw,roll")
        .opt<std::string>("", {"log-level"}, "Runtime log level: debug/trace/info/warn/error/fatal")
        .opt<std::string>("", {"log-detail-level"}, "Runtime source-detail log level: debug/trace/info/warn/error/fatal")
        .opt<bool>("", {"render-graph-trace"}, "Log render graph registry sync events and per-executor graph dumps", "false")
        .opt<bool>("",
                     {"screenshot-strict-tick"},
                     "Wait for the scene to settle, then capture exactly --screenshot-frame frames later",
                     "false")
        .opt<bool>("", {"no-focus"}, "Run with a hidden window so a scripted run does not interrupt the desktop", "false")
        .opt<bool>("", {"focus"}, "Force the window to take focus even for a scripted run", "false")
        .opt<std::string>("", {"renderdoc-dll"}, "RenderDoc dll path", renderDocDllPath)
        .opt<std::string>("", {"renderdoc-output"}, "RenderDoc capture output directory", renderDocCaptureOutputDir)
        .opt<uint16_t>("", {"automation-control-port"}, "Automation control TCP port; 0 disables the server", "0")
        .opt<double>("", {"max-lifetime-seconds"}, "Quit gracefully after this many seconds of wall clock; 0 = unlimited", "0")
        .opt<std::string>("", {"render-api"}, "Render backend: vulkan (default) or opengl", "vulkan")
        .opt<std::string>("", {"render-tier"}, "Render tier this run uses (a row in RenderProfile; every tier is baked in, so this needs no rebuild)")
        .opt<std::string>("", {"pipeline"}, "Render pipeline: deferred or forward (default: the backend's tier)")
        .opt<std::string>("", {"benchmark"}, "Run the benchmark described by this config JSON, write bench_summary.json and quit")
        .opt<std::string>("", {"benchmark-output"}, "Benchmark output directory (overrides the config's outputDir)")
        .parse(argc, argv);

    title = params._opt.program();
    params.tryGet<int>("width", width);
    params.tryGet<int>("height", height);
    params.tryGet<bool>("fullscreen", fullscreen);
    // Only an EXPLICIT --render-api names a backend here. The option's default is "vulkan", so
    // `tryGet` alone cannot tell "the user asked for vulkan" from "nobody said anything": both
    // yield "vulkan". That distinction is exactly what lets a backend recorded in the config be
    // consumed for the next launch -- an unset command line leaves `renderAPI` as None, so
    // App::init can fill it from the stored choice, and only then fall back to the build default.
    if (params.hasExplicit("render-api")) {
        std::string renderAPIText;
        params.tryGet<std::string>("render-api", renderAPIText);
        renderAPI           = parseRenderAPI(renderAPIText);
        bRenderAPIExplicit  = true;
    }
    if (std::string renderTierText; params.tryGet<std::string>("render-tier", renderTierText)) {
        // Every tier is baked in, so an unknown name is a naming error, not a missing build: say
        // which names exist instead of running as the default and looking like a typo that worked.
        if (!selectRenderTier(renderTierText)) {
            std::string known;
            for (size_t i = 0; i < renderProfileCount(); ++i) {
                known += (i ? ", " : "");
                known += renderProfiles()[i].name;
            }
            throw std::runtime_error("--render-tier: '" + renderTierText + "' is not a tier; expected " + known);
        }
        renderTier = renderTierText;
    }
    if (std::string pipelineText; params.tryGet<std::string>("pipeline", pipelineText)) {
        pipeline = parseRenderPipeline(pipelineText);
    }
    // Automation options are parsed by the same cxxopts-backed CliParams as
    // every other engine option (no separate hand-written argv scan).
    params.tryGet<uint64_t>("exit-after-frame", automation.exitAfterTick);
    params.tryGet<uint16_t>("automation-control-port", automation.controlPort);
    params.tryGet<double>("max-lifetime-seconds", automation.maxLifetimeSeconds);
    if (std::string automationConfigPath; params.tryGet<std::string>("automation-config", automationConfigPath)) {
        automation.configPath = std::move(automationConfigPath);
    }
    params.tryGet<uint64_t>("screenshot-frame", automation.screenshotTick);
    params.tryGet<uint64_t>("screenshot-warmup-frames", automation.screenshotWarmupTicks);
    params.tryGet<uint64_t>("screenshot-settle-frames", automation.screenshotSettleTicks);
    params.tryGet<bool>("screenshot-strict-tick", automation.bScreenshotStrictTick);
    if (double fixedDt = 0.0; params.tryGet<double>("fixed-dt", fixedDt) && fixedDt > 0.0) {
        automation.fixedDeltaSeconds = static_cast<float>(fixedDt);
    }
    if (bool noFocus; params.tryGet<bool>("no-focus", noFocus) && noFocus) {
        automation.bNoFocus = true;
    }
    // A run that is driven from code -- a screenshot, an automation config, or
    // one that quits by itself -- must not pull focus away from the machine
    // user, and --focus is the explicit way to watch it interactively.
    if (bool wantFocus; params.tryGet<bool>("focus", wantFocus) && wantFocus) {
        automation.bNoFocus = false;
    }
    else if (params.hasExplicit("screenshot") || params.hasExplicit("automation-config") ||
             params.hasExplicit("exit-after-frame") || params.hasExplicit("max-lifetime-seconds")) {
        automation.bNoFocus = true;
    }
    if (bool renderDocCapture; params.tryGet<bool>("renderdoc-capture", renderDocCapture)) {
        automation.renderDocCapture             = renderDocCapture;
        automation.bRenderDocCaptureOverridden = true;
    }
    if (bool cpuProfileEnabled; params.tryGet<bool>("cpu-profile", cpuProfileEnabled)) {
        profiling.bCpuProfileEnabled    = cpuProfileEnabled;
        profiling.bCpuProfileOverridden = true;
    }
    if (std::string cpuProfileOutputPath; params.tryGet<std::string>("cpu-profile-output", cpuProfileOutputPath)) {
        profiling.cpuProfileOutputPath        = std::move(cpuProfileOutputPath);
        profiling.bCpuProfileOutputOverridden = true;
    }
    if (std::string profileSessionName; params.tryGet<std::string>("profile-session", profileSessionName)) {
        if (!profileSessionName.empty()) {
            profiling.profileSessionName             = std::move(profileSessionName);
            profiling.bProfileSessionNameOverridden = true;
        }
    }
    if (std::string scenePath; params.tryGet<std::string>("scene", scenePath)) {
        automation.scenePath = std::move(scenePath);
    }
    if (std::string project; params.tryGet<std::string>("project", project)) {
        projectPath = std::move(project);
    }
    if (std::string project; params.tryGet<std::string>("ya-project", project)) {
        projectPath = std::move(project);
    }
    params.tryGet<bool>("editor", bEditor);
    // The editor is drivable by default. A game run keeps its port opt-in: it
    // shares the machine with the editor and must not compete for the same
    // number, which would turn "start a game" into "the editor is in the way".
    if (bEditor && automation.controlPort == 0) {
        automation.controlPort = kDefaultEditorControlPort;
    }
    if (std::string chrome; params.tryGet<std::string>("editor-chrome", chrome)) {
        editorChrome = std::move(chrome);
    }
    if (std::string tab; params.tryGet<std::string>("editor-tab", tab)) {
        editorTab = std::move(tab);
    }
    if (std::string asset; params.tryGet<std::string>("open-asset", asset)) {
        openAsset = std::move(asset);
    }
    if (std::string root; params.tryGet<std::string>("layout-defaults", root)) {
        layoutDefaultsRoot = std::move(root);
    }
    if (std::string root; params.tryGet<std::string>("layout-overrides", root)) {
        layoutOverridesRoot = std::move(root);
    }
    if (std::string screenshotPath; params.tryGet<std::string>("screenshot", screenshotPath)) {
        automation.screenshotPath = std::move(screenshotPath);
    }
    params.tryGet<bool>("screenshot-hide-viewport-overlay", automation.hideViewportOverlay);
    if (std::string recordDir; params.tryGet<std::string>("record-dir", recordDir) && !recordDir.empty()) {
        automation.recordDirectory = recordDir;
        params.tryGet<uint64_t>("record-start", automation.recordStartTick);
        params.tryGet<uint64_t>("record-count", automation.recordFrameCount);
        params.tryGet<uint64_t>("record-every", automation.recordEveryTicks);
        if (automation.recordEveryTicks == 0) {
            automation.recordEveryTicks = 1;
        }
    }
    if (std::string sequenceText; params.tryGet<std::string>("sequence", sequenceText) && !sequenceText.empty()) {
        automation.sequencePath = sequenceText;
    }
    if (std::string cameraPos; params.tryGet<std::string>("editor-camera-pos", cameraPos)) {
        glm::vec3 parsedPosition{0.0f};
        if (tryParseAutomationVec3(cameraPos, parsedPosition)) {
            automation.editorCameraPosition = parsedPosition;
        }
        else {
            YA_CORE_WARN("Ignoring invalid editor camera position override: {}", cameraPos);
        }
    }
    if (std::string cameraRot; params.tryGet<std::string>("editor-camera-rot", cameraRot)) {
        glm::vec3 parsedRotation{0.0f};
        if (tryParseAutomationVec3(cameraRot, parsedRotation)) {
            automation.editorCameraRotation = parsedRotation;
        }
        else {
            YA_CORE_WARN("Ignoring invalid editor camera rotation override: {}", cameraRot);
        }
    }
    if (std::string screenshotTargetText; params.tryGet<std::string>("screenshot-target", screenshotTargetText)) {
        EAutomationScreenshotTarget screenshotTarget = EAutomationScreenshotTarget::Viewport;
        if (tryParseAutomationScreenshotTarget(screenshotTargetText, screenshotTarget)) {
            automation.screenshotTarget            = screenshotTarget;
            automation.bScreenshotTargetOverridden = true;
        }
        else {
            YA_CORE_WARN("Ignoring invalid automation screenshot target: {}", screenshotTargetText);
        }
    }
    if (std::string logLevelText; params.tryGet<std::string>("log-level", logLevelText)) {
        logcc::LogLevel::T parsedLogLevel = logcc::LogLevel::Info;
        if (tryParseLogLevel(logLevelText, parsedLogLevel)) {
            automation.logLevel = parsedLogLevel;
        }
    }
    params.tryGet<bool>("render-graph-trace", automation.bRenderGraphTrace);
    if (std::string logDetailLevelText; params.tryGet<std::string>("log-detail-level", logDetailLevelText)) {
        logcc::LogLevel::T parsedLogDetailLevel = logcc::LogLevel::Warn;
        if (tryParseLogLevel(logDetailLevelText, parsedLogDetailLevel)) {
            automation.logDetailLevel = parsedLogDetailLevel;
        }
    }
    YA_CORE_INFO(FUNCTION_SIG);
    params.tryGet<std::string>("renderdoc-dll", renderDocDllPath);
    if (std::string renderDocOutputPath; params.tryGet<std::string>("renderdoc-output", renderDocOutputPath)) {
        renderDocCaptureOutputDir  = std::move(renderDocOutputPath);
        bRenderDocOutputOverridden = true;
    }
    if (automation.renderDocCapture) {
        bEnableRenderDoc = true;
    }
    // Ask for nothing in particular and get the backend this build carries: the entry point refuses
    // a backend the build does not compile, and that refusal is only correct for a *request*.
    if (renderAPI == ERenderAPI::None) {
        renderAPI = IRender::defaultRenderAPI();
    }

    if (std::string benchmarkPath; params.tryGet<std::string>("benchmark", benchmarkPath)) {
        // Window size, scene and CPU trace are part of the config. Applying
        // them and then refusing to run would still leave the editor session
        // on the benchmark's settings.
        if (bEditor) {
            YA_CORE_WARN("--benchmark measures the game runtime; ignored with --editor");
        }
        else {
            applyBenchmarkConfig(*this, benchmarkPath);
        }
    }
}

} // namespace ya
