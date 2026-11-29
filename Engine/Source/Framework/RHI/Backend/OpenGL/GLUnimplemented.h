#pragma once

// "This entry point is not implemented yet" -- said once, by name.
//
// A backend that answers every call with a silent success is the failure mode
// this file exists to prevent: the frame looks recorded, nothing is drawn, and
// no one can tell which of sixty entry points did nothing. The rule is to name
// the missing capability exactly once (a per-tick warning would be worse than
// silence -- it buries the first one).
//
// One call site, one line per process. The name passed in is the RHI entry point
// as the interface spells it, so a reader can grep the header it came from.

#include "Core/Log.h"

#include <string_view>

namespace ya
{
namespace gl
{

/// Log the named RHI entry point as unimplemented, at most once per process.
inline void reportUnimplemented(std::string_view name)
{
    // A function-local static inside an inline function is one object per image
    // (each copy of the backend gets its own table), so two call sites in the
    // same image reporting the same entry point do not both print. A duplicate
    // across images only makes the log noisier, never wrong.
    // YA_PER_IMAGE_STATIC: a per-image dedup table; sharing it would need a lock for a diagnostic
    static std::string_view reported[64];
    // YA_PER_IMAGE_STATIC: paired with reported[] above: per-image dedup table, sharing it would need a lock
    static int              reportedCount = 0;

    for (int index = 0; index < reportedCount; ++index) {
        if (reported[index] == name) {
            return;
        }
    }
    if (reportedCount < 64) {
        reported[reportedCount++] = name;
    }
    YA_CORE_WARN("GL backend: {} is not implemented in this backend; the call did nothing", name);
}

} // namespace gl
} // namespace ya
