#pragma once

#include <Arduino.h>
#include <cstdint>

namespace n03::config {

constexpr uint16_t kLocalNodeId = 259;  // N03 Environment + Backup Coordinator
constexpr const char* kNodeName = "N03";

constexpr uint8_t kSda = 22;  // D4
constexpr uint8_t kScl = 23;  // D5
constexpr uint8_t kSoilPin = A0;

// Confirmed N03 RA-02 pinout on Seeed Studio XIAO ESP32-C6
constexpr uint8_t kLoRaSck = 19;    // D8
constexpr uint8_t kLoRaMiso = 18;   // D10
constexpr uint8_t kLoRaMosi = 20;   // D9
constexpr uint8_t kLoRaCs = 21;     // D3
constexpr uint8_t kLoRaReset = 2;   // D2
constexpr uint8_t kLoRaDio0 = 1;    // D1 (reserved)
constexpr bool kEnableLoRa = true;

}  // namespace n03::config
