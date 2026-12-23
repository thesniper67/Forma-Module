#pragma once

#include "core/roblox/security/xorstr.hpp"

#ifndef FORMA_VERSION
#define FORMA_VERSION "1.6.1"
#endif

namespace ModuleInfo
{
// Executor & branding identity
inline const char* ExecutorName = XORSTR_STATIC("Forma");
inline constexpr const wchar_t* ExecutorNameW = L"Forma";
inline const char* BrandTitle = XORSTR_STATIC("FORMA");
inline constexpr const char* Version = FORMA_VERSION;
inline constexpr const char* VersionLabel = "v" FORMA_VERSION;

// Roblox client this offset set was dumped against (see offsets/client.hpp).
// VersionGuard compares RobloxPlayerBeta.exe's file version against this value
// before the scheduler initializes the game environment.
inline constexpr const char* SupportedClientVersion = "0.751.0.7511602";
inline constexpr const char* SupportedClientTag = "version-c1f9d027352b4852";

// Build & release artifacts
inline constexpr const char* ModuleAssetName = "Module.dll";
inline constexpr const wchar_t* ModuleFileNameW = L"Module.dll";
inline constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

// Auto-update configuration
inline const char* RepoSlug = XORSTR_STATIC("thesniper67/Forma-Module");
inline const char* AutoUpdateUrl =
    XORSTR_STATIC("https://api.github.com/repos/thesniper67/Forma-Module/releases/latest");
inline const char* UpdaterUserAgent = XORSTR_STATIC("Forma-Updater");

// HTTP identity headers
inline const char* ExecutorUserAgent = XORSTR_STATIC("Forma/1.0");
inline const char* FingerprintHeader = XORSTR_STATIC("Forma-Fingerprint");
inline const char* UserIdentifierHeader = XORSTR_STATIC("Forma-User-Identifier");

// Local services & endpoints
inline constexpr const char* CommHost = "127.0.0.1";
inline constexpr const char* CommPort = "6969";

// Environment & paths
inline const char* HiddenGuiName = XORSTR_STATIC("FormaHiddenGui");
inline constexpr const char* WorkspaceSubdir = "workspace";
inline constexpr const char* AutoExecSubdir = "autoexec";
} // namespace ModuleInfo
