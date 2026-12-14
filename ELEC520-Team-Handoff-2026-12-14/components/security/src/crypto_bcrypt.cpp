// Keep key handling and trust decisions at the security boundary. Bench margin note from Hayden.
// Windows CNG (BCrypt) SHA-256 + RNG back end for host tests only.
#if !defined(ESP_PLATFORM) && defined(HOME_SECURITY_USE_BCRYPT)
#include <windows.h>
#include <bcrypt.h>
#include "home/crypto_adapter.hpp"

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

namespace home {
namespace {
struct Alg {
    BCRYPT_ALG_HANDLE h = nullptr;
    ~Alg() { if (h) BCryptCloseAlgorithmProvider(h, 0); }
};
}  // namespace

bool BcryptCrypto::sha256(ByteSpan in, std::uint8_t out[32]) {
    Alg a;
    if (!NT_SUCCESS(BCryptOpenAlgorithmProvider(&a.h, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return false;
    static const std::uint8_t dummy = 0;
    return NT_SUCCESS(BCryptHash(a.h, nullptr, 0, (PUCHAR)(in.data ? in.data : &dummy), (ULONG)in.size, out, 32));
}

bool BcryptCrypto::randomBytes(std::uint8_t* out, std::size_t n) {
    return n == 0 || NT_SUCCESS(BCryptGenRandom(nullptr, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

}  // namespace home
#endif
