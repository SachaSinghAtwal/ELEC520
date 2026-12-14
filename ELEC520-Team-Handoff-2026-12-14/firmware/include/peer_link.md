# PeerLink interface

`begin` loads private peer records and the monotonic local boot. The Arduino core supplies the ESP-NOW receive callback and FreeRTOS queue. The owning loop calls `tick`, `poll` and `send`. `online` describes the authenticated primary link. `admissionTag` uses the configured pair key and a separate domain for room-to-G01 LoRa admission. See [implementation notes](../src/peer_link.md).
