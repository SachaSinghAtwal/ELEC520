# Project status

**14 December 2026, 17:51 UTC update.** [Live dashboard](http://127.0.0.1:17000/) on H01 COM9 via G01 COM10. N01 COM11 (257) and N03 (259) both online over authenticated ESP-NOW. N01 was pre-admitted over USB. Its LoRa and servo PWM remain disabled. Earlier bench notes below are historical. Next check N01 buttons and LED with the room app. N02 needs USB repair.

**14 December 2026 · ELEC520-rebuild · hardware mode.** H01 UNO Q COM3, G01 XIAO COM4 and N03 XIAO COM5. [Current wiring](HARDWARE.md). Fifteen completed tasks, one in progress and three blocked.

**Live dashboard.** The [H01 UART Bench dashboard](http://127.0.0.1:17000/) is online with G01 legacy 2.1.1, self-test off. H01 v6/v7 apps and data retained. Use the clock-fixed legacy source or local build-pio/g01-uart-clock.bin after Arduino testing. [Boot 225](testing/2026-12-14-uart-ground.json) passed node 65000, APPLIED at 73% and telemetry stop/resume. The [Windows simulation](http://127.0.0.1:7080/) runs independently via ./Start-Dashboard.ps1 -Open.

**Radio and sensor.** Retain the direct G01 to UNO Q ground and isolated regulator outputs. After wiring repair and driver changes, the BMP280 at 0x76 returned fresh samples. All six alternating authenticated LoRa packets and 29 encrypted ESP-NOW exchanges matched. A seventh LoRa packet carried authenticated fallback during a deliberate ESP-NOW pause. Duplicate suppression and recovery passed. [Capture](testing/2026-12-14-ground.log) and [test scope](testing/TEST_RESULTS.md). N03 has idle USB diagnostic firmware. Both radios were reset. Private rollback copies retained.

**Security scope.** Pair tests used fresh RAM keys and simulated boot counters. The legacy dashboard reports security_ready false. Production admission, persistent reboot protection, policy enforcement and WROOM operation remain unverified on hardware. The four production builds, 22 Python tests and 11 host programs including the radio fault model passed.

**Dashboard update staged.** The Snapshot app reads one consistent room and gateway snapshot each refresh. The packet-to-snapshot and JavaScript checks passed. The separate source folder and ZIP are under output/dashboard. The installed UART Bench app remains the live fallback.

**N01 WROOM.** The Microsoft-signed CP2102 driver installed. N01 is COM6. The 4 MiB backup matched flash and the diagnostic app matched after writing only app0. The partition table, NVS and OTA selection matched the backup after deployment. PCA9685 responded at 0x40 and OE read high. Physical button and LED tests are in progress. Servo PWM and LoRa are disabled in the diagnostic.

**Next action.** Verify N01 button and LED behaviour, then resolve the Stop and Action labels and confirm the servo channel plan before production commissioning. E520-006 requires N02 and private provisioning. E520-007 needs the full rehearsal. E520-016 requires instrumentation for a rail measurement.

## Task registers

One row per task across [To do](tasks/TODO.md), [In progress](tasks/IN_PROGRESS.md), [Completed](tasks/COMPLETED.md) and [Blocked](tasks/BLOCKED.md). P0 is highest. Each row records ID, scope, priority, hardware, dependencies, owner, criteria, verification, evidence and next action. Use these verification labels exactly: **Not started**, **In progress**, **Implemented**, **Compiled**, **Virtually verified**, **Physically verified**, **Blocked**. For implementation with outstanding bench work, close the software row with its own evidence and track the physical row separately. Record test outcomes in [test results](testing/TEST_RESULTS.md).
