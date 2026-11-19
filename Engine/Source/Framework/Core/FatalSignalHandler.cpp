#include "Core/StackTrace.h"

// A crash that is only visible as "exit=139" costs a debugger session; these handlers turn it into a stack in
// the run log. POSIX only: the unwinder they use is the execinfo one, and a wasm/Windows build has no signals to
// intercept this way (their Noop model already answers an empty trace).
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)

#include <execinfo.h>
#include <signal.h>
#include <unistd.h>

#include <cstring>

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

} // namespace

void installFatalSignalHandler()
{
    if (const char* opt = std::getenv("YA_CRASH_STACK"); opt != nullptr && std::strcmp(opt, "0") == 0) {
        return;
    }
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
