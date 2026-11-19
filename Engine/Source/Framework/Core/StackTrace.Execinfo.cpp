#include "Core/StackTrace.h"

// The execinfo backend: the POSIX model (macOS / Linux / BSD), zero dependency. Emscripten has no <execinfo.h>
// and the xmake selection compiles Noop there; this guard keeps the TU compilable for the wasm compile probe,
// which compiles every host TU in isolation, so the fallback never coexists with another model at link time.
#if defined(__EMSCRIPTEN__)

namespace ya
{
StackTrace StackTrace::capture(unsigned /*skip*/, unsigned /*depth*/) { return {}; }
}

#else

#include <dlfcn.h>
#include <execinfo.h>

#include <cxxabi.h>

#include <cstdint>
#include <cstring>
#include <format>
#include <memory>

namespace ya
{
namespace
{

std::string demangle(const char* name)
{
    if (name == nullptr) {
        return "?";
    }
    int status = 0;
    std::unique_ptr<char, decltype(&std::free)> owned(abi::__cxa_demangle(name, nullptr, nullptr, &status), &std::free);
    return (owned && status == 0) ? owned.get() : name;
}

const char* moduleBase(const char* path)
{
    if (path == nullptr) {
        return "?";
    }
    const char* slash = std::strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

} // namespace

StackTrace StackTrace::capture(unsigned skip, unsigned depth)
{
    StackTrace trace;
    if (depth == 0) {
        return trace;
    }
    if (depth > 256) {
        depth = 256; // hard ceiling; the assert path already caps at 64
    }

    const std::size_t  request = static_cast<std::size_t>(skip) + depth + 1;
    std::vector<void*> buffer(request);
    const int          count = ::backtrace(buffer.data(), static_cast<int>(buffer.size()));
    trace._frames.reserve(static_cast<std::size_t>(count > 0 ? count : 0));
    for (int i = static_cast<int>(skip) + 1; i < count; ++i) {
        StackFrame frame;
        frame.address = buffer[i];

        Dl_info info{};
        if (::dladdr(buffer[i], &info) != 0) {
            const std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(buffer[i])
                                        - reinterpret_cast<std::uintptr_t>(info.dli_saddr);
            if (info.dli_sname != nullptr) {
                frame.symbol = std::format("{} + {}", demangle(info.dli_sname), offset);
            }
            else {
                frame.symbol = std::format("{} + {}", moduleBase(info.dli_fname), offset);
            }
        }
        else {
            frame.symbol = std::format("0x{:x}", reinterpret_cast<std::uintptr_t>(buffer[i]));
        }
        trace._frames.push_back(std::move(frame));
    }
    return trace;
}

} // namespace ya

#endif
