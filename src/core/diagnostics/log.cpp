#include "core/diagnostics/log.hpp"

#include "core/features/feature_gates.hpp"

#include <Windows.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{
constexpr uint32_t RgbaU32(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) | (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(a) << 24);
}

constexpr DWORD kMaxLogBytes = 5u * 1024u * 1024u;
constexpr unsigned kFlushEveryNWrites = 64u;

int ClampFormattedLength(int formatted, size_t bufferSize)
{
    if (formatted <= 0 || bufferSize == 0)
        return 0;
    const int maxLength = static_cast<int>(bufferSize - 1);
    return formatted > maxLength ? maxLength : formatted;
}

struct LogFileState
{
    CRITICAL_SECTION lock;
    HANDLE handle;
    char path[MAX_PATH];
    char prevPath[MAX_PATH];
    bool initialized;
    bool bannerWritten;
    unsigned pendingWrites;
};

std::atomic<uint8_t>& LevelStorage()
{
#ifdef _DEBUG
    static std::atomic<uint8_t> level{static_cast<uint8_t>(LogLevel::Trace)};
#else
    static std::atomic<uint8_t> level{static_cast<uint8_t>(LogLevel::Info)};
#endif
    return level;
}

LogFileState MakeState()
{
    LogFileState state{};
    InitializeCriticalSection(&state.lock);
    state.handle = INVALID_HANDLE_VALUE;

    char module_path[MAX_PATH]{};
    HMODULE module = nullptr;

    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&MakeState), &module) &&
        module)
    {
        GetModuleFileNameA(module, module_path, MAX_PATH);
    }

    char* slash = strrchr(module_path, '\\');
    if (slash)
    {
        slash[1] = '\0';
        snprintf(state.path, MAX_PATH, "%sLogs.log", module_path);
        snprintf(state.prevPath, MAX_PATH, "%sLogs.prev.log", module_path);

        state.handle = CreateFileA(state.path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    // Fallback for manual-mapped DLLs or read-only directories: %LOCALAPPDATA%\Forma\Logs.log
    if (state.handle == INVALID_HANDLE_VALUE)
    {
        char localAppData[MAX_PATH]{};
        DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", localAppData, MAX_PATH);
        if (len > 0 && len < MAX_PATH - 32)
        {
            char dirPath[MAX_PATH]{};
            snprintf(dirPath, MAX_PATH, "%s\\Forma", localAppData);
            CreateDirectoryA(dirPath, nullptr);
            snprintf(state.path, MAX_PATH, "%s\\Logs.log", dirPath);
            snprintf(state.prevPath, MAX_PATH, "%s\\Logs.prev.log", dirPath);

            state.handle = CreateFileA(state.path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    }

    if (state.handle != INVALID_HANDLE_VALUE)
        SetFilePointer(state.handle, 0, nullptr, FILE_END);

    return state;
}

LogFileState& GetState()
{
    static LogFileState state = MakeState();
    return state;
}

void RotateIfNeededLocked(LogFileState& state)
{
    if (state.handle == INVALID_HANDLE_VALUE || state.path[0] == '\0')
        return;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(state.handle, &size) || size.QuadPart < static_cast<LONGLONG>(kMaxLogBytes))
        return;

    CloseHandle(state.handle);
    state.handle = INVALID_HANDLE_VALUE;

    MoveFileExA(state.path, state.prevPath, MOVEFILE_REPLACE_EXISTING);

    state.handle = CreateFileA(state.path, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    state.pendingWrites = 0;
}
} // namespace

LogManager log_mgr;

void LogManager::add_log(const std::string& msg, uint32_t color, LogLevel level, const char* source,
                         const char* message)
{
    std::lock_guard<std::mutex> lk(mtx);
    LogEntry entry;
    entry.content = msg;
    entry.color = color;
    entry.visible = true;
    entry.level = level;
    entry.source = source ? source : "";
    entry.message = message ? message : msg;
    entries.push_back(std::move(entry));
    while (entries.size() > kMaxEntries)
        entries.pop_front();
    version.fetch_add(1, std::memory_order_release);
}

void LogManager::clear_log_info()
{
    std::lock_guard<std::mutex> lk(mtx);
    entries.clear();
    cached.reset();
    version.fetch_add(1, std::memory_order_release);
}

std::shared_ptr<const std::vector<LogEntry>> LogManager::snapshot()
{
    const uint64_t current = version.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lk(mtx);
    if (!cached || current != cached_version.load(std::memory_order_relaxed))
    {
        auto copy = std::make_shared<std::vector<LogEntry>>();
        copy->reserve(entries.size());
        for (const auto& entry : entries)
            copy->push_back(entry);
        cached = std::move(copy);
        cached_version.store(current, std::memory_order_release);
    }
    return cached;
}

const char* LogLevelToString(LogLevel level)
{
    switch (level)
    {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Fatal:
        return "FATAL";
    default:
        return "OFF";
    }
}

uint32_t LogLevelColor(LogLevel level)
{
    switch (level)
    {
    case LogLevel::Trace:
        return RgbaU32(150, 150, 150, 255);
    case LogLevel::Debug:
        return RgbaU32(100, 200, 255, 255);
    case LogLevel::Info:
        return RgbaU32(220, 240, 220, 255);
    case LogLevel::Warn:
        return RgbaU32(255, 200, 80, 255);
    case LogLevel::Error:
        return RgbaU32(255, 95, 95, 255);
    case LogLevel::Fatal:
        return RgbaU32(255, 45, 85, 255);
    default:
        return RgbaU32(255, 255, 255, 255);
    }
}

namespace LogFile
{
void SetLevel(LogLevel level)
{
    LevelStorage().store(static_cast<uint8_t>(level), std::memory_order_relaxed);
}

LogLevel GetLevel()
{
    return static_cast<LogLevel>(LevelStorage().load(std::memory_order_relaxed));
}

bool Enabled()
{
    return FeatureGates::Logs();
}

bool ShouldLog(LogLevel level)
{
    return Enabled() && static_cast<uint8_t>(level) >= LevelStorage().load(std::memory_order_relaxed) &&
           level != LogLevel::Off;
}

void Write(const char* text, int length)
{
    if (!text || length <= 0 || !Enabled())
        return;

    LogFileState& state = GetState();
    EnterCriticalSection(&state.lock);
    RotateIfNeededLocked(state);
    if (state.handle != INVALID_HANDLE_VALUE)
    {
        if (!state.bannerWritten)
        {
            char ts[32]{};
            FormatTimestamp(ts, sizeof(ts));
            char banner[256]{};
            const int bannerLen =
                snprintf(banner, sizeof(banner), "\n=== Session Start %s | PID=%lu ===\n", ts, GetCurrentProcessId());
            if (bannerLen > 0)
            {
                DWORD bannerWrittenBytes = 0;
                WriteFile(state.handle, banner, static_cast<DWORD>(ClampFormattedLength(bannerLen, sizeof(banner))),
                          &bannerWrittenBytes, nullptr);
            }
            state.bannerWritten = true;
        }

        DWORD written = 0;
        WriteFile(state.handle, text, static_cast<DWORD>(length), &written, nullptr);
        if (++state.pendingWrites >= kFlushEveryNWrites)
        {
            FlushFileBuffers(state.handle);
            state.pendingWrites = 0;
        }
    }
    LeaveCriticalSection(&state.lock);
}

void FormatTimestamp(char* buf, size_t bufSize)
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    snprintf(buf, bufSize, "%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
             st.wSecond, st.wMilliseconds);
}

void Init()
{
    if (!Enabled())
        return;

    LogFileState& state = GetState();
    EnterCriticalSection(&state.lock);
    if (state.initialized)
    {
        LeaveCriticalSection(&state.lock);
        return;
    }
    state.initialized = true;
    LeaveCriticalSection(&state.lock);
    // The session banner is written by the first Write while the gate is open.
}

const char* Path()
{
    return GetState().path;
}

void Call(const char* name)
{
    if (!name || !ShouldLog(LogLevel::Trace))
        return;

    char ts[32]{};
    FormatTimestamp(ts, sizeof(ts));
    char line[576]{};
    const int length =
        snprintf(line, sizeof(line), "[%s] [TID:%04lu] [TRACE] CALL %s\n", ts, GetCurrentThreadId(), name);
    Write(line, ClampFormattedLength(length, sizeof(line)));
}

void Message(const char* source, const char* text)
{
    if (!text)
        return;

    char ts[32]{};
    FormatTimestamp(ts, sizeof(ts));
    char line[2400]{};
    const int length = snprintf(line, sizeof(line), "[%s] [TID:%04lu] [%s] %s\n", ts, GetCurrentThreadId(),
                                source ? source : "log", text);
    Write(line, ClampFormattedLength(length, sizeof(line)));
}
} // namespace LogFile

void Log_Level(LogLevel level, const char* source, const char* fmt, ...)
{
    // The in-memory module log buffer (internal UI Console tab / bridge
    // logs.list) always records Info+ entries; only Logs.log on disk is gated
    // by %APPDATA%\Forma\logs.on.
    if (level == LogLevel::Off || static_cast<uint8_t>(level) < static_cast<uint8_t>(LogFile::GetLevel()))
        return;

    char msg[2048]{};
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    char ts[32]{};
    LogFile::FormatTimestamp(ts, sizeof(ts));
    const DWORD tid = GetCurrentThreadId();
    const char* lvl = LogLevelToString(level);
    const char* src = source ? source : "log";

    char full[2400]{};
    const int formatted = snprintf(full, sizeof(full), "[%s] [TID:%04lu] [%s] [%s] %s\n", ts, tid, lvl, src, msg);
    const int len = ClampFormattedLength(formatted, sizeof(full));

    if (IsDebuggerPresent())
        OutputDebugStringA(full);
    log_mgr.add_log(full, LogLevelColor(level), level, src, msg);
    LogFile::Write(full, len);
}

namespace
{
std::string JsonEscape(const char* text)
{
    std::string out;
    if (!text)
        return out;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p)
    {
        switch (*p)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (*p < 0x20)
            {
                char escaped[8]{};
                snprintf(escaped, sizeof(escaped), "\\u%04X", static_cast<unsigned>(*p));
                out += escaped;
            }
            else
            {
                out += static_cast<char>(*p);
            }
            break;
        }
    }
    return out;
}
} // namespace

namespace EventLog
{
void Emit(const char* event, const std::string& detail)
{
    if (!event || event[0] == '\0')
        return;

    const uint64_t nowMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count());
    std::string payload = "{\"ts_ms\":" + std::to_string(nowMs) + ",\"pid\":" + std::to_string(GetCurrentProcessId()) +
                          ",\"event\":\"" + JsonEscape(event) + "\"";
    if (!detail.empty())
        payload += ",\"detail\":\"" + JsonEscape(detail.c_str()) + "\"";
    payload += "}";
    Log_Level(LogLevel::Info, "Event", "%s", payload.c_str());
}
} // namespace EventLog

void Log_Internal(const char* source, const char* fmt, ...)
{
    char msg[2048]{};
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    Log_Level(LogLevel::Info, source, "%s", msg);
}

void Log_Hex(LogLevel level, const char* source, const char* label, const void* data, size_t size)
{
    if (!LogFile::ShouldLog(level) || !data || size == 0)
        return;

    const auto* bytes = static_cast<const uint8_t*>(data);
    const size_t capped = size > 512 ? 512 : size;
    Log_Level(level, source, "%s (%zu bytes%s):", label ? label : "hexdump", size, size > 512 ? ", truncated" : "");

    for (size_t off = 0; off < capped; off += 16)
    {
        char hex[64]{};
        char asc[20]{};
        size_t hpos = 0;
        size_t apos = 0;
        for (size_t i = 0; i < 16; ++i)
        {
            if (off + i < capped)
            {
                const uint8_t b = bytes[off + i];
                hpos += static_cast<size_t>(snprintf(hex + hpos, sizeof(hex) - hpos, "%02X ", b));
                asc[apos++] = (b >= 32 && b < 127) ? static_cast<char>(b) : '.';
            }
            else
            {
                hpos += static_cast<size_t>(snprintf(hex + hpos, sizeof(hex) - hpos, "   "));
            }
        }
        asc[apos] = '\0';
        Log_Level(level, source, "  %04zX: %-48s |%s|", off, hex, asc);
    }
}

ScopedLog::ScopedLog(const char* fn) : func(fn)
{
    if (LogFile::ShouldLog(LogLevel::Trace))
        Log_Level(LogLevel::Trace, "Scope", "-> %s", func);
}

ScopedLog::~ScopedLog()
{
    if (LogFile::ShouldLog(LogLevel::Trace))
        Log_Level(LogLevel::Trace, "Scope", "<- %s", func);
}
