#pragma once

namespace FormaTrust
{
// ECDSA P-256 release verification key. The matching private key lives only in
// the release CI secret (FORMA_SIGNING_KEY); rotating the key requires shipping
// a new module build with this header updated.
inline constexpr const char* PublicKeyPem = "-----BEGIN PUBLIC KEY-----\n"
                                            "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEnrxf7pKyLd7COFScgzyCcHTRXClc\n"
                                            "zLtSZ4Q6F8tPj1zIZ21l6qyIIaglQro3Pa1ysVeXHtsgGmQoWw17AQ8ENQ==\n"
                                            "-----END PUBLIC KEY-----\n";
} // namespace FormaTrust
