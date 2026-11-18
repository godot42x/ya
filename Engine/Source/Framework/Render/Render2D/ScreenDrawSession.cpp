#include "Render2D/ScreenDrawSession.h"

#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Render.h"

namespace ya
{

bool ScreenDrawSession::prepare(IRender& render, EFormat::T colorFormat, EFormat::T depthFormat)
{
    // The library is process-wide and init is idempotent; the first caller pays.
    TextureLibrary::get().init(&render);

    _pipelines.init(&render);
    if (_pipelines.prepare(colorFormat, depthFormat) == nullptr) {
        return false;
    }
    _recorder.init(_pipelines);
    _recorder.prepare(colorFormat, depthFormat);
    return true;
}

void ScreenDrawSession::destroy()
{
    _recorder.destroy();
    _pipelines.destroy();
}

} // namespace ya
