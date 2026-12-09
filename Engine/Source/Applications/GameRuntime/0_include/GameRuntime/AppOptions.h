#pragma once

#include "Core/Api.h"
#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"
#include "App/Control/CLIParams.h"
#include "Render3D/Common/AppAutomation.h"
#include "App/Control/AutomationRun.h"
#include "Render3D/Common/AntiAliasingMode.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/RenderPipelineSettings.h"
#include "GameRuntime/Benchmark/BenchmarkConfig.h"
#include "RHI/RenderDefines.h"

#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace ya
{

enum class EAutomationScreenshotTarget : uint8_t
{
    Viewport = 0,
    Presentation,
};

enum class EAutomationRenderPipeline : uint8_t
{
    Forward = 0,
    Deferred,
};

/// Ask the host viewport to render at a different resolution from a given tick.
/// This is a render-resolution change, not a window resize: the window keeps its
/// size and the presentation pass stretches the new resolution onto it.
struct AppAutomationRenderResolution
{
    uint32_t width      = 0;
    uint32_t height     = 0;
    uint64_t hostTick = 1;
};

struct AppAutomationPipelineSwitch
{
    EAutomationRenderPipeline target = EAutomationRenderPipeline::Deferred;
    uint64_t                  hostTick = 1;
};

struct AppAutomationDeferredOverrides
{
    std::optional<bool> ssaoEnabled;
    /// The anti-aliasing mode. Every state has to be reachable from one binary
    /// for a capture to compare them, which is what this is for.
    std::optional<EAntiAliasing> antiAliasing;
};

struct AppAutomationPostProcessOverrides
{
    std::optional<bool>                                  enabled;
    std::optional<bool>                                  bloomEnabled;
    std::optional<bool>                                  toneMappingEnabled;
    std::optional<PostProcessingState::EToneMappingCurve> toneMappingCurve;
};

struct AppProfilingOptions
{
    /// On when the CPU trace is compiled in (debug and profile). `--cpu-profile`
    /// replaces this only when the flag is actually on the command line; a
    /// benchmark config replaces it when the flag is absent.
    bool                       bCpuProfileEnabled            = !profiling::isCompiledOut();
    bool                       bCpuProfileOverridden         = false;
    bool                       bCpuProfileOutputOverridden   = false;
    bool                       bProfileSessionNameOverridden = false;
    std::string                profileSessionName            = "App";
    std::optional<std::string> cpuProfileOutputPath;
};

struct AppAutomationOptions : AppAutomationRunOptions
{
    /// Automation frame recorder: write the presentation image of frames
    /// [recordStartTick, recordStartTick + recordFrameCount * recordEveryTicks)
    /// into recordDirectory. Recording is frame-indexed, not wall-clock timed,
    /// so two runs of the same build record the same frames.
    std::optional<std::string> recordDirectory;
    uint64_t                   recordStartTick  = 0;
    uint64_t                   recordFrameCount = 0;
    uint64_t                   recordEveryTicks = 1;
    /// Half period of a back-and-forth camera path, in recorded frames. 0 = one direction only.
    /// Automation: camera path to sample while recording, one pose per recorded
    /// frame. The path is a sequence document, not a command-line mode, so a new
    /// experiment is a new file rather than another switch.
    std::optional<std::string> sequencePath;
    uint64_t                     screenshotTick         = 0;
    uint64_t                     screenshotWarmupTicks       = 30;
    uint64_t                     screenshotSettleTicks       = 5;
    /// Fixed tick delta for deterministic captures: every frame advances by this many seconds
    /// instead of the measured wall-clock delta, so a pinned frame number also pins animation
    /// time. 0 keeps the wall clock, which is what a real run wants.
    float                        fixedDeltaSeconds          = 0.0f;
    bool                         renderDocCapture             = false;
    bool                         bRenderDocCaptureOverridden  = false;
    bool                         bScreenshotTargetOverridden  = false;
    /// Screenshot runs may drop the editor camera overlay: it is editor chrome
    /// on top of the image being compared, not part of the frame under test.
    bool                         hideViewportOverlay          = false;
    /// Count `screenshotTick` from the tick the scene settled, instead of capturing on the first
    /// tick that looks stable. A pinned frame has to be pinned: the stability wait is a heuristic
    /// for "grab a good frame", and it shifts the captured tick by however long the scene takes to settle.
    bool                         bScreenshotStrictTick        = false;
    EAutomationScreenshotTarget  screenshotTarget             = EAutomationScreenshotTarget::Viewport;
    std::optional<std::string>   configPath;
    std::optional<std::string>   scenePath;
    std::optional<std::string>   screenshotPath;
    std::optional<glm::vec3>     editorCameraPosition;
    std::optional<glm::vec3>     editorCameraRotation;
    std::optional<AppAutomationRenderResolution> renderResolution;
    std::optional<AppAutomationPipelineSwitch> pipelineSwitch;
    std::optional<logcc::LogLevel::T> logLevel;
    std::optional<logcc::LogLevel::T> logDetailLevel;
    bool                         bRenderGraphTrace = false;
    /// A run driven from code (screenshot / automation config) has nobody in
    /// front of it; taking focus would interrupt the machine user. --no-focus
    /// keeps the window hidden; --focus is the explicit opt-out for a watched run.
    bool                         bNoFocus = false;
    AppAutomationShadowOverrides shadow;
    AppAutomationDeferredOverrides deferred;
    AppAutomationPostProcessOverrides postprocess;
};

[[nodiscard]] bool tryParseAutomationScreenshotTarget(const std::string& text,
                                                      EAutomationScreenshotTarget& outValue);
[[nodiscard]] bool tryParseAutomationVec3(const std::string& text, glm::vec3& outValue);
[[nodiscard]] bool tryParseAutomationRenderPipeline(const std::string& text,
                                                     EAutomationRenderPipeline& outValue);
[[nodiscard]] bool tryParseAutomationToneMappingCurve(const std::string& text,
                                                       PostProcessingState::EToneMappingCurve& outValue);
[[nodiscard]] bool tryParseLogLevel(const std::string& text, logcc::LogLevel::T& outValue);

struct YA_GAME_RUNTIME_API AppDesc
{
    CliParams params = CliParams("Yet Another Game Engine", "Command line options");

    std::string          title      = "Yet Another Game Engine";
    int                  width      = 1024;
    int                  height     = 768;
    bool                 fullscreen = false;
    AppProfilingOptions  profiling;
    AppAutomationOptions automation;
    /// `--benchmark <config.json>`: run the game under the config's
    /// conditions, write `bench_summary.json`, quit.
    std::optional<BenchmarkConfig> benchmark;

    std::optional<std::string> projectPath;
    std::optional<std::string> defaultScenePath;
    std::optional<std::string> projectRoot;
    std::optional<std::string> executablePath;
    bool                       bEditor = false;
    /// Editor chrome host flag. WidgetTree is the only host; `imgui` is ignored.
    std::optional<std::string> editorChrome;
    /// Open and activate this editor tab after workspace restore (`--editor-tab`).
    std::optional<std::string> editorTab;
    /// Open this asset through EditorContentOpenerRegistry after workspace restore (`--open-asset`).
    std::optional<std::string> openAsset;
    /// Where the product's dock layout documents live. Two roots because a
    /// shipped default and this machine's arrangement have different owners:
    /// the first is content, the second is a cache. Unset keeps the game
    /// editor's own tree, so the standalone GUI app is the one that overrides.
    std::optional<std::string> layoutDefaultsRoot;
    std::optional<std::string> layoutOverridesRoot;

    /// The backend this run renders with (`--render-api vulkan|opengl`). None asks for the backend
    /// this build carries (IRender::defaultRenderAPI) -- Vulkan when it is compiled in, otherwise
    /// the compatible one. Naming a backend is a request: one this build cannot create is refused
    /// at startup by name rather than replaced by another.
    ERenderAPI::T renderAPI = ERenderAPI::None;
    /// Whether `renderAPI` came from an explicit `--render-api`. The option has a default, so a
    /// resolved `renderAPI` cannot tell "asked for this" from "nobody said anything"; the startup
    /// path needs that distinction to let a backend recorded for the next launch win when the
    /// command line was silent, and to let an explicit `--render-api` win over it when it was not.
    bool          bRenderAPIExplicit = false;
    /// The render tier this run uses (`--render-tier frontier|compatible`). Every tier is baked
    /// into the binary, so this is a choice, not a build variant; empty keeps the table default.
    std::string   renderTier;

    /// The pipeline the first frame runs (`--pipeline deferred|forward`). It is applied before the
    /// first build, which is the only moment a backend that cannot run one of them can still start:
    /// a switch staged for a later frame lands after that frame's pipeline already refused.
    /// Unset keeps the backend's tier -- GL on forward, Vulkan on deferred.
    std::optional<ERenderPipelineKind> pipeline;

    bool                     bEnableRenderDoc           = false;
    bool                     bRenderDocOutputOverridden = false;
    std::string              renderDocDllPath           = "C:/Program Files/RenderDoc/renderdoc.dll";
    std::string              renderDocCaptureOutputDir  = "Engine/Saved/RenderDoc";
    std::vector<std::string> disabledGraphicsCards;

    void init(int argc, char** argv);
};

} // namespace ya
