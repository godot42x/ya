#pragma once

#include "Core/Common/FWD.h"

#include "Core/Base.h"

#include "Core/Camera/Camera.h"

#include "Core/Event.h"
#include "Core/Profiling/Instrumentor.h"
#include "GameEditor/FilePicker.h"
#include "GameEditor/UI/Dialogs/EditorAssetPicker.h"
#include "GameEditor/UI/Dialogs/EditorFilePicker.h"
#include "GameEditor/UI/Dialogs/EditorNamePrompt.h"
#include "GameEditor/UI/Viewport/EditorViewportGizmoController.h"
#include "GameEditor/UI/Viewport/EditorTileBrushController.h"
#include "GameEditor/EditorSelection.h"
#include "GameEditor/EditorUIDesignerSession.h"
#include "Scene/Core/SceneWidgetEntry.h"
#include "GameEditor/UI/Shell/EditorDocumentSession.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "Render3D/Common/RenderOverlay.h"
#include "Render3D/Common/RenderViewportSnapshot.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <functional>
#include <string>
#include <vector>



namespace ya
{

struct App;
struct Node;
struct InputManager;
struct FProjectDescriptor;
struct EditorDocumentRegistry;
struct UIDocumentStore;
struct IImageView;
struct IImage;
struct ImageResource;
struct Texture;
struct AudioClip;
struct AudioVoice;
using EditorViewportContext      = RenderViewportSnapshot;
using EditorViewportDebugCatalog = RenderViewportDebugCatalog;

/// State of the Asset Inspector audition. The layer owns the voice and only it
/// knows how a clip is played, so the tab reads this instead of holding any
/// playback state of its own.
enum class EAudioPreviewState
{
    Idle,      ///< Nothing playing: never started, or stopped.
    Playing,
    NoDevice,  ///< No output device (headless); the request was a no-op.
    Failed,    ///< The clip did not decode, or no voice could start.
};

struct YA_GAME_EDITOR_API EditorLayer
{
  private:
    App*                 _app                = nullptr;
    /// Editor camera / gizmo keys. Gameplay input stays on App's InputManager.
    InputManager*        _editorInput        = nullptr;
    uint64_t             _selectedEntityUUID = 0;
    uint64_t             _selectionGeneration = 0;
    std::vector<Entity*> _selections;
    std::string          _selectedWidgetEntryId; // Mutually exclusive with the above

    // Domain models (not retained UI). WidgetTree views live on EditorSurface tabs.
    EditorSelection         _selection;
    EditorUIDesignerSession _uiDesignerSession;
    /// Content Browser -> Asset Inspector tab. An empty path means nothing is
    /// being inspected.
    std::string _inspectedAssetPath;
    /// Asset audition (Asset Inspector). The layer -- not the tab -- owns the
    /// voice so it can drop it the moment the inspected asset changes, Play
    /// stops, or the editor/scene/project tears down: a looping preview voice
    /// that outlived its asset would keep sounding with nothing left to stop it.
    std::string                 _audioPreviewPath;
    std::shared_ptr<AudioClip>  _audioPreviewClip;
    std::shared_ptr<AudioVoice> _audioPreviewVoice;
    EAudioPreviewState          _audioPreviewState = EAudioPreviewState::Idle;
    EditorDocumentRegistry* _documents = nullptr;
    UIDocumentStore*        _uiDocumentStore = nullptr;

    /// How many editor viewports are on screen. The viewport is a docked tab, so
    /// the dock detaches its widget whenever another tab in its stack is selected
    /// (or the level editor tab that owns that stack is), and there is then no
    /// viewport to draw into. The editor declares its authoring View only while
    /// this is nonzero: a hidden viewport costs no world graph. A count rather
    /// than a flag because a second editor window has its own chrome and its own
    /// viewport, and one window switching tabs must not stop the other's.
    /// Written only by the window chrome, at the viewport widget's attach/detach
    /// edge.
    uint32_t _shownViewportCount = 0;

    // Authoring viewport geometry (chrome). The editor declares its authoring
    // View with this rect and maps viewport input through it; it is not the
    // present surface. Before the first layout the panel has no rect yet, so
    // the default size stands in (see getViewportRect).
    glm::vec2                _viewportSize = {1280.f, 720.f};
    /// Device pixels per logical point of the window that shows this panel.
    float                    _viewportPixelDensity = 1.0f;
    glm::vec2                _viewportBounds[2]; // Min and max bounds
    Rect2D                   viewportRect;
    /// Camera preview panel stacked on the viewport image, in tree-logical
    /// pixels; empty when no preview is shown. It is chrome, so a point on it
    /// is not a point on the world image and the layer must not map it into
    /// viewport-local world coordinates.
    Rect2D                   _viewportPreviewPanelRect;
    Rect2D                   _viewportMouseRect;
    glm::vec2                _viewportMouseCenter     = {0.0f, 0.0f};
    bool                     bViewportFocused         = false;
    bool                     bViewportHovered         = false;
    bool                     _bRightMouseDragging     = false; // Track right mouse drag for camera rotation
    glm::vec2                _rightMousePressPos      = {};    // Position when right mouse was pressed
    int                      _projectBrowserSelection = -1;
    std::vector<std::string> _discoveredProjects;
    std::string              _projectBrowserError;

    /// World-2D authoring is this viewport with an orthographic camera looking
    /// down local +Z onto the XY plane. The UI Designer canvas is not a mode of
    /// this viewport; it is the UI Designer's own Canvas tab.
    bool          _bEditorOrthoXY     = false;
    /// Metres in front of the camera where the orthographic authoring View starts
    /// drawing. Everything nearer is clipped, which is how geometry sitting between the
    /// camera and the canvas plane is kept out of the picture.
    float         _editorOrthoNearClip = 0.1f;

    // Editor settings
    glm::vec4 _clearColor                  = {0.1f, 0.1f, 0.1f, 1.0f};
    float     _debugFloat                  = 0.0f;
    char      _defaultScenePathBuffer[512] = {};
    bool      _bDefaultScenePathDirty      = false;
    bool      _bShowViewportCameraOverlay  = true;
    /// Editor view option (`View > Show Editor Gizmos`). Generated editor
    /// companions (camera body, light icons) are editor furniture: the
    /// authoring viewport draws them while authoring regardless, and this
    /// requests them outside authoring. One switch by design -- a per-object
    /// flag would scatter gizmo state through scene data.
    bool      _bShowEditorGizmos           = false;
    /// Entity the normal view is currently filtered to. Cached so the settings are only rewritten
    /// when the selection actually moves; 0 means "nothing selected".
    uint32_t  _normalSelectionEntity       = 0;
    /// The persisted debug-view options are pushed once, on the first tick that has a render
    /// runtime: the panel is built lazily, so a session that never opens it must still start with
    /// the options the last session left behind.
    bool      _bDebugViewOptionsLoaded     = false;
    /// Play keeps simulating, but viewport clicks and keys stay with the
    /// editor so a sprite can be picked. Cleared when the session stops.
    bool      _bRuntimeInputDetached       = false;

    EditorViewportGizmoController _gizmo;
    EditorTileBrushController   _tileBrush;

    enum
    {
        Linear = 0,
        Nearest
    } _viewPortSamplerType = Linear;

    // Render resources explicitly passed in from App each frame
    EditorViewportContext          _viewportCtx;
    /// Latched by the Debug Images tab on every tick it is drawn and consumed by
    /// the app when it builds the snapshot. The dock grafts only the selected tab
    /// into a leaf, so a hidden panel never latches: the request lapses the tick
    /// after the panel closes.
    bool                           _bDebugImagesRequested = false;
    std::shared_ptr<ImageResource> _viewportDisplayImage = nullptr;
    std::shared_ptr<Texture>       _viewportPreviewImage = nullptr;
    std::shared_ptr<ImageResource> _entityIdPickImage    = nullptr;
    FreeCamera                     _camera;
    /// Live query, not stored camera state: "which entity's camera should the
    /// authoring viewport use right now". The Sequence tab installs it while
    /// attached; it answers null whenever no sequence is driving the view, so
    /// stopping playback restores the FreeCamera with nothing to clean up.
    std::function<Entity*(Scene&)> _sequenceCameraProvider;
    uint64_t                       _sequenceCameraProviderId = 0;
    float                          _lastDeltaTime = 0.0f;

    // Per-slot state for the deferred GBuffer debug viewer (RGBA toggle mask + cached swizzled view)
    struct ImageSlotState
    {
        std::string                 configKey;
        std::array<bool, 4>         channelEnabled = {true, true, true, true};
        std::shared_ptr<IImageView> maskedView;
        std::shared_ptr<IImageView> identityView;
        std::shared_ptr<Texture>    previewTexture;
        IImageView*                 lastBase     = nullptr;
        IImageView*                 previewView  = nullptr;
        // The image belongs to the identity too: reopening a scene recreates the
        // targets, and a view pointer can survive or be reused while the image
        // behind it does not. Comparing views alone keeps drawing the map that
        // was closed.
        IImage*                     lastBaseImage = nullptr;
        IImage*                     previewImage  = nullptr;
    };
    std::vector<ImageSlotState> _debugImageSlotStates;

    struct DebugGroupState
    {
        std::string      configKey;
        int              selectedGroupIndex = 0;
        std::vector<int> selectedSlots;
    };
    std::vector<DebugGroupState> _debugGroupStates;

  public:
    MulticastDelegate<void()>       onSelectionChanged;
    MulticastDelegate<void()>       onHierarchyChanged;
    MulticastDelegate<void()>       onScenePathChanged;

    // File picker for save/load dialogs and asset selection
    FilePicker  _filePicker;
    std::function<void()> _saveSceneAsHandler;
    EditorAssetPickerCallback _assetPickerHandler;
    EditorFilePickerCallback  _filePickerHandler;
    std::function<void(FEditorNamePrompt)> _namePromptHandler;
    std::function<void()>     _showContentBrowser;
    std::function<void()>     _showUIDesignerCanvas;
    std::function<void()>     _showAnimationSetEditor;
    std::function<void()>     _showSequenceEditor;
    std::function<bool(EEditorDocumentKind, std::string)> _openDocumentEditor;
    std::string               _pendingContentReveal;
    std::string               _pendingAnimationSetPath;
    std::string               _pendingSequencePath;
    std::string               _animationSetNotice;
    std::string _currentScenePath; // Current scene file path
    Scene*      _editableScene = nullptr;
    bool        _bSceneDirty = false;
    std::function<void(std::function<void()>)> _unsavedGuard;

  public:
    EditorLayer(App* app);
    ~EditorLayer() = default;

    void onAttach();
    void onDetach();

    /// Open the Asset Inspector for the given relative path. The path is the
    /// whole state: "nothing inspected" is an empty path, so there is no separate
    /// visible flag to keep in step with it. It lives here because the Content
    /// Browser writes it and the Asset Inspector tab reads it. Switching assets
    /// also drops the previous asset's audition voice.
    void                             inspectAsset(const std::string& relativePath);
    [[nodiscard]] const std::string& inspectedAssetPath() const { return _inspectedAssetPath; }

    /// Audition `assetPath` through AudioSystem, replacing any preview already
    /// playing. Loading a new clip stops the old voice first, so there is at most
    /// one editor preview voice. An empty path, a missing device (headless), or an
    /// undecodable clip is recorded as state, never thrown.
    void playAudioPreview(const std::string& assetPath);
    /// Stop the preview voice and forget it. Safe when nothing is playing.
    void stopAudioPreview();
    [[nodiscard]] EAudioPreviewState audioPreviewState() const { return _audioPreviewState; }
    [[nodiscard]] bool               isAudioPreviewPlaying() const
    {
        return _audioPreviewState == EAudioPreviewState::Playing;
    }
    /// The asset path the current preview voice belongs to (empty when none).
    [[nodiscard]] const std::string& audioPreviewPath() const { return _audioPreviewPath; }

    // Set viewport render context before chrome tick - called from App each frame
    void                                                setViewportContext(const EditorViewportContext& ctx) { _viewportCtx = ctx; }
    /// The Debug Images panel asks for its targets by being drawn. Nothing else
    /// decides that: not whether the viewport is shown, not what the last frame
    /// wanted. The app consumes the latch once per tick.
    void requestDebugImages() { _bDebugImagesRequested = true; }
    [[nodiscard]] bool consumeDebugImagesRequest();
    void                                                setViewportDisplayImage(std::shared_ptr<ImageResource> image) { _viewportDisplayImage = std::move(image); }
    /// The camera preview's image, published by the viewport compose step from
    /// the preview View's own output. Null when no preview this tick, which is
    /// what collapses the preview panel.
    void                                                setViewportPreviewImage(std::shared_ptr<Texture> image) { _viewportPreviewImage = std::move(image); }
    [[nodiscard]] const std::shared_ptr<Texture>&       getViewportPreviewImage() const { return _viewportPreviewImage; }
    void                                                setEntityIdPickImage(std::shared_ptr<ImageResource> image) { _entityIdPickImage = std::move(image); }
    [[nodiscard]] const std::shared_ptr<ImageResource>& getEntityIdPickImage() const { return _entityIdPickImage; }
    [[nodiscard]] FreeCamera&                           getCamera() { return _camera; }
    [[nodiscard]] const FreeCamera&                     getCamera() const { return _camera; }
    [[nodiscard]] std::vector<RenderOverlayText2D>      buildViewportCameraOverlayTexts() const;

    void                                                onUpdate(float dt);
    void                                                setEditableScene(Scene* scene);
    /// Both tables the designer session reads: the dirty/undo registry and the
    /// Game UI document store (SceneWidgetEntry::documentPath -> live
    /// UIDocument). They are app-owned, so the layer only forwards them.
    void bindDocumentServices(EditorDocumentRegistry* documents, UIDocumentStore* uiDocuments);
    [[nodiscard]] EditorDocumentRegistry*               documentRegistry() const { return _documents; }
    [[nodiscard]] UIDocumentStore*                      uiDocumentStore() const { return _uiDocumentStore; }
    void                                                setCurrentScenePath(std::string scenePath);
    [[nodiscard]] const std::string&                    getCurrentScenePath() const { return _currentScenePath; }
    void                                                markSceneDirty() { _bSceneDirty = true; }
    void                                                clearSceneDirty() { _bSceneDirty = false; }
    [[nodiscard]] bool                                  isSceneDirty() const { return _bSceneDirty; }
    void setUnsavedGuard(std::function<void(std::function<void()>)> handler)
    {
        _unsavedGuard = std::move(handler);
    }
    void clearUnsavedGuard() { _unsavedGuard = nullptr; }
    void runAfterUnsavedResolved(std::function<void()> proceed);
    [[nodiscard]] bool                                  isProjectLoaded() const { return hasProjectLoaded(); }
    [[nodiscard]] const std::shared_ptr<ImageResource>& getViewportDisplayImage() const
    {
        return _viewportDisplayImage;
    }
    [[nodiscard]] const EditorViewportDebugCatalog& getDebugCatalog() const;
    [[nodiscard]] const RenderViewportDebugImageSlot* getDebugSlotFrame(uint32_t slotIndex) const;
    [[nodiscard]] std::array<bool, 4> getDebugChannelMask(uint32_t slotIndex);
    void setDebugChannelMask(uint32_t slotIndex, std::array<bool, 4> mask);
    [[nodiscard]] int getDebugGroupSelectedIndex(int groupIndex);
    void setDebugGroupSelectedIndex(int groupIndex, int selectedIndex);
    [[nodiscard]] int getDebugGroupItemSlot(int groupIndex, uint32_t itemIndex);
    void setDebugGroupItemSlot(int groupIndex, uint32_t itemIndex, int selectedSlot);
    [[nodiscard]] std::shared_ptr<Texture> getDebugSlotPreviewTexture(uint32_t slotIndex);
    /// Panel geometry of the viewport tab, in tree-logical pixels: the world
    /// image rect and the camera preview panel stacked on it (empty when no
    /// preview is shown). Both are chrome geometry of the same host and arrive
    /// together, so the layer can tell "on the world image" from "on the
    /// preview panel" without holding a second copy of the layout.
    void notifyViewportWidgetRect(const Rect2D& rect, const Rect2D& previewPanelRect);
    /// Device pixels per logical point. The authoring view's render target is
    /// `getViewportRect().extent *` this. 1 until the surface publishes a scale.
    void setViewportPixelDensity(float density)
    {
        _viewportPixelDensity = density > 0.0f ? density : 1.0f;
    }
    [[nodiscard]] float viewportPixelDensity() const { return _viewportPixelDensity; }
    void                                          setViewportHoverFocus(bool hovered, bool focused);
    [[nodiscard]] const std::vector<std::string>& getDiscoveredProjects() const
    {
        return _discoveredProjects;
    }
    [[nodiscard]] int                getProjectBrowserSelection() const { return _projectBrowserSelection; }
    void                             setProjectBrowserSelection(int index) { _projectBrowserSelection = index; }
    [[nodiscard]] const std::string& getProjectBrowserError() const { return _projectBrowserError; }
    void                             requestRefreshProjectBrowser() { refreshProjectBrowser(); }
    bool                             requestOpenProject(const std::string& projectPath) { return openProjectInPlace(projectPath); }
    [[nodiscard]] Scene*             getHierarchyScene() const { return getSceneHierarchyContext(); }
    void                             setSceneContext(Scene* scene)
    {
        _selection.setContext(scene);
        notifyHierarchyChanged();
    }
    void notifyHierarchyChanged() { onHierarchyChanged.broadcast(); }
    void selectEntity(Entity* entity)
    {
        _selection.setSelection(entity);
    }

    /// Select a SceneWidgetEntry (clears entity selection).
    void setSelectedWidgetEntryId(const std::string& entryId)
    {
        _gizmo.cancelDrag();
        _selectedWidgetEntryId = entryId;
        if (!entryId.empty()) {
            _selections.clear();
            _selectedEntityUUID = 0;
        }
        ++_selectionGeneration;
        onSelectionChanged.broadcast();
    }
    [[nodiscard]] const std::string& getSelectedWidgetEntryId() const { return _selectedWidgetEntryId; }
    /// The selected SceneWidgetEntry (nullptr when none/not found).
    SceneWidgetEntry* getSelectedWidgetEntry();

    // Entity selection bus - notifies inspector consumers of selection changes
    void setSelectedEntity(Entity* entity)
    {
        setSelections(entity && entity->isValid() ? std::vector<Entity*>{entity} : std::vector<Entity*>{},
                      entity);
    }

    /// Multi-select bus. `primary` is guaranteed to end up at `_selections[0]`
    /// so existing single-selection consumers (gizmo, details, focus) keep working.
    void setSelections(const std::vector<Entity*>& selections, Entity* primary = nullptr)
    {
        _gizmo.cancelDrag();
        _selectedWidgetEntryId.clear();
        _selections.clear();
        for (Entity* entity : selections) {
            if (entity && entity->isValid() &&
                std::find(_selections.begin(), _selections.end(), entity) == _selections.end()) {
                _selections.push_back(entity);
            }
        }
        if (primary && primary->isValid()) {
            auto it = std::find(_selections.begin(), _selections.end(), primary);
            if (it != _selections.end()) {
                _selections.erase(it);
            }
            _selections.insert(_selections.begin(), primary);
        }

        _selectedEntityUUID = 0;
        if (!_selections.empty()) {
            if (auto* idComponent = _selections.front()->tryGetComponent<IDComponent>()) {
                _selectedEntityUUID = idComponent->_id.value;
            }
        }

        ++_selectionGeneration;
        onSelectionChanged.broadcast();
    }

    [[nodiscard]] uint64_t selectionGeneration() const { return _selectionGeneration; }

    // === World-2D authoring and Game UI mounts ===
    [[nodiscard]] bool             isEditorOrthoXY() const { return _bEditorOrthoXY; }
    [[nodiscard]] float            editorOrthoNearClip() const { return _editorOrthoNearClip; }
    void                           setEditorOrthoNearClip(float metres);
    /// Snap the editor camera onto the XY plane when enabling. Sprites face
    /// local +Z, so this is the view that shows them.
    void                           setEditorOrthoXY(bool enabled);
    /// Ask for a name, then create the document under `Content:UI`.
    void                           createAndMountGameUI();
    /// Write `directory/name.yaui.json` (a panel), mount it, and open the
    /// designer. `zOrder` is one step of 10 above the highest entry, or 10
    /// when the scene has none. False when the name is empty or already used.
    bool                           createAndMountGameUIAt(std::string vfsDirectory, std::string name);
    /// Write `directory/name.lua` from the UI script template. False when the
    /// name is empty or the file already exists.
    bool                           createUiScript(std::string vfsDirectory, std::string name);
    /// The skeleton new UI scripts are created from.
    [[nodiscard]] static const char* uiScriptTemplate();
    void setSelectedWidgetEntryModal(bool value);
    void setSelectedWidgetEntryPausesGame(bool value);
    void setSelectedWidgetEntryClock(ESceneWidgetClock clock);
    void setSelectedWidgetEntryZOrder(int32_t zOrder);
    /// Mount the document currently open in the designer, if it is not already.
    void                           mountOpenGameUI();
    /// A designer document is open and the editable scene does not mount it yet.
    [[nodiscard]] bool             canMountOpenGameUI() const;
    /// Open this scene UI entry in the designer.
    void                           openGameUIEntry(const std::string& entryId);
    /// Remove the entry from the editable scene. The document stays on disk.
    void                           unmountGameUIEntry(const std::string& entryId);

    // === Editor view options (what the editor's own views draw) ===
    [[nodiscard]] bool isEditorGizmoShown() const { return _bShowEditorGizmos; }
    void               setEditorGizmoShown(bool bShow) { _bShowEditorGizmos = bShow; }

    /// True while the viewport has hover/focus, or while RMB look is held so
    /// the editor camera keeps receiving InputManager state after the pointer
    /// leaves the image.
    [[nodiscard]] bool shouldCaptureInput() const;
    bool shouldShowViewportCameraOverlay() const { return _bShowViewportCameraOverlay; }
    void setShowViewportCameraOverlay(bool enabled);
    [[nodiscard]] int getViewportSamplerType() const { return static_cast<int>(_viewPortSamplerType); }
    void setViewportSamplerType(int samplerType);
    [[nodiscard]] std::string getDefaultScenePathDraft() const { return _defaultScenePathBuffer; }
    void setDefaultScenePathDraft(std::string path);
    [[nodiscard]] bool isDefaultScenePathDirty() const { return _bDefaultScenePathDirty; }
    void applyDefaultScenePathDraft();
    void resetDefaultScenePathDraft();
    [[nodiscard]] bool defaultScenePathExists() const;

    /// The editor's authoring panel geometry: what the editor declares as its
    /// authoring View's rect. A declared View rect has to describe whole pixels
    /// (the render graph sizes the View's textures from it), so a panel that has
    /// not been laid out yet -- or one too small to hold a pixel -- falls back to
    /// the editor's own default size instead of declaring a rect that rounds to
    /// nothing.
    [[nodiscard]] Rect2D getViewportRect() const
    {
        if (describesPixels(viewportRect)) {
            return viewportRect;
        }
        return Rect2D{.pos = {0.0f, 0.0f}, .extent = _viewportSize};
    }

    /// Whether any editor viewport is on screen. False means the editor declares
    /// no authoring View at all, so a viewport that is not displayed (another tab
    /// in its stack is selected, or the level editor tab owning that stack is)
    /// costs no world graph. `getViewportRect()` keeps its last-laid-out fallback
    /// for the remaining case: shown, but not laid out yet.
    [[nodiscard]] bool isViewportShown() const { return _shownViewportCount > 0; }
    /// Paired with the viewport widget's attach/detach. Each editor window calls
    /// these once per transition, so a window that is not showing its viewport
    /// never cancels one that is.
    void addViewportShown();
    void removeViewportShown();

    /// True when a rect is finite and at least one whole pixel wide and tall on
    /// both axes. A positive comparison alone is not enough: uninitialized or
    /// sub-pixel geometry passes it and then rounds to a zero-sized View.
    [[nodiscard]] static bool describesPixels(const Rect2D& rect)
    {
        if (!std::isfinite(rect.extent.x) || !std::isfinite(rect.extent.y)) {
            return false;
        }
        const Extent2D pixelExtent = Extent2D::fromVec2(rect.extent);
        return pixelExtent.width > 0 && pixelExtent.height > 0;
    }

    bool screenToViewport(float screenX, float screenY, float& outX, float& outY) const;
    bool screenToViewport(const glm::vec2 in, glm::vec2& out) const;

    void onEvent(const Event& event);

  public:
    Scene* getEditableScene() const;

  private:
    Scene*             getSceneHierarchyContext() const;
    void               syncEditorSettingsFromConfig();
    [[nodiscard]] bool hasProjectLoaded() const;
    void               refreshProjectBrowser();
    /// 引擎启动即扫描项目 Content 并补齐缺/过期的 Derived。CLI 启动不经过项目浏览器，
    /// 与浏览器打开共用同一条导入能力；ya-asset 只是对外报装，不是打开编辑器的前置。
    void               importLoadedProjectContent();
    void               importProjectContent(const FProjectDescriptor& descriptor);
    [[nodiscard]] bool openProjectInPlace(const std::string& projectPath);
    /// Designer's default canvas size is the project's UI reference resolution
    /// when the project sets one.
    void syncDesignResolutionFromProject();

    void                                              syncDebugSlotState(const EditorViewportDebugCatalog::Slot& slot, ImageSlotState& state);
    void                                              updateDebugSlotImageView(uint32_t slotIndex, const EditorViewportDebugCatalog::Slot& slot, ImageSlotState& state, bool bForceRefresh = false);
    void                                              ensureDebugViewerState();
    void                                              loadDebugGroupState(int groupIndex);
    void                                              persistDebugGroupState(int groupIndex);

    void pickEntity(float viewportX, float viewportY);
    /// Frame the camera on the merged world bounds of the whole selection.
    void focusCameraOnSelection();

  public:
    // Public getters
    glm::vec2                        getViewportSize() const { return _viewportSize; }
    bool                             isViewportFocused() const { return bViewportFocused; }
    bool                             isViewportHovered() const { return bViewportHovered; }
    const Rect2D&                    getViewportMouseRect() const { return _viewportMouseRect; }
    const glm::vec2&                 getViewportMouseCenter() const { return _viewportMouseCenter; }
    [[nodiscard]] EditorViewportGizmoController&       gizmo() { return _gizmo; }
    [[nodiscard]] EditorTileBrushController&         tileBrush() { return _tileBrush; }
    [[nodiscard]] const EditorTileBrushController& tileBrush() const { return _tileBrush; }
    [[nodiscard]] const EditorViewportGizmoController& gizmo() const { return _gizmo; }
    bool                             isRightMouseDragging() const { return _bRightMouseDragging; }
    const std::vector<Entity*>&      getSelections() const { return _selections; }
    [[nodiscard]] EditorUIDesignerSession&   getEditorUIDesignerSession() { return _uiDesignerSession; }

    Entity*  getSelectedEntity() const { return _selections.empty() ? nullptr : _selections.front(); }
    uint64_t getSelectedEntityUUID() const { return _selectedEntityUUID; }
    /// Push the current selection into the debug-normal settings. The pass filters to the entities
    /// it is handed, so "selected" is decided here, not in the renderer.
    void pushDebugNormalSelection();
    /// The camera the camera-preview inset shows: the selected entity when it
    /// holds a camera, otherwise nothing.
    [[nodiscard]] Entity* getCameraPreviewEntity() const;

    /// Where the authoring viewport's camera comes from while a sequence drives
    /// it. The provider is asked every frame and resolved in `scene`; null
    /// keeps the FreeCamera. Ownership is a token so a tab that is replaced by
    /// another cannot clear the newer registration by accident.
    using SequenceCameraProvider = std::function<Entity*(Scene&)>;
    void setSequenceCameraProvider(uint64_t providerId, SequenceCameraProvider provider);
    void clearSequenceCameraProvider(uint64_t providerId);
    [[nodiscard]] Entity* sequenceCameraEntity(Scene& scene) const;
    /// Active scene used for viewport interaction: it follows the active scene,
    /// so during a play session it is the play clone.
    Scene* getViewportInteractionScene() const;

    void cmdNewScene();
    void cmdLoadScene(std::string scenePath);
    void cmdSaveScene();
    void cmdSaveSceneAs();
    void cmdOpenScene();
    void cmdRequestQuit();
    [[nodiscard]] bool canViewportAuthor() const;
    /// Editor viewport keys (camera, gizmos). Not the gameplay InputManager.
    void bindEditorInput(InputManager& input);
    /// While Play owns the viewport, this hands clicks and keys back to the
    /// editor. The game keeps ticking. Turning it on releases a grabbed pointer.
    [[nodiscard]] bool isRuntimeInputDetached() const { return _bRuntimeInputDetached; }
    void setRuntimeInputDetached(bool detached);
    /// `parent` nullptr = scene root.
    void cmdCreateEmptyNode(Node* parent = nullptr);
    void cmdCreateNodePreset(const std::string& presetDisplayName, Node* parent = nullptr);
    void cmdDuplicateSelection();
    void cmdDeleteSelection();
    void setSaveSceneAsHandler(std::function<void()> handler) { _saveSceneAsHandler = std::move(handler); }
    void clearSaveSceneAsHandler() { _saveSceneAsHandler = nullptr; }
    void setAssetPickerHandler(EditorAssetPickerCallback handler) { _assetPickerHandler = std::move(handler); }
    void clearAssetPickerHandler() { _assetPickerHandler = nullptr; }
    void setFilePickerHandler(EditorFilePickerCallback handler) { _filePickerHandler = std::move(handler); }
    void setNamePromptHandler(std::function<void(FEditorNamePrompt)> handler) { _namePromptHandler = std::move(handler); }
    void requestName(FEditorNamePrompt request);
    void clearFilePickerHandler() { _filePickerHandler = nullptr; }
    void setShowContentBrowserHandler(std::function<void()> handler) { _showContentBrowser = std::move(handler); }
    void clearShowContentBrowserHandler() { _showContentBrowser = nullptr; }
    void setShowUIDesignerCanvasHandler(std::function<void()> handler) { _showUIDesignerCanvas = std::move(handler); }
    void clearShowUIDesignerCanvasHandler() { _showUIDesignerCanvas = nullptr; }
    void setShowAnimationSetEditorHandler(std::function<void()> handler) { _showAnimationSetEditor = std::move(handler); }
    void clearShowAnimationSetEditorHandler() { _showAnimationSetEditor = nullptr; }
    void setShowSequenceEditorHandler(std::function<void()> handler) { _showSequenceEditor = std::move(handler); }
    void clearShowSequenceEditorHandler() { _showSequenceEditor = nullptr; }
    /// Bring the UI Designer's Canvas tab forward (a document was just opened).
    void showUIDesignerCanvas()
    {
        if (_showUIDesignerCanvas) {
            _showUIDesignerCanvas();
        }
    }
    void setOpenDocumentEditorHandler(std::function<bool(EEditorDocumentKind, std::string)> handler)
    {
        _openDocumentEditor = std::move(handler);
    }
    void clearOpenDocumentEditorHandler() { _openDocumentEditor = nullptr; }
    [[nodiscard]] bool openDocumentEditor(EEditorDocumentKind kind, std::string key)
    {
        if (!_openDocumentEditor) {
            return false;
        }
        return _openDocumentEditor(kind, std::move(key));
    }
    void revealInContentBrowser(std::string vfsPath)
    {
        _pendingContentReveal = std::move(vfsPath);
        if (_showContentBrowser) {
            _showContentBrowser();
        }
    }
    [[nodiscard]] std::string consumePendingContentReveal()
    {
        std::string path;
        path.swap(_pendingContentReveal);
        return path;
    }

    /// Queue an animation-set document and bring its tab forward. The tab
    /// applies the path: a dirty document stays put until Save or Revert.
    void requestOpenAnimationSet(std::string assetPath)
    {
        _pendingAnimationSetPath = std::move(assetPath);
        if (_showAnimationSetEditor) {
            _showAnimationSetEditor();
        }
    }
    [[nodiscard]] const std::string& pendingAnimationSetPath() const { return _pendingAnimationSetPath; }
    void clearPendingAnimationSetPath() { _pendingAnimationSetPath.clear(); }
    void setAnimationSetNotice(std::string notice) { _animationSetNotice = std::move(notice); }
    [[nodiscard]] const std::string& animationSetNotice() const { return _animationSetNotice; }

    /// Queue a sequence document and bring its tab forward. The tab loads it;
    /// nothing here touches a scene.
    void requestOpenSequence(std::string assetPath)
    {
        _pendingSequencePath = std::move(assetPath);
        if (_showSequenceEditor) {
            _showSequenceEditor();
        }
    }
    [[nodiscard]] const std::string& pendingSequencePath() const { return _pendingSequencePath; }
    void clearPendingSequencePath() { _pendingSequencePath.clear(); }
};

} // namespace ya
