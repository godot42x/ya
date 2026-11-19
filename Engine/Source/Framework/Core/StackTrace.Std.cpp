#include "Core/StackTrace.h"

// The C++23 std::stacktrace model, compiled only when the library advertises __cpp_lib_stacktrace. The wasm
// compile probe compiles every host TU in isolation, so absent the macro this TU answers an empty trace rather
// than #error-ing; the xmake selection still refuses to pick std where the macro is unknown.
#if defined(__cpp_lib_stacktrace)

#include <stacktrace>

namespace ya
{

StackTrace StackTrace::capture(unsigned skip, unsigned depth)
{
    StackTrace trace;
    const auto st = std::stacktrace::current(static_cast<std::size_t>(skip), static_cast<std::size_t>(depth));
    trace._frames.reserve(st.size());
    for (const auto& entry : st) {
        StackFrame frame;
        frame.address = const_cast<void*>(entry.native_handle());
        frame.symbol = entry.description();
        trace._frames.push_back(std::move(frame));
    }
    return trace;
}

} // namespace ya

#else

namespace ya
{
StackTrace StackTrace::capture(unsigned /*skip*/, unsigned /*depth*/) { return {}; }
}

#endif
