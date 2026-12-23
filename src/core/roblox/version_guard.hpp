#pragma once

#include <string>

// Validates that the injected RobloxPlayerBeta.exe matches the offsets this
// module was built against. The result is cached for the process lifetime.
// FORMA_ALLOW_UNSUPPORTED_CLIENT=1 bypasses the block for development.
namespace VersionGuard
{
struct Result
{
    bool supported = false;
    bool checked = false;
    bool overrideUsed = false;
    std::string actualVersion;
    std::string supportedVersion;
    std::string error;
};

const Result& Evaluate();
const char* Describe(const Result& result);
} // namespace VersionGuard
