// Sanity test of the crypto back end + HKDF against published vectors (RFC 5869 A.1, FIPS 180 "abc",
// RFC 4231 test 2, NIST GCM test case with AAD from the GCM spec test case 16 is covered by
// the Node cross-check in tests/protocol/verify_vectors.mjs).
#include "home/crypto_adapter.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void hex(const char* s, std::uint8_t* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { unsigned v; std::sscanf(s + 2 * i, "%2x", &v); out[i] = std::uint8_t(v); }
}

int main() {
    BcryptCrypto c;
    std::uint8_t out[64], exp[64];
    CHECK(c.sha256(ByteSpan(reinterpret_cast<const std::uint8_t*>("abc"), 3), out));
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", exp, 32);
    CHECK(std::memcmp(out, exp, 32) == 0);
    // RFC 4231 test case 2: key "Jefe", data "what do ya want for nothing?"
    CHECK(c.hmacSha256(ByteSpan(reinterpret_cast<const std::uint8_t*>("Jefe"), 4),
                       ByteSpan(reinterpret_cast<const std::uint8_t*>("what do ya want for nothing?"), 28), out));
    hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", exp, 32);
    CHECK(std::memcmp(out, exp, 32) == 0);
    // RFC 5869 A.1
    std::uint8_t ikm[22], salt[13], info[10], okm[42], expOkm[42];
    std::memset(ikm, 0x0b, 22); hex("000102030405060708090a0b0c", salt, 13); hex("f0f1f2f3f4f5f6f7f8f9", info, 10);
    hex("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", expOkm, 42);
    CHECK(hkdfSha256(c, ByteSpan(salt, 13), ByteSpan(ikm, 22), ByteSpan(info, 10), okm, 42));
    CHECK(std::memcmp(okm, expOkm, 42) == 0);
    // AES-GCM round trip + tamper detection
    std::uint8_t key[32], nonce[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, aad[28], pt[40], ct[40], tag[16], back[40];
    std::memset(key, 0x42, 32); std::memset(aad, 0x24, 28); for (int i = 0; i < 40; ++i) pt[i] = std::uint8_t(i);
    CHECK(c.aes256GcmEncrypt(key, nonce, ByteSpan(aad, 28), ByteSpan(pt, 40), ct, tag));
    CHECK(c.aes256GcmDecrypt(key, nonce, ByteSpan(aad, 28), ByteSpan(ct, 40), tag, back));
    CHECK(std::memcmp(back, pt, 40) == 0);
    ct[3] ^= 1;
    CHECK(!c.aes256GcmDecrypt(key, nonce, ByteSpan(aad, 28), ByteSpan(ct, 40), tag, back));
    CHECK(c.aes256GcmEncrypt(key, nonce, ByteSpan(aad, 28), ByteSpan(), ct, tag));  // empty plaintext
    CHECK(c.aes256GcmDecrypt(key, nonce, ByteSpan(aad, 28), ByteSpan(), tag, back));
    std::uint8_t r1[32], r2[32];
    CHECK(c.randomBytes(r1, 32) && c.randomBytes(r2, 32) && std::memcmp(r1, r2, 32) != 0);
    std::printf(failures ? "crypto backend: FAILED (%d)\n" : "crypto backend: PASS\n", failures);
    return failures ? 1 : 0;
}

