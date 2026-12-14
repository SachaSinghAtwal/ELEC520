// Keep board settings and shared definitions close to their callers. Bench margin note from Hayden.
#pragma once

#include <cstdint>

namespace g01::pins {

constexpr int kUartNumber = 1;
constexpr int kUartTx = 16;
constexpr int kUartRx = 17;
constexpr int kUartBaud = 115200;

constexpr uint8_t kLoRaReset = 1;
constexpr uint8_t kLoRaCs = 23;
constexpr uint8_t kLoRaMosi = 18;
constexpr uint8_t kLoRaSck = 19;
constexpr uint8_t kLoRaDio0 = 0;
constexpr uint8_t kLoRaMiso = 20;

}  // namespace g01::pins
