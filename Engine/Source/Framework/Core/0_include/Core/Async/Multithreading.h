#pragma once

// ═══════════════════════════════════════════════════════════════════════════
// Build-time threading model
//
// One switch, two models, the same sources. The switch is emitted by the
// build (root xmake.lua, from --ya_multithreading) and read *here*, nowhere
// else: ENABLE_MULTITHREADING-style, so a consumer that asks this header gets
// the answer the build actually compiled, and a consumer that reads the macro
// directly fails the "one reader" rule at review time.
//
//   multi-threaded (YA_ENABLE_MULTITHREADING=1)
//     TaskQueue owns a worker pool; submitted work runs beside the frame loop
//     and main-thread callbacks are delivered by the frame.
//
//   single-threaded (YA_ENABLE_MULTITHREADING=0)
//     No std::thread, no condition_variable on the path. TaskQueue is an
//     *executor*: submitted work waits in one FIFO and the frame loop runs it
//     (TaskQueue::processMainThreadCallbacks), so a blocking wait means "run
//     what is queued, then return" -- never "park the only thread".
//
// The single-threaded model is not a wasm patch: it is compiled and tested on
// the desktop too (--ya_multithreading=off), which is what keeps it a model.
// ═══════════════════════════════════════════════════════════════════════════

#if !defined(YA_ENABLE_MULTITHREADING)
#error "YA_ENABLE_MULTITHREADING is emitted by the xmake ya_multithreading option; build through xmake"
#endif

namespace ya::threading
{

inline constexpr bool kMultithreadingEnabled = YA_ENABLE_MULTITHREADING != 0;

} // namespace ya::threading
