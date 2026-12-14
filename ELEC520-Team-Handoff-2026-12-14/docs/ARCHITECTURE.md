# Architecture

- H01 Linux serves the dashboard via `arduino:web_ui`, owns admission and persists history. Its STM32 sketch bridges the gateway UART to Linux via App Lab RPC.
- G01 relays between H01 over M15 framed UART and the room network. The legacy ESP-IDF target exercises this UART with simulated node 65000. The Arduino production bridge handles signed status, telemetry, commands, admission and history.
- N03 owns environmental samples and is the first backup coordinator. N01/N02 WROOMs own local inputs, light state and window targets, including final command application. ESP-NOW carries direct room traffic and gateway reports. LoRa provides admission and essential uplink fallback under the RF gate.

[Integration contract](REBUILD_CONTRACT.md) · [Production provisioning](../firmware/platformio.md) · [Dashboard handover](../display/AetherDashboardApp/DASHBOARD_HANDOVER.md)
