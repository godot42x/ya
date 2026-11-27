#include "Render3D/ResourceResolveProbe.h"

namespace ya
{

uint64_t& resourceResolveComponentTouches()
{
    // One counter for the whole process, so a reader in another image sees the
    // writes this library makes.
    static uint64_t touches = 0;
    return touches;
}

} // namespace ya
