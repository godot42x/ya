#pragma once

// ============================================================================
// UIElement - the Game UI widget base class (ui-widget-tree-refactor Phase 1).
//
// Semantics ported from the legacy Node2D UI path, minus every Scene/Node/ECS
// assumption:
//   - NOT a scene node: no Node inheritance, no entity, no scene-tree
//     membership; ownership is shared (UIElementRef) and the visual parent is
//     a non-owning pointer.
//   - detached by default: an element only participates in layout/input/paint
//     once a WidgetTree attaches it (single visual parent enforced by the tree).
//   - layout/paint/input properties keep the proven Node2D semantics:
//     anchor math, visibility axes, zOrder paint order, Pass/Stop hit filter.
//
// Naming note: this module intentionally uses EWidget* enum names to keep
// widget-tree concepts distinct from unrelated scene/UI enum families.
// ============================================================================

#include "Core/Common/Types.h"
#include "Core/Event.h"
#include "Core/Input/Cursor.h"
#include "Core/Reflection/Reflection.h"
#include "GUI/Widgets/DragDropOperation.h"
#include "GUI/Widgets/UIBehavior.h"
#include "GUI/Widgets/UIBehaviorSpec.h"

#include <glm/glm.hpp>

#include <concepts>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <vector>

namespace ya
{

/// Per-widget event routing at the game boundary (same semantics as the
/// legacy EUIHitFilter): Pass nodes respond but never block; Stop nodes
/// consume exclusively.
enum class EWidgetHitFilter : uint8_t
{
    Pass,
    Stop,
};

/// Render / hit-test / layout state (UMG Visibility semantics), identical to
/// the legacy EUIVisibility.
enum class EWidgetVisibility : uint8_t
{
    Visible,             // render + self hit + children hit + layout space
    Hidden,              // no render, no hit; keeps layout space
    Collapsed,           // no render, no hit; no layout space
    HitTestInvisible,    // renders; self not hittable, children still are
    SelfHitTestInvisible // renders; the whole subtree is not hittable
};

/// Keyboard focus participation (gui-app-bootstrap Phase 2).
///   None      - default: never focused by Tab traversal, skipped by the
///               tree's stable-order focus walk
///   Focusable - participates in Tab / Shift+Tab traversal
enum class EWidgetFocusPolicy : uint8_t
{
    None,
    Focusable,
};

/// Mouse cursor shown while this widget is hovered. See `ECursorType` in
/// Core/Input/Cursor.h; the host applies it through `OsCursor`.

struct WidgetTree;
struct FDragDetectedEvent
{
    glm::vec2 startPoint{};
    glm::vec2 currentPoint{};
};
struct DragSessionObserver;
struct WidgetAttachment;
struct UIElement;
class UISlot;
class UILayout;
class ReactiveBase;

/// Animatable-property seam (the descriptor types are owned by
/// GUI/Widgets/UIAnimation.h; UIElement only consumes them).
struct FUIAnimPropertyDesc;
struct FUIAnimPropertyTable;
struct FUIAnimValue;

using UIElementRef = std::shared_ptr<UIElement>;
using FChildSlotInitializer = std::function<void(UIElement&, UISlot&)>;

class UIFrameBuilder;

/// One delivery stage in an explicit WidgetTree route. Existing controls
/// continue to receive target delivery through handleInputEvent(); preview
/// and bubble hooks are introduced separately so the route model can grow
/// without duplicating leaf-control behavior.
enum class EWidgetEventRoutePhase : uint8_t
{
    Preview,
    Target,
    Bubble,
};

/// Event context for widget hit-testing / event dispatch. `logicalPoint` is
/// in tree-local logical pixels (top-left origin, Y down) — the host converts
/// window coordinates before dispatch.
struct WidgetEventContext
{
    glm::vec2 logicalPoint = {0.0f, 0.0f};
    /// Set by WidgetTree when the event is routed through pointer capture:
    /// widgets may then accept events outside their own rect (and must not
    /// rely on their own hit test).
    bool bViaCapture = false;
    EWidgetEventRoutePhase phase = EWidgetEventRoutePhase::Target;
};

/// Why a widget was invalidated (diagnostics, GI-001). An enum, not a string,
/// so the hot path never allocates: names resolve only when a trace is dumped.
/// Recorded on the widget (_lastInvalidationReason) and aggregated by the
/// owning tree into transition counters.
enum class EUIInvalidationReason : uint8_t
{
    None,                  // no invalidation observed (clean frame)
    PaintProperty,         // transient/visual property write (e.g. VisualFlag)
    LayoutProperty,        // layout-affecting property write
    ReactivePaint,         // ReactiveBase::notifyDependents at Paint granularity
    ReactiveLayout,        // ReactiveBase::notifyDependents at Layout granularity
    ChildStructure,        // attach/detach/reparent -> tree layout invalidation
    GeometryChanged,       // setLayoutRect detected a rect move/resize
    BuildContextChanged,   // build context (scale/offset) cache invalidation
    InheritedPaintContext, // inherited paint context (clip/visibility) invalidation
    ResourceReady,         // font atlas / brush texture became available
    Volatile,              // _bVolatile per-frame rebuild (implicit, not a transition)
};

/// Declared invalidation scope of a property write (GI-104). Each runtime
/// property has exactly one stable impact contract: its setter declares the
/// impact here instead of choosing a dirty API directly, so a caller cannot
/// silently downgrade a Layout change to a Paint-only repaint.
enum class EUIPropertyImpact : uint8_t
{
    None,                // no invalidation (e.g. runtime-only callback storage)
    Paint,               // repaint this widget only
    Layout,              // re-run measure + arrange (implies repaint)
    SubtreePaintContext, // clip / visibility / inherited render transform
};

struct YA_GUI_API UIElement : public std::enable_shared_from_this<UIElement>
{
    YA_REFLECT_BEGIN(UIElement)
    YA_REFLECT_FIELD(_name)
    YA_REFLECT_FIELD(_visibility, .instanceEditable())
    YA_REFLECT_FIELD(_zOrder, .instanceEditable())
    // _pivot is reserved (rotation/scale not implemented): authorable but not
    // per-instance overridable yet.
    YA_REFLECT_FIELD(_pivot)
    YA_REFLECT_FIELD(_hitFilter, .instanceEditable())
    YA_REFLECT_FIELD(_focusPolicy, .instanceEditable())
    YA_REFLECT_FIELD(_styleKey, .instanceEditable())
    YA_REFLECT_END()

    explicit UIElement(std::string name = "Widget", std::string styleKey = {});
    virtual ~UIElement();

    UIElement(const UIElement&)            = delete;
    UIElement& operator=(const UIElement&) = delete;

    /// Lifecycle hook invoked by WidgetTree immediately before this widget
    /// (and its subtree) is attached. Compound widgets use it to construct
    /// their internal DSL exactly once.
    virtual void prepareForAttach() {}
    /// Lifecycle hook invoked after this widget has joined a WidgetTree.
    /// The style key moved: a widget that takes GEOMETRY from its style (rather than
    /// hard-coding it) re-reads it here. Called from setStyleKey after the key is stored.
    virtual void onStyleKeyChanged() {}
    virtual void onAttached() {}
    /// Lifecycle hook invoked before this widget leaves its WidgetTree.
    virtual void onDetached() {}
    /// A composite owns the colour of a part: it pushes once per state change.
    /// Direction matters - the part never walks up to find a colour.
    virtual void onInheritedTextColor(std::optional<glm::vec4> /*color*/) {}
    /// The widget's own per-frame hook, called by WidgetTree once per frame
    /// while enableTick() is on and the widget is visible in the tree.
    /// Behaviours are separate registrations ticked by the tree directly, so
    /// an override never has to forward for them.
    virtual void tick(float deltaSeconds);
    /// Whether any frame registration of this widget is on (its own tick or
    /// an IUITickable behaviour). Diagnostics only: the tree keeps a
    /// registration list and never asks this per frame.
    [[nodiscard]] bool wantsTick() const;
    /// Register this widget's own tick() with its tree (now, or when it is
    /// attached). There are two doors into the frame and each is its own
    /// registration:
    ///   - this one, called from the widget's OWN class, which overrides
    ///     tick() because the per-frame state lives in that type;
    ///   - addBehavior(an IUITickable behaviour) for per-frame work that is not
    ///     the widget's type (tween, a dialog refreshing itself); the
    ///     behaviour switches itself with IUITickable::setTickEnabled.
    /// Only visible widgets are ticked, so opting in never keeps a collapsed
    /// or hidden subtree busy.
    void enableTick(bool enabled = true);
    [[nodiscard]] bool isTickEnabled() const { return _bTickEnabled; }

    /// Parts that are not this widget's own type (tween, drag, drop, script).
    /// Each joins the per-capability lists it declared (UIBehaviorWith<Self,
    /// ...>); dispatch reads those lists through behaviorsOf<I>(). A lifetime
    /// tween belongs here (animate() -> UIAnimatorBehavior), not on a parallel
    /// clock. At most one behaviour per kind: a second one is rejected
    /// (returns false), so findBehavior<T>() always names a single instance.
    bool addBehavior(const UIBehaviorRef& behavior);
    void removeBehavior(const UIBehavior& behavior);
    [[nodiscard]] bool hasBehavior(const UIBehavior& behavior) const;
    /// The behaviour of kind `T`, or null. Scans the compile-time kind keys;
    /// no RTTI, no pointer chasing.
    template <std::derived_from<UIBehavior> T>
    [[nodiscard]] T* findBehavior() const
    {
        static_assert(std::is_final_v<T>, "findBehavior<T>: T is a concrete (final) behaviour kind");
        if (!_behaviorIndex) {
            return nullptr;
        }
        const std::vector<type_index_t>& kinds = _behaviorIndex->kinds;
        for (size_t i = 0; i < kinds.size(); ++i) {
            if (kinds[i] == type_index_v<T>) {
                return static_cast<T*>(_behaviors[i].get());
            }
        }
        return nullptr;
    }
    /// Behaviours implementing capability interface `I`, in attach order.
    template <typename I>
    [[nodiscard]] std::span<I* const> behaviorsOf() const
    {
        if (!_behaviorIndex) {
            return {};
        }
        return std::get<std::vector<I*>>(_behaviorIndex->byCapability);
    }

    // === Identity ===
    std::string _name;
    /// Optional stable identity for dumps and list-row reuse. Empty for
    /// hand-authored widgets; the DSL builder copies its key here.
    std::string _stableKey;
    /// Stable registry type ID, set by UITypeRegistry::createInstance (empty
    /// for framework-internal / direct make_shared instances).
    std::string _typeId;
    const uint64_t _runtimeId;
    /// Theme catalog key. Empty disables theme lookup. Styled subclasses pass
    /// their family default through the constructor ("button", "panel", ...).
    std::string _styleKey;
    /// Authored behaviour descriptions (UIDocument `behaviors`). Opaque here:
    /// not reflected, not painted, not laid out, never turned into behaviours
    /// by the GUI (see IUIBehaviorActivator). Kept on the widget so a document
    /// survives instantiate -> fromWidget.
    std::vector<FUIBehaviorSpec> _behaviorSpecs;

    /// Runtime type identity for reflection-based field serialization
    /// (UIDocument). Registry owns the authoring type ID; this is the C++
    /// class identity.
    [[nodiscard]] virtual type_index_t getTypeIndex() const { return ya::type_index_v<UIElement>; }
    /// Reflected TStyle identity for catalog lookup. Unstyled widgets return 0.
    [[nodiscard]] virtual type_index_t getStyleTypeIndex() const { return 0; }
    [[nodiscard]] uint64_t getRuntimeId() const { return _runtimeId; }

    // === Field serialization (UIDocument / authoring) ===
    /// Serialize reflected fields (base + own) into a JSON object.
    [[nodiscard]] nlohmann::json serializeFields() const;
    /// Restore reflected fields from a JSON object (base + own).
    virtual void deserializeFields(const nlohmann::json& fields);

    /// Authored TStyle lives on UIStyledWidget (second base). Reflection
    /// member pointers cannot address that subobject from a UIElement*, so
    /// persistence goes through this virtual instead of YA_REFLECT_FIELD.
    [[nodiscard]] virtual nlohmann::json serializeAuthoredStyle() const { return nullptr; }
    virtual void deserializeAuthoredStyle(const nlohmann::json&) {}

    /// Append transient/runtime-only diagnostics for WidgetTreeDump. This is
    /// intentionally separate from serializeFields(): diagnostics include
    /// live control state and must never become authoring persistence.
    virtual void appendRuntimeDiagnostics(nlohmann::json& node,
                                          const WidgetTree& tree) const;
    virtual void appendRuntimeLayoutDiagnostics(nlohmann::json& node) const;

    // === Visual / layout / input properties ===
  protected:
    EWidgetVisibility _visibility = EWidgetVisibility::Visible;
  public:
    // Authoring-only configuration (GI-202 exception list): no runtime
    // business write path yet; kept public for authoring/reflection. To be
    // encapsulated when they gain a changed-only setter.
    int               _zOrder     = 0;
    glm::vec2         _pivot      = {0.5f, 0.5f}; // Reserved; unused until rotation/scale exists
    EWidgetHitFilter  _hitFilter  = EWidgetHitFilter::Pass;
    /// Keyboard focus participation (Tab traversal). Default None: plain
    /// widgets never take focus.
    EWidgetFocusPolicy _focusPolicy = EWidgetFocusPolicy::None;


    /// Volatile (Slate-style): re-run this widget's paintSelf every frame,
    /// bypassing the draw-item cache, regardless of dirty state. The
    /// consistency backstop for widgets whose presentation state is written
    /// from outside the invalidation chain (e.g. a presenter that copies
    /// model state into widget fields each frame). Costs the incremental-reuse
    /// win for this widget; keeps data/display consistency the invariant.
    bool _bVolatile = false;

    /// Enabled state (editor-parity P6). A disabled widget (or one inside a
    /// disabled ancestor) does not receive input; paint graying is left to
    /// each widget (or the host styles the disabled subtree).
    bool _bEnabled = true;
    /// Changed-only setter: disables/enables this widget and repaints its
    /// subtree (visual state may change for every descendant).
    void setEnabled(bool value)
    {
        if (_bEnabled == value) {
            return;
        }
        _bEnabled = value;
        invalidateSubtree(EUIInvalidationReason::PaintProperty);
        // A composite whose parts render a disabled look re-pushes here rather
        // than being re-read per frame from inside paint.
        onEnabledChanged(value);
    }
    virtual void onEnabledChanged(bool /*bEnabled*/) {}
    [[nodiscard]] bool isEnabled() const { return _bEnabled; }
    /// Effective enabled state: false when this widget OR any ancestor is
    /// disabled. Walked on the input path (cheap parent chain).
    [[nodiscard]] bool isEnabledInTree() const
    {
        for (const UIElement* node = this; node; node = node->getParent()) {
            if (!node->_bEnabled) {
                return false;
            }
        }
        return true;
    }

    /// The part of this widget's layout rect the screen can still show.
    /// Every self-clipping ancestor (scroll viewports, dock bodies) cuts the
    /// widget down, exactly as paint does. A widget whose layout rect is
    /// unchanged can be entirely outside this rect -- that is what "scrolled out
    /// of view" means, and why a crop of the raw layout rect comes back black.
    [[nodiscard]] Rect2D visibleRectInTree() const
    {
        Rect2D visible = _layoutRect;
        for (const UIElement* node = getParent(); node; node = node->getParent()) {
            if (!node->_bSelfClip) {
                continue;
            }
            const Rect2D& clip = node->_layoutRect;
            const float   x0   = std::max(visible.pos.x, clip.pos.x);
            const float   y0   = std::max(visible.pos.y, clip.pos.y);
            const float   x1   = std::min(visible.pos.x + visible.extent.x, clip.pos.x + clip.extent.x);
            const float   y1   = std::min(visible.pos.y + visible.extent.y, clip.pos.y + clip.extent.y);
            visible.pos    = {std::max(0.0f, x1 - x0) > 0.0f ? x0 : 0.0f, std::max(0.0f, y1 - y0) > 0.0f ? y0 : 0.0f};
            visible.extent = {std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
        }
        return visible;
    }

    /// Tooltip text (editor-parity P6). When non-empty, the tree shows a
    /// styled tooltip below this widget after a hover dwell delay.
    std::string _tooltip;
    void setTooltip(std::string text) { _tooltip = std::move(text); }
    [[nodiscard]] const std::string& getTooltip() const { return _tooltip; }

    /// Guardrail G1: paint() clips this widget's own paint + children to its
    /// layout rect by default, so a widget can never draw over its siblings.
    /// Set false only for widgets that legitimately paint outside their rect
    /// (rare; prefer moving that paint to a layer).
    bool _bSelfClip = true;

    /// Layout cache: final rect in tree-local logical pixels, computed by the
    /// layout pass. Not serialized.
    Rect2D _layoutRect{};

    /// The layout this element hosts, or nullptr for a non-host element. Owned
    /// here when installed
    /// via installLayout(); never serialized.
    UILayout* _layout = nullptr;
    std::unique_ptr<UILayout> _ownedLayout;

    // === Tree membership (managed by WidgetTree only) ===
    /// Owning tree, or nullptr while detached.
    [[nodiscard]] WidgetTree* getTree() const { return _tree; }
    /// Visual parent (non-owning), or nullptr while detached.
    [[nodiscard]] UIElement* getParent() const { return _parent; }
    /// Final rect assigned by the owning layout pass. This is runtime output,
    /// never authored layout input.
    [[nodiscard]] const Rect2D& getLayoutRect() const { return _layoutRect; }
    [[nodiscard]] bool       isAttached() const { return _tree != nullptr; }
    /// Children in attachment order (paint order = getChildrenInPaintOrder).
    [[nodiscard]] const std::vector<UIElementRef>& getChildren() const { return _children; }
    [[nodiscard]] const std::vector<UIBehaviorRef>& getBehaviors() const { return _behaviors; }
    /// Children stably sorted by _zOrder ascending.
    [[nodiscard]] std::vector<UIElement*> getChildrenInPaintOrder() const;
    /// Active parent-child edge object, or null only for the internal root /
    /// a detached widget. Slots are owned by the visual parent, never by the
    /// child, and are recreated on reparent.
    [[nodiscard]] UISlot* getSlot() const;
    [[nodiscard]] UISlot* getSlotForChild(const UIElement& child) const;

    /// Whether this element's current parent edge resolves any axis from its
    /// desired/intrinsic content. Parent-owned slots are authoritative; a
    /// detached element has no layout contract until it is attached.
    [[nodiscard]] bool isAutoSizeActive() const;

    // === Layout (top-down, called by WidgetTree::layout) ===
    //
    // Two contracts decide a child's size, and which one applies is decided by
    // the PARENT, not the child:
    //
    //   Path A - parent owns arrangement (box / scroll / split / overlay /
    //            size box / button ...). The parent applies child rects from
    //            slot data (via applyAssignedLayout / its UILayout). The
    //            child's anchors are IGNORED. Child intent lives in the slot.
    //
    //   Path B - no independent child-owned positioning. Plain elements take
    //            the rect assigned by their parent, while a typed layout host
    //            computes child rects from its parent-owned slots.
    //
    // The two paths are mutually exclusive on purpose: a child never has two
    // competing stretch mechanisms. A parent that arranges children routes
    // rect assignments through UILayout::assignChildRect(); child anchors are
    // not consulted on this parent-owned path.
    //
    /// Accept a parent-assigned rect through the same skip/apply path as
    /// `layoutAssigned`. Hosts that ignore the supplied rect (floating
    /// windows) still override this.
    virtual void layout(const Rect2D& parentRect);
    /// Single skip/apply entry for a parent-assigned rect. Hosts must not
    /// override this to bypass `tryReuseAssignedLayout()`; put pre-arrange
    /// work in `applyAssignedLayout()` instead.
    virtual void layoutAssigned(const Rect2D& rect);
    [[nodiscard]] bool tryReuseAssignedLayout(const Rect2D& rect);
    /// Content measure for packing: layout hosts aggregate children through
    /// their layout; leaves return computeIntrinsicSize(). Authored size lives
    /// on the parent-owned slot (preferredSize / fixedSize).
    [[nodiscard]] virtual glm::vec2 computeDesiredSize() const;
    /// Desired size when this element is laid out `availableWidth` wide.
    ///
    /// Virtual along with the intrinsic measure, because a layout whose height depends on
    /// its width reports the height it will occupy only when it is told the width. The
    /// default is the plain measure; only width-driven widgets (UIWrapPanel) override it.
    [[nodiscard]] virtual glm::vec2 computeDesiredSizeForWidth(float availableWidth) const;
    /// Widget-owned content size (glyph measure, padding, row height, ...).
    /// Default is {0,0}; intrinsic size is never an authored layout fallback.
    /// Layout applies slot preferred/fixed size on top of this.
    [[nodiscard]] virtual glm::vec2 computeIntrinsicSize() const;

    // —— Layout host hook ——
    //
    // Any element can install a layout. When one is installed, this element is a
    // HOST: it arranges its children through that layout (and measures through
    // it); non-host elements consume the rect assigned by their parent. This is
    // what removes the path-A / path-B split: "has a layout" is the only
    // distinction, and Canvas is just one layout among Box / Split / Table ...
    [[nodiscard]] UILayout* getLayout() const { return _layout; }

    /// Install a layout owned by this element (transfers ownership).
    void installLayout(std::unique_ptr<UILayout> layout);
    /// Bind a member-owned layout as this host's arrangement algorithm.
    /// Same skip / measure / arrange path as installLayout(), without taking
    /// ownership of the layout object.
    void bindHostLayout(UILayout& layout);

    // === Paint (after layout; records resolved draw items into the frame) ===
    /// Records this element and its subtree into `builder`. Runs before the
    /// RenderGraph is built; never during command recording.
    virtual void paint(UIFrameBuilder& builder);

    // === Events (hit-tested by WidgetTree's topmost-first walker) ===
    /// Return true to consume the event. `ctx.logicalPoint` is in tree-local
    /// logical pixels; hit-test against _layoutRect.
    virtual bool handleInputEvent(const Event& event, const WidgetEventContext& ctx);
    /// Root-to-target route hook. The default is deliberately passive:
    /// existing controls retain their target behavior until they explicitly
    /// opt into preview semantics.
    virtual bool previewInputEvent(const Event& event, const WidgetEventContext& ctx);
    /// Target-to-root route hook. The default preserves the established
    /// parent handling behavior for controls such as nested scroll viewports.
    virtual bool bubbleInputEvent(const Event& event, const WidgetEventContext& ctx);
    /// Whether this widget presents hover feedback and is therefore an
    /// eligible hover target for the tree's hover tracking. Plain text,
    /// containers and popup shields are NOT hoverable (their children/other
    /// layers must not steal hover from the real interactive leaf); buttons /
    /// menu entries / split dividers are. The tree resolves the deepest
    /// hoverable widget under the pointer from this flag, so a button's text
    /// child reports the button (not the text) as the hovered widget.
    [[nodiscard]] virtual bool isHoverable() const { return false; }
    /// Whether this widget is transparent to hover despite being hit-testable
    /// for pointer presses. A non-modal popup shield is the canonical case: it
    /// is drawn transparent (invisible to the user), must still swallow
    /// presses (to dismiss the popup), but must NOT steal hover from the
    /// visible widget beneath it (a menu bar item keeps hover-switch alive
    /// while a menu is open). Modal shields and ordinary widgets keep the
    /// default (false) so they block hover as well as presses.
    [[nodiscard]] virtual bool isHoverTransparent() const { return false; }
    /// Cursor to show while this widget is hovered (queried by the host from
    /// the tree's hovered widget). Base: arrow; split panes override it.
    [[nodiscard]] virtual ECursorType getCursor() const { return ECursorType::Arrow; }
    /// Whether the focused widget owns text/IME input for this window.
    /// Containers and non-editing controls return false.
    [[nodiscard]] virtual bool wantsTextInput() const { return false; }
    /// Pointer hover lifecycle. The tree resolves a single hover owner and
    /// sends enter/leave when that owner changes. Default leave behavior keeps
    /// the legacy contract alive by clearing the widget's hover visuals.
    virtual void onPointerEnter() {}
    virtual void onPointerLeave() { resetHoverState(); }
    /// Legacy hover-clear hook. Kept as a compatibility layer while controls
    /// gradually migrate to explicit enter/leave lifecycle handling.
    virtual void resetHoverState() {}
    /// Clear ALL transient input state (hover / press / drag session). Called
    /// by WidgetTree when a subtree is detached while the tree still points
    /// into it (focus / capture / hover), so stale input state never survives
    /// a re-attach. Base clears hover only.
    virtual void clearTransientInputState() { resetHoverState(); }
    /// Focus lifecycle hooks (called by WidgetTree::setFocus). `bFromKeyboard`
    /// distinguishes Tab-traversal focus (drives a persistent visual highlight)
    /// from pointer/programmatic focus (logical only, no lingering highlight).
    virtual void onFocusGained(bool /*bFromKeyboard*/) {}
    virtual void onFocusLost() {}
    /// Whether child hits are culled to this widget's own rect (scroll
    /// viewports / clipped containers). Base: children hit-test freely, even
    /// outside the parent rect.
    [[nodiscard]] virtual bool cullsChildHits(const glm::vec2& /*logicalPoint*/) const { return false; }

    // === Drag & drop ===
    // Drag sources and drop targets are the UIDragSourceBehavior /
    // UIDropTargetBehavior kinds; the tree asks them through acceptsDrop /
    // dropOnto / ... (UIBehavior.h).
    /// Start an operation owned by the widget tree. Any UIElement may invoke
    /// this; drag-source widget subclasses are not required.
    bool beginDragOperation(UIDragDropOperationRef operation,
                            bool bShowGhost = true,
                            bool bSkipSourceInHitTest = false);

    // === Reactive dependency tracking ===
    /// Mark this widget paint-dirty (called by ReactiveBase::notifyDependents).
    /// The next buildSnapshot re-runs this widget's paintSelf instead of
    /// reusing its cached draw-item segment. `reason` records the invalidation
    /// origin for diagnostics, but only on the 0->1 dirty transition.
    void markPaintDirty(EUIInvalidationReason reason = EUIInvalidationReason::None);
    [[nodiscard]] bool isPaintDirty() const { return _bPaintDirty; }
    void clearPaintDirty() { _bPaintDirty = false; }
    /// Most recent invalidation reason recorded on this widget (diagnostics).
    [[nodiscard]] EUIInvalidationReason getLastInvalidationReason() const { return _lastInvalidationReason; }
    /// Mark this widget and its whole subtree paint-dirty (Slate dirty-subtree
    /// semantics): used when a change affects the subtree as a batch instead of
    /// a single widget, e.g. a presenter re-selecting every row in a list.
    /// `reason` tags the invalidation (default InheritedPaintContext).
    void invalidateSubtree(EUIInvalidationReason reason = EUIInvalidationReason::InheritedPaintContext);
    /// Mark this widget layout-dirty: paint-dirty plus an invalidation of the
    /// owning tree's layout (measure + arrange). Implemented in .cpp.
    void markLayoutDirty(EUIInvalidationReason reason = EUIInvalidationReason::None);
    void markArrangeDirty(EUIInvalidationReason reason = EUIInvalidationReason::None);
    [[nodiscard]] bool isMeasureDirty() const { return (_layoutDirtyMask & 2u) != 0; }
    [[nodiscard]] bool isArrangeDirty() const { return (_layoutDirtyMask & 1u) != 0; }
    /// Apply a property write's declared impact (GI-104). Setters call this
    /// instead of markPaintDirty/markLayoutDirty/invalidateSubtree directly,
    /// so a property's invalidation scope is a stable contract, not a
    /// per-call-site decision.
    void invalidateProperty(EUIPropertyImpact impact);

    // === Changed-only property setters / getters (GI-105 / GI-202) ===
    // Layout geometry is exclusively parent-owned slot state. UIElement only
    // exposes visual state setters; the final rect is produced by layout.
    [[nodiscard]] EWidgetVisibility getVisibility() const { return _visibility; }

    void setStyleKey(std::string value);

    void setVisibility(EWidgetVisibility value)
    {
        if (_visibility == value) {
            return;
        }
        const bool bPrevKeepsSpace = (_visibility != EWidgetVisibility::Collapsed);
        const bool bNextKeepsSpace = (value != EWidgetVisibility::Collapsed);
        const bool bWasRendered    = isVisibleForRender();
        _visibility = value;
        if (bWasRendered != isVisibleForRender()) {
            noteRenderVisibilityChanged();
        }
        invalidateProperty(bPrevKeepsSpace != bNextKeepsSpace
                               ? EUIPropertyImpact::Layout
                               : EUIPropertyImpact::SubtreePaintContext);
    }

    // === Render transform (paint-only, inherited by the subtree) ===
    // UMG RenderOpacity / RenderTransform analogue: the framework applies
    // these to the widget's own draw items AND its whole subtree during the
    // paint walk, so a container can fade/scale/slide its content without
    // touching layout, slot state or hit testing. This is not UIOverlay (the
    // stacked layout host). Settlement is per-property changed-only; nonzero
    // state invalidates the subtree (descendants inherit the transform).
    [[nodiscard]] float getRenderOpacity() const { return _renderOpacity; }
    /// Group opacity in [0, 1], clamped.
    void setRenderOpacity(float value);
    [[nodiscard]] glm::vec2 getRenderTranslation() const { return _renderTranslation; }
    /// Paint-only offset in logical px; the layout rect does not move.
    void setRenderTranslation(glm::vec2 value);
    [[nodiscard]] glm::vec2 getRenderScale() const { return _renderScale; }
    /// Paint-only scale around the widget's normalized pivot.
    void setRenderScale(glm::vec2 value);
    [[nodiscard]] glm::vec4 getRenderTint() const { return _renderTint; }
    /// Paint-only RGBA multiplier applied to every emitted item colour.
    void setRenderTint(glm::vec4 value);
    /// Whether this widget declares a non-identity render transform. Identity
    /// means the paint walk pushes nothing and items are emitted as before.
    [[nodiscard]] bool hasRenderTransform() const;

    // === Animatable-property seam (framework animation boundary) ===
    // A widget type declares which of its properties an animation driver may
    // manipulate (FUIAnimPropertyTable, see UIAnimation.h). Drivers resolve a
    // stable id and write through the widget's own changed-only setter, so
    // animation stays a normal invalidation source and never pokes fields.
    /// Own + inherited animatable properties (walked in that order).
    [[nodiscard]] virtual const FUIAnimPropertyTable* getAnimatableProperties() const;
    /// Descriptor for a property id, or nullptr when this widget type does
    /// not expose that property.
    [[nodiscard]] const FUIAnimPropertyDesc* findAnimatableProperty(std::string_view id) const;
    /// Read a property through its declared reader. false = unknown property.
    bool readAnimatableProperty(std::string_view id, FUIAnimValue& outValue) const;
    /// Write a property through its declared writer (the changed-only setter,
    /// with the property's declared impact). false = unknown property or a
    /// value type that does not match the declaration.
    bool applyAnimatableProperty(std::string_view id, const FUIAnimValue& value);
    /// Every animatable id visible on this widget (own first, then inherited;
    /// an overridden id appears once). Authoring / introspection only.
    [[nodiscard]] std::vector<std::string_view> collectAnimatablePropertyIds() const;

    /// Record `ref` as a paint-collected dependency (called by Reactive::get
    /// during the paint walk). Cleared before a dirty widget re-runs its paint.
    void trackPaintDependency(ReactiveBase* ref) { _paintDependencies.insert(ref); }
    /// Record `ref` as a persistent (bind-time) dependency, e.g. split ratio or
    /// style. Survives paint re-collection; removed only by unbind/rebind or
    /// destruction.
    void trackPersistentDependency(ReactiveBase* ref) { _persistentDependencies.insert(ref); }
    /// Remove `ref` from both dependency lists (called by the ref's destructor
    /// so a widget never holds a dangling ref pointer).
    void untrackDependency(ReactiveBase* ref)
    {
        _paintDependencies.erase(ref);
        _persistentDependencies.erase(ref);
    }

    // === Effective-state queries ===
    [[nodiscard]] bool isVisibleForRender() const
    {
        return _visibility != EWidgetVisibility::Hidden &&
               _visibility != EWidgetVisibility::Collapsed;
    }
    [[nodiscard]] bool isHitTestableSelf() const
    {
        return _visibility == EWidgetVisibility::Visible;
    }
    [[nodiscard]] bool isHitTestableSubtree() const
    {
        return _visibility == EWidgetVisibility::Visible ||
               _visibility == EWidgetVisibility::HitTestInvisible;
    }
    [[nodiscard]] bool participatesInLayout() const
    {
        return _visibility != EWidgetVisibility::Collapsed;
    }
    /// Whether this element and every ancestor pass isVisibleForRender().
    [[nodiscard]] bool isVisibleInTree() const;
    /// Whether the UI walker would descend into this subtree given the
    /// ancestor chain (Hidden/Collapsed/SelfHitTestInvisible cull hits).
    [[nodiscard]] bool isHitTestableInTree() const;
    /// Own-rect hit test against the cached layout rect.
    [[nodiscard]] bool hitTestLayoutRect(const glm::vec2& logicalPoint) const;
    /// Self hit-test contract, called by the tree's topmost-first walker to
    /// decide whether this widget (and only this widget) is hit at
    /// `logicalPoint`. The default is `isHitTestableSelf() &&
    /// hitTestLayoutRect(logicalPoint)`. Layout hosts may narrow their own hit
    /// region by overriding this (e.g. a split pane only reports a hit over
    /// its divider strip, so its full-area rect never steals hover from an
    /// overlapping child). Children are always tested before self, so a child
    /// hit inside the narrowed region still wins.
    [[nodiscard]] virtual bool hitTestSelf(const glm::vec2& logicalPoint) const
    {
        return isHitTestableSelf() && hitTestLayoutRect(logicalPoint);
    }

    /// Add a child to this element. Parenting is element-level: this element
    /// does not have to be in a WidgetTree yet, and a child added under a
    /// detached subtree joins the tree when that subtree joins it. Writing the
    /// children first and mounting the parent afterwards is therefore correct,
    /// not an ordering trap.
    WidgetAttachment addChild(const UIElementRef& child);
    WidgetAttachment addChild(const UIElementRef& child, FChildSlotInitializer init);

    /// The original name of addChild, kept for authoring call sites that build a
    /// detached subtree (UIDocument instantiate) and want to say so.
    void addDetachedChild(const UIElementRef& child);
    void addDetachedChild(const UIElementRef& child, FChildSlotInitializer init);
    void initializeChildSlot(UIElement& child, FChildSlotInitializer init);
    /// Drop every child edge through the normal removal path. A compound widget
    /// that rebuilds its content must call this first: addChild rejects a child
    /// that already has a parent. Removals reach the tree, so focus/capture and
    /// the subtree's tick/behaviour registrations go with the edge; inside a
    /// dispatch the released objects stay alive at the tree's safe point.
    void detachAllChildren();

  protected:
    /// Called when setLayoutRect detects a rect change (GI-304). Clip hosts
    /// override it to invalidate their subtree's cached draw-item segments: a
    /// changed clip rect invalidates every descendant's resolved clip even
    /// when the descendant's own rect is unchanged, so the base GeometryChanged
    /// mark (self only) is not enough.
    virtual void onLayoutRectChanged() {}

    /// Host-specific assignment after skip fails. Default: setLayoutRect then
    /// arrange the bound layout or layoutChildren. Specialized hosts that
    /// must sync internal state first override this instead of layoutAssigned().
    virtual void applyAssignedLayout(const Rect2D& rect);
    /// Extra skip inputs beyond rect + revision + dirty mask. Default true.
    [[nodiscard]] virtual bool assignedLayoutInputsUnchanged() const { return true; }

    /// Store the widget's final layout rect (clamping negative extents, per
    /// the layout contract) and mark it paint-dirty when the rect actually
    /// moved/resized — a changed rect invalidates the draw items cached from
    /// the previous rect (they carry the old pixel positions). Every
    /// applyAssignedLayout override must route its rect assignment through
    /// here so a layout change propagates to the incremental paint cache.
    void setLayoutRect(const Rect2D& rect)
    {
        Rect2D clamped = rect;
        clamped.extent = glm::max(clamped.extent, glm::vec2(0.0f));
        if (clamped.pos != _layoutRect.pos || clamped.extent != _layoutRect.extent) {
            markPaintDirty(EUIInvalidationReason::GeometryChanged);
            onLayoutRectChanged();
        }
        _layoutRect = clamped;
        _assignedLayoutRevision = _layoutRevision;
    }

  public:
    /// Resolve the canvas *anchor rect* (available area) from parent-owned
    /// edge data. A non-zero anchor span is that area; Auto/authored size
    /// apply only on a point-anchored axis. Final child size is
    /// `UICanvasLayout::resolveChildRect` (Auto > stretch > authored).
    [[nodiscard]] Rect2D resolveCanvasRect(const Rect2D&    parentRect,
                                           const glm::vec2& anchorMin,
                                           const glm::vec2& anchorMax,
                                           const glm::vec2& offset,
                                           const glm::vec2& minSize,
                                           const glm::vec2& maxSize,
                                           const glm::vec2& authoredSize,
                                           glm::bvec2       autoAxis) const;

  protected:
    /// Lay out direct children within `layoutRect` (paint order).
    void layoutChildren(const Rect2D& layoutRect);
    /// Recursively paint children in paint order. Virtual so layout hosts
    /// (Container/ScrollViewport/SplitPane) customize the children clip /
    /// traversal context while the base paint keeps the single self
    /// rebuild/reuse pipeline (GI-302).
    virtual void paintChildren(UIFrameBuilder& builder);
    /// Subclasses draw themselves here (base: no-op).
    virtual void paintSelf(UIFrameBuilder& builder) { (void)builder; }
    /// The visible paint walk: render transform, self clip, self + children.
    void paintContent(UIFrameBuilder& builder);
    /// Clear this widget's paint-collected reactive dependencies before
    /// re-running its paint (dirty widget re-collects from scratch). Does NOT
    /// touch persistent (bind-time) edges. Implemented in .cpp.
    void clearDependencies();
    /// Clear this widget's persistent (bind-time) reactive dependencies. Called
    /// on unbind/rebind/destruction, not on paint re-collection. Implemented in
    /// .cpp.
    void clearPersistentDependencies();
    /// Factory for one parent-owned child edge. An installed layout supplies
    /// its typed slot; generic elements create a plain UISlot. Hosts that
    /// hold a layout as a member still override this to call that layout.
    [[nodiscard]] virtual std::unique_ptr<UISlot> createSlotForChild(UIElement& child);

    /// Reorder an already-owned child. `destIndex` is the desired index after
    /// the move (the insertion index once the child has been taken out).
    void relocateOwnedChild(UIElement& child, size_t destIndex);

  private:
    friend struct WidgetTree;
    friend class UITypeRegistry;
    friend struct UIDocument;
    friend struct IUITickable;

    /// Visual parent / tree hold strong references to children; the child
    /// points back with a raw (non-owning) pointer.
    std::vector<UIElementRef> _children;
    std::vector<UIBehaviorRef> _behaviors;
    /// `_behaviors` by capability; null until the first behaviour.
    std::unique_ptr<FUIBehaviorIndex> _behaviorIndex;
    std::vector<std::unique_ptr<UISlot>> _childSlots;
    UIElement*                _parent = nullptr;
    UISlot*                   _slot   = nullptr;
    WidgetTree*               _tree   = nullptr;
    /// This widget's own tick() is registered with its tree (see enableTick).
    bool                      _bTickEnabled = false;

    /// Module-owner lease set by UITypeRegistry::createInstance: keeps the
    /// owning module alive and decrements its live-instance count when this
    /// element is destroyed.
    std::shared_ptr<void> _moduleLease;

    /// Render-transform state (see the setters above). Identity by default;
    /// identity adds zero cost because UIElement::paint pushes nothing. Read
    /// by the paint walk only - never by layout, hit testing or snapshot
    /// consumers.
    float     _renderOpacity     = 1.0f;
    glm::vec2 _renderTranslation = {0.0f, 0.0f};
    glm::vec2 _renderScale       = {1.0f, 1.0f};
    glm::vec4 _renderTint        = {1.0f, 1.0f, 1.0f, 1.0f};

    /// Paint-dirty flag (reactive invalidation): set by ReactiveBase::notify-
    /// Dependents, cleared after this widget re-runs its paintSelf.
    bool _bPaintDirty = false;
    uint64_t _layoutRevision = 1;
    uint64_t _assignedLayoutRevision = 0;
    uint8_t _layoutDirtyMask = 0;
    /// Most recent invalidation reason recorded on this widget (diagnostics).
    /// Updated on the 0->1 dirty transition; cleared alongside _bPaintDirty
    /// after a rebuild so a clean frame reads back as None.
    EUIInvalidationReason _lastInvalidationReason = EUIInvalidationReason::None;
    /// Reactive refs this widget read during its last paint walk. Cleared
    /// before a dirty widget re-runs its paint.
    std::unordered_set<ReactiveBase*> _paintDependencies;
    /// Reactive refs this widget bound at bind time (split ratio, style).
    /// Cleared only on unbind/rebind/destruction.
    std::unordered_set<ReactiveBase*> _persistentDependencies;

    void appendChildEdge(const UIElementRef& child);
    void appendChildEdge(const UIElementRef& child, FChildSlotInitializer init);
    void insertChildEdge(size_t index, const UIElementRef& child);
    void insertChildEdge(size_t index, const UIElementRef& child, FChildSlotInitializer init);
    void removeChildEdge(UIElement& child);
    void finalizeInsertedChild(const UIElementRef& child);
    void clearLayoutDirtyRecursive();
    /// Whether anything in this subtree still asks to be laid out. A layout pass can raise
    /// this for itself (a width-driven layout learns its width while arranging), and that
    /// request must not be discarded with the pass that raised it.
    [[nodiscard]] bool hasLayoutDirtyInSubtree() const;
    void noteRenderVisibilityChanged();
    void onTickableSwitched(IUITickable& tickable);
};

/// A paint-affecting boolean flag whose only write path marks the owning
/// widget paint-dirty. Transient input state (hover / pressed / focused /
/// dragging / highlight) is a paint attribute: mutating it invalidates the
/// widget's cached draw items, so a changed state actually re-paints. Wrapping
/// the flag in this type makes the invalidation impossible to forget — the
/// assignment operator is the sole write path and it always marks dirty.
class VisualFlag
{
public:
    explicit VisualFlag(UIElement& owner) : _owner(owner) {}

    VisualFlag(const VisualFlag&)            = delete;
    VisualFlag& operator=(const VisualFlag&) = delete;

    VisualFlag& operator=(bool value)
    {
        if (_value != value) {
            _value = value;
            _owner.markPaintDirty(EUIInvalidationReason::PaintProperty);
        }
        return *this;
    }

    [[nodiscard]] operator bool() const { return _value; }
    [[nodiscard]] bool get() const { return _value; }

  private:
    UIElement& _owner;
    bool       _value = false;
};

} // namespace ya
