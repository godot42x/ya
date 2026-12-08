#pragma once

#include "Core/Api.h"

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{
    /// What one process has logged since it started, kept in memory so a reader
    /// outside the process can ask while it is still running.
    ///
    /// The log file answers the question a human asks afterwards. This answers the
    /// other one: what has this run said so far, asked from an automation client at
    /// any moment, including after the operations that produce most of the warnings.
    /// Reading the file cannot answer it -- the interesting lines scroll out of
    /// reach, and a line that repeats every frame buries everything else.
    ///
    /// Recording is always on and cheap: a level comparison, a normalisation and one
    /// increment under a single lock. Nothing is formatted unless a reader asks.
    class YA_CORE_API LogCensus
    {
      public:
        struct YAEntry
        {
            std::string signature;
            std::string sample;
            std::string source;
            int         level      = 0;
            uint64_t    count      = 0;
            uint64_t    firstFrame = 0;
            uint64_t    lastFrame  = 0;
        };

        struct YASnapshot
        {
            uint64_t              totalLines   = 0;
            uint64_t              currentFrame = 0;
            uint64_t              cursor       = 0;
            std::vector<YAEntry>  entries;
        };

        static LogCensus& get();

        /// Called for every recorded line; frame is the host tick at the time.
        void record(int level, std::string_view formatted);
        void setFrame(uint64_t frame);

        /// Entries at or above minLevel, worst first. sinceCursor returns only the
        /// entries whose count grew after that cursor was issued.
        YASnapshot snapshot(int minLevel, uint64_t sinceCursor, size_t limit) const;

        /// A line that repeats every frame is a defect in the logging, not a message.
        std::vector<YAEntry> tickSpam(uint64_t minFrames, double perFrameThreshold, size_t limit) const;

        /// Whether anything at or above `level` was recorded. The process exit code
        /// is decided from this, so a run that logged an error fails without anyone
        /// having to read the log first.
        bool hasAtLeast(int level) const;

        /// The log file this process is writing, set once when the logger opens it.
        void setLogPath(std::string path);

        /// Write the census beside that file so a reader running after this process
        /// exited still sees what it said. Returns the path written, empty on failure.
        std::string writeSidecar() const;

        /// Drop the counters and the session identity together. Closing a log session is not
        /// the same as sampling a live one: the next run must not inherit this path or frame.
        void resetSession();
        void reset();

      private:
        LogCensus() = default;

        mutable std::mutex     _mutex;
        mutable std::mutex     _writeMutex;
        std::deque<YAEntry>    _entries;
        uint64_t               _totalLines = 0;
        uint64_t               _frame      = 0;
        uint64_t               _cursor     = 0;
        std::string            _logPath;
        static constexpr size_t kMaxEntries = 512;
    };
}
