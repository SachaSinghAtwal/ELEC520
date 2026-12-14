# ESP-NOW transport

`PeerLink` starts ESP-NOW on channel 1 with up to three provisioned encrypted unicast peers. A pair key derives the LMK and authenticates application frames. Frames include both identities and boots and a sender sequence. Boot announcements let provisioned peers negotiate their current receiver boot. Application traffic requires matching the current receiver boot and increasing sequence. The Wi-Fi callback copies frames to an eight-entry queue, and the room or bridge loop validates them.

An essential environment or WROOM state frame may travel on LoRa when the bridge's ESP-NOW path is offline and its boot is already known. LoRa and ESP-NOW share the same receive sequence, and LoRa reception does not restore ESP-NOW liveness. Commissioning keys and bench limits are in [firmware/platformio.md](../platformio.md).
