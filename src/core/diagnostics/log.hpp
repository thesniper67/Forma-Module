#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Logging calls are compiled into every build. The module log buffer (internal
// UI Console tab / bridge logs.list) records Info+ entries; writing Logs.log on
// disk is gated at runtime by FeatureGates::Logs() (%APPDATA%\Forma\logs.on).
#ifndef LOG_ENABLED
#define LOG_ENABLED 1
#endif

enum class LogLevel : uint8_t
{
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Fatal = 5,
    Off = 6
};

struct LogEntry
{
    std::string content;
    uint32_t color;
    bool visible;
    LogLevel level = LogLevel::Info;
    std::string source;
    std::string message;
};

class LogManager
{
  public:
    void add_log(const std::string& msg, uint32_t color = 0xFFFFFFFFu, LogLevel level = LogLevel::Info,
                 const char* source = nullptr, const char* message = nullptr);
    void clear_log_info();
    // Returns an immutable snapshot; callers may keep iterating it while new
    // log entries arrive from other threads.
    std::shared_ptr<const std::vector<LogEntry>> snapshot();

  private:
    static constexpr size_t kMaxEntries = 5000;
    std::deque<LogEntry> entries;
    std::shared_ptr<const std::vector<LogEntry>> cached;
    std::mutex mtx;
    std::atomic<uint64_t> version{0};
    std::atomic<uint64_t> cached_version{0};
};

extern LogManager log_mgr;

// Structured lifecycle event stream. Each entry is written as
// `[Event] {"ts_ms":...,"pid":...,"event":"...","detail":"..."}` so CI and
// scripts can parse lifecycle events from Logs.log without touching the
// human-readable messages.
namespace EventLog
{
void Emit(const char* event, const std::string& detail = {});
} // namespace EventLog

const char* LogLevelToString(LogLevel level);
uint32_t LogLevelColor(LogLevel level);

namespace LogFile
{
void SetLevel(LogLevel level);
LogLevel GetLevel();
bool Enabled();
bool ShouldLog(LogLevel level);
void Init();
const char* Path();
void Write(const char* text, int length);
void FormatTimestamp(char* buf, size_t bufSize);
void Call(const char* name);
void Message(const char* source, const char* text);
} // namespace LogFile

void Log_Level(LogLevel level, const char* source, const char* fmt, ...);
void Log_Internal(const char* source, const char* fmt, ...);
void Log_Hex(LogLevel level, const char* source, const char* label, const void* data, size_t size);

struct ScopedLog
{
    const char* func;
    explicit ScopedLog(const char* fn);
    ~ScopedLog();
};

#define LOG() LogFile::Call(__FUNCTION__)
#define LOG_SCOPE() ScopedLog _scoped_log_guard_##__LINE__(__FUNCTION__)
#define LOGF(source, ...) Log_Level(LogLevel::Info, source, __VA_ARGS__)
#define LOG_TRACE(source, ...) Log_Level(LogLevel::Trace, source, __VA_ARGS__)
#define LOG_DEBUG(source, ...) Log_Level(LogLevel::Debug, source, __VA_ARGS__)
#define LOG_INFO(source, ...) Log_Level(LogLevel::Info, source, __VA_ARGS__)
#define LOG_WARN(source, ...) Log_Level(LogLevel::Warn, source, __VA_ARGS__)
#define LOG_ERROR(source, ...) Log_Level(LogLevel::Error, source, __VA_ARGS__)
#define LOG_FATAL(source, ...) Log_Level(LogLevel::Fatal, source, __VA_ARGS__)
#define LOG_HEX(source, label, ptr, len) Log_Hex(LogLevel::Debug, source, label, ptr, len)
