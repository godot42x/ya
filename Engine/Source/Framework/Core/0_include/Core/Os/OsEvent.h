#pragma once

#include "Core/Api.h"
#include "Core/Event.h"

#include <functional>
#include <optional>

namespace ya
{

struct FOsMouseQuery
{
    uint32_t windowID   = 0;
    float    x          = 0.0f;
    float    y          = 0.0f;
    /// Physically held buttons, encoded `1u << EMouse::T` (the encoding
    /// WidgetTree's pointer session uses). Zero means every button is up, which
    /// is how a host proves a cached press the platform already ended is dead.
    uint32_t buttonMask = 0;
    bool     bHasWindow = false;
    bool     bValid     = false;
};

/// Process-wide native event pump. SDL is an implementation detail; hosts
/// receive Core `Event` values and must not include SDL headers.
struct YA_CORE_API OsEventPump
{
    static void pump();
    static void poll(const std::function<void(const Event&)>& emit);
    /// Block until an event arrives or the timeout elapses (negative waits
    /// forever). True means the call blocked, timeout included; false means
    /// there is no event queue to block on, and the caller sleeps instead.
    static bool wait(float timeoutSeconds);

    /// Build the same Core key event a physical key produces and hand it to
    /// `emit` now. `bDown` is press, otherwise release.
    static void emitKey(const std::function<void(const Event&)>& emit, EKey::T key, bool bDown);
    /// Build the same Core mouse events a physical pointer produces and hand
    /// them to `emit` now. `emitMouseMotion` also updates the position the
    /// InputManager polls; `emitMouseButton` presses/releases `button` at
    /// window pixel `x`/`y`.
    static void emitMouseMotion(const std::function<void(const Event&)>& emit, float x, float y);
    static void emitMouseButton(const std::function<void(const Event&)>& emit, EMouse::T button,
                                float x, float y, bool bDown);
    /// Move to window pixel `x`/`y` first, then hand `emit` the wheel offset a
    /// physical wheel produces there. The move is part of the stream on purpose:
    /// the wheel event carries no position, so the scroll viewport under the
    /// pointer only knows where it is from the move before it.
    static void emitMouseScroll(const std::function<void(const Event&)>& emit, float x, float y, float dx, float dy);
    /// A click as one gesture: move onto the point, press, release. The move is
    /// part of it for the same reason as above -- the press belongs to whatever
    /// is under the pointer, and only the move says where that is.
    static void emitMouseClick(const std::function<void(const Event&)>& emit, float x, float y, EMouse::T button);
    /// A drag as one gesture: move onto `from`, press, `slices` moves up to
    /// `to`, release. Slices rather than one jump because a splitter follows
    /// every move and clamps per move, so a single jump is measured against the
    /// wrong start and lands short.
    static void emitMouseDrag(const std::function<void(const Event&)>& emit, float fromX, float fromY,
                              float toX, float toY, EMouse::T button, uint32_t slices = 8);
    /// Hold a key event until `drainInjectedKeys` has run `pollsUntilEmit + 1`
    /// times (0 = the next drain). The runtime drains this at the start of
    /// each poll, on the same callback as SDL keys, and only on the game thread.
    static void enqueueKey(EKey::T key, bool bDown, uint32_t pollsUntilEmit);
    static void drainInjectedKeys(const std::function<void(const Event&)>& emit);
    [[nodiscard]] static FOsMouseQuery queryMouse();
    /// Screen-space pointer, independent of mouse-focus / capture window.
    /// Used by cross-window drag hit-testing while `SDL_CaptureMouse` keeps
    /// events tagged to the source window.
    [[nodiscard]] static FOsMouseQuery queryGlobalMouse();
    static void warpGlobalMouse(float x, float y);
    /// Answer `queryGlobalMouse` from a stated position instead of the platform cursor.
    /// A locked or headless desktop cannot move the real cursor; a host that already
    /// knows where the drag is still needs the routing contract to be exercised there.
    static void setGlobalMouseOverride(std::optional<FOsMouseQuery> query);
};

/// The window an event belongs to (0 = global / not windowed). Hosts route by
/// this instead of re-deriving the id per event type; it is an OS-window fact,
/// so it lives with the pump rather than with any GUI or product layer.
[[nodiscard]] YA_CORE_API uint32_t guiEventWindowId(const Event& event);

} // namespace ya
