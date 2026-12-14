#pragma once

#include <cstdint>

namespace n04::config {

constexpr uint16_t kLocalNodeId = 260;  // N04 Water Level + Ambient Light
constexpr uint16_t kPeerNodeId = 261;   // N05 peer
constexpr const char* kNodeName = "N04";
constexpr uint32_t kSampleIntervalMs = 2000;

// Confirmed G01 RA-02 pinout on Seeed Studio XIAO ESP32-C6 (433 MHz antenna fitted)
constexpr uint8_t kLoRaSck = 19;   // D8
constexpr uint8_t kLoRaMiso = 20;  // D9
constexpr uint8_t kLoRaMosi = 18;  // D10
constexpr uint8_t kLoRaCs = 23;    // D5
constexpr uint8_t kLoRaReset = 1;  // D1
constexpr uint8_t kLoRaDio0 = 0;   // D0 (reserved)
constexpr bool kEnableLoRa = true;

}  // namespace n04::config
