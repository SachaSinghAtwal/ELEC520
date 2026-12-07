#pragma once
// Minimal crypto port used by M05. Only maintained primitives are ever called:
//   SHA-256, HMAC-SHA256, AES-256-GCM, a cryptographically secure RNG.
// HKDF-SHA256 (RFC 5869) is implemented ONCE in crypto_hkdf.cpp on top of hmacSha256 so every
// back end (mbedTLS on ESP-IDF, OpenSSL on POSIX hosts, BCrypt on Windows hosts) shares the
// same, vector-tested key schedule.
#include "home/contract_v1_types.hpp"

namespace home {

struct ISecurityCrypto {
    virtual ~ISecurityCrypto() = default;
    // All functions return false on ANY library error; callers must then fail closed.
    virtual bool sha256(ByteSpan in, std::uint8_t out[32]) = 0;
    virtual bool hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) = 0;
    // 12-byte nonce, 16-byte tag. ciphertext/plaintext buffers must hold exactly in.size bytes
    // and may alias. Decrypt returns false on authentication failure and then writes nothing
    // the caller may use.
    virtual bool aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                  ByteSpan plaintext, std::uint8_t* ciphertext, std::uint8_t tag[16]) = 0;
    virtual bool aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                  ByteSpan ciphertext, const std::uint8_t tag[16], std::uint8_t* plaintext) = 0;
    virtual bool randomBytes(std::uint8_t* out, std::size_t n) = 0;
};

// RFC 5869 HKDF-SHA256 (extract-then-expand). outLen <= 255*32. Returns false on error.
bool hkdfSha256(ISecurityCrypto& c, ByteSpan salt, ByteSpan ikm, ByteSpan info, std::uint8_t* out,
                std::size_t outLen);

// Branch-free comparison for secrets/MACs.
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
    bool hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) override;
    bool aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan plaintext,
                          std::uint8_t* ciphertext, std::uint8_t tag[16]) override;
    bool aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan ciphertext,
                          const std::uint8_t tag[16], std::uint8_t* plaintext) override;
    bool randomBytes(std::uint8_t* out, std::size_t n) override;
};

// Host adapter (OpenSSL). Compiled only when HOME_SECURITY_USE_OPENSSL is defined and ESP_PLATFORM is not.
class OpenSslCrypto final : public ISecurityCrypto {
public:
    bool sha256(ByteSpan in, std::uint8_t out[32]) override;
    bool hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) override;
    bool aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan plaintext,
                          std::uint8_t* ciphertext, std::uint8_t tag[16]) override;
    bool aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan ciphertext,
                          const std::uint8_t tag[16], std::uint8_t* plaintext) override;
    bool randomBytes(std::uint8_t* out, std::size_t n) override;
};

// Host adapter (Windows CNG / BCrypt). Compiled only when HOME_SECURITY_USE_BCRYPT is defined
// and ESP_PLATFORM is not. Used for the Windows host test run in this repository.
class BcryptCrypto final : public ISecurityCrypto {
public:
    bool sha256(ByteSpan in, std::uint8_t out[32]) override;
    bool hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) override;
    bool aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan plaintext,
                          std::uint8_t* ciphertext, std::uint8_t tag[16]) override;
    bool aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad, ByteSpan ciphertext,
                          const std::uint8_t tag[16], std::uint8_t* plaintext) override;
    bool randomBytes(std::uint8_t* out, std::size_t n) override;
};

}  // namespace home

