#include "GameEditor/EditorLayerInternal.h"
#include "GameEditor/UI/Dialogs/EditorFilePicker.h"
#include "Resource/Core/Tooling/AssetOperations.h"
#include "Resource/Import/AssimpAssetImporter.h"
#include "Resource/Import/GltfAssetImporter.h"

namespace ya
{
Scene* EditorLayer::getEditableScene() const
{
    return _editableScene;
}

Scene* EditorLayer::getSceneHierarchyContext() const
{
    if (_app) {
        if (Scene* activeScene = _app->getSceneServices().getActiveScene()) {
            return activeScene;
        }
    }
    return _editableScene;
}

Scene* EditorLayer::getViewportInteractionScene() const
{
    return _app ? _app->getSceneServices().getActiveScene() : nullptr;
}

SceneWidgetEntry* EditorLayer::getSelectedWidgetEntry()
{
    if (_selectedWidgetEntryId.empty()) {
        return nullptr;
    }
    Scene* scene = getHierarchyScene();
    if (!scene) {
        return nullptr;
    }
    for (auto& entry : scene->getWidgetEntries()) {
        if (entry.entryId == _selectedWidgetEntryId) {
            return &entry;
        }
    }
    return nullptr;
}

void EditorLayer::syncEditorSettingsFromConfig()
{
    const std::string defaultScenePath = ConfigManager::get().getOr<std::string>("editor", "startup.defaultScenePath", "");
    strncpy_s(_defaultScenePathBuffer, sizeof(_defaultScenePathBuffer), defaultScenePath.c_str(), _TRUNCATE);
    _bDefaultScenePathDirty = false;
    _bShowViewportCameraOverlay = ConfigManager::get().getOr<bool>("editor",
                                                                   "viewport.cameraOverlay.enabled",
                                                                   _bShowViewportCameraOverlay);
    // The overlay shows where the viewport camera is, which is useful while
    // working and is editor chrome on top of an automation comparison. The run
    // opt-out is runtime-only: the saved preference is left untouched.
    if (_app && _app->getDesc().automation.hideViewportOverlay) {
        _bShowViewportCameraOverlay = false;
    }
    _selection.setContext(getSceneHierarchyContext());
}

bool EditorLayer::hasProjectLoaded() const
{
    return _app && _app->getDesc().projectPath.has_value();
}

void EditorLayer::refreshProjectBrowser()
{
    _discoveredProjects.clear();
    _projectBrowserSelection = -1;
    _projectBrowserError.clear();

    namespace fs = std::filesystem;
    // The browser lists the workspace's projects; anchor it at the VFS working
    // root (the engine's own tree) rather than wherever the process was booted.
    const fs::path workspaceRoot = [&] {
        if (const auto* vfs = VirtualFileSystem::get()) {
            return vfs->getWorkingRoot();
        }
        std::error_code error;
        return std::filesystem::current_path(error);
    }();
    const fs::path exampleRoot = workspaceRoot / "Example";
    if (!fs::exists(exampleRoot) || !fs::is_directory(exampleRoot)) {
        _projectBrowserError = std::format("Project root not found: {}", exampleRoot.string());
        return;
    }

    for (const auto& entry : fs::recursive_directory_iterator(exampleRoot)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        // asset-type-waiver: the project descriptor is a discovered file, not an asset type
        if (entry.path().extension() != ".yaproject") {
            continue;
        }
        _discoveredProjects.push_back(fs::weakly_canonical(entry.path()).string());
    }

    std::sort(_discoveredProjects.begin(), _discoveredProjects.end());
    if (!_discoveredProjects.empty()) {
        _projectBrowserSelection = 0;
    }
    else {
        _projectBrowserError = "No .yaproject files were found under Example/.";
    }
}

bool EditorLayer::openProjectInPlace(const std::string& projectPath)
{
    if (!_app) {
        _projectBrowserError = "App is not available.";
        return false;
    }

    // The preview belongs to the project being replaced: its clip path and its
    // asset mounts stop meaning anything the moment another project opens.
    stopAudioPreview();

    try {
        const auto descriptor = FProjectDescriptor::load(projectPath);
        // Import before the scene reads its references: the project's Derived
        // cache must exist for the first frame, not one frame later.
        importProjectContent(descriptor);
        if (!_app->openProject(descriptor)) {
            _projectBrowserError = std::format("Failed to open project scene: {}", descriptor.name);
            return false;
        }
        _currentScenePath = descriptor.defaultScene.value_or(std::string{});
        _projectBrowserError.clear();
        syncDesignResolutionFromProject();
        return true;
    }
    catch (const std::exception& exception) {
        _projectBrowserError = exception.what();
        return false;
    }
}

void EditorLayer::importLoadedProjectContent()
{
    if (!_app) {
        return;
    }
    const auto& projectPath = _app->getDesc().projectPath;
    if (!projectPath || projectPath->empty()) {
        return;
    }
    try {
        importProjectContent(FProjectDescriptor::load(*projectPath));
    }
    catch (const std::exception& exception) {
        YA_CORE_WARN("Editor asset import skipped: {}", exception.what());
    }
}

void EditorLayer::importProjectContent(const FProjectDescriptor& descriptor)
{
    registerGltfAssetImporter();
    registerAssimpAssetImporter();
    AssetOperations::FOptions importOptions;
    importOptions.contentRoot = descriptor.contentDir.string();
    importOptions.projectRoot = descriptor.sourcePath.parent_path().string();
    importOptions.projectFile = descriptor.sourcePath.string();
    if (const auto* vfs = VirtualFileSystem::get()) {
        importOptions.engineRoot = vfs->translatePath(FPaths::EngineDir()).string();
    }
    const FAssetImportReport importReport = AssetOperations(std::move(importOptions)).importAll(false);
    YA_CORE_INFO("Editor asset import {}: imported {}, up-to-date {}, skipped {}, failed {}",
                 importReport.contentRoot, importReport.imported, importReport.upToDate,
                 importReport.skipped, importReport.failed);
    for (const FAssetFinding& finding : importReport.findings) {
        if (finding.severity == EAssetFindingSeverity::Error) {
            YA_CORE_WARN("Editor asset import: {}: {}", finding.code, finding.message);
        }
    }
}

void EditorLayer::setShowViewportCameraOverlay(bool enabled)
{
    _bShowViewportCameraOverlay = enabled;
    ConfigManager::Editor(kEditorConfigDocument)
        .set(kViewportCameraOverlayEnabledKey, enabled)
        .flush();
}

void EditorLayer::setViewportSamplerType(int samplerType)
{
    _viewPortSamplerType = samplerType == 1 ? Nearest : Linear;
}

void EditorLayer::setDefaultScenePathDraft(std::string path)
{
    strncpy_s(_defaultScenePathBuffer, sizeof(_defaultScenePathBuffer), path.c_str(), _TRUNCATE);
    _bDefaultScenePathDirty = true;
}

void EditorLayer::applyDefaultScenePathDraft()
{
    ConfigManager::Editor("editor").set("startup.defaultScenePath", std::string(_defaultScenePathBuffer)).flush();
    _bDefaultScenePathDirty = false;
}

void EditorLayer::resetDefaultScenePathDraft()
{
    syncEditorSettingsFromConfig();
}

bool EditorLayer::defaultScenePathExists() const
{
    const std::string scenePath = _defaultScenePathBuffer;
    if (scenePath.empty()) {
        return false;
    }
    return VFS::get() && VirtualFileSystem::get()->isFileExists(scenePath);
}

} // namespace ya
