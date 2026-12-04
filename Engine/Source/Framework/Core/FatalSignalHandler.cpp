#include "Core/StackTrace.h"

// A crash that is only visible as "exit=139" costs a debugger session; these handlers turn it into a stack in
// the run log. POSIX only: the unwinder they use is the execinfo one, and a wasm/Windows build has no signals to
// intercept this way (their Noop model already answers an empty trace).
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)

#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace ya
{
namespace
{

void fatalSignalHandler(int signal)
{
    // Async-signal-safe only: write() and backtrace*(); no allocation, no formatting and no logger (which
    // allocates and locks). The faulting stack is still underneath this handler, so the frames printed here
    // are the faulting call chain, not a helper's.
    void*                 frames[64]{};
    const int             count = ::backtrace(frames, 64);
    static constexpr char header[] =
        "\n=== fatal signal: backtrace (raw addresses; resolve with atos/addr2line) ===\n";
    (void)!::write(STDERR_FILENO, header, sizeof(header) - 1);
    if (count > 0) {
        ::backtrace_symbols_fd(frames, count, STDERR_FILENO);
    }
    // Restore the default disposition and re-raise: the process must still die from the original signal, so the
    // exit status and any core-dump behaviour stay exactly what a supervisor expects.
    ::signal(signal, SIG_DFL);
    ::raise(signal);
}

void terminateHandler()
{
    // An exception that escapes a noexcept boundary (a destructor, most often) ends in terminate, where
    // the default handler throws the message away. Say what was thrown before printing the chain.
    if (auto current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        }
        catch (const std::exception& error) {
            const char* what = error.what();
            (void)!::write(STDERR_FILENO, "\n=== uncaught exception: ", 24);
            (void)!::write(STDERR_FILENO, what, std::strlen(what));
            (void)!::write(STDERR_FILENO, " ===\n", 5);
        }
        catch (...) {
            (void)!::write(STDERR_FILENO, "\n=== uncaught exception: not a std::exception ===\n", 48);
        }
    }
    else {
        (void)!::write(STDERR_FILENO, "\n=== terminate without an active exception ===\n", 46);
    }
    // Module, load address and offset per frame: backtrace_symbols only knows exported symbols, and
    // a nearest-export match with a 40k offset is worse than no name at all. With the base printed
    // here `atos -o <module> -l <base> <address>` resolves against the symbol table instead.
    void* frames[64]{};
    const int count = ::backtrace(frames, 64);
    for (int index = 0; index < count; ++index) {
        Dl_info info{};
        char    line[512];
        if (::dladdr(frames[index], &info) == 0 || info.dli_fname == nullptr) {
            continue;
        }
        const long offset = static_cast<long>(reinterpret_cast<const char*>(frames[index]) -
                                              static_cast<const char*>(info.dli_fbase));
        const int length = std::snprintf(line, sizeof(line), "#%d %p %s +%ld base=%p\n", index, frames[index],
                                         info.dli_fname, offset, info.dli_fbase);
        if (length > 0) {
            (void)!::write(STDERR_FILENO, line, static_cast<size_t>(std::min<int>(length, sizeof(line) - 1)));
        }
    }
    std::abort();
}

} // namespace

void installFatalSignalHandler()
{
    if (const char* opt = std::getenv("YA_CRASH_STACK"); opt != nullptr && std::strcmp(opt, "0") == 0) {
        return;
    }
    std::set_terminate(terminateHandler);
    constexpr int signals[] = {SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE};
    for (const int signal : signals) {
        ::signal(signal, fatalSignalHandler);
    }
}

} // namespace ya

#else

namespace ya
{
void installFatalSignalHandler() {}
}

#endif
