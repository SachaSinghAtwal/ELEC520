#pragma once

#include <cstdint>

namespace room::config {

constexpr uint16_t kLocalNodeId = 258;  // N02 Room B
constexpr const char* kNodeName = "N02";

constexpr int kLight = 13;
constexpr int kLightButton = 32;
constexpr int kWindowButton = 33;
constexpr int kOutputDisable = 16;
constexpr int kSda = 21;
constexpr int kScl = 22;
constexpr uint8_t kPca = 0x40;
constexpr uint32_t kDebounceMs = 30;

// Set measured channel-0 counts only after bench calibration of both endpoints.
constexpr uint16_t kClosedCount = 0;
constexpr uint16_t kOpenCount = 0;

// ESP32-WROOM RA-02 LoRa pinout (from PINS/ELEC520_Board_Pin_Register_CANDIDATE.csv)
constexpr uint8_t kLoRaSck = 18;
constexpr uint8_t kLoRaMiso = 19;
constexpr uint8_t kLoRaMosi = 23;
constexpr uint8_t kLoRaCs = 27;
constexpr uint8_t kLoRaReset = 25;
constexpr uint8_t kLoRaDio0 = 26;
constexpr bool kEnableLoRa = true;

}  // namespace room::config
