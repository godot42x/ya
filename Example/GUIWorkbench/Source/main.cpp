// GUIWorkbench: the real tool GUI app (gui-app-bootstrap Phase 3). A
// standalone binary consuming the shared ya-gui-host library; the tool
// workspace / shell / commands live in GUIWorkbench.* and never copy the
// SDL/Vulkan frame loop. No Scene/ECS/Render3D/Host/Editor dependency.

#include "Core/Log.h"

#include "App/Control/GuiEventDriver.h"
#include "App/Kernel/GuiScenarioEventSource.h"
#include "GUI/Host/GUIAppHost.h"
#include "GUI/Host/GuiBenchmark.h"
#include "GUI/Host/GUIHeadlessHost.h"
#include "Render2D/ScreenDraw.h"
#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/UIFrameSnapshotDump.h"
#include "GUI/Widgets/WidgetTreeDump.h"

#include "GUIWorkbench.h"

#include <cxxopts.hpp>

#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace
{

void registerHeadlessWorkbenchFonts(const std::vector<uint32_t>& fontSizes)
{
    for (const uint32_t fontSize : fontSizes) {
        auto font        = std::make_shared<ya::Font>();
        font->fontSize   = static_cast<float>(fontSize);
        font->lineHeight = static_cast<float>(fontSize) * 1.3125f;
        font->ascent     = static_cast<float>(fontSize);
        for (uint32_t codePoint = 0; codePoint < 128; ++codePoint) {
            ya::Character character;
            character.advance  = {static_cast<float>(fontSize) * 0.6041667f, 0.0f};
            character.bInAtlas = true;
            font->characters[codePoint] = character;
        }
        ya::FontManager::get()->registerFont(ya::DEFAULT_RUNTIME_FONT_NAME, fontSize, std::move(font));
    }
}

bool writeHeadlessSnapshotJson(const ya::UIFrameSnapshot& snapshot, const std::string& path)
{
    std::ofstream output(path);
    if (!output) {
        YA_CORE_ERROR("GUIWorkbench headless: cannot write snapshot JSON '{}'", path);
        return false;
    }

    auto dump = ya::dumpUIFrameSnapshot(snapshot);
    dump["structuralDigest"] = ya::digestUIFrameSnapshot(snapshot);
    dump["semanticDigest"]   = ya::semanticDigestUIFrameSnapshot(snapshot);
    output << dump.dump(2);
    YA_CORE_INFO("GUIWorkbench headless wrote snapshot JSON to '{}' (structuralDigest={} semanticDigest={})",
                 path,
                 dump["structuralDigest"].get<uint64_t>(),
                 dump["semanticDigest"].get<uint64_t>());
    return true;
}

bool writeHeadlessTreeJson(const ya::WidgetTree& tree, const std::string& path)
{
    std::ofstream output(path);
    if (!output) {
        YA_CORE_ERROR("GUIWorkbench headless: cannot write tree JSON '{}'", path);
        return false;
    }
    output << ya::dumpWidgetTree(tree).dump(2) << "\n";
    YA_CORE_INFO("GUIWorkbench headless wrote laid-out tree JSON to '{}'", path);
    return true;
}

/// Resolve a widget-targeted scenario step against a live tree: the start
/// point always comes from the named widget, the drag end from "to_widget"
/// (same resolution) or from the "by" delta. Missing, invisible or covered
/// targets fail loudly through `error`.
bool resolveScenarioStepTargets(ya::WidgetTree&             tree,
                                const ya::GuiScenarioStep&  step,
                                glm::vec2&                  outPoint,
                                glm::vec2&                  outDragTo,
                                std::string&                error)
{
    if (!ya::resolveWidgetEventTarget(tree, step.widget, step.widgetPart, step.anchor, outPoint, error)) {
        return false;
    }
    if (step.kind == ya::EGuiScenarioStepKind::Drag && !step.dragToWidget.empty() &&
        !ya::resolveWidgetEventTarget(tree, step.dragToWidget, step.dragToPart, step.dragToAnchor, outDragTo, error)) {
        return false;
    }
    return true;
}

/// The capture writers emit BMP; a path that promises PNG lies to every tool that
/// trusts the extension. Normalise instead of silently mislabelling.
std::string bmpPath(std::string path)
{
    const std::string suffix = ".bmp";
    if (path.size() < suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) {
        path += suffix;
    }
    return path;
}

} // namespace

int main(int argc, char** argv)
{
    ya::Logger::init();
    ya::FGUIWindowHostConfig config;
    config.title     = "YA GUI Workbench";
    config.width     = 1280;
    config.height    = 800;
    // Keep the headless synthetic font cache wide enough for every registered
    // gallery page. Windowed mode lazily materializes these sizes; headless
    // must pre-register them because it has no rasterization backend.
    config.fontSizes = {9, 10, 11, 12, 13, 14, 15, 16, 20, 24, 32, 40};
    // Escape belongs to focused menus/modals/text interactions in the feature
    // gallery. Window close remains the standalone host exit path.
    config.bEscapeQuits = false;

    guiworkbench::FWorkbenchApp app;

    // One cxxopts parser for the whole GUI app entry (shared with the
    // engine's CliParams; no hand-written argv scanning).
    cxxopts::Options options(argv[0], "YA GUI Workbench");
    options.allow_unrecognised_options();
    options.add_options()
        ("exit-after-frame", "Quit gracefully after rendering N frames", cxxopts::value<uint64_t>()->default_value("0"))
        ("automation-control-port", "Automation control TCP port; 0 disables the server", cxxopts::value<uint16_t>()->default_value("0"))
        ("smoke-actions", "Run the end-to-end automation smoke")
        ("scenario-render", "Render full frames during scenario replay (runs the G2 validation frame)")
        ("headless", "Build snapshots through GUIHeadlessHost instead of creating an SDL/Vulkan window")
        ("dump-snapshot", "Dump the frame snapshot BMP to path", cxxopts::value<std::string>())
        ("dump-snapshot-json", "Dump the structural frame snapshot JSON to path", cxxopts::value<std::string>())
        ("dump-tree", "Dump the laid-out widget tree (names, typeIds, rects, slots) to path", cxxopts::value<std::string>())
        ("document", "Mount a .yaui document as the Document page", cxxopts::value<std::string>())
        ("dump-frame", "Frame index at which to dump the snapshot", cxxopts::value<uint32_t>())
        ("gpu-shot", "Dump a GPU frame to path", cxxopts::value<std::string>())
        ("gpu-shot-frame", "Frame index for the GPU shot", cxxopts::value<uint32_t>())
        ("offscreen-shot", "Capture the same UI frame from a Framework-owned offscreen surface", cxxopts::value<std::string>())
        ("offscreen-shot-frame", "Frame index for the offscreen capture", cxxopts::value<uint32_t>())
        ("offscreen-diff", "Write zero-tolerance diff between --gpu-shot and --offscreen-shot", cxxopts::value<std::string>())
        ("scenario", "Run a JSONL input scenario instead of the SDL pump", cxxopts::value<std::string>())
        ("scenario-dump-dir", "Write per-checkpoint tree dumps into this dir", cxxopts::value<std::string>())
        ("scenario-capture", "Capture the final frame swapchain to this BMP", cxxopts::value<std::string>())
        ("scenario-golden", "Baseline BMP to diff the scenario capture against", cxxopts::value<std::string>())
        ("scenario-diff", "Write the scenario difference image to this path", cxxopts::value<std::string>())
        ("start-page", "Start the workbench on a named gallery page (Render/Widgets/Inputs/Box/Hosts/ScrollSplit/Brush/Text/Fonts/Theme/Menus/Dialog/DragDrop/Enable/Binding/Tree/Table/Dock/Windows/DSL/Editor/Tween). Aliases: Layout=Box, Gallery=Binding, Modal=Dialog, Unicode=Fonts, RoundedRect=Brush", cxxopts::value<std::string>())
        ("extra-window", "Open one extra OS window at startup (shared GPU device)")
        ("debug-render-overlay", "Inject a host-side render debug overlay into the UI snapshot")
        ("gui-frame-inspector", "Enable GUI Frame Inspector channels: hud,rebuild,overdraw (debug/profile builds)", cxxopts::value<std::string>()->implicit_value("hud,rebuild"))
        ("debug-render2d-log", "Enable Render2D session/clip/flush diagnostics in the log")
        ("debug-render2d-force-rebase", "Force the screen 2D path onto its no-base-vertex-draw index rebase")
        ("debug-render2d-log-limit", "Maximum Render2D clip/flush logs per frame", cxxopts::value<uint32_t>()->default_value("16"))
        ("perf-telemetry", "Emit per-frame GUI perf telemetry (draw/painted/rebuilt/dirty/notify) for the performance baseline")
        ("benchmark", "Run a windowed benchmark from this JSON config and write bench_summary.json", cxxopts::value<std::string>())
        ("benchmark-output", "Override the benchmark config output directory", cxxopts::value<std::string>());

    ya::FGuiBenchmarkConfig benchmarkConfig;
    bool                    bBenchmark = false;
    /// --dump-tree: the laid-out chrome tree, which is what a viewer needs to point at
    /// a node. The snapshot JSON next to it carries paint items, and paint items carry
    /// no identity.
    std::string             dumpTreePath;

    try {
        const auto result = options.parse(argc, argv);
        config.automation.exitAfterTick = result["exit-after-frame"].as<uint64_t>();
        config.bScenarioRender          = result.count("scenario-render") > 0;
        config.automation.controlPort    = result["automation-control-port"].as<uint16_t>();
        app.bSmokeActions = result.count("smoke-actions") > 0;
        if (result.count("dump-snapshot") > 0) {
            config.dumpSnapshotPath = result["dump-snapshot"].as<std::string>();
        }
        if (result.count("dump-snapshot-json") > 0) {
            config.dumpSnapshotJsonPath = result["dump-snapshot-json"].as<std::string>();
        }
        if (result.count("dump-tree") > 0) {
            dumpTreePath = result["dump-tree"].as<std::string>();
        }
        if (result.count("document") > 0) {
            app.documentPath = result["document"].as<std::string>();
        }
        if (result.count("dump-frame") > 0) {
            config.dumpFrame = result["dump-frame"].as<uint32_t>();
        }
        if (result.count("gpu-shot") > 0) {
            config.gpuShotPath = bmpPath(result["gpu-shot"].as<std::string>());
        }
        if (result.count("gpu-shot-frame") > 0) {
            config.gpuShotFrame = result["gpu-shot-frame"].as<uint32_t>();
        }
        if (result.count("offscreen-shot") > 0) {
            config.offscreenShotPath = bmpPath(result["offscreen-shot"].as<std::string>());
        }
        if (result.count("offscreen-shot-frame") > 0) {
            config.offscreenShotFrame = result["offscreen-shot-frame"].as<uint32_t>();
        }
        if (result.count("offscreen-diff") > 0) {
            config.offscreenDiffPath = result["offscreen-diff"].as<std::string>();
        }
        if (result.count("scenario") > 0) {
            config.scenarioPath = result["scenario"].as<std::string>();
        }
        if (result.count("scenario-dump-dir") > 0) {
            config.scenarioDumpDir = result["scenario-dump-dir"].as<std::string>();
        }
        if (result.count("scenario-capture") > 0) {
            config.scenarioCapturePath = result["scenario-capture"].as<std::string>();
        }
        if (result.count("scenario-golden") > 0) {
            config.scenarioGoldenPath = result["scenario-golden"].as<std::string>();
        }
        if (result.count("scenario-diff") > 0) {
            config.scenarioDiffPath = result["scenario-diff"].as<std::string>();
        }
        if (result.count("start-page") > 0) {
            app.startPageName = result["start-page"].as<std::string>();
        }
        app.bOpenExtraAtStart = result.count("extra-window") > 0;
        config.bDebugRenderOverlay = result.count("debug-render-overlay") > 0;
        if (result.count("gui-frame-inspector") > 0) {
            config.guiFrameInspector = result["gui-frame-inspector"].as<std::string>();
        }
        if (result.count("debug-render2d-log") > 0) {
            auto& debug = ya::screenDrawDiagnostics();
            debug.bLogSessionLifecycle = true;
            debug.bLogClipStack        = true;
            debug.bLogFlushBatches     = true;
            const uint32_t limit = result["debug-render2d-log-limit"].as<uint32_t>();
            debug.maxClipLogsPerFrame  = limit;
            debug.maxFlushLogsPerFrame = limit;
        }
        if (result.count("debug-render2d-force-rebase") > 0) {
            ya::screenDrawDiagnostics().bForceIndexRebase = true;
        }

        if (result.count("benchmark") > 0) {
            if (result.count("headless") > 0) {
                YA_CORE_ERROR("GUIWorkbench: --benchmark needs a window; it cannot run headless");
                return 1;
            }
            std::string error;
            if (!ya::loadGuiBenchmarkConfig(result["benchmark"].as<std::string>(), benchmarkConfig, error)) {
                YA_CORE_ERROR("GUIWorkbench: invalid --benchmark config: {}", error);
                return 1;
            }
            if (result.count("benchmark-output") > 0) {
                benchmarkConfig.common.outputDir = result["benchmark-output"].as<std::string>();
            }
            if (app.startPageName.empty() && !benchmarkConfig.page.empty()) {
                app.startPageName = benchmarkConfig.page;
            }
            bBenchmark = true;
        }

        if (result.count("headless") > 0) {
            if (config.dumpSnapshotJsonPath.empty()) {
                YA_CORE_WARN("GUIWorkbench headless: --dump-snapshot-json is recommended for cross-path evidence");
            }
            registerHeadlessWorkbenchFonts(config.fontSizes);

            // The scenario source outlives host.run() and is destroyed
            // before the host; its callbacks capture the host by reference
            // and are wired once the host exists.
            std::unique_ptr<ya::GuiScenarioEventSource> scenario;
            if (!config.scenarioPath.empty()) {
                scenario       = std::make_unique<ya::GuiScenarioEventSource>();
                std::string scenarioError;
                scenario->steps = ya::loadGuiScenarioFile(config.scenarioPath, &scenarioError);
                if (!scenarioError.empty()) {
                    YA_CORE_ERROR("GUIWorkbench headless: failed to load scenario '{}': {}",
                                  config.scenarioPath,
                                  scenarioError);
                    return 1;
                }
            }

            ya::GUIHeadlessHost host(
                ya::FGUIHeadlessHostConfig{
                    .logicalExtent  = {config.width, config.height},
                    .eventSource    = scenario.get(),
                    .automation     = config.automation,
                    .bPerfTelemetry = result.count("perf-telemetry") > 0,
                },
                app);
            if (!host.init()) {
                return 1;
            }

            if (scenario) {
                bool bScenarioFailed = false;
                scenario->onCheckpoint = [&host, &config](const std::string& tag) {
                    if (config.scenarioDumpDir.empty() || tag.empty()) {
                        return;
                    }
                    std::error_code ec;
                    std::filesystem::create_directories(config.scenarioDumpDir, ec);
                    const std::string path = config.scenarioDumpDir + "/" + tag + ".json";
                    std::ofstream     file(path);
                    if (file) {
                        file << ya::dumpWidgetTree(host.getTree()).dump(2);
                        YA_CORE_INFO("GUIWorkbench headless checkpoint '{}' -> {}", tag, path);
                    }
                    else {
                        YA_CORE_ERROR("GUIWorkbench headless checkpoint: cannot write '{}'", path);
                    }
                };
                scenario->onAssert = [&host, &bScenarioFailed](std::string_view assertion) {
                    std::string error;
                    const bool bPass = ya::assertScenarioTree(host.getTree(), assertion, error);
                    if (!bPass) {
                        YA_CORE_ERROR("GUIWorkbench headless scenario assertion failed: {}", error);
                        bScenarioFailed = true;
                    }
                    else {
                        YA_CORE_INFO("GUIWorkbench headless scenario assertion passed: {}", assertion);
                    }
                    return bPass;
                };
                scenario->onSetWindowSize = [&host](uint32_t width, uint32_t height) {
                    host.getTree().setLogicalExtent({width, height});
                };
                scenario->onResolveWidgetTarget = [&host](const ya::GuiScenarioStep& step,
                                                          glm::vec2& outPoint,
                                                          glm::vec2& outDragTo,
                                                          std::string& error) {
                    return resolveScenarioStepTargets(host.getTree(), step, outPoint, outDragTo, error);
                };
                scenario->onDone = [&host]() { host.requestQuit(); };

                const int runResult = host.run();
                if (scenario->bFailed) {
                    YA_CORE_ERROR("GUIWorkbench headless: scenario '{}' failed: {}",
                                  config.scenarioPath,
                                  scenario->failureReason);
                    host.shutdown();
                    return 1;
                }
                if (!config.dumpSnapshotJsonPath.empty() &&
                    !writeHeadlessSnapshotJson(host.getLastSnapshot(), config.dumpSnapshotJsonPath)) {
                    return 1;
                }
                if (!dumpTreePath.empty() && !writeHeadlessTreeJson(host.getTree(), dumpTreePath)) {
                    return 1;
                }
                host.shutdown();
                if (bScenarioFailed) {
                    YA_CORE_ERROR("GUIWorkbench headless: scenario '{}' failed", config.scenarioPath);
                    return 1;
                }
                return runResult;
            }

            const int runResult = host.run();
            if (!config.dumpSnapshotJsonPath.empty() &&
                !writeHeadlessSnapshotJson(host.getLastSnapshot(), config.dumpSnapshotJsonPath)) {
                return 1;
            }
            if (!dumpTreePath.empty() && !writeHeadlessTreeJson(host.getTree(), dumpTreePath)) {
                return 1;
            }
            host.shutdown();
            if (app.bSmokeActions) {
                YA_CORE_INFO("GUIWorkbench smoke result: {}", app.getSmokePassed() ? "PASS" : "FAIL");
                return app.getSmokePassed() ? 0 : 1;
            }
            return runResult;
        }
    }
    catch (const std::exception& e) {
        YA_CORE_WARN("GUIWorkbench: failed to parse command line: {}", e.what());
    }

    ya::GUIApp guiApp(config, app);
    if (bBenchmark) {
        guiApp.setBenchmark(benchmarkConfig);
    }
    if (!guiApp.init()) {
        return 1;
    }
    app.bindHost(guiApp);
    if (app.bOpenExtraAtStart) {
        app.openExtraWindow();
    }
    // Windowed scenario replay resolves widget targets against the primary
    // tree; the host owns the GuiScenarioEventSource, so wire the resolver in
    // between init (which installs the scenario source) and run, and check
    // the resolution flag on the same source after the run.
    ya::GuiScenarioEventSource* windowedScenario = nullptr;
    if (!config.scenarioPath.empty()) {
        windowedScenario = dynamic_cast<ya::GuiScenarioEventSource*>(guiApp.getPrimaryWindow().getEventSource());
        if (!windowedScenario) {
            YA_CORE_ERROR("GUIWorkbench: scenario mode requested but the host event source is not a scenario source");
            guiApp.shutdown();
            return 1;
        }
        windowedScenario->onResolveWidgetTarget = [&guiApp](const ya::GuiScenarioStep& step,
                                                            glm::vec2& outPoint,
                                                            glm::vec2& outDragTo,
                                                            std::string& error) {
            return resolveScenarioStepTargets(guiApp.getTree(), step, outPoint, outDragTo, error);
        };
    }
    const int result = guiApp.run();
    if (windowedScenario && windowedScenario->bFailed) {
        YA_CORE_ERROR("GUIWorkbench: scenario '{}' failed: {}", config.scenarioPath, windowedScenario->failureReason);
        guiApp.shutdown();
        return 1;
    }
    guiApp.shutdown();
    if (app.bSmokeActions) {
        YA_CORE_INFO("GUIWorkbench smoke result: {}", app.getSmokePassed() ? "PASS" : "FAIL");
        return app.getSmokePassed() ? 0 : 1;
    }
    YA_CORE_INFO("GUIWorkbench finished");
    return result;
}
