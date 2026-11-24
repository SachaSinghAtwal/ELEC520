// Host OpenSSL crypto adapter (Linux/POSIX or Windows with OpenSSL).
// Compiled ONLY when !defined(ESP_PLATFORM) && defined(HOME_SECURITY_USE_OPENSSL).
#if !defined(ESP_PLATFORM) && defined(HOME_SECURITY_USE_OPENSSL)
#include "home/crypto_adapter.hpp"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

namespace home {

bool OpenSslCrypto::sha256(ByteSpan in, std::uint8_t out[32]) {
    if (in.size && !in.data) return false;
    static const std::uint8_t dummy = 0;
    return SHA256(in.size ? in.data : &dummy, in.size, out) != nullptr;
}

bool OpenSslCrypto::hmacSha256(ByteSpan key, ByteSpan data, std::uint8_t out[32]) {
    if ((key.size && !key.data) || (data.size && !data.data)) return false;
    static const std::uint8_t dummy = 0;
    unsigned int outLen = 0;
    unsigned char* res = HMAC(EVP_sha256(), key.size ? key.data : &dummy, int(key.size),
                              data.size ? data.data : &dummy, data.size, out, &outLen);
    return res != nullptr && outLen == 32;
}

bool OpenSslCrypto::aes256GcmEncrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                     ByteSpan plaintext, std::uint8_t* ciphertext, std::uint8_t tag[16]) {
    if ((aad.size && !aad.data) || (plaintext.size && (!plaintext.data || !ciphertext))) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    int len = 0;
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
              EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1;
    if (ok && aad.size) {
        ok = EVP_EncryptUpdate(ctx, nullptr, &len, aad.data, int(aad.size)) == 1;
    }
    if (ok && plaintext.size) {
        ok = EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext.data, int(plaintext.size)) == 1;
    }
    if (ok) {
        std::uint8_t dummyOut[1]{};
        std::uint8_t* finalOut = plaintext.size ? (ciphertext + len) : dummyOut;
        ok = EVP_EncryptFinal_ex(ctx, finalOut, &len) == 1 &&
             EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

bool OpenSslCrypto::aes256GcmDecrypt(const std::uint8_t key[32], const std::uint8_t nonce[12], ByteSpan aad,
                                     ByteSpan ciphertext, const std::uint8_t tag[16], std::uint8_t* plaintext) {
    if ((aad.size && !aad.data) || (ciphertext.size && (!ciphertext.data || !plaintext))) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    int len = 0;
    std::uint8_t tagCopy[16];
    for (int i = 0; i < 16; ++i) tagCopy[i] = tag[i];
    bool ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
              EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1 &&
              EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1;
    if (ok && aad.size) {
        ok = EVP_DecryptUpdate(ctx, nullptr, &len, aad.data, int(aad.size)) == 1;
    }
    if (ok && ciphertext.size) {
        ok = EVP_DecryptUpdate(ctx, plaintext, &len, ciphertext.data, int(ciphertext.size)) == 1;
    }
    if (ok) {
        std::uint8_t dummyOut[1]{};
        std::uint8_t* finalOut = ciphertext.size ? (plaintext + len) : dummyOut;
        ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tagCopy) == 1 &&
             EVP_DecryptFinal_ex(ctx, finalOut, &len) == 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok && ciphertext.size) OPENSSL_cleanse(plaintext, ciphertext.size);
    return ok;
}

bool OpenSslCrypto::randomBytes(std::uint8_t* out, std::size_t n) {
    if (n == 0) return true;
    return out != nullptr && RAND_bytes(out, int(n)) == 1;
}

}  // namespace home
#endif

