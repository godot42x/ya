#include "Core/LogCensus.h"

#include "Core/System/VirtualFileSystem.h"

#include <algorithm>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <cctype>

namespace ya
{
    namespace
    {
        /// Digits and pointers differ between occurrences of one message; folding
        /// them is what lets two occurrences be recognised as the same row.
        std::string fold(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            size_t i = 0;
            while (i < text.size())
            {
                const unsigned char c = static_cast<unsigned char>(text[i]);
                if (c == '0' && i + 1 < text.size() && (text[i + 1] == 'x' || text[i + 1] == 'X'))
                {
                    i += 2;
                    while (i < text.size() && std::isxdigit(static_cast<unsigned char>(text[i])) != 0)
                    {
                        ++i;
                    }
                    out += "0xP";
                    continue;
                }
                if (std::isdigit(c) != 0)
                {
                    while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])) != 0)
                    {
                        ++i;
                    }
                    out += 'N';
                    continue;
                }
                out += static_cast<char>(c);
                ++i;
            }
            return out;
        }

        /// Minimal JSON string writer: escape what must be escaped and nothing else.
        /// The census is diagnostic output, not an interface with a schema version.
        void writeJsonString(std::ostream& out, std::string_view text)
        {
            out << '"';
            for (const char ch : text)
            {
                switch (ch)
                {
                    case '"': out << "\\\""; break;
                    case '\\': out << "\\\\"; break;
                    case '\n': out << "\\n"; break;
                    case '\r': out << "\\r"; break;
                    case '\t': out << "\\t"; break;
                    default:
                        if (static_cast<unsigned char>(ch) < 0x20)
                        {
                            out << " ";
                        }
                        else
                        {
                            out << ch;
                        }
                        break;
                }
            }
            out << '"';
        }

        /// The formatter prints level and location ahead of the message; the
        /// location alone is what a reader needs to find the code.
        std::string sourceOf(std::string_view line)
        {
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon > 96)
            {
                return {};
            }
            size_t begin = line.rfind(' ', colon);
            begin        = (begin == std::string_view::npos) ? 0 : begin + 1;
            std::string source(line.substr(begin, colon - begin));
            const size_t slash = source.find_last_of("/\\");
            if (slash != std::string::npos)
            {
                source = source.substr(slash + 1);
            }
            return source;
        }
    }

    LogCensus& LogCensus::get()
    {
        static LogCensus census;
        return census;
    }

    void LogCensus::setFrame(uint64_t frame)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _frame = frame;
    }

    void LogCensus::record(int level, std::string_view formatted)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        ++_totalLines;
        const std::string signature = fold(formatted);

        for (auto& entry : _entries)
        {
            if (entry.signature == signature)
            {
                ++entry.count;
                entry.lastFrame = _frame;
                return;
            }
        }

        if (_entries.size() >= kMaxEntries)
        {
            _entries.pop_front();
        }
        YAEntry entry;
        entry.signature  = signature;
        entry.sample     = std::string(formatted.substr(0, 400));
        entry.source     = sourceOf(formatted);
        entry.level      = level;
        entry.count      = 1;
        entry.firstFrame = _frame;
        entry.lastFrame  = _frame;
        _entries.push_back(std::move(entry));
    }

    LogCensus::YASnapshot LogCensus::snapshot(int minLevel, uint64_t sinceCursor, size_t limit) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        YASnapshot out;
        out.totalLines   = _totalLines;
        out.currentFrame = _frame;
        out.cursor       = _cursor;
        for (const auto& entry : _entries)
        {
            if (entry.level < minLevel)
            {
                continue;
            }
            out.entries.push_back(entry);
        }
        std::stable_sort(out.entries.begin(), out.entries.end(),
                         [](const YAEntry& a, const YAEntry& b) { return a.count > b.count; });
        if (out.entries.size() > limit)
        {
            out.entries.resize(limit);
        }
        return out;
    }

    std::vector<LogCensus::YAEntry> LogCensus::tickSpam(uint64_t minFrames, double perFrameThreshold,
                                                        size_t limit) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        std::vector<YAEntry> out;
        const uint64_t frames = (_frame > minFrames) ? _frame : 0;
        if (frames == 0)
        {
            return out;
        }
        for (const auto& entry : _entries)
        {
            const double perFrame = static_cast<double>(entry.count) / static_cast<double>(frames);
            if (perFrame >= perFrameThreshold)
            {
                out.push_back(entry);
            }
        }
        std::stable_sort(out.begin(), out.end(),
                         [](const YAEntry& a, const YAEntry& b) { return a.count > b.count; });
        if (out.size() > limit)
        {
            out.resize(limit);
        }
        return out;
    }

    bool LogCensus::hasAtLeast(int level) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto& entry : _entries)
        {
            if (entry.level >= level)
            {
                return true;
            }
        }
        return false;
    }

    void LogCensus::setLogPath(std::string path)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _logPath = std::move(path);
    }

    std::string LogCensus::writeSidecar() const
    {
        std::string text;
        std::string spelling;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (_logPath.empty())
            {
                return {};
            }
            const std::filesystem::path path = std::filesystem::path(_logPath).replace_extension(".census.json");
            spelling = path.string();
            std::ostringstream out;
            out << "{\n";
            out << "  \"frame\": " << _frame << ",\n";
            out << "  \"total_lines\": " << _totalLines << ",\n";
            out << "  \"entries\": [\n";
            for (size_t i = 0; i < _entries.size(); ++i)
            {
                const auto& entry = _entries[i];
                out << "    {\"count\": " << entry.count << ", \"level\": " << entry.level
                    << ", \"source\": ";
                writeJsonString(out, entry.source);
                out << ", \"sample\": ";
                writeJsonString(out, entry.sample);
                out << ", \"signature\": ";
                writeJsonString(out, entry.signature);
                out << ", \"first_frame\": " << entry.firstFrame
                    << ", \"last_frame\": " << entry.lastFrame << "}";
                out << (i + 1 == _entries.size() ? "\n" : ",\n");
            }
            out << "  ]\n}\n";
            text = out.str();
        }
        // The write happens OUTSIDE the lock. The log file itself is opened by the logger through
        // the VFS, so this writer reaches the same place the same way -- but a failed write is
        // reported through the logger, and the logger records into this census: holding the
        // mutex across the write takes it a second time on one thread and stops the process dead
        // at the moment it is only trying to leave a file behind.
        std::lock_guard<std::mutex> writeLock(_writeMutex);
        auto* vfs = VirtualFileSystem::get();
        if (vfs == nullptr)
        {
            return {};
        }
        return vfs->saveToFile(spelling, text) ? spelling : std::string{};
    }

    void LogCensus::resetSession()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _entries.clear();
        _totalLines = 0;
        _frame      = 0;
        _cursor     = 0;
        _logPath.clear();
    }

    void LogCensus::reset()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _entries.clear();
        _totalLines = 0;
        _cursor     = 0;
    }
}
