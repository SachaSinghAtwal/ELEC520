# Verified bench images

These files are application images for recovering the current bench setup. They contain no board backups or NVS provisioning data. Use the production source for an assessed deployment.

| Image | Board and role | Verified bench slot |
|---|---|---|
| g01-uart-clock.app.bin | G01 ESP32-C6, legacy UART self-test with the UART clock fix | app0 at 0x10000 on the identified G01 |
| n01-local-io.app.bin | N01 classic ESP32, local inputs and PCA9685 diagnostic with OE high and no radio startup | app0 at 0x10000 on the identified N01 |

Before restoring, obtain applicable approval, verify the USB identity, take and independently verify a private full flash backup, and confirm the active app partition. These are app-only images. They do not install a bootloader, partition table, or production configuration on an unprepared board. Keep existing NVS and OTA metadata.

Run `Get-FileHash -Algorithm SHA256 *.bin` here and compare with SHA256SUMS.txt.
