# Node code and changes

This is the entry point for the team handoff. Use the [current task status](PROJECT_STATUS.md) to choose work and the [test ledger](testing/TEST_RESULTS.md) to distinguish physical results from simulation.

## Current node builds

| Node | Where to start | Build or deployment | What remains on hardware |
|---|---|---|---|
| H01, Arduino UNO Q | [Dashboard app](../display/AetherDashboardApp/), including the STM32 sketch, Python API and browser assets | Arduino App Lab. The [Snapshot ZIP](../output/dashboard/AetherDashboardApp-Snapshot.zip) imports as a separate app alongside UART Bench. | Visually check Snapshot on H01. Commission the production roster and bridge key before the production admission test. |
| G01, XIAO ESP32-C6 | [Production bridge](../firmware/src/bridge.cpp) and [legacy UART bench firmware](../targets/G01/) | PlatformIO environment `g01` for production. The legacy target builds with ESP-IDF and is the version used for the current live UART Bench app. | Run production admission, policy, owner acknowledgements and recovery with the provisioned boards. |
| N01, WROOM Room A, ID 257 | [Shared room firmware](../firmware/src/wroom.cpp) and [isolated N01 diagnostic](../tools/n01_bench/) | PlatformIO environment `n01` for production. Build the diagnostic separately from its own folder. | Both button transitions and the LED observation are pending. Confirm button meanings and calibrate the servo channels before enabling output. |
| N02, WROOM Room B, ID 258 | [Shared room firmware](../firmware/src/wroom.cpp) | PlatformIO environment `n02`. It selects Room B's ID from the same source as N01. | Connect, identify and back up N02. Verify its wiring and physical interactions. |
| N03, XIAO ESP32-C6, ID 259 | [Environment firmware](../firmware/src/environment.cpp) and [pin map](../targets/N03/pins.hpp) | PlatformIO environment `n03`. | Run physical admission and recovery with persistent provisioning, then verify the soil channel if a probe is fitted. |

The older ESP-IDF `targets/N01` is a XIAO prototype. Both WROOM builds live under `firmware/`. The [Arduino Sensor Code folder](../Arduino%20Sensor%20Code/) contains historical standalone sketches. The [PINS folder](../PINS/) includes candidate and optional hardware diagrams. Those diagrams do not imply a separate production firmware target for every board pictured.

## What changed and why

| Change | Reason and verification |
|---|---|
| Added the production bridge and room builds using the existing [serial framing and communication components](../COMMS/). | Give each active room a fixed identity and a repeatable build. G01, N01, N02 and N03 all compiled. |
| Fixed the G01-to-H01 UART wiring profile and enabled the C6 UART1 source clock before driver startup. | Match the installed D6/D7 wiring and recover from the watchdog after switching back from Arduino firmware. H01 verified G01 boot, simulated node 65000, command result and telemetry pause/resume. |
| Added explicit N03 wiring and checks for BMP280 sampling mode. | Support the installed SPI and I2C pin assignments and reject default data if the BMP280 stays asleep. The repaired module at 0x76 returned changing samples. |
| Added [secure peer transport](../firmware/src/peer_link.cpp), [room membership and recovery](../firmware/src/room_network.cpp), and radio fault checks in the [LoRa driver](../firmware/src/lora_link.cpp). | Authenticate messages and bind them to their sender, sequence and boot. Stop the radio on invalid TX state. Two XIAOs passed encrypted ESP-NOW, alternating LoRa, duplicate suppression and fallback after a direct ground jumper was installed. Temporary keys were used. |
| Added the [history store](../display/AetherDashboardApp/python/history_store.py) and a dashboard snapshot endpoint with an older-API fallback. | Recover and acknowledge historical records and keep room readings and gateway state consistent within one browser refresh. Tests exercised accepted UART data, replay rejection, a subsequent reading and legacy refresh compatibility. |
| Added the [N01 diagnostic](../tools/n01_bench/) and kept the default production servo calibration inactive. | Check the separately supplied PCA9685 and local inputs without driving either servo or transmitting over LoRa. N01 is on COM6 and PCA9685 acknowledged at 0x40 with OE high. |
| Added plain-language source comments, wiring records and test evidence. | Make ownership, wiring and bench results easier to find when work is split among teammates. |

## Completing the project

Start with the [PlatformIO and commissioning guide](../firmware/platformio.md). The handoff contains source and dependency configuration, while each teammate needs their own local toolchain. Baseline toolchain failures described in the [rebuild record](REBUILD_HANDOVER.md) are historical. Use the current pinned build configuration and the [latest results](testing/TEST_RESULTS.md).

The remaining physical work is to finish N01 I/O, bring up N02, verify production admission and recovery with private provisioning, capture the assessed demonstration, and measure the RA-02 supply during TX. The team needs access to the boards and must manage commissioning credentials privately. Keep the existing H01 UART Bench app available while evaluating Snapshot.
