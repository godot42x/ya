#include "Core/Log.h"

#include "Core/LogCensus.h"

#include "Core/System/VirtualFileSystem.h"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <vector>

namespace
{
constexpr std::string_view LOG_FILE_PREFIX       = "YA-";
constexpr std::string_view LOG_FILE_EXTENSION    = ".log";
constexpr std::size_t      MAX_HISTORY_LOG_FILES = 10;

/// A mount root may only receive logs when it is a real engine tree.
///
/// Writing <root>/Saved/Logs into anything else is not harmless: the directory it
/// creates is then evidence that the mount root is valid, so the next launch
/// accepts it and the mis-mount becomes permanent. Checking the same two markers
/// the mount guard uses keeps this from forging that evidence.
bool isEngineTreeRoot(const std::filesystem::path& root)
{
    std::error_code ec;
    return std::filesystem::is_directory(root / "Content", ec) && !ec &&
           std::filesystem::is_directory(root / "ThirdParty", ec) && !ec;
}

std::filesystem::path getLogsDirectory()
{
    if (auto* vfs = VirtualFileSystem::get()) {
        if (const ya::FMountPoint* engineMount = vfs->getMountPoint("Engine"); engineMount != nullptr) {
            if (isEngineTreeRoot(engineMount->root)) {
                return engineMount->root / "Saved" / "Logs";
            }
            YA_CORE_WARN("Logger::init - Engine mount root '{}' is not an engine tree; logging under the working directory instead",
                         engineMount->root.string());
        }
    }

    return std::filesystem::current_path() / "Engine" / "Saved" / "Logs";
}

std::string makeLaunchLogFileName()
{
    const auto currentTime = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());

    std::tm localTime{};
#ifdef _WIN32
    localtime_s(&localTime, &currentTime);
#else
    localtime_r(&currentTime, &localTime);
#endif

    return std::format("{}{:04}-{:02}-{:02}_{:02}-{:02}-{:02}{}",
                       LOG_FILE_PREFIX,
                       localTime.tm_year + 1900,
                       localTime.tm_mon + 1,
                       localTime.tm_mday,
                       localTime.tm_hour,
                       localTime.tm_min,
                       localTime.tm_sec,
                       LOG_FILE_EXTENSION);
}

bool isManagedLogFile(const std::filesystem::path& path)
{
    if (!path.has_filename() || path.extension() != LOG_FILE_EXTENSION) {
        return false;
    }

    const auto fileName = path.filename().string();
    return fileName.starts_with(LOG_FILE_PREFIX);
}

void pruneHistoricalLogs(const std::filesystem::path& logsDir)
{
    std::error_code                               errorCode;
    std::vector<std::filesystem::directory_entry> historicalFiles;

    if (!std::filesystem::exists(logsDir, errorCode)) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(logsDir, errorCode)) {
        if (errorCode) {
            YA_CORE_WARN("Logger::init - Failed to enumerate log directory: {}", errorCode.message());
            return;
        }

        if (!entry.is_regular_file(errorCode)) {
            errorCode.clear();
            continue;
        }

        if (!isManagedLogFile(entry.path())) {
            continue;
        }

        historicalFiles.push_back(entry);
    }

    std::sort(historicalFiles.begin(),
              historicalFiles.end(),
              [](const auto& lhs, const auto& rhs) {
                  return lhs.path().filename().string() > rhs.path().filename().string();
              });

    if (historicalFiles.size() <= MAX_HISTORY_LOG_FILES) {
        return;
    }

    for (std::size_t i = MAX_HISTORY_LOG_FILES; i < historicalFiles.size(); ++i) {
        const auto& file = historicalFiles[i].path();
        std::filesystem::remove(file, errorCode);
        if (errorCode) {
            YA_CORE_WARN("Logger::init - Failed to remove old log file {}: {}", file.string(), errorCode.message());
            errorCode.clear();
        }
    }
}

bool addFileAppender(logcc::SyncLogger& logger, const std::string& logFilePath)
{
    logger.fileAppenders.emplace_back(logFilePath);
    if (logger.fileAppenders.back().fileStream.is_open()) {
        return true;
    }

    logger.fileAppenders.pop_back();
    return false;
}

void clearFileAppenders(logcc::SyncLogger& logger)
{
    logger.fileAppenders.clear();
}

} // namespace

namespace ya
{

logcc::SyncLogger& Logger::core()
{
    static logcc::SyncLogger logger;
    return logger;
}

logcc::SyncLogger& Logger::app()
{
    static logcc::SyncLogger logger;
    return logger;
}

void Logger::init()
{
    auto& coreLogger = core();
    auto& appLogger  = app();
    coreLogger.setFormatter(YaFormatterV2("Core"));
    appLogger.setFormatter(YaFormatterV2("App"));

    auto& lazyLogger = getLazyLog();
    lazyLogger.setFormatter(YaFormatterV2("Lazy"));

    clearFileAppenders(coreLogger);
    clearFileAppenders(appLogger);
    clearFileAppenders(lazyLogger);

    const auto logsDir = getLogsDirectory();

    std::error_code errorCode;
    std::filesystem::create_directories(logsDir, errorCode);
    if (errorCode) {
        YA_CORE_WARN("Logger::init - Failed to create log directory {}: {}", logsDir.string(), errorCode.message());
        return;
    }

    pruneHistoricalLogs(logsDir);

    const auto        logFilePath     = logsDir / makeLaunchLogFileName();
    const std::string logFilePathText = logFilePath.string();

    if (!addFileAppender(coreLogger, logFilePathText) ||
        !addFileAppender(appLogger, logFilePathText) ||
        !addFileAppender(lazyLogger, logFilePathText))
    {
        clearFileAppenders(coreLogger);
        clearFileAppenders(appLogger);
        clearFileAppenders(lazyLogger);
        YA_CORE_WARN("Logger::init - Failed to open session log file {}", logFilePathText);
        return;
    }

    // The census writes its sidecar beside this file when the run ends.
    ya::LogCensus::get().setLogPath(logFilePathText);

    YA_CORE_INFO("Logger::init - Session log file: {}", logFilePathText);
}

void Logger::shutdown()
{
    clearFileAppenders(Logger::core());
    clearFileAppenders(Logger::app());
    clearFileAppenders(Logger::getLazyLog());
    LogCensus::get().resetSession();
}

logcc::SyncLogger& Logger::getLazyLog()
{
    static logcc::SyncLogger* LazyLogger = []() {
        static logcc::SyncLogger logger;
        logger.setFormatter(YaFormatterV2("Lazy"));
        return &logger;
    }();
    return *LazyLogger;
}

} // namespace ya
