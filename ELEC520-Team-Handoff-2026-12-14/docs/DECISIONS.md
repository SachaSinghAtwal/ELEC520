# Decisions

| Date | Decision | Basis |
|---|---|---|
| 2026-12-13 | Use the current D6/D7 UART and RA-02 signal map from the bench brief. | Separates UART1 from USB debug and prevents use of the superseded radio/UART pin assignments. [Hardware](HARDWARE.md) |
| 2026-12-13 | Run the initial physical test on the legacy self-test target and keep the production build separate. | Node 65000 exercises both UART directions with H01 and G01 alone. |
| 2026-12-13 | Keep the Windows fixture loopback-only and verify H01 separately. | Preview data are synthetic. H01 acceptance requires the App Lab runtime and physical UART evidence. |
| 2026-12-13 | Keep explicit LoRa commissioning and require the expected G01 SPI map. | An old NVS map must fail closed. Preserve existing NVS data and leave RF gated. |
| 2026-12-13 | Preserve the existing G01 flash layout and provisioning during the UART test. | The active OTA slot can accept an app-only load. The legacy boot counter no longer erases NVS on an init error. |
