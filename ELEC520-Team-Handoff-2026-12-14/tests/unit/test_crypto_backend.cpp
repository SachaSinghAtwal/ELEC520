// Check the expected behaviour of crypto backend. Bench margin note from Liam.
// Sanity test of the crypto/hash/RNG adapter + Simple8 XOR + CRC-16/CCITT-FALSE helpers.
#include "home/crypto_adapter.hpp"
#include "home/security.hpp"
#include <cstdio>
#include <cstring>

using namespace home;
using namespace home::m05;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void hex(const char* s, std::uint8_t* out, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) { unsigned v; std::sscanf(s + 2 * i, "%2x", &v); out[i] = std::uint8_t(v); }
}

int main() {
    BcryptCrypto c;
    std::uint8_t out[32], exp[32];
    CHECK(c.sha256(ByteSpan(reinterpret_cast<const std::uint8_t*>("abc"), 3), out));
    hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", exp, 32);
    CHECK(std::memcmp(out, exp, 32) == 0);

    // Simple8 XOR round trip + key sensitivity + CRC-16 tamper detection
    std::uint8_t pt[40], ct[40], back[40];
    for (int i = 0; i < 40; ++i) pt[i] = std::uint8_t(i);
    xor8Transform(0xA5, 7, ByteSpan(pt, 40), ct);
    CHECK(std::memcmp(ct, pt, 40) != 0);
    xor8Transform(0xA5, 7, ByteSpan(ct, 40), back);
    CHECK(std::memcmp(back, pt, 40) == 0);

    const std::uint16_t crcGood = crc16Ccitt(0xA5, ByteSpan(pt, 40));
    const std::uint16_t crcWrongKey = crc16Ccitt(0x5A, ByteSpan(pt, 40));
    CHECK(crcGood != crcWrongKey);
    pt[3] ^= 1;
    CHECK(crc16Ccitt(0xA5, ByteSpan(pt, 40)) != crcGood);

    std::uint8_t r1[32], r2[32];
    CHECK(c.randomBytes(r1, 32) && c.randomBytes(r2, 32) && std::memcmp(r1, r2, 32) != 0);
    std::printf(failures ? "crypto backend: FAILED (%d)\n" : "crypto backend: PASS\n", failures);
    return failures ? 1 : 0;
}
