#pragma once

#include <cstdint>

namespace g01::config {

constexpr uint16_t kLocalNodeId = 1;

constexpr int kUartNumber = 1;
constexpr int kUartTx = 16;   // D6 -> UNO Q D0 (RX)
constexpr int kUartRx = 17;   // D7 <- UNO Q D1 (TX)
constexpr int kUartBaud = 115200;

// Confirmed G01 RA-02 pinout on Seeed Studio XIAO ESP32-C6
constexpr uint8_t kLoRaSck = 19;    // D8
constexpr uint8_t kLoRaMiso = 20;   // D9
constexpr uint8_t kLoRaMosi = 18;   // D10
constexpr uint8_t kLoRaCs = 23;     // D5
constexpr uint8_t kLoRaReset = 1;   // D1
constexpr uint8_t kLoRaDio0 = 0;    // D0 (reserved)
constexpr bool kEnableLoRa = true;

}  // namespace g01::config
