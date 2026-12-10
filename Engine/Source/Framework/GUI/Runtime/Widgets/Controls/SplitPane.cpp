#include "GUI/Widgets/Controls/SplitPane.h"

#include "Core/Log.h"
#include "GUI/Binding/Reactive.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"

#include <glm/glm.hpp>

namespace ya
{

void UISplitPane::appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree&) const
{
    const Rect2D divider = getDividerRect();
    node["control"] = {
        {"type", "splitPane"},
        {"ratio", getSplitRatio()},
        {"divider",
         {
             {"x", divider.pos.x},
             {"y", divider.pos.y},
             {"w", divider.extent.x},
             {"h", divider.extent.y},
         }},
    };
}

namespace
{

bool pointInRect(const glm::vec2& point, const Rect2D& rect)
{
    return point.x >= rect.pos.x && point.x <= rect.pos.x + rect.extent.x &&
           point.y >= rect.pos.y && point.y <= rect.pos.y + rect.extent.y;
}

} // namespace

void UISplitPane::applyAssignedLayout(const Rect2D& rect)
{
    if (getChildren().size() > 2) {
        YA_CORE_WARN("UISplitPane '{}': UISplitLayout only arranges the first two children ({} attached)",
                     _name, getChildren().size());
    }
    if (_splitRatioBinding) {
        // Pull the bound ratio into the layout before arranging. value() reads
        // without recording (the dependency was registered at bind time).
        const float ratio = _splitRatioBinding->value();
        if (ratio != _splitLayout.getSplitRatio()) {
            _splitLayout.setSplitRatio(ratio);
        }
    }
    UIElement::applyAssignedLayout(rect);
}

void UISplitPane::bindSplitRatio(std::shared_ptr<Reactive<float>> ref)
{
    // Unbind the previous persistent edge before rebinding, so the old ref no
    // longer holds this widget as a dependent (rebind cleanup).
    if (_splitRatioBinding) {
        _splitRatioBinding->removePersistentDependent(this);
        untrackDependency(_splitRatioBinding.get());
    }
    _splitRatioBinding = std::move(ref);
    if (_splitRatioBinding) {
        _splitRatioBinding->addPersistentDependent(this, ReactiveBase::EDirtyLevel::Layout);
        trackPersistentDependency(_splitRatioBinding.get());
    }
}

void UISplitPane::paintChildren(UIFrameBuilder& builder)
{
    // Each pane is its own clip region: UISplitLayout assigned every arranged
    // child its pane rect as the child's layout rect, so clip each child to
    // that rect. Without this a centered/overflowing child (e.g. text wider
    // than a shrunken pane) bleeds across the divider or outside the split.
    for (UIElement* child : getChildrenInPaintOrder()) {
        builder.pushClip(child->_layoutRect);
        child->paint(builder);
        builder.popClip();
    }
}

void UISplitPane::paintSelf(UIFrameBuilder& builder)
{
    // Theme resolution (style-system Phase 3): the divider draws its
    // per-state brush (normal / hovered / dragging) from FSplitPaneStyle.
    // Pure color, Paint level. Absent key/theme → default-constructed style
    // is the framework fallback (Phase 3 cleanup: no bare fields).
    const FSplitPaneStyle& style = resolvedStyle();
    const FBrush& fill = _bDraggingDivider
                             ? style.dividerDraggingFill
                             : (_bHoveredDivider ? style.dividerHoveredFill : style.dividerFill);
    builder.addBrush(_splitLayout.getDividerRect(), fill);
}

void UISplitPane::applySplitRatio(float ratio)
{
    _splitLayout.setSplitRatio(ratio);
    if (_splitRatioBinding) {
        _splitRatioBinding->set(_splitLayout.getSplitRatio());
    }
    if (_onSplitRatioChanged) {
        // The handler may reset this member (or the ratio binding above) while it
        // runs; copy first and hand it a value instead of a live layout read.
        const auto  onSplitRatioChanged = _onSplitRatioChanged;
        const float appliedRatio        = _splitLayout.getSplitRatio();
        onSplitRatioChanged(appliedRatio);
    }
}

bool UISplitPane::handleInputEvent(const Event& event, const WidgetEventContext& ctx)
{
    if (WidgetTree* tree = getTree()) {
        const bool bHasCapture = tree->getPointerCapture() == this;
        if (bHasCapture != static_cast<bool>(_bDraggingDivider)) {
            // The tree ends a pointer session on its own when the platform
            // loses the release (focus loss, pointer leaving the window). The
            // pane must not keep half a divider drag after that: drop the
            // session and start from a clean state for this event.
            YA_CORE_WARN("UISplitPane '{}': pointer capture and divider-drag session diverged "
                         "(capture={} dragging={}); the drag session ends here",
                         _name,
                         bHasCapture,
                         static_cast<bool>(_bDraggingDivider));
            _bDraggingDivider = false;
            tree->releasePointerCapture(this);
        }
    }

    const EEvent::T eventType = event.getEventType();
    const bool bOnDivider = pointInRect(ctx.logicalPoint, _splitLayout.getDividerRect());

    if (eventType == EEvent::MouseMoved && !_bDraggingDivider) {
        _bHoveredDivider = bOnDivider;
    }

    if (eventType == EEvent::MouseButtonPressed) {
        if (!bOnDivider) {
            if (ctx.bViaCapture) {
                _bDraggingDivider = false;
                if (WidgetTree* tree = getTree()) {
                    tree->releasePointerCapture(this);
                }
            }
            return false;
        }
        constexpr uint64_t kDoubleClickMs = 400;
        constexpr float    kDoubleClickSlop = 6.0f;
        const uint64_t     now              = event.getTimestampMs();
        const bool         bDouble =
            _bHasLastPress && (now - _lastPressTimeMs) < kDoubleClickMs &&
            glm::length(ctx.logicalPoint - _lastPressPos) < kDoubleClickSlop;
        _lastPressTimeMs = now;
        _lastPressPos    = ctx.logicalPoint;
        _bHasLastPress   = true;
        if (bDouble) {
            _bHasLastPress    = false;
            _bDraggingDivider = false;
            if (WidgetTree* tree = getTree()) {
                tree->releasePointerCapture(this);
            }
            applySplitRatio(0.5f);
            return true;
        }
        _bDraggingDivider = true;
        _dragStartRatio   = _splitLayout.getSplitRatio();
        _dragStartPointer = _splitLayout.axisCoordinate(ctx.logicalPoint);
        if (WidgetTree* tree = getTree()) {
            tree->setFocus(this);
            tree->setPointerCapture(this);
        }
        return true;
    }

    if (!ctx.bViaCapture) {
        return false;
    }

    if (eventType == EEvent::MouseMoved && _bDraggingDivider) {
        const float contentExtent = _splitLayout.getOrientation() == ESplitOrientation::Vertical
                                        ? _splitLayout.getContentRect().extent.x
                                        : _splitLayout.getContentRect().extent.y;
        if (contentExtent > 0.0f) {
            const float newRatio = _dragStartRatio +
                                   (_splitLayout.axisCoordinate(ctx.logicalPoint) - _dragStartPointer) /
                                       contentExtent;
            applySplitRatio(newRatio);
        }
        return true;
    }

    if (eventType == EEvent::MouseButtonReleased) {
        const bool bWasDragging = static_cast<bool>(_bDraggingDivider);
        _bDraggingDivider = false;
        if (WidgetTree* tree = getTree()) {
            tree->releasePointerCapture(this);
        }
        return bWasDragging;
    }

    return false;
}

bool UISplitPane::hitTestSelf(const glm::vec2& logicalPoint) const
{
    // Only the divider strip is part of this widget's own hit region; the two
    // panes belong to their children and padding falls through to lower
    // siblings. This keeps the split's full-area rect from stealing hover or
    // the resize cursor from an overlapping interactive child.
    return isHitTestableSelf() && pointInRect(logicalPoint, _splitLayout.getDividerRect());
}

void UISplitPane::clearTransientInputState()
{
    _bDraggingDivider = false;
    _bHoveredDivider  = false;
    _bHasLastPress    = false;
    if (WidgetTree* tree = getTree()) {
        tree->releasePointerCapture(this);
    }
}

glm::vec2 UISplitPane::computeDesiredSize() const
{
    return _splitLayout.measure(*this);
}

std::unique_ptr<UISlot> UISplitPane::createSlotForChild(UIElement& child)
{
    return _splitLayout.createSlot(*this, child);
}

} // namespace ya
