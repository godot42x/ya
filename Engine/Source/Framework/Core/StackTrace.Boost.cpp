#include "Core/StackTrace.h"

// The Boost.Stacktrace model. Only selected when the build asks for it explicitly (--ya_stacktrace=boost),
// because choosing it means fetching the package: a default that downloads 100 MB is not a default. The xmake
// selection requests the package only for this model, so a machine that cannot fetch it simply builds execinfo.
//
// Emscripten has no boost package, so this TU is a no-op there (the xmake selection compiles Noop).
#if defined(__EMSCRIPTEN__)

namespace ya
{
StackTrace StackTrace::capture(unsigned /*skip*/, unsigned /*depth*/) { return {}; }
}

#else

#include <boost/stacktrace.hpp>

#include <cstddef>

namespace ya
{

StackTrace StackTrace::capture(unsigned skip, unsigned depth)
{
    StackTrace trace;
    const boost::stacktrace::stacktrace st(static_cast<std::size_t>(skip), static_cast<std::size_t>(depth));
    trace._frames.reserve(st.size());
    for (const auto& frame : st) {
        StackFrame f;
        f.address = const_cast<void*>(frame.address());
        f.symbol = frame.name();
        trace._frames.push_back(std::move(f));
    }
    return trace;
}

} // namespace ya

#endif
