#include "core/diagnostics/secure_file.hpp"

#include <Windows.h>

#include <AclAPI.h>
#include <sddl.h>

#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace SecureFile
{
namespace
{
bool QueryCurrentUserSid(std::vector<BYTE>& outSid)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;

    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0)
    {
        CloseHandle(token);
        return false;
    }

    std::vector<BYTE> buffer(size);
    if (!GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
    {
        CloseHandle(token);
        return false;
    }
    CloseHandle(token);

    const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    if (!user->User.Sid || !IsValidSid(user->User.Sid))
        return false;
    const DWORD sidSize = GetLengthSid(user->User.Sid);
    outSid.assign(reinterpret_cast<const BYTE*>(user->User.Sid),
                  reinterpret_cast<const BYTE*>(user->User.Sid) + sidSize);
    return true;
}

bool ApplyDaclToPath(const std::filesystem::path& path)
{
    if (path.empty())
        return false;

    std::vector<BYTE> sid;
    if (!QueryCurrentUserSid(sid))
        return false;

    EXPLICIT_ACCESSW entry{};
    entry.grfAccessPermissions = GENERIC_ALL;
    entry.grfAccessMode = SET_ACCESS;
    entry.grfInheritance = NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_USER;
    entry.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid.data());

    PACL acl = nullptr;
    if (SetEntriesInAclW(1, &entry, nullptr, &acl) != ERROR_SUCCESS)
        return false;

    const DWORD result = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr,
                                               nullptr, acl, nullptr);
    LocalFree(acl);
    return result == ERROR_SUCCESS;
}

bool WriteHandle(HANDLE file, const std::string& content)
{
    if (content.size() > MAXDWORD)
        return false;
    DWORD written = 0;
    return WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
           written == static_cast<DWORD>(content.size()) && FlushFileBuffers(file);
}
} // namespace

bool ApplyCurrentUserOnlyAcl(const std::filesystem::path& path)
{
    return ApplyDaclToPath(path);
}

bool WritePrivateFile(const std::filesystem::path& path, const std::string& content)
{
    if (path.empty())
        return false;
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    const bool ok = WriteHandle(file, content);
    CloseHandle(file);
    if (!ok)
        return false;
    ApplyCurrentUserOnlyAcl(path);
    return true;
}

bool WritePrivateFileAtomic(const std::filesystem::path& finalPath, const std::string& content)
{
    if (finalPath.empty())
        return false;

    std::error_code ec;
    if (finalPath.has_parent_path())
        std::filesystem::create_directories(finalPath.parent_path(), ec);

    std::filesystem::path tempPath = finalPath;
    tempPath += L".tmp." + std::to_wstring(GetCurrentProcessId());

    HANDLE file =
        CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return WritePrivateFile(finalPath, content);

    const bool ok = WriteHandle(file, content);
    CloseHandle(file);
    if (!ok)
    {
        DeleteFileW(tempPath.c_str());
        return false;
    }

    ApplyCurrentUserOnlyAcl(tempPath);

    bool moved = false;
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        if (MoveFileExW(tempPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            moved = true;
            break;
        }
        const DWORD error = GetLastError();
        if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION)
            break;
        Sleep(5);
    }

    if (!moved)
    {
        HANDLE direct =
            CreateFileW(finalPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (direct != INVALID_HANDLE_VALUE)
        {
            const bool directOk = WriteHandle(direct, content);
            CloseHandle(direct);
            DeleteFileW(tempPath.c_str());
            if (!directOk)
                return false;
            ApplyCurrentUserOnlyAcl(finalPath);
            return true;
        }
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}
} // namespace SecureFile
