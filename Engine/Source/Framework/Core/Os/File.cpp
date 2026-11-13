#include "Core/Os/File.h"

#include <atomic>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
    #include <windows.h>
#else
    #include <unistd.h>
#endif

namespace ya::Os
{

namespace
{
namespace fs = std::filesystem;

std::atomic<uint64_t> g_stageCounter{0};

uint64_t processId()
{
#if defined(_WIN32)
    return static_cast<uint64_t>(::GetCurrentProcessId());
#else
    return static_cast<uint64_t>(::getpid());
#endif
}

std::string nativeError(const std::error_code& ec) { return ec.message(); }

std::string pathError(const char* action, const fs::path& path, const std::string& detail)
{
    return std::string(action) + " '" + path.string() + "': " + detail;
}

bool replaceTarget(const fs::path& stage, const fs::path& target, std::string& error)
{
#if defined(_WIN32)
    if (::MoveFileExW(stage.wstring().c_str(), target.wstring().c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE) {
        return true;
    }
    error = pathError("cannot replace", target,
                      "MoveFileEx failed: code " + std::to_string(static_cast<unsigned long>(::GetLastError())));
    return false;
#else
    std::error_code ec;
    fs::rename(stage, target, ec);
    if (!ec) return true;
    error = pathError("cannot replace", target, nativeError(ec));
    return false;
#endif
}
} // namespace

EFileReadResult readFile(const fs::path& path, std::string& output, std::string& error)
{
    error.clear();
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (ec || !fs::exists(status)) {
        if (ec && ec != std::errc::no_such_file_or_directory) {
            error = pathError("cannot read", path, nativeError(ec));
            return EFileReadResult::Error;
        }
        return EFileReadResult::Missing;
    }
    if (!fs::is_regular_file(status)) {
        error = pathError("cannot read", path, "not a regular file");
        return EFileReadResult::Error;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = pathError("cannot open", path, "open failed");
        return EFileReadResult::Error;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad()) {
        error = pathError("cannot read", path, "stream read failed");
        return EFileReadResult::Error;
    }
    output = buffer.str();
    return EFileReadResult::Read;
}

EFileWriteResult writeFileAtomically(const fs::path& path, std::string_view bytes, std::string& error)
{
    error.clear();
    const fs::path parent = path.parent_path();
    std::error_code ec;
    if (!parent.empty() && !fs::is_directory(parent, ec)) {
        error = pathError("cannot write", path, "parent directory is missing");
        return EFileWriteResult::Error;
    }

    const uint64_t counter = g_stageCounter.fetch_add(1, std::memory_order_relaxed);
    const fs::path stage =
        parent / (path.filename().string() + ".tmp" + std::to_string(processId()) + "-" + std::to_string(counter));
    {
        std::ofstream file(stage, std::ios::binary | std::ios::trunc);
        if (!file) {
            error = pathError("cannot stage", stage, "open failed");
            return EFileWriteResult::Error;
        }
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.flush();
        if (!file) {
            file.close();
            std::error_code ignored;
            fs::remove(stage, ignored);
            error = pathError("cannot stage", stage, "write failed");
            return EFileWriteResult::Error;
        }
    }

    // Read the stage back before publishing so a short write can never become
    // the visible target.
    std::string verify;
    std::string readError;
    if (readFile(stage, verify, readError) != EFileReadResult::Read || verify != bytes) {
        std::error_code ignored;
        fs::remove(stage, ignored);
        error = pathError("staged output verification failed", stage, readError);
        return EFileWriteResult::Error;
    }

    if (!replaceTarget(stage, path, error)) {
        std::error_code ignored;
        fs::remove(stage, ignored);
        return EFileWriteResult::Error;
    }
    return EFileWriteResult::Written;
}

} // namespace ya::Os
