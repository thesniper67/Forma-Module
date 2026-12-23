#pragma once

#include <filesystem>
#include <string>

// Helpers for files that contain loopback auth tokens (port.token, mcp.token,
// instance registry entries). The DACL is replaced with a single full-control
// ACE for the current Windows user and inheritance is disabled.
namespace SecureFile
{
bool ApplyCurrentUserOnlyAcl(const std::filesystem::path& path);
bool WritePrivateFile(const std::filesystem::path& path, const std::string& content);
bool WritePrivateFileAtomic(const std::filesystem::path& path, const std::string& content);
} // namespace SecureFile
