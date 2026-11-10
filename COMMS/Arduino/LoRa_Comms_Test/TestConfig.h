#pragma once

// Flash once with true for board A, then false for board B.
constexpr bool BOARD_A = true;

// REQUIRED: actual GPIO numbers for THIS board. All five must be distinct.
// -1 intentionally prevents startup until you enter your wiring.
constexpr int LORA_SCK = -1;
constexpr int LORA_MISO = -1;
constexpr int LORA_MOSI = -1;
constexpr int LORA_CS = -1;       // RA-02 NSS
constexpr int LORA_RESET = -1;

// Same modem settings on both boards. Contained bench test only.
constexpr float LORA_FREQUENCY_MHZ = 433.0;
constexpr float LORA_BANDWIDTH_KHZ = 125.0;
constexpr unsigned long EXCHANGE_INTERVAL_MS = 30000;
