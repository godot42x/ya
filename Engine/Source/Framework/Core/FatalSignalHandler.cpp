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

#elif defined(_WIN32)

#include <Windows.h>
#include <DbgHelp.h>

#pragma comment(lib, "dbghelp.lib")

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

namespace ya
{
namespace
{

/// Walk the stack the OS saved for the faulting thread.
///
/// A fresh backtrace() cannot do this: by the time an exception filter runs, the frames BELOW it
/// are no longer reachable from the current stack pointer. StackWalk64 reads the saved
/// ContextRecord instead, which is the only thing that still knows them. That is why this door
/// is separate from StackTrace::capture -- the four models answer "who called me", not "what
/// faulted".
void printFaultingStack(HANDLE process, HANDLE thread, CONTEXT* context)
{
    if (context == nullptr) {
        return;
    }
    ::SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    ::SymInitialize(process, nullptr, TRUE);

    CONTEXT    walk = *context;
    STACKFRAME64 frame{};
#if defined(_M_X64)
    frame.AddrPC.Offset    = walk.Rip;
    frame.AddrFrame.Offset = walk.Rbp;
    frame.AddrStack.Offset = walk.Rsp;
    constexpr DWORD machine = IMAGE_FILE_MACHINE_AMD64;
#elif defined(_M_ARM64)
    frame.AddrPC.Offset    = walk.Pc;
    frame.AddrFrame.Offset = walk.Fp;
    frame.AddrStack.Offset = walk.Sp;
    constexpr DWORD machine = IMAGE_FILE_MACHINE_ARM64;
#else
    return;
#endif
    frame.AddrPC.Mode    = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    for (unsigned index = 0; index < 64; ++index) {
        if (::StackWalk64(machine, process, thread, &frame, &walk, nullptr, ::SymFunctionTableAccess64,
                          ::SymGetModuleBase64, nullptr) == FALSE) {
            break;
        }
        if (frame.AddrPC.Offset == 0) {
            break;
        }
        alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
        auto* symbol         = reinterpret_cast<SYMBOL_INFO*>(storage);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen   = MAX_SYM_NAME;
        DWORD64 displacement = 0;
        if (::SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol) != FALSE) {
            std::fprintf(stderr, "#%u %s + 0x%llx\n", index, symbol->Name,
                         static_cast<unsigned long long>(displacement));
        }
        else {
            std::fprintf(stderr, "#%u 0x%llx\n", index, static_cast<unsigned long long>(frame.AddrPC.Offset));
        }
    }
    std::fflush(stderr);
}

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS* info)
{
    const DWORD code = info != nullptr && info->ExceptionRecord != nullptr ? info->ExceptionRecord->ExceptionCode : 0;
    std::fprintf(stderr, "\n=== fatal exception 0x%08lX: faulting stack ===\n", static_cast<unsigned long>(code));
    if (info != nullptr && info->ExceptionRecord != nullptr && code == 0xC0000005 &&
        info->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR operation = info->ExceptionRecord->ExceptionInformation[0];
        const char*     kind      = operation == 0 ? "read"
                                   : operation == 1 ? "write"
                                   : operation == 8 ? "execute"
                                                    : "unknown";
        std::fprintf(stderr, "access violation %s address=0x%llx\n", kind,
                     static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
    }
    if (info != nullptr && info->ContextRecord != nullptr) {
#if defined(_M_X64)
        std::fprintf(stderr, "rip=%p rsp=%p rbp=%p rcx=%p rdx=%p r8=%p r9=%p\n",
                     reinterpret_cast<void*>(info->ContextRecord->Rip),
                     reinterpret_cast<void*>(info->ContextRecord->Rsp),
                     reinterpret_cast<void*>(info->ContextRecord->Rbp),
                     reinterpret_cast<void*>(info->ContextRecord->Rcx),
                     reinterpret_cast<void*>(info->ContextRecord->Rdx),
                     reinterpret_cast<void*>(info->ContextRecord->R8),
                     reinterpret_cast<void*>(info->ContextRecord->R9));
#endif
    }
    std::fflush(stderr);
    if (info != nullptr && info->ContextRecord != nullptr) {
        const HANDLE thread = ::OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE,
                                           ::GetCurrentThreadId());
        printFaultingStack(::GetCurrentProcess(), thread != nullptr ? thread : ::GetCurrentThread(),
                           info->ContextRecord);
        if (thread != nullptr) {
            ::CloseHandle(thread);
        }
    }
    // EXCEPTION_CONTINUE_SEARCH keeps the default behaviour: the process still dies from the
    // original exception, so the exit status a supervisor sees is unchanged.
    return EXCEPTION_CONTINUE_SEARCH;
}

void terminateHandler()
{
    if (auto current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        }
        catch (const std::exception& error) {
            std::fprintf(stderr, "\n=== uncaught exception: %s ===\n", error.what());
        }
        catch (...) {
            std::fprintf(stderr, "\n=== uncaught exception: not a std::exception ===\n");
        }
    }
    else {
        std::fprintf(stderr, "\n=== terminate without an active exception ===\n");
    }
    const StackTrace   trace = StackTrace::capture(2, 64);
    const std::string  text  = trace.toString();
    std::fputs(text.c_str(), stderr);
    std::fflush(stderr);
    std::abort();
}

} // namespace

void installFatalSignalHandler()
{
    if (const char* opt = std::getenv("YA_CRASH_STACK"); opt != nullptr && std::strcmp(opt, "0") == 0) {
        return;
    }
    std::set_terminate(terminateHandler);
    ::SetUnhandledExceptionFilter(unhandledExceptionFilter);
}

} // namespace ya

#else

namespace ya
{
void installFatalSignalHandler() {}
}


namespace
{
/// Installed when this module loads, not when a runtime starts: a crash in a test binary that
/// never builds an App is exactly the crash with no stack today. A no-op until the environment
/// opts out (`YA_CRASH_STACK=0`), so a debugger that wants the raw fault keeps it.
struct CrashHandlerBootstrap
{
    CrashHandlerBootstrap() { installFatalSignalHandler(); }
    // Static objects live until process exit; running it earlier is the only requirement.
};

// Deliberately a namespace-scope object in its own TU: nothing else here may depend on its order.
const CrashHandlerBootstrap g_crashHandlerBootstrap;
} // namespace

#endif
