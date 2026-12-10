#include "GameEditor/UI/Shell/EditorSurface.h"
#include "GameEditor/UI/Shell/EditorSurfaceContext.h"
#include "GameEditor/UI/Shell/EditorRootSession.h"
#include "GameEditor/UI/Shell/EditorActionCatalog.h"
#include "GameEditor/UI/Dialogs/EditorAssetPicker.h"
#include "GameEditor/UI/Dialogs/EditorFilePicker.h"
#include "GameEditor/UI/Dialogs/EditorFilePickerDialog.h"
#include "GameEditor/UI/Dialogs/EditorSettingsDialog.h"
#include "GameEditor/UI/Dialogs/EditorConfirmDialog.h"
#include "GameEditor/UI/Dialogs/EditorNamePrompt.h"
#include "GameEditor/UI/Ops/EditorCreateMenu.h"
#include "GameEditor/UI/Shell/EditorContentOpenerRegistry.h"
#include "GameEditor/UI/Shell/EditorTabSpawnerRegistry.h"
#include "GameEditor/Localization/EditorLocalization.h"
#include "GUI/Binding/LocalizedText.h"

#include "Core/Event.h"
#include "Core/Log.h"
#include "Core/Profiling/Profiling.h"
#include "GameEditor/UI/Viewport/EditorViewportHost.h"
#include "GameEditor/UI/Viewport/EditorViewportGizmoOverlay.h"
#include "GameEditor/UI/Dock/EditorWindowLayout.h"
#include "GameEditor/UI/Dock/EditorLayoutLibrary.h"
#include "GameEditor/UI/Shell/EditorListRows.h"
#include "GUI/Declarative/Build.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/EditorViewProducer.h"
#include "GUI/Tooling/EditorTheme.h"
#include "GameRuntime/App.h"
#include "Render3D/Common/SceneViewDesc.h"

#include <cmath>
#include "GameRuntime/GUI/GameUI/GameUIHost.h"
#include "GUI/Host/GUIWindowChrome.h"
#include "GUI/Host/OsClipboard.h"
#if defined(__APPLE__)
#include "GUI/Host/GUIApplicationMenu.h"
#endif
#include "Core/Config/ConfigManager.h"
#include "Core/Log.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/DockSpace/DockSpace.h"
#include "GUI/Widgets/Controls/DockSpace/DockNode.h"
#include "GUI/Widgets/Controls/DockSpace/DockContext.h"
#include "GUI/Widgets/Controls/DockSpace/DockFloatingHost.h"
#include "GUI/Widgets/Controls/Menu.h"
#include "GUI/Widgets/Controls/MenuBar.h"
#include "GUI/Widgets/Controls/TabBar.h"
#include "GUI/Widgets/GuiFrameInspector.h"
#include "GUI/Widgets/Controls/Border.h"
#include "GUI/Widgets/Controls/Panel.h"
#include "GUI/Widgets/Controls/PopupOverlay.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Widgets/Controls/TreeView.h"
#include "GUI/Binding/Reactive.h"
#include "GUI/Widgets/UIElement.h"
#include "GUI/Widgets/UIBehavior.h"
#include "GUI/Widgets/DragDropOperation.h"
#include "GUI/Widgets/WidgetTree.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/NativeWindow.h"
#include "Core/System/PathUtils.h"
#include "RHI/Core/Texture.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/CommandBuffer.h"
#include "Scene/Core/Scene.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <format>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <optional>
#include <vector>

namespace ya
{

namespace
{

constexpr float kMenuHeight = editor_density::kMenuHeight;

} // namespace

EditorSurface::EditorSurface()
    : _dockContext(std::make_shared<FDockContext>())
    , _ownedDockContext(std::make_shared<FDockContext>())
{
}

EditorSurface::~EditorSurface() = default;

void EditorSurface::unbind()
{
    if (_layer && _windowId == kDefaultEditorWindowId) {
        _layer->clearUnsavedGuard();
    }
    _layer = nullptr;
    _tabSpawners = nullptr;
    _rootSession = nullptr;
    _documents = nullptr;
    _roots = {};
    _windowId = kDefaultEditorWindowId;
    _presentSurface = nullptr;
}

void EditorSurface::shutdown()
{
    closeViewportContextMenu();
    _bViewportRightPressPending = false;
    // Only macOS installs a native application menu (GUIApplicationMenu.h
    // is __APPLE__-only), so there is nothing to remove elsewhere.
#if defined(__APPLE__)
    removeApplicationMenu();
#endif
    if (_layer && _windowId == kDefaultEditorWindowId) {
        _layer->clearUnsavedGuard();
    }
    if (_filePicker) {
        _filePicker->reset();
    }
    _filePicker.reset();
    if (_settings) {
        _settings->reset();
    }
    _settings.reset();
    if (_confirm) {
        _confirm->reset();
    }
    _confirm.reset();
    _windowTitle.clear();
    _tree.reset();
    _theme.reset();
    _snapshot = {};
    _root.reset();
    _titleBar.reset();
    _pageTabBar.reset();
    _pageTabKeys.clear();
    _menuBar.reset();
    _workspace.clear();
    _ownedWorkspace.clear();
    _dockFloatingHost.reset();
    _ownedDockFloatingHost.reset();
    _dockSpace.reset();
    _dockContext.reset();
    _ownedDockContext.reset();
    setViewportHost(nullptr);
    _viewportGizmoOverlay.reset();
    _viewOverlayHost.clearOverlay();
    _viewportTexture.reset();
    _viewportImageResource.reset();
    _viewportImageView.reset();
    if (_languageHandle != 0) {
        LocalizationManager::get().removeLanguageChangedListener(_languageHandle);
        _languageHandle = 0;
    }
    _layer = nullptr;
    _tabSpawners = nullptr;
    _rootSession = nullptr;
    _presentSurface = nullptr;
    _app            = nullptr;
}

void EditorSurface::tick(const FEditorSurfaceContext& context, float dt)
{
    // Called from EditorModule::onPresentation (default window) or extra-window
    // host tick. This is chrome orchestration, not a second product loop.
    if (!_layer || !context.app) {
        return;
    }

    _presentSurface = context.presentSurface;
    _app            = context.app;
    if (!_tree || (!_bBuiltChrome && _layer->isProjectLoaded())) {
        rebuild(context);
    }
    if (!_tree) {
        return;
    }

    applyWindowMetrics(context.metrics);
    syncWindowTitle();
    syncChromeTopInset();
    _tree->tick(dt);
    pushViewportDisplay();
    UIFrameBuildContext snapshotCtx;
    snapshotCtx.textureResolver = &resolveGameUITexture;
    _snapshot = _tree->buildSnapshot(snapshotCtx);
    publishTitleClientHits();
    if (_layer) {
        _layer->setViewportPixelDensity(context.metrics.dpiScale);
    }
    publishViewportRect();
    syncViewportHostState(context);
}

void EditorSurface::rebuild(const FEditorSurfaceContext& context)
{
    _presentSurface = context.presentSurface;
    closeViewportContextMenu();
    _bViewportRightPressPending = false;
    // Only macOS installs a native application menu (GUIApplicationMenu.h
    // is __APPLE__-only), so there is nothing to remove elsewhere.
#if defined(__APPLE__)
    removeApplicationMenu();
#endif
    _root.reset();
    _titleBar.reset();
    _pageTabBar.reset();
    _pageTabKeys.clear();
    _menuBar.reset();
    _workspace.clear();
    _ownedWorkspace.clear();
    _dockFloatingHost.reset();
    _ownedDockFloatingHost.reset();
    _dockSpace.reset();
    _dockContext.reset();
    _ownedDockContext.reset();
    setViewportHost(nullptr);
    _viewportGizmoOverlay.reset();
    _viewOverlayHost.clearOverlay();
    if (_filePicker) {
        _filePicker->reset();
    }
    _filePicker.reset();
    if (_settings) {
        _settings->reset();
    }
    _settings.reset();
    if (_confirm) {
        _confirm->reset();
    }
    _confirm.reset();

    _tree = std::make_unique<WidgetTree>(Extent2D{
        .width  = std::max(context.metrics.logicalExtent.width, 1u),
        .height = std::max(context.metrics.logicalExtent.height, 1u),
    });
    _tree->setDpiScale(context.metrics.dpiScale > 0.0f ? context.metrics.dpiScale : 1.0f);
    _tree->setTextureSource(&gameUITextureSource());
    bindSdlClipboard(*_tree);
    _theme = buildEditorTheme(true);
    _tree->setTheme(_theme.get());

    _bBuiltChrome = _layer->isProjectLoaded();
    if (_bBuiltChrome) {
        buildEditorChrome(context);
    }
    // Without a project the launch flow leads with its own windows; this
    // shell window stays hidden and empty until a project opens.
}

void EditorSurface::buildEditorChrome(const FEditorSurfaceContext& context)
{
    App* app = context.app;
    YA_CORE_ASSERT(_rootSession, "EditorSurface chrome requires the active EditorRootSession");
    YA_CORE_ASSERT(app, "EditorSurface chrome requires App");
    ActionMap&  actions = _rootSession->actions();
    UndoStack&  undo    = _rootSession->undo();
    if (!actions.find("scene.new")) {
        registerEditorActions(actions,
                              *_layer,
                              undo,
                              [this]() { openSceneSaveDialog(); },
                              [this]() { openEditorSettingsDialog(); });
    }
    if (_roots.ui && !_roots.ui->actions().find("edit.undo")) {
        registerUIDesignerActions(_roots.ui->actions(), _layer->getEditorUIDesignerSession());
    }
    if (_windowId == kDefaultEditorWindowId) {
        _layer->setUnsavedGuard([this](std::function<void()> proceed) {
            promptUnsavedChanges(std::move(proceed));
        });
    }
    {
        const std::string placement =
            ConfigManager::get().getOr<std::string>("editor", "menuBarPlacement", "auto");
#if defined(__APPLE__)
        constexpr bool bApplicationMenuSupported = true;
#else
        constexpr bool bApplicationMenuSupported = false;
#endif
        if (placement == "native" || (placement == "auto" && bApplicationMenuSupported)) {
            _menuBarPlacement = EEditorMenuBarPlacement::NativeApplication;
        }
        else if (placement != "auto" && placement != "window") {
            YA_CORE_WARN("Ignoring invalid editor.menuBarPlacement '{}', using window", placement);
        }
    }
    _root = ui::canvasPanel("EditorRoot").share();
    FCanvasSlotArgs fillArgs;
    fillArgs.anchorMin = {0.0f, 0.0f};
    fillArgs.anchorMax = {1.0f, 1.0f};
    const WidgetAttachment attached = _tree->attachToLayer(WidgetTree::ELayer::Content, _root, fillArgs);
    YA_CORE_ASSERT(attached.valid(), "EditorSurface: failed to attach editor root");
    (void)ui::attach(*_tree,
                     *_root,
                     ui::border("EditorRootFill")
                         .setStyleKey("panel.window")
                         .setVisibility(EWidgetVisibility::HitTestInvisible)
                         .release(),
                     ui::canvasSlot().fill());

    // Both chrome rows live in one self-sizing container that overlays the
    // hybrid title band (y = 0): WindowTop puts the menu bar in the band
    // (right of the traffic lights) with the tabs directly below;
    // NativeApplication puts only the tabs in the band (the menu is the
    // system menu bar / notch row). Band rows carry the traffic-light /
    // drag-gutter margins; the body's top inset reads the container's
    // laid-out height (`_chromeTop`, synced in tick).
    const bool  bNativeMenu = _menuBarPlacement == EEditorMenuBarPlacement::NativeApplication;
    const float titleH      = context.metrics.chromeInsetTop > 0.0f
                                 ? context.metrics.chromeInsetTop
                                 : kMenuHeight;
    const FMargin bandInsets{context.metrics.chromeInsetLeft,
                             0.0f,
                             context.metrics.chromeDragGutter,
                             0.0f};
    _chromeTop = kMenuHeight; // pre-layout estimate; tick refines from the container

    _titleBar = std::make_shared<UICanvasPanel>("EditorTitleBar");
    _titleBar->setVisibility(EWidgetVisibility::SelfHitTestInvisible);
    (void)ui::attach(*_tree,
                    *_root,
                    _titleBar,
                    ui::canvasSlot()
                        .anchor({0.0f, 0.0f}, {1.0f, 0.0f})
                        .size({0.0f, titleH}));
    (void)ui::attach(*_tree,
                     *_titleBar,
                     ui::border("EditorTitleBarFill")
                         .setStyleKey("panel.titlebar")
                         .setVisibility(EWidgetVisibility::HitTestInvisible)
                         .release(),
                     ui::canvasSlot().fill());

    _topBar = std::static_pointer_cast<UIContainer>(ui::column("EditorTopBar")
                  .setSpacing(0.0f)
                  .setPadding({0.0f, 0.0f})
                  .release());
    // Point anchor + offset moves the min corner only: X spans the window
    // (anchor 0..1), Y stays content-measured (insets here would promote the
    // axis to a full-window stretch and break the body's top inset).
    (void)ui::attach(*_tree,
                     *_root,
                     _topBar,
                     ui::canvasSlot()
                         .anchor({0.0f, 0.0f}, {1.0f, 0.0f})
                         .offset({0.0f, 0.0f}));

    _pageTabBar = std::make_shared<UITabBar>("EditorPageTabs");
    _pageTabBar->_bDraggableTabs = true;
    _pageTabBar->_emptyPlaceholder = "Pages";
    _pageTabBar->_onTabSelected = [this](int index) {
        if (index < 0 || index >= static_cast<int>(_pageTabKeys.size()) || !_dockContext) {
            return;
        }
        (void)_dockContext->activatePanel(_pageTabKeys[static_cast<size_t>(index)]);
    };
    _pageTabBar->_onTabDragBegin = [this](int index, const std::string&) {
        beginPageTabDrag(index);
    };
    _pageTabBar->_onTabReordered = [this](int from, int to) {
        if (!_dockContext || from < 0 || to < 0 ||
            from >= static_cast<int>(_pageTabKeys.size()) ||
            to >= static_cast<int>(_pageTabKeys.size())) {
            return;
        }
        const FDockContext::FPanel* panel =
            _dockContext->findPanelByStableKey(_pageTabKeys[static_cast<size_t>(from)]);
        const FDockContext::FPanel* dest =
            _dockContext->findPanelByStableKey(_pageTabKeys[static_cast<size_t>(to)]);
        if (!panel || !dest) {
            return;
        }
        const FDockNode* leaf = _dockContext->dockModel().findLeafForPanel(panel->id);
        if (!leaf || _dockContext->dockModel().findLeafForPanel(dest->id) != leaf) {
            return;
        }
        int leafFrom = -1;
        int leafTo   = -1;
        for (int i = 0; i < static_cast<int>(leaf->panelIds.size()); ++i) {
            if (leaf->panelIds[static_cast<size_t>(i)] == panel->id) {
                leafFrom = i;
            }
            if (leaf->panelIds[static_cast<size_t>(i)] == dest->id) {
                leafTo = i;
            }
        }
        if (leafFrom < 0 || leafTo < 0) {
            return;
        }
        const size_t insert = static_cast<size_t>(leafTo > leafFrom ? leafTo + 1 : leafTo);
        if (!_dockContext->dockModel().movePanel(panel->id, leaf->id, insert, false)) {
            return;
        }
        std::string key = _pageTabKeys[static_cast<size_t>(from)];
        _pageTabKeys.erase(_pageTabKeys.begin() + from);
        _pageTabKeys.insert(_pageTabKeys.begin() + to, std::move(key));
        _dockContext->notifyDockLayoutListeners();
    };
    _pageTabBar->_canBeginTabDrag = [this](int index) {
        if (!_pageTabBar || index < 0 || index >= static_cast<int>(_pageTabKeys.size())) {
            return false;
        }
        if (_tabSpawners) {
            if (const FEditorTabSpawner* spawner = _tabSpawners->find(_pageTabKeys[static_cast<size_t>(index)])) {
                return canTearOffEditorTab(spawner->detachPolicy);
            }
        }
        UITabButton* button = _pageTabBar->tabAt(index);
        return button && button->_bDraggable;
    };
    {
        auto drop = std::make_shared<UIDropTargetBehavior>();
        drop->canAccept = [this](UIElement&, const UIDragDropOperation& operation, const glm::vec2& point) {
            return acceptPageTabDrop(operation, point);
        };
        drop->canPreview = drop->canAccept;
        drop->handleDrop = [this](UIElement&, const UIDragDropOperation& operation, const glm::vec2&) {
            dropOntoPageTabs(operation);
        };
        _pageTabBar->addBehavior(drop);
    }
    // Row order follows the placement. WindowTop: the menu bar rides the
    // title band (traffic lights left, drag gutter right), the tab strip
    // expands to the row below it. NativeApplication: the tabs ride the band
    // (the menu is the system menu bar) and the body starts right below.
    _menuBar = ui::menuBar("EditorMenu").share();
    if (!bNativeMenu) {
        _menuBar->setPadding({4.0f, 0.0f}); // items fit the band height
        (void)ui::attach(*_tree,
                        *_topBar,
                        _menuBar,
                        ui::boxSlot().margin(bandInsets).preferredSize({0.0f, titleH}));
    }

    // Menu bar labels are the source string (short) as their own key, bound
    // reactively so a language switch re-labels the bar in place: the switch
    // only repaints/re-measures, the chrome tree is never rebuilt.
    // Menu popups rebuild on every open, so action labels are translated as the
    // rows are built (key = the English source string the ActionMap registers):
    // a language switch is reflected the next time the menu opens, with no
    // stale cache. Rows carry the root's action handle, not a reference: a
    // popup lives in the tree's popup layer and must not keep pointing at a
    // command table that its window session took away (makeEditorActionItem).
    _menuBar->addItem("File", [this]() {
        const std::weak_ptr<ActionMap> actions = _rootSession->actionMapHandle();
        return UIMenu::create({
            makeEditorActionItem(actions, "scene.new"),
            makeEditorActionItem(actions, "scene.open"),
            makeEditorActionItem(actions, "scene.save"),
            makeEditorActionItem(actions, "scene.saveAs"),
            UIMenu::FItem::separator(),
            makeEditorActionItem(actions, "app.exit"),
        });
    });
    _menuBar->addItem("Edit", [this]() {
        const std::weak_ptr<ActionMap> actions = activePageRoot()->actionMapHandle();
        return UIMenu::create({
            makeEditorActionItem(actions, "edit.undo"),
            makeEditorActionItem(actions, "edit.redo"),
            UIMenu::FItem::separator(),
            makeEditorActionItem(actions, "selection.duplicate"),
            makeEditorActionItem(actions, "selection.delete"),
        });
    });
    _menuBar->addItem("View", [this]() {
        // Ortho XY is a camera option of the Level viewport (world 2D authoring).
        UIMenu::FItem orthoItem =
            makeEditorActionItem(_rootSession->actionMapHandle(), "viewport.ortho");
        orthoItem.bCheckable    = true;
        orthoItem.bChecked      = _layer && _layer->isEditorOrthoXY();
        std::vector<UIMenu::FItem> items = {
            std::move(orthoItem),
            UIMenu::FItem::separator(),
            makeEditorActionItem(_rootSession->actionMapHandle(), "editor.settings"),
        };
        // Generated editor companions (camera body, light icons) are editor
        // furniture, so the authoring viewport draws them while authoring and
        // on request afterwards. The option belongs to the editor, not the app.
        {
            UIMenu::FItem gizmoItem;
            gizmoItem.label      = "Show Editor Gizmos";
            gizmoItem.bCheckable = true;
            gizmoItem.bChecked   = _layer && _layer->isEditorGizmoShown();
            gizmoItem.action     = [this]() {
                if (_layer) {
                    _layer->setEditorGizmoShown(!_layer->isEditorGizmoShown());
                }
            };
            items.push_back(UIMenu::FItem::separator());
            items.push_back(std::move(gizmoItem));
        }
#if !defined(YA_PROFILING_DISABLED)
        auto channelItem = [](const char* label, EGuiFrameInspectorChannel channel) {
            UIMenu::FItem item;
            item.label     = label;
            item.bCheckable = true;
            item.bChecked  = isGuiFrameInspectorChannelOn(channel);
            item.action   = [channel]() { toggleGuiFrameInspectorChannel(channel); };
            return item;
        };
        items.push_back(UIMenu::FItem::separator());
        items.push_back(channelItem("Frame Inspector HUD", EGuiFrameInspectorChannel::Hud));
        items.push_back(channelItem("Rebuild Flash", EGuiFrameInspectorChannel::Rebuild));
        items.push_back(channelItem("Overdraw Heatmap", EGuiFrameInspectorChannel::Overdraw));
#endif
        return UIMenu::create(std::move(items));
    });

#if defined(__APPLE__)
    if (bNativeMenu) {
        // The native menus re-evaluate the bar's live structure on every
        // open, so check states stay fresh and menus registered later (the
        // Window menu below) appear on the next open/refresh.
        installApplicationMenu([this]() {
            std::vector<FNativeMenuDesc> menus;
            if (_menuBar) {
                for (const UIMenuBar::FEntry& entry : _menuBar->getEntries()) {
                    FNativeMenuDesc desc;
                    desc.title      = entry.label;
                    desc.buildItems = [entry]() {
                        if (!entry.menuFactory) {
                            return std::vector<FNativeMenuItem>{};
                        }
                        auto menu = entry.menuFactory();
                        std::vector<FNativeMenuItem> items;
                        if (menu) {
                            for (UIMenuItem* widget : menu->menuItems()) {
                                if (widget->_bSeparator) {
                                    items.push_back(FNativeMenuItem::separator());
                                    continue;
                                }
                                FNativeMenuItem item;
                                item.label      = widget->_label;
                                item.bCheckable = widget->_bCheckable;
                                item.bChecked   = widget->_bChecked;
                                item.bEnabled   = widget->_bEnabled;
                                item.action     = widget->_onAction;
                                items.push_back(std::move(item));
                            }
                        }
                        return items;
                    };
                    menus.push_back(std::move(desc));
                }
            }
            return menus;
        });
    }
#endif

    // The tab bar is the other row: in the band for native, right under the
    // menu row for window-top.
    (void)ui::attach(*_tree,
                    *_topBar,
                    _pageTabBar,
                    bNativeMenu ? ui::boxSlot().margin(bandInsets)
                                : ui::boxSlot());

    _dockContext = std::make_shared<FDockContext>();
    _dockContext->bAllowFloating = true;
    _dockContext->bAllowTearOff  = true;
    _dockContext->sourceScope    = EDockSourceScope::WindowRoot;
    _dockContext->hostWindowId   = _windowId;
    _ownedDockContext = std::make_shared<FDockContext>();
    _ownedDockContext->bAllowFloating = true;
    _ownedDockContext->bAllowTearOff  = true;
    _ownedDockContext->sourceScope    = EDockSourceScope::EditorOwned;
    _ownedDockContext->hostWindowId   = _windowId;
    _dockSpace = ui::dockSpace("EditorDock").setContext(_dockContext).share();
    (void)ui::attach(*_tree,
                    *_root,
                    _dockSpace,
                    ui::canvasSlot()
                        .fill()
                        .insets(FMargin{editor_density::kChromeInset,
                                        _chromeTop,
                                        editor_density::kChromeInset,
                                        editor_density::kChromeInset}));

    FCanvasSlotArgs floatingFill;
    floatingFill.anchorMin = {0.0f, 0.0f};
    floatingFill.anchorMax = {1.0f, 1.0f};
    _dockFloatingHost = std::make_shared<UIDockFloatingHost>("EditorDockFloatingHost");
    _dockFloatingHost->bindContext(_dockContext);
   (void)_tree->attachToLayer(WidgetTree::ELayer::Popup, _dockFloatingHost, floatingFill);
    _ownedDockFloatingHost = std::make_shared<UIDockFloatingHost>("EditorOwnedDockFloatingHost");
    _ownedDockFloatingHost->bindContext(_ownedDockContext);
   (void)_tree->attachToLayer(WidgetTree::ELayer::Popup, _ownedDockFloatingHost, floatingFill);

    auto persistAll = [this]() { persistDockLayouts(); };
    auto rootFor = [this](EditorRootId id) -> EditorRootSession* { return _roots.find(id); };
    _ownedWorkspace.bind(EditorDockWorkspace::FHost{
        .tree            = _tree.get(),
        .layer           = _layer,
        .selection       = &_rootSession->selection(),
        .actions         = _rootSession->actionMapHandle(),
        .undo            = &_rootSession->undo(),
        .viewportHost    = this,
        .spawners        = _tabSpawners,
        .documents       = _documents,
        .dock            = _ownedDockContext.get(),
        .activeRootId    = _rootSession->id(),
        .targetPlacement = EEditorTabPlacement::EditorOwnedNested,
        .windowId        = _windowId,
        .documentKey     = _layer->getCurrentScenePath(),
        .app             = context.app,
        .presentSurface  = context.presentSurface,
        .persistAll      = persistAll,
        .rootFor         = rootFor,
    });
    _workspace.bind(EditorDockWorkspace::FHost{
        .tree            = _tree.get(),
        .layer           = _layer,
        .selection       = &_rootSession->selection(),
        .actions         = _rootSession->actionMapHandle(),
        .undo            = &_rootSession->undo(),
        .viewportHost    = this,
        .spawners        = _tabSpawners,
        .documents       = _documents,
        .dock            = _dockContext.get(),
        .menuBar         = _menuBar.get(),
        .activeRootId    = _rootSession->id(),
        .targetPlacement = EEditorTabPlacement::WindowRootDock,
        .windowId        = _windowId,
        .documentKey     = _layer->getCurrentScenePath(),
        .nestedWorkspace = &_ownedWorkspace,
        .nestedDock      = _ownedDockContext,
        .app             = context.app,
        .presentSurface  = context.presentSurface,
        .persistAll      = persistAll,
        .rootFor         = rootFor,
    });
    _workspace.buildWindowMenu();
    // Localize the menu-bar labels reactively (key = source string). Window and
    // Layout are registered by buildWindowMenu, so this runs after it. A
    // language switch re-measures and repaints the bar in place.
    if (_menuBar) {
        const char* menuBarKeys[] = {"File", "Edit", "View", "Window", "Layout"};
        for (size_t i = 0; i < std::size(menuBarKeys) && i < _menuBar->itemCount(); ++i) {
            _menuBar->bindItemLabel(i, EditorLocalization::editorText(menuBarKeys[i]).toReactive());
        }
    }
#if defined(__APPLE__)
    if (_menuBarPlacement == EEditorMenuBarPlacement::NativeApplication) {
        // Window entries register after the install; AppKit does not send
        // menuNeedsUpdate for the bar itself, so refresh the titles now.
        refreshApplicationMenu();
    }
#endif
    _workspace.applyWorkspaceLayout();
    _dockContext->fireDockUpdated();
    _ownedDockContext->fireDockUpdated();
    _dockContext->appendOnDockUpdated([this]() { syncPageTabs(); });
    _dockContext->appendOnDockUpdated(persistAll);
    _dockContext->appendOnFloatingUpdated(persistAll);
    _ownedDockContext->appendOnDockUpdated(persistAll);
    _ownedDockContext->appendOnFloatingUpdated(persistAll);
    installDockNoTargetTearOff();
    installEmptyTabBarZoom();
    syncPageTabs();

    if (const std::optional<std::string>& editorTab = app->getDesc().editorTab; editorTab && !editorTab->empty()) {
        _workspace.invokeTab(*editorTab);
    }
    if (_layer) {
        if (const std::optional<std::string>& openAsset = app->getDesc().openAsset; openAsset && !openAsset->empty()) {
            if (const EditorContentOpener* opener =
                    EditorContentOpenerRegistry::get().openerForPath(*openAsset)) {
                (*opener)(*_layer, *openAsset);
            }
            else {
                YA_CORE_WARN("No content opener registered for '{}'", *openAsset);
            }
        }
    }

    _viewportGizmoOverlay = std::make_shared<EditorViewportGizmoOverlay>(_layer->gizmo());
    _viewportGizmoOverlay->setBrush(&_layer->tileBrush());
    _viewOverlayHost.setOverlay(_viewportGizmoOverlay);
    _layer->gizmo().setUndoStack(&_rootSession->undo());
    _layer->tileBrush().setUndoStack(&_rootSession->undo());

    // Chrome that is not otherwise bound reactively (window title, native menu
    // labels, tab spawner titles already handled by panel bindings) refreshes
    // on a language switch. Registered per rebuild; the handle is released in
    // shutdown() and re-taken here, so a rebuilt surface never double-subscribes.
    if (_languageHandle != 0) {
        LocalizationManager::get().removeLanguageChangedListener(_languageHandle);
        _languageHandle = 0;
    }
    _languageHandle = LocalizationManager::get().addLanguageChangedListener([this](std::string_view) {
        // syncWindowTitle() is idempotent and cheap: it returns early when the
        // composed title is unchanged.
        syncWindowTitle();
#if defined(__APPLE__)
        if (_menuBarPlacement == EEditorMenuBarPlacement::NativeApplication) {
            refreshApplicationMenu();
        }
#endif
    });
}

void EditorSurface::applyWindowMetrics(const EditorWindowMetrics& metrics)
{
    if (!_tree) {
        return;
    }
    applyEditorWindowMetrics(*_tree, metrics);
}

/// The body's top inset is the laid-out height of the self-sizing top bar,
/// which overlays the title band and carries every chrome row (menu / tabs,
/// per placement). Read after layout, so adding/removing a row never needs a
/// hand-computed offset. The first frame runs on the constructor's estimate;
/// a changed height re-invalidates the dock slot and lands the next pass.
void EditorSurface::syncChromeTopInset()
{
    if (!_topBar || !_dockSpace) {
        return;
    }
    const Rect2D& rect = _topBar->getLayoutRect();
    const float   top  = rect.extent.y > 0.0f ? rect.extent.y : editor_density::kMenuHeight;
    if (top == _chromeTop) {
        return;
    }
    _chromeTop = top;
    if (_root) {
        if (UISlot* slot = _root->getSlotForChild(*_dockSpace)) {
            if (auto* canvas = slot->as<UICanvasSlot>()) {
                FMargin insets = canvas->getOffsets();
                insets.top     = top;
                canvas->setOffsets(insets);
            }
        }
    }
}

void EditorSurface::persistDockLayouts()
{
    if (_persistLayout) {
        _persistLayout();
        return;
    }
    if (!_dockContext || !_ownedDockContext) {
        return;
    }
    nlohmann::json window;
    window["role"]        = "main";
    window["windowId"]    = _windowId;
    window["bounds"]      = nlohmann::json::array({0, 0, 0, 0});
    window["hasOrigin"]   = false;
    window["monitor"]     = -1;
    window["maximized"]   = false;
    window["windowRoot"]  = _dockContext->exportLayoutJson();
    window["ownedNested"] = _ownedDockContext->exportLayoutJson();
    nlohmann::json document;
    document["version"] = kEditorWindowLayoutVersion;
    document["windows"] = nlohmann::json::array({std::move(window)});
    (void)EditorLayoutLibrary::get().saveOverride(kEditorLayoutWorkspace, document);
}

void EditorSurface::setOnDockNoTargetTearOff(
    std::function<bool(FDockContext&, uint64_t, const glm::vec2&, const glm::vec2&)> fn)
{
    _onDockNoTargetTearOff = std::move(fn);
    installDockNoTargetTearOff();
}

void EditorSurface::installDockNoTargetTearOff()
{
    auto bind = [this](const std::shared_ptr<FDockContext>& dock) {
        if (!dock) {
            return;
        }
        if (!_onDockNoTargetTearOff) {
            dock->realizeNoTargetTearOff = nullptr;
            return;
        }
        FDockContext* raw = dock.get();
        dock->realizeNoTargetTearOff =
            [this, raw](DockPanelId id, const glm::vec2& pos, const glm::vec2& size) {
                return _onDockNoTargetTearOff(*raw, id, pos, size);
            };
    };
    bind(_dockContext);
    bind(_ownedDockContext);
}

void EditorSurface::installEmptyTabBarZoom()
{
    auto toggle = [this]() {
        if (!_presentSurface) {
            return;
        }
        INativeWindow* native = dynamic_cast<INativeWindow*>(_presentSurface->getSurface());
        if (!native) {
            return;
        }
        (void)toggleWindowChromeTitleZoom(*native);
    };
    if (_pageTabBar) {
        _pageTabBar->_onStripDoubleClick = toggle;
    }
}

void EditorSurface::publishTitleClientHits()
{
    if (!_presentSurface) {
        return;
    }
    INativeWindow* native = dynamic_cast<INativeWindow*>(_presentSurface->getSurface());
    if (!native) {
        return;
    }
    std::vector<FWindowChromeRect> hits;
    if (_menuBar) {
        const Rect2D& rect = _menuBar->getLayoutRect();
        if (rect.extent.x > 0.0f && rect.extent.y > 0.0f) {
            hits.push_back(FWindowChromeRect{
                rect.pos.x,
                rect.pos.y,
                rect.extent.x,
                rect.extent.y,
            });
        }
    }
    if (_pageTabBar) {
        const Rect2D& rect = _pageTabBar->getLayoutRect();
        if (rect.extent.x > 0.0f && rect.extent.y > 0.0f) {
            hits.push_back(FWindowChromeRect{
                rect.pos.x,
                rect.pos.y,
                rect.extent.x,
                rect.extent.y,
            });
        }
        YA_CORE_ASSERT(rect.extent.x <= 0.0f || rect.extent.y <= 0.0f || !hits.empty(),
                       "EditorSurface: page tab bar has a layout rect but no title Client hit was published");
    }
    updateWindowChromeTitleClientHits(*native, hits);
}

void EditorSurface::closeViewportContextMenu()
{
    if (!_viewportContextMenu) {
        return;
    }
    std::shared_ptr<UIMenu> menu = std::move(_viewportContextMenu);
    menu->_onDismiss             = nullptr;
    menu->close();
}

void EditorSurface::openViewportContextMenu(const glm::vec2& windowPoint)
{
    if (!_tree || !_layer || !_rootSession || !_layer->canViewportAuthor()) {
        return;
    }

    closeViewportContextMenu();

    std::vector<UIMenu::FItem> items = makeEditorCreateMenuItems(*_layer);
    items.push_back(UIMenu::FItem::separator());
    items.push_back(makeEditorActionItem(_rootSession->actionMapHandle(), "selection.duplicate"));
    items.push_back(makeEditorActionItem(_rootSession->actionMapHandle(), "selection.delete"));

    auto menu = UIMenu::create(std::move(items));
    _viewportContextMenu = menu;
    menu->_onDismiss = [this]() { _viewportContextMenu.reset(); };
    menu->openAt(*_tree, windowPoint);
}

void EditorSurface::setViewportHost(IEditorViewportHost* host)
{
    if (_viewportHost == host) {
        return;
    }
    _viewportHost = host;
    if (_layer) {
        // The widget's presence in the tree is the editor viewport's visibility:
        // the dock detaches it whenever another tab in its stack is selected, and
        // detach recurses into the level editor tab that owns that stack.
        if (host) {
            _layer->addViewportShown();
        }
        else {
            _layer->removeViewportShown();
        }
    }
}

void EditorSurface::pushViewportDisplay()
{
    if (!_viewportHost || !_layer) {
        return;
    }
    const auto& display = _layer->getViewportDisplayImage();
    const bool expectsViewport = _layer->getHierarchyScene() != nullptr;

    auto sourceImage     = display ? display->getImageShared() : nullptr;
    auto sourceImageView = display ? display->getImageViewShared() : nullptr;
    if (!display || !display->isValid() || !sourceImage || !sourceImageView) {
        _viewportHost->setDisplayImage(nullptr, expectsViewport);
        _viewportTexture.reset();
        _viewportImageResource.reset();
        _viewportImageView.reset();
    }
    else if (_viewportTexture &&
             _viewportImageResource == sourceImage &&
             _viewportImageView == sourceImageView) {
        _viewportHost->setDisplayImage(_viewportTexture, false);
    }
    else {
        _viewportImageResource = std::move(sourceImage);
        _viewportImageView     = std::move(sourceImageView);
        _viewportTexture       = Texture::from(
            wrapImageResource(_viewportImageResource, _viewportImageView, "EditorSurfaceViewport"));
        _viewportHost->setDisplayImage(_viewportTexture, false);
    }

    if (_viewportTexture && _viewportHost && _layer) {
        const glm::vec2 device = devicePixelExtent(_viewportHost->imageRect().extent, _layer->viewportPixelDensity());
        const float     dw     = static_cast<float>(_viewportTexture->getWidth());
        const float     dh     = static_cast<float>(_viewportTexture->getHeight());
        // The image widget stretches this texture across the panel's device
        // quad. A gap larger than a rounding pixel is the magnification that
        // blurs the view. Logged once per pair so a resize frame can catch up.
        static int mismatches = 0;
        const bool bMismatch = device.x >= 2.0f && device.y >= 2.0f &&
                               (std::abs(dw - device.x) > 1.5f || std::abs(dh - device.y) > 1.5f);
        if (!bMismatch) {
            mismatches = 0;
        }
        else if (++mismatches == 2) {
            YA_CORE_ERROR("viewport image {}x{} is not the panel device size {}x{}",
                          dw, dh, device.x, device.y);
        }
    }

    // Chrome stacked on the world image is pushed with it: same frame, same
    // origin, same coordinate space (viewport-local logical pixels). A cleared
    // texture collapses the panel, which is also what stops the layer from
    // excluding that area from world input.
    _viewportHost->setPreviewImage(_layer->getViewportPreviewImage(), previewPanelLocalRect());
}

void EditorSurface::openSceneSaveDialog(std::function<void()> onSaved)
{
    if (!_tree || !_root || !_layer) {
        return;
    }

    std::string defaultName = "NewScene";
    if (Scene* scene = _layer->getHierarchyScene(); scene && !scene->getName().empty()) {
        defaultName = scene->getName();
    }
    std::string currentPath;
    if (!_layer->getCurrentScenePath().empty()) {
        currentPath = path_utils::pathToUtf8String(
            std::filesystem::path(_layer->getCurrentScenePath()).parent_path());
    }

    openFilePickerDialog(makeSceneSavePickerRequest(
        std::move(defaultName),
        std::move(currentPath),
        [this, onSaved = std::move(onSaved)](std::string scenePath) {
            if (!_layer) {
                return;
            }
            if (Scene* scene = _layer->getEditableScene()) {
                scene->setName(std::filesystem::path(scenePath).stem().string());
            }
            if (App* app = App::get()) {
                if (!app->getSceneServices().saveScene(scenePath)) {
                    return;
                }
            }
            _layer->setCurrentScenePath(scenePath);
            _layer->clearSceneDirty();
            YA_CORE_INFO("Scene saved to: {}", scenePath);
            if (onSaved) {
                onSaved();
            }
        }));
}

void EditorSurface::promptUnsavedChanges(std::function<void()> proceed)
{
    if (!_tree || !_layer) {
        if (proceed) {
            proceed();
        }
        return;
    }
    if (!_confirm) {
        _confirm = std::make_unique<EditorConfirmDialog>();
    }
    if (_confirm->isOpen()) {
        return;
    }

    FEditorConfirmRequest request;
    request.title    = "Unsaved Changes";
    request.message  = "The current scene has unsaved changes. Save before continuing?";
    request.onPrimary = [this, proceed]() { saveThenContinue(proceed); };
    request.onSecondary = [this, proceed]() {
        if (_layer) {
            _layer->clearSceneDirty();
        }
        if (proceed) {
            proceed();
        }
    };
    _confirm->open(*_tree, std::move(request));
}

void EditorSurface::saveThenContinue(std::function<void()> proceed)
{
    if (!_layer) {
        return;
    }
    if (!_layer->getCurrentScenePath().empty()) {
        _layer->cmdSaveScene();
        if (_layer->isSceneDirty()) {
            return;
        }
        if (proceed) {
            proceed();
        }
        return;
    }
    openSceneSaveDialog(std::move(proceed));
}

void EditorSurface::syncWindowTitle()
{
    if (!_presentSurface || !_layer) {
        return;
    }
    INativeWindow* native = dynamic_cast<INativeWindow*>(_presentSurface->getSurface());
    if (!native) {
        return;
    }

    std::string title = "YA Editor";
    const std::string& path = _layer->getCurrentScenePath();
    if (!path.empty()) {
        title += " - ";
        title += std::filesystem::path(path).filename().string();
    }
    else {
        title += " - Untitled";
    }
    if (_layer->isSceneDirty()) {
        title += " *";
    }
    if (_windowTitle == title) {
        return;
    }
    _windowTitle = title;
    native->setTitle(_windowTitle);
}

void EditorSurface::openAssetPickerDialog(type_index_t refType,
                                          std::string currentPath,
                                          std::function<void(std::string)> onPicked)
{
    const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
    if (!desc) {
        return;
    }
    openFilePickerDialog(makeAssetPickerRequest(*desc, std::move(currentPath), std::move(onPicked)));
}

void EditorSurface::showContentBrowser()
{
    (void)_workspace.invokeTab("content-browser");
}

bool EditorSurface::invokeTab(std::string_view tabId)
{
    return _workspace.invokeTab(tabId);
}

bool EditorSurface::openDocumentEditor(EEditorDocumentKind kind, std::string key)
{
    if (key.empty() || !_documents) {
        return false;
    }
    EditorRootId rootId = kInvalidEditorRootId;
    switch (kind) {
    case EEditorDocumentKind::UI: {
        // The designer session owns the live preview; the document session this
        // function opens only binds the page. Every UI entry point funnels
        // through here, so the load must reach the session or the page opens
        // with "No UI document".
        if (!_layer || !_layer->getEditorUIDesignerSession().openDocument(key)) {
            return false;
        }
        rootId = kUIEditorRootId;
        break;
    }
    case EEditorDocumentKind::Material: {
        rootId = kMaterialEditorRootId;
        break;
    }
    case EEditorDocumentKind::Script: {
        rootId = kScriptEditorRootId;
        break;
    }
    default: {
        return false;
    }
    }
    EditorRootSession* root = _roots.find(rootId);
    if (!root) {
        return false;
    }
    EditorDocumentSession* session = _documents->open({kind, key}, EEditorDocumentClosePolicy::RejectIfDirty);
    if (!session) {
        return false;
    }
    root->bindDocument(session);
    (void)_documents->claimPreview(session->id());
    const char* tabId = editorRootTabId(rootId);
    return tabId && invokeTab(tabId);
}

void EditorSurface::openNamePrompt(FEditorNamePrompt request)
{
    if (!_tree || !_root) {
        return;
    }
    if (!_namePrompt) {
        _namePrompt = std::make_unique<EditorNamePrompt>();
    }
    _namePrompt->open(*_tree, std::move(request));
}

void EditorSurface::openFilePickerDialog(FEditorFilePickerRequest request)
{
    if (!_tree || !_root) {
        return;
    }
    if (!_filePicker) {
        _filePicker = std::make_unique<EditorFilePickerDialog>();
    }
    _filePicker->open(*_tree, std::move(request));
}

void EditorSurface::openEditorSettingsDialog()
{
    if (!_tree || !_root || !_layer) {
        return;
    }
    if (!_settings) {
        _settings = std::make_unique<EditorSettingsDialog>();
    }
    EditorLayer* layer = _layer;
    App* app = _app;
    _settings->open(*_tree, FEditorSettingsBindings{
        .samplerIndex = [layer]() { return layer->getViewportSamplerType(); },
        .setSamplerIndex = [layer](int index) { layer->setViewportSamplerType(index); },
        .showCameraOverlay = [layer]() { return layer->shouldShowViewportCameraOverlay(); },
        .setShowCameraOverlay = [layer](bool enabled) { layer->setShowViewportCameraOverlay(enabled); },
        .scenePathDraft = [layer]() { return layer->getDefaultScenePathDraft(); },
        .setScenePathDraft = [layer](std::string path) { layer->setDefaultScenePathDraft(std::move(path)); },
        .scenePathDirty = [layer]() { return layer->isDefaultScenePathDirty(); },
        .scenePathExists = [layer]() { return layer->defaultScenePathExists(); },
        .applyScenePath = [layer]() { layer->applyDefaultScenePathDraft(); },
        .resetScenePath = [layer]() { layer->resetDefaultScenePathDraft(); },
        .fontOptions = []() { return ui_font_settings::availableFaces(); },
        .fontFace = []() { return ui_font_settings::faceId(); },
        .setFontFace = [app](std::string faceId) {
            // Swap the stack here; no tree invalidation is needed. The reload
            // bumps FontManager's atlas revision, and WidgetTree polls it at the
            // start of the NEXT snapshot, so every label re-measures against the
            // new metrics on the coming frame without a bespoke dirty hook.
            IRender* render = app ? app->getRenderServices().getRender() : nullptr;
            if (render) {
                ui_font_settings::applyAndStore(*render, faceId);
            }
        },
        // "en" is the English passthrough (no table, keys display as written);
        // the manager represents that as "". Map both directions so the
        // dropdown shows a real id while the manager stays global-language-free.
        .language = []() {
            const std::string& current = LocalizationManager::get().language();
            return current.empty() ? std::string("en") : current;
        },
        .setLanguage = [](std::string language) {
            const std::string managerLanguage = (language == "en") ? std::string{} : language;
            EditorLocalization::setEditorLanguage(managerLanguage);
            // Persist the pick so it survives a restart.
            ConfigManager::Editor("editor").set("locale.language", language).flush();
        },
        .languageOptions = []() { return std::vector<std::string>{"en", "zh"}; },
        .openFilePicker = [this](FEditorFilePickerRequest request) {
            openFilePickerDialog(std::move(request));
        },
    });
}

void EditorSurface::publishViewportRect()
{
    if (!_viewportHost || !_layer) {
        return;
    }
    const Rect2D rect = _viewportHost->imageRect();
    // Panel geometry, both rects of it: the world image and the camera preview
    // panel stacked on it. The layer needs the second one because chrome sits
    // over the world image, so a point on the panel must not map to a world
    // point (see EditorLayer::screenToViewport).
    const Rect2D previewLocal = previewPanelLocalRect();
    _layer->notifyViewportWidgetRect(
        rect,
        Rect2D{
            .pos    = rect.pos + previewLocal.pos,
            .extent = previewLocal.extent,
        });
    const bool hovered = _viewportHost->isHovered();
    const bool focused = _viewportHost->isFocused() || hovered;
    _layer->setViewportHoverFocus(hovered, focused);
}

Rect2D EditorSurface::previewPanelLocalRect() const
{
    if (!_layer || !_layer->getViewportPreviewImage() || !_viewportHost) {
        return {};
    }
    // Viewport-local, computed from the same rect the panel is placed with, so
    // the chrome and the layer's input exclusion never disagree.
    return EditorViewProducer::previewRect(_viewportHost->imageRect());
}

void EditorSurface::syncViewportHostState(const FEditorSurfaceContext& context)
{
    if (!_viewportHost) {
        return;
    }

    FEditorViewportHostState state{};
    state.widgetRect = _viewportHost->imageRect();
    state.extent       = state.widgetRect.extent;
    state.pixelDensity = context.metrics.dpiScale > 0.0f ? context.metrics.dpiScale : 1.0f;
    state.bHovered   = isViewportHovered();
    state.bFocused   = isViewportFocused();
    state.view       = context.view;
    state.projection = context.projection;

    _viewOverlayHost.syncHost(state);
}

EWidgetRouteResult EditorSurface::dispatchEvent(const Event& event, const glm::vec2& windowPoint)
{
    if (!_tree) {
        return EWidgetRouteResult::NotHandled;
    }

    if (event.getEventType() == EEvent::MouseButtonPressed && _presentSurface) {
        const auto& press = static_cast<const MouseButtonPressedEvent&>(event);
        if (press.GetMouseButton() == EMouse::Left && press.clickCount() >= 2) {
            if (INativeWindow* native = dynamic_cast<INativeWindow*>(_presentSurface->getSurface())) {
                if (handleWindowChromeTitleDoubleClick(*native, windowPoint.x, windowPoint.y)) {
                    return EWidgetRouteResult::HandledExclusive;
                }
            }
        }
    }

    bool bPopupOpen = false;
    if (UIElement* popup = _tree->getLayer(WidgetTree::ELayer::Popup)) {
        bPopupOpen = !popup->getChildren().empty();
    }
    if (handleGuiFrameInspectorHudInput(event, windowPoint, _tree->getLogicalExtent(), bPopupOpen)) {
        return EWidgetRouteResult::HandledExclusive;
    }

    constexpr float kViewportContextDragSlop = 4.0f;
    // World interaction only on the world image. Chrome stacked over it (the
    // camera preview panel) answers through the GUI router instead, so a gizmo
    // handle drawn underneath the panel does not steal a click on the panel.
    const bool bOnWorldImage = isPointInViewport(windowPoint) && _viewportHost->isWorldPoint(windowPoint);
    const bool overlayCandidate =
        _viewportHost &&
        (bOnWorldImage || _viewOverlayHost.wantsPointerCapture() ||
         _bViewportRightPressPending);
    if (overlayCandidate) {
        const glm::vec2 localPoint = windowPoint - _viewportHost->imageRect().pos;
        const EWidgetRouteResult overlayResult = _viewOverlayHost.dispatchEvent(event, localPoint);
        if (overlayResult != EWidgetRouteResult::NotHandled) {
            _bViewportRightPressPending = false;
            return overlayResult;
        }
    }

    WidgetEventContext ctx;
    ctx.logicalPoint = windowPoint;
    const EWidgetRouteResult routed = _tree->dispatchEvent(event, ctx);

    if (event.getEventType() == EEvent::MouseButtonPressed && isPointInViewport(windowPoint) &&
        _viewportHost &&
        (routed != EWidgetRouteResult::HandledExclusive || isViewportHovered())) {
        _viewportHost->takeKeyboardFocus();
    }

    const bool canAuthor = _layer && _layer->canViewportAuthor();
    switch (event.getEventType()) {
    case EEvent::MouseButtonPressed: {
        const auto& mouseEvent = static_cast<const MouseButtonPressedEvent&>(event);
        if (mouseEvent.GetMouseButton() != EMouse::Right) {
            break;
        }
        _bViewportRightPressPending = false;
        if (canAuthor && bOnWorldImage) {
            _bViewportRightPressPending = true;
            _viewportRightPressPos      = windowPoint;
        }
        if (routed == EWidgetRouteResult::HandledExclusive && !isViewportHovered()) {
            _bViewportRightPressPending = false;
        }
        break;
    }
    case EEvent::MouseMoved: {
        if (_bViewportRightPressPending &&
            glm::length(windowPoint - _viewportRightPressPos) > kViewportContextDragSlop) {
            _bViewportRightPressPending = false;
        }
        break;
    }
    case EEvent::MouseButtonReleased: {
        const auto& mouseEvent = static_cast<const MouseButtonReleasedEvent&>(event);
        if (mouseEvent.GetMouseButton() != EMouse::Right) {
            break;
        }
        const bool openMenu =
            _bViewportRightPressPending && canAuthor && bOnWorldImage;
        _bViewportRightPressPending = false;
        if (openMenu) {
            openViewportContextMenu(windowPoint);
            return EWidgetRouteResult::HandledExclusive;
        }
        break;
    }
    default:
        break;
    }

    if (routed != EWidgetRouteResult::NotHandled) {
        return routed;
    }
    if (event.getEventType() == EEvent::KeyPressed) {
        EditorRootSession* root = activePageRoot();
        if (root && root->actions().dispatchKey(static_cast<const KeyPressedEvent&>(event), wantsTextInput())) {
            return EWidgetRouteResult::HandledExclusive;
        }
    }
    return routed;
}

bool EditorSurface::isPointInViewport(const glm::vec2& windowPoint) const
{
    if (!_viewportHost) {
        return false;
    }
    const Rect2D rect = _viewportHost->imageRect();
    return windowPoint.x >= rect.pos.x && windowPoint.x < rect.pos.x + rect.extent.x &&
           windowPoint.y >= rect.pos.y && windowPoint.y < rect.pos.y + rect.extent.y;
}

bool EditorSurface::isViewportHovered() const
{
    return _viewportHost && _viewportHost->isHovered();
}

bool EditorSurface::isViewportFocused() const
{
    return _viewportHost && _viewportHost->isFocused();
}

bool EditorSurface::wantsTextInput() const
{
    return _tree && _tree->wantsTextInput();
}

EditorRootSession* EditorSurface::activePageRoot() const
{
    if (_pageTabBar && _tabSpawners) {
        const int index = _pageTabBar->getSelectedIndex();
        if (index >= 0 && index < static_cast<int>(_pageTabKeys.size())) {
            const FEditorTabSpawner* spawner = _tabSpawners->find(_pageTabKeys[static_cast<size_t>(index)]);
            if (spawner && spawner->ownerEditorId != kInvalidEditorRootId) {
                if (EditorRootSession* root = _roots.find(spawner->ownerEditorId)) {
                    return root;
                }
            }
        }
    }
    return _rootSession;
}

void EditorSurface::syncPageTabs()
{
    if (!_pageTabBar || !_dockContext) {
        return;
    }

    std::vector<std::string> keys;
    std::vector<std::string> titles;
    std::vector<bool> closable;
    std::vector<std::shared_ptr<Reactive<std::string>>> titleBindings;
    int selected = -1;
    DockNodeId pageLeaf = _dockContext->dockModel().findFirstLeafWithRole(EDockLeafRole::Page);
    if (pageLeaf == kInvalidDockNodeId) {
        for (const DockNodeId id : _dockContext->dockModel().leafIds()) {
            if (const FDockNode* leaf = _dockContext->dockModel().findNode(id);
                leaf && leaf->bHideTabBar) {
                pageLeaf = id;
                break;
            }
        }
    }
    const FDockNode* leaf = pageLeaf != kInvalidDockNodeId ? _dockContext->dockModel().findNode(pageLeaf)
                                                           : nullptr;
    if (leaf && leaf->kind == EDockNodeKind::Stack) {
        if (!leaf->bHideTabBar) {
            (void)_dockContext->dockModel().setHideTabBar(leaf->id, true);
        }
        if (_dockSpace) {
            _dockSpace->syncTabBarVisibility();
        }
        for (const DockPanelId panelId : leaf->panelIds) {
            const FDockPanelRecord* record = _dockContext->dockModel().findPanel(panelId);
            if (!record) {
                continue;
            }
            if (_tabSpawners) {
                const FEditorTabSpawner* spawner = _tabSpawners->find(record->stableKey);
                if (spawner && spawner->scope != EEditorTabScope::WindowRootEditor) {
                    continue;
                }
            }
            if (panelId == leaf->selectedPanel) {
                selected = static_cast<int>(keys.size());
            }
            keys.push_back(record->stableKey);
            titles.push_back(record->title);
            closable.push_back(record->closable);
            const FDockContext::FPanel* panel = _dockContext->findPanel(panelId);
            titleBindings.push_back(panel ? panel->titleBinding : nullptr);
        }
    }

    std::vector<bool> draggable(keys.size(), true);
    if (_tabSpawners) {
        for (size_t i = 0; i < keys.size(); ++i) {
            const FEditorTabSpawner* spawner = _tabSpawners->find(keys[i]);
            if (spawner) {
                draggable[i] = canTearOffEditorTab(spawner->detachPolicy);
            }
        }
    }

    if (keys != _pageTabKeys || _pageTabBar->tabCount() != static_cast<int>(keys.size())) {
        _pageTabBar->clearTabs();
        _pageTabKeys = keys;
        for (size_t i = 0; i < keys.size(); ++i) {
            UITabButton* button = _pageTabBar->addTab(titles[i]);
            button->_bClosable  = closable[i];
            button->_bDraggable = draggable[i];
            if (closable[i]) {
                const std::string key = keys[i];
                button->_onClose = [this, key]() {
                    if (_dockContext) {
                        (void)_dockContext->closePanel(key);
                    }
                };
            }
        }
    }
    for (int i = 0; i < _pageTabBar->tabCount() && i < static_cast<int>(draggable.size()); ++i) {
        if (UITabButton* button = _pageTabBar->tabAt(i)) {
            button->_bDraggable = draggable[static_cast<size_t>(i)];
        }
    }
    // Bind the (possibly reactive) panel title to every page tab, including
    // ones that already existed: a language switch then repaints/ re-measures
    // the strip in place, with no dock rebuild and no layout change.
    for (size_t i = 0; i < titleBindings.size() && i < static_cast<size_t>(_pageTabBar->tabCount()); ++i) {
        if (titleBindings[i]) {
            if (UITabButton* button = _pageTabBar->tabAt(static_cast<int>(i))) {
                button->bindLabel(titleBindings[i]);
            }
        }
    }
    if (selected >= 0) {
        _pageTabBar->syncSelectedTab(selected);
    }
}

void EditorSurface::beginPageTabDrag(int index)
{
    if (!_tree || !_dockContext || index < 0 || index >= static_cast<int>(_pageTabKeys.size())) {
        return;
    }
    UITabButton* button = _pageTabBar ? _pageTabBar->tabAt(index) : nullptr;
    if (!button || !_pageTabBar->allowsArmedTabDrag(*button)) {
        return;
    }
    if (_tabSpawners) {
        if (const FEditorTabSpawner* spawner = _tabSpawners->find(_pageTabKeys[static_cast<size_t>(index)]);
            spawner && !canTearOffEditorTab(spawner->detachPolicy)) {
            return;
        }
    }
    const FDockContext::FPanel* panel = _dockContext->findPanelByStableKey(_pageTabKeys[static_cast<size_t>(index)]);
    const FDockPanelRecord* record = panel ? _dockContext->dockModel().findPanel(panel->id) : nullptr;
    if (!panel || !record) {
        return;
    }
    const DockPanelId panelId = panel->id;
    std::string label = record->title;
    auto operation = FDockPanelDragDropOp::make(panelId, std::move(label), _dockContext.get());
    if (canCloseEditorWindow(_windowId) && _dockContext->panelStableKeys().size() == 1) {
        operation->bHideSourceWindowOnLeave = true;
    }
    DragSessionObserver observer;
    observer.onFinished = [this, panelId](EDragFinishResult result, const glm::vec2& logicalPoint, std::string_view) {
        if (result == EDragFinishResult::Dropped || result == EDragFinishResult::Cancelled) {
            return;
        }
        if (logicalPoint.x < -10000.0f || logicalPoint.y < -10000.0f) {
            return;
        }
        if (result == EDragFinishResult::NoTarget && _dockContext && _dockContext->bAllowTearOff) {
            const glm::vec2 size{320.0f, 240.0f};
            bool bHandled = false;
            if (_dockContext->realizeNoTargetTearOff) {
                // Host hook: the surface re-installs it per window
                // (installDockNoTargetTearOff) and it stays re-armable from
                // inside the call. Copy first so the running closure survives.
                const auto realizeTearOff = _dockContext->realizeNoTargetTearOff;
                bHandled = realizeTearOff(panelId, logicalPoint, size);
            }
            if (!bHandled) {
                _dockContext->tearOffPanel(panelId, logicalPoint, size);
            }
            _dockContext->fireFloatingUpdated();
            _dockContext->notifyDockLayoutListeners();
        }
    };
    _tree->beginDrag(_pageTabBar.get(), std::move(operation), std::move(observer));
}

bool EditorSurface::acceptPageTabDrop(const UIDragDropOperation& operation, const glm::vec2&)
{
    const auto* dockOp = operation.as<FDockPanelDragDropOp>();
    if (!dockOp || !_dockContext || dockOp->panelId == kInvalidDockPanelId) {
        return false;
    }
    const FDockContext* source = dockOp->sourceContext ? dockOp->sourceContext : _dockContext.get();
    const FDockPanelRecord* record = source->dockModel().findPanel(dockOp->panelId);
    const FDockContext::FPanel* panel = source->findPanel(dockOp->panelId);
    if (!record || !panel) {
        return false;
    }
    if (_tabSpawners) {
        const FEditorTabSpawner* spawner = _tabSpawners->find(record->stableKey);
        if (!spawner || spawner->scope != EEditorTabScope::WindowRootEditor) {
            return false;
        }
        FEditorTabDragPayload payload;
        payload.tabId = spawner->tabId;
        payload.scope = spawner->scope;
        payload.ownerEditorId = panel->ownerEditorId != 0
                                    ? static_cast<EditorRootId>(panel->ownerEditorId)
                                    : spawner->ownerEditorId;
        payload.detachPolicy = spawner->detachPolicy;
        if (!canAcceptEditorDrop(payload, EEditorTabPlacement::WindowPageTab, kInvalidEditorRootId)) {
            return false;
        }
    }
    return true;
}

void EditorSurface::dropOntoPageTabs(const UIDragDropOperation& operation)
{
    const auto* dockOp = operation.as<FDockPanelDragDropOp>();
    if (!dockOp || !_dockContext) {
        return;
    }
    DockPanelId panelId = dockOp->panelId;
    const bool bImport = dockOp->sourceContext && dockOp->sourceContext != _dockContext.get();
    if (bImport) {
        std::optional<FDockContext::FDockExtractedPanel> extracted =
            dockOp->sourceContext->extractPanel(panelId);
        if (!extracted) {
            return;
        }
        panelId = _dockContext->adoptPanel(std::move(*extracted));
        if (panelId == kInvalidDockPanelId) {
            return;
        }
    }
    DockNodeId pageLeaf = _dockContext->dockModel().findFirstLeafWithRole(EDockLeafRole::Page);
    if (pageLeaf == kInvalidDockNodeId) {
        return;
    }
    if (_dockContext->dockModel().findLeafForPanel(panelId)) {
        (void)_dockContext->dockModel().movePanel(panelId, pageLeaf);
    }
    else {
        (void)_dockContext->dockModel().addPanel(panelId, pageLeaf);
    }
    (void)_dockContext->dockModel().setHideTabBar(pageLeaf, true);
    if (const FDockPanelRecord* record = _dockContext->dockModel().findPanel(panelId)) {
        (void)_dockContext->activatePanel(record->stableKey);
    }
    else {
        (void)_dockContext->dockModel().selectPanel(panelId);
        _dockContext->fireDockUpdated();
        return;
    }
    _dockContext->fireDockUpdated();
}

} // namespace ya
