#pragma once

#include <string>

namespace Signature
{
inline constexpr const char* SidecarAssetName = "Module.dll.sig";

struct VerificationResult
{
    bool configured = false;
    bool sidecarFound = false;
    bool valid = false;
    std::string sha256;
    std::string buildId;
    std::string brandId;
    std::string reason;
};

// Parses a sidecar JSON object {"sha256": "...", "signature": "<der hex>", ...}.
bool ParseSidecar(const std::string& jsonText, std::string& outSha256, std::string& outSignatureHex,
                  std::string& outBuildId, std::string& outBrandId, std::string& outError);

// Verifies a precomputed SHA-256 digest against a DER-encoded ECDSA P-256
// signature using the embedded release public key.
bool VerifyDigestHex(const std::string& sha256Hex, const std::string& signatureHex);

// Hashes the given file and verifies the sidecar JSON over that digest.
VerificationResult VerifyFileWithSidecar(const std::string& fileBytes, const std::string& sidecarText);

// Reads Module.dll and Module.dll.sig from disk and verifies them. Runs once in
// the background; updates BuildIdentity trust state.
void StartBackgroundVerify();
} // namespace Signature
