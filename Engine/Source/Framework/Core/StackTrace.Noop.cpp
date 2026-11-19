#include "Core/StackTrace.h"

namespace ya
{

// The model with no dependency and no runtime cost: the whole seam answers a valid, empty trace. Selected on
// platforms whose toolchain exposes no verified unwinder (Windows, Emscripten) and by explicit request.
StackTrace StackTrace::capture(unsigned /*skip*/, unsigned /*depth*/)
{
    return {};
}

} // namespace ya
