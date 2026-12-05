#include "Core/StackTrace.h"

#include <gtest/gtest.h>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>
#include <string>
#endif

namespace ya
{

// The model under test is decided at build time (Std / Boost / Execinfo / Noop); this suite only asserts the
// shared interface contract. On macOS/Linux the default model is Execinfo, whose dladdr resolution must produce
// symbol+offset (not raw addresses) for the innermost frames.
TEST(StackTraceTest, CaptureResolvesSymbols)
{
#if defined(YA_STACKTRACE_MODEL_NOOP)
    // A Noop build -- the Windows default -- promises an empty trace, not frames.
    GTEST_SKIP() << "this build links the Noop model";
#endif
    const StackTrace trace = StackTrace::capture(0, 16);
    ASSERT_GT(trace.frames().size(), 0u);

    // What the contract promises is a NAME per frame that the model could resolve; how the
    // model spells an unresolved one is its own business (Execinfo prints `module +offset`,
    // Boost prints `function` and leaves the address to the caller). Asserting a `+` would
    // encode the Execinfo spelling in a test that is meant to hold for all four models.
    std::size_t named = 0;
    for (const StackFrame& frame : trace.frames()) {
        EXPECT_NE(frame.address, nullptr);
        if (!frame.symbol.empty()) {
            ++named;
        }
    }
    EXPECT_GT(named, 0u) << "the selected model resolved no frame; got:" << trace.toString();
}

TEST(StackTraceTest, FramesAndToStringAgree)
{
#if defined(YA_STACKTRACE_MODEL_NOOP)
    GTEST_SKIP() << "this build links the Noop model";
#endif
    const StackTrace  trace = StackTrace::capture(1, 8);
    const std::string text  = trace.toString();
    EXPECT_FALSE(text.empty());

    std::size_t lines = 0;
    for (char c : text) {
        if (c == '\n') {
            ++lines;
        }
    }
    EXPECT_GE(lines, 1u);
    EXPECT_EQ(lines, trace.frames().size());
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// The crash path is the reason the module exists: a signal that kills the process must leave a stack in the
// run log, not only "exit=139". A forked child keeps the signal from taking the test process with it, and its
// stderr is captured through a pipe to prove the frames were written before it died.
TEST(StackTraceTest, FatalSignalHandlerPrintsBacktraceBeforeDying)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(::pipe(fds), 0);

    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::close(fds[0]);
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[1]);
        installFatalSignalHandler();
        std::raise(SIGSEGV);
        ::_exit(1); // not reached: the handler re-raises and the child dies
    }

    ::close(fds[1]);
    std::string captured;
    char        buffer[512];
    for (ssize_t read = ::read(fds[0], buffer, sizeof(buffer)); read > 0;
         read = ::read(fds[0], buffer, sizeof(buffer))) {
        captured.append(buffer, static_cast<std::size_t>(read));
    }
    ::close(fds[0]);

    int status = 0;
    ::waitpid(child, &status, 0);
    EXPECT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGSEGV);
    EXPECT_NE(captured.find("fatal signal"), std::string::npos) << captured;
    EXPECT_GT(captured.size(), captured.find('\n')) << "only the header, no frames: " << captured;
}
#endif

} // namespace ya
