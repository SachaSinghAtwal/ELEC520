// Keep key handling and trust decisions at the security boundary. Bench margin note from Sacha.
#pragma once
// Minimal crypto/hash/RNG adapter used by M05/M12/M14.
// Only SHA-256 (for M12 command deduplication and M14 descriptor digests) and RNG are kept
// on ISecurityCrypto; frame encryption uses the simplified 8-bit XOR + CRC-16 scheme in security.hpp.
#include "home/contract_v1_types.hpp"

namespace home {

struct ISecurityCrypto {
    virtual ~ISecurityCrypto() = default;
    virtual bool sha256(ByteSpan in, std::uint8_t out[32]) = 0;
    virtual bool randomBytes(std::uint8_t* out, std::size_t n) = 0;
};

// Branch-free comparison for keys/tags/digests.
inline bool constantTimeEqual(const std::uint8_t* a, const std::uint8_t* b, std::size_t n) {
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < n; ++i) diff = std::uint8_t(diff | (a[i] ^ b[i]));
    return diff == 0;
}

// Zeroisation the optimiser may not remove.
inline void secureZero(void* p, std::size_t n) {
    volatile std::uint8_t* v = static_cast<volatile std::uint8_t*>(p);
    for (std::size_t i = 0; i < n; ++i) v[i] = 0;
}

// ESP-IDF adapter (mbedTLS + esp_random). Compiled only when ESP_PLATFORM is defined.
class MbedTlsCrypto final : public ISecurityCrypto {
public:
    bool sha256(ByteSpan in, std::uint8_t out[32]) override;
    bool randomBytes(std::uint8_t* out, std::size_t n) override;
};

// Host adapter (Windows CNG / BCrypt). Compiled only when HOME_SECURITY_USE_BCRYPT is defined
// and ESP_PLATFORM is not. Used for Windows host unit tests.
class BcryptCrypto final : public ISecurityCrypto {
public:
    bool sha256(ByteSpan in, std::uint8_t out[32]) override;
    bool randomBytes(std::uint8_t* out, std::size_t n) override;
};

}  // namespace home
