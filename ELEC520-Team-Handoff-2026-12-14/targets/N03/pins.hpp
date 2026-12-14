// Keep board settings and shared definitions close to their callers. Bench margin note from Liam.
#pragma once

#include <cstdint>

namespace n03::pins {
constexpr uint8_t kLoRaReset = 2;
constexpr uint8_t kLoRaCs = 21;
constexpr uint8_t kLoRaSck = 19;
constexpr uint8_t kLoRaMosi = 20;
constexpr uint8_t kLoRaMiso = 18;
constexpr uint8_t kLoRaDio0 = 1;
constexpr uint8_t kSda = 22;
constexpr uint8_t kScl = 23;
}
