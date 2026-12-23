#pragma once

#include "core/build_watermark.generated.hpp"

#include <cstdint>
#include <string>

namespace BuildIdentity
{
namespace Anchors
{
// Each consumer validates its own pair of watermark slices in its own
// translation unit. There is no single function that disables them all.
inline bool Group(int index)
{
    if (index < 0 || index >= 6)
        return false;
    const uint32_t i = static_cast<uint32_t>(index);
    uint32_t value = 0xA5A5F00Du ^ (i * 0x9E3779B9u);
    value = (value ^ FormaWatermark::Parts[index % 8]) * 16777619u + i * 0x45D9F3Bu;
    value = (value ^ FormaWatermark::Parts[(index + 3) % 8]) * 16777619u + (i ^ 0x5A5Au);
    return value == FormaWatermark::GroupChecksum[index];
}

inline bool Entry()
{
    return Group(0) && FormaWatermark::BrandTag == 0x4D524F46u && FormaWatermark::BuildId[0] != '\0';
}

inline bool Protocol()
{
    return Group(1) && Group(4);
}

inline bool Lua()
{
    return Group(2) && FormaWatermark::BrandId[0] != '\0';
}

inline bool Updater()
{
    return Group(3) && Group(1);
}

inline bool Signature()
{
    return Group(4) && Group(0);
}

inline bool Execution()
{
    return Group(5) && Group(2);
}
} // namespace Anchors

enum class TrustStatus
{
    Official,
    Unsigned,
    Tampered,
    Degraded,
};

const char* StatusName(TrustStatus status);

// Verifies the split watermark invariants generated into the binary.
void Initialize();

// True when the watermark parts still agree with the generated checksum and
// brand tag. Altered watermark data makes this false.
bool IsIntact();

TrustStatus Status();
bool IsOfficial();
bool IsTrusted();

// Updates the trust state from the release signature verifier. Degraded and
// Tampered states cannot be upgraded back to Official.
void SetSignatureStatus(TrustStatus status);

const std::string& BuildId();
const std::string& Commit();
const std::string& BrandId();

// "<version>+<build_id>"; used by identifyexecutor/getexecutorversion and
// MCP metadata so a resold binary still carries its build identity.
std::string VersionWithBuild();

// Derived from watermark slices; used by the MCP token and protocol metadata.
uint32_t ProtocolSalt();

// Machine-readable summary: "build=... commit=... trust=...".
std::string Details();
} // namespace BuildIdentity
