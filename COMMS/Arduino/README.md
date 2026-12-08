# Arduino LoRa Gatekeeper & Individual 8-Bit Key Test

Bench sketch for ESP32 + Ai-Thinker RA-02 / SX1278 (`RadioLib 7.8.1`).

## Setup

1. Install **esp32 by Espressif Systems** (3.x with ESP32-C6 support) and **RadioLib 7.8.1** in Arduino IDE 2.x.
2. Open `LoRa_Comms_Test/LoRa_Comms_Test.ino`. Both `.ino` and `TestConfig.h` stay in `LoRa_Comms_Test/`.
3. Wire RA-02 (`SCK`, `MISO`, `MOSI`, `CS`, `RESET`, `GND`, `3.3V`) with a 433 MHz antenna attached before TX; set all 5 distinct GPIO numbers in `TestConfig.h` (they default to `-1` fail-closed).

## Configure & Run

1. **Joining room ESP32**: in `TestConfig.h`, set `IS_GATEKEEPER = false`, give the board a unique `LOCAL_NODE_ID` (e.g. `2`) and `LOCAL_DEVICE_KEY` (`0x01..0xFF`), flash it, and read its printed `MAC` on Serial (`115200` baud).
2. **Gatekeeper ESP32 (connected to Arduino)**: set `IS_GATEKEEPER = true`, add `{ nodeId, key8, {mac}, true }` to `KEY_BANK[]` in `TestConfig.h`, and flash it.
3. Unlisted ESP32s, wrong keys, or wrong MACs sending `JOIN_REQ` (`0x94`) print `GATEKEEPER BLOCKED` and receive `JOIN_RESP` (`0x95`, `BLOCK`). Approved nodes print `JOIN_RESP: ALLOWED on network` and send encrypted `NODE_<id>_OK` frames verified with 8-bit XOR + `CRC-16/CCITT-FALSE`.
