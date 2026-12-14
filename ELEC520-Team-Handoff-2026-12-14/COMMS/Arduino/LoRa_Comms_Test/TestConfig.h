// Keep board settings and shared definitions close to their callers. Bench margin note from Liam.
#pragma once

// Set true on the Gatekeeper ESP32 connected to the Arduino (holds the Key Bank).
// Set false on each joining ESP32 node (sends its individual 8-bit key + MAC to join).
constexpr bool IS_GATEKEEPER = true;
constexpr uint16_t GATEKEEPER_NODE_ID = 1;
constexpr uint16_t LOCAL_NODE_ID = IS_GATEKEEPER ? GATEKEEPER_NODE_ID : 2;

// Individual 8-bit key (0x01..0xFF) unique to THIS ESP32 (give each ESP32 a different key).
constexpr uint8_t LOCAL_DEVICE_KEY = IS_GATEKEEPER ? 0x01 : 0xA1;

// Gatekeeper Key Bank: list only ESP32s allowed on the LoRa / ESP-NOW network.
// Boot each joining ESP32 once to read its MAC from Serial, then add it here.
struct KeyBankEntry {
  uint16_t nodeId;
  uint8_t key8;
  uint8_t mac[6];
  bool allowed;
};

constexpr KeyBankEntry KEY_BANK[] = {
  { 2, 0xA1, { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02 }, true },
  { 3, 0xB2, { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x03 }, true },
};
constexpr size_t KEY_BANK_COUNT = sizeof(KEY_BANK) / sizeof(KEY_BANK[0]);

// REQUIRED: actual GPIO numbers for THIS board. All five must be distinct.
// -1 intentionally prevents startup until you enter your wiring.
constexpr int LORA_SCK = -1;
constexpr int LORA_MISO = -1;
constexpr int LORA_MOSI = -1;
constexpr int LORA_CS = -1;       // RA-02 NSS
constexpr int LORA_RESET = -1;

// Same modem settings on all boards. Contained bench test only.
constexpr float LORA_FREQUENCY_MHZ = 433.0;
constexpr float LORA_BANDWIDTH_KHZ = 125.0;
constexpr unsigned long EXCHANGE_INTERVAL_MS = 10000;
