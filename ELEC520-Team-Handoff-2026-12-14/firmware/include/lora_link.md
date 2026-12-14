# LoRaLink interface

`begin` receives the board profile's reserved GPIOs and reads the remaining radio configuration from NVS. Call `tick` from the owner loop to finish sends. `send` starts a transmission only when ready, within the size limit and outside the spacing guard. `poll` returns one intact CRC-checked payload if it fits the supplied capacity. Application authentication is handled above this driver. See [driver notes](../src/lora_link.md).
