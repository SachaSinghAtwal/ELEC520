// ESP-IDF v5.2.3 hardware/mbedTLS crypto adapter. Compiled ONLY under ESP_PLATFORM.
#ifdef ESP_PLATFORM
#include "home/crypto_adapter.hpp"
#include "esp_random.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include <algorithm>

namespace home {

bool MbedTlsCrypto::sha256(ByteSpan in, std::uint8_t out[32]) {
    if (in.size && !in.data) return false;
    static const std::uint8_t dummy = 0;
    return mbedtls_sha256(in.size ? in.data : &dummy, in.size, out, 0) == 0;
}

bool MbedTlsCrypto::hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) {
    if ((key.size && !key.data) || (data.size && !data.data)) return false;
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!md) return false;
    static const std::uint8_t dummy = 0;
    return mbedtls_md_hmac(md, key.size ? key.data : &dummy, key.size,
                           data.size ? data.data : &dummy, data.size, out) == 0;
}

bool MbedTlsCrypto::aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                     ByteSpan plaintext, std::uint8_t* ciphertext, std::uint8_t tag[16]) {
    if ((aad.size && !aad.data) || (plaintext.size && (!plaintext.data || !ciphertext))) return false;
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    bool ok = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) == 0;
    if (ok) {
        static std::uint8_t dummy = 0;
        const std::uint8_t* inPtr = plaintext.size ? plaintext.data : &dummy;
        std::uint8_t* outPtr = plaintext.size ? ciphertext : &dummy;
        ok = mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plaintext.size, nonce, 12,
                                       aad.size ? aad.data : nullptr, aad.size, inPtr, outPtr, 16, tag) == 0;
    }
    mbedtls_gcm_free(&ctx);
    return ok;
}

bool MbedTlsCrypto::aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                     ByteSpan ciphertext, const std::uint8_t tag[16], std::uint8_t* plaintext) {
    if ((aad.size && !aad.data) || (ciphertext.size && (!ciphertext.data || !plaintext))) return false;
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    bool ok = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256) == 0;
    if (ok) {
        static std::uint8_t dummy = 0;
        const std::uint8_t* inPtr = ciphertext.size ? ciphertext.data : &dummy;
        std::uint8_t* outPtr = ciphertext.size ? plaintext : &dummy;
        ok = mbedtls_gcm_auth_decrypt(&ctx, ciphertext.size, nonce, 12,
                                      aad.size ? aad.data : nullptr, aad.size, tag, 16, inPtr, outPtr) == 0;
    }
    mbedtls_gcm_free(&ctx);
    if (!ok && ciphertext.size) {
        mbedtls_platform_zeroize(plaintext, ciphertext.size);
    }
    return ok;
}

bool MbedTlsCrypto::randomBytes(std::uint8_t* out, std::size_t n) {
    if (n == 0) return true;
    if (!out) return false;
    esp_fill_random(out, n);
    // Reject catastrophic stuck-zero hardware RNG output for >= 8-byte nonces/challenges.
    if (n >= 8) {
        std::uint8_t any = 0;
        for (std::size_t i = 0; i < n; ++i) any = std::uint8_t(any | out[i]);
        if (any == 0) return false;
    }
    return true;
}

}  // namespace home
#endif

