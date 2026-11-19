#pragma once

#include "Core/Api.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace ya
{

/// One captured frame. address is always populated; symbol is the resolved "function + offset"
/// (or "module + offset" / raw address when resolution fails).
struct StackFrame
{
    void*       address = nullptr;
    std::string symbol;
};

/// A captured stack trace. The interface is identical across the four models (Std / Boost / Execinfo / Noop);
/// WHICH one is compiled is a build decision, never a runtime branch. Callers only include this header.
struct StackTrace
{
    /// Capture the current stack, skipping the skip innermost frames and keeping at most depth frames.
    /// Never throws.
    static YA_CORE_API StackTrace capture(unsigned skip, unsigned depth);

    [[nodiscard]] const std::vector<StackFrame>& frames() const { return _frames; }

    /// Render the captured frames, one per line. Never throws; unresolved frames degrade to module + offset
    /// or a raw address.
    [[nodiscard]] std::string toString() const
    {
        std::string out;
        out.reserve(_frames.size() * 48);
        for (std::size_t i = 0; i < _frames.size(); ++i) {
            char address[24]{};
            std::snprintf(address, sizeof(address), "%p", _frames[i].address);
            out += '#';
            out += std::to_string(i);
            out += ' ';
            out += _frames[i].symbol.empty() ? "?" : _frames[i].symbol;
            out += " [";
            out += address;
            out += "]";
            out += '\n';
        }
        return out;
    }

  private:
    std::vector<StackFrame> _frames;
};

/// Assert / explicit-request path: read YA_ASSERT_STACK_DEPTH (default 16, capped at 64), capture that many
/// frames and write them to stderr. Never throws. Only runs on an explicit call -- the hot path never captures.
inline void printAssertStackTrace()
{
    unsigned depth = 16;
    if (const char* env = std::getenv("YA_ASSERT_STACK_DEPTH")) {
        const int parsed = std::atoi(env);
        if (parsed > 0) {
            depth = static_cast<unsigned>(parsed);
        }
    }
    if (depth > 64) {
        depth = 64;
    }
    std::fputs(StackTrace::capture(2, depth).toString().c_str(), stderr);
}

/// Install handlers for the signals that kill a process without a diagnostic (SIGSEGV/SIGBUS/SIGABRT/SIGILL/
/// SIGFPE) and print the interrupted stack to stderr before re-raising. The handler only uses async-signal-safe
/// calls: raw addresses plus backtrace_symbols_fd output, which atos/addr2line can resolve later.
///
/// A crash that is only visible as "exit=139" costs a debugger session; this is the cheap answer. Set
/// YA_CRASH_STACK=0 to keep the signal disposition untouched (e.g. when a supervisor wants the raw signal).
/// Never throws. The handler runs on the faulting stack, so the frames it prints are the faulting call chain.
YA_CORE_API void installFatalSignalHandler();

} // namespace ya
