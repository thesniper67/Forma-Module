#include "core/roblox/version_guard.hpp"

#include "core/diagnostics/log.hpp"
#include "core/module_info.hpp"

#include <Windows.h>

#include <winver.h>

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "version.lib")

namespace VersionGuard
{
namespace
{
std::string NormalizeVersionString(const wchar_t* raw)
{
    if (!raw)
        return {};

    std::string normalized;
    bool pendingSeparator = false;
    bool hasDigit = false;
    for (const wchar_t* cursor = raw; *cursor; ++cursor)
    {
        if (iswdigit(*cursor))
        {
            if (pendingSeparator && hasDigit)
                normalized.push_back('.');
            pendingSeparator = false;
            hasDigit = true;
            normalized.push_back(static_cast<char>(*cursor));
        }
        else if (hasDigit)
        {
            pendingSeparator = true;
        }
    }
    return normalized;
}

bool QueryStringVersion(void* block, WORD language, WORD codePage, const wchar_t* field, std::string& outVersion)
{
    wchar_t query[128]{};
    swprintf(query, sizeof(query) / sizeof(query[0]), L"\\StringFileInfo\\%04x%04x\\%ls", language, codePage, field);

    LPVOID rawValue = nullptr;
    UINT valueLength = 0;
    if (!VerQueryValueW(block, query, &rawValue, &valueLength) || !rawValue || valueLength == 0)
        return false;

    outVersion = NormalizeVersionString(static_cast<const wchar_t*>(rawValue));
    return !outVersion.empty();
}

bool ReadExecutableVersion(const wchar_t* path, std::string& outVersion, std::string& outError)
{
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &handle);
    if (size == 0)
    {
        outError = "no version resource";
        return false;
    }

    std::vector<BYTE> buffer(size);
    if (!GetFileVersionInfoW(path, 0, size, buffer.data()))
    {
        outError = "GetFileVersionInfoW failed";
        return false;
    }

    // Roblox stores the real four-part version in StringFileInfo. The numeric
    // VS_FIXEDFILEINFO revision is 16-bit and truncates values like 7511602 to
    // 40498, so prefer the string form (e.g. "0, 751, 0, 7511602").
    struct LangAndCodePage
    {
        WORD language;
        WORD codePage;
    };
    LangAndCodePage* translations = nullptr;
    UINT translationBytes = 0;
    if (VerQueryValueW(buffer.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&translations),
                       &translationBytes) &&
        translations && translationBytes >= sizeof(LangAndCodePage))
    {
        const UINT count = translationBytes / sizeof(LangAndCodePage);
        for (UINT index = 0; index < count; ++index)
        {
            const LangAndCodePage& entry = translations[index];
            if (QueryStringVersion(buffer.data(), entry.language, entry.codePage, L"FileVersion", outVersion) ||
                QueryStringVersion(buffer.data(), entry.language, entry.codePage, L"ProductVersion", outVersion))
                return true;
        }
    }

    if (QueryStringVersion(buffer.data(), 0x0409, 0x04B0, L"FileVersion", outVersion) ||
        QueryStringVersion(buffer.data(), 0x0409, 0x04B0, L"ProductVersion", outVersion))
        return true;

    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoLength = 0;
    if (!VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<LPVOID*>(&info), &infoLength) || !info ||
        infoLength < sizeof(VS_FIXEDFILEINFO))
    {
        outError = "VS_FIXEDFILEINFO missing";
        return false;
    }

    char formatted[64]{};
    snprintf(formatted, sizeof(formatted), "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
             HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    outVersion = formatted;
    return !outVersion.empty();
}

bool OverrideRequested()
{
    char value[16]{};
    const DWORD len = GetEnvironmentVariableA("FORMA_ALLOW_UNSUPPORTED_CLIENT", value, sizeof(value));
    if (len == 0 || len >= sizeof(value))
        return false;
    return value[0] == '1' || value[0] == 't' || value[0] == 'T' || value[0] == 'y' || value[0] == 'Y';
}

Result BuildResult()
{
    Result result;
    result.supportedVersion = ModuleInfo::SupportedClientVersion;
    result.checked = true;

    const HMODULE exe = GetModuleHandleW(L"RobloxPlayerBeta.exe");
    if (!exe)
    {
        result.error = "RobloxPlayerBeta.exe is not loaded";
        result.supported = false;
        return result;
    }

    wchar_t path[MAX_PATH]{};
    const DWORD pathLen = GetModuleFileNameW(exe, path, MAX_PATH);
    if (pathLen == 0 || pathLen >= MAX_PATH)
    {
        result.error = "could not resolve RobloxPlayerBeta.exe path";
        result.supported = false;
        return result;
    }

    std::string actual;
    std::string error;
    if (!ReadExecutableVersion(path, actual, error))
    {
        // A missing version resource should not brick an otherwise working
        // client, but surface it in the log and health snapshot.
        result.error = "version query failed: " + error;
        result.actualVersion = ModuleInfo::SupportedClientVersion;
        result.supported = true;
        return result;
    }

    result.actualVersion = actual;
    if (actual == result.supportedVersion)
    {
        result.supported = true;
        return result;
    }

    if (OverrideRequested())
    {
        result.supported = true;
        result.overrideUsed = true;
        result.error = "override requested via FORMA_ALLOW_UNSUPPORTED_CLIENT";
        return result;
    }

    result.error = "version mismatch";
    result.supported = false;
    return result;
}
} // namespace

const Result& Evaluate()
{
    static std::once_flag once;
    static Result cached;
    std::call_once(once,
                   []()
                   {
                       cached = BuildResult();
                       if (cached.supported)
                       {
                           if (cached.overrideUsed)
                           {
                               LOG_WARN("VersionGuard",
                                        "Unsupported client %s allowed by FORMA_ALLOW_UNSUPPORTED_CLIENT (expected %s)",
                                        cached.actualVersion.c_str(), cached.supportedVersion.c_str());
                           }
                           else if (!cached.error.empty())
                           {
                               LOG_WARN("VersionGuard", "Client version check skipped: %s", cached.error.c_str());
                           }
                           else
                           {
                               LOG_INFO("VersionGuard", "Client %s matches supported %s", cached.actualVersion.c_str(),
                                        cached.supportedVersion.c_str());
                           }
                       }
                       else
                       {
                           LOG_ERROR("VersionGuard", "Unsupported client: detected '%s', expected '%s'",
                                     cached.actualVersion.empty() ? "unknown" : cached.actualVersion.c_str(),
                                     cached.supportedVersion.c_str());
                       }
                   });
    return cached;
}

const char* Describe(const Result& result)
{
    static thread_local std::string text;
    if (result.supported)
        text = "supported (" + result.actualVersion + ")";
    else
        text = "unsupported (actual='" + result.actualVersion + "', expected='" + result.supportedVersion + "')";
    return text.c_str();
}
} // namespace VersionGuard
