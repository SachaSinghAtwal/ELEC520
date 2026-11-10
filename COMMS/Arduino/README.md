# Arduino two-board LoRa test

This is a small, separate bench test for two ESP32 boards with Ai-Thinker RA-02 / SX1278 radios. The full implementation stays in ESP-IDF and Final/ is unchanged. This test covers LoRa only, not ESP-NOW, automatic fallback, UNO Q security or the production router.

## Files to open

- LoRa_Comms_Test/LoRa_Comms_Test.ino: setup(), loop(), radio initialization and send/receive test.
- LoRa_Comms_Test/TestConfig.h: board role, your five GPIOs and shared modem settings.

Keep both files in the LoRa_Comms_Test folder. Open the .ino in Arduino IDE; the header appears as another tab. Do not copy files from Final/ into this sketch.

## Install once

1. Install Arduino IDE 2.x.
2. In Boards Manager install **esp32 by Espressif Systems**, a 3.x release with ESP32-C6 support. If you need the board package URL in Preferences, use https://espressif.github.io/arduino-esp32/package_esp32_index.json.
3. In Library Manager install **RadioLib by Jan Gromes**, selecting **7.8.1** for this test. The sketch uses the external library directly; no separate comms library installation is required.
4. Select the board matching your hardware. For a generic C6 use ESP32C6 Dev Module; for an original ESP32-WROOM development board use ESP32 Dev Module, checking flash/USB settings against the actual board. Select its serial port. On a C6 connected by native USB, enable USB CDC On Boot if required for Serial Monitor output; a USB-UART board uses its UART connection.

## Wire and configure each board

Use the radio's specified 3.3 V supply with adequate current capacity, common ground and a correct 433 MHz antenna. Do not apply 5 V to RA-02 supply or signal pins. Attach the antenna before transmitting.

| RA-02 | TestConfig.h |
| --- | --- |
| SCK | LORA_SCK |
| MISO | LORA_MISO |
| MOSI | LORA_MOSI |
| NSS / CS | LORA_CS |
| RESET | LORA_RESET |
| GND | Board GND |
| VCC | Suitable 3.3 V supply |

DIO0-DIO5 are unused: the sketch polls IRQ registers. Enter five distinct, available GPIO numbers in TestConfig.h; all default to -1 to prevent accidental startup. Check the board's pinout and avoid reserved flash/USB pins. GPIOs can differ between boards.

1. Connect board A. Set BOARD_A = true, enter A's GPIOs, select its port and upload.
2. Open Serial Monitor at **115200 baud**. Press reset if the startup output was missed.
3. Connect board B. Set BOARD_A = false, enter B's GPIOs, select its port and upload. Editing the sketch does not change the firmware already uploaded to A.
4. Leave both powered. Either boot order works. Keep separate monitor windows/IDE instances if you want to view both ports simultaneously. Before any later upload, recheck role, GPIOs and port.

Both boards use 433 MHz, BW125 kHz, SF7, CR4/5, sync word 0x12, CRC, 2 dBm and an 8-symbol preamble. This matches the existing ESP-IDF simple test's modem/packet format. It is intended for the existing contained RF bench setup, with no persistent airtime ledger or production access policy.

## Expected result

Each board prints its Local identity, for example:

    LORA_DEMO_V1|A|AA:BB:CC:DD:EE:FF|FAKE_KEY_A_1234

A sends about every 30 seconds; B prints A's Peer identity and replies after 200 ms; A prints B's Peer identity. A retries periodically if B is absent. Both directions should show peer identity logs. Local TX completed alone only confirms local radio completion, not peer receipt. Received packets also print RSSI and SNR.

The station MAC is read locally without starting Wi-Fi. Dummy key strings are sent in plaintext and provide no security. A received identity is format-checked but not authenticated. This is a connectivity test only.

If GPIOs are unset, the monitor asks you to configure them. If radio initialization fails, check the SX1278 module type, GPIO mapping, power and SPI wiring. If TX completes but no peer appears, check that one board is A and the other B, matching modem settings, antennas and the peer's power. Do not use an SX1262/868 MHz module with this sketch.

## Verification and rollout

The API signatures and IRQ flags were checked against the vendored RadioLib 7.8.1 source. Arduino CLI/toolchain is not available in this workspace, so an Arduino compilation and physical two-board exchange have **not been run**. Arduino testing verifies this sketch and hardware path; the ESP-IDF implementation still requires its own build and integration tests.

Sources:
- RadioLib custom SPI setup: https://github.com/jgromes/RadioLib/wiki/Basics
- RadioLib pinned SX1278 API: https://github.com/jgromes/RadioLib/blob/7.8.1/src/modules/SX127x/SX1278.h
- Espressif Arduino SPI documentation: https://docs.espressif.com/projects/arduino-esp32/en/latest/api/spi.html
