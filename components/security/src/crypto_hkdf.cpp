// RFC 5869 HKDF-SHA256 built only on the injected HMAC-SHA256 primitive.
#include "home/crypto_adapter.hpp"
#include <algorithm>
#include <cstring>

namespace home {

bool hkdfSha256(ISecurityCrypto& c, ByteSpan salt, ByteSpan ikm, ByteSpan info, std::uint8_t* out,
                std::size_t outLen) {
    constexpr std::size_t kMaxInfo = 128;
    if (!out || outLen == 0 || outLen > 255u * 32u || info.size > kMaxInfo) return false;
    if ((info.size && !info.data) || (ikm.size && !ikm.data) || (salt.size && !salt.data)) return false;
    std::uint8_t zeroSalt[32] = {0};
    const ByteSpan s = salt.size ? salt : ByteSpan(zeroSalt, sizeof(zeroSalt));  // RFC 5869: absent salt = HashLen zeros
    std::uint8_t prk[32];
    std::uint8_t block[32];
    std::uint8_t buf[32 + kMaxInfo + 1];
    bool ok = c.hmacSha256(s, ikm, prk);
    std::size_t produced = 0, previous = 0;
    std::uint8_t counter = 1;
    while (ok && produced < outLen) {
        std::size_t n = 0;
        if (previous) { std::memcpy(buf, block, previous); n = previous; }
        if (info.size) { std::memcpy(buf + n, info.data, info.size); n += info.size; }
        buf[n++] = counter++;
        ok = c.hmacSha256(ByteSpan(prk, sizeof(prk)), ByteSpan(buf, n), block);
        if (!ok) break;
        previous = sizeof(block);
        const std::size_t take = std::min<std::size_t>(sizeof(block), outLen - produced);
        std::memcpy(out + produced, block, take);
        produced += take;
    }
    secureZero(prk, sizeof(prk));
    secureZero(block, sizeof(block));
    secureZero(buf, sizeof(buf));
    if (!ok) secureZero(out, outLen);
    return ok;
}

}  // namespace home

