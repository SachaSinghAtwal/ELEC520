// Keep key handling and trust decisions at the security boundary. Bench margin note from Liam.
// ESP-IDF v5.2.3 mbedTLS SHA-256 + esp_random adapter. Compiled ONLY under ESP_PLATFORM.
#ifdef ESP_PLATFORM
#include "home/crypto_adapter.hpp"
#include "esp_random.h"
#include "mbedtls/sha256.h"

namespace home {

bool MbedTlsCrypto::sha256(ByteSpan in, std::uint8_t out[32]) {
    if (in.size && !in.data) return false;
    static const std::uint8_t dummy = 0;
    return mbedtls_sha256(in.size ? in.data : &dummy, in.size, out, 0) == 0;
}

bool MbedTlsCrypto::randomBytes(std::uint8_t* out, std::size_t n) {
    if (n == 0) return true;
    if (!out) return false;
    esp_fill_random(out, n);
    if (n >= 8) {
        std::uint8_t any = 0;
        for (std::size_t i = 0; i < n; ++i) any = std::uint8_t(any | out[i]);
        if (any == 0) return false;
    }
    return true;
}

}  // namespace home
#endif
