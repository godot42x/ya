#pragma once

#include "Core/Api.h"
#include "Render2D/ScreenDraw.h"

namespace ya
{

struct IRender;

/// Everything a 2D compose recording needs, prepared in the one order that works.
///
/// Four call sites used to spell this sequence out by hand (the GUI app host, the
/// tray presenter, the offline shot tool and two device tests): the texture
/// library has to exist before any untextured quad can sample its white page,
/// the pipeline cache has to be prepared for the exact colour/depth pair the
/// target uses, and the recorder must be bound to that cache before it prepares
/// its own pools. Owning all three together means a new entry point (a
/// screenshot tool, a headless exporter) constructs one thing instead of copying
/// the order and getting one step subtly wrong.
struct YA_RENDER_2D_API ScreenDrawSession
{
    ScreenDrawSession() = default;
    ScreenDrawSession(const ScreenDrawSession&) = delete;
    ScreenDrawSession& operator=(const ScreenDrawSession&) = delete;
    ScreenDrawSession(ScreenDrawSession&&) = default;
    ScreenDrawSession& operator=(ScreenDrawSession&&) = default;

    /// Prepares the texture library, the pipeline cache for the target formats and
    /// the recorder. False when the device cannot build the 2D programs at all,
    /// which is the only case where recording would be meaningless.
    [[nodiscard]] bool prepare(IRender& render, EFormat::T colorFormat, EFormat::T depthFormat = EFormat::Undefined);

    void destroy();

    [[nodiscard]] ScreenDrawPipelines& pipelinesRef() { return _pipelines; }
    [[nodiscard]] ScreenDrawRecorder&  recorderRef() { return _recorder; }

private:
    ScreenDrawPipelines _pipelines;
    ScreenDrawRecorder  _recorder;
};

} // namespace ya
