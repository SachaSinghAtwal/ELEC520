// Windows CNG (BCrypt) back end, used for HOST tests only (compiled when HOME_SECURITY_USE_BCRYPT
// is defined and ESP_PLATFORM is not). It uses the operating system's maintained SHA-256,
// HMAC-SHA256, AES-256-GCM and CSPRNG; no cryptography is implemented in this repository.
#if !defined(ESP_PLATFORM) && defined(HOME_SECURITY_USE_BCRYPT)
#include <windows.h>
#include <bcrypt.h>
#include "home/crypto_adapter.hpp"
#include <cstring>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

namespace home {
namespace {
struct Alg {
    BCRYPT_ALG_HANDLE h = nullptr;
    ~Alg() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
};
bool openAlg(Alg& a, LPCWSTR id, ULONG flags) {
    return NT_SUCCESS(BCryptOpenAlgorithmProvider(&a.h, id, nullptr, flags));
}
bool gcmKey(Alg& a, BCRYPT_KEY_HANDLE& k, const std::uint8_t* key) {
    if (!openAlg(a, BCRYPT_AES_ALGORITHM, 0)) return false;
    if (!NT_SUCCESS(BCryptSetProperty(a.h, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                                      sizeof(BCRYPT_CHAIN_MODE_GCM), 0))) return false;
    return NT_SUCCESS(BCryptGenerateSymmetricKey(a.h, &k, nullptr, 0, (PUCHAR)key, 32, 0));
}
}  // namespace

bool BcryptCrypto::sha256(ByteSpan in, std::uint8_t out[32]) {
    Alg a;
    if (!openAlg(a, BCRYPT_SHA256_ALGORITHM, 0)) return false;
    static const std::uint8_t dummy = 0;
    return NT_SUCCESS(BCryptHash(a.h, nullptr, 0, (PUCHAR)(in.data ? in.data : &dummy), (ULONG)in.size, out, 32));
}
bool BcryptCrypto::hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) {
    Alg a;
    if (!openAlg(a, BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return false;
    static const std::uint8_t dummy = 0;
    return NT_SUCCESS(BCryptHash(a.h, (PUCHAR)(key.data ? key.data : &dummy), (ULONG)key.size,
                                 (PUCHAR)(data.data ? data.data : &dummy), (ULONG)data.size, out, 32));
}
bool BcryptCrypto::aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                    ByteSpan plaintext, std::uint8_t* ciphertext, std::uint8_t tag[16]) {
    Alg a;
    BCRYPT_KEY_HANDLE k = nullptr;
    if (!gcmKey(a, k, key)) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    static std::uint8_t dummy = 0;
    info.pbNonce = (PUCHAR)nonce; info.cbNonce = 12;
    info.pbAuthData = aad.size ? (PUCHAR)aad.data : nullptr; info.cbAuthData = (ULONG)aad.size;
    info.pbTag = tag; info.cbTag = 16;
    ULONG written = 0;
    std::uint8_t* out = plaintext.size ? ciphertext : &dummy;
    const std::uint8_t* in = plaintext.size ? plaintext.data : &dummy;
    const bool ok = NT_SUCCESS(BCryptEncrypt(k, (PUCHAR)in, (ULONG)plaintext.size, &info, nullptr, 0, out,
                                             (ULONG)plaintext.size, &written, 0)) && written == plaintext.size;
    BCryptDestroyKey(k);
    return ok;
}
bool BcryptCrypto::aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                    ByteSpan ciphertext, const std::uint8_t tag[16], std::uint8_t* plaintext) {
    Alg a;
    BCRYPT_KEY_HANDLE k = nullptr;
    if (!gcmKey(a, k, key)) return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    static std::uint8_t dummy = 0;
    std::uint8_t tagCopy[16];
    std::memcpy(tagCopy, tag, 16);
    info.pbNonce = (PUCHAR)nonce; info.cbNonce = 12;
    info.pbAuthData = aad.size ? (PUCHAR)aad.data : nullptr; info.cbAuthData = (ULONG)aad.size;
    info.pbTag = tagCopy; info.cbTag = 16;
    ULONG written = 0;
    std::uint8_t* out = ciphertext.size ? plaintext : &dummy;
    const std::uint8_t* in = ciphertext.size ? ciphertext.data : &dummy;
    const bool ok = NT_SUCCESS(BCryptDecrypt(k, (PUCHAR)in, (ULONG)ciphertext.size, &info, nullptr, 0, out,
                                             (ULONG)ciphertext.size, &written, 0)) && written == ciphertext.size;
    BCryptDestroyKey(k);
    if (!ok && ciphertext.size) secureZero(plaintext, ciphertext.size);
    return ok;
}
bool BcryptCrypto::randomBytes(std::uint8_t* out, std::size_t n) {
    return n == 0 || NT_SUCCESS(BCryptGenRandom(nullptr, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
}  // namespace home
#endif

